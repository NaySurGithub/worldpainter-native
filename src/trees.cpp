#include "trees.h"

#include "custom_terrain.h"
#include "java_random.h"
#include "perlin_noise.h"

#include <cmath>
#include <limits>
#include <memory>
#include <numbers>

namespace wp {

namespace {

constexpr int NoHeight = std::numeric_limits<int>::min();
constexpr float SmallBlobs = 16.411f;
constexpr qint64 MushroomSeedOffset = 61380672;

TerrainMaterial material(const char *id, std::initializer_list<std::pair<const char *, const char *>> properties, int blockType, int data) {
    QMap<QString, QString> values;
    QStringList order;
    for (const auto &[name, value] : properties) {
        values.insert(QString::fromLatin1(name), QString::fromLatin1(value));
        order.append(QString::fromLatin1(name));
    }
    auto result = resolveTerrainMaterial(QString::fromLatin1(id), std::move(values));
    result.propertyOrder = std::move(order);
    result.blockType = blockType;
    result.blockData = data;
    return result;
}

// The blocks of WorldPainter 2.27.1's tree types, with Material's property order and legacy IDs.
struct TreeBlocks {
    enum Wood { Oak, Birch, Spruce, Jungle };
    std::array<TerrainMaterial, 4> logs{
        material("minecraft:oak_log", {{"axis", "y"}}, 17, 0), material("minecraft:birch_log", {{"axis", "y"}}, 17, 2),
        material("minecraft:spruce_log", {{"axis", "y"}}, 17, 1), material("minecraft:jungle_log", {{"axis", "y"}}, 17, 3)};
    std::array<TerrainMaterial, 4> caps{
        material("minecraft:oak_wood", {{"axis", "y"}}, 17, 12), material("minecraft:birch_wood", {{"axis", "y"}}, 17, 14),
        material("minecraft:spruce_wood", {{"axis", "y"}}, 17, 13), material("minecraft:jungle_wood", {{"axis", "y"}}, 17, 15)};
    std::array<TerrainMaterial, 4> leaves{
        material("minecraft:oak_leaves", {{"persistent", "false"}}, 18, 0),
        material("minecraft:birch_leaves", {{"persistent", "false"}}, 18, 2),
        material("minecraft:spruce_leaves", {{"persistent", "false"}}, 18, 1),
        material("minecraft:jungle_leaves", {{"persistent", "false"}}, 18, 3)};
    // Jungle branches: Material.get(BLK_WOOD, data | 8) and (data | 4).
    TerrainMaterial jungleBranchZ = material("minecraft:jungle_log", {{"axis", "z"}}, 17, 11);
    TerrainMaterial jungleBranchX = material("minecraft:jungle_log", {{"axis", "x"}}, 17, 7);
    TerrainMaterial dirt = material("minecraft:dirt", {}, 3, 0);
    TerrainMaterial brownMushroom = material("minecraft:brown_mushroom", {}, 39, 0);
    TerrainMaterial redMushroom = material("minecraft:red_mushroom", {}, 40, 0);
    TerrainMaterial lilyPad = material("minecraft:lily_pad", {}, 111, 0);
    // Vines by the sides they hang on (bit 0 north, 1 east, 2 south, 3 west).
    std::array<TerrainMaterial, 16> vines;
    // Cocoa by age and facing (Direction order: north, east, south, west).
    std::array<std::array<TerrainMaterial, 4>, 3> cocoa;

