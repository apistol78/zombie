/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Npc/NpcComponent.h"

#include "ActorComponent.h"
#include "ActorData.h"
#include "Ai/MoveQuery.h"
#include "Ai/MoveQueryResult.h"
#include "Ai/NavMeshComponent.h"
#include "Animation/IK/LookAtComponent.h"
#include "Animation/SkeletonComponent.h"
#include "Animation/StateGraph/AnimationGraphPoseController.h"
#include "Core/Log/Log.h"
#include "Core/Math/Const.h"
#include "Core/Math/MathUtils.h"
#include "Core/Settings/PropertyBoolean.h"
#include "Core/Settings/PropertyFloat.h"
#include "Core/Settings/PropertyGroup.h"
#include "Core/Settings/PropertyInteger.h"
#include "Core/Settings/PropertyString.h"
#include "Npc/NpcWorldComponent.h"
#include "Npc/RoadNetwork.h"
#include "Npc/RouteComponent.h"
#include "Physics/Body.h"
#include "Physics/PhysicsManager.h"
#include "Physics/World/Character/AiCharacterComponent.h"
#include "Physics/World/Character/CharacterComponent.h"
#include "Physics/World/JointComponent.h"
#include "Render/Types.h"
#include "Runtime/Engine/DebugLayer.h"
#include "World/Entity.h"
#include "World/World.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <limits>

