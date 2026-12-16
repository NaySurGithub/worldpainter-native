#pragma once

#include "terrain.h"

namespace wp::java {
struct Object;
struct Stream;
}

namespace wp {

inline constexpr quint8 JavaTerrainIds[]{0, 2, 4, 1, 10, 9, 52, 150, 158, 21, 49, 75, 14, 28, 3};
inline constexpr quint8 JavaBiomeIds[]{1, 4, 2, 0, 12, 5, 37, 21, 6, 8, 9, 7, 10, 11, 24, 30, 127, 174, 175};
static_assert(std::size(JavaTerrainIds) == int(Terrain::Count));
static_assert(std::size(JavaBiomeIds) == int(Biome::Count));

void writeJavaProject(const Project &project, const QString &path, std::optional<qint64> clockMillis = std::nullopt);

struct JavaTileLayerBuffer {
    const java::Object *tile;
    QString layer;
    bool bitLayer;
    QByteArray bytes;
};

void patchJavaTileLayers(java::Stream &graph, std::vector<JavaTileLayerBuffer> buffers);

} // namespace wp
