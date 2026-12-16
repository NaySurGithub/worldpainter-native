#pragma once

#include "terrain.h"

#include <span>

namespace wp {

struct HeightMapImportSettings;

bool isValidTileFactory(const TileFactorySettings &settings);
TerrainTheme upstreamTheme(const World &world);
void fillUpstreamTileFactory(World &world, QRect retained = {});

// The original factory fills complete 128-block tiles. Tile coordinates may be negative.
World generateUpstreamTerrain(QString name, QRect tiles, qint64 seed, const TileFactorySettings &settings);
World generateFromHeightSamples(QString name, QSize imageSize, std::span<const double> samples,
                                const HeightMapImportSettings &settings);
World flattenMasterTerrain(const World &detail, const World &master);

} // namespace wp
