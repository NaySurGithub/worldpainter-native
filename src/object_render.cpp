#include "object_render.h"

#include <array>

namespace wp {

namespace {

bool containsWater(const TerrainMaterial &material, const TerrainMaterialInfo &info) {
    return info.watery || material.properties.value("waterlogged") == "true" ||
           (material.id == u"minecraft:water" && material.properties.value("level", "0") == "0");
}

bool isEmpty(const TerrainMaterial &material) {
    return material.id == u"minecraft:air" || material.id == u"minecraft:cave_air" || material.id == u"minecraft:void_air" ||
           material.id == u"minecraft:light";
}

bool connecting(const TerrainMaterial &material) {
    return material.id.endsWith(u"_fence") || material.id.endsWith(u"glass_pane") || material.id == u"minecraft:iron_bars";
}

bool wouldConnect(const ObjectBlock &one, const ObjectBlock &two) {
    if (one.info.veryInsubstantial || two.info.veryInsubstantial) { return false; }
    if (connecting(one.material) || one.named(u"minecraft:cobblestone_wall") || connecting(two.material) ||
        two.named(u"minecraft:cobblestone_wall")) {
        return one.material.id == two.material.id || (one.solid() && one.opaque()) || (two.solid() && two.opaque());
    }
    return false;
}

} // namespace

ObjectBlock describeBlock(const TerrainMaterial &material) {
    ObjectBlock block{material, terrainMaterialInfo(material)};
    block.containsWater = containsWater(material, block.info);
    block.empty = isEmpty(material);
    block.moddedName = !material.id.startsWith(u"minecraft:");
    const auto snowy = material.properties.constFind(QStringLiteral("snowy"));
    block.snowy = snowy == material.properties.cend() ? 0 : *snowy == u"true" ? 2 : 1;
    block.coveredToDirt = block.named(u"minecraft:grass_block") || block.named(u"minecraft:mycelium") || block.named(u"minecraft:farmland") ||
                          block.named(u"minecraft:dirt_path") || block.named(u"minecraft:grass_path");
    block.nylium = block.named(u"minecraft:warped_nylium") || block.named(u"minecraft:crimson_nylium");
    return block;
}

TerrainMaterial withProperty(TerrainMaterial material, const QString &name, const QString &value) {
    auto properties = material.properties;
    properties.insert(name, value);
    auto order = material.orderedPropertyNames();
    if (!order.contains(name)) { order.append(name); }
    material = resolveTerrainMaterial(material.id, std::move(properties));
    material.propertyOrder = std::move(order);
    return material;
}

void placeBlock(ObjectWorld &world, int x, int y, int z, TerrainMaterial material, bool connectBlocks, bool manageWaterlogged, int leafDecay) {
    if (leafDecay != 1 && terrainMaterialInfo(material).leaf) {
        material = withProperty(std::move(material), "persistent", leafDecay == 2 ? "false" : "true");
    }
    const auto existing = world.blockAt(x, y, z);
    auto placed = describeBlock(material);
    if (manageWaterlogged && (existing.info.opacity < 15 || existing.info.properties.contains("waterlogged")) &&
        (placed.info.leaf ? world.waterloggedLeaves() : placed.info.properties.contains("waterlogged"))) {
        material = withProperty(std::move(material), "waterlogged", existing.containsWater ? "true" : "false");
        placed = describeBlock(material);
    }
    // Directions in WorldPainter's order: west, north, east, south.
    static constexpr std::array<std::pair<int, int>, 4> steps{{{-1, 0}, {0, -1}, {1, 0}, {0, 1}}};
    static const std::array<QString, 4> sides{"west", "north", "east", "south"};
    static const std::array<QString, 4> opposite{"east", "south", "west", "north"};
    std::array<bool, 4> reverse{};
    if (connectBlocks) {
        const bool connector = connecting(material);
        if (connector || (placed.solid() && placed.opaque())) {
            for (int i = 0; i < 4; ++i) {
                if (!wouldConnect(placed, world.blockAt(x + steps[i].first, y + steps[i].second, z))) { continue; }
                if (connector) { material = withProperty(std::move(material), sides[i], "true"); }
                reverse[i] = true;
            }
            if (connector) { placed = describeBlock(material); }
        }
    }
    if (!placed.info.veryInsubstantial || !existing.containsWater || placed.containsWater || placed.empty) {
        world.setBlock(x, y, z, material);
        if (connectBlocks) {
            for (int i = 0; i < 4; ++i) {
                if (!reverse[i]) { continue; }
                const int nx = x + steps[i].first, ny = y + steps[i].second;
                const auto neighbour = world.blockAt(nx, ny, z);
                if (connecting(neighbour.material)) { world.setBlock(nx, ny, z, withProperty(neighbour.material, opposite[i], "true")); }
            }
        }
    }
}

void renderObject(ObjectWorld &world, const ObjectShape &object, int x, int y, int z,
                  const std::function<int(int x, int y)> &terrainHeight, bool bottomless, bool obliterate) {
    const int minHeight = world.minHeight(), maxHeight = world.maxHeight();
    if (z + object.offsetZ + object.height - 1 >= maxHeight) { return; }
    using Collision = ObjectShape::Collision;
    for (int dx = 0; dx < object.width; ++dx) {
        for (int dy = 0; dy < object.depth; ++dy) {
            const int worldX = x + dx + object.offset.x(), worldY = y + dy + object.offset.y();
            const int ground = terrainHeight(worldX, worldY);
            for (int dz = 0; dz < object.height; ++dz) {
                if (object.mask && !object.mask(dx, dy, dz)) { continue; }
                const auto material = object.material(dx, dy, dz);
                const int worldZ = z + dz + object.offsetZ;
                if (worldZ < minHeight + (bottomless || obliterate ? 0 : 1)) { continue; }
                const auto place = [&] { placeBlock(world, worldX, worldY, worldZ, material, object.connectBlocks, object.manageWaterlogged, object.leafDecay); };
                if (obliterate) {
                    place();
                } else {
                    const auto existing = world.blockAt(worldX, worldY, worldZ);
                    if (worldZ <= ground) {
                        if (object.undergroundMode == Collision::All) { place(); }
                        else if (object.undergroundMode == Collision::Solid) { if (!terrainMaterialInfo(material).veryInsubstantial) { place(); } }
                        else if (existing.info.veryInsubstantial) { place(); }
                    } else if (existing.info.veryInsubstantial) {
                        place();
                    }
                }
                if (object.extendFoundation && dz == 0 && ground != std::numeric_limits<int>::min() && worldZ > ground &&
                    !terrainMaterialInfo(material).veryInsubstantial) {
                    for (int legZ = worldZ - 1; legZ >= minHeight && world.blockAt(worldX, worldY, legZ).info.veryInsubstantial; --legZ) {
                        placeBlock(world, worldX, worldY, legZ, material, object.connectBlocks, object.manageWaterlogged, object.leafDecay);
                    }
                }
            }
        }
    }
}

} // namespace wp