namespace zombie
{
namespace
{

const uint32_t c_collisionDefault = 0x00000001;
const uint32_t c_collisionPushable = 0x00000010;

// How far ahead a step is tested against the navigation mesh (m).
const float c_navProbe = 0.6f;

// How far round a character the crowd is felt at all (m).
const float c_crowdRange = 4.0f;

// Room kept between a character and a prop it walks round (m).
const float c_propClearance = 0.5f;

// A prop entirely this far above a character's feet is walked under (m).
const float c_propHeight = 1.8f;

// Further from the player than this a head is left alone (m).
const float c_lookRange = 25.0f;

// Most points a road step moves on in one update.
const int32_t c_roadSteps = 64;

const Vector4 c_sightEye(0.0f, 1.6f, 0.0f, 0.0f);
const Vector4 c_sightChest(0.0f, 1.2f, 0.0f, 0.0f);
const Vector4 c_blowHeight(0.0f, 1.2f, 0.0f, 0.0f);

const Vector4 c_debugDotHeight(0.0f, 2.1f, 0.0f, 0.0f);
const float c_debugDotSize = 5.0f;
const Vector4 c_pathLift(0.0f, 0.15f, 0.0f, 0.0f);
const float c_pathWidth = 2.0f;
const float c_pathNodeSize = 3.0f;

const render::Handle c_handlePoses[] = {
	render::Handle(L"idle"),
	render::Handle(L"walk"),
	render::Handle(L"running"),
	render::Handle(L"attack"),
	render::Handle(L"hit"),
	render::Handle(L"turnLeft90"),
	render::Handle(L"turnLeft180"),
	render::Handle(L"turnRight90"),
	render::Handle(L"turnRight180")
};

const render::Handle c_handleDead(L"dead");
const render::Handle c_handleWork(L"work");

/*! Numeric value of a property; numbers written as text are parsed. */
bool numberOf(const IPropertyValue* value, float& outNumber)
{
	if (auto propertyFloat = dynamic_type_cast< const PropertyFloat* >(value))
	{
		outNumber = PropertyFloat::get(propertyFloat);
		return true;
	}
	else if (auto propertyInteger = dynamic_type_cast< const PropertyInteger* >(value))
	{
		outNumber = (float)PropertyInteger::get(propertyInteger);
		return true;
	}
	else if (auto propertyString = dynamic_type_cast< const PropertyString* >(value))
	{
		const std::wstring text = PropertyString::get(propertyString);
		wchar_t* end = nullptr;
		const double number = std::wcstod(text.c_str(), &end);
		if (end == text.c_str())
			return false;
		outNumber = (float)number;
		return true;
	}
	return false;
}

/*! How far into old age or childhood: 0 for an adult, rising to 1 at 0 and 90. */
float ageFactor(float age, float youngAge, float oldAge)
{
	if (age < youngAge)
		return (youngAge - age) / youngAge;
	else if (age > oldAge)
		return std::min(1.0f, (age - oldAge) / (90.0f - oldAge));
	return 0.0f;
}

/*! Name of an actor's class in the settings' "classes" group. */
const wchar_t* classKey(ActorData::Class clazz)
{
	switch (clazz)
	{
	case ActorData::Class::Worker:
		return L"worker";
	case ActorData::Class::Merchant:
		return L"merchant";
	default:
		return L"wanderer";
	}
}

/*! Name of an actor's faction in the settings' "factions" group. */
const wchar_t* factionKey(ActorData::Faction faction)
{
	switch (faction)
	{
	case ActorData::Faction::Bandit:
		return L"bandit";
	case ActorData::Faction::Undead:
		return L"undead";
	default:
		return L"villager";
	}
}

/*! Name of an actor's mood, as the brains and scripts know it. */
const wchar_t* moodKey(ActorData::Mood mood)
{
	switch (mood)
	{
	case ActorData::Mood::Happy:
		return L"happy";
	case ActorData::Mood::Angry:
		return L"angry";
	case ActorData::Mood::Scared:
		return L"scared";
	default:
		return L"neutral";
	}
}

float wrapAngle(float angle)
{
	while (angle > PI)
		angle -= TWO_PI;
	while (angle < -PI)
		angle += TWO_PI;
	return angle;
}

/*! Distance in the ground plane from p to the leg between waypoints a and b. */
float legDistanceXZ(const Vector4& p, const Vector4& a, const Vector4& b)
{
	const float abx = b.x() - a.x();
	const float abz = b.z() - a.z();
	const float apx = p.x() - a.x();
	const float apz = p.z() - a.z();
	const float ll = abx * abx + abz * abz;
	const float t = (ll > 0.0001f) ? clamp((apx * abx + apz * abz) / ll, 0.0f, 1.0f) : 0.0f;
	const float dx = apx - abx * t;
	const float dz = apz - abz * t;
	return std::sqrt(dx * dx + dz * dz);
}

}

T_IMPLEMENT_RTTI_CLASS(L"zombie.NpcComponent", NpcComponent, world::IEntityComponent)

NpcComponent::NpcComponent(const Guid& route, bool travel)
	: m_random((uint32_t)((uintptr_t)this >> 4))
	, m_routeId(route)
	, m_travel(travel)
{
}

void NpcComponent::destroy()
{
	m_owner = nullptr;
	m_world = nullptr;
	m_npcWorld = nullptr;
	m_character = nullptr;
	m_skeleton = nullptr;
	m_pose = nullptr;
	m_lookAt = nullptr;
	m_navMesh = nullptr;
	m_player = nullptr;
	m_playerCharacter = nullptr;
	m_resolved = false;
	m_pathResult = nullptr;
	m_pathQuery = nullptr;
	m_grudges.clear();
	m_provoked = nullptr;
	m_route = nullptr;
}

void NpcComponent::setOwner(world::Entity* owner)
{
	m_owner = owner;
	m_resolved = false;
}

void NpcComponent::setWorld(world::World* world)
{
	if (m_npcWorld)
		m_npcWorld->remove(this);

	m_world = world;
	m_npcWorld = world ? world->getComponent< NpcWorldComponent >() : nullptr;

	if (m_npcWorld)
		m_npcWorld->add(this);

	m_resolved = false;
	readStats();
}

void NpcComponent::setTransform(const Transform& transform)
{
}

Aabb3 NpcComponent::getBoundingBox() const
{
	return Aabb3();
}

const std::wstring& NpcComponent::getClass()
{
	readStats();
	return m_class;
}

const std::wstring& NpcComponent::getFaction()
{
	readStats();
	return m_faction;
}

const std::wstring& NpcComponent::getName()
{
	readStats();
	return m_name;
}

const std::wstring& NpcComponent::getMood()
{
	readStats();
	return m_mood;
}

float NpcComponent::getHealth()
{
	readStats();
	return m_health;
}

float NpcComponent::getHealthFraction()
{
	readStats();
	return m_maxHealth > 0.0f ? m_health / m_maxHealth : 0.0f;
}

float NpcComponent::getHostility()
{
	readStats();
	return m_hostility;
}

bool NpcComponent::hatesPlayer()
{
	readStats();
	return m_hatesPlayerFaction || m_hostility >= m_hostileAt;
}

bool NpcComponent::takeDamage(float amount, world::Entity* source)
{
	if (m_dead)
		return false;
	readStats();
	m_health -= amount;
	m_hurtAgo = 0.0f;
	if (source)
		hurtBy(source);
	return m_health <= 0.0f;
}

bool NpcComponent::hit(float dirX, float dirZ)
{
	if (m_dead)
		return false;

	const float len = std::sqrt(dirX * dirX + dirZ * dirZ);
	if (len < 0.001f)
		return false;

	readStats();
	m_hitX = dirX / len;
	m_hitZ = dirZ / len;
	m_hitTimer = m_hitStun;
	m_pushTimer = m_hitPushTime;
	m_hitPoseTimer = m_hitPoseTime;
	m_pushLeft = m_hitKnockback;
	return true;
}

void NpcComponent::flinch()
{
	if (m_dead || m_hitTimer > 0.0f)
		return;
	readStats();
	m_hitTimer = (m_flinchTime >= 0.0f) ? m_flinchTime : m_hitStun;
	m_pushTimer = 0.0f;
	m_hitPoseTimer = m_hitPoseTime;
	m_pushLeft = 0.0f;
}

void NpcComponent::kill()
{
	// On the stage's thread, never during the concurrent update, as it takes the controller's body out.
	if (m_dead)
		return;
	m_dead = true;
	enterRagDoll();
}

void NpcComponent::restore(float health, float hostility, const std::wstring& mood)
{
	readStats();
	m_health = std::min(m_maxHealth, health);
	m_hostility = hostility;
	m_hostileAgo = 0.0f;
	if (!mood.empty() && mood != m_baseMood)
		setMood(mood);
}

void NpcComponent::travel(int32_t road, int32_t at, int32_t dir)
{
	m_travel = true;
	m_road = road;
	m_roadAt = at;
	m_roadDir = dir;
	m_routeWait = 0.0f;
}

bool NpcComponent::getRoad(int32_t& outRoad, int32_t& outAt, int32_t& outDir) const
{
	outRoad = m_road;
	outAt = m_roadAt;
	outDir = m_roadDir;
	return m_road >= 0;
}

void NpcComponent::park(bool parked)
{
	if (parked == m_parked || m_dead || !m_owner)
		return;

	m_parked = parked;

	physics::AiCharacterComponent* character = m_character;
	if (!character)
		character = m_owner->getComponent< physics::AiCharacterComponent >();
	if (character)
		character->setEnable(!parked);
}

void NpcComponent::drawDebug(runtime::DebugLayer* debug, const Vector4& position) const
{
	if (m_debugColor.getAlpha() <= 0.0f)
		return;

	debug->point(position + c_debugDotHeight, c_debugDotSize, m_debugColor);

	if (!m_pathQuery)
		return;

	const uint32_t count = m_pathQuery->getSteerPathCount();
	Vector4 from = position + c_pathLift;
	for (uint32_t i = m_pathQuery->getSteerIndex(); i < count; ++i)
	{
		const Vector4 to = m_pathQuery->getSteerPathPosition(i) + c_pathLift;
		debug->line(from, to, c_pathWidth, m_debugColor);
		debug->point(to, c_pathNodeSize, m_debugColor);
		from = to;
	}
}

bool NpcComponent::readStats()
{
	if (m_statsRead)
		return true;

	if (!m_npcWorld && m_world)
		m_npcWorld = m_world->getComponent< NpcWorldComponent >();
	if (!m_npcWorld || !m_owner)
		return false;

	const PropertyGroup* settings = m_npcWorld->getSettings();
	if (!settings)
		return false;

	const PropertyGroup* npc = settingGroup(settings, L"npc");
	const PropertyGroup* enemy = settingGroup(settings, L"enemy");
	const PropertyGroup* melee = settingGroup(settings, L"melee");

	m_statsRead = true;

	const ActorComponent* actor = m_owner->getComponent< ActorComponent >();
	const ActorData* actorData = actor ? actor->getActorData() : nullptr;
	m_name = actor ? actor->getName() : L"";

	m_class = actorData ? classKey(actorData->getClass()) : m_defaultClass;
	m_faction = actorData ? factionKey(actorData->getFaction()) : statString(npc, L"faction");

	m_maxHealth = actorData ? actorData->getHealth() : statNumber(npc, L"health");
	m_health = m_maxHealth;

	const float age = actorData ? (float)actorData->getAge() : statNumber(npc, L"age");
	const float aged = ageFactor(age, settingNumber(npc, L"youngAge", 14.0f), settingNumber(npc, L"oldAge", 60.0f));
	const float courage = actorData ? actorData->getCourage() : statNumber(npc, L"courage") - settingNumber(npc, L"ageCourage", 0.0f) * aged;
	m_courage = clamp(courage, 0.0f, 1.0f);

	m_baseMood = actorData ? moodKey(actorData->getMood()) : statString(npc, L"mood");
	m_mood = m_baseMood;
	m_moodTimer = 0.0f;
	m_hostility = statNumber(npc, L"hostility");
	m_baseHostility = m_hostility;

	m_reach = statNumber(npc, L"reach");
	m_strikeDamage = statNumber(npc, L"strikeDamage");
	m_strikeInterval = statNumber(npc, L"strikeInterval");
	const float pace = 1.0f - settingNumber(npc, L"agePace", 0.0f) * aged;
	m_walkSpeed = statNumber(npc, L"walkSpeed") * pace;
	m_runSpeed = statNumber(npc, L"runSpeed") * pace;

	if (const PropertyGroup* hated = settingGroup(settingGroup(npc, L"factions"), m_faction))
	{
		for (const auto& it : hated->getValues())
		{
			auto yes = dynamic_type_cast< const PropertyBoolean* >(it.second);
			if (!yes || !PropertyBoolean::get(yes))
				continue;
			if (it.first == L"player")
				m_hatesPlayerFaction = true;
			else
				m_hated.insert(it.first);
		}
	}

	if (const PropertyGroup* threatWeight = settingGroup(npc, L"threatWeight"))
	{
		for (const auto& it : threatWeight->getValues())
		{
			float weight;
			if (numberOf(it.second, weight))
				m_threatWeight[it.first] = weight;
		}
	}

	m_turnRate = settingNumber(enemy, L"turnRate", 0.0f);
	m_faceTurnRate = settingNumber(enemy, L"faceTurnRate", 0.0f);
	m_avoidRadius = settingNumber(enemy, L"avoidRadius", 0.0f);
	m_separation = settingNumber(enemy, L"separation", 0.0f);
	m_propAvoid = settingNumber(enemy, L"propAvoid", 0.0f);
	m_propRange = settingNumber(enemy, L"propRange", 0.0f);
	m_playerSpace = settingNumber(enemy, L"playerSpace", 0.0f);
	m_personalSpace = m_playerSpace * 0.5f;
	m_overlapSpace = settingNumber(enemy, L"overlapSpace", 0.0f);
	m_pushOutGain = settingNumber(enemy, L"pushOutGain", 0.0f);
	m_pushOutMax = settingNumber(enemy, L"pushOutMax", 0.0f);
	m_turnCreep = settingNumber(enemy, L"turnCreep", 0.0f);
	m_closeQuarters = settingNumber(enemy, L"closeQuarters", 0.0f);
	m_duelTurnRate = settingNumber(enemy, L"duelTurnRate", m_faceTurnRate);
	m_duelArc = settingNumber(enemy, L"duelArc", 0.0f);

	m_hitKnockback = settingNumber(melee, L"knockback", 0.0f);
	m_hitPushTime = settingNumber(melee, L"pushTime", 0.0f);
	m_hitPoseTime = settingNumber(melee, L"poseTime", 0.0f);
	m_hitStun = settingNumber(melee, L"stun", 0.0f);

	m_gaitStart = settingNumber(npc, L"gaitStart", 0.0f);
	m_gaitStop = settingNumber(npc, L"gaitStop", 0.0f);
	m_gaitSmooth = settingNumber(npc, L"gaitSmooth", 0.0f);
	m_gaitSmoothStop = settingNumber(npc, L"gaitSmoothStop", 0.0f);
	m_arrive = settingNumber(npc, L"arrive", 1.0f);
	m_roadAhead = settingNumber(npc, L"roadAhead", 16.0f);
	m_roadPause = settingNumber(npc, L"roadPause", 0.0f);
	m_hostileAt = settingNumber(npc, L"hostileAt", 0.5f);
	m_hostilityOnHurt = settingNumber(npc, L"hostilityOnHurt", 0.0f);
	m_hostilityHold = settingNumber(npc, L"hostilityHold", 0.0f);
	m_hostilityCalm = settingNumber(npc, L"hostilityCalm", 0.0f);
	m_moodHold = settingNumber(npc, L"moodHold", 0.0f);
	m_regenDelay = settingNumber(npc, L"regenDelay", 0.0f);
	m_regenRate = settingNumber(npc, L"regenRate", 0.0f);
	m_threatPer = settingNumber(npc, L"threatPer", 0.0f);

	readSettings(settings);
	return true;
}

void NpcComponent::hurtBy(world::Entity* source)
{
	// The player is only fought back once hurting it has made it hostile; others at once.
	if (source == m_player || (m_npcWorld && source == m_npcWorld->getPlayer()))
	{
		m_hostility = std::min(1.0f, m_hostility + m_hostilityOnHurt);
		m_hostileAgo = 0.0f;
		if (hatesPlayer())
			m_provoked = source;
	}
	else
	{
		if (std::find(m_grudges.begin(), m_grudges.end(), source) == m_grudges.end())
			m_grudges.push_back(source);
		m_provoked = source;
	}
	setMood(m_courage >= 0.5f ? L"angry" : L"scared");
}

void NpcComponent::setMood(const std::wstring& mood)
{
	m_mood = mood;
	m_moodTimer = m_moodHold;
}

void NpcComponent::tickMood(float deltaTime)
{
	if (m_moodTimer > 0.0f)
	{
		m_moodTimer -= deltaTime;
		if (m_moodTimer <= 0.0f)
			m_mood = m_baseMood;
	}
}

void NpcComponent::tickRegen(float deltaTime)
{
	if (m_dead || m_faction == L"undead" || m_health >= m_maxHealth)
		return;
	m_hurtAgo += deltaTime;
	if (m_hurtAgo >= m_regenDelay)
		m_health = std::min(m_maxHealth, m_health + m_regenRate * deltaTime);
}

void NpcComponent::tickHostility(float deltaTime)
{
	if (m_dead || m_hostility <= m_baseHostility)
		return;
	m_hostileAgo += deltaTime;
	if (m_hostileAgo >= m_hostilityHold)
		m_hostility = std::max(m_baseHostility, m_hostility - m_hostilityCalm * deltaTime);
}

void NpcComponent::stagger(float deltaTime)
{
	m_hitTimer -= deltaTime;

	// The shove's own metres are not walking; measure the gait from rest once back on its feet.
	m_haveGaitPos = false;
	m_gaitSpeed = 0.0f;
	m_gaitMoving = false;

	// The Hit flag is a short trigger of its own; held past the clip's blend-out it restarts the clip.
	if (m_pose)
	{
		if (m_reelPose != Pose::None)
			poseState(m_reelPose);
		else
			poseState(m_hitPoseTimer > 0.0f ? Pose::Hit : Pose::None);
		if (m_usesWork)
			poseWork(false);
	}
	m_hitPoseTimer -= deltaTime;

	const bool pulsing = m_pushTimer > 0.0f;
	if (!pulsing)
		return;
	if (m_pushLeft <= 0.0f)
	{
		m_pushTimer -= deltaTime;
		return;
	}

	// Eased out, and taken from what remains so the distance is exact whatever the frame rate.
	float speed = 2.0f * m_pushLeft / m_pushTimer;
	float step = speed * deltaTime;
	if (step > m_pushLeft)
	{
		step = m_pushLeft;
		speed = deltaTime > 0.0f ? step / deltaTime : 0.0f;
	}
	m_pushLeft -= step;
	m_pushTimer -= deltaTime;

	setMaxVelocity(speed);
	float vx, vz;
	onMesh(where(), m_hitX * speed, m_hitZ * speed, vx, vz);
	m_character->move(Vector4(vx, 0.0f, vz, 0.0f), false);
}

void NpcComponent::enterRagDoll()
{
	if (!m_pose)
	{
		if (auto skeleton = m_owner->getComponent< animation::SkeletonComponent >())
			m_pose = dynamic_type_cast< animation::AnimationGraphPoseController* >(skeleton->getPoseController());
	}
	if (m_pose)
	{
		m_pose->setParameterValue(c_handleDead, true);
		poseState(Pose::None);
	}

	// Hand the body over to the rag doll; the controller stops driving the transform.
	physics::AiCharacterComponent* character = m_character;
	if (!character)
		character = m_owner->getComponent< physics::AiCharacterComponent >();
	if (character)
		character->setEnable(false);

	if (m_lookAt)
	{
		m_lookAt->setEnable(false);
		m_lookOn = 0;
	}
}

void NpcComponent::lookAtEntity(world::Entity* target, float pdist)
{
	if (!m_lookAt || pdist > c_lookRange)
		return;

	if (!target)
	{
		if (m_lookOn != 0)
		{
			m_lookAt->setEnable(false);
			m_lookOn = 0;
		}
		return;
	}

	// The player in the eye, anyone else in the face.
	Vector4 eye;
	if (target == m_player && m_npcWorld->getEye(eye))
		m_lookAt->setTarget(eye);
	else if (const auto member = m_npcWorld->findMember(target))
		m_lookAt->setTarget(member->head);

	if (m_lookOn != 1)
	{
		m_lookAt->setEnable(true);
		m_lookOn = 1;
	}
}

bool NpcComponent::resolve()
{
	if (m_resolved)
		return true;
	if (!m_owner || !m_world || !m_npcWorld)
		return false;

	if (!m_character)
	{
		m_character = m_owner->getComponent< physics::AiCharacterComponent >();
		if (m_character)
			setMaxVelocity(m_topSpeed);
	}
	if (!m_pose)
	{
		m_skeleton = m_owner->getComponent< animation::SkeletonComponent >();
		if (m_skeleton)
			m_pose = dynamic_type_cast< animation::AnimationGraphPoseController* >(m_skeleton->getPoseController());
	}
	if (!m_lookAt)
		m_lookAt = m_owner->getComponent< animation::LookAtComponent >();
	if (!m_navMesh)
		m_navMesh = m_world->getComponent< ai::NavMeshComponent >();
	if (!m_player)
		m_player = m_world->getEntity(L"Humanoid");
	if (!m_playerCharacter && m_player)
		m_playerCharacter = m_player->getComponent< physics::CharacterComponent >();

	if (!m_character || !m_navMesh || !m_player)
		return false;

	if (!m_haveHeading)
	{
		m_heading = m_character->getHeadAngle();
		m_haveHeading = true;
	}

	m_resolved = m_pose != nullptr && m_playerCharacter != nullptr;
	return true;
}

void NpcComponent::setMaxVelocity(float maxVelocity)
{
	if (m_maxVelocity != maxVelocity)
	{
		m_character->setMaxVelocity(maxVelocity);
		m_maxVelocity = maxVelocity;
	}
}

Vector4 NpcComponent::where()
{
	// Its own, exact; its controller has just moved it.
	return m_owner->getTransform().translation().xyz1();
}

Vector4 NpcComponent::positionOf(world::Entity* entity)
{
	if (const auto member = m_npcWorld->findMember(entity))
		return member->position;
	return entity->getTransform().translation().xyz1();
}

void NpcComponent::collectPath()
{
	// Cleared either way; a query which found no route reports ready too.
	if (m_pathResult && m_pathResult->ready())
	{
		if (ai::MoveQuery* query = m_pathResult->get())
			m_pathQuery = query;
		m_pathResult = nullptr;
	}
}

bool NpcComponent::canPath() const
{
	return m_pathResult == nullptr;
}

void NpcComponent::requestPath(const Vector4& from, const Vector4& to)
{
	if (!m_pathResult)
		m_pathResult = m_navMesh->createMoveQuery(from.xyz1(), to.xyz1());
}

Vector4 NpcComponent::ground(float x, float z, float fromY) const
{
	const Vector4 from(x, fromY, z, 1.0f);
	Vector4 point;
	if (m_navMesh->findClosestPointXZ(from, 4.0f, point))
		return point;
	return from;
}

bool NpcComponent::randomPoint(const Vector4& center, float radius, Vector4& outPoint) const
{
	return m_navMesh->findRandomPoint(center.xyz1(), radius, outPoint);
}

void NpcComponent::steer(const Vector4& position, float& outX, float& outZ)
{
	outX = outZ = 0.0f;
	if (!m_pathQuery)
		return;

	Vector4 moveTo;
	if (!m_pathQuery->update(position, moveTo, 0.5f))
		return;

	const float dx = moveTo.x() - position.x();
	const float dz = moveTo.z() - position.z();
	const float len = std::sqrt(dx * dx + dz * dz);
	if (len > 0.01f)
	{
		outX = dx / len;
		outZ = dz / len;
	}
}

void NpcComponent::dropPath()
{
	m_pathQuery = nullptr;
}

void NpcComponent::onMesh(const Vector4& position, float vx, float vz, float& outVx, float& outVz) const
{
	outVx = vx;
	outVz = vz;

	const float v = std::sqrt(vx * vx + vz * vz);
	if (!m_pathQuery || v < 0.001f)
		return;

	const float px = position.x();
	const float pz = position.z();
	const float k = c_navProbe / v;
	Vector4 p;
	if (!m_pathQuery->constrain(position, Vector4(px + vx * k, position.y(), pz + vz * k, 1.0f), p))
		return;

	const float s = v / c_navProbe;
	outVx = (p.x() - px) * s;
	outVz = (p.z() - pz) * s;
}

bool NpcComponent::drive(const Vector4& position, const Vector4& playerPosition, float targetX, float targetZ, float speed, const Vector4* face, float faceRange, world::Entity* engaged, float deltaTime, bool& outMoving)
{
	outMoving = false;

	const float px = position.x();
	const float py = position.y();
	const float pz = position.z();
	const float qx = playerPosition.x();
	const float qz = playerPosition.z();

	float toX = 0.0f, toY = 0.0f, toZ = 0.0f;
	if (face)
	{
		toX = face->x() - px;
		toY = face->y() - py;
		toZ = face->z() - pz;
	}

	// Up close to a character it is fighting: straight at it, rather than along a stale path.
	bool duel = false;
	if (engaged && face)
	{
		const float al = std::sqrt(toX * toX + toZ * toZ);
		if (al > 0.001f && al < faceRange)
		{
			targetX = toX / al;
			targetZ = toZ / al;
			duel = true;
		}
	}

	// Push away from nearby living characters, measured in three axes so a ledge above is no part of the crowd.
	float sepX = 0.0f, sepZ = 0.0f;
	for (const auto& member : m_npcWorld->getCrowd())
	{
		const float ax = px - member.position.x();
		if (ax >= c_crowdRange || ax <= -c_crowdRange)
			continue;
		const float az = pz - member.position.z();
		const float ay = py - member.position.y();
		if (ax * ax + az * az + ay * ay > c_crowdRange * c_crowdRange || member.entity == m_owner || (member.npc && member.npc->isDead()))
			continue;
		const float radius = (member.entity == engaged) ? m_playerSpace : m_avoidRadius;
		const float d = std::sqrt(ax * ax + az * az);
		if (d > 0.001f && d < radius)
		{
			const float w = (radius - d) / radius;
			sepX += (ax / d) * w;
			sepZ += (az / d) * w;
		}
	}

	// Keep out of the player, but only just.
	{
		const float ax = px - qx;
		const float az = pz - qz;
		const float d = std::sqrt(ax * ax + az * az);
		if (d > 0.001f && d < m_playerSpace)
		{
			const float w = (m_playerSpace - d) / m_playerSpace;
			sepX += (ax / d) * w;
			sepZ += (az / d) * w;
		}
	}

	targetX += sepX * m_separation;
	targetZ += sepZ * m_separation;
	float tl = std::sqrt(targetX * targetX + targetZ * targetZ);
	if (tl > 0.001f)
	{
		targetX /= tl;
		targetZ /= tl;
	}
	else
	{
		targetX = 0.0f;
		targetZ = 0.0f;
	}

	// Round the first pushable prop in the way rather than through it; jointed ones, such as doors, are pushed open.
	physics::PhysicsManager* physicsManager = m_npcWorld->getPhysicsManager();
	if (tl > 0.001f && m_propAvoid > 0.0f && m_propRange > 0.0f && physicsManager)
	{
		RefArray< physics::Body > props;
		physicsManager->querySphere(position, m_propRange + c_propClearance, physics::QueryFilter(c_collisionPushable), physics::PhysicsManager::QtDynamic, props);

		float nearest = m_propRange;
		float dodge = 0.0f;
		float side = 0.0f;
		for (auto prop : props)
		{
			auto entity = dynamic_type_cast< world::Entity* >(prop->getOwner());
			if (!entity || entity->getComponent< physics::JointComponent >())
				continue;

			const Aabb3 bounds = entity->getBoundingBox();
			if (bounds.empty())
				continue;

			// Clearance-expanded bounds measured along the steering (f), across it (l) and up (y).
			Vector4 corners[8];
			bounds.expand(Scalar(c_propClearance)).getExtents(corners);
			const Transform transform = prop->getTransform();
			float f0 = std::numeric_limits< float >::max(), f1 = -f0;
			float l0 = f0, l1 = -f0;
			float y0 = f0, y1 = -f0;
			for (const auto& corner : corners)
			{
				const Vector4 c = transform * corner;
				const float rx = c.x() - px;
				const float rz = c.z() - pz;
				const float f = rx * targetX + rz * targetZ;
				const float l = rx * targetZ - rz * targetX;
				f0 = std::min(f0, f);
				f1 = std::max(f1, f);
				l0 = std::min(l0, l);
				l1 = std::max(l1, l);
				y0 = std::min(y0, (float)c.y());
				y1 = std::max(y1, (float)c.y());
			}
			if (f1 <= 0.0f || f0 >= nearest || l0 >= 0.0f || l1 <= 0.0f || y1 <= py || y0 >= py + c_propHeight)
				continue;

			// Out by the nearer side, harder the closer it is and the more squarely it is met.
			nearest = f0;
			side = (l1 < -l0) ? 1.0f : -1.0f;
			dodge = (1.0f - std::max(f0, 0.0f) / m_propRange) * std::min(l1, -l0) / ((l1 - l0) * 0.5f);
		}

		if (dodge > 0.0f)
		{
			const float k = side * dodge * m_propAvoid;
			const float ax = targetX + targetZ * k;
			const float az = targetZ - targetX * k;
			const float al = std::sqrt(ax * ax + az * az);
			targetX = ax / al;
			targetZ = az / al;
		}
	}

	// Drift off the steering in a slow random walk, so a crowd in a tight space does not settle into circling.
	/*
	Causing too much visible jitter; should use a smooth random instead...
	const bool anySeparation = (std::abs(sepX) + std::abs(sepZ)) > FUZZY_EPSILON;
	if (anySeparation && m_wanderAngle > 0.0f && m_wanderTime > 0.0f)
	{
		const float noise = (m_random.nextFloat() * 2.0f - 1.0f) * 1.7320508f;
		m_wander += -m_wander * deltaTime / m_wanderTime + m_wanderAngle * std::sqrt(2.0f * deltaTime / m_wanderTime) * noise;
		if (!duel && tl > 0.001f)
		{
			const float c = std::cos(m_wander);
			const float s = std::sin(m_wander);
			const float wx = targetX * c + targetZ * s;
			targetZ = targetZ * c - targetX * s;
			targetX = wx;
		}
	}
	*/

	// Inside the personal space of the player, or of a character it is fighting, the inward part of the
	// steering is removed outright; characters pass through each other, so nothing else keeps them apart.
	float depth = 0.0f;
	float outX = 0.0f, outZ = 0.0f;
	const auto keepOut = [&](float ox, float oz, float coincident)
	{
		const float od = std::sqrt(ox * ox + oz * oz);
		if (od <= 0.001f)
		{
			if (m_overlapSpace > depth)
			{
				depth = m_overlapSpace;
				outX = std::sin(m_heading) * coincident;
				outZ = std::cos(m_heading) * coincident;
			}
			return;
		}
		if (od >= m_personalSpace)
			return;

		const float nx = ox / od;
		const float nz = oz / od;
		if (od < m_overlapSpace && m_overlapSpace - od > depth)
		{
			depth = m_overlapSpace - od;
			outX = nx;
			outZ = nz;
		}

		const float inward = -(targetX * nx + targetZ * nz);
		if (inward > 0.0f)
		{
			targetX += nx * inward;
			targetZ += nz * inward;
			const float dl = std::sqrt(targetX * targetX + targetZ * targetZ);
			if (dl > 0.001f)
			{
				targetX /= dl;
				targetZ /= dl;
			}
			else
				tl = 0.0f;
		}
	};
	keepOut(px - qx, pz - qz, 1.0f);
	if (engaged && engaged != m_player)
	{
		// Right on top of its foe it backs off, rather than through and out the far side.
		const Vector4 foe = positionOf(engaged);
		keepOut(px - foe.x(), pz - foe.z(), -1.0f);
	}

	// Face the steering, or what it is after once that is within reach.
	float faceX = targetX, faceZ = targetZ;
	bool facing = false;
	if (face && toX * toX + toY * toY + toZ * toZ < faceRange * faceRange)
	{
		const float al = std::sqrt(toX * toX + toZ * toZ);
		if (al > 0.001f)
		{
			faceX = toX / al;
			faceZ = toZ / al;
			facing = true;
		}
	}
	const float fl = std::sqrt(faceX * faceX + faceZ * faceZ);

	// Turn at a limited rate, the shortest way round; quicker squaring up to a foe in a duel.
	bool squaring = false;
	if (fl > 0.001f)
	{
		const float desired = std::atan2(faceX, faceZ);
		float delta = wrapAngle(desired - m_heading);
		const bool dueling = duel && facing;
		const float rate = dueling ? m_duelTurnRate : (facing ? m_faceTurnRate : m_turnRate);
		const float maxStep = rate * deltaTime;
		const float turned = clamp(delta, -maxStep, maxStep);
		m_heading += turned;

		// Still out of line with the foe: turn where it stands rather than run an arc round it.
		squaring = dueling && m_duelArc > 0.0f && std::abs(delta - turned) > m_duelArc;
	}

	const float fx = std::sin(m_heading);
	const float fz = std::cos(m_heading);
	m_character->setHeadAngle(m_heading);

	// Freshly spawned: keep turning but take no step, and leave the graph in its stand-up state
	// until that has played through.
	if (m_rising)
	{
		// Not evaluated yet, or still in the state it starts in.
		const animation::RtStateNode* root = m_pose ? m_pose->getRootState() : nullptr;
		const animation::RtStateNode* current = m_pose ? m_pose->getCurrentState() : nullptr;
		if (root && (!current || current == root))
			return false;
		m_rising = false;
	}

	// Nothing carried over in a duel, or the two orbit each other.
	if (duel)
	{
		const Vector4 velocity = m_character->getVelocity();
		m_character->setVelocity(Vector4(0.0f, velocity.y(), 0.0f, 0.0f));
	}

	if (depth > 0.0f)
	{
		// Sharing a space with the player: straight out of it before anything else.
		float back = std::min(depth * m_pushOutGain, m_pushOutMax);
		if (back > speed)
			setMaxVelocity(back);
		float vx, vz;
		onMesh(position, outX * back, outZ * back, vx, vz);
		m_character->move(Vector4(vx, 0.0f, vz, 0.0f), false);
		outMoving = true;
	}
	else if (tl > 0.001f && !squaring)
	{
		// A turning character keeps some ground going by, unless what it faces is a target.
		float align = fx * targetX + fz * targetZ;
		if (!facing && align < m_turnCreep)
			align = m_turnCreep;

		if (align > 0.05f)
		{
			const float step = speed * align;
			float vx, vz;
			onMesh(position, fx * step, fz * step, vx, vz);
			const Vector4 walked(vx, 0.0f, vz, 0.0f);
			m_character->move(walked, false);
			m_coastStep = walked;
			m_haveCoastStep = true;
			outMoving = vx * vx + vz * vz > (step * 0.2f) * (step * 0.2f);
		}
	}
	return true;
}

void NpcComponent::poseState(Pose pose)
{
	if (!m_pose)
		return;

	if (m_poseWritten)
	{
		if (m_poseNow == pose)
			return;
		if (m_poseNow != Pose::None)
			m_pose->setParameterValue(c_handlePoses[(int32_t)m_poseNow], false);
		if (pose != Pose::None)
			m_pose->setParameterValue(c_handlePoses[(int32_t)pose], true);
	}
	else
	{
		for (int32_t i = 0; i < (int32_t)sizeof_array(c_handlePoses); ++i)
			m_pose->setParameterValue(c_handlePoses[i], i == (int32_t)pose);
		m_poseWritten = true;
	}
	m_poseNow = pose;
}

void NpcComponent::poseWork(bool work)
{
	const int32_t on = work ? 1 : 0;
	if (m_pose && m_workNow != on)
	{
		m_pose->setParameterValue(c_handleWork, work);
		m_workNow = on;
	}
}

void NpcComponent::applyRootMotion(float deltaTime)
{
	if (!m_skeleton)
		m_skeleton = m_owner->getComponent< animation::SkeletonComponent >();
	if (!m_skeleton || !m_character)
		return;

	const Transform delta = m_skeleton->consumeRootMotion();
	const float turn = delta.rotation().toEulerAngles().x();
	const float tx = delta.translation().x();
	const float tz = delta.translation().z();
	if (std::abs(turn) < 0.00001f && tx * tx + tz * tz < 0.0000001f)
		return;

	// Travel is in the character's frame before this delta's turn; it replaces the horizontal velocity.
	const float h = m_heading;
	if (deltaTime > 0.0f)
	{
		const float c = std::cos(h);
		const float s = std::sin(h);
		const float vx = (tx * c + tz * s) / deltaTime;
		const float vz = (-tx * s + tz * c) / deltaTime;
		const Vector4 velocity = m_character->getVelocity();
		m_character->setVelocity(Vector4(0.0f, velocity.y(), 0.0f, 0.0f));
		const float current = (m_maxVelocity >= 0.0f) ? m_maxVelocity : m_character->getMaxVelocity();
		setMaxVelocity(std::max(current, std::sqrt(vx * vx + vz * vz)));
		m_character->move(Vector4(vx, 0.0f, vz, 0.0f), false);
	}
	m_heading = h + turn;
	m_character->setHeadAngle(m_heading);
}

bool NpcComponent::gait(const Vector4& position, float deltaTime, bool driving)
{
	const bool hadLast = m_haveGaitPos;
	const Vector4 last = m_gaitPos;
	m_gaitPos = position;
	m_haveGaitPos = true;
	if (!hadLast || deltaTime <= 0.0f)
		return m_gaitMoving;

	const float dx = position.x() - last.x();
	const float dz = position.z() - last.z();
	const float v = std::sqrt(dx * dx + dz * dz) / deltaTime;
	const float k = std::min(1.0f, deltaTime * (driving ? m_gaitSmooth : m_gaitSmoothStop));
	m_gaitSpeed += (v - m_gaitSpeed) * k;
	m_gaitMoving = m_gaitSpeed > (m_gaitMoving ? m_gaitStop : m_gaitStart);
	return m_gaitMoving;
}

bool NpcComponent::sees(const Vector4& from, const Vector4& to) const
{
	physics::PhysicsManager* physicsManager = m_npcWorld->getPhysicsManager();
	if (!physicsManager)
		return true;

	const Vector4 e = from.xyz1() + c_sightEye;
	const Vector4 t = to.xyz1() + c_sightChest;
	const Vector4 r = t - e;
	const float rl = r.length();
	if (rl <= 0.01f)
		return true;

	physics::QueryResult result;
	if (!physicsManager->queryRay(e, r / Scalar(rl), rl, physics::QueryFilter(c_collisionDefault), true, result))
		return true;
	return result.distance >= rl - 0.8f;
}

bool NpcComponent::alive(world::Entity* entity) const
{
	if (!entity)
		return false;
	const NpcComponent* npc = entity->getComponent< NpcComponent >();
	return npc != nullptr && !npc->isDead();
}

bool NpcComponent::standing(world::Entity* entity) const
{
	if (!entity)
		return false;
	if (entity == m_player)
		return true;
	return alive(entity);
}

float NpcComponent::threatOf(world::Entity* other) const
{
	if (other && other != m_player)
	{
		if (NpcComponent* npc = other->getComponent< NpcComponent >())
		{
			const auto it = m_threatWeight.find(npc->m_faction);
			if (it != m_threatWeight.end())
				return it->second;
		}
	}
	return m_threatPer;
}

world::Entity* NpcComponent::nearestHated(const Vector4& position, float range, bool placedOnly, float countRange, float& outDistance, float& outThreat)
{
	world::Entity* best = nullptr;
	float bestD = range;
	float threat = 0.0f;

	const float px = position.x();
	const float py = position.y();
	const float pz = position.z();
	const float near2 = countRange * countRange;

	for (const auto& member : m_npcWorld->getCrowd())
	{
		if (placedOnly && !member.placed)
			continue;

		const float dx = member.position.x() - px;
		const float dy = member.position.y() - py;
		const float dz = member.position.z() - pz;
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 > range * range || member.entity == m_owner || !member.npc || member.npc->isDead())
			continue;

		const bool grudge = std::find(m_grudges.begin(), m_grudges.end(), member.entity) != m_grudges.end();
		if (!grudge && m_hated.find(member.npc->m_faction) == m_hated.end())
			continue;

		if (d2 < near2)
			threat += threatOf(member.entity);

		const float d = std::sqrt(d2);
		if (d < bestD)
		{
			best = member.entity;
			bestD = d;
		}
	}

