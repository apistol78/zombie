/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Npc/TravellerWorldComponent.h"

#include "Core/Math/MathUtils.h"
#include "Core/Math/Quaternion.h"
#include "Core/Math/Transform.h"
#include "Core/Thread/Job.h"
#include "Core/Thread/JobManager.h"
#include "Npc/NpcComponent.h"
#include "Npc/NpcWorldComponent.h"
#include "Npc/RoadNetwork.h"
#include "Npc/TravellerWorldComponentData.h"
#include "World/Entity.h"
#include "World/EntityData.h"
#include "World/IEntityBuilder.h"
#include "World/World.h"

#include <cmath>

namespace zombie
{
	namespace
	{

// A character is stood this far above the road, as the heights of the road are coarse.
const Vector4 c_lift(0.0f, 0.5f, 0.0f, 0.0f);

// Most points an unseen traveller passes in one update.
const int32_t c_walkSteps = 64;

float distanceXZ(const Vector4& a, const Vector4& b)
{
	const float dx = a.x() - b.x();
	const float dz = a.z() - b.z();
	return std::sqrt(dx * dx + dz * dz);
}

	}

T_IMPLEMENT_RTTI_CLASS(L"zombie.TravellerWorldComponent", TravellerWorldComponent, world::IWorldComponent)

TravellerWorldComponent::TravellerWorldComponent(const world::IEntityBuilder* entityBuilder, const RefArray< const world::EntityData >& prefabs, const TravellerWorldComponentData* data)
:	m_entityBuilder(entityBuilder)
,	m_prefabs(prefabs)
,	m_data(data)
,	m_random((uint32_t)((uintptr_t)this >> 4))
{
}

void TravellerWorldComponent::destroy()
{
	// Characters in the world are destroyed by the world; only one being created remains.
	if (m_job)
	{
		m_job->wait();
		m_job = nullptr;
	}
	if (m_created)
	{
		m_created->destroy();
		m_created = nullptr;
	}
	m_travellers.clear();
	m_prefabs.clear();
	m_entityBuilder = nullptr;
	m_data = nullptr;
	m_world = nullptr;
}

void TravellerWorldComponent::setWorld(world::World* world)
{
	m_world = world;
}

void TravellerWorldComponent::update(const world::UpdateParams& update)
{
	NpcWorldComponent* npcWorld = m_world ? m_world->getComponent< NpcWorldComponent >() : nullptr;
	const RoadNetwork* roads = npcWorld ? npcWorld->getRoads() : nullptr;
	world::Entity* player = npcWorld ? npcWorld->getPlayer() : nullptr;
	if (!roads || roads->getRoads().empty() || m_prefabs.empty() || !player)
		return;

	if (m_travellers.empty())
	{
		m_travellers.resize(m_data->getCount());
		for (auto& traveller : m_travellers)
			scatter(traveller, roads, nullptr);
	}

	if (npcWorld->getFrozen() || npcWorld->inCutscene())
		return;

	const Vector4 playerPosition = player->getTransform().translation().xyz1();
	collect(roads, playerPosition);

	int32_t near = 0;
	int32_t nearest = -1;
	float nearestDistance = m_data->getNearRange();
	for (int32_t i = 0; i < (int32_t)m_travellers.size(); ++i)
	{
		Traveller& traveller = m_travellers[i];
		if (traveller.entity)
		{
			// A traveller killed is gone, its body left to the stage; another sets off far away.
			NpcComponent* npc = traveller.entity->getComponent< NpcComponent >();
			if (!npc || npc->isDead())
			{
				traveller.entity = nullptr;
				scatter(traveller, roads, &playerPosition);
				continue;
			}

			// Far off, it travels on unseen from where it was going.
			if (distanceXZ(traveller.entity->getTransform().translation(), playerPosition) > m_data->getFarRange())
			{
				int32_t road, at, dir;
				if (npc->getRoad(road, at, dir))
				{
					traveller.road = road;
					traveller.at = at;
					traveller.dir = dir;
					traveller.along = 0.0f;
				}
				m_world->removeEntity(traveller.entity);
				traveller.entity->destroy();
				traveller.entity = nullptr;
			}
			else
				++near;
			continue;
		}

		walk(traveller, roads, m_data->getSpeed() * (float)update.deltaTime);

		const float distance = distanceXZ(position(traveller, roads), playerPosition);
		if (i != m_creating && distance < nearestDistance)
		{
			nearestDistance = distance;
			nearest = i;
		}
	}

	// One character is created at a time, in the background, for the nearest traveller within reach.
	if (!m_job && nearest >= 0 && near < m_data->getMaxNear())
	{
		const world::EntityData* prefab = m_prefabs[m_travellers[nearest].prefab];
		m_creating = nearest;
		m_job = JobManager::getInstance().add([this, prefab]() {
			m_created = m_entityBuilder->create(prefab);
		});
	}
}

void TravellerWorldComponent::scatter(Traveller& traveller, const RoadNetwork* roads, const Vector4* player)
{
	int32_t total = 0;
	for (const auto& road : roads->getRoads())
		total += (int32_t)road.points.size();

	for (int32_t attempt = 0; attempt < 8; ++attempt)
	{
		int32_t pick = (int32_t)(m_random.next() % (uint32_t)total);
		int32_t road = 0;
		while (pick >= (int32_t)roads->getRoads()[road].points.size())
			pick -= (int32_t)roads->getRoads()[road++].points.size();

		traveller.road = road;
		traveller.at = pick;
		traveller.dir = (m_random.next() & 1) ? 1 : -1;
		traveller.along = 0.0f;
		if (!player || distanceXZ(position(traveller, roads), *player) > m_data->getFarRange())
			break;
	}

	traveller.prefab = (int32_t)(m_random.next() % (uint32_t)m_prefabs.size());
}

void TravellerWorldComponent::walk(Traveller& traveller, const RoadNetwork* roads, float distance)
{
	for (int32_t i = 0; i < c_walkSteps && distance > 0.0f; ++i)
	{
		const RoadNetwork::Road& road = roads->getRoads()[traveller.road];
		const int32_t next = traveller.at + traveller.dir;

		// On to another road at the end of one, or back again at the end of a dead end.
		if (next < 0 || next >= (int32_t)road.points.size())
		{
			int32_t nextRoad, nextDir;
			roads->pickRoad((traveller.dir > 0) ? road.to : road.from, traveller.road, m_random, nextRoad, nextDir);
			traveller.road = nextRoad;
			traveller.dir = nextDir;
			traveller.at = (nextDir > 0) ? 0 : (int32_t)roads->getRoads()[nextRoad].points.size() - 1;
			traveller.along = 0.0f;
			continue;
		}

		const float length = distanceXZ(road.points[next], road.points[traveller.at]);
		const float left = length * (1.0f - traveller.along);
		if (distance < left)
		{
			traveller.along += distance / length;
			return;
		}

		distance -= left;
		traveller.at = next;
		traveller.along = 0.0f;
	}
}

Vector4 TravellerWorldComponent::position(const Traveller& traveller, const RoadNetwork* roads) const
{
	const auto& points = roads->getRoads()[traveller.road].points;
	const int32_t next = clamp(traveller.at + traveller.dir, 0, (int32_t)points.size() - 1);
	return lerp(points[traveller.at], points[next], Scalar(traveller.along));
}

void TravellerWorldComponent::collect(const RoadNetwork* roads, const Vector4& player)
{
	if (!m_job || !m_job->wait(0))
		return;

	m_job = nullptr;
	Ref< world::Entity > entity = m_created;
	m_created = nullptr;
	Traveller& traveller = m_travellers[m_creating];
	m_creating = -1;
	if (!entity)
		return;

	const Vector4 at = position(traveller, roads);
	NpcComponent* npc = entity->getComponent< NpcComponent >();
	if (!npc || distanceXZ(at, player) > m_data->getFarRange())
	{
		entity->destroy();
		return;
	}

	// Stood on the road, facing the way it travels.
	const auto& points = roads->getRoads()[traveller.road].points;
	const Vector4 ahead = points[clamp(traveller.at + traveller.dir, 0, (int32_t)points.size() - 1)] - points[traveller.at];
	const float yaw = std::atan2(ahead.x(), ahead.z());
	m_world->addEntity(entity);
	entity->setTransform(Transform(at + c_lift, Quaternion::fromEulerAngles(yaw, 0.0f, 0.0f)));
	npc->travel(traveller.road, traveller.at, traveller.dir);
	traveller.entity = entity;
}

}
