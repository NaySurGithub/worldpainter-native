#pragma once

#include "perlin_noise.h"
#include "plants.h"

#include <optional>

// The objects WorldPainter 2.27.1 places on top of some terrain types during the first export pass
// (Terrain.getSurfaceObject and the sugar cane rule of WorldPainterChunkFactory).
namespace wp {

class SurfaceObjects {
public:
    // seed is the dimension seed; nameBased is whether the target format stores blocks by name.
    SurfaceObjects(qint64 seed, bool nameBased);

    // Whether this terrain can place surface objects at all.
    static bool places(Terrain terrain) {
        return terrain == Terrain::Grass || terrain == Terrain::Beach || terrain == Terrain::Desert || terrain == Terrain::RedDesert ||
               terrain == Terrain::Mesa || terrain == Terrain::Netherlike || terrain == Terrain::SnowOnRock;
    }
    // Whether this terrain can grow sugar cane at the water's edge.
    static bool growsSugarCane(Terrain terrain) {
        return terrain == Terrain::Grass || terrain == Terrain::Beach || terrain == Terrain::Desert || terrain == Terrain::RedDesert;
    }

    // Terrain.getSurfaceObject. plantsRandom stands in for Java's shared Plants.RANDOM (used by kelp).
    std::optional<RealisedPlant> object(Terrain terrain, int x, int y, int waterBlocksAbove, JavaRandom &plantsRandom) const;
    // The sugar cane noise test of WorldPainterChunkFactory. localZ is the column's Z inside its chunk, as Java uses it.
    bool sugarCaneNoise(int x, int y, int localZ) const;
    RealisedPlant sugarCane(int height, JavaRandom &plantsRandom) const;

private:
    qint64 seed_;
    bool nameBased_;
    PerlinNoise dandelion_, rose_, grass_, tallGrass_, sugarCane_;
    std::array<PerlinNoise, 4> flowerType_;
};

} // namespace wp
