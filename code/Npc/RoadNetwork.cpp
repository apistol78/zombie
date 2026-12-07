/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Npc/RoadNetwork.h"

#include "Core/Math/Random.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Core/Serialization/MemberAlignedVector.h"
#include "Core/Serialization/MemberComposite.h"

#include <limits>

namespace zombie
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"zombie.RoadNetwork", 0, RoadNetwork, ISerializable)

void RoadNetwork::Road::serialize(ISerializer& s)
{
	s >> Member< int32_t >(L"from", from);
	s >> Member< int32_t >(L"to", to);
	s >> MemberAlignedVector< Vector4 >(L"points", points);
}

bool RoadNetwork::findNearest(const Vector4& position, int32_t& outRoad, int32_t& outPoint) const
{
	float best = std::numeric_limits< float >::max();
	outRoad = outPoint = -1;
	for (int32_t i = 0; i < (int32_t)m_roads.size(); ++i)
	{
		const auto& points = m_roads[i].points;
		for (int32_t j = 0; j < (int32_t)points.size(); ++j)
		{
			const float dx = points[j].x() - position.x();
			const float dz = points[j].z() - position.z();
			const float d = dx * dx + dz * dz;
			if (d < best)
			{
				best = d;
				outRoad = i;
				outPoint = j;
			}
		}
	}
	return outRoad >= 0;
}

void RoadNetwork::pickRoad(int32_t node, int32_t road, Random& random, int32_t& outRoad, int32_t& outDirection) const
{
	int32_t count = 0;
	for (int32_t i = 0; i < (int32_t)m_roads.size(); ++i)
	{
		if (i != road && (m_roads[i].from == node || m_roads[i].to == node))
			++count;
	}

	outRoad = road;
	if (count > 0)
	{
		int32_t pick = (int32_t)(random.next() % (uint32_t)count);
		for (int32_t i = 0; i < (int32_t)m_roads.size(); ++i)
		{
			if (i != road && (m_roads[i].from == node || m_roads[i].to == node) && pick-- == 0)
			{
				outRoad = i;
				break;
			}
		}
	}
	outDirection = (m_roads[outRoad].from == node) ? 1 : -1;
}

void RoadNetwork::serialize(ISerializer& s)
{
	s >> MemberAlignedVector< Vector4 >(L"nodes", m_nodes);
	s >> MemberAlignedVector< Road, MemberComposite< Road > >(L"roads", m_roads);
}

}
