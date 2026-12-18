#pragma once

#include <limits>
#include <functional>
#include <memory>

#include "java_random.h"
#include "java_serialization.h"
#include "nbt.h"
#include "object_render.h"

#include <QRect>
#include <unordered_map>
#include <vector>

// WorldPainter 2.27.1's Custom Objects layer (org.pepsoft.worldpainter.layers.Bo2Layer): the object formats it reads
// (bo2, bo3, MCEdit .schematic, Sponge .schem and Minecraft structure .nbt files), the Java objects stored in .world
// projects, and the Bo2LayerExporter placement rules.
namespace wp {

// Object files and Java objects.
CustomObject loadCustomObject(const QString &path);
// directory: where a bo3 file's NBT files are; empty when unknown.
CustomObject loadCustomObject(const QString &name, const QString &suffix, const QByteArray &bytes, const QString &directory = {});
QStringList customObjectFileSuffixes();
std::optional<CustomObject> readJavaCustomObject(const java::Object &object);
// A serialized org.jnbt tag, its compounds in the order HashMap.readObject gives them.
std::optional<nbt::Tag> readJavaNbtTag(const java::Object *object);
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

// Material.invert: flips the vertical orientation (half, type, up/down, vertical_direction). For a legacy (block ID)
// format only when the flipped block has a block ID.
TerrainMaterial invertMaterial(const TerrainMaterial &material, bool nameBased);

// InvertedWorld: a view of a world upside down around maxHeight + minHeight - delta - 1, with flipped materials.
class InvertedObjectWorld : public ObjectWorld {
public:
    explicit InvertedObjectWorld(ObjectWorld &world, int delta = 0);
    const ObjectBlock &blockAt(int x, int y, int z) override;
    void setBlock(int x, int y, int z, const TerrainMaterial &material) override;
    int highestNonAirBlock(int x, int y) override;
    int minHeight() const override { return world_.minHeight(); }
    int maxHeight() const override { return world_.maxHeight(); }
    bool nameBased() const override { return world_.nameBased(); }
    bool waterloggedLeaves() const override { return world_.waterloggedLeaves(); }
    void addBlockEntity(int x, int y, const QByteArray &compound) override;
    void addEntity(double x, double y, double height, const QByteArray &compound) override;

private:
    bool inside(int z) const { return maxZ_ - z >= minHeight() && maxZ_ - z < maxHeight(); }
    ObjectWorld &world_;
    int maxZ_;
    ObjectBlock air_;
    std::unordered_map<QString, ObjectBlock> inverted_;
};

// An object as placed: possibly mirrored, then rotated (MirroredObject, RotatedObject).
struct PlacedObject {
    ObjectVector size;
    CustomObjectAttributes attributes;
    QVector<qint32> blocks;
    QVector<TerrainMaterial> palette;
    // Block entities with positions relative to the object: x, y (height) and z.
    std::vector<nbt::Tag> blockEntities;
    QVector<QVector<CustomObject::RandomChoice>> randomBlocks;
    // Entities with their position relative to the object (Minecraft x, height, z). cloned: the compound is a clone
    // (CompoundTag.clone, a default HashMap) rather than the object's own map.
    // ops: the transformations applied since the object's own entity, in order: {0, axis} a mirror (Entity.mirror,
    // axis 1 is the Y axis), {1, steps} a rotation (Entity.rotate). Each one clones the compound.
    struct Entity {
        nbt::Tag tag;
        std::array<double, 3> relPos{};
        bool deserialized = false;
        std::vector<std::pair<int, int>> ops;
        const void *origin = nullptr;
        int index = 0;
    };
    std::vector<Entity> entities;
    ObjectVector offset() const { return attributes.offset.value_or(ObjectVector{}); }
    qint32 blockAt(int x, int y, int z) const { return blocks[(qsizetype(x) * size.y + y) * size.z + z]; }
    // The palette index of a block value. A random block draws from WorldPainter's shared bo3 random generator, like
    // Bo3BlockSpec.getMaterial does on every read.
    qint32 material(qint32 value) const;
};
// Seed the shared generator bo3 RandomBlock lines draw from (Bo3BlockSpec.RANDOM).
void seedBo3Random(qint64 seed);
// The UUIDs given to entities placed from objects (UUID.randomUUID): from a java.util.Random with this seed filling
// the random bytes, or truly random without a seed.
void seedEntityUuids(std::optional<qint64> seed);
PlacedObject placeObject(const CustomObject &object);
// mirror: 0 none, 1 in the X axis (mirrorYAxis false), 2 in the Y axis (mirrorYAxis true).
PlacedObject transformObject(const PlacedObject &object, int mirror, int rotateSteps, bool nameBased);

// WPObjectExporter.WPObjectFixup: an object that has room on its own side of a region border but extends past it.
// WorldPainter places it after the surrounding regions have been written.
struct ObjectPlacementFixup {
    int x, y, z;
    bool floating;
    std::shared_ptr<const PlacedObject> object;
    // Terrain heights of the dimension the object was placed in (a tunnel floor); the world's own heights when empty.
    std::function<int(int x, int y)> heights = {};
    // Box with exclusive upper bounds (WPObjectExporter.getBounds).
    int x1() const { return x + object->offset().x; }
    int x2() const { return x1() + object->size.x; }
    int y1() const { return y + object->offset().y; }
    int y2() const { return y1() + object->size.y; }
    int z1() const { return z + object->offset().z; }
    int z2() const { return z1() + object->size.z; }
};

// WPObjectFixup.fixup without the post-processing: rechecks that there is room and renders the object. Returns
// whether it was placed.
bool applyObjectFixup(const World &world, const ObjectPlacementFixup &fixup, ObjectWorld &target, bool bottomless);

// Bo2LayerExporter.addFeatures for one layer. area is the region plus its 16 block border, exported the region itself;
// objects that do not fit in the exported region are returned as fixups like WorldPainter's WPObjectFixup.
std::vector<ObjectPlacementFixup> exportCustomObjects(const World &world, const CustomObjectLayer &layer, ObjectWorld &target,
                                                      QRect area, QRect exported, qint64 seed, bool bottomless);

// Bo2LayerExporter.apply (IncidentalLayerExporter): possibly places one object at x, y, z for an intensity of 0 to 100,
// measuring terrain with heights (the tunnel floor). Returns a fixup when the object extends past the exported area.
std::optional<ObjectPlacementFixup> applyCustomObject(const World &world, const CustomObjectLayer &layer, qint32 layerHash,
                                                      ObjectWorld &target, int x, int y, int z, int intensity, qint64 seed,
                                                      QRect exported, bool bottomless, std::function<int(int x, int y)> heights);

// Native project storage of a world's Custom Objects layers.
// Hand-placed objects (ObjectStamp): the object as placed, its footprint in WorldPainter columns, and rendering it
// block for block into the part of target inside clip.
PlacedObject placeStamp(const ObjectStamp &stamp, bool nameBased);
QRect stampFootprint(const ObjectStamp &stamp);
void renderStamp(const World &world, const ObjectStamp &stamp, ObjectWorld &target, QRect clip, bool bottomless);
QByteArray encodeStamps(const QVector<ObjectStamp> &stamps);
QVector<ObjectStamp> decodeStamps(const QByteArray &bytes);

QByteArray encodeObjectLayers(const QMap<QString, CustomObjectLayer> &layers);
QMap<QString, CustomObjectLayer> decodeObjectLayers(const QByteArray &bytes, qsizetype cells);

// The parts of WorldPainter's post processors (Java1_15PostProcessor, Java1_2PostProcessor) that apply to placed
// objects: covered grass, mycelium and farmland turn to dirt, and, when the leaves step is skipped (persistentLeaves),
// every leaf block becomes persistent like WorldPainter's makeAllLeavesPersistent.
// minZ and maxZ limit the processed heights like Java's post-processing volume; by default every height is processed.
void postProcessObjects(ObjectWorld &world, int x1, int x2, int y1, int y2,
                        int minZ = std::numeric_limits<int>::min(), int maxZ = std::numeric_limits<int>::max(), bool persistentLeaves = true);

} // namespace wp