	outDistance = bestD;
	outThreat = threat;
	return best;
}

bool NpcComponent::route()
{
	if (m_route)
		return true;
	if (m_routeId.isNull() || m_routeMissing)
		return false;

	RouteComponent* route = m_npcWorld->findRoute(m_routeId);
	if (!route || route->getPoints().empty())
	{
		log::warning << L"Npc: no route " << m_routeId.format() << Endl;
		m_routeMissing = true;
		return false;
	}

	if (route->getMode() == RouteMode::Enclosure && route->getPoints().size() < 3)
	{
		log::warning << L"Npc: enclosure " << m_routeId.format() << L" needs at least three points" << Endl;
		m_routeMissing = true;
		return false;
	}

	m_route = route;
	m_routeDir = 1;
	m_routeWait = 0.0f;
	m_haveRoutePoint = false;

	// Joined at the waypoint nearest where the character stands.
	const AlignedVector< Vector4 >& points = route->getPoints();
	const Vector4 position = m_owner->getTransform().translation().xyz1();
	float bestD = std::numeric_limits< float >::max();
	m_routeIndex = 0;
	for (int32_t i = 0; i < (int32_t)points.size(); ++i)
	{
		const float d = (points[i] - position).length();
		if (d < bestD)
		{
			bestD = d;
			m_routeIndex = i;
		}
	}
	return true;
}

