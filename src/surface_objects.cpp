#include "surface_objects.h"

#include <bit>
#include <cstring>

namespace wp {

namespace {

constexpr float SmallBlobs = 16.411f;
constexpr float TinyBlobs = 4.099f;
// PerlinNoise.getLevelForPromillage(10), (50), (100) and (325) in WorldPainter 2.27.1.
const float FlowerChance = std::bit_cast<float>(0x3e95e728u);
const float FernChance = FlowerChance;
const float DoubleTallGrassChance = std::bit_cast<float>(0x3e654990u);
const float GrassChance = std::bit_cast<float>(0x3e36a090u);
const float SugarCaneChance = std::bit_cast<float>(0x3d880e80u);

constexpr qint64 DandelionSeedOffset = 145351781LL;
constexpr qint64 RoseSeedOffset = 28286488LL;
constexpr qint64 GrassSeedOffset = 169191195LL;
constexpr qint64 FlowerTypeFieldOffset = 65226710LL;
constexpr qint64 DoubleTallGrassSeedOffset = 31695680LL;
constexpr qint64 SugarCaneSeedOffset = 127411424LL;
constexpr int FlowerIncidence = 10;

int plantIndex(const char *name) {
    const auto &catalog = plantCatalog();
    for (int i = 0; i < int(catalog.size()); ++i) {
        if (std::strcmp(catalog[i].name, name) == 0) { return i; }
    }
    throw std::logic_error(std::string("The plant catalogue has no ") + name);
}

struct Indices {
    int grass = plantIndex("Short Grass"), fern = plantIndex("Fern"), tallGrass = plantIndex("Tall Grass"),
        largeFern = plantIndex("Large Fern"), seagrass = plantIndex("Seagrass"), tallSeagrass = plantIndex("Tall Seagrass"),
        kelp = plantIndex("Kelp"), sugarCane = plantIndex("Sugar Cane"), deadShrub = plantIndex("Dead Shrub"),
        cactus = plantIndex("Cactus");
    std::array<int, 16> flowers{
        plantIndex("Dandelion"), plantIndex("Poppy"), plantIndex("Blue Orchid"), plantIndex("Allium"), plantIndex("Azure Bluet"),
        plantIndex("Red Tulip"), plantIndex("Orange Tulip"), plantIndex("White Tulip"), plantIndex("Pink Tulip"),
        plantIndex("Oxeye Daisy"), plantIndex("Sunflower"), plantIndex("Lilac"), plantIndex("Rose Bush"), plantIndex("Peony"),
        plantIndex("Dandelion"), plantIndex("Poppy")};
};

const Indices &indices() {
    static const Indices value;
    return value;
}

// A GenericObject of one block, like the fire of Netherlike and the snow of Snow on Rock.
RealisedPlant singleBlock(TerrainMaterial material) {
    RealisedPlant result;
    result.index = -1;
    result.material = [material = std::move(material)](int) { return material; };
    return result;
}

float blobNoise(const PerlinNoise &noise, int x, int y) {
    return noise.sample(double(float(x) / SmallBlobs), double(float(y) / SmallBlobs), double(1 / SmallBlobs));
}

} // namespace

SurfaceObjects::SurfaceObjects(qint64 seed, bool nameBased)
    : seed_(seed), nameBased_(nameBased), dandelion_(seed + DandelionSeedOffset), rose_(seed + RoseSeedOffset),
      grass_(seed + GrassSeedOffset), tallGrass_(seed + DoubleTallGrassSeedOffset), sugarCane_(seed + SugarCaneSeedOffset),
      flowerType_{PerlinNoise(seed + FlowerTypeFieldOffset), PerlinNoise(seed + FlowerTypeFieldOffset + 1),
                  PerlinNoise(seed + FlowerTypeFieldOffset + 2), PerlinNoise(seed + FlowerTypeFieldOffset + 3)} {}

std::optional<RealisedPlant> SurfaceObjects::object(Terrain terrain, int x, int y, int waterBlocksAbove, JavaRandom &plantsRandom) const {
    if (!places(terrain)) { return std::nullopt; }
    const auto &plants = indices();
    JavaRandom rnd(qint64(quint64(seed_) + quint64(qint64(x) * 65537) + quint64(qint64(y) * 4099)));
    const auto realise = [&](int index, int growth) { return realisePlant(index, growth, nameBased_, plantsRandom); };
    const auto underWater = [&]() -> std::optional<RealisedPlant> {
        const float grassValue = blobNoise(grass_, x, y) + (rnd.nextFloat() * 0.3f - 0.15f);
        if (!(grassValue > GrassChance)) { return std::nullopt; }
        if (blobNoise(tallGrass_, x, y) > 0) {
            if (grassValue > DoubleTallGrassChance) {
                return realise(plants.kelp, rnd.nextInt(std::min(waterBlocksAbove, 26)) + 1);
            }
            if (rnd.nextInt(4) == 0 || waterBlocksAbove < 2) { return realise(plants.seagrass, 1); }
            return realise(plants.tallSeagrass, 1);
        }
        if (grassValue > FernChance && waterBlocksAbove >= 2) { return realise(plants.tallSeagrass, 1); }
        return realise(plants.seagrass, 1);
    };
    if (terrain == Terrain::Desert || terrain == Terrain::RedDesert || terrain == Terrain::Mesa ||
        terrain == Terrain::Netherlike || terrain == Terrain::SnowOnRock) {
        if (waterBlocksAbove > 0) { return std::nullopt; }
        if (terrain == Terrain::SnowOnRock) {
            return singleBlock(plantMaterial(PlantMaterial{"minecraft:snow", {{"layers", "1"}}, 78, 0}));
        }
        if (terrain == Terrain::Netherlike) {
            if (rnd.nextInt(150) == 0) { return singleBlock(plantMaterial(PlantMaterial{"minecraft:fire", {{"age", "0"}}, 51, 0})); }
            return std::nullopt;
        }
        if (terrain == Terrain::Mesa) {
            if (rnd.nextInt(500) < 3) { return realise(plants.deadShrub, 1); }
            return std::nullopt;
        }
        const bool red = terrain == Terrain::RedDesert;
        const int roll = rnd.nextInt(red ? 2000 : 1000);
        if (roll < 3) { return realise(plants.cactus, roll + 1); }
        if (roll < (red ? 12 : 6)) { return realise(plants.deadShrub, 1); }
        return std::nullopt;
    }
    if (terrain == Terrain::Beach) {
        // Beaches only grow seagrass and kelp, and only in formats with those blocks.
        if (nameBased_ && waterBlocksAbove > 0) { return underWater(); }
        return std::nullopt;
    }
    const int roll = rnd.nextInt(FlowerIncidence);
    if (waterBlocksAbove > 0 && nameBased_) { return underWater(); }
    if (waterBlocksAbove != 0) { return std::nullopt; }
    if (roll == 0) {
        if (blobNoise(dandelion_, x, y) > FlowerChance || blobNoise(rose_, x, y) > FlowerChance) {
            // RandomField(4, SMALL_BLOBS) at height zero.
            const double scale = double(SmallBlobs);
            int type = 0;
            for (int bit = 0; bit < 4; ++bit) {
                if (flowerType_[bit].sample(double(x) / scale, double(y) / scale, 0.0) > 0) { type |= 8 >> bit; }
            }
            return realise(plants.flowers[type], 1);
        }
        return std::nullopt;
    }
    const float grassValue = blobNoise(grass_, x, y) + (rnd.nextFloat() * 0.3f - 0.15f);
    if (!(grassValue > GrassChance)) { return std::nullopt; }
    if (blobNoise(tallGrass_, x, y) > 0) {
        if (grassValue > DoubleTallGrassChance) {
            return realise(rnd.nextInt(4) == 0 ? plants.largeFern : plants.tallGrass, 1);
        }
        return realise(rnd.nextInt(4) == 0 ? plants.fern : plants.grass, 1);
    }
    return realise(grassValue > FernChance ? plants.fern : plants.grass, 1);
}

bool SurfaceObjects::sugarCaneNoise(int x, int y, int localZ) const {
    const float tiny = sugarCane_.sample(double(float(x) / TinyBlobs), double(float(y) / TinyBlobs), double(float(localZ) / TinyBlobs));
    const float small = sugarCane_.sample(double(float(x) / SmallBlobs), double(float(y) / SmallBlobs), double(float(localZ) / SmallBlobs));
    return tiny * small > SugarCaneChance;
}

RealisedPlant SurfaceObjects::sugarCane(int height, JavaRandom &plantsRandom) const {
    return realisePlant(indices().sugarCane, height, nameBased_, plantsRandom);
}

} // namespace wp
