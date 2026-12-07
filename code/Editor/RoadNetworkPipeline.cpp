/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Editor/RoadNetworkPipeline.h"

#include "Core/Containers/SmallMap.h"
#include "Core/Log/Log.h"
#include "Core/Math/MathUtils.h"
#include "Core/Math/Vector2.h"
#include "Core/Settings/PropertyString.h"
#include "Database/Database.h"
#include "Database/Instance.h"
#include "Editor/IPipelineBuilder.h"
#include "Editor/IPipelineDepends.h"
#include "Editor/IPipelineSettings.h"
#include "Editor/RoadNetworkAsset.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/ShapeLayer.h"
#include "Heightfield/Editor/TileStorage.h"
#include "Heightfield/Heightfield.h"
#include "Npc/RoadNetwork.h"
#include "Svg/Shape.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace zombie
{
	namespace
	{

const float c_flattenStep = 1.0f;	//!< Length of segments curves of roads are flattened into.

//! Polyline in world XZ, with distance along it at each point.
struct Line
{
	AlignedVector< Vector2 > points;
	AlignedVector< float > arcs;
};

//! End of a road joined to another road away from its ends.
struct Cut
{
	int32_t line;
	float arc;
	int32_t port;
};

void addPoint(Line& line, const Vector2& point)
{
	if (line.points.empty())
	{
		line.points.push_back(point);
		line.arcs.push_back(0.0f);
	}
	else
	{
		const float step = (point - line.points.back()).length();
		if (step > 0.01f)
		{
			line.points.push_back(point);
			line.arcs.push_back(line.arcs.back() + step);
		}
	}
}

Vector2 cubic(const Vector2& p0, const Vector2& p1, const Vector2& p2, const Vector2& p3, float t)
{
	const float u = 1.0f - t;
	return p0 * (u * u * u) + p1 * (3.0f * u * u * t) + p2 * (3.0f * u * t * t) + p3 * (t * t * t);
}

Vector2 pointAt(const Line& line, float arc)
{
	const auto it = std::lower_bound(line.arcs.begin(), line.arcs.end(), arc);
	if (it == line.arcs.begin())
		return line.points.front();
	if (it == line.arcs.end())
		return line.points.back();

	const size_t i = (size_t)(it - line.arcs.begin());
	const float t = (arc - line.arcs[i - 1]) / (line.arcs[i] - line.arcs[i - 1]);
	return line.points[i - 1] + (line.points[i] - line.points[i - 1]) * t;
}

//! Distance to closest point of line, within a range along line, from point.
float closest(const Line& line, const Vector2& point, float arcFrom, float arcTo, float& outArc)
{
	float best = std::numeric_limits< float >::max();
	outArc = arcFrom;
	for (size_t i = 1; i < line.points.size(); ++i)
	{
		if (line.arcs[i] < arcFrom || line.arcs[i - 1] > arcTo)
			continue;

		const Vector2& a = line.points[i - 1];
		const Vector2 ab = line.points[i] - a;
		const float t = clamp(dot(point - a, ab) / dot(ab, ab), 0.0f, 1.0f);
		const float arc = clamp(line.arcs[i - 1] + (line.arcs[i] - line.arcs[i - 1]) * t, arcFrom, arcTo);
		const float distance = (point - pointAt(line, arc)).length();
		if (distance < best)
		{
			best = distance;
			outArc = arc;
		}
	}
	return best;
}

int32_t findRoot(AlignedVector< int32_t >& parents, int32_t port)
{
	while (parents[port] != port)
		port = parents[port] = parents[parents[port]];
	return port;
}

void join(AlignedVector< int32_t >& parents, int32_t a, int32_t b)
{
	parents[findRoot(parents, a)] = findRoot(parents, b);
}

	}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"zombie.RoadNetworkPipeline", 0, RoadNetworkPipeline, editor::DefaultPipeline)

bool RoadNetworkPipeline::create(const editor::IPipelineSettings* settings, db::Database* database)
{
	if (!editor::DefaultPipeline::create(settings, database))
		return false;

	m_assetPath = settings->getPropertyExcludeHash< std::wstring >(L"Pipeline.AssetPath", L"");
	m_heightfieldCachePath = settings->getPropertyExcludeHash< std::wstring >(L"Pipeline.HeightfieldCache.Path", L"");
	return true;
}

TypeInfoSet RoadNetworkPipeline::getAssetTypes() const
{
	return makeTypeInfoSet< RoadNetworkAsset >();
}