void NpcComponent::routeNext(int32_t& index, int32_t& dir) const
{
	const int32_t n = (int32_t)m_route->getPoints().size();
	if (n <= 1)
		return;

	if (m_route->getLoop())
		index = (index + 1) % n;
	else
	{
		int32_t next = index + dir;
		if (next < 0 || next >= n)
		{
			dir = -dir;
			next = index + dir;
		}
		index = next;
	}
}

void NpcComponent::routeRejoin(const Vector4& position)
{
	// Back on the nearest road, carrying on the way it was going.
	if (m_road >= 0)
	{
		const auto& points = m_npcWorld->getRoads()->getRoads()[m_road].points;
		const int32_t last = (int32_t)points.size() - 1;
		const Vector4 along = points[clamp(m_roadAt + m_roadDir, 0, last)] - points[clamp(m_roadAt - m_roadDir, 0, last)];
		roadJoin(position, along.x(), along.z());
		return;
	}

	if (!m_route)
		return;

	// Anywhere in an enclosure will do; a fresh spot from wherever it ended up, without a pause first.
	if (m_route->getMode() == RouteMode::Enclosure)
	{
		m_haveRoutePoint = false;
		m_routeWait = 0.0f;
		return;
	}

	const AlignedVector< Vector4 >& points = m_route->getPoints();
	const int32_t n = (int32_t)points.size();
	if (n <= 1)
		return;

	// The leg it was walking when called away; none before the first waypoint it joined at.
	int32_t from = m_routeIndex;
	if (m_route->getLoop())
		from = (m_routeIndex + n - 1) % n;
	else if (m_routeIndex - m_routeDir >= 0 && m_routeIndex - m_routeDir < n)
		from = m_routeIndex - m_routeDir;
	float best = legDistanceXZ(position, points[from], points[m_routeIndex]);

	// On along the legs ahead while they come closer; the first that does not ends it, so a route
	// folding back past where it stands is not cut short.
	int32_t index = m_routeIndex;
	int32_t dir = m_routeDir;
	for (int32_t i = 0; i < n; ++i)
	{
		int32_t nextIndex = index;
		int32_t nextDir = dir;
		routeNext(nextIndex, nextDir);

		const float d = legDistanceXZ(position, points[index], points[nextIndex]);
		if (d >= best)
			break;

		best = d;
		index = nextIndex;
		dir = nextDir;
	}

	// What was left of a pause is not stood out wherever it ended up.
	m_routeIndex = index;
	m_routeDir = dir;
	m_routeWait = 0.0f;
}

