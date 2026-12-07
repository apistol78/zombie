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
#include "Core/Math/Vector4.h"
#include "Core/Serialization/ISerializable.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_NATIVE_SHARED_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor
{

class Random;

}

namespace zombie
{

using namespace traktor;

/*! Roads characters travel along.
 * \ingroup Zombie
 *
 * Roads run between nodes, which are junctions or ends of roads.
 */
class T_DLLCLASS RoadNetwork : public ISerializable
{
	T_RTTI_CLASS;

public:
	struct Road
	{
		int32_t from = -1;					//!< Node at first point.
		int32_t to = -1;					//!< Node at last point.
		AlignedVector< Vector4 > points;	//!< Along middle of road, on ground, from first node to last.

		void serialize(ISerializer& s);
	};

	const AlignedVector< Vector4 >& getNodes() const { return m_nodes; }

	const AlignedVector< Road >& getRoads() const { return m_roads; }

	/*! Point of roads nearest position in the ground plane; false if there are no roads. */
	bool findNearest(const Vector4& position, int32_t& outRoad, int32_t& outPoint) const;

	/*! Road leaving node other than road, picked by random, and its direction away from node; road itself at a dead end. */
	void pickRoad(int32_t node, int32_t road, Random& random, int32_t& outRoad, int32_t& outDirection) const;

	virtual void serialize(ISerializer& s) override final;

private:
	friend class RoadNetworkPipeline;

	AlignedVector< Vector4 > m_nodes;
	AlignedVector< Road > m_roads;
};

}
