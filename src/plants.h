#pragma once

#include <limits>

#include "java_random.h"
#include "object_render.h"

#include <vector>

// WorldPainter 2.27.1's plant catalogue (org.pepsoft.worldpainter.layers.plants) and Plants layer exporter.
namespace wp {

enum class PlantCategory {
    PlantsAndFlowers, Saplings, Mushrooms, Crops, SugarCane, Cactus, Floating, Nether, End, Water, HangingDry,
    HangingWater, Dripleaf, Desert, Litter
};

enum class PlantKind { Simple, DoubleHigh, Aging, Variable, Special };

struct PlantMaterial {
    const char *id;
    std::vector<std::pair<const char *, const char *>> properties;
    int blockType = -1;
    int blockData = 0;
};

struct PlantSpec {
    const char *name;
    PlantKind kind;
    int maxGrowth;
    int defaultGrowth;
    std::vector<PlantCategory> categories;
    // Simple, double high and aging plants: the base block. Variable height plants: bottom, middle and top blocks.
    std::vector<PlantMaterial> materials;
};

const std::vector<PlantSpec> &plantCatalog();
TerrainMaterial plantMaterial(const PlantMaterial &material);

// A plant realised at a growth stage, as Plant.realise() returns it.
struct RealisedPlant {
    int index = 0;
    int height = 1;
    std::vector<PlantCategory> categories;
    // Overrides for plants with their own foundation rule.
    enum class Foundation { Categories, SoulSand, Solid } foundation = Foundation::Categories;
    std::function<TerrainMaterial(int z)> material;
    // Plant.realise() on an already realised plant; only variable height plants change.
    std::function<RealisedPlant(int growth)> regrow;
};

// plantsRandom stands in for Java's static Plants.RANDOM, used by plants with random facing or variation.
RealisedPlant realisePlant(int index, int growth, bool nameBased, JavaRandom &plantsRandom);
std::optional<PlantCategory> plantFoundation(const RealisedPlant &plant, ObjectWorld &world, int x, int y, int height, bool checkBlockBelow);

// Bo2ObjectProvider of a Plants layer.
class PlantProvider {
public:
    explicit PlantProvider(const PlantLayer &layer);
    bool empty() const { return pool_.empty(); }
    void setSeed(qint64 seed) { random_.setSeed(seed); }
    RealisedPlant next(bool nameBased, JavaRandom &plantsRandom);

private:
    std::vector<int> pool_, growthOffset_, growthRange_;
    JavaRandom random_{0};
};

struct PlantExportArea {
    int tileX1, tileX2, tileY1, tileY2;
};

// PlantLayerExporter.addFeatures for one layer over the tiles of one exported region.
void exportPlants(const World &world, const PlantLayer &layer, ObjectWorld &target, const PlantExportArea &area, qint64 seed,
                  JavaRandom &plantsRandom, bool bottomless);

// PlantLayerExporter.apply (IncidentalLayerExporter): one plant at x, y, z with the given intensity (0 to 100), as Custom
// Cave/Tunnel floor layers use it. layerHash is Java's String.hashCode of the layer id; terrainHeight is the dimension the
// exporter was created for.
void applyIncidentalPlant(const PlantLayer &layer, qint32 layerHash, ObjectWorld &target, int x, int y, int z, int intensity, qint64 seed,
                          JavaRandom &plantsRandom, const std::function<int(int x, int y)> &terrainHeight, bool bottomless);

// The plant rules of WorldPainter's post processors (Java1_15PostProcessor for name based formats, Java1_2PostProcessor
// for Minecraft 1.12): remove plants left on blocks that cannot support them, over the columns x1..x2, y1..y2.
// The dimension's export settings choose what happens to floating sand, gravel, concrete powder, water and lava, and
// whether plants are checked at all (removePlants).
void removeUnsupportedPlants(ObjectWorld &world, int x1, int x2, int y1, int y2,
                             int minZ = std::numeric_limits<int>::min(), int maxZ = std::numeric_limits<int>::max(),
                             const DimensionExportSettings &settings = {});

} // namespace wp
