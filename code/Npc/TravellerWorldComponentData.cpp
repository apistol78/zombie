/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Npc/TravellerWorldComponentData.h"

#include "Core/Serialization/AttributeRange.h"
#include "Core/Serialization/AttributeUnit.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Core/Serialization/MemberAlignedVector.h"
#include "Npc/TravellerWorldComponent.h"
#include "Resource/IResourceManager.h"
#include "Resource/Member.h"
#include "World/EntityData.h"

namespace zombie
{

T_IMPLEMENT_RTTI_EDIT_CLASS(L"zombie.TravellerWorldComponentData", 0, TravellerWorldComponentData, world::IWorldComponentData)

Ref< TravellerWorldComponent > TravellerWorldComponentData::createComponent(const world::IEntityBuilder* entityBuilder, resource::IResourceManager* resourceManager) const
{
	RefArray< const world::EntityData > prefabs;
	for (const auto& prefab : m_prefabs)
	{
		resource::Proxy< world::EntityData > entityData;
		if (!resourceManager->bind(prefab, entityData))
			return nullptr;
		prefabs.push_back(entityData.getResource());
	}
	return new TravellerWorldComponent(entityBuilder, prefabs, this);
}

void TravellerWorldComponentData::serialize(ISerializer& s)
{
	s >> MemberAlignedVector< resource::Id< world::EntityData >, resource::Member< world::EntityData > >(L"prefabs", m_prefabs);
	s >> Member< int32_t >(L"count", m_count, AttributeRange(0));
	s >> Member< int32_t >(L"maxNear", m_maxNear, AttributeRange(0));
	s >> Member< float >(L"nearRange", m_nearRange, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"farRange", m_farRange, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"speed", m_speed, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres, true));
}

}
