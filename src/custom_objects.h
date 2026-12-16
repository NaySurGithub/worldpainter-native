#pragma once

#include "java_random.h"
#include "java_serialization.h"
#include "nbt.h"
#include "object_render.h"

#include <QRect>
#include <vector>

// WorldPainter 2.27.1's Custom Objects layer (org.pepsoft.worldpainter.layers.Bo2Layer): the object formats it reads
// (bo2, bo3, MCEdit .schematic, Sponge .schem and Minecraft structure .nbt files), the Java objects stored in .world
// projects, and the Bo2LayerExporter placement rules.
namespace wp {

// Object files and Java objects.
CustomObject loadCustomObject(const QString &path);
CustomObject loadCustomObject(const QString &name, const QString &suffix, const QByteArray &bytes);
QStringList customObjectFileSuffixes();
std::optional<CustomObject> readJavaCustomObject(const java::Object &object);
bool isCustomObjectLayer(const java::Object &layer);
std::optional<CustomObjectLayer> readCustomObjectLayer(const java::Object &layer);
bool validCustomObjectLayer(const CustomObjectLayer &layer);
// The bytes Java's ObjectOutputStream writes for a Custom Objects layer it has just read: the object graph with every
// HashMap rebuilt the way HashMap.readObject sizes and orders it.
QByteArray reserializeJavaLayer(const java::Object &layer);

// Block transformations of rotated and mirrored objects (Material.rotate and Material.mirror).
TerrainMaterial rotateMaterial(const TerrainMaterial &material, int steps, bool nameBased);
// axis: 0 = mirror in the X axis (Direction.SOUTH), 1 = mirror in the Y axis (Direction.EAST).
TerrainMaterial mirrorMaterial(const TerrainMaterial &material, int axis, bool nameBased);

// An object as placed: possibly mirrored, then rotated (MirroredObject, RotatedObject).
struct PlacedObject {
    ObjectVector size;
    CustomObjectAttributes attributes;
    QVector<qint32> blocks;
    QVector<TerrainMaterial> palette;
    // Block entities with positions relative to the object: x, y (height) and z.
    std::vector<nbt::Tag> blockEntities;
    ObjectVector offset() const { return attributes.offset.value_or(ObjectVector{}); }
    qint32 blockAt(int x, int y, int z) const { return blocks[(qsizetype(x) * size.y + y) * size.z + z]; }
};
PlacedObject placeObject(const CustomObject &object);
// mirror: 0 none, 1 in the X axis (mirrorYAxis false), 2 in the Y axis (mirrorYAxis true).
PlacedObject transformObject(const PlacedObject &object, int mirror, int rotateSteps, bool nameBased);

struct ObjectPlacementFixup {
    int x, y, z;
    bool floating;
};

// Bo2LayerExporter.addFeatures for one layer. area is the region plus its 16 block border, exported the region itself;
// objects that do not fit in the exported region are returned as fixups like WorldPainter's WPObjectFixup.
std::vector<ObjectPlacementFixup> exportCustomObjects(const World &world, const CustomObjectLayer &layer, ObjectWorld &target,
                                                      QRect area, QRect exported, qint64 seed, bool bottomless);

// Native project storage of a world's Custom Objects layers.
QByteArray encodeObjectLayers(const QMap<QString, CustomObjectLayer> &layers);
QMap<QString, CustomObjectLayer> decodeObjectLayers(const QByteArray &bytes, qsizetype cells);

// The parts of WorldPainter's post processors (Java1_15PostProcessor, Java1_2PostProcessor) that apply to placed
// objects: covered grass, mycelium and farmland turn to dirt, and leaves become persistent because the exporter does
// not calculate leaf distances (WorldPainter's behaviour when the leaves step is skipped).
void postProcessObjects(ObjectWorld &world, int x1, int x2, int y1, int y2);

} // namespace wp