Vector4 NpcComponent::routeStep(const Vector4& position, float deltaTime, bool& outWaiting)
{
	if (m_route->getMode() == RouteMode::Enclosure)
		return enclosureStep(position, deltaTime, outWaiting);

	const AlignedVector< Vector4 >& points = m_route->getPoints();
	if (m_routeWait > 0.0f)
	{
		m_routeWait -= deltaTime;
		outWaiting = true;
		return points[m_routeIndex];
	}

	const Vector4& p = points[m_routeIndex];
	const float dx = p.x() - position.x();
	const float dz = p.z() - position.z();
	if (dx * dx + dz * dz > m_arrive * m_arrive)
	{
		outWaiting = false;
		return p;
	}

	routeNext(m_routeIndex, m_routeDir);

	// Drawn per character, so two sharing a route fall out of step.
	m_routeWait = m_route->getPause() * (0.6f + m_random.nextFloat() * 0.8f);
	dropPath();
	m_repathTimer = 0.0f;
	outWaiting = m_routeWait > 0.0f;
	return points[m_routeIndex];
}

Vector4 NpcComponent::enclosureStep(const Vector4& position, float deltaTime, bool& outWaiting)
{
	if (m_routeWait > 0.0f)
	{
		m_routeWait -= deltaTime;
		outWaiting = true;
		return m_routePoint;
	}

	// On to the spot until there, or until it has been at it so long it is likely out of reach.
	const bool hadPoint = m_haveRoutePoint;
	if (m_haveRoutePoint)
	{
		m_routeGiveUp -= deltaTime;
		const float dx = m_routePoint.x() - position.x();
		const float dz = m_routePoint.z() - position.z();
		if (dx * dx + dz * dz > m_arrive * m_arrive && m_routeGiveUp > 0.0f)
		{
			outWaiting = false;
			return m_routePoint;
		}
	}

	m_haveRoutePoint = enclosurePoint(position, m_routePoint);
	if (!m_haveRoutePoint)
	{
		// Asked again in a while rather than every frame.
		m_routeWait = 1.0f;
		outWaiting = true;
		return position;
	}

	const float dx = m_routePoint.x() - position.x();
	const float dz = m_routePoint.z() - position.z();
	m_routeGiveUp = 10.0f + 3.0f * std::sqrt(dx * dx + dz * dz) / std::max(m_walkSpeed, 0.1f);

	// Not paused before the first spot, as it has only just come to the enclosure.
	m_routeWait = hadPoint ? m_route->getPause() * (0.6f + m_random.nextFloat() * 0.8f) : 0.0f;
	dropPath();
	m_repathTimer = 0.0f;
	outWaiting = m_routeWait > 0.0f;
	return m_routePoint;
}

