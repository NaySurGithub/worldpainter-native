#pragma once

#include "terrain.h"

namespace wp {

struct LegacyImport {
    World world;
    QByteArray sourceBytes;
    QMap<DimensionKey, World> otherDimensions;
    int skippedDimensions = 0;
    bool convertedMaterials = false;
    bool convertedLayers = false;
    Project project() const;
};

LegacyImport readLegacyWorld(const QString &path);
std::optional<Cell> legacyFlatFactoryCell(QByteArrayView source, DimensionKey key, float height, int water);
void writeLegacyCopy(QByteArrayView source, const World &world, const QString &path);
void writeLegacyCopy(QByteArrayView source, const Project &project, const QString &path);

} // namespace wp
