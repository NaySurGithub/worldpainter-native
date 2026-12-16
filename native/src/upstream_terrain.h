#pragma once

#include "terrain.h"

#include <span>

namespace wp {

struct HeightMapImportSettings;

struct TileFactorySettings {
    enum class Shape { Flat, Noise };
    Shape shape = Shape::Noise;
    int baseHeight = 58;
    int waterLevel = 62;
    float range = 20;
    double scale = 1;
    bool beaches = true;
    bool floodWithLava = false;
    Terrain topTerrain = Terrain::Grass;
    // The Java theme uses a separate random stream to feather its frost layer.
    qint64 themeRandomSeed = 0;
};

// The original factory fills complete 128-block tiles. Tile coordinates may be negative.
World generateUpstreamTerrain(QString name, QRect tiles, qint64 seed, const TileFactorySettings &settings);
World generateFromHeightSamples(QString name, QSize imageSize, std::span<const double> samples,
                                const HeightMapImportSettings &settings);
World flattenMasterTerrain(const World &detail, const World &master);

} // namespace wp