bool NpcComponent::enclosurePoint(const Vector4& position, Vector4& outPoint)
{
	for (int32_t i = 0; i < 8; ++i)
	{
		float x, z;
		if (!m_route->pickInside(m_random, x, z))
			return false;

		Vector4 point;
		if (!m_navMesh->findClosestPointXZ(Vector4(x, position.y(), z, 1.0f), 0.5f, point))
			continue;

		// Snapped onto the mesh it might have left the outline; or be up on a tree's crown, which
		// the mesh covers too but which no one walks to.
		if (!m_route->inside(point.x(), point.z()))
			continue;
		if (point.y() < m_route->getMinY() - 5.0f || point.y() > m_route->getMaxY() + 5.0f)
			continue;

		outPoint = point;
		return true;
	}
	return false;
}

bool NpcComponent::roadJoin(const Vector4& position, float dirX, float dirZ)
{
	const RoadNetwork* roads = m_npcWorld->getRoads();
	int32_t road, point;
	if (!roads || !roads->findNearest(position, road, point))
		return false;

	const auto& points = roads->getRoads()[road].points;
	const int32_t last = (int32_t)points.size() - 1;
	const Vector4 along = points[std::min(point + 1, last)] - points[std::max(point - 1, 0)];
	m_road = road;
	m_roadDir = (along.x() * dirX + along.z() * dirZ >= 0.0f) ? 1 : -1;
	m_roadAt = point;
	m_routeWait = 0.0f;
	return true;
}