bool RoadNetworkPipeline::buildDependencies(
	editor::IPipelineDepends* pipelineDepends,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid
) const
{
	const RoadNetworkAsset* asset = mandatory_non_null_type_cast< const RoadNetworkAsset* >(sourceAsset);
	pipelineDepends->addDependency(asset->m_heightfield, editor::PdfUse);
	pipelineDepends->addDependency(Path(m_assetPath), asset->m_fileName.getOriginal());
	return true;
}

bool RoadNetworkPipeline::buildOutput(
	editor::IPipelineBuilder* pipelineBuilder,
	const editor::PipelineDependencySet* dependencySet,
	const editor::PipelineDependency* dependency,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid,
	const Object* buildParams,
	uint32_t reason
) const
{
	const RoadNetworkAsset* asset = mandatory_non_null_type_cast< const RoadNetworkAsset* >(sourceAsset);
	const float joinDistance = asset->m_joinDistance;

	Ref< db::Instance > heightfieldInstance = pipelineBuilder->getSourceDatabase()->getInstance(asset->m_heightfield);
	Ref< const hf::HeightfieldAsset > heightfieldAsset = heightfieldInstance ? heightfieldInstance->getObject< const hf::HeightfieldAsset >() : nullptr;
	if (!heightfieldAsset)
	{
		log::error << L"Road network pipeline failed; unable to read heightfield asset." << Endl;
		return false;
	}

	Ref< const hf::Heightfield > heightfield = hf::TileStorage::getShared(heightfieldInstance, heightfieldAsset, m_heightfieldCachePath)->readHeightfieldOverview(heightfieldAsset->getWorldExtent());
	if (!heightfield)
	{
		log::error << L"Road network pipeline failed; unable to read heightfield." << Endl;
		return false;
	}

	// Outlines of roads flattened into world XZ; view box is seen from above, thus Y of view box is down along -Z.
	const Vector4& worldExtent = heightfieldAsset->getWorldExtent();
	const Vector2 scale(worldExtent.x(), -worldExtent.z());
	AlignedVector< Line > lines;
	const bool read = hf::ShapeLayer::readOutlines(m_assetPath, asset->m_fileName, [&](const svg::Shape* svgShape, const hf::ShapeLayer::Shape& shape) {
		if (!svgShape->getAttribute(L"traktor:road").getBoolean())
			return;

		const Vector2* p = shape.points.c_ptr();
		for (const int32_t curves : shape.curves)
		{
			Line line;
			addPoint(line, (p[0] - 0.5f) * scale);
			for (int32_t i = 0; i < curves; ++i, p += 3)
			{
				const Vector2 p0 = (p[0] - 0.5f) * scale;
				const Vector2 p1 = (p[1] - 0.5f) * scale;
				const Vector2 p2 = (p[2] - 0.5f) * scale;
				const Vector2 p3 = (p[3] - 0.5f) * scale;
				const float length = (p1 - p0).length() + (p2 - p1).length() + (p3 - p2).length();
				const int32_t segments = clamp((int32_t)std::ceil(length / c_flattenStep), 1, 4096);
				for (int32_t j = 1; j <= segments; ++j)
					addPoint(line, cubic(p0, p1, p2, p3, (float)j / segments));
			}
			++p;

			if (line.points.size() >= 2)
				lines.push_back(line);
		}
	});
	if (!read)
		return false;

	if (lines.empty())
		log::warning << L"Road network pipeline; no path in \"" << asset->m_fileName.getPathName() << L"\" has traktor:road=\"1\"." << Endl;

	// Each end of a line is a port, as is each cut; ports joined together become a node.
	AlignedVector< int32_t > parents;
	for (int32_t i = 0; i < 2 * (int32_t)lines.size(); ++i)
		parents.push_back(i);

	AlignedVector< Cut > cuts;
	for (int32_t i = 0; i < (int32_t)lines.size(); ++i)
	{
		for (int32_t end = 0; end < 2; ++end)
		{
			const Vector2& point = end ? lines[i].points.back() : lines[i].points.front();
			for (int32_t j = 0; j < (int32_t)lines.size(); ++j)
			{
				if (j == i)
					continue;

				const float length = lines[j].arcs.back();
				float arc;
				if (closest(lines[j], point, 0.0f, length, arc) > joinDistance)
					continue;

				if (arc <= joinDistance)
					join(parents, 2 * i + end, 2 * j);
				else if (arc >= length - joinDistance)
					join(parents, 2 * i + end, 2 * j + 1);
				else
				{
					const int32_t port = (int32_t)parents.size();
					parents.push_back(port);
					cuts.push_back({ j, arc, port });
					join(parents, 2 * i + end, port);
				}
			}
		}
	}

	// Cuts of a node are merged per line; a cut joined to an end of its own line is that end.
	AlignedVector< AlignedVector< std::pair< float, int32_t > > > splits(lines.size());
	SmallMap< int32_t, std::pair< Vector2, int32_t > > cutSums;
	for (int32_t j = 0; j < (int32_t)lines.size(); ++j)
	{
		const int32_t startRoot = findRoot(parents, 2 * j);
		const int32_t endRoot = findRoot(parents, 2 * j + 1);

		SmallMap< int32_t, std::pair< float, int32_t > > arcSums;
		for (const auto& cut : cuts)
		{
			const int32_t root = findRoot(parents, cut.port);
			if (cut.line == j && root != startRoot && root != endRoot)
			{
				arcSums[root].first += cut.arc;
				arcSums[root].second++;
			}
		}

		for (const auto& it : arcSums)
		{
			const float arc = it.second.first / it.second.second;
			splits[j].push_back({ arc, it.first });
			cutSums[it.first].first += pointAt(lines[j], arc);
			cutSums[it.first].second++;
		}
		std::sort(splits[j].begin(), splits[j].end());
	}

	// Node is at its cuts, or amid its ends if it has no cuts.
	SmallMap< int32_t, std::pair< Vector2, int32_t > > endSums;
	for (int32_t i = 0; i < (int32_t)lines.size(); ++i)
	{
		for (int32_t end = 0; end < 2; ++end)
		{
			auto& sum = endSums[findRoot(parents, 2 * i + end)];
			sum.first += end ? lines[i].points.back() : lines[i].points.front();
			sum.second++;
		}
	}

	Ref< RoadNetwork > network = new RoadNetwork();
	SmallMap< int32_t, int32_t > nodeOf;
	AlignedVector< Vector2 > nodePositions;
	const auto node = [&](int32_t root) {
		const auto it = nodeOf.find(root);
		if (it != nodeOf.end())
			return it->second;

		const auto cutIt = cutSums.find(root);
		const auto& sum = (cutIt != cutSums.end()) ? cutIt->second : endSums[root];
		const Vector2 position = sum.first / (float)sum.second;
		network->m_nodes.push_back(Vector4(position.x, heightfield->getWorldHeight(position.x, position.y), position.y, 1.0f));
		nodePositions.push_back(position);
		return nodeOf[root] = (int32_t)nodePositions.size() - 1;
	};

	// Lines are trimmed to where they come closest to their end nodes, and split at their cuts.
	float totalLength = 0.0f;
	for (int32_t j = 0; j < (int32_t)lines.size(); ++j)
	{
		const Line& line = lines[j];
		const float length = line.arcs.back();

		AlignedVector< std::pair< float, int32_t > > stations;
		const int32_t startNode = node(findRoot(parents, 2 * j));
		const int32_t endNode = node(findRoot(parents, 2 * j + 1));

		float startArc, endArc;
		closest(line, nodePositions[startNode], 0.0f, std::min(joinDistance, length), startArc);
		closest(line, nodePositions[endNode], std::max(length - joinDistance, 0.0f), length, endArc);
		stations.push_back({ startArc, startNode });
		for (const auto& split : splits[j])
		{
			if (split.first > startArc && split.first < endArc)
				stations.push_back({ split.first, node(split.second) });
		}
		stations.push_back({ std::max(endArc, startArc), endNode });

		for (size_t k = 1; k < stations.size(); ++k)
		{
			const auto& from = stations[k - 1];
			const auto& to = stations[k];

			Line piece;
			addPoint(piece, nodePositions[from.second]);
			for (size_t i = 0; i < line.points.size(); ++i)
			{
				if (line.arcs[i] > from.first && line.arcs[i] < to.first)
					addPoint(piece, line.points[i]);
			}
			addPoint(piece, nodePositions[to.second]);
			if (piece.points.size() < 2)
				continue;

			// Evenly spaced points, on the ground.
			const float pieceLength = piece.arcs.back();
			const int32_t count = std::max((int32_t)std::round(pieceLength / asset->m_spacing), 1);
			RoadNetwork::Road& road = network->m_roads.push_back();
			road.from = from.second;
			road.to = to.second;
			for (int32_t i = 0; i <= count; ++i)
			{
				const Vector2 p = pointAt(piece, pieceLength * i / count);
				road.points.push_back(Vector4(p.x, heightfield->getWorldHeight(p.x, p.y), p.y, 1.0f));
			}
			totalLength += pieceLength;
		}
	}

	log::info << L"Road network; " << (int32_t)network->m_nodes.size() << L" node(s), " << (int32_t)network->m_roads.size() << L" road(s), " << (int32_t)totalLength << L" m." << Endl;

	return editor::DefaultPipeline::buildOutput(
		pipelineBuilder,
		dependencySet,
		dependency,
		sourceInstance,
		network,
		outputPath,
		outputGuid,
		buildParams,
		reason
	);
}

}
