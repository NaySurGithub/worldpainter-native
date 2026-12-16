#pragma once

#include "plants.h"

// WorldPainter 2.27.1's built-in terrain types (org.pepsoft.worldpainter.Terrain) apart from the custom slots.
namespace wp {

struct BuiltinTerrainSpec {
    const char *javaName;
    int ordinal;
    const char *label;
    int javaBiome;           // Terrain.getDefaultBiome(), a Java biome ID
    PlantMaterial top;       // Terrain.topMaterial: the surface block
    PlantMaterial layer;     // Terrain.topLayerMaterial: the blocks under the surface
};

const BuiltinTerrainSpec &builtinTerrainSpec(Terrain terrain);
// The native biome for a Java default biome, as automatic biomes use it.
Biome builtinDefaultBiome(Terrain terrain);
QRgb builtinTerrainColor(Terrain terrain);
// Whether the terrain picks its blocks from noise instead of its surface and layer blocks.
bool isNoiseTerrain(Terrain terrain);

} // namespace wp