    TreeBlocks() {
        for (int mask = 1; mask < 16; ++mask) {
            const auto side = [&](int bit) { return (mask & (1 << bit)) ? "true" : "false"; };
            const int data = (mask & 4 ? 1 : 0) | (mask & 8 ? 2 : 0) | (mask & 1 ? 4 : 0) | (mask & 2 ? 8 : 0);
            vines[mask] = material("minecraft:vine", {{"east", side(1)}, {"south", side(2)}, {"north", side(0)}, {"west", side(3)},
                                                      {"up", "false"}, {"down", "false"}}, 106, data);
        }
        static constexpr const char *facings[]{"north", "east", "south", "west"};
        static constexpr int legacyFacing[]{2, 3, 0, 1};
        static constexpr const char *ages[]{"0", "1", "2"};
        for (int age = 0; age < 3; ++age) {
            for (int facing = 0; facing < 4; ++facing) {
                cocoa[age][facing] = material("minecraft:cocoa", {{"facing", facings[facing]}, {"age", ages[age]}}, 127,
                                              legacyFacing[facing] | (age << 2));
            }
        }
    }
};

const TreeBlocks &blocks() {
    static const TreeBlocks value;
    return value;
}

bool sustainsLeaves(const ObjectBlock &block) {
    const auto &id = block.material.id;
    return id.endsWith(u"_log") || id.endsWith(u"_wood") || id == u"minecraft:crimson_hyphae" || id == u"minecraft:crimson_stem" ||
           id == u"minecraft:warped_hyphae" || id == u"minecraft:warped_stem";
}

bool isAir(const ObjectBlock &block) { return block.empty && !block.named(u"minecraft:light"); }

// Cursor.isFreeOrInsubstantial.
bool freeOrInsubstantial(const ObjectBlock &block) { return isAir(block) || block.info.insubstantial; }

// MathUtils.getDistance for whole numbers.
float distance(int x, int y) { return float(std::sqrt(double(x * x + y * y))); }
float distance(int x, int y, int z) { return float(std::sqrt(double(x * x + y * y + z * z))); }

// Math.round(float).
int roundFloat(float value) { return int(std::floor(value + 0.5f)); }

// Direction.getDx and getDy in Direction order (north, east, south, west).
constexpr int DirectionDx[]{0, 1, 0, -1};
constexpr int DirectionDy[]{-1, 0, 1, 0};

class TreeType {
public:
    TreeType(const TerrainMaterial &trunk, const TerrainMaterial &cap, const TerrainMaterial &leaves)
        : trunk_(trunk), cap_(cap), leaves_(leaves) {}
    virtual ~TreeType() = default;
    virtual void render(int x, int y, int height, int strength, ObjectWorld &world, JavaRandom &random, bool bottomless) = 0;

protected:
    virtual void renderTrunk(int x, int y, int height, int size, ObjectWorld &world) {
        for (int i = 1; i < size; ++i) { world.setBlock(x, y, height + i, trunk_); }
        world.setBlock(x, y, height + size, cap_);
    }

    virtual void maybePlaceLeaves(int x, int y, int h, int r, float distance, ObjectWorld &world, JavaRandom &random) {
        if (world.blockAt(x, y, h).empty && float((r > 0) ? random.nextInt(r) : 0) + 1.5f >= distance) {
            world.setBlock(x, y, h, leaves_);
        }
    }

    void renderVines(int x, int y, int z, int size, ObjectWorld &world, JavaRandom &random, int incidence = 5, int lengthBase = 3,
                     int lengthVariation = 4) {
        const int r = std::max(1, std::min(size / 2 + 1, 4));
        const int minZ = world.minHeight(), maxZ = world.maxHeight() - 1;
        for (int dz = 0; dz <= size + r; ++dz) {
            if (z + dz > maxZ) { break; }
            for (int dx = -r; dx <= r; ++dx) {
                for (int dy = -r; dy <= r; ++dy) {
                    if (random.nextInt(incidence) != 0) { continue; }
                    if (!freeOrInsubstantial(world.blockAt(x + dx, y + dy, z + dz))) { continue; }
                    const int direction = random.nextInt(4);
                    const auto &front = world.blockAt(x + dx + DirectionDx[direction], y + dy + DirectionDy[direction], z + dz);
                    if (!front.info.leaf && !sustainsLeaves(front)) { continue; }
                    const int length = random.nextInt(lengthVariation) + lengthBase;
                    for (int i = 0; i < length; ++i) {
                        if (z + dz - i <= minZ || !addVine(world, x + dx, y + dy, z + dz - i, direction)) { break; }
                    }
                }
            }
        }
    }

