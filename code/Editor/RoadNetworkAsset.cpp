/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Editor/RoadNetworkAsset.h"

#include "Core/Serialization/AttributeRange.h"
#include "Core/Serialization/AttributeType.h"
#include "Core/Serialization/AttributeUnit.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Heightfield/Editor/HeightfieldAsset.h"

namespace zombie
{

T_IMPLEMENT_RTTI_EDIT_CLASS(L"zombie.RoadNetworkAsset", 0, RoadNetworkAsset, ISerializable)

void RoadNetworkAsset::serialize(ISerializer& s)
{
	s >> Member< Guid >(L"heightfield", m_heightfield, AttributeType(type_of< hf::HeightfieldAsset >()));
	s >> Member< Path >(L"fileName", m_fileName);
	s >> Member< float >(L"spacing", m_spacing, AttributeRange(0.5f) | AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"joinDistance", m_joinDistance, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
}

}
