#pragma once

#include "terrain.h"

namespace wp::java {
struct Object;
struct Stream;
}

namespace wp {

// Java ordinal and enum name of each built-in terrain, indexed by builtinTerrainIndex().
inline constexpr quint8 JavaTerrainIds[]{
    0, 2, 4, 1, 10, 9, 52, 150, 158, 21, 49, 75, 14, 28, 3, 5, 6, 7, 8, 11, 12, 13, 15, 16, 17, 18, 19, 20, 27, 29, 50,
    51, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 100, 101, 151, 152,
    153, 154, 155, 156, 157, 159, 160, 161};
inline constexpr const char *JavaTerrainNames[]{
    "GRASS", "SAND", "STONE", "DIRT", "GRAVEL", "DEEP_SNOW", "HARDENED_CLAY", "DEEPSLATE", "MUD", "BEACHES",
    "PERMADIRT", "STONE_MIX", "NETHERRACK", "END_STONE", "SANDSTONE", "ROCK", "WATER", "LAVA", "SNOW", "CLAY",
    "COBBLESTONE", "MOSSY_COBBLESTONE", "SOUL_SAND", "OBSIDIAN", "BEDROCK", "DESERT", "NETHERLIKE", "RESOURCES",
    "MYCELIUM", "BARE_GRASS", "PODZOL", "RED_SAND", "WHITE_STAINED_CLAY", "ORANGE_STAINED_CLAY",
    "MAGENTA_STAINED_CLAY", "LIGHT_BLUE_STAINED_CLAY", "YELLOW_STAINED_CLAY", "LIME_STAINED_CLAY", "PINK_STAINED_CLAY",
    "GREY_STAINED_CLAY", "LIGHT_GREY_STAINED_CLAY", "CYAN_STAINED_CLAY", "PURPLE_STAINED_CLAY", "BLUE_STAINED_CLAY",
    "BROWN_STAINED_CLAY", "GREEN_STAINED_CLAY", "RED_STAINED_CLAY", "BLACK_STAINED_CLAY", "MESA", "RED_DESERT",
    "RED_SANDSTONE", "GRANITE", "DIORITE", "ANDESITE", "GRASS_PATH", "MAGMA", "TUFF", "BASALT", "BLACKSTONE",
    "SOUL_SOIL", "WARPED_NYLIUM", "CRIMSON_NYLIUM", "CALCITE", "BARE_BEACHES", "MOSS", "PALE_MOSS"};
inline constexpr auto JavaBiomeIds = [] {
    std::array<quint8, std::size_t(Biome::Count)> ids{};
    for (std::size_t i = 0; i < ids.size(); ++i) { ids[i] = BiomeTable[i].javaId; }
    return ids;
}();
static_assert(std::size(JavaTerrainIds) == BuiltinTerrainCount);
static_assert(std::size(JavaTerrainNames) == BuiltinTerrainCount);
static_assert(std::size(JavaBiomeIds) == int(Biome::Count));

inline constexpr quint8 JavaCustomTerrainIds[]{22, 23, 24, 25, 26, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40,
    41, 42, 43, 44, 45, 46, 47, 48, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93,
    94, 95, 96, 97, 98, 99, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116, 117, 118,
    119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139,
    140, 141, 142, 143, 144, 145, 146, 147, 148, 149};
static_assert(std::size(JavaCustomTerrainIds) == CustomTerrainCount);

inline quint8 javaTerrainId(Terrain terrain) {
    return isCustomTerrain(terrain) ? JavaCustomTerrainIds[int(terrain) - int(Terrain::CustomFirst)] : JavaTerrainIds[builtinTerrainIndex(terrain)];
}

inline QString javaTerrainName(Terrain terrain) {
    return isCustomTerrain(terrain) ? QStringLiteral("CUSTOM_%1").arg(int(terrain) - int(Terrain::CustomFirst) + 1)
                                   : QString::fromLatin1(JavaTerrainNames[builtinTerrainIndex(terrain)]);
}

inline int javaHeightFilterLevel(int height, int start, int fullStart, int fullEnd, int end) {
    if (height < start || height > end) { return 0; }
    if (height < fullStart) { return 15 - (fullStart - height) * 15 / (fullStart - start + 1); }
    if (height > fullEnd) { return 15 - (height - fullEnd) * 15 / (end - fullEnd + 1); }
    return 15;
}

QString javaCustomLayerId(const java::Object &layer);
std::optional<GroundCoverSettings> javaGroundCover(const java::Object &layer);
TerrainTheme javaFactoryTheme(const java::Object &factory, const World &world);
bool fillJavaTileFactory(const java::Object &factory, DimensionKey key, World &world, QRect retained);
TerrainMaterial readJavaMaterial(const java::Object &material);
void writeJavaProject(const Project &project, const QString &path, std::optional<qint64> clockMillis = std::nullopt);
void writeJavaTerrainPreset(const CustomTerrain &terrain, const QString &path);
void writeJavaObjectLayerPreset(const CustomObjectLayer &layer, const QString &path);
void writeJavaTunnelLayerPreset(const QString &id, const TunnelLayer &layer, const QString &path);
void writeJavaPlantLayerPreset(const QString &id, const PlantLayer &settings, const QString &path);
void writeJavaCombinedLayerPreset(const QString &id, const World &world, const QString &path);
void writeJavaGroundCoverPreset(const QString &id, const GroundCoverSettings &settings, const QString &path);
void writeJavaUndergroundPocketsPreset(const QString &id, const UndergroundPockets &settings, const QString &path);

struct JavaTileLayerBuffer {
    const java::Object *tile;
    QString layer;
    bool bitLayer;
    QByteArray bytes;
    bool custom = false;
    const java::Object *dimension = nullptr;
    bool remove = false;
};

struct JavaTileMapEdit {
    const java::Object *dimension;
    const World *world;
    std::vector<QPoint> addedTiles;
};

struct JavaNewDimension {
    DimensionKey key;
    const World *world;
};

struct JavaCustomTerrainEdit {
    Terrain slot;
    std::optional<CustomTerrain> definition;
};

struct JavaTerrainLayerEdit {
    const java::Object *dimension;
    const SurfaceSettings *settings;
    bool subsurfaceChanged;
};

struct JavaAnnotationEdit {
    const java::Object *dimension;
    const std::optional<AnnotationSettings> *settings;
};

struct JavaTreeSettingsEdit {
    const java::Object *dimension;
    const std::array<std::optional<TreeLayerSettings>, 4> *settings;
};

struct JavaFactoryTransformEdit {
    const java::Object *dimension;
    const QVector<HeightMapTransform> *transforms;
};

struct JavaExportSettingsEdit {
    const java::Object *dimension;
    const std::optional<DimensionExportSettings> *settings;  // null leaves the export settings unchanged
    std::optional<bool> populate;                             // Dimension.populate, when changed
    const QVector<CustomBiomeEntry> *customBiomes = nullptr;  // Dimension.customBiomes, when changed
};

struct JavaCavePatchEdit {
    const java::Object *dimension;
    Layer layer;
    const CaveLayerSettings *settings;
    std::array<bool, 2> changes;
};

using JavaLayerDefinition = std::variant<std::optional<GroundCoverSettings>, std::optional<UndergroundPockets>, std::optional<PlantLayer>,
                                         std::optional<CustomObjectLayer>>;

struct JavaCustomLayerEdit {
    const java::Object *dimension;
    const World *world;
    QString id;
    JavaLayerDefinition original;
};

struct JavaCombinedLayerEdit {
    const java::Object *dimension;
    const World *world;
    QMap<QString, std::optional<CombinedLayer>> original;
};

void patchJavaProject(java::Stream &graph, const java::Object &root, std::vector<JavaTileLayerBuffer> buffers,
                      const std::vector<JavaTileMapEdit> &tileMaps, const std::vector<JavaNewDimension> &dimensions,
                      const std::vector<JavaCustomTerrainEdit> &materials,
                      const std::vector<JavaTerrainLayerEdit> &terrainLayers,
                      const std::vector<JavaCustomLayerEdit> &customLayers, const std::vector<JavaCombinedLayerEdit> &combinedLayers,
                      const std::vector<JavaAnnotationEdit> &annotations,
                      const std::vector<JavaCavePatchEdit> &cavePatches,
                      const std::vector<JavaTreeSettingsEdit> &treeSettings = {}, const std::optional<QStringList> &dataPacks = {},
                      const std::vector<JavaFactoryTransformEdit> &factoryTransforms = {},
                      const std::vector<JavaExportSettingsEdit> &exportSettings = {});

} // namespace wp