    const TerrainMaterial &trunk_, &cap_, &leaves_;

private:
    static bool addVine(ObjectWorld &world, int x, int y, int z, int direction) {
        const auto &existing = world.blockAt(x, y, z);
        const bool vine = existing.named(u"minecraft:vine");
        if (!existing.empty && !vine) { return false; }
        int mask = 1 << direction;
        if (vine) {
            static const std::array<QString, 4> sides{"north", "east", "south", "west"};
            for (int i = 0; i < 4; ++i) {
                if (existing.material.properties.value(sides[i]) == u"true") { mask |= 1 << i; }
            }
        }
        world.setBlock(x, y, z, blocks().vines[mask]);
        return true;
    }
};

class DeciduousTree : public TreeType {
public:
    using TreeType::TreeType;
    void render(int x, int y, int height, int strength, ObjectWorld &world, JavaRandom &random, bool) override {
        const int size = std::min(2 + strength / 3, 5) + random.nextInt(3);
        if (height + size >= world.maxHeight()) { return; }
        renderTrunk(x, y, height, size, world);
        renderCanopy(x, y, height, size, world, random);
    }

protected:
    void renderCanopy(int x, int y, int height, int size, ObjectWorld &world, JavaRandom &random) {
        const int r = std::max(1, std::min(size / 2 + 1, 4));
        const int maxZ = world.maxHeight() - 1;
        for (int z = 0; z <= size + r; ++z) {
            if (height + z > maxZ) { break; }
            float d = float(std::abs(z - size - 1));
            if (z > size) { maybePlaceLeaves(x, y, height + z, r, d, world, random); }
            const int maxDistance = std::min(4 - std::abs(z - size), r);
            for (int dd = 1; dd <= maxDistance; ++dd) {
                for (int i = 0; i < dd; ++i) {
                    d = distance(dd - i, i, z - size - 1);
                    maybePlaceLeaves(x - dd + i, y - i, height + z, r, d, world, random);
                    maybePlaceLeaves(x + i, y - dd + i, height + z, r, d, world, random);
                    maybePlaceLeaves(x + dd - i, y + i, height + z, r, d, world, random);
                    maybePlaceLeaves(x - i, y + dd - i, height + z, r, d, world, random);
                }
            }
        }
    }
};

class SwampTree : public DeciduousTree {
public:
    using DeciduousTree::DeciduousTree;
    void render(int x, int y, int height, int strength, ObjectWorld &world, JavaRandom &random, bool) override {
        const int size = std::min(2 + strength / 3, 5) + random.nextInt(3);
        if (height + size >= world.maxHeight()) { return; }
        renderTrunk(x, y, height, size, world);
        renderCanopy(x, y, height, size, world, random);
        renderVines(x, y, height, size, world, random);
    }
};

class PineTree : public TreeType {
public:
    using TreeType::TreeType;
    void render(int x, int y, int height, int strength, ObjectWorld &world, JavaRandom &random, bool) override {
        const int size = std::min(5 + strength / 2, 7) + random.nextInt(3);
        if (height + size >= world.maxHeight()) { return; }
        renderTrunk(x, y, height, size, world);
        const int canopyTop = std::min(size + 5, int(float(size) * 1.5625f)) - random.nextInt(2);
        const int canopyStart = std::min(size / 2 + 1, 4 + random.nextInt(3));
        const int canopyHeight = canopyTop - canopyStart + 1;
        const int maxZ = world.maxHeight() - 1;
        for (int z = 0; z < canopyHeight; ++z) {
            if (height + z + canopyStart > maxZ) { break; }
            const int r = (canopyHeight - z) * 4 / 10;
            const int h = height + z + canopyStart;
            if (z + canopyStart > size) { maybePlaceLeaves(x, y, h, r, 0.0f, world, random); }
            const int maxDistance = std::min(4 - (z + canopyStart - size), r);
            if (r <= 0) { continue; }
            for (int dd = 1; dd <= maxDistance; ++dd) {
                for (int i = 0; i < dd; ++i) {
                    const float d = distance(dd - i, i);
                    maybePlaceLeaves(x - dd + i, y - i, h, r, d, world, random);
                    maybePlaceLeaves(x + i, y - dd + i, h, r, d, world, random);
                    maybePlaceLeaves(x + dd - i, y + i, h, r, d, world, random);
                    maybePlaceLeaves(x - i, y + dd - i, h, r, d, world, random);
                }
            }
        }
    }
};

class Bush : public TreeType {
public:
    using TreeType::TreeType;
    void render(int x, int y, int height, int strength, ObjectWorld &world, JavaRandom &random, bool bottomless) override {
        world.setBlock(x, y, height + 1, trunk_);
        const int r = strength < 2 ? 2 : 2 + random.nextInt(std::min(strength, 6) / 2);
        const int minZ = world.minHeight() + (bottomless ? 0 : 1), maxZ = world.maxHeight() - 1;
        for (int dz = -r; dz <= r; ++dz) {
            const int z = height + dz;
            if (z < minZ || z > maxZ) { break; }
            float d = float(std::abs(dz - 1));
            maybePlaceLeaves(x, y, z, r, d, world, random);
            const int maxDistance = std::min(4 - std::abs(dz - 1), r);
            for (int dd = 1; dd <= maxDistance; ++dd) {
                for (int i = 0; i < dd; ++i) {
                    d = distance(dd - i, i, dz - 1);
                    maybePlaceLeaves(x - dd + i, y - i, z, r, d, world, random);
                    maybePlaceLeaves(x + i, y - dd + i, z, r, d, world, random);
                    maybePlaceLeaves(x + dd - i, y + i, z, r, d, world, random);
                    maybePlaceLeaves(x - i, y + dd - i, z, r, d, world, random);
                }
            }
        }
    }
};

class JungleTree : public TreeType {
public:
    using TreeType::TreeType;
    void render(int x, int y, int height, int strength, ObjectWorld &world, JavaRandom &random, bool) override {
        const int first = random.nextInt(strength);
        const int size = int(std::floor(double(first) + std::pow(random.nextDouble(), 4) * strength * 3 + 0.5));
        if (height + size >= world.maxHeight()) { return; }
        renderTrunk(x, y, height, size, world);
        if (size < 12) {
            renderCanopy(x, y, height, size, world, random);
        } else if (size < 32) {
            renderCanopy(x, y, height, size, world, random);
            renderCanopy(x + 1, y, height, size, world, random);
            renderCanopy(x, y + 1, height, size, world, random);
            renderCanopy(x + 1, y + 1, height, size, world, random);
        } else {
            renderCanopy(x - 1, y, height, size, world, random);
            renderCanopy(x + 1, y - 1, height, size, world, random);
            renderCanopy(x + 2, y + 1, height, size, world, random);
            renderCanopy(x, y + 2, height, size, world, random);
        }
        for (int i = 0; i < size / 10 + 1; ++i) { renderBranch(x, y, height, size, angle(random), world, random); }
        for (int z = 4; z < size - 2; ++z) {
            if (random.nextInt(5) == 0) { renderBranch(x, y, height, z, angle(random), world, random); }
        }
        if (size >= 24) {
            for (int i = 0; i < size / 10 + 1; ++i) { renderRoot(x, y, height, size, angle(random), world, random); }
        }
        renderVines(x, y, height, size, world, random, 3, 5, 5);
        if (size < 12 && random.nextInt(5) == 0) { renderCocoaPods(x, y, height, size, world, random); }
    }

protected:
    void renderTrunk(int x, int y, int height, int size, ObjectWorld &world) override {
        if (size < 12) {
            TreeType::renderTrunk(x, y, height, size, world);
        } else if (size < 32) {
            for (const auto &[dx, dy] : {std::pair{0, 0}, {1, 0}, {0, 1}, {1, 1}}) { world.setBlock(x + dx, y + dy, height, blocks().dirt); }
            for (int i = 1; i < size; ++i) {
                for (const auto &[dx, dy] : {std::pair{0, 0}, {1, 0}, {0, 1}, {1, 1}}) { world.setBlock(x + dx, y + dy, height + i, trunk_); }
            }
            for (const auto &[dx, dy] : {std::pair{0, 0}, {1, 0}, {0, 1}, {1, 1}}) { world.setBlock(x + dx, y + dy, height + size, cap_); }
        } else {
            for (int dx = -1; dx < 3; ++dx) {
                for (int dy = -1; dy < 3; ++dy) {
                    if ((dx == -1 || dx == 2) && (dy == -1 || dy == 2)) { continue; }
                    world.setBlock(x + dx, y + dy, height, blocks().dirt);
                    for (int i = 1; i < size; ++i) { world.setBlock(x + dx, y + dy, height + i, trunk_); }
                    world.setBlock(x + dx, y + dy, height + size, cap_);
                }
            }
        }
    }

