#pragma once

#include "custom_terrain.h"
#include "terrain.h"

#include <algorithm>
#include <functional>
#include <string_view>

// Places WorldPainter objects (plants, and later custom objects) into an exported Minecraft world, following the
// rules of WorldPainter 2.27.1's object exporter. Coordinates use WorldPainter's convention: x and y are horizontal
// (y is Minecraft's Z) and z is the height.
namespace wp {

// Compares a material name with a UTF-16 literal; the length of a literal is known when it is compiled.
inline bool sameName(const QString &id, std::u16string_view name) {
    return id.size() == qsizetype(name.size()) &&
           std::equal(name.begin(), name.end(), reinterpret_cast<const char16_t *>(id.utf16()));
}

struct ObjectBlock {
    TerrainMaterial material;
    TerrainMaterialInfo info;
    bool containsWater = false;
    bool empty = false;
    bool moddedName = false;
    // The snowy property: 0 when the block has none, 1 when false, 2 when true.
    quint8 snowy = 0;
    // grass_block, mycelium, farmland, dirt_path or grass_path: turns to dirt when covered.
    bool coveredToDirt = false;
    // warped or crimson nylium: turns to netherrack under an opaque block.
    bool nylium = false;
    // Cached by the plant post-processing: whether a support rule applies to this block (-1 until known).
    mutable qint8 plantRule = -1;
    bool modded() const { return moddedName; }
    bool named(std::u16string_view name) const { return sameName(material.id, name); }
    bool solid() const { return !info.veryInsubstantial; }
    bool opaque() const { return info.opacity == 15; }
};

ObjectBlock describeBlock(const TerrainMaterial &material);
TerrainMaterial withProperty(TerrainMaterial material, const QString &name, const QString &value);

class ObjectWorld {
public:
    virtual ~ObjectWorld() = default;
    // The returned description stays valid until the world is destroyed.
    virtual const ObjectBlock &blockAt(int x, int y, int z) = 0;
    virtual void setBlock(int x, int y, int z, const TerrainMaterial &material) = 0;
    virtual int highestNonAirBlock(int x, int y) = 0;
    virtual int minHeight() const = 0;
    virtual int maxHeight() const = 0;
    // Whether the target format stores blocks by name (Minecraft 1.13 and later).
    virtual bool nameBased() const = 0;
    virtual bool waterloggedLeaves() const { return nameBased(); }
    // Adds a block entity (an NBT compound with its absolute x, y and z already set) to the chunk holding x, y.
    virtual void addBlockEntity(int x, int y, const QByteArray &compound) { Q_UNUSED(x) Q_UNUSED(y) Q_UNUSED(compound) }
    // Adds an entity (an NBT compound whose Pos is already set) to the chunk holding x, y (MinecraftWorld.addEntity).
    virtual void addEntity(double x, double y, double height, const QByteArray &compound) {
        Q_UNUSED(x) Q_UNUSED(y) Q_UNUSED(height) Q_UNUSED(compound)
    }
};

struct ObjectShape {
    enum class Collision { None, Solid, All };
    int width = 1, depth = 1, height = 1;
    QPoint offset;
    int offsetZ = 0;
    std::function<bool(int dx, int dy, int dz)> mask;
    std::function<TerrainMaterial(int dx, int dy, int dz)> material;
    Collision undergroundMode = Collision::All;
    bool extendFoundation = false;
    bool connectBlocks = false;
    bool manageWaterlogged = true;
    // WPObject.LEAF_DECAY_*: 1 leaves leaves unchanged, 2 makes them decay, 3 makes them persistent.
    int leafDecay = 1;
};

void placeBlock(ObjectWorld &world, int x, int y, int z, TerrainMaterial material, bool connectBlocks, bool manageWaterlogged, int leafDecay = 1);
void renderObject(ObjectWorld &world, const ObjectShape &object, int x, int y, int z,
                  const std::function<int(int x, int y)> &terrainHeight, bool bottomless, bool obliterate = false);

} // namespace wp
