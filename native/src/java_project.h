#pragma once

#include "terrain.h"

namespace wp::java {
struct Object;
struct Stream;
}

namespace wp {

inline constexpr quint8 JavaTerrainIds[]{0, 2, 4, 1, 10, 9, 52, 150, 158, 21, 49, 75, 14, 28, 3};
inline constexpr const char *JavaTerrainNames[]{"GRASS", "SAND", "STONE", "DIRT", "GRAVEL", "DEEP_SNOW",
    "HARDENED_CLAY", "DEEPSLATE", "MUD", "BEACHES", "PERMADIRT", "STONE_MIX", "NETHERRACK", "END_STONE", "SANDSTONE"};
inline constexpr quint8 JavaBiomeIds[]{1, 4, 2, 0, 12, 5, 37, 21, 6, 8, 9, 7, 10, 11, 24, 30, 127, 174, 175};
static_assert(std::size(JavaTerrainIds) == int(Terrain::Count));
static_assert(std::size(JavaTerrainNames) == int(Terrain::Count));
static_assert(std::size(JavaBiomeIds) == int(Biome::Count));

inline int javaHeightFilterLevel(int height, int start, int fullStart, int fullEnd, int end) {
    if (height < start || height > end) { return 0; }
    if (height < fullStart) { return 15 - (fullStart - height) * 15 / (fullStart - start + 1); }
    if (height > fullEnd) { return 15 - (height - fullEnd) * 15 / (end - fullEnd + 1); }
    return 15;
}

bool fillJavaTileFactory(const java::Object &factory, DimensionKey key, World &world, QRect retained);
void writeJavaProject(const Project &project, const QString &path, std::optional<qint64> clockMillis = std::nullopt);

struct JavaTileLayerBuffer {
    const java::Object *tile;
    QString layer;
    bool bitLayer;
    QByteArray bytes;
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

void patchJavaProject(java::Stream &graph, const java::Object &root, std::vector<JavaTileLayerBuffer> buffers,
                      const std::vector<JavaTileMapEdit> &tileMaps, const std::vector<JavaNewDimension> &dimensions);

} // namespace wp