    void maybePlaceLeaves(int x, int y, int h, int r, float distance, ObjectWorld &world, JavaRandom &) override {
        if (world.blockAt(x, y, h).empty && distance <= float(r)) { world.setBlock(x, y, h, leaves_); }
    }

private:
    static float angle(JavaRandom &random) { return float(random.nextDouble() * std::numbers::pi * 2); }

    void renderCanopy(int x, int y, int height, int size, ObjectWorld &world, JavaRandom &random) {
        const int r = std::max(std::min(size, 4), 2);
        const int maxZ = world.maxHeight() - 1;
        for (int z = std::max(size - r, 1); z <= size + r; ++z) {
            if (height + z > maxZ) { break; }
            maybePlaceLeaves(x, y, height + z, r, float(std::abs(z - size) * 2), world, random);
            const int maxDistance = std::min(4 - std::abs(z - size), r);
            for (int dd = 1; dd <= maxDistance; ++dd) {
                for (int i = 0; i < dd; ++i) {
                    const float d = float(roundFloat(distance(dd - i, i, (z - size) * 2)));
                    maybePlaceLeaves(x - dd + i, y - i, height + z, r, d + float(random.nextInt(2)), world, random);
                    maybePlaceLeaves(x + i, y - dd + i, height + z, r, d + float(random.nextInt(2)), world, random);
                    maybePlaceLeaves(x + dd - i, y + i, height + z, r, d + float(random.nextInt(2)), world, random);
                    maybePlaceLeaves(x - i, y + dd - i, height + z, r, d + float(random.nextInt(2)), world, random);
                }
            }
        }
    }

