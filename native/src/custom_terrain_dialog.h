#pragma once

#include "terrain.h"

class QWidget;

namespace wp {

std::optional<CustomTerrain> editCustomTerrain(QWidget *parent, CustomTerrain terrain);
std::optional<GroundCoverSettings> editGroundCover(QWidget *parent, GroundCoverSettings settings);
std::optional<UndergroundPockets> editUndergroundPockets(QWidget *parent, UndergroundPockets settings, const World &world);

} // namespace wp
