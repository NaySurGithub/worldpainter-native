#pragma once
#include <QHash>
#include <QSet>

#include "terrain.h"

namespace wp {

bool validCustomTerrain(const CustomTerrain &terrain);
QByteArray encodeCustomTerrain(const QMap<Terrain, CustomTerrain> &terrain);
QMap<Terrain, CustomTerrain> decodeCustomTerrain(QByteArrayView bytes);
bool validGroundCover(const GroundCoverSettings &layer);
QByteArray encodeGroundCover(const QMap<QString, GroundCoverLayer> &layers, qsizetype columns);
QMap<QString, GroundCoverLayer> decodeGroundCover(QByteArrayView bytes, qsizetype columns);
bool validUndergroundPockets(const UndergroundPockets &pockets);
QByteArray encodeUndergroundPockets(const QMap<QString, UndergroundPockets> &layers, qsizetype columns);
QMap<QString, UndergroundPockets> decodeUndergroundPockets(QByteArrayView bytes, qsizetype columns);
TerrainMaterial legacyTerrainMaterial(int blockType, int data);
TerrainMaterial resolveTerrainMaterial(QString id, QMap<QString, QString> properties);
float perlinThreshold(float promillage);

struct TerrainMaterialInfo {
    int opacity = 15;
    int light = 0;
    bool insubstantial = false;
    bool veryInsubstantial = false;
    bool watery = false;
    bool leaf = false;
    QRgb color = 0xffb05eb5;
    bool receivesLight = false;
    bool natural = false;
    bool vegetation = false;
    // The properties this block type supports (Material.hasProperty), whether or not they are set.
    QStringList properties;
    // Further columns of WorldPainter's materials database (Material.terrain, resource, tileEntity, treeRelated), and
    // whether the block is in it at all.
    bool terrain = false;
    bool resource = false;
    bool tileEntity = false;
    bool treeRelated = false;
    bool known = false;
};

const QHash<QString, QSet<QString>> &tileEntityBlocks();
// Every modern block name in WorldPainter's materials database, sorted.
const QStringList &knownBlockIds();
TerrainMaterialInfo terrainMaterialInfo(const TerrainMaterial &material);

} // namespace wp