    void renderBranch(int x, int y, int height, int size, float angle, ObjectWorld &world, JavaRandom &random) {
        const int l = roundFloat(float(size) / 5.0f);
        const double a = angle;
        const bool alongZ = a < 0.25 * std::numbers::pi || (a > 0.75 * std::numbers::pi && a < 1.25 * std::numbers::pi) ||
                            a > 1.75 * std::numbers::pi;
        const auto &branch = alongZ ? blocks().jungleBranchZ : blocks().jungleBranchX;
        const float slope = random.nextFloat() / 10 - 0.5f;
        for (int i = 1; i < l; ++i) {
            const int dx = int(std::floor(std::sin(a) * i + 0.5));
            const int dy = int(std::floor(std::cos(a) * i + 0.5));
            const int dz = int(float(i) * slope);
            if (!world.blockAt(x + dx, y + dy, height + size + dz + 1).info.veryInsubstantial) { continue; }
            world.setBlock(x + dx, y + dy, height + size + dz, i < l - 1 ? branch : cap_);
            if (random.nextInt(25) == 0) {
                world.setBlock(x + dx, y + dy, height + size + dz + 1, random.nextBoolean() ? blocks().redMushroom : blocks().brownMushroom);
            }
            if ((i > 1 && (i - 1) % 3 == 0) || i == l - 1) { renderCanopy(x + dx, y + dy, height + dz, size, world, random); }
        }
    }

