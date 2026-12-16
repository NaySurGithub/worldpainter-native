#pragma once

#include "terrain.h"

namespace wp {

void expandCombinedLayers(World &world, JavaRandom &random, std::optional<QRect> selection = {});
QRect applyCombinedLayer(World &world, const QString &id, JavaRandom &random);
QList<std::pair<QString, CombinedLayer::Component>> combinedLayerComponents(const World &world);

} // namespace wp