Vector4 NpcComponent::roadStep(const Vector4& position, float deltaTime, bool& outWaiting)
{
	const RoadNetwork* roads = m_npcWorld->getRoads();
	if (m_routeWait > 0.0f)
	{
		m_routeWait -= deltaTime;
		outWaiting = true;
		return roads->getRoads()[m_road].points[m_roadAt];
	}

	// The point walked to is kept a stretch ahead; on to another road at a junction, back again at the end of a dead end.
	outWaiting = false;
	for (int32_t i = 0; i < c_roadSteps; ++i)
	{
		const RoadNetwork::Road& road = roads->getRoads()[m_road];
		const Vector4& p = road.points[m_roadAt];
		const float dx = p.x() - position.x();
		const float dz = p.z() - position.z();
		const float d2 = dx * dx + dz * dz;
		if (d2 > m_roadAhead * m_roadAhead)
			break;

		const int32_t next = m_roadAt + m_roadDir;
		if (next >= 0 && next < (int32_t)road.points.size())
		{
			m_roadAt = next;
			continue;
		}

		int32_t nextRoad, nextDir;
		roads->pickRoad((m_roadDir > 0) ? road.to : road.from, m_road, m_random, nextRoad, nextDir);
		if (nextRoad == m_road)
		{
			if (d2 > m_arrive * m_arrive)
				break;

			// Drawn per character, so two at the same end fall out of step.
			m_roadDir = nextDir;
			m_routeWait = m_roadPause * (0.6f + m_random.nextFloat() * 0.8f);
			dropPath();
			m_repathTimer = 0.0f;
			outWaiting = m_routeWait > 0.0f;
			return p;
		}

		m_road = nextRoad;
		m_roadDir = nextDir;
		m_roadAt = (nextDir > 0) ? 0 : (int32_t)roads->getRoads()[nextRoad].points.size() - 1;
	}
	return roads->getRoads()[m_road].points[m_roadAt];
}