    void renderRoot(int x, int y, int height, int size, float angle, ObjectWorld &world, JavaRandom &random) {
        const int minHeight = world.minHeight();
        int h = roundFloat(float(size) / 5.0f);
        int i = 1, maxDepth = -1;
        int previousDx = std::numeric_limits<int>::min(), previousDy = std::numeric_limits<int>::min();
        const double a = angle;
        while (h > 0) {
            const int dx = int(std::floor(std::sin(a) * i + 0.5));
            const int dy = int(std::floor(std::cos(a) * i + 0.5));
            if (dx == previousDx && dy == previousDy) {
                ++i;
                continue;
            }
            previousDx = dx;
            previousDy = dy;
            const int worldX = x + dx, worldY = y + dy;
            int depth = 0;
            for (int z = height + h; z > minHeight; --z) {
                if (!world.blockAt(worldX, worldY, z).info.veryInsubstantial) { ++depth; }
                world.setBlock(worldX, worldY, z, z < height + h ? trunk_ : cap_);
                if (depth > maxDepth) { break; }
            }
            if (random.nextInt(15) == 0) {
                world.setBlock(worldX, worldY, height + h + 1, random.nextBoolean() ? blocks().redMushroom : blocks().brownMushroom);
            }
            h -= random.nextInt(2) + 1;
            ++i;
            ++maxDepth;
        }
    }

    void renderCocoaPods(int x, int y, int height, int size, ObjectWorld &world, JavaRandom &random) {
        enum { North, East, South, West };
        if (size < 12) {
            renderCocoaPods(x - 1, y, height, size, world, random, East);
            renderCocoaPods(x, y - 1, height, size, world, random, South);
            renderCocoaPods(x + 1, y, height, size, world, random, West);
            renderCocoaPods(x, y + 1, height, size, world, random, North);
        } else if (size < 32) {
            renderCocoaPods(x - 1, y, height, size, world, random, East);
            renderCocoaPods(x - 1, y + 1, height, size, world, random, East);
            renderCocoaPods(x, y - 1, height, size, world, random, South);
            renderCocoaPods(x + 1, y - 1, height, size, world, random, South);
            renderCocoaPods(x + 2, y, height, size, world, random, West);
            renderCocoaPods(x + 2, y + 1, height, size, world, random, West);
            renderCocoaPods(x, y + 2, height, size, world, random, North);
            renderCocoaPods(x + 1, y + 2, height, size, world, random, North);
        }
    }

