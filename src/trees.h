#pragma once

#include "object_render.h"

#include <QRect>

// WorldPainter 2.27.1's built-in tree layers (DeciduousForest, PineForest, SwampLand and Jungle) and their exporters
// (TreesExporter, SwampLandExporter and the tree types in org.pepsoft.worldpainter.layers.trees).
namespace wp {

// The Java hash code (Layer.hashCode, the hash of the layer ID) that seeds a tree layer's random numbers.
qint32 treeLayerHash(Layer layer);
// The export priority of a tree layer (Layer.getPriority).
int treeLayerPriority(Layer layer);

// TreesExporter.addFeatures for one tree layer over the 544 by 544 block area of one exported region; for the Swamp
// layer also SwampLandExporter's lily pads. seed is the dimension seed.
void exportTrees(const World &world, Layer layer, ObjectWorld &target, QRect area, qint64 seed, bool bottomless);

} // namespace wp