void NpcComponent::strike(world::Entity* target, float deltaTime)
{
	if (target == m_player)
	{
		m_npcWorld->hurtPlayer(m_strikeDamage / m_strikeInterval * deltaTime);
		return;
	}
	m_strikeTimer -= deltaTime;
	if (m_strikeTimer > 0.0f)
		return;
	m_strikeTimer = m_strikeInterval;
	blow(target);
}

void NpcComponent::blow(world::Entity* target)
{
	const Vector4 at = positionOf(target) + c_blowHeight;
	m_npcWorld->damage(target, m_strikeDamage, at, m_owner);
}

const IPropertyValue* NpcComponent::settingValue(const PropertyGroup* group, const std::wstring& name)
{
	return group ? group->getProperty(name) : nullptr;
}

const PropertyGroup* NpcComponent::settingGroup(const PropertyGroup* group, const std::wstring& name)
{
	return dynamic_type_cast< const PropertyGroup* >(settingValue(group, name));
}

float NpcComponent::settingNumber(const PropertyGroup* group, const std::wstring& name, float defaultValue)
{
	float number;
	return numberOf(settingValue(group, name), number) ? number : defaultValue;
}

std::wstring NpcComponent::settingString(const PropertyGroup* group, const std::wstring& name, const std::wstring& defaultValue)
{
	auto value = dynamic_type_cast< const PropertyString* >(settingValue(group, name));
	return value ? PropertyString::get(value) : defaultValue;
}

float NpcComponent::statNumber(const PropertyGroup* npc, const std::wstring& name) const
{
	const float defaultValue = settingNumber(settingGroup(npc, L"defaults"), name, 0.0f);
	const PropertyGroup* tune = settingGroup(settingGroup(npc, L"classes"), m_class);
	return settingNumber(tune, name, defaultValue);
}

std::wstring NpcComponent::statString(const PropertyGroup* npc, const std::wstring& name) const
{
	const std::wstring defaultValue = settingString(settingGroup(npc, L"defaults"), name, L"");
	const PropertyGroup* tune = settingGroup(settingGroup(npc, L"classes"), m_class);
	return settingString(tune, name, defaultValue);
}

}
