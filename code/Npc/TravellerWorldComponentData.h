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
#include "Core/Ref.h"
#include "Resource/Id.h"
#include "World/IWorldComponentData.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_NATIVE_SHARED_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::resource
{

class IResourceManager;

}

namespace traktor::world
{

class EntityData;
class IEntityBuilder;

}

namespace zombie
{

using namespace traktor;

class TravellerWorldComponent;

/*! Travellers on the roads of the world.
 * \ingroup Zombie
 *
 * Travellers walk the roads unseen, and as characters while near the player.
 */
class T_DLLCLASS TravellerWorldComponentData : public world::IWorldComponentData
{
	T_RTTI_CLASS;

public:
	Ref< TravellerWorldComponent > createComponent(const world::IEntityBuilder* entityBuilder, resource::IResourceManager* resourceManager) const;

	virtual void serialize(ISerializer& s) override final;

	const AlignedVector< resource::Id< world::EntityData > >& getPrefabs() const { return m_prefabs; }

	int32_t getCount() const { return m_count; }

	int32_t getMaxNear() const { return m_maxNear; }

	float getNearRange() const { return m_nearRange; }

	float getFarRange() const { return m_farRange; }

	float getSpeed() const { return m_speed; }

private:
	AlignedVector< resource::Id< world::EntityData > > m_prefabs;	//!< Characters, with a human brain, travellers are drawn from.
	int32_t m_count = 100;		//!< Travellers on the roads.
	int32_t m_maxNear = 12;		//!< Most travellers which are characters at once.
	float m_nearRange = 150.0f;	//!< Within which a traveller becomes a character.
	float m_farRange = 220.0f;	//!< Beyond which a character goes back to travelling unseen.
	float m_speed = 1.3f;		//!< Pace of unseen travellers.
};

}
