#include "builtin_terrain.h"

#include "custom_terrain.h"

namespace wp {

namespace {

const std::vector<BuiltinTerrainSpec> &specs() {
    static const std::vector<BuiltinTerrainSpec> table{
#include "data/terrains.inc"
    };
    return table;
}

} // namespace

const BuiltinTerrainSpec &builtinTerrainSpec(Terrain terrain) {
    Q_ASSERT(!isCustomTerrain(terrain) && terrain < Terrain::Count);
    return specs().at(std::size_t(builtinTerrainIndex(terrain)));
}

Biome builtinDefaultBiome(Terrain terrain) {
    if (isCustomTerrain(terrain) || terrain >= Terrain::Count) { return Biome::Plains; }
    switch (builtinTerrainSpec(terrain).javaBiome) {
        case 2: return Biome::Desert;
        case 7: return Biome::River;
        case 8: return Biome::NetherWastes;
        case 9: return Biome::TheEnd;
        case 12: return Biome::SnowyPlains;
        case 14: return Biome::MushroomFields;
        case 16: return Biome::Beach;
        case 37: return Biome::Badlands;
        default: return Biome::Plains;
    }
}

bool isNoiseTerrain(Terrain terrain) {
    switch (terrain) {
        case Terrain::Rock: case Terrain::SnowOnRock: case Terrain::Netherlike: case Terrain::Resources: case Terrain::Beach:
        case Terrain::BareBeaches: case Terrain::Mesa: case Terrain::StoneMix: case Terrain::DirtPath:
            return true;
        default:
            return false;
    }
}

QRgb builtinTerrainColor(Terrain terrain) {
    static constexpr QRgb original[]{0x6b8c5c, 0xd5be87, 0x92908a, 0x957052, 0x8e8576, 0xe7eeed,
                                    0xbc7657, 0x5a5a64, 0x61514b, 0xc2b285, 0x91674f, 0x8c8a83, 0x874946, 0xd1c797, 0xc9ae73};
    if (isCustomTerrain(terrain)) { return 0xb05eb5; }
    if (terrain < Terrain::CustomFirst) { return original[int(terrain)]; }
    switch (terrain) {
        case Terrain::Rock: return 0x7f7f7f;
        case Terrain::SnowOnRock: return 0xf2f6f7;
        case Terrain::Netherlike: return 0x7a3a38;
        case Terrain::Resources: return 0x6e6e6e;
        case Terrain::BareBeaches: return original[int(Terrain::Beach)];
        case Terrain::Mesa: return 0xb4643a;
        case Terrain::DirtPath: return 0x947a41;
        default: break;
    }
    static const auto colors = [] {
        std::vector<QRgb> result;
        for (const auto &spec : specs()) { result.push_back(terrainMaterialInfo(plantMaterial(spec.top)).color); }
        return result;
    }();
    return colors.at(std::size_t(builtinTerrainIndex(terrain)));
}

} // namespace wp
