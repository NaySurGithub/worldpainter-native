#pragma once

#include "terrain.h"

namespace wp {

struct LegacyImport {
    World world;
    QByteArray sourceBytes;
    QMap<DimensionKey, World> otherDimensions;
    WorldOptions options;
    int skippedDimensions = 0;
    bool convertedMaterials = false;
    bool convertedLayers = false;
    Project project() const;
};

LegacyImport readLegacyWorld(const QString &path);
CustomTerrain readJavaTerrainPreset(const QString &path);
std::pair<QString, GroundCoverSettings> readJavaGroundCoverPreset(const QString &path);
std::pair<QString, CustomLayerPreset> readJavaLayerPreset(const QString &path);
QMap<Terrain, CustomTerrain> readLegacyTerrainPresets(const QString &path);
bool legacyTerrainDependency(QByteArrayView source, Terrain slot, const QList<DimensionKey> &editableDimensions);
TerrainTheme legacyFactoryTheme(QByteArrayView source, DimensionKey key, const World &world);
bool fillLegacyFactoryTerrain(QByteArrayView source, DimensionKey key, World &world, QRect retained);
void writeLegacyCopy(QByteArrayView source, const World &world, const QString &path);
void writeLegacyCopy(QByteArrayView source, const Project &project, const QString &path);

} // namespace wp
