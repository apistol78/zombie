/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Guid.h"
#include "Core/Io/Path.h"
#include "Core/Serialization/ISerializable.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_NATIVE_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace zombie
{

using namespace traktor;

/*! Road network asset; roads read from an SVG map laid over a heightfield.
 * \ingroup Zombie
 *
 * Paths of the SVG with traktor:road="1" are roads, mapped onto the heightfield as its shape layers are.
 * Ends of roads within join distance of another road are joined to it.
 */
class T_DLLCLASS RoadNetworkAsset : public ISerializable
{
	T_RTTI_CLASS;

public:
	virtual void serialize(ISerializer& s) override final;

private:
	friend class RoadNetworkPipeline;

	Guid m_heightfield;
	Path m_fileName;				//!< SVG file, relative to asset path.
	float m_spacing = 8.0f;			//!< Distance between points along roads.
	float m_joinDistance = 40.0f;	//!< Furthest end of road is joined to another road.
};

}