    void renderCocoaPods(int x, int y, int height, int size, ObjectWorld &world, JavaRandom &random, int direction) {
        int z = height + 1;
        for (int i = 0; i < size; ++i) {
            if (random.nextInt(15) == 0 && freeOrInsubstantial(world.blockAt(x, y, z))) {
                world.setBlock(x, y, z, blocks().cocoa[random.nextInt(3)][direction]);
            }
            ++z;
        }
    }
};

struct TreeSet {
    DeciduousTree oak{blocks().logs[TreeBlocks::Oak], blocks().caps[TreeBlocks::Oak], blocks().leaves[TreeBlocks::Oak]};
    DeciduousTree birch{blocks().logs[TreeBlocks::Birch], blocks().caps[TreeBlocks::Birch], blocks().leaves[TreeBlocks::Birch]};
    PineTree pine{blocks().logs[TreeBlocks::Spruce], blocks().caps[TreeBlocks::Spruce], blocks().leaves[TreeBlocks::Spruce]};
    SwampTree swamp{blocks().logs[TreeBlocks::Oak], blocks().caps[TreeBlocks::Oak], blocks().leaves[TreeBlocks::Oak]};
    JungleTree jungle{blocks().logs[TreeBlocks::Jungle], blocks().caps[TreeBlocks::Jungle], blocks().leaves[TreeBlocks::Jungle]};
    Bush bush{blocks().logs[TreeBlocks::Oak], blocks().caps[TreeBlocks::Oak], blocks().leaves[TreeBlocks::Oak]};
};

// TreeLayer.pickTree.
TreeType &pickTree(Layer layer, JavaRandom &random) {
    static TreeSet trees;
    switch (layer) {
        case Layer::Deciduous: return random.nextInt(10) == 0 ? static_cast<TreeType &>(trees.birch) : trees.oak;
        case Layer::Pine: return trees.pine;
        case Layer::Swamp: return trees.swamp;
        case Layer::Jungle: {
            const int value = random.nextInt(20);
            if (value == 0) { return trees.oak; }
            return value < 10 ? static_cast<TreeType &>(trees.jungle) : trees.bush;
        }
        default: break;
    }
    throw std::logic_error("Not a tree layer.");
}

} // namespace

qint32 treeLayerHash(Layer layer) {
    switch (layer) {
        case Layer::Deciduous: return -1947074379;
        case Layer::Pine: return 2487696;
        case Layer::Swamp: return 80294080;
        case Layer::Jungle: return -2064978723;
        default: break;
    }
    throw std::logic_error("Not a tree layer.");
}

int treeLayerPriority(Layer layer) {
    switch (layer) {
        case Layer::Deciduous: return 40;
        case Layer::Pine: return 41;
        case Layer::Swamp: return 42;
        case Layer::Jungle: return 43;
        default: break;
    }
    throw std::logic_error("Not a tree layer.");
}

void exportTrees(const World &world, Layer layer, ObjectWorld &target, QRect area, qint64 seed, bool bottomless) {
    const int index = treeLayerIndex(layer);
    const auto settings = world.treeSettings[index].value_or(defaultTreeLayerSettings(layer));
    const int minHeight = target.minHeight(), maxZ = target.maxHeight() - 1;
    // Dimension.getIntHeightAt, getWaterLevelAt and getLayerValueAt: a column of a tile, including hidden columns.
    const auto column = [&](int x, int y) -> const Cell * {
        const QPoint point(x, y);
        if (!world.bounds.contains(point)) { return nullptr; }
        const auto &cell = world.at(point);
        return cell.present || cell.hasHiddenHeightSample ? &cell : nullptr;
    };
    const auto heightAt = [&](int x, int y) {
        const auto *cell = column(x, y);
        return cell ? int(std::floor(double(cell->height) + 0.5)) : NoHeight;
    };
    const auto room = [&](int x, int y) {
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                const int height = heightAt(x + dx, y + dy);
                if (height < minHeight || height >= maxZ || sustainsLeaves(target.blockAt(x + dx, y + dy, height + 1))) { return false; }
            }
        }
        return true;
    };
    std::unique_ptr<PerlinNoise> mushroomNoise;
    qint64 mushroomSeed = 0;
    const auto renderMushrooms = [&](int x0, int y0, int height, int strength, JavaRandom &random, qint64 chunkSeed) {
        if (height > target.maxHeight() - 2) { return; }
        const qint64 noiseSeed = qint64(quint64(chunkSeed) + quint64(MushroomSeedOffset));
        if (!mushroomNoise || mushroomSeed != noiseSeed) {
            mushroomNoise = std::make_unique<PerlinNoise>(noiseSeed);
            mushroomSeed = noiseSeed;
        }
        const int size = std::min(2 + strength / 3, 5) + random.nextInt(3);
        const int r = std::min(size / 2, 3);
        if (r <= 0) { return; }
        for (int dx = -r; dx <= r; ++dx) {
            for (int dy = -r; dy <= r; ++dy) {
                if (dx == 0 && dy == 0) { continue; }
                const int value = random.nextInt(settings.mushroomIncidence);
                const int x = x0 + dx, y = y0 + dy;
                if (value == 0 && !target.blockAt(x, y, height).empty && target.blockAt(x, y, height + 1).empty) {
                    const float chance = mushroomNoise->sample(double(float(x) / SmallBlobs), double(float(y) / SmallBlobs),
                                                               double(float(height) / SmallBlobs));
                    if (chance > settings.mushroomChance) {
                        target.setBlock(x, y, height + 1, blocks().brownMushroom);
                    } else if (chance < -settings.mushroomChance) {
                        target.setBlock(x, y, height + 1, blocks().redMushroom);
                    }
                }
            }
        }
    };
    const qint64 hash = treeLayerHash(layer);
    for (int chunkX = area.x(); chunkX < area.x() + area.width(); chunkX += 16) {
        for (int chunkY = area.y(); chunkY < area.y() + area.height(); chunkY += 16) {
            const qint64 chunkSeed = qint64(quint64(seed) + quint64(qint64(chunkX >> 4) * 65537) + quint64(qint64(chunkY >> 4) * 4099) + quint64(hash));
            JavaRandom random(chunkSeed);
            for (int x = chunkX; x < chunkX + 16; ++x) {
                for (int y = chunkY; y < chunkY + 16; ++y) {
                    const auto *cell = column(x, y);
                    const int height = cell ? int(std::floor(double(cell->height) + 0.5)) : NoHeight;
                    if (height == NoHeight || height >= maxZ) { continue; }
                    const int strength = std::max(settings.minimumLevel, int(cell->forest[index]));
                    const int capped = std::min(strength, settings.layerStrengthCap);
                    if (strength <= 0 || random.nextInt(settings.treeChance) > capped * capped) { continue; }
                    const int waterDepth = cell->water - height;
                    if (waterDepth > settings.maxWaterDepth) { continue; }
                    const auto &under = target.blockAt(x, y, height);
                    if (under.empty || under.named(u"minecraft:water")) { continue; }
                    const auto &at = target.blockAt(x, y, height + 1);
                    if (at.named(u"minecraft:lava") || !at.info.veryInsubstantial) { continue; }
                    if (!room(x, y)) { continue; }
                    JavaRandom treeRandom(qint64(quint64(chunkSeed) + quint64(qint64(x) * 65537) + quint64(qint64(y))));
                    pickTree(layer, treeRandom).render(x, y, height, strength, target, treeRandom, bottomless);
                    renderMushrooms(x, y, height, strength, treeRandom, chunkSeed);
                }
            }
        }
    }
    if (layer != Layer::Swamp) { return; }
    // SwampLandExporter: lily pads on shallow water.
    for (int chunkX = area.x(); chunkX < area.x() + area.width(); chunkX += 16) {
        for (int chunkY = area.y(); chunkY < area.y() + area.height(); chunkY += 16) {
            JavaRandom random(qint64(quint64(seed) + quint64(qint64(chunkX >> 4) * 65537) + quint64(qint64(chunkY >> 4) * 4099) +
                                     quint64(hash) + 1));
            for (int x = chunkX; x < chunkX + 16; ++x) {
                for (int y = chunkY; y < chunkY + 16; ++y) {
                    const auto *cell = column(x, y);
                    if (!cell) { continue; }
                    const int terrainLevel = int(std::floor(double(cell->height) + 0.5));
                    const int waterLevel = cell->water;
                    if (waterLevel <= terrainLevel || waterLevel >= maxZ) { continue; }
                    const int strength = std::max(settings.minimumLevel, int(cell->forest[index]));
                    if (strength <= 0 || random.nextInt(3840) > strength * strength) { continue; }
                    if (target.blockAt(x, y, waterLevel).named(u"minecraft:water") && target.blockAt(x, y, waterLevel + 1).empty) {
                        target.setBlock(x, y, waterLevel + 1, blocks().lilyPad);
                    }
                }
            }
        }
    }
}

} // namespace wp
