#pragma once

#include "terrain.h"

namespace wp {

enum class HeightMapSamples { WholeBlocks, FixedPoint };

int heightMapBitDepth(const World &world, HeightMapSamples samples);
void writeWorldPainterHeightMap(const World &world, const QString &path, HeightMapSamples samples);

} // namespace wp
