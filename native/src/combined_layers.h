#pragma once

#include "terrain.h"

namespace wp {

void expandCombinedLayers(World &world, JavaRandom &random, std::optional<QRect> selection = {});

} // namespace wp
