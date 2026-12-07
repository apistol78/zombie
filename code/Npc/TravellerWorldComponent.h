/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Containers/AlignedVector.h"
#include "Core/Math/Random.h"
#include "Core/Math/Vector4.h"
#include "Core/Ref.h"
#include "Core/RefArray.h"
#include "World/IWorldComponent.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_NATIVE_SHARED_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor
{

class Job;

}

namespace traktor::world
{

class Entity;
class EntityData;
class IEntityBuilder;

}

namespace zombie
{

using namespace traktor;

class RoadNetwork;
class TravellerWorldComponentData;

/*! Travellers on the roads of the world.
 * \ingroup Zombie
 *
 * Unseen travellers walk the roads of the characters' world. One near the player
 * becomes a character, created in the background, which travels on from where it was;
 * a character far from the player goes back to travelling unseen.
 */
class T_DLLCLASS TravellerWorldComponent : public world::IWorldComponent
{
	T_RTTI_CLASS;

public:
	explicit TravellerWorldComponent(const world::IEntityBuilder* entityBuilder, const RefArray< const world::EntityData >& prefabs, const TravellerWorldComponentData* data);

	virtual void destroy() override final;

	virtual void setWorld(world::World* world) override final;

	virtual void update(const world::UpdateParams& update) override final;

private:
	struct Traveller
	{
		int32_t prefab = 0;
		int32_t road = 0;
		int32_t at = 0;					//!< Point last passed.
		int32_t dir = 1;
		float along = 0.0f;				//!< How far on towards the next point, 0 to 1.
		Ref< world::Entity > entity;	//!< Character while near the player.
	};

	Ref< const world::IEntityBuilder > m_entityBuilder;
	RefArray< const world::EntityData > m_prefabs;
	Ref< const TravellerWorldComponentData > m_data;
	world::World* m_world = nullptr;
	Random m_random;
	AlignedVector< Traveller > m_travellers;
	Ref< Job > m_job;
	int32_t m_creating = -1;			//!< Traveller whose character the job creates.
	Ref< world::Entity > m_created;

	/*! Somewhere on the roads, spread by length; beyond far range of player if given. */
	void scatter(Traveller& traveller, const RoadNetwork* roads, const Vector4* player);

	/*! An unseen traveller walks distance along the roads. */
	void walk(Traveller& traveller, const RoadNetwork* roads, float distance);

	Vector4 position(const Traveller& traveller, const RoadNetwork* roads) const;

	/*! The character the job created goes into the world, if its traveller is still near. */
	void collect(const RoadNetwork* roads, const Vector4& player);
};

}
