#pragma once

#include "terrain.h"

namespace wp {

enum class HeightMapSamples { WholeBlocks, FixedPoint };

struct HeightMapImportSettings {
    QPoint origin;
    qint64 seed = 0;
    double imageLow = 0;
    double imageHigh = 255;
    int worldLow = 0;
    int worldHigh = 255;
    int waterLevel = 62;
    std::optional<double> voidAtOrBelow;
    bool naturalTerrain = true;
};

int heightMapBitDepth(const World &world, HeightMapSamples samples);
void writeWorldPainterHeightMap(const World &world, const QString &path, HeightMapSamples samples);
double heightMapWhiteSample(const QString &path);
World readWorldPainterHeightMap(const QString &path, QString name, const HeightMapImportSettings &settings);

} // namespace wp
