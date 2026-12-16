#pragma once

#include "terrain.h"

class QWidget;

namespace wp {

std::optional<CustomTerrain> editCustomTerrain(QWidget *parent, CustomTerrain terrain);

} // namespace wp
