#pragma once

#include "terrain.h"

namespace wp {

struct LegacyImport {
    World world;
    QByteArray sourceBytes;
    int skippedDimensions = 0;
    bool convertedMaterials = false;
    bool convertedLayers = false;
};

LegacyImport readLegacyWorld(const QString &path);
void writeLegacyCopy(QByteArrayView source, const World &world, const QString &path);

} // namespace wp
