#ifdef __APPLE__
#include <pthread.h>
#include <sys/qos.h>
#endif
#include <future>
#include <exception>
#include <mutex>
#include <atomic>
#include <thread>
#include <QElapsedTimer>
#include <functional>
#include <list>
#include <cstdio>
#include "anvil.h"
#include <zlib.h>
#include "builtin_terrain.h"
#include "plants.h"
#include "trees.h"
#include "custom_objects.h"
#include "surface_objects.h"
#include "combined_layers.h"
#include "custom_terrain.h"
#include "java_project.h"
#include "nbt.h"
#include "perlin_noise.h"
#include "upstream_terrain.h"
#include "legacy_world.h"

#include <QDateTime>
#include <QLocale>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <deque>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <set>
#include <span>
#include <tuple>
#include <string_view>

namespace wp {

// The object fixups of an export with firstPassesOnly, by dimension and region, for a merge to perform (JavaWorldMerger
// performs them on the merged map).
struct MergeFixupSink {
    std::map<int, std::map<std::pair<int, int>, std::vector<ObjectPlacementFixup>>> fixups;
    // Each region's own rendering of the chunks around it (compressed chunk NBT), by dimension and region.
    std::map<int, std::map<std::pair<int, int>, std::map<std::pair<int, int>, QByteArray>>> rings;
};

namespace {
using namespace nbt;

constexpr int DataVersion12111 = 4671;
constexpr int DataVersion261 = 4786;
constexpr int DataVersion117 = 2724;
constexpr int DataVersion115 = 2230;
constexpr int DataVersion112 = 1343;
constexpr int DataVersion118 = 2860;
constexpr int DataVersion119 = 3105;
constexpr int DataVersion1205 = 3837;

constexpr auto WorldGenPath = "data/minecraft/world_gen_settings.dat";
constexpr int Sector = 4096;
constexpr int RegionSize = 32;
constexpr int ChunkSize = 16;
constexpr int TileSize = 128;
constexpr int LowestSection = MinY / ChunkSize;
constexpr int HighestSection = MaxY / ChunkSize;

using Edition = ExportSettings::Edition;
bool usesOldBuildHeight(Edition edition) { return edition >= Edition::Java117; }
int lastBuildHeight(Edition edition) { return edition == Edition::McRegion ? 127 : usesOldBuildHeight(edition) ? 255 : MaxY; }
// The elevations exported for a dimension, inclusive: its explicit build limits (Dimension.minHeight and maxHeight after
// Change height), otherwise the standard limits of the Minecraft version.
struct ExportRange { int minY; int maxY; };
ExportRange exportRange(const World &world, Edition edition, DimensionKey key) {
    if (world.maxHeight) { return {world.heightMapBase, world.maxHeight - 1}; }
    const bool old = usesOldBuildHeight(edition);
    return {key == Overworld && !old ? MinY : 0, old ? lastBuildHeight(edition) : key == Overworld ? MaxY : 255};
}
bool usesWorldPainterCodec(const ExportSettings &settings) {
    return settings.layout == ExportSettings::Layout::WorldPainter || settings.edition >= Edition::Java1205;
}

QRect tileBlockBounds(QRect tiles) {
    constexpr int worldLimit = 29995904;
    if (tiles.isEmpty() || tiles.width() > MaxExtent / TileSize || tiles.height() > MaxExtent / TileSize ||
        qint64(tiles.left()) * TileSize < -worldLimit || qint64(tiles.top()) * TileSize < -worldLimit ||
        (qint64(tiles.right()) + 1) * TileSize > worldLimit || (qint64(tiles.bottom()) + 1) * TileSize > worldLimit) {
        throw std::invalid_argument("The selected tiles exceed the native export extent or the Minecraft world border.");
    }
    return QRect(tiles.x() * TileSize, tiles.y() * TileSize, tiles.width() * TileSize, tiles.height() * TileSize);
}
int currentDataVersion(Edition edition) {
    switch (edition) {
        case Edition::Java12111: return DataVersion12111;
        case Edition::Java261: return DataVersion261;
        case Edition::Java1205: return DataVersion1205;
        case Edition::Java119: return DataVersion119;
        case Edition::Java118: return DataVersion118;
        case Edition::Java117: return DataVersion117;
        case Edition::Java115: return DataVersion115;
        case Edition::Java112: return DataVersion112;
        case Edition::McRegion: return 0;
    }
    Q_UNREACHABLE();
}

enum class Block : quint16 {
    Air, Grass, Sand, Stone, Dirt, Gravel, SnowBlock, Terracotta, Deepslate, Mud, Bedrock, Water, Lava, Snow,
    Ice, OakLog, OakLeaves, CoarseDirt, Chest, Netherrack, EndStone, Sandstone, GoldOre, IronOre, CoalOre, LapisOre, DiamondOre, RedstoneOre, EmeraldOre,
    CopperOre, NetherGoldOre, NetherQuartzOre, AncientDebris, DeepGoldOre, DeepIronOre, DeepCoalOre, DeepLapisOre,
    DeepDiamondOre, DeepRedstoneOre, DeepEmeraldOre, DeepCopperOre, Glass, Snow2, Snow3, Snow4, Snow5, Snow6, Snow7, Snow8,
    Clay, Barrier, SnowyGrass, BrownMushroom,
    LichenDown, LichenUp, LichenNorth, LichenSouth, LichenEast, LichenWest,
    WetLichenDown, WetLichenUp, WetLichenNorth, WetLichenSouth, WetLichenEast, WetLichenWest,
    Granite, Diorite, Andesite, Tuff, DeepslateX, DeepslateZ, Count
};
constexpr const char *blocks[]{"air", "grass_block", "sand", "stone", "dirt", "gravel", "snow_block",
    "terracotta", "deepslate", "mud", "bedrock", "water", "lava", "snow", "ice", "oak_log", "oak_leaves", "coarse_dirt", "chest", "netherrack", "end_stone", "sandstone", "gold_ore", "iron_ore", "coal_ore", "lapis_ore", "diamond_ore",
    "redstone_ore", "emerald_ore", "copper_ore", "nether_gold_ore", "nether_quartz_ore", "ancient_debris",
    "deepslate_gold_ore", "deepslate_iron_ore", "deepslate_coal_ore", "deepslate_lapis_ore", "deepslate_diamond_ore",
    "deepslate_redstone_ore", "deepslate_emerald_ore", "deepslate_copper_ore", "glass",
    "snow", "snow", "snow", "snow", "snow", "snow", "snow", "clay", "barrier", "grass_block", "brown_mushroom",
    "glow_lichen", "glow_lichen", "glow_lichen", "glow_lichen", "glow_lichen", "glow_lichen",
    "glow_lichen", "glow_lichen", "glow_lichen", "glow_lichen", "glow_lichen", "glow_lichen",
    "granite", "diorite", "andesite", "tuff", "deepslate", "deepslate"};
static_assert(std::size(blocks) == int(Block::Count));
const auto biomes = [] {
    std::array<const char *, std::size_t(BiomeSlots)> names{};
    for (std::size_t i = 0; i < std::size_t(Biome::Count); ++i) { names[i] = BiomeTable[i].modernId; }
    return names;
}();

using Border = DimensionEdges::Border;
using Boundary = DimensionEdges::Boundary;

Block boundaryBlock(Boundary boundary) {
    return boundary == Boundary::Bedrock ? Block::Bedrock : Block::Barrier;
}

QString regionPath(DimensionKey key, bool separated) {
    if (separated) {
        return QStringLiteral("dimensions/minecraft/%1/region").arg(key == Nether ? "the_nether" : key == End ? "the_end" : "overworld");
    }
    if (key == Nether) { return "DIM-1/region"; }
    if (key == End) { return "DIM1/region"; }
    return "region";
}

void require(bool condition, QString description) {
    if (!condition) { throw std::runtime_error(description.toStdString()); }
}
void report(const Progress &progress, int percent) {
    require(!progress || progress(percent), "Operation cancelled.");
}

int floorDiv(int value, int unit) {
    return value / unit - (value % unit < 0);
}
int wrap(int value, int unit) {
    return ((value % unit) + unit) % unit;
}
QString id(const char *name) { return QStringLiteral("minecraft:") + QString::fromLatin1(name); }

// BiomeUtils.findBiomeName: a WorldPainter biome's modern id, or the name of a custom biome from Dimension.customBiomes.
// The exporter registers each dimension's custom biomes before writing its chunks.
std::mutex customBiomeNamesMutex;
std::array<QString, BiomeSlots> customBiomeNames;

void registerCustomBiomes(const World &world) {
    const std::lock_guard lock(customBiomeNamesMutex);
    for (const auto &entry : world.customBiomes) {
        if (const auto biome = biomeForJavaId(entry.id); biome && isCustomBiome(*biome)) { customBiomeNames[int(*biome)] = entry.name; }
    }
}

QString modernBiomeName(Biome biome) {
    if (!isCustomBiome(biome)) { return id(biomes[int(biome)]); }
    const std::lock_guard lock(customBiomeNamesMutex);
    const auto &name = customBiomeNames[int(biome)];
    if (name.isEmpty()) {
        throw std::runtime_error(QStringLiteral("Biome %1 is not a valid default or custom biome.").arg(javaBiomeId(biome)).toStdString());
    }
    return name;
}


int snowThickness(Block block) {
    if (block == Block::Snow) { return 1; }
    if (block >= Block::Snow2 && block <= Block::Snow8) { return int(block) - int(Block::Snow2) + 2; }
    return 0;
}

bool isLichen(Block block) { return block >= Block::LichenDown && block <= Block::WetLichenWest; }
bool waterlogged(Block block) { return block >= Block::WetLichenDown && block <= Block::WetLichenWest; }
bool containsWater(Block block) { return block == Block::Water || waterlogged(block); }
bool isDeepslate(Block block) { return block == Block::Deepslate || block == Block::DeepslateX || block == Block::DeepslateZ; }

Tag blockState(Block block, bool referenceFormat) {
    Tag::Compound state{{"Name", string(id(blocks[int(block)]))}};
    if (block == Block::OakLeaves) {
        state["Properties"] = compound({{"distance", string("1")}, {"persistent", string("true")},
                                       {"waterlogged", string("false")}});
    } else if (block == Block::Grass || block == Block::SnowyGrass) {
        state["Properties"] = compound({{"snowy", string(block == Block::SnowyGrass ? "true" : "false")}});
    } else if (const int layers = snowThickness(block)) {
        state["Properties"] = compound({{"layers", string(QString::number(layers))}});
    } else if (block == Block::RedstoneOre || block == Block::DeepRedstoneOre) {
        state["Properties"] = compound({{"lit", string("false")}});
    } else if (block == Block::Chest) {
        state["Properties"] = referenceFormat ? compound({{"facing", string("north")}})
            : compound({{"facing", string("north")}, {"type", string("single")}, {"waterlogged", string("false")}});
    } else if (block == Block::Water || block == Block::Lava) {
        state["Properties"] = compound({{"level", string("0")}});
    } else if (isLichen(block)) {
        const auto dryFace = Block(int(block) - (waterlogged(block) ? int(Block::WetLichenDown) - int(Block::LichenDown) : 0));
        const auto flag = [](bool enabled) { return string(enabled ? "true" : "false"); };
        state["Properties"] = ordered({{"east", flag(dryFace == Block::LichenEast)}, {"waterlogged", flag(waterlogged(block))},
            {"south", flag(dryFace == Block::LichenSouth)}, {"north", flag(dryFace == Block::LichenNorth)},
            {"west", flag(dryFace == Block::LichenWest)}, {"up", flag(dryFace == Block::LichenUp)}, {"down", flag(dryFace == Block::LichenDown)}});
    } else if (isDeepslate(block)) {
        state["Properties"] = compound({{"axis", string(block == Block::DeepslateX ? "x" : block == Block::DeepslateZ ? "z" : "y")}});
    }
    auto tag = compound(std::move(state));
    if (referenceFormat && tag.fields.contains("Properties")) { tag.keyOrder = {"Properties", "Name"}; }
    return tag;
}

class BlockCatalog {
public:
    // The number of catalogue blocks (above the built-in ones) added so far.
    int count() const { return size_.load(std::memory_order_acquire); }
    // Remembers each material's block: the first match never changes because the catalog only grows.
    Block add(const TerrainMaterial &material) {
        std::lock_guard guard(adding_);
        QString key = material.id;
        key += QChar(0);
        key += QString::number(material.blockType);
        key += QChar(1);
        key += QString::number(material.blockData);
        for (auto it = material.properties.cbegin(); it != material.properties.cend(); ++it) {
            key += QChar(2);
            key += it.key();
            key += QChar(3);
            key += it.value();
        }
        const auto known = added_.constFind(key);
        if (known != added_.cend()) { return *known; }
        const auto block = addUncached(material);
        added_.insert(key, block);
        return block;
    }

private:
    Block addUncached(const TerrainMaterial &material) {
        for (int i = 0; i < int(Block::Count); ++i) {
            if (material.id != id(blocks[i])) { continue; }
            const auto state = blockState(Block(i), true);
            const auto &properties = state.get("Properties").fields;
            if (std::ssize(properties) == material.properties.size() &&
                std::all_of(properties.cbegin(), properties.cend(), [&](const auto &entry) {
                    return material.properties.value(entry.first) == entry.second.text;
                })) { return Block(i); }
        }
        if (const auto found = find(material)) { return *found; }
        require(size_ < 65536 - int(Block::Count), "The world uses too many custom block states.");
        return append({material, terrainMaterialInfo(material)});
    }

public:
    // Java's flowing water and lava (block IDs 8 and 10), kept apart from the still blocks like WorldPainter does.
    Block addFlowing(bool water) {
        std::lock_guard guard(adding_);
        const TerrainMaterial material{.id = water ? "minecraft:water" : "minecraft:lava", .properties = {{"level", "0"}},
                                       .blockType = water ? 8 : 10, .blockData = 0, .propertyOrder = {"level"}};
        if (const auto found = find(material)) { return *found; }
        return append({material, terrainMaterialInfo(material)});
    }

    const TerrainMaterial &material(Block block) const { return entry(int(block) - int(Block::Count)).material; }
    const TerrainMaterialInfo &info(Block block) const {
        if (block >= Block::Count) { return entry(int(block) - int(Block::Count)).info; }
        static const auto builtIn = [] {
            std::array<TerrainMaterialInfo, int(Block::Count)> info;
            for (int i = 0; i < int(Block::Count); ++i) { info[i] = terrainMaterialInfo({id(blocks[i])}); }
            return info;
        }();
        return builtIn[int(block)];
    }

    bool containsWater(Block block) const {
        if (block < Block::Count) { return wp::containsWater(block); }
        const auto &state = material(block);
        return info(block).watery || state.properties.value("waterlogged") == "true" ||
               (state.id == "minecraft:water" && state.properties.value("level", "0") == "0");
    }

    bool empty(Block block) const {
        if (block < Block::Count) { return block == Block::Air; }
        const auto &name = material(block).id;
        return name == u"minecraft:air" || name == u"minecraft:cave_air" || name == u"minecraft:void_air" || name == u"minecraft:light";
    }

    Tag state(Block block, bool referenceFormat) const {
        if (block < Block::Count) { return blockState(block, referenceFormat); }
        const auto &value = material(block);
        auto result = compound({{"Name", string(value.id)}});
        if (!value.properties.isEmpty()) {
            auto properties = compound({});
            for (auto it = value.properties.cbegin(); it != value.properties.cend(); ++it) {
                properties.fields.emplace(it.key(), string(it.value()));
            }
            properties.keyOrder = value.orderedPropertyNames();
            if (referenceFormat) {
                const auto capacity = std::max(16u, std::bit_ceil(unsigned((properties.fields.size() * 4 + 2) / 3)));
                const auto bucket = [capacity](QStringView key) {
                    quint32 hash = 0;
                    for (auto ch : key) { hash = hash * 31 + ch.unicode(); }
                    return (hash ^ (hash >> 16)) & (capacity - 1);
                };
                std::stable_sort(properties.keyOrder.begin(), properties.keyOrder.end(),
                                 [&](const auto &a, const auto &b) { return bucket(a) < bucket(b); });
                result.keyOrder = {"Properties", "Name"};
            }
            result.fields.emplace("Properties", std::move(properties));
        }
        return result;
    }

private:
    struct Entry { TerrainMaterial material; TerrainMaterialInfo info; };
    // Entries live in fixed segments that never move, so other threads can read the blocks they were given while this
    // thread adds new ones.
    static constexpr int SegmentBits = 8;
    const Entry &entry(int index) const {
        require(index >= 0 && index < size_.load(std::memory_order_acquire), "Unknown block.");
        return segments_[index >> SegmentBits][index & ((1 << SegmentBits) - 1)];
    }
    std::optional<Block> find(const TerrainMaterial &material) const {
        const int count = size_.load(std::memory_order_acquire);
        for (int i = 0; i < count; ++i) {
            if (entry(i).material == material) { return Block(int(Block::Count) + i); }
        }
        return std::nullopt;
    }
    Block append(Entry value) {
        const int index = size_.load(std::memory_order_relaxed);
        auto &segment = segments_[index >> SegmentBits];
        if (!segment) { segment = std::make_unique<Entry[]>(1 << SegmentBits); }
        segment[index & ((1 << SegmentBits) - 1)] = std::move(value);
        size_.store(index + 1, std::memory_order_release);
        return Block(int(Block::Count) + index);
    }
    std::array<std::unique_ptr<Entry[]>, 256> segments_;
    std::atomic<int> size_{0};
    std::recursive_mutex adding_;

    QHash<QString, Block> added_;
};

Tag starterChest(QPoint point, int height, bool referenceFormat, Edition edition = Edition::Java12111) {
    static constexpr std::pair<const char *, int> inventory[]{
        {"diamond_sword", 1}, {"diamond_shovel", 1}, {"diamond_pickaxe", 1}, {"diamond_axe", 1},
        {"oak_sapling", 64}, {"spruce_sapling", 64}, {"birch_sapling", 64}, {"brown_mushroom", 64},
        {"red_mushroom", 64}, {"bone", 64}, {"water_bucket", 1}, {"water_bucket", 1}, {"coal", 64},
        {"iron_ingot", 64}, {"cactus", 64}, {"sugar_cane", 64}, {"torch", 64}, {"red_bed", 1},
        {"obsidian", 64}, {"flint_and_steel", 1}, {"oak_log", 64}, {"crafting_table", 1},
        {"end_portal_frame", 12}, {"ender_eye", 12}
    };
    static constexpr int oldIds[]{276, 277, 278, 279, 6, 6, 6, 39, 40, 352, 326, 326, 263, 265, 81, 338, 50, 355, 49, 259, 17, 58, 120, 381};
    Tag::List items;
    int slot = 0;
    for (const auto &[name, quantity] : inventory) {
        const auto damage = slot == 5 ? 1 : slot == 6 ? 2 : 0;
        if (edition == Edition::McRegion) {
            const Tag itemId{.type = Type::Short, .number = oldIds[slot]};
            items.push_back(ordered({{"Slot", byte(slot)}, {"id", itemId}, {"Count", byte(quantity)},
                                    {"Damage", Tag{.type = Type::Short, .number = damage}}}));
        } else if (edition == Edition::Java112 && slot >= 4 && slot <= 6) {
            items.push_back(ordered({{"Slot", byte(slot)}, {"id", string(id("sapling"))}, {"Count", byte(quantity)},
                                    {"Damage", Tag{.type = Type::Short, .number = damage}}}));
        } else {
            const auto item = edition == Edition::Java112 ? (slot == 15 ? "reeds" : slot == 17 ? "bed" : slot == 20 ? "log" : name) : name;
            items.push_back(ordered({{"Slot", byte(slot)}, {"id", string(id(item))},
                                    {referenceFormat ? "Count" : "count", referenceFormat ? byte(quantity) : integer(quantity)}}));
        }
        ++slot;
    }
    return ordered({{"x", integer(point.x())}, {"y", integer(height)}, {"Items", list(Type::Compound, std::move(items))},
                    {"z", integer(point.y())}, {"id", string(edition == Edition::McRegion ? "Chest" : id("chest"))}});
}

template <typename Integers> QVector<qint64> pack(const Integers &values, int bits) {
    const int perLong = 64 / bits;
    QVector<qint64> words((values.size() + perLong - 1) / perLong, 0);
    for (qsizetype i = 0; i < qsizetype(values.size()); ++i) {
        const quint64 value = quint64(values[i]) << ((i % perLong) * bits);
        words[i / perLong] |= std::bit_cast<qint64>(value);
    }
    return words;
}

template <typename Integers> QVector<qint64> packDense(const Integers &values, int bits) {
    QVector<qint64> words((values.size() * bits + 63) / 64, 0);
    for (qsizetype i = 0; i < qsizetype(values.size()); ++i) {
        const qsizetype bit = i * bits;
        const int shift = bit % 64;
        words[bit / 64] |= std::bit_cast<qint64>(quint64(values[i]) << shift);
        if (shift + bits > 64) { words[bit / 64 + 1] |= quint64(values[i]) >> (64 - shift); }
    }
    return words;
}

int unpack(const Tag &container, int paletteSize, int index, int minimumBits) {
    if (paletteSize <= 0) { return -1; }
    if (paletteSize == 1) { return 0; }
    const int bits = std::max(minimumBits, int(std::bit_width(unsigned(paletteSize - 1))));
    const int perLong = 64 / bits;
    const auto &words = container.get("data").longs;
    require(index / perLong < words.size(), "Minecraft chunk palette data is truncated.");
    const auto value = int((quint64(words[index / perLong]) >> ((index % perLong) * bits)) & ((1ULL << bits) - 1));
    require(value < paletteSize, "Minecraft chunk palette index is out of range.");
    return value;
}

template <typename Value, std::size_t PaletteSize, std::size_t Count, typename Encoder>
Tag palette(const std::array<Value, Count> &values, int minimumBits, Type type, bool worldPainter, Encoder encode, bool dense = false,
            bool forceData = false) {
    std::array<int, PaletteSize> lookups{};
    QHash<int, int> extended;
    Tag::List entries;
    std::array<int, Count> indexes;
    for (std::size_t i = 0; i < Count; ++i) {
        const int value = int(values[i]);
        auto &entry = value < int(PaletteSize) ? lookups[value] : extended[value];
        if (entry == 0) {
            entry = int(entries.size()) + 1;
            entries.push_back(encode(values[i]));
        }
        indexes[i] = entry - 1;
    }
    Tag::Compound result;
    if (entries.size() > 1 || forceData || (worldPainter && type == Type::Compound)) {
        const int bits = std::max(minimumBits, int(std::bit_width(entries.size() - 1)));
        result["data"] = longArray(dense ? packDense(indexes, bits) : pack(indexes, bits));
    }
    result["palette"] = list(type, std::move(entries));
    auto tag = compound(std::move(result));
    if (worldPainter) {
        if (tag.fields.contains("data")) { tag.keyOrder.push_back("data"); }
        tag.keyOrder.push_back("palette");
    }
    return tag;
}

Block subsurfaceBlock(int y, const ExportSettings &settings, DimensionKey key) {
    if (key == Nether) { return Block::Netherrack; }
    if (key == End) { return Block::EndStone; }
    return y < 0 && settings.subsurface != ExportSettings::Subsurface::Stone ? Block::Deepslate : Block::Stone;
}

Block terrainBlock(Terrain terrain) {
    static constexpr Block surfaces[]{Block::Grass, Block::Sand, Block::Stone, Block::Dirt, Block::Gravel,
        Block::SnowBlock, Block::Terracotta, Block::Deepslate, Block::Mud, Block::Sand, Block::CoarseDirt,
        Block::Stone, Block::Netherrack, Block::EndStone, Block::Sandstone};
    // Custom and later built-in terrains get their blocks from topMaterial; only the original surfaces have a table entry.
    return int(terrain) < int(std::size(surfaces)) ? surfaces[int(terrain)] : Block::Stone;
}

Block columnBlock(const Cell &cell, int ground, int y, int minimumY, bool bottomless) {
    if (!cell.present || hasLayer(cell, Layer::Void)) { return Block::Air; }
    if (!bottomless && y == minimumY) { return Block::Bedrock; }
    if (y < ground) {
        // Java's Grass terrain is grass all the way down its top layer; post-processing turns the covered blocks into dirt.
        return terrainBlock(cell.terrain);
    }
    if (y == ground) {
        return hasLayer(cell, Layer::Sand) ? Block::Sand : terrainBlock(cell.terrain);
    }
    if (y <= cell.water) {
        if (hasLayer(cell, Layer::Lava)) { return Block::Lava; }
        return Block::Water;
    }
    if (y == ground + 1 && hasLayer(cell, Layer::Snow)) { return Block::Snow; }
    return Block::Air;
}

class CustomTerrainPattern {
public:
    CustomTerrainPattern(const CustomTerrain &terrain, BlockCatalog &catalog, qint64 seed)
        : terrain_(terrain), noiseRandom_(seed) {
        auto rows = terrain.rows;
        if (terrain.mode == CustomTerrain::Mode::Layered) { std::reverse(rows.begin(), rows.end()); }
        if (terrain.mode == CustomTerrain::Mode::Blobs) {
            std::stable_sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.occurrence < b.occurrence; });
        }
        for (const auto &row : rows) {
            total_ += row.occurrence;
            materials_.push_back(catalog.add(row.material));
            limits_.push_back(total_);
        }
        if (terrain.mode == CustomTerrain::Mode::Blobs) {
            float cumulative = 0;
            for (qsizetype i = 0; i + 1 < rows.size(); ++i) {
                const auto share = rows[i].occurrence * 1000.0f / total_;
                cumulative += share * (1000 - cumulative) / 1000;
                blobs_.push_back({PerlinNoise(qint64(quint64(seed) + i + 1)), rows[i].scale * terrain.scale,
                                  perlinThreshold(std::min(cumulative, 1000.0f))});
            }
        } else if (terrain.mode == CustomTerrain::Mode::Layered && terrain.variation) {
            layerNoise_.emplace(qint64(quint64(seed) + 55904327));
        }
    }

    Block sample(QPoint point, float y, int ground, bool followTerrain) const {
        switch (terrain_.mode) {
            case CustomTerrain::Mode::Simple: return materials_.front();
            case CustomTerrain::Mode::Noise: return atIndex(noiseRandom_.nextInt(total_));
            case CustomTerrain::Mode::Blobs: {
                const double x = point.x() / 4.099f, z = point.y() / 4.099f, height = y / 4.099f;
                auto result = materials_.back();
                for (std::size_t i = blobs_.size(); i-- > 0;) {
                    const auto &blob = blobs_[i];
                    if (blob.noise.sample(x / blob.scale, z / blob.scale, height / blob.scale) >= blob.chance) {
                        result = materials_[i];
                    }
                }
                return result;
            }
            case CustomTerrain::Mode::Layered: {
                y += offset(ground, followTerrain);
                if (layerNoise_) {
                    const auto &variation = *terrain_.variation;
                    const double scale = variation.scale / 5.0f;
                    const double x = point.x() / double(65.537f) / scale, z = point.y() / double(65.537f) / scale;
                    const double height = y / double(65.537f) / scale;
                    double sum = 0;
                    for (int i = 0; i <= variation.roughness; ++i) {
                        sum += layerNoise_->sample(x * (1 << i), z * (1 << i), height * (1 << i));
                    }
                    y = float(y + ((sum / (variation.roughness + 1) + 0.5) * (variation.range * 2.0) - variation.range));
                }
                if (terrain_.repeat) {
                    y = float(y + terrain_.xSlope * point.x());
                    y = float(y + terrain_.zSlope * point.y());
                }
                const double rounded = std::clamp(std::floor(double(y) + 0.5), double(std::numeric_limits<int>::min()),
                                                  double(std::numeric_limits<int>::max()));
                const int layer = std::isnan(rounded) ? 0 : int(rounded);
                return atIndex(terrain_.repeat ? wrap(layer, total_) : std::clamp(layer, 0, total_ - 1));
            }
        }
        Q_UNREACHABLE();
    }

    int offset(int ground, bool followTerrain) const {
        return followTerrain && terrain_.mode == CustomTerrain::Mode::Layered ? total_ - ground - 1 : 0;
    }

    int patternHeight() const { return total_; }

private:
    Block atIndex(int index) const {
        return materials_[std::upper_bound(limits_.cbegin(), limits_.cend(), index) - limits_.cbegin()];
    }

    struct Blob { PerlinNoise noise; float scale, chance; };
    const CustomTerrain &terrain_;
    mutable JavaRandom noiseRandom_;
    std::optional<PerlinNoise> layerNoise_;
    std::vector<int> limits_;
    std::vector<Block> materials_;
    std::vector<Blob> blobs_;
    int total_ = 0;
};

struct GroundCoverPattern {
    GroundCoverPattern(const GroundCoverLayer &layer, const CustomTerrain &terrain, BlockCatalog &catalog, qint64 seed, bool named)
        : layer(layer), material(terrain, catalog, seed),
          anchor(terrain.mode == CustomTerrain::Mode::Layered ? layer.settings.anchor : GroundCoverSettings::Anchor::Bedrock),
          smooth(layer.settings.smooth || (terrain.mode == CustomTerrain::Mode::Simple && catalog.add(terrain.rows.front().material) == Block::Snow8)) {
        if (layer.settings.variation) { noise.emplace(qint64(quint64(seed) + 135101785)); }
        if (!smooth || layer.settings.thickness < 0) { return; }
        for (const auto &row : terrain.rows) {
            const auto full = catalog.add(row.material);
            auto &partial = partialBlocks[full];
            for (int count = 1; count < 8; ++count) {
                auto properties = row.material.properties;
                properties["layers"] = QString::number(count);
                const auto variant = named ? resolveTerrainMaterial(row.material.id, properties)
                    : legacyTerrainMaterial(row.material.blockType, count - 1);
                partial[count - 1] = catalog.add(variant);
            }
        }
    }

    double thicknessVariation(QPoint point) const {
        if (!noise) { return 0; }
        const auto &variation = *layer.settings.variation;
        const double scale = variation.scale / 5.0f;
        const double x = point.x() / double(65.537f) / scale, z = point.y() / double(65.537f) / scale;
        double sum = 0;
        for (int i = 0; i <= variation.roughness; ++i) { sum += noise->sample(x * (1 << i), z * (1 << i)); }
        return (sum / (variation.roughness + 1) + 0.5) * (variation.range * 2.0) - variation.range;
    }

    const GroundCoverLayer &layer;
    CustomTerrainPattern material;
    GroundCoverSettings::Anchor anchor;
    bool smooth;
    std::optional<PerlinNoise> noise;
    std::map<Block, std::array<Block, 7>> partialBlocks;
};

struct UndergroundPocketsPattern {
    UndergroundPocketsPattern(const UndergroundPockets &layer, const CustomTerrain *mix, BlockCatalog &catalog, qint64 seed)
        : layer(layer), scale(double(4.099f) * (layer.scale / 100.0)),
          noise(qint64(quint64(seed) + quint64(seedOffset(layer, mix)))) {
        if (mix) { material.emplace(*mix, catalog, seed); }
        for (int level = 1; level <= 15; ++level) {
            const auto chance = float(layer.frequency * std::pow(0.9, 8 - level));
            thresholds[level - 1] = perlinThreshold(std::min(chance, 1000.0f));
        }
    }

    bool replaces(QPoint point, int y, quint8 intensity) const {
        const auto threshold = thresholds[intensity - 1];
        return threshold <= -0.5f || (scale > 0 && noise.sample(point.x() / scale, point.y() / scale, y / scale) >= threshold);
    }

    const UndergroundPockets &layer;
    double scale;
    PerlinNoise noise;
    std::array<float, 15> thresholds{};
    std::optional<CustomTerrainPattern> material;

private:
    static qint32 seedOffset(const UndergroundPockets &layer, const CustomTerrain *material) {
        if (material && !material->identity.isNull()) {
            const auto uuid = material->identity.toRfc4122();
            const auto bits = qFromBigEndian<quint64>(uuid.constData()) ^ qFromBigEndian<quint64>(uuid.constData() + 8);
            return qint32(quint32(bits) ^ quint32(bits >> 32));
        }
        const auto name = material ? material->name : javaTerrainName(*layer.terrain);
        quint32 hash = 0;
        for (const auto letter : name) { hash = hash * 31 + letter.unicode(); }
        return qint32(hash);
    }
};

template <typename A, typename B> bool layerOrder(const A &a, const B &b) {
    if (a.exportIndex || b.exportIndex) { return a.exportIndex && (!b.exportIndex || *a.exportIndex < *b.exportIndex); }
    if (a.priority != b.priority) { return a.priority < b.priority; }
    if (a.palette.isNull() != b.palette.isNull()) { return !a.palette.isNull(); }
    if (a.palette != b.palette) { return a.palette < b.palette; }
    return a.name < b.name;
}

template <typename LayerSettings> bool beforeResources(const LayerSettings &layer) {
    static const struct {
        std::optional<int> exportIndex;
        int priority = 10;
        QString palette;
        QString name = "Resources";
    } resources;
    return layerOrder(layer, resources);
}

// The blocks of WorldPainter's built-in terrains outside the original fifteen (Terrain.getMaterial), including the
// noise-based Rock, Snow on Rock, Netherlike, Resources, Mesa, Bare Beaches and Dirt Path terrains.
class BuiltinTerrainBlocks {
public:
    BuiltinTerrainBlocks(const World &world, ExportSettings::Edition edition, BlockCatalog &catalog, qint64 seed)
        : rock_(qint64(quint64(seed) + 188434540)), glowstone_(qint64(quint64(seed) + 57861047)),
          soulSand_(qint64(quint64(seed) + 81867522)), netherLava_(qint64(quint64(seed) + 189831882)),
          gold_(qint64(quint64(seed) + 148503743)), iron_(qint64(quint64(seed) + 171021655)), coal_(qint64(quint64(seed) + 81779663)),
          lapis_(qint64(quint64(seed) + 174377337)), diamond_(qint64(quint64(seed) + 14554756)),
          redstone_(qint64(quint64(seed) + 48636151)), water_(qint64(quint64(seed) + 42845153)),
          lava_(qint64(quint64(seed) + 62452072)), dirt_(qint64(quint64(seed) + 193567846)),
          gravel_(qint64(quint64(seed) + 19951397)), mesa_(qint64(quint64(seed) + 110335839)) {
        std::set<Terrain> used;
        for (const auto &cell : world.cells) {
            if (cell.present && cell.terrain >= Terrain::CustomEnd) { used.insert(cell.terrain); }
        }
        if (world.surfaceSettings && world.surfaceSettings->subsurface && *world.surfaceSettings->subsurface >= Terrain::CustomEnd) {
            used.insert(*world.surfaceSettings->subsurface);
        }
        for (const auto &pockets : world.undergroundPockets) {
            if (pockets.terrain && *pockets.terrain >= Terrain::CustomEnd) { used.insert(*pockets.terrain); }
        }
        const auto block = [&](const char *id, std::vector<std::pair<const char *, const char *>> properties, int type, int data) {
            return catalog.add(plantMaterial(PlantMaterial{id, std::move(properties), type, data}));
        };
        for (const auto terrain : used) {
            const auto &spec = builtinTerrainSpec(terrain);
            blocks_[terrain] = {catalog.add(plantMaterial(spec.top)), catalog.add(plantMaterial(spec.layer))};
            switch (terrain) {
                case Terrain::Rock: case Terrain::SnowOnRock:
                    stone_ = Block::Stone;
                    cobblestone_ = block("minecraft:cobblestone", {}, 4, 0);
                    break;
                case Terrain::Netherlike:
                    glowstoneBlock_ = block("minecraft:glowstone", {}, 89, 0);
                    soulSandBlock_ = block("minecraft:soul_sand", {}, 88, 0);
                    flowingLava_ = catalog.addFlowing(false);
                    break;
                case Terrain::Resources:
                    coalBlock_ = block("minecraft:coal_ore", {}, 16, 0);
                    redstoneBlock_ = block("minecraft:redstone_ore", {{"lit", "false"}}, 73, 0);
                    ironBlock_ = block("minecraft:iron_ore", {}, 15, 0);
                    goldBlock_ = block("minecraft:gold_ore", {}, 14, 0);
                    lapisBlock_ = block("minecraft:lapis_ore", {}, 21, 0);
                    diamondBlock_ = block("minecraft:diamond_ore", {}, 56, 0);
                    flowingWater_ = catalog.addFlowing(true);
                    flowingLava_ = catalog.addFlowing(false);
                    break;
                case Terrain::Mesa: {
                    const std::array<Block, 8> materials{
                        block("minecraft:red_sand", {}, 12, 1), block("minecraft:terracotta", {}, 172, 0),
                        block("minecraft:white_terracotta", {}, 159, 0), block("minecraft:light_gray_terracotta", {}, 159, 8),
                        block("minecraft:yellow_terracotta", {}, 159, 4), block("minecraft:orange_terracotta", {}, 159, 1),
                        block("minecraft:red_terracotta", {}, 159, 14), block("minecraft:brown_terracotta", {}, 159, 12)};
                    JavaRandom random(seed);
                    mesaLayers_.fill(materials[1]);
                    for (int i = 0; i < int(mesaLayers_.size()) / 2; ++i) {
                        const int index = random.nextInt(int(mesaLayers_.size()) - 1);
                        const auto material = materials[std::size_t(random.nextInt(int(materials.size())))];
                        mesaLayers_[std::size_t(index)] = material;
                        mesaLayers_[std::size_t(index) + 1] = material;
                    }
                    break;
                }
                case Terrain::DirtPath:
                    path_ = edition == ExportSettings::Edition::McRegion || edition == ExportSettings::Edition::Java112 ||
                            edition == ExportSettings::Edition::Java115
                        ? block("minecraft:grass_path", {}, 208, 0) : block("minecraft:dirt_path", {}, -1, -1);
                    break;
                default:
                    break;
            }
        }
    }

    // Terrain.getMaterial(platform, seed, x, y, z, height). z is the block's height, or the exact terrain height
    // for the surface block, which only Mesa uses unrounded.
    template <typename Beach>
    Block material(Terrain terrain, QPoint point, float z, int ground, Beach beach) const {
        constexpr float GiganticBlobs = 524.309f, HugeBlobs = 131.101f, LargeBlobs = 65.537f, SmallBlobs = 16.411f,
                        TinyBlobs = 4.099f;
        const int y = int(std::floor(z + 0.5f));  // Math.round(float)
        const auto noise = [&](const PerlinNoise &source, float scale, int height) {
            return source.sample(double(float(point.x()) / scale), double(float(point.y()) / scale), double(float(height) / scale));
        };
        switch (terrain) {
            case Terrain::Rock:
                if (y > ground) { return Block::Air; }
                [[fallthrough]];
            case Terrain::SnowOnRock:
                return noise(rock_, TinyBlobs, y) > 0 ? stone_ : cobblestone_;
            case Terrain::Netherlike:
                if (noise(glowstone_, SmallBlobs, y) > .4) { return glowstoneBlock_; }
                if (noise(soulSand_, SmallBlobs, y) > .4) { return soulSandBlock_; }
                if (noise(netherLava_, SmallBlobs, y) > .4) { return flowingLava_; }
                return Block::Netherrack;
            case Terrain::Resources: {
                static const float Coal = perlinThreshold(9), Dirt = perlinThreshold(9), Gravel = perlinThreshold(9),
                                   Redstone = perlinThreshold(6), Iron = perlinThreshold(5), Water = perlinThreshold(1),
                                   Lava = perlinThreshold(1), Gold = perlinThreshold(1), Lapis = perlinThreshold(1),
                                   Diamond = perlinThreshold(1);
                if (noise(coal_, TinyBlobs, y) >= Coal) { return coalBlock_; }
                if (noise(dirt_, SmallBlobs, y) >= Dirt) { return Block::Dirt; }
                if (noise(gravel_, SmallBlobs, y) >= Gravel) { return Block::Gravel; }
                if (y <= 16 && noise(redstone_, TinyBlobs, y) >= Redstone) { return redstoneBlock_; }
                if (y <= 48 && noise(iron_, TinyBlobs, y) >= Iron) { return ironBlock_; }
                if (noise(water_, TinyBlobs, y) >= Water) { return flowingWater_; }
                if (y <= 80 && noise(lava_, TinyBlobs, y) >= Lava + float(y * y) / 65536.f) { return flowingLava_; }
                if (y <= 32 && noise(gold_, TinyBlobs, y) >= Gold) { return goldBlock_; }
                if (y <= 32 && noise(lapis_, TinyBlobs, y) >= Lapis) { return lapisBlock_; }
                if (y <= 16 && noise(diamond_, TinyBlobs, y) >= Diamond) { return diamondBlock_; }
                return Block::Stone;
            }
            case Terrain::BareBeaches:
                return beach(point, y);
            case Terrain::Mesa: {
                const double x = point.x(), w = point.y();
                const float offset = mesa_.sample(double(float(x) / GiganticBlobs), double(float(w) / GiganticBlobs)) * 4 +
                    mesa_.sample(double(float(x) / HugeBlobs), double(float(w) / HugeBlobs)) +
                    mesa_.sample(double(float(x) / LargeBlobs), double(float(w) / LargeBlobs)) +
                    mesa_.sample(double(float(x) / SmallBlobs), double(float(w) / SmallBlobs)) / 4 + 3.125f;
                const int index = int(z + offset * 8);
                return mesaLayers_[std::size_t(((index % 64) + 64) % 64)];
            }
            case Terrain::DirtPath:
                return y == ground ? path_ : Block::Grass;
            default: {
                const auto &blocks = blocks_.at(terrain);
                return y > ground ? Block::Air : y == ground ? blocks.top : blocks.layer;
            }
        }
    }

private:
    struct Blocks { Block top, layer; };
    std::map<Terrain, Blocks> blocks_;
    PerlinNoise rock_, glowstone_, soulSand_, netherLava_, gold_, iron_, coal_, lapis_, diamond_, redstone_, water_, lava_,
        dirt_, gravel_, mesa_;
    Block stone_ = Block::Stone, cobblestone_ = Block::Stone, glowstoneBlock_ = Block::Stone, soulSandBlock_ = Block::Stone,
        flowingLava_ = Block::Lava, flowingWater_ = Block::Water, coalBlock_ = Block::CoalOre, redstoneBlock_ = Block::RedstoneOre,
        ironBlock_ = Block::IronOre, goldBlock_ = Block::GoldOre, lapisBlock_ = Block::LapisOre, diamondBlock_ = Block::DiamondOre,
        path_ = Block::Dirt;
    std::array<Block, 64> mesaLayers_{};
};

// Terrain.STONE_MIX's random generator: one per Java process, reseeded whenever Stone Mix is used with another seed
// (another dimension), so dimensions rendered alternately restart each other's sequence.
struct StoneMixRandom {
    qint64 seed = 0;
    bool seeded = false;
    JavaRandom random{0};
};

class SurfacePattern {
public:
    SurfacePattern(const World &world, const ExportSettings &exportSettings, DimensionKey key, BlockCatalog &catalog)
        : settings_(world.surfaceSettings), key_(key), seed_(settings_ ? settings_->terrainSeed : world.seed), catalog_(catalog),
          depthNoise_(qint64(quint64(seed_) + 180728193)), caveNoise_(caveNoiseSources(seed_)),
          granite_(qint64(quint64(seed_) + 145827825)), diorite_(qint64(quint64(seed_) + 59606124)),
          andesite_(qint64(quint64(seed_) + 87772192)), beachSand_(qint64(quint64(seed_) + 26796036)),
          beachClay_(qint64(quint64(seed_) + 161603308)), builtin_(world, exportSettings.edition, catalog, seed_) {
        for (auto it = world.customTerrain.cbegin(); it != world.customTerrain.cend(); ++it) {
            require(validCustomTerrain(it.value()), "The world contains an invalid custom terrain definition.");
            customTerrain_.try_emplace(it.key(), it.value(), catalog, seed_);
        }
        std::vector<const GroundCoverLayer *> layers;
        for (const auto &layer : world.groundCover) {
            require(validGroundCover(layer.settings), "The world contains an invalid Ground Cover definition.");
            if (layer.settings.exportLayer && layer.painted.count(true)) { layers.push_back(&layer); }
        }
        std::stable_sort(layers.begin(), layers.end(), [](const auto *a, const auto *b) { return groundCoverOrder(a->settings, b->settings); });
        for (const auto *layer : layers) {
            const auto &material = layer->settings.material;
            const auto shared = std::find_if(world.customTerrain.cbegin(), world.customTerrain.cend(), [&](const auto &candidate) {
                return !material.identity.isNull() && material.identity == candidate.identity;
            });
            groundCover_.emplace_back(*layer, shared == world.customTerrain.cend() ? material : *shared, catalog, seed_,
                                      exportSettings.edition >= Edition::Java115);
        }
        std::vector<const UndergroundPockets *> pockets;
        for (const auto &layer : world.undergroundPockets) {
            require(validUndergroundPockets(layer), "The world contains an invalid Underground Pockets definition.");
            if (exportSettings.includeResources && layer.exportLayer && !layer.painted.isEmpty()) { pockets.push_back(&layer); }
        }
        std::stable_sort(pockets.begin(), pockets.end(), [](const auto *a, const auto *b) { return layerOrder(*a, *b); });
        for (const auto *layer : pockets) {
            const CustomTerrain *material = layer->material ? &*layer->material : nullptr;
            if (material && !material->identity.isNull()) {
                const auto shared = std::find_if(world.customTerrain.cbegin(), world.customTerrain.cend(), [&](const auto &candidate) {
                    return candidate.identity == material->identity;
                });
                if (shared != world.customTerrain.cend()) { material = &*shared; }
            }
            undergroundPockets_.emplace_back(*layer, material, catalog, seed_);
        }
        if (!settings_ || !exportSettings.includeResources) { return; }
        for (const auto &deposit : settings_->deposits) {
            if (deposit.chance <= 0) { continue; }
            for (int i = 0; i < int(Block::Count); ++i) {
                if (deposit.material != id(blocks[i])) { continue; }
                const auto block = Block(i);
                auto &active = deposits_.emplace_back(Deposit{block, deposit.minY, deposit.maxY,
                    block == Block::Dirt || block == Block::Gravel ? 16.411f : 4.099f,
                    PerlinNoise(qint64(quint64(settings_->terrainSeed) + quint64(deposit.seedOffset))), {}});
                for (int level = 0; level < 16; ++level) {
                    active.chances[level] = perlinThreshold(std::min(deposit.chance * level / 8.0f, 1000.0f));
                }
                break;
            }
        }
    }

    int depth(const World &world, QPoint point, int ground, bool coverSteepTerrain = true) const {
        if (!settings_) { return 4; }
        constexpr float Blobs = 16.411f;
        const float noise = depthNoise_.sample(point.x() / Blobs, point.y() / Blobs, ground / Blobs);
        int result = settings_->minimumTopDepth + int(std::floor(double((noise + 0.5f) * settings_->topDepthVariation) + 0.5));
        if (coverSteepTerrain && settings_->coverSteepTerrain) {
            for (const auto offset : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
                const auto neighbor = point + offset;
                if (world.contains(neighbor)) {
                    result = std::max(result, ground - int(std::floor(double(world.at(neighbor).height) + 0.5)));
                }
            }
        }
        return result;
    }

    bool bottomless() const { return settings_ && settings_->bottomless; }
    bool needsSeparateResourcePass() const {
        return !deposits_.empty() &&
            (std::any_of(groundCover_.begin(), groundCover_.end(), [](const auto &cover) { return beforeResources(cover.layer.settings); }) ||
             std::any_of(undergroundPockets_.begin(), undergroundPockets_.end(), [](const auto &pockets) { return beforeResources(pockets.layer); }));
    }
    const auto &groundCover() const { return groundCover_; }
    const auto &undergroundPockets() const { return undergroundPockets_; }
    const BlockCatalog &catalog() const { return catalog_; }
    // Rendering chunks in parallel postpones the shared random draw for heights -4 to -1 (Terrain.STONE_MIX's RANDOM);
    // the block is computed again, with the draw, when the chunks are finished in Java's order.
    static inline thread_local bool deferStoneDraws = false;
    static inline thread_local bool stoneDrawDeferred = false;

    // Shares the Stone Mix random generator with the other dimensions of an export.
    void shareStoneRandom(StoneMixRandom *shared) { stone_ = shared; }

    Block stoneMix(QPoint point, int y) const {
        if (deferStoneDraws && y < 0 && y >= -4) {
            stoneDrawDeferred = true;
            return Block::Stone;
        }
        if (!deferStoneDraws && (!stone_->seeded || stone_->seed != seed_)) {
            stone_->seed = seed_;
            stone_->seeded = true;
            stone_->random.setSeed(seed_);
        }
        const bool deep = !(y >= 0 || (y >= -4 && y >= -stone_->random.nextInt(5)));
        const float x = point.x() / 16.411f, z = point.y() / 16.411f, height = y / 16.411f;
        static const float threshold = perlinThreshold(45);
        if (granite_.sample(x, z, height) > threshold) { return deep ? Block::Tuff : Block::Granite; }
        if (diorite_.sample(x, z, height) > threshold) { return deep ? Block::DeepslateX : Block::Diorite; }
        if (andesite_.sample(x, z, height) > threshold) { return deep ? Block::DeepslateZ : Block::Andesite; }
        return deep ? Block::Deepslate : Block::Stone;
    }

    Block subsurface(const ExportSettings &settings, QPoint point, int y, int ground) const {
        if (settings.subsurface == ExportSettings::Subsurface::Project && settings_ && settings_->subsurface) {
            const auto terrain = *settings_->subsurface;
            if (const auto custom = customTerrain_.find(terrain); custom != customTerrain_.end()) {
                return custom->second.sample(point, y, ground, settings_->subsurfaceLayersFollowTerrain);
            }
            if (terrain == Terrain::StoneMix) { return stoneMix(point, y); }
            if (terrain >= Terrain::CustomEnd) { return builtinMaterial(terrain, point, float(y), ground); }
            return terrainBlock(terrain);
        }
        return subsurfaceBlock(y, settings, key_);
    }
    Block topMaterial(const Cell &cell, QPoint point, int y, int ground, Block base) const {
        if (const auto custom = customTerrain_.find(cell.terrain); custom != customTerrain_.end()) {
            if (y == ground && hasLayer(cell, Layer::Sand)) { return Block::Sand; }
            const bool follow = settings_ && settings_->topLayersFollowTerrain;
            return custom->second.sample(point, y == ground && custom->second.offset(ground, follow) == 0 ? cell.height : float(y),
                                         ground, follow);
        }
        if (cell.terrain >= Terrain::CustomEnd) {
            if (y == ground && base == Block::Sand && hasLayer(cell, Layer::Sand)) { return Block::Sand; }
            return builtinMaterial(cell.terrain, point, y == ground ? cell.height : float(y), ground);
        }
        if (cell.terrain == Terrain::Beach && base == Block::Sand) { return beach(point, y); }
        return cell.terrain == Terrain::StoneMix && base != Block::Sand ? stoneMix(point, y) : base;
    }

    // WorldPainter's Beaches terrain: clay, sand and gravel patches in grass at every depth. Covered grass turns into
    // dirt in the post processing pass.
    Block beach(QPoint point, int y) const {
        constexpr float SmallBlobs = 16.411f, HugeBlobs = 131.101f;
        static const float ClayChance = std::bit_cast<float>(0x3e715708u);
        static const float SandChance = std::bit_cast<float>(0x3d620890u);
        static const float GravelChance = std::bit_cast<float>(0x3e3a6fa8u);
        const double x = float(point.x()) / SmallBlobs, z = float(point.y()) / SmallBlobs, height = float(y) / SmallBlobs;
        if (beachClay_.sample(x, z, height) >= ClayChance) { return Block::Clay; }
        float noise = beachSand_.sample(double(float(point.x()) / HugeBlobs), double(float(point.y()) / HugeBlobs), height);
        noise += beachSand_.sample(x, z, height) / 2;
        if (noise >= SandChance) { return Block::Sand; }
        if (-noise >= GravelChance) { return Block::Gravel; }
        return Block::Grass;
    }

    Block builtinMaterial(Terrain terrain, QPoint point, float z, int ground) const {
        return builtin_.material(terrain, point, z, ground, [this](QPoint at, int y) { return beach(at, y); });
    }

    Block pocketsMaterial(const UndergroundPocketsPattern &pockets, QPoint point, int y, int ground) const {
        if (pockets.material) { return pockets.material->sample(point, y, ground, false); }
        const auto terrain = *pockets.layer.terrain;
        if (const auto mixed = customTerrain_.find(terrain); mixed != customTerrain_.end()) {
            return mixed->second.sample(point, y, ground, settings_ && settings_->topLayersFollowTerrain);
        }
        if (terrain == Terrain::StoneMix) { return stoneMix(point, y); }
        if (terrain >= Terrain::CustomEnd) { return builtinMaterial(terrain, point, float(y), ground); }
        return terrainBlock(terrain);
    }
    bool excavates(Layer layer, QPoint point, int y, float bias) const {
        const float x = point.x() / 32.771f, z = point.y() / 32.771f;
        if (layer == Layer::Caverns) { return caveNoise_[0].sample(x, z, y / 16.411f) + 0.5f - bias > 0.5f; }
        const float height = (y + 15) / 32.771f;
        const auto chasm = [&](int base) {
            return (caveNoise_[base + 2].sample(x, z, height) - bias) + 0.5f > 0.5f &&
                std::sin(double(caveNoise_[base].sample(x, z, height) * 25)) + 0.5 > 0.5 &&
                std::cos(double(caveNoise_[base + 1].sample(x, z, height) * 25)) / 2 + 0.5 > 0.5;
        };
        return chasm(0) || chasm(3);
    }

    Block resources(const Cell &cell, Block base, QPoint point, int y, int subsurfaceCeiling) const {
        if (deposits_.empty() || !cell.present || hasLayer(cell, Layer::Void) || y > subsurfaceCeiling ||
            (base == Block::Bedrock && !bottomless())) { return base; }
        const int intensity = std::max(settings_->resourceMinimum, cell.resourceLevel);
        if (intensity == 0) { return base; }
        for (const auto &deposit : deposits_) {
            if (y < deposit.minY || y > deposit.maxY || deposit.chances[intensity] > 0.5f) { continue; }
            if (deposit.noise.sample(point.x() / deposit.scale, point.y() / deposit.scale, y / deposit.scale) <
                deposit.chances[intensity]) { continue; }
            if (isDeepslate(base) && deposit.block >= Block::GoldOre && deposit.block <= Block::CopperOre) {
                return Block(int(Block::DeepGoldOre) + int(deposit.block) - int(Block::GoldOre));
            }
            if (key_ == Nether && deposit.block == Block::GoldOre) { return Block::NetherGoldOre; }
            return deposit.block;
        }
        return base;
    }

private:
    static std::array<PerlinNoise, 6> caveNoiseSources(qint64 seed) {
        const auto noise = [seed](int offset) { return PerlinNoise(qint64(quint64(seed) + offset)); };
        return {noise(37), noise(41), noise(43), noise(47), noise(49), noise(51)};
    }
    struct Deposit {
        Block block;
        int minY;
        int maxY;
        float scale;
        PerlinNoise noise;
        std::array<float, 16> chances;
    };
    const std::optional<SurfaceSettings> &settings_;
    DimensionKey key_;
    qint64 seed_;
    const BlockCatalog &catalog_;
    PerlinNoise depthNoise_;
    std::array<PerlinNoise, 6> caveNoise_;
    PerlinNoise granite_, diorite_, andesite_, beachSand_, beachClay_;
    mutable StoneMixRandom ownStone_;
    StoneMixRandom *stone_ = &ownStone_;
    BuiltinTerrainBlocks builtin_;
    std::map<Terrain, CustomTerrainPattern> customTerrain_;
    std::vector<GroundCoverPattern> groundCover_;
    std::vector<UndergroundPocketsPattern> undergroundPockets_;
    std::vector<Deposit> deposits_;
};

constexpr int ChunkColumns = ChunkSize * ChunkSize;
using SectionBlocks = std::array<Block, ChunkColumns * ChunkSize>;

struct LegacyBlock { quint16 id; quint8 data = 0; };

LegacyBlock numericBlock(Block block, bool region, const BlockCatalog &catalog) {
    static constexpr LegacyBlock values[]{
        {0}, {2}, {12}, {1}, {3}, {13}, {80}, {172}, {1}, {3}, {7}, {9}, {11}, {78}, {79}, {17}, {18, 4},
        {3, 1}, {54, 2}, {87}, {121}, {24}, {14}, {15}, {16}, {21}, {56}, {73}, {129}, {15}, {14}, {153}, {87},
        {14}, {15}, {16}, {21}, {56}, {73}, {129}, {15}, {20}
    };
    static_assert(std::size(values) == int(Block::Snow2));
    if (block >= Block::Count) {
        const auto &material = catalog.material(block);
        require(material.blockType >= 0 && (!region || material.blockType <= 255),
                QStringLiteral("%1 has no block ID for this Minecraft format.").arg(material.id));
        return {quint16(material.blockType), quint8(material.blockData)};
    }
    if (const auto snow = snowThickness(block)) { return {78, quint8(snow - 1)}; }
    if (block == Block::Clay) { return {82}; }
    if (block == Block::Barrier) { return {166}; }
    if (block == Block::SnowyGrass) { return {2}; }
    if (block == Block::BrownMushroom) { return {39}; }
    if (block == Block::Granite) { return {1, 1}; }
    if (block == Block::Diorite) { return {1, 3}; }
    if (block == Block::Andesite) { return {1, 5}; }
    if (block == Block::Tuff || isDeepslate(block)) { return {1}; }
    // (Java writes terracotta as 172 in McRegion too.)
    if (region && block == Block::NetherQuartzOre) { return {87}; }
    require(int(block) < int(std::size(values)), "Glow lichen has no block ID for this Minecraft format.");
    return values[int(block)];
}

void setNibble(QByteArray &values, int index, quint8 value) {
    auto &packed = values.data()[index / 2];
    packed = char(quint8(packed) | (value << (index % 2 * 4)));
}

Tag byteArray(QByteArray values) { return Tag{.type = Type::Bytes, .bytes = std::move(values)}; }

int legacyBiome(Biome biome) { return javaBiomeId(biome); }

// Several Java biome ids share one modern name (e.g. the old hills variants); named palettes hold each name once.
Biome namedBiome(Biome biome) {
    static const auto canonical = [] {
        std::array<Biome, std::size_t(BiomeSlots)> result{};
        for (int i = int(Biome::Count); i < BiomeSlots; ++i) { result[i] = Biome(i); }
        for (int i = 0; i < int(Biome::Count); ++i) {
            int first = i;
            for (int j = 0; j < i; ++j) {
                if (QByteArrayView(BiomeTable[j].modernId) == QByteArrayView(BiomeTable[i].modernId)) { first = j; break; }
            }
            result[i] = Biome(first);
        }
        return result;
    }();
    return canonical[int(biome)];
}

Biome resolvedBiome(const World &world, const Cell &cell, int ground, DimensionKey key) {
    if (cell.biomeExplicit) { return cell.biome; }
    if (key == Nether) { return Biome::NetherWastes; }
    if (key == End) { return Biome::TheEnd; }
    const int depth = hasLayer(cell, Layer::Lava) ? 0 : cell.water - ground;
    const bool forested = std::any_of(cell.forest.cbegin(), cell.forest.cend(), [](quint8 level) { return level != 0; });
    if (hasLayer(cell, Layer::Frost)) {
        if (forested) { return Biome::SnowyTaiga; }
        if (cell.terrain == Terrain::Water) { return Biome::FrozenRiver; }
        if (depth > 0) { return depth <= 5 ? Biome::FrozenRiver : Biome::FrozenOcean; }
        return Biome::SnowyPlains;
    }
    if (cell.forest[2]) { return Biome::Swamp; }
    if (cell.forest[3]) { return Biome::Jungle; }
    if (depth > 0) { return depth <= 5 ? Biome::River : depth <= 20 ? Biome::Ocean : Biome::DeepOcean; }
    // Only the Deciduous and Pine forests turn the terrain's biome into forest.
    const bool forest = cell.forest[0] || cell.forest[1];
    if (const auto material = world.customTerrain.constFind(cell.terrain);
        material != world.customTerrain.cend() && material->biome) {
        const auto biome = *material->biome;
        if (forest && biome != Biome::Desert && biome != Biome::Badlands) { return Biome::Forest; }
        return biome;
    }
    // Dimension.getAutoBiome: the terrain's default biome, or forest under trees unless that biome is desert or badlands.
    if (cell.biome != Biome::Plains) { return cell.biome; }
    const auto biome = builtinDefaultBiome(cell.terrain);
    if (forest && biome != Biome::Desert && biome != Biome::Badlands) { return Biome::Forest; }
    return biome;
}

Biome quartBiome(const std::array<Cell, ChunkColumns> &columns, int firstX, int firstZ) {
    std::array<int, BiomeSlots> counts{};
    for (int x = firstX; x < firstX + 4; ++x) {
        for (int z = firstZ; z < firstZ + 4; ++z) {
            const auto biome = columns[z * ChunkSize + x].biome;
            if (++counts[int(biome)] >= 8) { return biome; }
        }
    }
    auto best = Biome::Plains;
    for (int i = 0; i < BiomeSlots; ++i) {
        if (counts[i] > counts[int(best)] || (counts[i] == counts[int(best)] && legacyBiome(Biome(i)) < legacyBiome(best))) { best = Biome(i); }
    }
    return best;
}

struct SectionLight {
    QByteArray sky;
    QByteArray block;
};

struct ChunkLight {
    std::vector<SectionLight> sections;
    std::optional<std::array<qint32, ChunkColumns>> heights;
};

using BiomeSection = std::array<Biome, 64>;

QStringList javaRereadOrder(const QStringList &fileOrder);

QByteArray legacyChunkData(int x, int z, Edition edition, qint64 now, const std::array<Cell, ChunkColumns> &columns,
                           const std::array<int, ChunkColumns> &ground, std::span<SectionBlocks> sections, Tag::List blockEntities,
                           bool covered, std::optional<Biome> undergroundBiome, int undergroundTop, const BlockCatalog &catalog,
                           const ChunkLight &lighting, const std::vector<BiomeSection> &caveBiomes, Tag::List liquidTicks,
                           const std::vector<int> *rereadSections = nullptr, Tag::List entityList = {}, bool populate = false) {
    // The dimension's build height: Change height can give McRegion any power of two from 32 to 2048 and 1.17 up to 2032.
    const int top = sections.empty() ? lastBuildHeight(edition) : int(sections.size()) * ChunkSize - 1;
    // A fixup rewrites the sections that Java read back into hash maps; sections it added keep their own order.
    const auto reread = [&](int level) {
        return rereadSections && std::find(rereadSections->cbegin(), rereadSections->cend(), level) != rereadSections->cend();
    };
    QVector<qint32> heights(ChunkColumns);
    QByteArray biomes2D(ChunkColumns, '\0');
    for (int i = 0; i < ChunkColumns; ++i) {
        const auto &cell = columns[i];
        if (cell.present && (covered || !hasLayer(cell, Layer::Void))) {
            heights[i] = covered ? top : std::min(top, std::max(ground[i], int(cell.water)) + 1);
        }
        if (lighting.heights) { heights[i] = (*lighting.heights)[i]; }
        biomes2D[i] = char(legacyBiome(cell.biome));
    }
    const auto entities = list(Type::Compound, std::move(entityList));
    const auto tileEntities = list(Type::Compound, std::move(blockEntities));
    if (edition == Edition::McRegion) {
        const int columnHeight = top + 1;
        QByteArray blocks(columnHeight * ChunkColumns, '\0'), data(blocks.size() / 2, '\0'), heightBytes(ChunkColumns, '\0');
        QByteArray skyLight(data.size(), '\0'), blockLight(data.size(), '\0');
        for (int i = 0; i < ChunkColumns; ++i) { heightBytes[i] = char(heights[i]); }
        const auto copyLight = [&](QByteArray &to, const QByteArray &from, int toIndex, int fromIndex) {
            if (from.isEmpty()) { return; }
            const auto nibble = quint8(from[fromIndex / 2]) >> ((fromIndex & 1) * 4);
            setNibble(to, toIndex, nibble & 15);
        };
        for (int y = 0; y <= top && y / ChunkSize < int(sections.size()); ++y) {
            const auto &states = sections[y / ChunkSize];
            for (int i = 0; i < ChunkColumns; ++i) {
                const int offset = y + (i / 16 + (i % 16) * 16) * columnHeight;
                const auto block = numericBlock(states[(y % 16) * ChunkColumns + i], true, catalog);
                blocks[offset] = char(block.id);
                setNibble(data, offset, block.data);
                if (y / ChunkSize < int(lighting.sections.size())) {
                    const auto &light = lighting.sections[y / ChunkSize];
                    const int index = (y % ChunkSize) * ChunkColumns + i;
                    copyLight(skyLight, light.sky, offset, index);
                    copyLight(blockLight, light.block, offset, index);
                }
            }
        }
        return zip(write(compound({{"Level", ordered({
            {"zPos", integer(z)}, {"Blocks", byteArray(std::move(blocks))}, {"SkyLight", byteArray(std::move(skyLight))},
            {"HeightMap", byteArray(std::move(heightBytes))}, {"LastUpdate", longInt(now)}, {"BlockLight", byteArray(std::move(blockLight))},
            {"Data", byteArray(std::move(data))}, {"xPos", integer(x)}, {"TileEntities", tileEntities},
            {"TerrainPopulated", byte(!populate)}, {"Entities", entities}})}})));
    }
    Tag::List sectionTags;
    for (int y = 0; y < int(sections.size()); ++y) {
        const auto &states = sections[y];
        const bool hasBlocks = std::any_of(states.cbegin(), states.cend(), [](Block block) { return block != Block::Air; });
        const auto *light = lighting.sections.empty() ? nullptr : &lighting.sections[y];
        const auto hasLight = [](const QByteArray &array) {
            return std::any_of(array.cbegin(), array.cend(), [](char value) { return value != 0; });
        };
        const bool numeric = edition == Edition::Java112;
        if (!hasBlocks && !(light && (hasLight(light->block) ||
            (numeric ? light->sky.count(char(0xff)) != light->sky.size() : hasLight(light->sky))))) { continue; }
        if (numeric) {
            QByteArray blocks(states.size(), '\0'), data(states.size() / 2, '\0');
            QByteArray add;
            for (int i = 0; i < int(states.size()); ++i) {
                const auto block = numericBlock(states[i], false, catalog);
                blocks[i] = char(block.id);
                setNibble(data, i, block.data);
                if (block.id > 255) {
                    if (add.isEmpty()) { add = QByteArray(data.size(), '\0'); }
                    setNibble(add, i, block.id >> 8);
                }
            }
            auto section = ordered({{"Blocks", byteArray(std::move(blocks))}, {"SkyLight", byteArray(light ? light->sky : QByteArray(2048, '\xff'))},
                {"Y", byte(y)}, {"BlockLight", byteArray(light ? light->block : QByteArray(2048, '\0'))}, {"Data", byteArray(std::move(data))}});
            if (!add.isEmpty()) {
                section.fields.emplace("Add", byteArray(std::move(add)));
                section.keyOrder.insert(2, "Add");
            }
            if (reread(y)) { section.keyOrder = javaRereadOrder(section.keyOrder); }
            sectionTags.push_back(std::move(section));
        } else {
            // WorldPainter uses its dense MC115AnvilChunk packing for both legacy named-block targets.
            const auto blocks = palette<Block, int(Block::Count)>(states, 4, Type::Compound, true,
                [&](Block block) { return catalog.state(block, true); }, true);
            auto section = ordered({{"BlockStates", blocks.get("data")}, {"Palette", blocks.get("palette")}, {"Y", byte(y)}});
            if (light && !light->sky.isEmpty()) {
                section.fields.emplace("SkyLight", byteArray(light->sky));
                section.keyOrder.insert(2, "SkyLight");
            }
            if (light && !light->block.isEmpty()) {
                section.fields.emplace("BlockLight", byteArray(light->block));
                section.keyOrder.append("BlockLight");
            }
            if (reread(y)) { section.keyOrder = javaRereadOrder(section.keyOrder); }
            sectionTags.push_back(std::move(section));
        }
    }
    if (edition == Edition::Java112) {
        return zip(write(compound({{"Level", ordered({
            {"LightPopulated", byte(1)}, {"zPos", integer(z)}, {"HeightMap", intArray(std::move(heights))},
            {"Sections", list(Type::Compound, std::move(sectionTags))}, {"LastUpdate", longInt(0)}, {"Biomes", byteArray(std::move(biomes2D))},
            {"InhabitedTime", longInt(0)}, {"xPos", integer(x)}, {"TileEntities", tileEntities}, {"TerrainPopulated", byte(!populate)}, {"Entities", entities}})}})));
    }
    // Four by four by four quarts per section, over the dimension's height (1.17 can be up to 2032 high).
    QVector<qint32> biomes3D(64 * std::max(16, (top + 1) / ChunkSize));
    for (int i = 0; i < biomes3D.size(); ++i) {
        const int row = i / 4 % 4 * 4, col = i % 4 * 4;
        auto biome = undergroundBiome && i / 16 * 4 < undergroundTop ? *undergroundBiome
            : edition == Edition::Java115 ? columns[(row + 3) * ChunkSize + col + 3].biome : quartBiome(columns, col, row);
        if (!caveBiomes.empty()) {
            const auto cave = i / 64 < int(caveBiomes.size()) ? caveBiomes[i / 64][i % 64] : Biome::None;
            if (cave != Biome::None) { biome = cave; }
        }
        biomes3D[i] = legacyBiome(biome);
    }
    return zip(write(ordered({{"Level", ordered({
        {"Status", string("full")}, {"isLightOn", byte(1)}, {"zPos", integer(z)}, {"Sections", list(Type::Compound, std::move(sectionTags))},
        {"LastUpdate", longInt(0)}, {"Biomes", intArray(std::move(biomes3D))}, {"InhabitedTime", longInt(0)}, {"xPos", integer(x)},
        {"LiquidTicks", list(Type::Compound, std::move(liquidTicks))}, {"TileEntities", tileEntities}, {"Entities", entities}})},
        {"DataVersion", integer(DataVersion115)}})));
}

int caveIntensity(Layer layer, const Cell &cell, const CaveLayerSettings &settings) {
    return std::max(settings.minimumIntensity, layer == Layer::Caverns ? cell.cavernLevel
        : layer == Layer::Chasms ? cell.chasmLevel : cell.caveLevel);
}

float caveBias(const CaveLayerSettings &settings, int y, int ground, int cover, int intensity, int firstY, bool bottomless) {
    const int roofDistance = settings.surfaceBreaking ? std::numeric_limits<int>::max() : ground - cover - y;
    const int floorDistance = bottomless ? std::numeric_limits<int>::max()
                                         : qint32(quint32(y - 1) - quint32(settings.minimumY));
    const int distanceBias = qint32(10U - quint32(std::min({roofDistance, floorDistance, 10})));
    float bias = 0.5f * std::max(0.1f * distanceBias, 1.0f - intensity / 15.0f);
    if (bottomless && y < firstY + 5) { bias -= (firstY + 5 - y) * 0.05f; }
    return bias;
}

void carveCaveColumn(const World &world, QPoint point, int column, int ground, const Cell &cell, int firstY, int lastY,
                     Layer layer, const CaveLayerSettings &settings, const SurfacePattern &pattern, std::span<SectionBlocks> sections) {
    const int intensity = caveIntensity(layer, cell, settings);
    if (!cell.present || hasLayer(cell, Layer::Void) || intensity == 0) { return; }
    const int maximum = std::min(settings.maximumY, lastY);
    const int terrain = std::min(ground, maximum);
    const int cover = std::max(pattern.depth(world, point, terrain, false), 3);
    const bool fallThrough = settings.minimumY == firstY && pattern.bottomless();
    const int lower = fallThrough ? firstY : std::max(firstY + 1, settings.minimumY);
    const int water = std::max(firstY - 1, settings.waterLevel);
    const QPoint localPoint((point.x() & ~127) + (point.x() & 15), (point.y() & ~127) + (point.y() & 15));
    const int roof = world.bounds.contains(localPoint)
        ? std::min(int(std::floor(double(world.at(localPoint).height) + 0.5)), lastY) : terrain;
    const auto at = [&](int y) -> Block & {
        const int offset = y - firstY;
        return sections[offset / ChunkSize][(offset % ChunkSize) * ChunkColumns + column];
    };
    bool breached = false;
    for (int y = terrain; y >= lower; --y) {
        auto &block = at(y);
        if (block == Block::Air) {
            breached = true;
            continue;
        }
        const auto bias = caveBias(settings, y, terrain, cover, intensity, firstY, fallThrough);
        if (!pattern.excavates(layer, point, y, bias)) { continue; }
        if (!breached && y < maximum && y < lastY) {
            if (settings.glassCeiling) {
                for (int above = y + 1; above <= roof; ++above) { at(above) = Block::Glass; }
            }
            if (settings.surfaceBreaking && !settings.leaveWater) {
                const auto fluid = at(y + 1);
                if (fluid == Block::Water || fluid == Block::Lava) {
                    for (int above = y + 1; above <= roof && at(above) == fluid; ++above) { at(above) = Block::Air; }
                }
            }
        }
        breached = true;
        block = y > water ? Block::Air : settings.floodWithLava ? Block::Lava : Block::Water;
    }
}

// --- java.util.HashMap iteration order -----------------------------------------------------------------------------
// WorldPainter writes NBT compounds from HashMaps, so key order follows the table size and String.hashCode.

quint32 javaHash(QStringView text) {
    quint32 hash = 0;
    for (const auto unit : text) { hash = 31 * hash + unit.unicode(); }
    return hash;
}

int javaTableIndex(quint32 hash, int capacity) { return int((hash ^ (hash >> 16)) & quint32(capacity - 1)); }

int javaTableSizeFor(int count) {
    int capacity = 1;
    while (capacity < count) { capacity <<= 1; }
    return capacity;
}

// Capacity of a default HashMap after count puts.
int javaGrownCapacity(int count) {
    int capacity = 16;
    while (count > capacity * 3 / 4) { capacity <<= 1; }
    return capacity;
}

// Capacity of new HashMap(source) for a source of count entries, before any further puts.
int javaCopyCapacity(int count) {
    if (count == 0) { return 16; }
    return javaTableSizeFor(int(float(count) / 0.75f + 1.0f));
}

QStringList javaIterationOrder(QStringList keys, int capacity) {
    std::stable_sort(keys.begin(), keys.end(), [capacity](const QString &a, const QString &b) {
        return javaTableIndex(javaHash(a), capacity) < javaTableIndex(javaHash(b), capacity);
    });
    return keys;
}

// Key order of a compound that jnbt's NBTInputStream read (puts into a new HashMap in file order) and CompoundTag then
// copied (new HashMap(map)).
QStringList javaRereadOrder(const QStringList &fileOrder) {
    const int count = int(fileOrder.size());
    return javaIterationOrder(javaIterationOrder(fileOrder, javaGrownCapacity(count)), javaCopyCapacity(count));
}

QStringList compoundKeys(const Tag &tag) {
    if (!tag.keyOrder.isEmpty()) {
        QStringList keys = tag.keyOrder;
        for (const auto &[name, value] : tag.fields) {
            if (!keys.contains(name)) { keys.push_back(name); }
        }
        return keys;
    }
    QStringList keys;
    for (const auto &[name, value] : tag.fields) { keys.push_back(name); }
    return keys;
}

// The whole tree as Java reads it back from a file.
void applyJavaReread(Tag &tag) {
    if (tag.type == Type::Compound) {
        tag.keyOrder = javaRereadOrder(compoundKeys(tag));
        for (auto &[name, value] : tag.fields) { applyJavaReread(value); }
    } else if (tag.type == Type::List) {
        for (auto &child : tag.children) { applyJavaReread(child); }
    }
}

struct RenderedChunk {
    // Sections whose biomes Java stores as a full array (MC118AnvilChunk.Section.biomes) because two biomes have been
    // in them at some point; Java then writes biome data even when a single biome remains.
    // 0: not checked yet, 1: a single biome (uniformBiomes), 2: mixed.
    std::vector<quint8> mixedBiomes;
    std::vector<Biome> uniformBiomes;
    std::array<Cell, ChunkColumns> columns;
    std::array<int, ChunkColumns> ground{};
    std::vector<SectionBlocks> blocks;
    std::vector<BiomeSection> caveBiomes;
    Tag::List blockEntities;
    // Entities placed from objects: the chunk's Entities list, or its chunk in the entities region files (1.18 and up).
    Tag::List entities;
    std::size_t diskEntities = 0;
    Tag::List fluidTicks;
    int firstSection = 0;
    bool covered = false;
    // finishGrass ran: like Java's post processor, blocks placed afterwards (falling sand or gravel) don't cover grass.
    bool grassFinished = false;
    std::optional<Biome> undergroundBiome;
    int undergroundTop = MinY;
    // WorldPainter's Populate layer or the dimension's populate flag: Minecraft populates the chunk (TerrainPopulated 0
    // in McRegion and 1.12, status liquid_carvers from 1.18; Java 1.15 to 1.17 cannot leave chunks unpopulated).
    bool populate = false;
    // The chunk as last written to its region file, for WorldPainter's fixups, which read chunks back from disk.
    // reread: written by a fixup, so its compounds have the key order of Java's NBT reader.
    bool reread = false;
    std::vector<int> diskSections;
    // The light as last written, for fixups that recalculate it (MC118AnvilChunk semantics, see FixupLight).
    ChunkLight light;
    int highestSkySection = std::numeric_limits<int>::min();
    std::vector<int> lightSections;
    // MC12AnvilChunk light: a missing section is fully lit and dark, and a new section starts that way.
    bool legacyLight = false;
    std::size_t diskBlockEntities = 0;
    // Set by a parallel terrain fill: the blocks still waiting for a Stone Mix draw (column << 16 | index from the bottom).
    bool filled = false;
    std::vector<quint32> deferredStone;
};

// MC118AnvilChunk.setNamedBiome for a cave biome: records it and whether the section has held two biomes.
void setSectionBiome(RenderedChunk &chunk, int section, int index, Biome biome) {
    if (chunk.caveBiomes.empty()) {
        BiomeSection unpainted;
        unpainted.fill(Biome::None);
        chunk.caveBiomes.resize(chunk.blocks.size(), unpainted);
    }
    if (chunk.mixedBiomes.size() != chunk.blocks.size()) {
        chunk.mixedBiomes.resize(chunk.blocks.size());
        chunk.uniformBiomes.resize(chunk.blocks.size(), Biome::Plains);
    }
    auto &state = chunk.mixedBiomes[section];
    if (state == 0) {
        std::array<Biome, 64> current;
        for (int i = 0; i < 64; ++i) { current[i] = quartBiome(chunk.columns, i % 4 * 4, i / 4 % 4 * 4); }
        if (chunk.undergroundBiome) {
            const int quartLayers = std::clamp((chunk.undergroundTop - (chunk.firstSection + section) * ChunkSize) / 4, 0, 4);
            std::fill_n(current.begin(), quartLayers * 16, *chunk.undergroundBiome);
        }
        const auto &caves = chunk.caveBiomes[section];
        for (int i = 0; i < 64; ++i) { if (caves[i] != Biome::None) { current[i] = caves[i]; } }
        const bool uniform = std::all_of(current.cbegin(), current.cend(), [&](Biome value) { return value == current[0]; });
        state = uniform ? 1 : 2;
        chunk.uniformBiomes[section] = current[0];
    }
    if (state == 1 && biome != chunk.uniformBiomes[section]) { state = 2; }
    chunk.caveBiomes[section][index] = biome;
}

void applyAnnotations(RenderedChunk &chunk, const World &world, QPoint origin, const std::array<Block, 16> &wool,
                      const BlockCatalog &catalog) {
    if (chunk.blocks.empty()) { return; }
    const int minimum = chunk.firstSection * ChunkSize;
    const int height = int(chunk.blocks.size()) * ChunkSize;
    for (int column = 0; column < ChunkColumns; ++column) {
        const auto point = origin + QPoint(column % ChunkSize, column / ChunkSize);
        if (!world.contains(point)) { continue; }
        const auto annotation = world.at(point).annotation;
        if (!annotation || annotation >= wool.size()) { continue; }
        const int offset = chunk.ground[column] + 1 - minimum;
        if (offset < 0 || offset >= height) { continue; }
        auto &block = chunk.blocks[offset / ChunkSize][(offset % ChunkSize) * ChunkColumns + column];
        if (block == Block::Ice || catalog.info(block).veryInsubstantial) { block = wool[annotation]; }
    }
}

float groundCoverDistance(const World &world, const GroundCoverLayer &layer, QPoint point, int limit) {
    float best = limit;
    const auto painted = [&](int x, int z) { return world.hasGroundCover(layer, point + QPoint(x, z)); };
    for (int ring = 1; ring < best; ++ring) {
        if (!painted(ring, 0) || !painted(-ring, 0) || !painted(0, ring) || !painted(0, -ring)) { return ring; }
        for (int shift = 1; shift <= ring; ++shift) {
            if (!painted(ring, shift) || !painted(ring, -shift) || !painted(-ring, shift) || !painted(-ring, -shift) ||
                !painted(shift, ring) || !painted(-shift, ring) || !painted(shift, -ring) || !painted(-shift, -ring)) {
                best = std::min(best, float(std::sqrt(double(ring * ring + shift * shift))));
                break;
            }
        }
    }
    return best;
}

double groundCoverTaper(GroundCoverSettings::Edge edge, double distance, double roundedDistance) {
    switch (edge) {
        case GroundCoverSettings::Edge::Sheer: return 1;
        case GroundCoverSettings::Edge::Linear: return distance;
        case GroundCoverSettings::Edge::Smooth: return (1 - std::cos(distance * std::numbers::pi)) / 2;
        case GroundCoverSettings::Edge::Rounded: return std::sqrt(1 - roundedDistance * roundedDistance);
    }
    Q_UNREACHABLE();
}

int groundCoverOffset(const GroundCoverPattern &pattern, int ground, int effectiveThickness) {
    const bool above = pattern.layer.settings.thickness > 0;
    switch (pattern.anchor) {
        case GroundCoverSettings::Anchor::Bedrock: return 0;
        case GroundCoverSettings::Anchor::Terrain: return -(ground - (above ? 0 : effectiveThickness) + 1);
        case GroundCoverSettings::Anchor::Top: return -(ground + (above ? effectiveThickness : 0) - pattern.material.patternHeight() + 1);
    }
    Q_UNREACHABLE();
}

void applyGroundCover(const World &world, RenderedChunk &chunk, const GroundCoverPattern &pattern, const BlockCatalog &catalog,
                      QPoint origin, int minimumY, int maximumY) {
    const auto &layer = pattern.layer;
    const auto &settings = layer.settings;
    const int thickness = std::abs(settings.thickness);
    const int width = settings.edgeWidth;
    const bool tapered = settings.edge != GroundCoverSettings::Edge::Sheer && thickness > 1;
    for (int x = 0; x < ChunkSize; ++x) {
        for (int z = 0; z < ChunkSize; ++z) {
            const int column = z * ChunkSize + x;
            const QPoint point = origin + QPoint(x, z);
            if (!world.hasGroundCover(layer, point)) { continue; }
            const int ground = chunk.ground[column];
            if (ground < minimumY || ground > maximumY) { continue; }
            const auto block = [&](int y) -> Block & {
                const int index = y - minimumY;
                return chunk.blocks[index / ChunkSize][(index % ChunkSize) * ChunkColumns + column];
            };
            const auto base = block(ground);
            if (catalog.empty(base) || catalog.info(base).insubstantial) { continue; }
            const float distance = tapered ? groundCoverDistance(world, layer, point, width + 1) : width + 1;
            const auto variation = pattern.thicknessVariation(point);
            const double reversed = 1 - (distance - 0.5) / width;
            int effective = thickness;
            if (distance < width + 1) {
                const float normalized = (distance - 1) / (width - 1);
                const int edgeThickness = thickness - 2;
                const double edgeHeight = settings.edge == GroundCoverSettings::Edge::Smooth
                    ? 1.5 + edgeThickness / 2.0 - std::cos(normalized * std::numbers::pi) * (edgeThickness / 2.0)
                    : 1.5 + groundCoverTaper(settings.edge, normalized, reversed) * edgeThickness;
                effective = std::isnan(edgeHeight) ? 0 : int(edgeHeight);
            }
            effective = int(effective + variation);
            const int offset = groundCoverOffset(pattern, ground, effective);
            if (settings.thickness < 0) {
                for (int y = ground; y >= minimumY && ground - y < effective; --y) {
                    if (!catalog.empty(block(y))) { block(y) = pattern.material.sample(point, y + offset, ground, false); }
                }
                continue;
            }
            int eighths = effective * 8;
            if (pattern.smooth) {
                const float normalized = distance / (width + 1);
                const float taperedHeight = distance < width
                    ? float(groundCoverTaper(settings.edge, normalized, reversed) * thickness) : float(thickness);
                const float height = float(taperedHeight + variation);
                eighths = std::max(int(std::floor(double((chunk.columns[column].height + height - ground) / 0.125f) + 0.5)), 1);
            }
            for (int y = ground + 1; y <= maximumY && eighths > 0; ++y, eighths -= 8) {
                const auto material = pattern.material.sample(point, y + offset, ground, false);
                auto &existing = block(y);
                if (catalog.empty(material) || (catalog.info(material).veryInsubstantial &&
                    !catalog.empty(existing) && !catalog.info(existing).insubstantial)) { continue; }
                if (pattern.smooth && eighths < 8) { existing = pattern.partialBlocks.at(material)[eighths - 1]; }
                else { existing = pattern.smooth && material == Block::Snow8 ? Block::SnowBlock : material; }
            }
        }
    }
}

void applyUndergroundPockets(const World &world, RenderedChunk &chunk, const SurfacePattern &surface,
                              const UndergroundPocketsPattern &pockets, QPoint origin, int minimumY, int maximumY) {
    const auto &layer = pockets.layer;
    const int minimum = std::max(minimumY + 1, layer.minimum);
    for (int x = 0; x < ChunkSize; ++x) {
        for (int z = 0; z < ChunkSize; ++z) {
            const int column = z * ChunkSize + x;
            const auto &cell = chunk.columns[column];
            if (!cell.present || hasLayer(cell, Layer::Void)) { continue; }
            const QPoint point = origin + QPoint(x, z);
            const auto intensity = world.pocketIntensity(layer, point);
            if (!intensity) { continue; }
            const int ground = chunk.ground[column];
            int maximum = std::min({ground - surface.depth(world, point, ground, false), maximumY, layer.maximum});
            if (world.surfaceSettings && world.surfaceSettings->coverSteepTerrain) {
                for (const auto offset : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
                    const auto neighbor = point + offset;
                    if (world.contains(neighbor)) { maximum = std::min(maximum, int(std::floor(double(world.at(neighbor).height) + 0.5))); }
                }
            }
            for (int y = maximum; y >= minimum; --y) {
                if (!pockets.replaces(point, y, intensity)) { continue; }
                const int index = y - minimumY;
                chunk.blocks[index / ChunkSize][(index % ChunkSize) * ChunkColumns + column] = surface.pocketsMaterial(pockets, point, y, ground);
            }
        }
    }
}

void applyCustomTerrainLayers(const World &world, RenderedChunk &chunk, const SurfacePattern &surface, QPoint origin, int minimumY, int maximumY,
                              std::optional<bool> before = std::nullopt) {
    auto pocket = surface.undergroundPockets().cbegin();
    const auto end = surface.undergroundPockets().cend();
    const auto applyPockets = [&](const auto &pattern) {
        if (!before || *before == beforeResources(pattern.layer)) {
            applyUndergroundPockets(world, chunk, surface, pattern, origin, minimumY, maximumY);
        }
    };
    for (const auto &cover : surface.groundCover()) {
        while (pocket != end && layerOrder(pocket->layer, cover.layer.settings)) { applyPockets(*pocket++); }
        if (!before || *before == beforeResources(cover.layer.settings)) {
            applyGroundCover(world, chunk, cover, surface.catalog(), origin, minimumY, maximumY);
        }
    }
    for (; pocket != end; ++pocket) { applyPockets(*pocket); }
}

int opacity(Block block, const BlockCatalog &catalog) {
    if (block >= Block::Count) { return catalog.info(block).opacity; }
    if (snowThickness(block) || isLichen(block) || block == Block::BrownMushroom) { return 0; }
    switch (block) {
        case Block::Ice: return 3;
        case Block::OakLeaves:
        case Block::Water: return 1;
        case Block::Air:
        case Block::Chest:
        case Block::Lava:
        case Block::Barrier:
        case Block::Glass: return 0;
        default: return 15;
    }
}

// A light channel the dimension doesn't calculate keeps the value an unlit chunk has in that format.
void withoutSkippedLight(ChunkLight &lighting, const DimensionExportSettings &dimension, Edition edition) {
    if (dimension.skyLight && dimension.blockLight) { return; }
    // MC12AnvilChunk keeps its height map up to date while sky light is calculated.
    if (!dimension.skyLight) { lighting.heights.reset(); }
    for (auto &section : lighting.sections) {
        if (!dimension.skyLight) {
            section.sky = edition == Edition::Java112 ? QByteArray(2048, '\xff') : edition == Edition::McRegion ? QByteArray(2048, '\0') : QByteArray();
        }
        if (!dimension.blockLight) {
            section.block = edition == Edition::Java112 || edition == Edition::McRegion ? QByteArray(2048, '\0') : QByteArray();
        }
    }
}

class LightVolume {
public:
    // Above the highest block of the volume the sky is fully lit, and block light reaches at most 14 levels higher, so
    // the volume stops 15 levels above it (except for McRegion, whose arrays depend on the full height).
    template <class Render>
    static int litHeight(QRect chunks, int sections, Edition edition, const Render &render) {
        if (edition == Edition::McRegion) { return sections * ChunkSize; }
        int highest = -1;
        for (int cx = chunks.left(); cx <= chunks.right(); ++cx) {
            for (int cz = chunks.top(); cz <= chunks.bottom(); ++cz) {
                const auto &chunk = render(cx, cz);
                for (int y = int(chunk.blocks.size()) * ChunkSize - 1; y > highest; --y) {
                    const auto &section = chunk.blocks[y / ChunkSize];
                    const auto begin = section.cbegin() + y % ChunkSize * ChunkColumns;
                    if (std::any_of(begin, begin + ChunkColumns, [](Block block) { return block != Block::Air; })) {
                        highest = y;
                        break;
                    }
                }
            }
        }
        return std::clamp(highest + 16, 1, sections * ChunkSize);
    }

    template <class Render>
    LightVolume(QRect chunks, int sections, Edition edition, const BlockCatalog &catalog, const Render &render)
        : chunks_(chunks), width_(chunks.width() * ChunkSize), plane_(width_ * chunks.height() * ChunkSize),
          height_(litHeight(chunks, sections, edition, render)), fullHeight_(sections * ChunkSize), edition_(edition),
          opacity_(plane_ * height_, 15), sky_(opacity_.size()),
          block_(opacity_.size()), tops_(chunks.width() * chunks.height(), -1), heights_(tops_.size()) {
        const int waterOpacity = edition >= Edition::Java112 ? 3 : 1;
        const bool mcregion = edition == Edition::McRegion;
        int lowestChanged = height_ - 1, highestChanged = 0;
        std::vector<int> lightReceivers;
        // Per block: light loss, emitted light and whether it receives skylight, looked up once.
        struct Optics { qint8 loss = -1; qint8 opacity = 0; qint8 light = 0; bool receives = false; bool water = false; };
        std::vector<Optics> optics;
        const auto opticsOf = [&](Block material) -> const Optics & {
            const auto index = std::size_t(material);
            if (index >= optics.size()) { optics.resize(index + 1); }
            auto &entry = optics[index];
            if (entry.loss < 0) {
                const int opacityValue = opacity(material, catalog);
                entry.opacity = qint8(opacityValue);
                entry.loss = qint8(opacityValue != 15 && catalog.containsWater(material) ? waterOpacity : opacityValue);
                entry.light = qint8(material >= Block::Count ? catalog.info(material).light :
                    material == Block::Lava ? 15 : isLichen(material) ? 7 : material == Block::BrownMushroom ? 1 : 0);
                entry.receives = material >= Block::Count && catalog.info(material).receivesLight;
            }
            return entry;
        };
        for (int cx = chunks.left(); cx <= chunks.right(); ++cx) {
            for (int cz = chunks.top(); cz <= chunks.bottom(); ++cz) {
                const auto &chunk = render(cx, cz);
                if (chunk.blocks.empty()) { continue; }
                int highest = height_ - 1;
                while (highest >= 0) {
                    const auto &section = chunk.blocks[highest / ChunkSize];
                    const auto begin = section.cbegin() + highest % ChunkSize * ChunkColumns;
                    if (std::any_of(begin, begin + ChunkColumns, [](Block block) { return block != Block::Air; })) { break; }
                    --highest;
                }
                const int chunkId = chunkIndex(cx, cz);
                tops_[chunkId] = highest;
                heights_[chunkId].fill(std::max(highest, 0));
                const auto origin = (QPoint(cx, cz) - chunks.topLeft()) * ChunkSize;
                const int highestInitial = (highest / ChunkSize + 1) * ChunkSize - 1;
                for (int z = 0; z < ChunkSize; ++z) {
                    for (int x = 0; x < ChunkSize; ++x) {
                        bool daylight = true;
                        Block above = Block::Air;
                        int pos = location(origin.x() + x, height_ - 1, origin.y() + z);
                        for (int y = height_ - 1; y >= 0; --y, pos -= plane_) {
                            const auto material = chunk.blocks[y / ChunkSize][(y % ChunkSize) * ChunkColumns + z * ChunkSize + x];
                            const auto &optic = opticsOf(material);
                            const int loss = optic.loss;
                            opacity_[pos] = loss;
                            if (mcregion && (y > highestInitial || highest < 0)) { continue; }
                            const bool litWaterSurface = waterOpacity == 1 && material == Block::Water && above == Block::Air;
                            sky_[pos] = daylight && (loss == 0 || litWaterSurface) ? 15 : 0;
                            daylight = daylight && loss == 0;
                            if (daylight && y <= highestInitial) { heights_[chunkId][z * ChunkSize + x] = y; }
                            block_[pos] = optic.light;
                            if (optic.receives) { lightReceivers.push_back(pos); }
                            if (loss != 15 || block_[pos]) { lowestChanged = std::min(lowestChanged, y); }
                            if (loss != 0 || block_[pos]) { highestChanged = std::max(highestChanged, y); }
                            above = material;
                        }
                    }
                }
            }
        }
        lowestChanged_ = lowestChanged;
        highestChanged_ = highestChanged;
        if (mcregion) { spreadMcRegion(lowestChanged, highestChanged); }
        else {
            spread(sky_);
            spread(block_);
        }
        // Some opaque blocks receive skylight from above while blocking its propagation.
        for (const int pos : lightReceivers) {
            const int y = pos / plane_;
            if (y < lowestChanged || y > highestChanged) { continue; }
            const int fromAbove = y == height_ - 1 ? 15 : sky_[pos + plane_];
            sky_[pos] = fromAbove == 15 ? 15 : std::max(fromAbove - 1, 0);
        }
    }

    // BlockPropertiesCalculator.finalise for one chunk: removes the floating leaves (returning their block indices) and
    // patches only their own light from their neighbours, as Java does after lighting; skylight receivers below a removed
    // leaf take their light from above again, since Java's loop reaches them after the leaf.
    template <class Floating, class Receives>
    std::vector<std::pair<int, int>> removeFloatingLeaves(int cx, int cz, const RenderedChunk &chunk, Floating &&floating, Receives &&receives) {
        std::vector<std::pair<int, int>> removed;
        const auto origin = (QPoint(cx, cz) - chunks_.topLeft()) * ChunkSize;
        const int top = std::min(height_, int(chunk.blocks.size()) * ChunkSize) - 1;
        const auto levelAt = [&](const std::vector<quint8> &light, int pos, int y, int dy) -> int {
            if (y + dy >= height_) { return 15; }
            if (y + dy < 0) { return 0; }
            return light[pos + dy * plane_];
        };
        for (int x = 0; x < ChunkSize; ++x) {
            for (int z = 0; z < ChunkSize; ++z) {
                bool changed = false;
                for (int y = top; y >= 0; --y) {
                    const int index = (y % ChunkSize) * ChunkColumns + z * ChunkSize + x;
                    const auto block = chunk.blocks[y / ChunkSize][index];
                    const int pos = location(origin.x() + x, y, origin.y() + z);
                    if (floating(block)) {
                        removed.emplace_back(y / ChunkSize, index);
                        changed = true;
                        opacity_[pos] = 0;
                        const auto patch = [&](std::vector<quint8> &light) {
                            int highest = levelAt(light, pos, y, 1);
                            for (const int neighbor : {pos - 1, pos + 1, pos - width_, pos + width_}) {
                                if (highest >= 15) { break; }
                                highest = std::max<int>(highest, light[neighbor]);
                            }
                            if (highest < 15) { highest = std::max(highest, levelAt(light, pos, y, -1)); }
                            return quint8(std::max(highest - 1, 0));
                        };
                        if (sky_[pos] < 15) { sky_[pos] = patch(sky_); }
                        block_[pos] = patch(block_);
                    } else if (changed && receives(block) && y >= lowestChanged_ && y <= highestChanged_) {
                        const int fromAbove = levelAt(sky_, pos, y, 1);
                        sky_[pos] = fromAbove == 15 ? 15 : std::max(fromAbove - 1, 0);
                    }
                }
            }
        }
        return removed;
    }

    ChunkLight forChunk(int x, int z) const {
        ChunkLight output;
        const int sectionCount = fullHeight_ / ChunkSize;
        output.sections.resize(sectionCount);
        const bool numeric = edition_ >= Edition::Java112;
        if (numeric) { output.heights = heights_[chunkIndex(x, z)]; }
        const auto origin = (QPoint(x, z) - chunks_.topLeft()) * ChunkSize;
        const auto full = QByteArray(2048, '\xff'), dark = QByteArray(2048, '\0');
        bool shadowsAbove = false;
        for (int section = sectionCount - 1; section >= 0; --section) {
            QByteArray sky(2048, '\0'), block(2048, '\0');
            for (int dy = 0; dy < ChunkSize; ++dy) {
                const int y = dy + section * ChunkSize;
                for (int dz = 0; dz < ChunkSize; ++dz) {
                    for (int dx = 0; dx < ChunkSize; ++dx) {
                        const int index = (dy * ChunkSize + dz) * ChunkSize + dx;
                        if (y >= height_) {
                            setNibble(sky, index, 15);
                            continue;
                        }
                        const int pos = location(origin.x() + dx, y, origin.y() + dz);
                        setNibble(sky, index, sky_[pos]);
                        setNibble(block, index, block_[pos]);
                    }
                }
            }
            if (numeric || sky != (shadowsAbove ? dark : full)) {
                output.sections[section].sky = std::move(sky);
                shadowsAbove = true;
            }
            if (numeric || block != dark) { output.sections[section].block = std::move(block); }
        }
        return output;
    }

private:
    int chunkIndex(int x, int z) const { return (z - chunks_.top()) * chunks_.width() + x - chunks_.left(); }
    int location(int x, int y, int z) const { return y * plane_ + z * width_ + x; }

    template <class Visit> void eachNeighbor(int pos, Visit &&visit) const {
        const int x = pos % width_, row = pos % plane_;
        if (x != 0) { visit(pos - 1); }
        if (x < width_ - 1) { visit(pos + 1); }
        if (row >= width_) { visit(pos - width_); }
        if (row < plane_ - width_) { visit(pos + width_); }
        if (pos >= plane_) { visit(pos - plane_); }
        if (pos < int(opacity_.size()) - plane_) { visit(pos + plane_); }
    }

    void spread(std::vector<quint8> &light) const {
        std::deque<int> pending;
        const auto propagate = [&](int pos) {
            eachNeighbor(pos, [&](int next) {
                const int incoming = light[pos] - std::max<int>(opacity_[next], 1);
                if (incoming > light[next]) {
                    light[next] = incoming;
                    pending.push_back(next);
                }
            });
        };
        for (int pos = 0; pos < int(light.size()); ++pos) {
            if (light[pos] > 1) { propagate(pos); }
        }
        while (!pending.empty()) {
            const int pos = pending.front();
            pending.pop_front();
            if (light[pos] > 1) { propagate(pos); }
        }
    }

    void spreadMcRegion(int minimum, int maximum) {
        // McRegion stores zero-filled arrays above the last initialized section. Java increases
        // the propagated range one level past each pass's changes, up to 15 blocks above nearby terrain.
        struct LitChunk { QPoint origin; int limit; };
        std::vector<LitChunk> active;
        for (int x = chunks_.left(); x <= chunks_.right(); ++x) {
            for (int z = chunks_.top(); z <= chunks_.bottom(); ++z) {
                if (tops_[chunkIndex(x, z)] < 0) { continue; }
                int highest = 0;
                const auto nearby = QRect(x - 1, z - 1, 3, 3).intersected(chunks_);
                for (int nx = nearby.left(); nx <= nearby.right(); ++nx) {
                    for (int nz = nearby.top(); nz <= nearby.bottom(); ++nz) { highest = std::max(highest, tops_[chunkIndex(nx, nz)]); }
                }
                active.push_back({(QPoint(x, z) - chunks_.topLeft()) * ChunkSize, std::min(highest + 15, height_ - 1)});
            }
        }
        while (minimum <= maximum) {
            int nextMinimum = height_, nextMaximum = -1;
            for (const auto &[origin, limit] : active) {
                for (int x = 0; x < ChunkSize; ++x) {
                    for (int z = 0; z < ChunkSize; ++z) {
                        for (int y = std::min(maximum, limit); y >= minimum; --y) {
                            const int pos = location(origin.x() + x, y, origin.y() + z);
                            if (opacity_[pos] == 15) { continue; }
                            int sky = y == height_ - 1 ? 15 : 0, block = 0;
                            eachNeighbor(pos, [&](int neighbor) {
                                sky = std::max<int>(sky, sky_[neighbor]);
                                block = std::max<int>(block, block_[neighbor]);
                            });
                            const int loss = std::max<int>(opacity_[pos], 1);
                            sky = std::max<int>(sky - loss, sky_[pos]);
                            block = std::max<int>(block - loss, block_[pos]);
                            if (sky == sky_[pos] && block == block_[pos]) { continue; }
                            sky_[pos] = sky;
                            block_[pos] = block;
                            nextMinimum = std::min(nextMinimum, std::max(y - 1, 0));
                            nextMaximum = std::max(nextMaximum, std::min(y + 1, height_ - 1));
                        }
                    }
                }
            }
            minimum = nextMinimum;
            maximum = nextMaximum;
        }
    }

    QRect chunks_;
    int width_, plane_, height_, fullHeight_;
    int lowestChanged_ = 0, highestChanged_ = -1;
    Edition edition_;
    std::vector<quint8> opacity_, sky_, block_;
    std::vector<int> tops_;
    std::vector<std::array<qint32, ChunkColumns>> heights_;
};

using RenderCache = std::map<std::pair<int, int>, RenderedChunk>;

struct FluidUpdate {
    int x, z, y;
    Block material;
    auto operator<=>(const FluidUpdate &) const = default;
};

Block *blockForEditing(RenderCache &chunks, int x, int z, int y) {
    const auto found = chunks.find({floorDiv(x, ChunkSize), floorDiv(z, ChunkSize)});
    if (found == chunks.end()) { return nullptr; }
    auto &chunk = found->second;
    const int section = floorDiv(y, ChunkSize) - chunk.firstSection;
    if (section < 0 || section >= int(chunk.blocks.size())) { return nullptr; }
    return &chunk.blocks[section][(y & 15) * ChunkColumns + (z & 15) * ChunkSize + (x & 15)];
}

Block blockAt(RenderCache &chunks, int x, int z, int y) {
    const auto *block = blockForEditing(chunks, x, z, y);
    return block ? *block : Block::Air;
}

// The exporter's region cache as seen by the shared object renderer (x and y horizontal, z up).
class CacheObjectWorld : public ObjectWorld {
public:
    CacheObjectWorld(RenderCache &chunks, BlockCatalog &catalog, int minHeight, int maxHeight, bool nameBased)
        : chunks_(chunks), catalog_(catalog), minHeight_(minHeight), maxHeight_(maxHeight), nameBased_(nameBased) {}

    const ObjectBlock &blockAt(int x, int y, int z) override { return describe(block(x, y, z)); }

    void setBlock(int x, int y, int z, const TerrainMaterial &material) override {
        if (auto *at = blockForEditing(x, y, z)) { *at = catalog_.add(material); }
    }

    int highestNonAirBlock(int x, int y) override {
        const auto *found = chunkAt(x >> 4, y >> 4);
        if (!found || found->blocks.empty()) { return std::numeric_limits<int>::min(); }
        const auto &chunk = *found;
        const int column = (y & 15) * ChunkSize + (x & 15);
        for (int section = int(chunk.blocks.size()) - 1; section >= 0; --section) {
            for (int level = ChunkSize - 1; level >= 0; --level) {
                if (!catalog_.empty(chunk.blocks[section][level * ChunkColumns + column])) {
                    return (chunk.firstSection + section) * ChunkSize + level;
                }
            }
        }
        return std::numeric_limits<int>::min();
    }

    int minHeight() const override { return minHeight_; }
    int maxHeight() const override { return maxHeight_; }
    bool nameBased() const override { return nameBased_; }

    void addBlockEntity(int x, int y, const QByteArray &compound) override {
        const auto found = chunks_.find({floorDiv(x, ChunkSize), floorDiv(y, ChunkSize)});
        if (found == chunks_.end() || found->second.blocks.empty()) { return; }
        found->second.blockEntities.push_back(nbt::read(compound));
    }

    // WorldRegion.addEntity: the chunk holding the floored position.
    void addEntity(double x, double y, double height, const QByteArray &compound) override {
        Q_UNUSED(height)
        const auto found = chunks_.find({floorDiv(int(std::floor(x)), ChunkSize), floorDiv(int(std::floor(y)), ChunkSize)});
        if (found == chunks_.end() || found->second.blocks.empty()) { return; }
        found->second.entities.push_back(nbt::read(compound));
    }

private:
    // The last chunk looked up, like Java's CachingMinecraftWorld.cachedChunk; chunks are never removed from the cache
    // while this world exists.
    RenderedChunk *chunkAt(int chunkX, int chunkZ) {
        if (chunkX != cachedX_ || chunkZ != cachedZ_ || !cachedValid_) {
            const auto found = chunks_.find({chunkX, chunkZ});
            cachedChunk_ = found == chunks_.end() ? nullptr : &found->second;
            cachedX_ = chunkX;
            cachedZ_ = chunkZ;
            cachedValid_ = true;
        }
        return cachedChunk_;
    }
    Block *blockForEditing(int x, int y, int z) {
        auto *chunk = chunkAt(x >> 4, y >> 4);
        if (!chunk) { return nullptr; }
        const int section = (z >> 4) - chunk->firstSection;
        if (section < 0 || section >= int(chunk->blocks.size())) { return nullptr; }
        return &chunk->blocks[section][(z & 15) * ChunkColumns + (y & 15) * ChunkSize + (x & 15)];
    }
    Block block(int x, int y, int z) {
        const auto *at = blockForEditing(x, y, z);
        return at ? *at : Block::Air;
    }
public:
    // Material.invert for a catalog block (InvertedWorld): top and bottom halves swap, hanging blocks flip.
    Block invert(Block block) {
        const auto index = std::size_t(block);
        if (index < inverted_.size() && inverted_[index] != Block::Count) { return inverted_[index]; }
        const auto material = describe(block).material;
        const auto flipped = invertMaterial(material, nameBased_);
        const Block result = flipped == material ? block : catalog_.add(flipped);
        if (index >= inverted_.size()) { inverted_.resize(index + 1, Block::Count); }
        inverted_[index] = result;
        return result;
    }
private:
    const ObjectBlock &describe(Block block) {
        const auto index = std::size_t(block);
        if (index < fastDescribed_.size() && fastDescribed_[index]) { return *fastDescribed_[index]; }
        const auto &result = describeSlow(block);
        if (index >= fastDescribed_.size()) { fastDescribed_.resize(index + 1, nullptr); }
        fastDescribed_[index] = &result;
        return result;
    }
    const ObjectBlock &describeSlow(Block block) {
        auto found = described_.find(block);
        if (found != described_.end()) { return found->second; }
        TerrainMaterial material;
        if (block >= Block::Count) {
            material = catalog_.material(block);
        } else {
            const auto state = blockState(block, false);
            QMap<QString, QString> values;
            QStringList order;
            if (state.fields.contains("Properties")) {
                const auto &properties = state.get("Properties");
                for (const auto &[name, value] : properties.fields) { values.insert(name, value.text); }
                order = properties.keyOrder;
            }
            material = resolveTerrainMaterial(state.get("Name").text, std::move(values));
            material.propertyOrder = std::move(order);
            // Glow lichen has no legacy block ID, like Java's Material.
            const bool lichen = block >= Block::LichenDown && block <= Block::WetLichenWest;
            if (material.blockType < 0 && !lichen) {
                const auto legacy = numericBlock(block, false, catalog_);
                material.blockType = legacy.id;
                material.blockData = legacy.data;
            }
        }
        return described_.emplace(block, describeBlock(material)).first->second;
    }

    RenderCache &chunks_;
    BlockCatalog &catalog_;
    int minHeight_, maxHeight_;
    bool nameBased_;
    std::vector<Block> inverted_;
    std::map<Block, ObjectBlock> described_;
    std::vector<const ObjectBlock *> fastDescribed_;
    RenderedChunk *cachedChunk_ = nullptr;
    int cachedX_ = 0, cachedZ_ = 0;
    bool cachedValid_ = false;
};

// org.pepsoft.minecraft.RegionFile, for writing chunks into an existing region file: rewrites in place when the sector
// count is unchanged, otherwise takes the first free run of sectors or grows the file. Freed sectors keep their bytes.
class JavaRegionFile {
public:
    explicit JavaRegionFile(const QString &path) : file_(path) {
        require(file_.open(QIODevice::ReadWrite), file_.errorString());
        if (file_.size() < Sector) {
            require(file_.resize(2 * Sector), file_.errorString());
        }
        if (file_.size() & 0xfff) {
            // Java writes (length & 0xfff) zero bytes at the end.
            const auto extra = file_.size() & 0xfff;
            require(file_.seek(file_.size()) && file_.write(QByteArray(extra, '\0')) == extra, file_.errorString());
        }
        const qint64 length = file_.size();
        const int sectors = (length & 0xfff) == 0 ? int(length / Sector) : int(((length >> 12) + 1));
        free_.assign(sectors, true);
        require(file_.seek(0), file_.errorString());
        const auto header = file_.read(Sector);
        if (!free_.empty()) {
            free_[0] = false;
            for (int i = 0; i < 1024; ++i) {
                offsets_[i] = qFromBigEndian<quint32>(header.constData() + i * 4);
                const int start = int(offsets_[i] >> 8), count = int(offsets_[i] & 0xff);
                if (offsets_[i] && start + count <= int(free_.size())) {
                    for (int sector = 0; sector < count; ++sector) { free_[start + sector] = false; }
                }
            }
        }
        if (free_.size() > 1) { free_[1] = false; }
    }

    void write(int x, int z, const QByteArray &data, quint32 timestamp) {
        const int slot = wrap(x, RegionSize) + wrap(z, RegionSize) * RegionSize;
        int sectorNumber = int(offsets_[slot] >> 8);
        const int allocated = int(offsets_[slot] & 0xff);
        const int needed = int((data.size() + 5) / Sector + 1);
        require(needed < 256, "Maximum chunk size is 1MB");
        if (sectorNumber != 0 && allocated == needed) {
            writeAt(sectorNumber, data);
        } else {
            for (int i = 0; i < allocated; ++i) { free_[sectorNumber + i] = true; }
            int runStart = -1, runLength = 0;
            const auto first = std::find(free_.cbegin(), free_.cend(), true);
            if (first != free_.cend()) {
                runStart = int(first - free_.cbegin());
                for (int i = runStart; i < int(free_.size()); ++i) {
                    if (runLength != 0) {
                        if (free_[i]) { ++runLength; } else { runLength = 0; }
                    } else if (free_[i]) {
                        runStart = i;
                        runLength = 1;
                    }
                    if (runLength >= needed) { break; }
                }
            }
            if (runLength >= needed) {
                sectorNumber = runStart;
                setOffset(slot, (quint32(sectorNumber) << 8) | quint32(needed));
                for (int i = 0; i < needed; ++i) { free_[sectorNumber + i] = false; }
                writeAt(sectorNumber, data);
            } else {
                sectorNumber = int(free_.size());
                require(file_.seek(file_.size()) && file_.write(QByteArray(needed * Sector, '\0')) == needed * Sector, file_.errorString());
                for (int i = 0; i < needed; ++i) { free_.push_back(false); }
                writeAt(sectorNumber, data);
                setOffset(slot, (quint32(sectorNumber) << 8) | quint32(needed));
            }
        }
        QByteArray stamp(4, Qt::Uninitialized);
        qToBigEndian<quint32>(timestamp, stamp.data());
        require(file_.seek(Sector + slot * 4) && file_.write(stamp) == 4, file_.errorString());
    }

private:
    void writeAt(int sector, const QByteArray &data) {
        QByteArray header(5, Qt::Uninitialized);
        qToBigEndian<quint32>(quint32(data.size() + 1), header.data());
        header[4] = 2;
        require(file_.seek(qint64(sector) * Sector) && file_.write(header) == 5 && file_.write(data) == data.size(), file_.errorString());
    }
    void setOffset(int slot, quint32 offset) {
        offsets_[slot] = offset;
        QByteArray value(4, Qt::Uninitialized);
        qToBigEndian<quint32>(offset, value.data());
        require(file_.seek(slot * 4) && file_.write(value) == 4, file_.errorString());
    }

    QFile file_;
    std::array<quint32, 1024> offsets_{};
    std::vector<bool> free_;
};

// java.awt.Point.hashCode.
qint32 javaPointHash(int x, int y) {
    qint64 bits = std::bit_cast<qint64>(double(x));
    bits ^= qint64(quint64(std::bit_cast<qint64>(double(y))) * 31);
    return qint32(bits) ^ qint32(bits >> 32);
}

// A java.util.HashMap or HashSet keyed by java.awt.Point, for its iteration order.
template <typename Value>
class JavaPointMap {
public:
    explicit JavaPointMap(int initialCapacity = 0) : requested_(initialCapacity) {}
    bool contains(QPoint key) const { return find(key) != entries_.end(); }
    Value &operator[](QPoint key) {
        auto found = find(key);
        if (found != entries_.end()) { return found->value; }
        if (capacity_ == 0) { capacity_ = requested_ > 0 ? javaTableSizeFor(requested_) : 16; }
        entries_.push_back({key, sequence_++, Value{}});
        if (int(entries_.size()) > capacity_ * 3 / 4) { capacity_ <<= 1; }
        return entries_.back().value;
    }
    void remove(QPoint key) {
        auto found = find(key);
        if (found != entries_.end()) { entries_.erase(found); }
    }
    bool empty() const { return entries_.empty(); }
    std::size_t size() const { return entries_.size(); }
    // Entries in iteration order.
    std::vector<std::pair<QPoint, Value *>> ordered() {
        std::vector<Entry *> sorted;
        for (auto &entry : entries_) { sorted.push_back(&entry); }
        const int capacity = std::max(capacity_, 1);
        std::stable_sort(sorted.begin(), sorted.end(), [capacity](const Entry *a, const Entry *b) {
            const auto ia = javaTableIndex(quint32(javaPointHash(a->key.x(), a->key.y())), capacity);
            const auto ib = javaTableIndex(quint32(javaPointHash(b->key.x(), b->key.y())), capacity);
            return ia != ib ? ia < ib : a->sequence < b->sequence;
        });
        std::vector<std::pair<QPoint, Value *>> result;
        for (auto *entry : sorted) { result.emplace_back(entry->key, &entry->value); }
        return result;
    }

private:
    struct Entry { QPoint key; quint64 sequence; Value value; };
    typename std::vector<Entry>::iterator find(QPoint key) {
        return std::find_if(entries_.begin(), entries_.end(), [&](const Entry &entry) { return entry.key == key; });
    }
    typename std::vector<Entry>::const_iterator find(QPoint key) const {
        return std::find_if(entries_.cbegin(), entries_.cend(), [&](const Entry &entry) { return entry.key == key; });
    }
    std::vector<Entry> entries_;
    int requested_ = 0;
    int capacity_ = 0;
    quint64 sequence_ = 0;
};

// CachingMinecraftWorld as WorldPainter's fixups use it: chunks are read back from the region files, the ones that are
// edited are marked dirty (even when nothing changes) and written back when evicted from the 512 chunk cache or when
// the world is closed, in HashSet order. Chunks come from the exporter's retained copies of what it wrote.
class FixupWorld : public CacheObjectWorld {
public:
    using Saver = std::function<void(QPoint chunk)>;
    FixupWorld(RenderCache &retained, const std::set<std::pair<int, int>> &written, BlockCatalog &catalog, int minHeight, int maxHeight,
               bool nameBased, Saver save)
        : CacheObjectWorld(retained, catalog, minHeight, maxHeight, nameBased), retained_(retained), written_(written),
          save_(std::move(save)) {}

    const ObjectBlock &blockAt(int x, int y, int z) override {
        chunk(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize));
        return CacheObjectWorld::blockAt(x, y, z);
    }
    void setBlock(int x, int y, int z, const TerrainMaterial &material) override {
        if (editing(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize))) { CacheObjectWorld::setBlock(x, y, z, material); }
    }
    int highestNonAirBlock(int x, int y) override {
        chunk(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize));
        return CacheObjectWorld::highestNonAirBlock(x, y);
    }
    void addBlockEntity(int x, int y, const QByteArray &compound) override {
        if (editing(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize))) { CacheObjectWorld::addBlockEntity(x, y, compound); }
    }
    void addEntity(double x, double y, double height, const QByteArray &compound) override {
        if (editing(floorDiv(int(std::floor(x)), ChunkSize), floorDiv(int(std::floor(y)), ChunkSize))) {
            CacheObjectWorld::addEntity(x, y, height, compound);
        }
    }
    // MinecraftWorld.markForUpdateWorld with MC118AnvilChunk.addFluidTick.
    void markForUpdate(int x, int y, int z, bool lava, JavaRandom &random) {
        if (!editing(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize))) { return; }
        auto &ticks = retained_.at({floorDiv(x, ChunkSize), floorDiv(y, ChunkSize)}).fluidTicks;
        const QString identity = id(lava ? "lava" : "water");
        for (auto tick = ticks.begin(); tick != ticks.end(); ++tick) {
            if (tick->get("x").number == x && tick->get("y").number == z && tick->get("z").number == y) {
                if (tick->get("i").text == identity) { return; }
                ticks.erase(tick);
                break;
            }
        }
        ticks.push_back(ordered({{"p", integer(0)}, {"t", integer(random.nextInt(30) + 1)}, {"x", integer(x)}, {"y", integer(z)},
                                 {"i", string(identity)}, {"z", integer(y)}}));
    }
    // MinecraftWorld.getChunk and getChunkForEditing for code that works on whole chunks.
    RenderedChunk *loadChunk(int x, int z) { return chunk(x, z) ? &retained_.at({x, z}) : nullptr; }
    RenderedChunk *editChunk(int x, int z) { return editing(x, z) ? &retained_.at({x, z}) : nullptr; }
    void close() {
        for (const auto &[point, value] : dirty_.ordered()) { save_(point); }
        dirty_ = JavaPointMap<bool>(CacheSize);
    }

private:
    static constexpr int CacheSize = 512;

    bool chunk(int x, int z) {
        if (x == cachedX_ && z == cachedZ_) { return cachedExists_; }
        cachedX_ = x;
        cachedZ_ = z;
        cachedForEditing_ = false;
        const QPoint point(x, z);
        const auto cached = cache_.find(point);
        if (cached == cache_.end()) {
            const std::pair key(x, z);
            const bool exists = retained_.contains(key) && !retained_.at(key).blocks.empty();
            if (!exists && written_.contains(key)) {
                throw std::logic_error("A fixup read a chunk that the exporter no longer holds.");
            }
            while (int(cache_.size()) >= CacheSize) {
                const auto oldest = lru_.front();
                lru_.pop_front();
                cache_.erase(oldest);
                if (dirty_.contains(oldest)) {
                    save_(oldest);
                    dirty_.remove(oldest);
                }
            }
            cache_.emplace(point, exists);
            cachedExists_ = exists;
        } else {
            cachedExists_ = cached->second;
            lru_.remove(point);
        }
        lru_.push_back(point);
        return cachedExists_;
    }
    bool editing(int x, int z) {
        if (x == cachedX_ && z == cachedZ_) {
            if (!cachedForEditing_ && cachedExists_) {
                dirty_[QPoint(x, z)] = true;
                cachedForEditing_ = true;
            }
            return cachedExists_;
        }
        const bool exists = chunk(x, z);
        if (exists) { dirty_[QPoint(x, z)] = true; }
        cachedForEditing_ = true;
        return exists;
    }

    RenderCache &retained_;
    const std::set<std::pair<int, int>> &written_;
    Saver save_;
    std::map<QPoint, bool, bool (*)(const QPoint &, const QPoint &)> cache_{[](const QPoint &a, const QPoint &b) {
        return std::pair(a.x(), a.y()) < std::pair(b.x(), b.y());
    }};
    std::list<QPoint> lru_;
    JavaPointMap<bool> dirty_{CacheSize};
    int cachedX_ = std::numeric_limits<int>::min(), cachedZ_ = std::numeric_limits<int>::min();
    bool cachedExists_ = false;
    bool cachedForEditing_ = false;
};

// Pass 2 of Java1_15PostProcessor over a fixup's volume: uncontained water and lava are marked for update.

// The light and leaf distances of chunks that WorldPainter read back from disk (MC118AnvilChunk): a missing section or
// light array reads as dark below the highest section with sky light and fully lit above it.
class FixupLight {
    static bool inRange(const RenderedChunk &chunk, int level) {
        return level - chunk.firstSection >= 0 && level - chunk.firstSection < int(chunk.light.sections.size());
    }
    static bool present(const RenderedChunk &chunk, int level) {
        return inRange(chunk, level) &&
               (std::find(chunk.diskSections.cbegin(), chunk.diskSections.cend(), level) != chunk.diskSections.cend() ||
                std::find(chunk.lightSections.cbegin(), chunk.lightSections.cend(), level) != chunk.lightSections.cend());
    }
    // MC118AnvilChunk creates an empty section when light is set where none was read.
    static void create(RenderedChunk &chunk, int level) {
        if (!present(chunk, level) && inRange(chunk, level)) { chunk.lightSections.push_back(level); }
    }
    static QByteArray *section(RenderedChunk &chunk, int level, bool sky) {
        if (!present(chunk, level)) { return nullptr; }
        auto &light = chunk.light.sections[std::size_t(level - chunk.firstSection)];
        auto *array = sky ? &light.sky : &light.block;
        return array->isEmpty() ? nullptr : array;
    }
    static const QByteArray *section(const RenderedChunk &chunk, int level, bool sky) {
        return section(const_cast<RenderedChunk &>(chunk), level, sky);
    }

public:
    static quint8 sky(const RenderedChunk &chunk, int x, int y, int z) {
        const int level = floorDiv(y, ChunkSize);
        const auto *array = section(chunk, level, true);
        if (!array) { return chunk.legacyLight || level > chunk.highestSkySection ? 15 : 0; }
        return nibble(*array, index(x, y, z));
    }
    static quint8 block(const RenderedChunk &chunk, int x, int y, int z) {
        const auto *array = section(chunk, floorDiv(y, ChunkSize), false);
        return array ? nibble(*array, index(x, y, z)) : 0;
    }
    static void setSky(RenderedChunk &chunk, int x, int y, int z, quint8 value) {
        const int level = floorDiv(y, ChunkSize);
        const quint8 fallback = chunk.legacyLight || level > chunk.highestSkySection ? 15 : 0;
        auto *array = section(chunk, level, true);
        if (!array) {
            if (value == fallback || !inRange(chunk, level)) { return; }
            create(chunk, level);
            if (chunk.legacyLight) {
                auto &light = chunk.light.sections[level - chunk.firstSection];
                light.sky = QByteArray(2048, '\xff');
                if (light.block.isEmpty()) { light.block = QByteArray(2048, '\0'); }
                put(light.sky, index(x, y, z), value);
                return;
            }
            auto &light = chunk.light.sections[level - chunk.firstSection];
            light.sky = QByteArray(2048, fallback ? '\xff' : '\0');
            if (level > chunk.highestSkySection) { chunk.highestSkySection = level; }
            array = &light.sky;
        }
        put(*array, index(x, y, z), value);
    }
    static void setBlock(RenderedChunk &chunk, int x, int y, int z, quint8 value) {
        const int level = floorDiv(y, ChunkSize);
        auto *array = section(chunk, level, false);
        if (!array) {
            if (value == 0 || !inRange(chunk, level)) { return; }
            create(chunk, level);
            if (chunk.legacyLight) {
                auto &light = chunk.light.sections[level - chunk.firstSection];
                if (light.sky.isEmpty()) { light.sky = QByteArray(2048, '\xff'); }
                light.block = QByteArray(2048, '\0');
                put(light.block, index(x, y, z), value);
                return;
            }
            auto &light = chunk.light.sections[level - chunk.firstSection];
            light.block = QByteArray(2048, '\0');
            array = &light.block;
        }
        put(*array, index(x, y, z), value);
    }

private:
    static int index(int x, int y, int z) { return ((y & 15) * ChunkSize + (z & 15)) * ChunkSize + (x & 15); }
    static quint8 nibble(const QByteArray &values, int at) { return (quint8(values[at >> 1]) >> ((at & 1) * 4)) & 15; }
    static void put(QByteArray &values, int at, quint8 value) {
        auto &packed = values.data()[at >> 1];
        const int shift = (at & 1) * 4;
        packed = char((quint8(packed) & ~(15 << shift)) | ((value & 15) << shift));
    }
};

// WPObjectFixup.recalculateBlockProperties: WorldPainter's BlockPropertiesCalculator over a box around a fixup, with its
// box first pass, its propagation passes until nothing changes and its final pass.
template <typename Access> class BlockPropertiesCalculator {
    using Chunk = typename Access::Chunk;

public:
    BlockPropertiesCalculator(Access access, BlockCatalog &catalog, int minHeight, int maxHeight, bool skyLight, bool blockLight,
                              bool leaves, int waterOpacity, bool removeFloatingLeaves = false)
        : world_(std::move(access)), catalog_(catalog), minHeight_(minHeight), maxHeight_(maxHeight), light_(skyLight || blockLight),
          sky_(skyLight), block_(blockLight), leaves_(leaves), removeFloating_(leaves && removeFloatingLeaves),
          waterOpacity_(waterOpacity) {}

    // Box in Minecraft coordinates, upper bounds exclusive.
    void run(int x1, int x2, int y1, int y2, int z1, int z2) {
        if (x2 <= x1 || y2 <= y1 || z2 <= z1) { return; }
        setDirtyArea(x1, x2, y1, y2, z1, z2);
        firstPass();
        while (secondPass()) {}
        finalise(y1, y2);
    }

    // AbstractWorldExporter.blockPropertiesPass over one region: the per-chunk first pass over the region and its ring of
    // chunks, then propagation within the region extended by one chunk, and the final pass.
    void runRegion(int rx, int rz) {
        int low = std::numeric_limits<int>::max(), high = std::numeric_limits<int>::min();
        for (int cx = (rx << 5) - 1; cx <= (rx << 5) + 32; ++cx) {
            for (int cz = (rz << 5) - 1; cz <= (rz << 5) + 32; ++cz) {
                auto *chunk = world_.loadChunk(cx, cz);
                if (!chunk) { continue; }
                const auto [chunkLow, chunkHigh] = chunkFirstPass(*chunk);
                low = std::min(low, chunkLow);
                high = std::max(high, chunkHigh);
            }
        }
        if (low == std::numeric_limits<int>::max()) { return; }
        setDirtyArea((rx << 9) - 16, ((rx + 1) << 9) + 16, low, high + 1, (rz << 9) - 16, ((rz + 1) << 9) + 16);
        while (secondPass()) {}
        finalise(low, high + 1);
    }

private:
    void setDirtyArea(int x1, int x2, int y1, int y2, int z1, int z2) {
        dx1_ = x1; dx2_ = x2; dy1_ = y1; dy2_ = y2; dz1_ = z1; dz2_ = z2;
        cx1_ = x1 >> 4; cz1_ = z1 >> 4; cx2_ = (x2 - 1) >> 4; cz2_ = (z2 - 1) >> 4;
        const int width = cx2_ - cx1_ + 1, depth = cz2_ - cz1_ + 1;
        maxHeights_.assign(std::size_t(width * depth), std::numeric_limits<int>::min());
        for (int cz = cz1_; cz <= cz2_; ++cz) {
            for (int cx = cx1_; cx <= cx2_; ++cx) {
                const auto *chunk = world_.loadChunk(cx, cz);
                const int highest = chunk ? std::min(highestNonAir(*chunk) + 15, maxHeight_ - 1) : std::numeric_limits<int>::min();
                for (int dz = -1; dz <= 1; ++dz) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int mx = cx + dx - cx1_, mz = cz + dz - cz1_;
                        if (mx >= 0 && mz >= 0 && mz < depth && mx < width) {
                            auto &value = maxHeights_[std::size_t(mz * width + mx)];
                            value = std::max(value, highest);
                        }
                    }
                }
            }
        }
    }

    // BlockPropertiesCalculator.firstPass(Chunk): returns the low and high marks of the volume that needs propagating.
    std::pair<int, int> chunkFirstPass(Chunk &chunk) {
        bool daylight[16][16];
        for (auto &row : daylight) { std::fill(std::begin(row), std::end(row), true); }
        // The height map, for chunk formats that keep one (MC12AnvilChunk).
        constexpr bool heightMap = requires(Chunk &c) { Access::setHeight(c, 0, 0, 0); };
        int heights[16][16];
        if constexpr (heightMap) {
            for (auto &row : heights) { std::fill(std::begin(row), std::end(row), std::clamp(highestNonAir(chunk), minHeight_, maxHeight_ - 1)); }
        }
        int high = minHeight_, low = maxHeight_ - 1;
        int maxY = std::clamp(highestNonAir(chunk), minHeight_ - 1, maxHeight_ - 1);
        maxY = (((maxY >> 4) + 1) << 4) - 1;
        for (int y = maxY; y >= minHeight_; --y) {
            for (int xi = 0; xi < 16; ++xi) {
                for (int zi = 0; zi < 16; ++zi) {
                    const int x = chunkX(chunk) * 16 + xi, z = chunkZ(chunk) * 16 + zi;
                    Block block = material(chunk, x, y, z);
                    if (leaves_ && traits(block).leaf) {
                        if (distanceOf(block)) {
                            block = withDistance(block, std::nullopt);
                            setMaterial(chunk, x, y, z, block);
                        }
                        low = std::min(low, y);
                        high = std::max(high, y);
                    }
                    const auto &t = traits(block);
                    if (sky_) {
                        const int current = Access::sky(chunk, x, y, z);
                        int sky = 0;
                        if (t.opacity != 15) {
                            low = std::min(low, y);
                            const int transparency = opacityOf(block);
                            if (transparency == 0 && daylight[xi][zi]) {
                                sky = 15;
                                if constexpr (heightMap) { heights[xi][zi] = y; }
                            }
                            else {
                                if (transparency > 0) { high = std::max(high, y); }
                                daylight[xi][zi] = false;
                            }
                        } else {
                            high = std::max(high, y);
                            daylight[xi][zi] = false;
                        }
                        if (sky != current) { Access::setSky(chunk, x, y, z, quint8(sky)); }
                    }
                    if (block_) {
                        const int currentBlock = Access::block(chunk, x, y, z);
                        int blockLight = 0;
                        if (t.light > 0) {
                            high = std::max(high, y);
                            low = std::min(low, y);
                            blockLight = t.light;
                        }
                        if (blockLight != currentBlock) { Access::setBlock(chunk, x, y, z, quint8(blockLight)); }
                    }
                }
            }
        }
        if constexpr (heightMap) {
            if (sky_) {
                for (int xi = 0; xi < 16; ++xi) {
                    for (int zi = 0; zi < 16; ++zi) {
                        if (Access::height(chunk, xi, zi) != heights[xi][zi]) { Access::setHeight(chunk, xi, zi, heights[xi][zi]); }
                    }
                }
            }
        }
        return {low, high};
    }

    struct Traits { bool known = false; int opacity = 0; int light = 0; bool receives = false; bool leaf = false; bool sustains = false;
                    bool water = false; bool waterNamed = false; bool empty = false; bool air = false; };

    const Traits &traits(Block block) {
        const auto index = std::size_t(block);
        if (index >= traits_.size()) { traits_.resize(index + 1); }
        auto &entry = traits_[index];
        if (!entry.known) {
            entry.known = true;
            entry.opacity = opacity(block, catalog_);
            entry.light = block >= Block::Count ? catalog_.info(block).light :
                block == Block::Lava ? 15 : isLichen(block) ? 7 : block == Block::BrownMushroom ? 1 : 0;
            entry.receives = block >= Block::Count && catalog_.info(block).receivesLight;
            entry.water = catalog_.containsWater(block);
            entry.empty = catalog_.empty(block);
            if (block >= Block::Count) {
                const auto &material = catalog_.material(block);
                const auto name = QStringView(material.id).mid(material.id.indexOf(':') + 1);
                entry.leaf = name.endsWith(u"_leaves");
                entry.sustains = name.endsWith(u"_log") || name.endsWith(u"_wood") || name == u"crimson_hyphae" ||
                                 name == u"crimson_stem" || name == u"warped_hyphae" || name == u"warped_stem";
                entry.waterNamed = material.id == u"minecraft:water";
                entry.air = material.id == u"minecraft:air" && material.properties.isEmpty();
            } else {
                entry.sustains = block == Block::OakLog;
                entry.waterNamed = block == Block::Water;
                entry.air = block == Block::Air;
            }
        }
        return entry;
    }
    int opacityOf(Block block) { const auto &t = traits(block); return t.water ? waterOpacity_ : t.opacity; }
    static bool holds(const Chunk &chunk, int y) { return Access::holds(chunk, y); }
    Block material(Chunk &chunk, int x, int y, int z) { return holds(chunk, y) ? Access::get(chunk, x, y, z) : Block::Air; }
    void setMaterial(Chunk &chunk, int x, int y, int z, Block block) { if (holds(chunk, y)) { Access::set(chunk, x, y, z, block); } }
    int highestNonAir(const Chunk &chunk) { return Access::highestNonAir(chunk, [this](Block block) { return traits(block).air; }); }
    int chunkX(const Chunk &chunk) const { return world_.chunkX(chunk); }
    int chunkZ(const Chunk &chunk) const { return world_.chunkZ(chunk); }
    Chunk *neighbor(int x, int z) { return world_.loadChunk(floorDiv(x, ChunkSize), floorDiv(z, ChunkSize)); }
    int skyAt(Chunk &chunk, int cx, int cz, int x, int y, int z) {
        if (y < minHeight_) { return 0; }
        if (y >= maxHeight_) { return 15; }
        if (floorDiv(x, ChunkSize) == cx && floorDiv(z, ChunkSize) == cz) { return Access::sky(chunk, x, y, z); }
        const auto *other = neighbor(x, z);
        return other ? Access::sky(*other, x, y, z) : 0;
    }
    int blockAt(Chunk &chunk, int cx, int cz, int x, int y, int z) {
        if (y < minHeight_ || y >= maxHeight_) { return 0; }
        if (floorDiv(x, ChunkSize) == cx && floorDiv(z, ChunkSize) == cz) { return Access::block(chunk, x, y, z); }
        const auto *other = neighbor(x, z);
        return other ? Access::block(*other, x, y, z) : 0;
    }
    Block materialAt(Chunk &chunk, int cx, int cz, int x, int y, int z) {
        if (floorDiv(x, ChunkSize) == cx && floorDiv(z, ChunkSize) == cz) { return material(chunk, x, y, z); }
        auto *other = neighbor(x, z);
        return other ? material(*other, x, y, z) : Block::Air;
    }
    std::optional<int> distanceOf(Block block) {
        if (block < Block::Count) { return std::nullopt; }
        const auto &properties = catalog_.material(block).properties;
        const auto found = properties.constFind("distance");
        if (found == properties.cend()) { return std::nullopt; }
        return found->toInt();
    }
    Block withDistance(Block block, std::optional<int> distance) {
        auto material = catalog_.material(block);
        if (distance) { material.properties.insert("distance", QString::number(*distance)); }
        else { material.properties.remove("distance"); }
        return catalog_.add(material);
    }
    int leafDistanceTo(Chunk &chunk, int cx, int cz, int x, int y, int z) {
        if (y < minHeight_ || y >= maxHeight_) { return 7; }
        const auto block = materialAt(chunk, cx, cz, x, y, z);
        const auto &t = traits(block);
        if (t.sustains) { return 1; }
        if (t.leaf) { if (const auto distance = distanceOf(block)) { return *distance + 1; } }
        return 7;
    }
    int calculateDistance(Chunk &chunk, int cx, int cz, int x, int y, int z) {
        int distance = leafDistanceTo(chunk, cx, cz, x, y, z + 1);
        if (distance == 1) { return distance; }
        distance = std::min(distance, leafDistanceTo(chunk, cx, cz, x - 1, y, z));
        if (distance == 1) { return distance; }
        distance = std::min(distance, leafDistanceTo(chunk, cx, cz, x, y - 1, z));
        if (distance == 1) { return distance; }
        distance = std::min(distance, leafDistanceTo(chunk, cx, cz, x + 1, y, z));
        if (distance == 1) { return distance; }
        distance = std::min(distance, leafDistanceTo(chunk, cx, cz, x, y + 1, z));
        if (distance == 1) { return distance; }
        return std::min(distance, leafDistanceTo(chunk, cx, cz, x, y, z - 1));
    }
    int calculateSky(Chunk &chunk, int cx, int cz, int x, int y, int z, Block block) {
        int level = skyAt(chunk, cx, cz, x, y + 1, z);
        if (level == 15 && waterOpacity_ == 1 && traits(block).waterNamed &&
            (y >= maxHeight_ - 1 || traits(materialAt(chunk, cx, cz, x, y + 1, z)).empty)) { return 15; }
        int highest = level;
        for (const auto &[dx, dy, dz] : {std::array{-1, 0, 0}, std::array{1, 0, 0}, std::array{0, 0, -1}, std::array{0, 0, 1}, std::array{0, -1, 0}}) {
            if (highest >= 15) { break; }
            highest = std::max(highest, skyAt(chunk, cx, cz, x + dx, y + dy, z + dz));
        }
        return std::max(highest - std::max(opacityOf(block), 1), 0);
    }
    int calculateBlockLight(Chunk &chunk, int cx, int cz, int x, int y, int z) {
        const auto block = material(chunk, x, y, z);
        int highest = blockAt(chunk, cx, cz, x, y + 1, z);
        for (const auto &[dx, dy, dz] : {std::array{-1, 0, 0}, std::array{1, 0, 0}, std::array{0, 0, -1}, std::array{0, 0, 1}, std::array{0, -1, 0}}) {
            if (highest >= 15) { break; }
            highest = std::max(highest, blockAt(chunk, cx, cz, x + dx, y + dy, z + dz));
        }
        return std::max(highest - std::max(opacityOf(block), 1), 0);
    }
    int maxHeightFor(int cx, int cz) const { return maxHeights_[std::size_t((cz - cz1_) * (cx2_ - cx1_ + 1) + cx - cx1_)]; }

    void firstPass() {
        for (int cx = cx1_; cx <= cx2_; ++cx) {
            for (int cz = cz1_; cz <= cz2_; ++cz) {
                auto *chunk = world_.loadChunk(cx, cz);
                if (!chunk) { continue; }
                const int maxY = std::clamp(highestNonAir(*chunk), minHeight_ - 1, dy2_);
                for (int xi = 0; xi < 16; ++xi) {
                    for (int zi = 0; zi < 16; ++zi) {
                        const int x = cx * 16 + xi, z = cz * 16 + zi;
                        int above = maxY >= maxHeight_ - 1 ? 15 : [&] {
                            const auto *at = neighbor(x, z);
                            return at ? int(Access::sky(*at, x, maxY + 1, z)) : 0;
                        }();
                        for (int y = maxY; y >= dy1_; --y) {
                            Block block = material(*chunk, x, y, z);
                            if (leaves_ && traits(block).leaf && distanceOf(block) && holds(*chunk, y)) {
                                block = withDistance(block, std::nullopt);
                                setMaterial(*chunk, x, y, z, block);
                            }
                            if (light_) {
                                const auto &t = traits(block);
                                int sky = 0;
                                if (t.opacity != 15) {
                                    const int transparency = opacityOf(block);
                                    sky = transparency == 0 && above == 15 ? 15 : std::max(above - std::max(transparency, 1), 0);
                                }
                                above = sky;
                                if (sky_ && sky != Access::sky(*chunk, x, y, z)) { Access::setSky(*chunk, x, y, z, quint8(sky)); }
                                if (block_ && t.light != Access::block(*chunk, x, y, z)) { Access::setBlock(*chunk, x, y, z, quint8(t.light)); }
                            }
                        }
                    }
                }
            }
        }
    }

    bool secondPass() {
        int lowest = std::numeric_limits<int>::max(), highest = std::numeric_limits<int>::min();
        bool changed = false;
        for (int cx = cx1_; cx <= cx2_; ++cx) {
            for (int cz = cz1_; cz <= cz2_; ++cz) {
                auto *chunk = world_.loadChunk(cx, cz);
                if (!chunk) { continue; }
                const int maxY = std::min(dy2_ - 1, maxHeightFor(cx, cz));
                for (int xi = 0; xi < 16; ++xi) {
                    for (int zi = 0; zi < 16; ++zi) {
                        const int x = cx * 16 + xi, z = cz * 16 + zi;
                        for (int y = maxY; y >= dy1_; --y) {
                            bool changedBlock = false;
                            Block block = material(*chunk, x, y, z);
                            const auto &t = traits(block);
                            if (leaves_ && t.leaf) {
                                const int current = distanceOf(block).value_or(8);
                                const int distance = std::min(current, calculateDistance(*chunk, cx, cz, x, y, z));
                                if (distance != current) {
                                    block = withDistance(block, distance);
                                    setMaterial(*chunk, x, y, z, block);
                                    changedBlock = true;
                                }
                            }
                            if (sky_) {
                                const int currentSky = Access::sky(*chunk, x, y, z);
                                const int newSky = t.opacity == 15 ? 0 : currentSky < 15 ? calculateSky(*chunk, cx, cz, x, y, z, block) : 15;
                                if (newSky != currentSky) { Access::setSky(*chunk, x, y, z, quint8(newSky)); changedBlock = true; }
                            }
                            if (block_) {
                                const int currentBlock = Access::block(*chunk, x, y, z);
                                const int newBlock = t.opacity == 15 ? (t.light > 0 ? currentBlock : 0)
                                                                     : std::max(currentBlock, calculateBlockLight(*chunk, cx, cz, x, y, z));
                                if (newBlock != currentBlock) { Access::setBlock(*chunk, x, y, z, quint8(newBlock)); changedBlock = true; }
                            }
                            if (changedBlock) {
                                changed = true;
                                lowest = std::min(lowest, y - 1);
                                highest = std::max(highest, y + 1);
                            }
                        }
                    }
                }
            }
        }
        if (changed) {
            dy1_ = std::max(lowest, minHeight_);
            dy2_ = std::min(highest + 1, maxHeight_);
        }
        return changed;
    }

    void finalise(int y1, int y2) {
        if (!(removeFloating_ || sky_)) { return; }
        for (int cx = cx1_; cx <= cx2_; ++cx) {
            for (int cz = cz1_; cz <= cz2_; ++cz) {
                auto *chunk = world_.editChunk(cx, cz);
                if (!chunk) { continue; }
                const int maxY = std::min(y2 - 1, maxHeightFor(cx, cz));
                for (int xi = 0; xi < 16; ++xi) {
                    for (int zi = 0; zi < 16; ++zi) {
                        const int x = cx * 16 + xi, z = cz * 16 + zi;
                        for (int y = maxY; y >= y1; --y) {
                            const auto block = material(*chunk, x, y, z);
                            if (removeFloating_ && floating(block)) {
                                setMaterial(*chunk, x, y, z, Block::Air);
                                if (sky_) {
                                    const int current = Access::sky(*chunk, x, y, z);
                                    const int updated = current < 15 ? surrounding(*chunk, cx, cz, x, y, z, true) : 15;
                                    // Java's attempt to carry full daylight further down rewrites this same block.
                                    if (updated != current) { Access::setSky(*chunk, x, y, z, quint8(updated)); }
                                }
                                if (block_) {
                                    const int current = Access::block(*chunk, x, y, z);
                                    const int updated = surrounding(*chunk, cx, cz, x, y, z, false);
                                    if (updated != current) { Access::setBlock(*chunk, x, y, z, quint8(updated)); }
                                }
                            } else if (sky_ && traits(block).receives) {
                                const int above = y < maxHeight_ - 1 ? Access::sky(*chunk, x, y + 1, z) : 15;
                                Access::setSky(*chunk, x, y, z, quint8(above == 15 ? 15 : std::max(above - 1, 0)));
                            }
                        }
                    }
                }
            }
        }
    }

    // A leaf block no log sustains (distance 7) that is not persistent.
    bool floating(Block block) {
        if (block < Block::Count) { return false; }
        const auto &material = catalog_.material(block);
        bool valid = false;
        const int distance = material.properties.value("distance").toInt(&valid);
        return valid && distance > 6 && material.id.endsWith(u"_leaves") && material.properties.value("persistent") != u"true";
    }

    // calculateSkyLightLevel and calculateBlockLightLevel for a block that has just become air.
    int surrounding(Chunk &chunk, int cx, int cz, int x, int y, int z, bool sky) {
        const auto level = [&](int nx, int ny, int nz) { return sky ? skyAt(chunk, cx, cz, nx, ny, nz) : blockAt(chunk, cx, cz, nx, ny, nz); };
        int highest = level(x, y + 1, z);
        const std::array<std::array<int, 3>, 5> steps{{{-1, 0, 0}, {1, 0, 0}, {0, 0, -1}, {0, 0, 1}, {0, -1, 0}}};
        for (const auto &[dx, dy, dz] : steps) {
            if (highest >= 15) { break; }
            highest = std::max(highest, level(x + dx, y + dy, z + dz));
        }
        return std::max(highest - 1, 0);
    }

    Access world_;
    BlockCatalog &catalog_;
    const int minHeight_, maxHeight_;
    const bool light_, sky_, block_, leaves_, removeFloating_;
    const int waterOpacity_;
    int dx1_ = 0, dx2_ = 0, dy1_ = 0, dy2_ = 0, dz1_ = 0, dz2_ = 0;
    int cx1_ = 0, cz1_ = 0, cx2_ = 0, cz2_ = 0;
    std::vector<int> maxHeights_;
    // A deque keeps the references traits() hands out valid while it grows.
    std::deque<Traits> traits_;
};

// Chunk access for BlockPropertiesCalculator over the export cache of a fixup.
struct FixupChunkAccess {
    using Chunk = RenderedChunk;
    FixupWorld *world;
    Chunk *loadChunk(int x, int z) { return world->loadChunk(x, z); }
    Chunk *editChunk(int x, int z) { return world->editChunk(x, z); }
    static int chunkX(const Chunk &) { return 0; }
    static int chunkZ(const Chunk &) { return 0; }
    static bool holds(const Chunk &chunk, int y) {
        const int section = floorDiv(y, ChunkSize) - chunk.firstSection;
        return section >= 0 && section < int(chunk.blocks.size());
    }
    static Block &at(Chunk &chunk, int x, int y, int z) {
        return chunk.blocks[std::size_t(floorDiv(y, ChunkSize) - chunk.firstSection)][(y & 15) * ChunkColumns + (z & 15) * ChunkSize + (x & 15)];
    }
    static Block get(Chunk &chunk, int x, int y, int z) { return at(chunk, x, y, z); }
    static void set(Chunk &chunk, int x, int y, int z, Block block) { at(chunk, x, y, z) = block; }
    template <typename IsAir> static int highestNonAir(const Chunk &chunk, IsAir air) {
        for (int section = int(chunk.blocks.size()) - 1; section >= 0; --section) {
            const auto &states = chunk.blocks[std::size_t(section)];
            for (int i = int(states.size()) - 1; i >= 0; --i) {
                if (!air(states[std::size_t(i)])) { return (chunk.firstSection + section) * ChunkSize + i / ChunkColumns; }
            }
        }
        return std::numeric_limits<int>::min();
    }
    static quint8 sky(const Chunk &chunk, int x, int y, int z) { return FixupLight::sky(chunk, x, y, z); }
    static quint8 block(const Chunk &chunk, int x, int y, int z) { return FixupLight::block(chunk, x, y, z); }
    static void setSky(Chunk &chunk, int x, int y, int z, quint8 value) { FixupLight::setSky(chunk, x, y, z, value); }
    static void setBlock(Chunk &chunk, int x, int y, int z, quint8 value) { FixupLight::setBlock(chunk, x, y, z, value); }
};
using FixupBlockProperties = BlockPropertiesCalculator<FixupChunkAccess>;

template <typename FluidWorld> void markFluidUpdates(FluidWorld &world, int x1, int x2, int y1, int y2, int minZ, int maxZ, JavaRandom &random,
                                                  bool flowWater = true, bool flowLava = true) {
    const int worldMin = world.minHeight(), worldMax = world.maxHeight() - 1;
    const auto anyWater = [](const ObjectBlock &block) { return block.containsWater || block.named(u"minecraft:water"); };
    for (int x = x1; x <= x2; ++x) {
        for (int y = y1; y <= y2; ++y) {
            ObjectBlock below = minZ + 1 <= worldMin ? describeBlock(resolveTerrainMaterial("minecraft:air", {})) : world.blockAt(x, y, minZ);
            ObjectBlock above = world.blockAt(x, y, minZ + 1);
            const int top = std::min(world.highestNonAirBlock(x, y), maxZ);
            for (int z = minZ + 1; z <= top; ++z) {
                const ObjectBlock material = above;
                above = z < worldMax ? world.blockAt(x, y, z + 1) : describeBlock(resolveTerrainMaterial("minecraft:air", {}));
                const auto contained = [&](auto matches) {
                    if (matches(below)) { return true; }
                    if (!below.solid()) { return false; }
                    const auto north = world.blockAt(x, y - 1, z), east = world.blockAt(x + 1, y, z);
                    const auto south = world.blockAt(x, y + 1, z), west = world.blockAt(x - 1, y, z);
                    return (matches(north) || north.solid()) && (matches(east) || east.solid()) && (matches(south) || south.solid()) &&
                           (matches(west) || west.solid());
                };
                if (flowWater && anyWater(material) &&
                    !(anyWater(below) || (!(!below.containsWater && !below.solid()) && contained(anyWater)))) {
                    world.markForUpdate(x, y, z, false, random);
                } else if (flowLava && material.named(u"minecraft:lava") &&
                           !contained([](const ObjectBlock &block) { return block.named(u"minecraft:lava"); })) {
                    world.markForUpdate(x, y, z, true, random);
                }
                below = material;
            }
        }
    }
}

bool plantLayerOrder(const PlantLayer &a, const QString &aId, const PlantLayer &b, const QString &bId) {
    if (a.exportIndex || b.exportIndex) {
        if (a.exportIndex && b.exportIndex) { return *a.exportIndex < *b.exportIndex; }
        return a.exportIndex.has_value();
    }
    if (!a.palette.isNull() && !b.palette.isNull() && a.palette != b.palette) { return a.palette < b.palette; }
    if (a.palette.isNull() != b.palette.isNull()) { return !a.palette.isNull(); }
    return a.name < b.name || (a.name == b.name && aId < bId);
}

bool solidForFluids(Block block) {
    return block != Block::Air && block != Block::Water && block != Block::Lava && !snowThickness(block) && block != Block::SnowBlock &&
           block != Block::OakLeaves && block != Block::BrownMushroom && !isLichen(block);
}

bool decoratesCaves(const CaveLayerSettings &settings, Edition edition) {
    return settings.mushrooms.has_value() || (edition <= Edition::Java117 && (settings.lichen || settings.dripstone || settings.lush));
}

struct DripstoneBlocks {
    Block base;
    enum class Thickness { Tip, Frustum, Middle, Base };
    std::array<Block, 16> pointed;

    explicit DripstoneBlocks(BlockCatalog &catalog) : base(catalog.add({"minecraft:dripstone_block"})) {
        const QStringList thickness{"tip", "frustum", "middle", "base"};
        for (int down = 0; down < 2; ++down) {
            for (int wet = 0; wet < 2; ++wet) {
                for (int type = 0; type < thickness.size(); ++type) {
                    pointed[down * 8 + wet * 4 + type] = catalog.add({"minecraft:pointed_dripstone",
                        {{"thickness", thickness[type]}, {"vertical_direction", down ? "down" : "up"},
                         {"waterlogged", wet ? "true" : "false"}}});
                }
            }
        }
    }

    Block spike(int direction, Thickness thickness, bool wet) const {
        return pointed[(direction < 0 ? 8 : 0) + (wet ? 4 : 0) + int(thickness)];
    }
};

struct LushCaveBlocks {
    Block moss, grass, azalea, carpet, blossom;
    std::array<Block, 2> tallGrass;
    // The final index distinguishes dry material from its waterlogged or berry-bearing variant.
    std::array<std::array<std::array<Block, 2>, 2>, 4> smallDripleaf, bigDripleaf;
    std::array<std::array<Block, 2>, 2> vines;

    explicit LushCaveBlocks(BlockCatalog &catalog)
        : moss(catalog.add({"minecraft:moss_block"})), grass(catalog.add({"minecraft:grass"})),
          azalea(catalog.add({"minecraft:flowering_azalea"})), carpet(catalog.add({"minecraft:moss_carpet"})),
          blossom(catalog.add({"minecraft:spore_blossom"})) {
        const QStringList directions{"north", "east", "south", "west"};
        for (int upper = 0; upper < 2; ++upper) {
            const QString half = upper ? "upper" : "lower";
            tallGrass[upper] = catalog.add({"minecraft:tall_grass", {{"half", half}}});
            for (int wet = 0; wet < 2; ++wet) {
                const QString flag = wet ? "true" : "false";
                vines[upper][wet] = catalog.add({upper ? "minecraft:cave_vines" : "minecraft:cave_vines_plant", {{"berries", flag}}});
                for (int direction = 0; direction < directions.size(); ++direction) {
                    const auto &facing = directions[direction];
                    smallDripleaf[direction][upper][wet] = catalog.add({"minecraft:small_dripleaf",
                        {{"facing", facing}, {"half", half}, {"waterlogged", flag}}});
                    bigDripleaf[direction][upper][wet] = catalog.add({upper ? "minecraft:big_dripleaf" : "minecraft:big_dripleaf_stem",
                        {{"facing", facing}, {"waterlogged", flag}}});
                }
            }
        }
    }
};

bool isPointedDripstone(Block block, const BlockCatalog &catalog) {
    return block >= Block::Count && catalog.material(block).id == u"minecraft:pointed_dripstone";
}

bool supportsDripstone(Block block, const BlockCatalog &catalog) {
    static const QStringList supports{"bedrock", "stone", "granite", "andesite", "diorite", "calcite", "basalt", "deepslate",
        "coal_ore", "iron_ore", "gold_ore", "redstone_ore", "diamond_ore", "lapis_ore", "emerald_ore", "nether_quartz_ore", "copper_ore",
        "deepslate_coal_ore", "deepslate_iron_ore", "deepslate_gold_ore", "deepslate_redstone_ore", "deepslate_diamond_ore",
        "deepslate_lapis_ore", "deepslate_emerald_ore", "deepslate_copper_ore"};
    const auto name = block < Block::Count ? id(blocks[int(block)]) : catalog.material(block).id;
    return name.startsWith("minecraft:") && supports.contains(name.sliced(10));
}

bool isWaterBlock(Block block, const BlockCatalog &catalog) {
    return block == Block::Water || (block >= Block::Count && catalog.material(block).id == u"minecraft:water");
}

struct CaveDecoration {
    const World &world;
    const SurfacePattern &surface;
    const CaveLayerSettings &settings;
    const DripstoneBlocks *dripstone;
    const LushCaveBlocks *lush;
    JavaRandom &plantVariants;
    Edition edition;
    int minimumY, maximumY;
    PerlinNoise dripstoneNoise, lushNoise;

    CaveDecoration(const World &world, const SurfacePattern &surface, const CaveLayerSettings &settings, Edition edition,
                   int minimumY, int maximumY, const DripstoneBlocks *dripstone, const LushCaveBlocks *lush, JavaRandom &plantVariants)
        : world(world), surface(surface), settings(settings), dripstone(settings.dripstone ? dripstone : nullptr),
          lush(settings.lush ? lush : nullptr), plantVariants(plantVariants), edition(edition), minimumY(minimumY), maximumY(maximumY),
          dripstoneNoise(qint64(quint64(world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed) + 2)),
          lushNoise(qint64(quint64(world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed) + 1)) {}

    bool isDripstonePatch(int x, int z, int y) const {
        return dripstone && isPatch(*settings.dripstone, dripstoneNoise, x, z, y, 675);
    }

    bool isLushPatch(int x, int z, int y) const {
        return lush && isPatch(*settings.lush, lushNoise, x, z, y, 600);
    }

    static bool isPatch(const CaveLayerSettings::Patch &patch, const PerlinNoise &noise, int x, int z, int y, double threshold) {
        if (!patch.elevations.contains(y)) { return false; }
        const auto &config = patch.noise;
        constexpr double largeBlobs = 65.537f;
        const double scale = config.scale / 5.f;
        const int octaves = config.roughness + 1;
        double sample = 0;
        for (int octave = 0; octave < octaves; ++octave) {
            const int frequency = 1 << octave;
            sample += noise.sample(x / largeBlobs / scale * frequency, z / largeBlobs / scale * frequency,
                                   (y * 2.0) / largeBlobs / scale * frequency);
        }
        return (sample / octaves + 0.5) * (config.range * 2) >= threshold;
    }

    int firstDecoratedY() const { return minimumY + int(!surface.bottomless()); }
};

void setCaveBiome(RenderCache &chunks, QPoint point, int y, const CaveDecoration &decoration, Biome biome) {
    if (!decoration.world.contains(point)) { return; }
    const int height = int(std::floor(decoration.world.at(point).height + 0.5));
    const int maximum = ((height - decoration.surface.depth(decoration.world, point, height, false)) & ~3) - 1;
    if (y > maximum) { return; }
    auto &chunk = chunks.at({floorDiv(point.x(), ChunkSize), floorDiv(point.y(), ChunkSize)});
    const int section = floorDiv(y, ChunkSize) - chunk.firstSection;
    const int index = ((y & 15) / 4) * 16 + ((point.y() & 15) / 4) * 4 + (point.x() & 15) / 4;
    setSectionBiome(chunk, section, index, biome);
}

void renderDripstone(RenderCache &chunks, QPoint point, int y, int direction, int length, const CaveDecoration &decoration, JavaRandom &random) {
    const auto &catalog = decoration.surface.catalog();
    const auto &blocks = *decoration.dripstone;
    const int x = point.x(), z = point.y();
    const int base = y - direction;
    if (base >= decoration.firstDecoratedY() && base <= decoration.maximumY) {
        if (auto *block = blockForEditing(chunks, x, z, base)) { *block = blocks.base; }
    }
    // Both branches iterate neighboring levels in ascending Y order before growing the spike.
    const int first = std::min(y, y - 2 * direction), last = std::max(y, y - 2 * direction);
    for (int height = first; height <= last; ++height) {
        if (height < decoration.firstDecoratedY() || height > decoration.maximumY) { continue; }
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dz = -1; dz <= 1; ++dz) {
                if ((dx == 0 && dz == 0 && height == base) || random.nextInt(3) == 0) { continue; }
                auto *block = blockForEditing(chunks, x + dx, z + dz, height);
                if (!block || *block == blocks.base) { continue; }
                const auto &info = catalog.info(*block);
                if (info.opacity == 15 && !info.veryInsubstantial && info.natural) { *block = blocks.base; }
            }
        }
    }
    const int scanLength = direction > 0 ? std::max(length, 3) : length;
    for (int offset = 0; offset < scanLength; ++offset) {
        const auto block = blockAt(chunks, x, z, y + offset * direction);
        if (!catalog.info(block).insubstantial && !catalog.empty(block) &&
            (direction < 0 || !isWaterBlock(block, catalog))) {
            length = offset;
            break;
        }
    }
    using T = DripstoneBlocks::Thickness;
    for (int offset = 0; offset < length; ++offset) {
        const auto thickness = offset == length - 1 ? T::Tip : offset == length - 2 ? T::Frustum : offset == 0 ? T::Base : T::Middle;
        if (auto *block = blockForEditing(chunks, x, z, y + offset * direction)) {
            *block = blocks.spike(direction, thickness, isWaterBlock(*block, catalog));
        }
    }
}

template <class Plant>
void placeCavePlant(RenderCache &chunks, QPoint point, int y, int height, int direction, const CaveDecoration &decoration, Plant plant) {
    if (direction > 0 && y + height - 1 > decoration.maximumY) { return; }
    const auto &catalog = decoration.surface.catalog();
    const int terrain = decoration.world.contains(point) ? int(std::floor(decoration.world.at(point).height + 0.5))
                                                        : std::numeric_limits<int>::min();
    for (int i = 0; i < height; ++i) {
        const int level = y + i * direction;
        auto *existing = blockForEditing(chunks, point.x(), point.y(), level);
        const bool wet = existing && catalog.containsWater(*existing);
        const auto material = plant(i, wet);
        if (!existing || (direction > 0 && level < decoration.firstDecoratedY())) { continue; }
        if ((direction < 0 || level > terrain) && !catalog.info(*existing).veryInsubstantial) { continue; }
        if (!catalog.info(material).veryInsubstantial || !wet || catalog.containsWater(material) || catalog.empty(material)) {
            *existing = material;
        }
    }
}

void coverCaveBlock(RenderCache &chunks, QPoint point, int y, Block material) {
    if (auto *block = blockForEditing(chunks, point.x(), point.y(), y)) { *block = material; }
}

void growLushFloor(RenderCache &chunks, QPoint point, int y, bool wet, int space, const CaveDecoration &decoration, JavaRandom &random) {
    const auto &plants = *decoration.lush;
    if (y > decoration.firstDecoratedY()) { coverCaveBlock(chunks, point, y - 1, plants.moss); }
    if (wet) {
        const int choice = random.nextInt(10);
        if (choice < 2 && space > 1) {
            const int facing = decoration.plantVariants.nextInt(4);
            placeCavePlant(chunks, point, y, 2, 1, decoration, [&](int level, bool water) { return plants.smallDripleaf[facing][level][water]; });
        } else if (choice >= 2 && choice < 4 && space > 2) {
            const int height = random.nextInt(std::min(5, space - 2)) + 3;
            const int facing = decoration.plantVariants.nextInt(4);
            placeCavePlant(chunks, point, y, height, 1, decoration,
                [&](int level, bool water) { return plants.bigDripleaf[facing][level == height - 1][water]; });
        }
        return;
    }
    const int choice = random.nextInt(20);
    const auto single = [&](Block material) {
        placeCavePlant(chunks, point, y, 1, 1, decoration, [material](int, bool) { return material; });
    };
    if (choice < 3) { single(plants.grass); }
    else if (choice < 6 && space > 1) {
        placeCavePlant(chunks, point, y, 2, 1, decoration, [&](int level, bool) { return plants.tallGrass[level]; });
    } else if (choice == 6) { single(plants.azalea); }
    else if (choice >= 7 && choice <= 9) { single(plants.carpet); }
}

void growLushRoof(RenderCache &chunks, QPoint point, int y, bool wet, int drySpace, const CaveDecoration &decoration, JavaRandom &random) {
    const auto &plants = *decoration.lush;
    if (y < decoration.maximumY) { coverCaveBlock(chunks, point, y + 1, plants.moss); }
    if (wet) { return; }
    const int choice = random.nextInt(50);
    if (choice < 5) {
        const int height = random.nextInt(std::min(5, drySpace)) + 1;
        placeCavePlant(chunks, point, y, height, -1, decoration, [&](int level, bool) {
            const bool berries = decoration.plantVariants.nextInt(4) == 0;
            return plants.vines[level == height - 1][berries];
        });
    } else if (choice == 5) {
        placeCavePlant(chunks, point, y, 1, 1, decoration, [&](int, bool) { return plants.blossom; });
    }
}

void decorateCaveBlock(RenderCache &chunks, int x, int z, int y, const CaveDecoration &decoration, JavaRandom &random) {
    if (y < decoration.firstDecoratedY() || y > decoration.maximumY) { return; }
    auto *block = blockForEditing(chunks, x, z, y);
    if (!block) { return; }
    const QPoint point(x, z);
    const bool dripstone = decoration.isDripstonePatch(x, z, y), lush = decoration.isLushPatch(x, z, y);
    if (dripstone || lush) { setCaveBiome(chunks, point, y, decoration, lush ? Biome::LushCaves : Biome::DripstoneCaves); }

    const auto &catalog = decoration.surface.catalog();
    const bool wet = isWaterBlock(*block, catalog);
    if (!catalog.empty(*block) && !wet) { return; }
    const auto &settings = decoration.settings;
    const bool lichen = decoration.edition <= Edition::Java117 && settings.lichen && settings.lichen->contains(y);
    const auto setLichen = [&](Block face) {
        *block = Block(int(face) + (wet ? int(Block::WetLichenDown) - int(Block::LichenDown) : 0));
    };
    const auto supportsDecoration = [&](Block material) {
        return !catalog.info(material).veryInsubstantial && !isPointedDripstone(material, catalog);
    };
    if (y > decoration.minimumY && supportsDecoration(blockAt(chunks, x, z, y - 1))) {
        if (settings.mushrooms && settings.mushrooms->contains(y) && random.nextInt(250) == 0 && !wet) {
            *block = Block::BrownMushroom;
            return;
        }
        if (lichen && random.nextInt(250) == 0) { setLichen(Block::LichenDown); return; }
        if (dripstone || lush) {
            int depth = wet ? 0 : 1, space = 1;
            for (int dy = 1; dy < 7 && y + dy <= decoration.maximumY; ++dy) {
                const auto neighbor = blockAt(chunks, x, z, y + dy);
                if (isWaterBlock(neighbor, catalog)) { ++depth; }
                else if (!catalog.empty(neighbor)) { break; }
                ++space;
            }
            if (dripstone && depth <= 2 && random.nextInt(4) == 0 && decoration.world.contains(point)) {
                const int surface = int(std::floor(decoration.world.at(point).height + 0.5));
                for (int height = y + 1; height <= surface; ++height) {
                    const auto candidate = blockAt(chunks, x, z, height);
                    if (supportsDripstone(candidate, catalog) || isPointedDripstone(candidate, catalog)) {
                        renderDripstone(chunks, point, y, 1, random.nextInt(std::min(5, space)) + 1, decoration, random);
                        return;
                    }
                    if (!catalog.info(candidate).veryInsubstantial) { break; }
                }
            }
            if (lush) { growLushFloor(chunks, point, y, wet, space, decoration, random); }
        }
    }
    if (y < decoration.maximumY) {
        const auto roof = blockAt(chunks, x, z, y + 1);
        if (supportsDecoration(roof)) {
            if (lichen && random.nextInt(250) == 0) { setLichen(Block::LichenUp); return; }
            const bool growDripstone = dripstone && supportsDripstone(roof, catalog) && random.nextInt(4) == 0;
            if (growDripstone || lush) {
                int space = 1, drySpace = wet ? 0 : 1;
                for (int dy = 1; dy < 7 && y - dy >= decoration.minimumY; ++dy) {
                    const auto neighbor = blockAt(chunks, x, z, y - dy);
                    if (!catalog.empty(neighbor) && !isWaterBlock(neighbor, catalog)) { break; }
                    if (drySpace && catalog.empty(neighbor)) { ++drySpace; }
                    ++space;
                }
                if (growDripstone) {
                    renderDripstone(chunks, point, y, -1, random.nextInt(std::min(5, space)) + 1, decoration, random);
                }
                if (lush) { growLushRoof(chunks, point, y, wet, drySpace, decoration, random); }
            }
        }
    }
    if (!lichen && !lush) { return; }
    constexpr std::array offsets{QPoint(0, -1), QPoint(0, 1), QPoint(1, 0), QPoint(-1, 0)};
    constexpr std::array faces{Block::LichenNorth, Block::LichenSouth, Block::LichenEast, Block::LichenWest};
    std::array<int, 4> walls;
    int count = 0;
    for (std::size_t index = 0; index < offsets.size(); ++index) {
        const auto wall = point + offsets[index];
        if (supportsDecoration(blockAt(chunks, wall.x(), wall.y(), y))) { walls[count++] = int(index); }
    }
    if (lichen && count && random.nextInt(250) == 0) { setLichen(faces[walls[random.nextInt(count)]]); }
    if (lush) {
        for (int i = 0; i < count; ++i) { coverCaveBlock(chunks, point + offsets[walls[i]], y, decoration.lush->moss); }
    }
}

void decorateCaveLayer(RenderCache &chunks, const World &world, const SurfacePattern &pattern, QRect area, Layer layer,
                       const CaveLayerSettings &settings, Edition edition, int firstY, int lastY, const DripstoneBlocks *dripstone,
                       const LushCaveBlocks *lush, JavaRandom &plantVariants) {
    const CaveDecoration decoration(world, pattern, settings, edition, firstY, lastY, dripstone, lush, plantVariants);
    const QRect span = area.intersected(world.bounds);
    if (span.isEmpty()) { return; }
    JavaRandom random(qint64(quint64(world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed) + 38));
    const bool fallThrough = settings.minimumY == firstY && pattern.bottomless();
    const int bottom = fallThrough ? firstY : std::max(firstY + 1, settings.minimumY);
    for (int tileX = span.left() >> 7; tileX <= span.right() >> 7; ++tileX) {
        for (int tileZ = span.top() >> 7; tileZ <= span.bottom() >> 7; ++tileZ) {
            const auto tile = QRect(tileX * TileSize, tileZ * TileSize, TileSize, TileSize).intersected(span);
            for (int chunkX = tile.left() >> 4; chunkX <= tile.right() >> 4; ++chunkX) {
                for (int chunkZ = tile.top() >> 4; chunkZ <= tile.bottom() >> 4; ++chunkZ) {
                    if (!chunks.contains({chunkX, chunkZ}) || chunks.at({chunkX, chunkZ}).blocks.empty()) { continue; }
                    const auto chunk = QRect(chunkX * ChunkSize, chunkZ * ChunkSize, ChunkSize, ChunkSize).intersected(tile);
                    for (int x = chunk.left(); x <= chunk.right(); ++x) {
                        for (int z = chunk.top(); z <= chunk.bottom(); ++z) {
                            const QPoint point(x, z);
                            const auto &cell = world.at(point);
                            const int intensity = caveIntensity(layer, cell, settings);
                            if (!cell.present || hasLayer(cell, Layer::Void) || intensity == 0) { continue; }
                            const int ground = std::min({int(std::floor(cell.height + 0.5)), settings.maximumY, lastY});
                            const int cover = std::max(pattern.depth(world, point, ground, false), 3);
                            for (int y = ground; y >= bottom; --y) {
                                const auto bias = caveBias(settings, y, ground, cover, intensity, firstY, fallThrough);
                                if (pattern.excavates(layer, point, y, bias)) {
                                    decorateCaveBlock(chunks, x, z, y, decoration, random);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

void validateCavePlants(RenderCache &chunks, QRect area, const LushCaveBlocks &plants, const BlockCatalog &catalog) {
    static const QStringList grassSupport{"grass_block", "dirt", "coarse_dirt", "podzol", "farmland", "rooted_dirt", "moss_block", "mud"};
    static const QStringList mushroomSupport{"grass_block", "dirt", "podzol", "coarse_dirt", "mycelium", "stone", "granite", "diorite", "andesite"};
    const auto allowedGround = [&](Block block, const QStringList &names) {
        const auto ground = block < Block::Count ? id(blocks[int(block)]) : catalog.material(block).id;
        return !ground.startsWith("minecraft:") || names.contains(ground.sliced(10));
    };
    for (auto &[position, chunk] : chunks) {
        const QPoint origin(position.first * ChunkSize, position.second * ChunkSize);
        if (!area.contains(origin)) { continue; }
        const int minimum = chunk.firstSection * ChunkSize;
        const int maximum = minimum + int(chunk.blocks.size()) * ChunkSize;
        const auto block = [&](int column, int y) -> Block & {
            return chunk.blocks[(y - minimum) / ChunkSize][(y & 15) * ChunkColumns + column];
        };
        for (int column = 0; column < ChunkColumns; ++column) {
            Block below = Block::Air;
            for (int y = minimum; y < maximum; ++y) {
                auto &current = block(column, y);
                if (current == Block::BrownMushroom && !allowedGround(below, mushroomSupport)) {
                    current = Block::Air;
                } else if ((current == plants.grass || current == plants.tallGrass[0]) && !allowedGround(below, grassSupport)) {
                    current = Block::Air;
                } else if (current >= Block::Count) {
                    const auto &state = catalog.material(current);
                    if (state.id == u"minecraft:tall_grass" || state.id == u"minecraft:small_dripleaf") {
                        const bool upper = state.properties.value("half") == "upper";
                        const auto partner = upper ? below : y + 1 < maximum ? block(column, y + 1) : Block::Air;
                        if (partner < Block::Count || catalog.material(partner).id != state.id ||
                            catalog.material(partner).properties.value("half") != (upper ? "lower" : "upper")) {
                            current = catalog.containsWater(current) ? Block::Water : Block::Air;
                        }
                    }
                }
                below = current;
            }
        }
    }
}

// Material.canSupportSnow: blocks with a snowy property, solid opaque blocks apart from bottom slabs and stairs and a few
// named exceptions, snow blocks and leaves.
// FrostExporter.addFeatures: snow on top of the first block that can hold it, ice on water, over the columns x1..x2,
// y1..y2 (inclusive, WorldPainter coordinates) of an object world.
void frostColumns(ObjectWorld &target, const World &world, int x1, int x2, int y1, int y2, const FrostSettings &settings,
                  JavaRandom &random) {
    using Mode = FrostSettings::Mode;
    const int minHeight = target.minHeight(), maxZ = target.maxHeight() - 1;
    static const ObjectBlock air = describeBlock(TerrainMaterial{"minecraft:air", {}, 0, 0});
    static const auto grass = legacyTerrainMaterial(31, 1), fern = legacyTerrainMaterial(31, 2);
    const auto same = [](const TerrainMaterial &a, const TerrainMaterial &b) { return a.id == b.id && a.properties == b.properties; };
    const auto snowLayers = [](const ObjectBlock &block) { return block.material.properties.value("layers", "0").toInt(); };
    const auto canSupportSnow = [](const ObjectBlock &block) {
        static const QSet<QString> snowOn{"minecraft:snow_block", "minecraft:powder_snow"};
        static const QSet<QString> noSnowOn{"minecraft:end_portal_frame", "minecraft:packed_ice", "minecraft:grass_path",
                                            "minecraft:dirt_path", "minecraft:farmland", "minecraft:magma_block"};
        const auto &id = block.material.id;
        const bool bottomHalf = block.material.properties.value("type") == "bottom" && (id.endsWith("_slab") || id.endsWith("_stairs"));
        return block.material.properties.contains("snowy") || (block.solid() && block.opaque() && !bottomHalf && !noSnowOn.contains(id)) ||
               snowOn.contains(id) || block.info.leaf;
    };
    const auto sustainsLeaves = [](const ObjectBlock &block) {
        const auto &id = block.material.id;
        const auto name = QStringView(id).mid(id.indexOf(':') + 1);
        return name.endsWith(u"_log") || name.endsWith(u"_wood") || name == u"crimson_hyphae" || name == u"crimson_stem" ||
               name == u"warped_hyphae" || name == u"warped_stem";
    };
    const auto placeSnow = [&](int x, int y, int height, int layers) {
        const auto &existing = target.blockAt(x, y, height + 1);
        if (existing.named(u"minecraft:snow")) { layers = std::max(layers, snowLayers(existing)); }
        target.setBlock(x, y, height + 1, TerrainMaterial{"minecraft:snow", {{"layers", QString::number(layers)}}, 78, layers - 1});
    };
    for (int x = x1; x <= x2; ++x) {
        for (int y = y1; y <= y2; ++y) {
            const QPoint point(x, y);
            const bool inside = world.contains(point);
            if (!settings.everywhere && !(inside && hasLayer(world.at(point), Layer::Frost))) { continue; }
            const int highest = target.highestNonAirBlock(x, y);
            ObjectBlock previous = highest == maxZ ? target.blockAt(x, y, maxZ) : air;
            int leafBlocks = 0;
            for (int height = std::min(highest, maxZ - 1); height >= minHeight; --height) {
                const ObjectBlock material = target.blockAt(x, y, height);
                if ((material.named(u"minecraft:water") && snowLayers(material) == 0) || (material.containsWater && material.info.insubstantial)) {
                    target.setBlock(x, y, height, TerrainMaterial{"minecraft:ice", {}, 79, 0});
                    for (int above = height + 1; above <= highest; ++above) {
                        if (!target.blockAt(x, y, above).info.insubstantial) { break; }
                        target.setBlock(x, y, above, TerrainMaterial{"minecraft:air", {}, 0, 0});
                    }
                    break;
                }
                if (canSupportSnow(material)) {
                    if (material.info.leaf || sustainsLeaves(material)) {
                        if (previous.empty) { target.setBlock(x, y, height + 1, TerrainMaterial{"minecraft:snow", {{"layers", "1"}}, 78, 0}); }
                        if (++leafBlocks > 1 && !settings.underTrees) { break; }
                    } else {
                        const bool replaceable = previous.empty || same(previous.material, grass) || same(previous.material, fern) ||
                                                 (previous.named(u"minecraft:snow") && snowLayers(previous) == 1);
                        if (replaceable) {
                            const double surface = inside ? double(world.at(point).rawHeight()) / 256.0 + MinY : 0;
                            const int intHeight = inside ? int(std::floor(surface + 0.5)) : std::numeric_limits<int>::min();
                            if (settings.mode == Mode::SmoothEverywhere || height == intHeight) {
                                int layers = 1;
                                if (settings.mode == Mode::Random) { layers = random.nextInt(3) + 1; }
                                if (settings.mode == Mode::Smooth || settings.mode == Mode::SmoothEverywhere) {
                                    layers = int(std::floor((float(surface) + 0.5f - float(intHeight)) / 0.125f)) + 1;
                                    if (layers > 1 && !settings.everywhere) {
                                        int frost = 0;
                                        for (int dz = -1; dz <= 1; ++dz) {
                                            for (int dx = -1; dx <= 1; ++dx) {
                                                const auto neighbor = point + QPoint(dx, dz);
                                                frost += world.contains(neighbor) && hasLayer(world.at(neighbor), Layer::Frost);
                                            }
                                        }
                                        layers = std::max(std::min(layers, frost - 1), 1);
                                    }
                                }
                                placeSnow(x, y, height, layers);
                            } else {
                                placeSnow(x, y, height, 1);
                            }
                        }
                        break;
                    }
                } else {
                    previous = material;
                    continue;
                }
                previous = material;
            }
        }
    }
}

struct TunnelPoint {
    double x, z, y;

    double length() const { return std::sqrt(x * x + z * z + y * y); }
    void add(TunnelPoint point) { x += point.x; z += point.z; y += point.y; }
    void scale(double factor) { x *= factor; z *= factor; y *= factor; }
};

TunnelPoint tunnelDirection(JavaRandom &random) {
    double x, z;
    do {
        x = random.nextDouble() * 2 - 1;
        z = random.nextDouble() * 2 - 1;
    } while (x * x + z * z >= 1);
    const auto plane = std::sqrt(1 - x * x - z * z);
    return {2 * x * plane, 2 * z * plane, 1 - 2 * (x * x + z * z)};
}

template <class Visit> void visitTunnelBall(TunnelPoint point, float radius, Visit visit) {
    const int centerX = int(std::floor(point.x + 0.5)), centerZ = int(std::floor(point.z + 0.5)), centerY = int(std::floor(point.y + 0.5));
    const int limit = int(std::ceil(radius)) + 1;
    for (int dy = 0; dy <= limit; ++dy) {
        const int circle = int(std::lround(std::sqrt(double(limit * limit - dy * dy))));
        for (const int vertical : {dy, -dy}) {
            const auto consider = [&](int dx, int dz) {
                const int x = centerX + dx, z = centerZ + dz, y = centerY + vertical;
                const double a = point.x - x, b = point.z - z, c = point.y - y;
                const float distance = float(std::sqrt(a * a + b * b + c * c));
                if (distance <= radius) { visit(x, z, y, distance); }
            };
            int wide = circle, narrow = 0, error = 1 - wide;
            while (wide >= narrow) {
                const auto row = [&](int width, int offset) {
                    consider(0, -offset);
                    if (offset > 0) { consider(0, offset); }
                    for (int i = 1; i <= width; ++i) {
                        consider(-i, -offset);
                        consider(-i, offset);
                        consider(i, -offset);
                        consider(i, offset);
                    }
                };
                row(wide, narrow);
                if (wide > 0) { row(narrow, wide); }
                ++narrow;
                if (error < 0) { error += 2 * narrow + 1; }
                else { error += 2 * (narrow - --wide + 1); }
            }
            if (dy == 0) { break; }
        }
    }
}

using TunnelCuts = std::set<std::array<int, 3>>;

void excavateTunnel(RenderCache &chunks, const World &world, const SurfacePattern &pattern, QRect area, QRect exported,
                    const CaveLayerSettings &settings, int floor, TunnelPoint point, float radius, TunnelCuts *cuts,
                    const BlockCatalog &catalog, std::vector<quint8> &traits) {
    if (point.x + radius < exported.left() || point.x - radius > exported.right() + 1 ||
        point.z + radius < exported.top() || point.z - radius > exported.bottom() + 1) { return; }
    // Per block type, looked up once: Java's Material.solid, hard stone, thin soil, and air, water, lava or leaves.
    enum : quint8 { Known = 1, Solid = 2, Hard = 4, Soil = 8, Open = 16 };
    const auto traitsOf = [&](Block block) {
        const auto index = std::size_t(block);
        if (index >= traits.size()) { traits.resize(index + 1); }
        auto &entry = traits[index];
        if (!entry) {
            const auto name = block < Block::Count ? id(blocks[int(block)]) : catalog.material(block).id;
            const auto &info = catalog.info(block);
            static const QStringList thinSoil{"minecraft:grass_block", "minecraft:dirt", "minecraft:podzol", "minecraft:farmland",
                "minecraft:grass_path", "minecraft:dirt_path", "minecraft:sand", "minecraft:red_sand", "minecraft:gravel"};
            entry = Known | (info.veryInsubstantial ? 0 : Solid) |
                (name == "minecraft:granite" || name == "minecraft:diorite" || name == "minecraft:andesite" ? Hard : 0) |
                (thinSoil.contains(name) ? Soil : 0) |
                (name == "minecraft:air" || name == "minecraft:water" || name == "minecraft:lava" || info.leaf ? Open : 0);
        }
        return entry;
    };
    const auto solid = [&](Block block) { return (traitsOf(block) & Solid) != 0; };
    visitTunnelBall(point, radius, [&](int x, int z, int y, float distance) {
        const QPoint column(x, z);
        if (y < floor || !area.contains(column) || !world.contains(column)) { return; }
        const int terrain = int(std::floor(double(world.at(column).height) + 0.5));
        const int ceiling = terrain - (settings.surfaceBreaking ? 0 : pattern.depth(world, column, terrain, false));
        if (y > ceiling) { return; }
        auto *block = blockForEditing(chunks, x, z, y);
        if (!block) { return; }
        // With decorations on, WorldPainter remembers excavated blocks and skips them entirely the next time.
        if (cuts && cuts->contains({y, z, x})) { return; }
        // Near the edge of the sphere, granite, diorite and andesite are harder than stone and stay.
        if (radius - distance <= 1 && (traitsOf(*block) & Hard)) { return; }
        const auto cut = [&](Block &at, int xx, int zz, int yy) {
            at = yy > settings.waterLevel ? Block::Air : settings.floodWithLava ? Block::Lava : Block::Water;
            if (cuts) { cuts->insert({yy, zz, xx}); }
        };
        cut(*block, x, z, y);
        if (radius - distance > 2) { return; }
        const auto checkFloating = [&](int xx, int zz, int yy) {
            auto *candidate = blockForEditing(chunks, xx, zz, yy);
            if (!candidate) { return; }
            const auto kind = traitsOf(*candidate);
            const bool between = yy > floor && yy <= ceiling;
            if (kind & Soil) {
                if (between && !solid(blockAt(chunks, xx, zz, yy - 1)) && !solid(blockAt(chunks, xx, zz, yy + 1))) {
                    cut(*candidate, xx, zz, yy);
                }
            } else if (!(kind & Open)) {
                if (!solid(blockAt(chunks, xx - 1, zz, yy)) && !solid(blockAt(chunks, xx, zz - 1, yy)) &&
                    !solid(blockAt(chunks, xx + 1, zz, yy)) && !solid(blockAt(chunks, xx, zz + 1, yy)) &&
                    between && !solid(blockAt(chunks, xx, zz, yy - 1)) && !solid(blockAt(chunks, xx, zz, yy + 1))) {
                    cut(*candidate, xx, zz, yy);
                }
            }
        };
        checkFloating(x - 1, z, y);
        checkFloating(x, z - 1, y);
        checkFloating(x + 1, z, y);
        checkFloating(x, z + 1, y);
        if (y > 1) { checkFloating(x, z, y - 1); }
        if (y < ceiling) { checkFloating(x, z, y + 1); }
    });
}

void carveTunnels(RenderCache &chunks, const World &world, const SurfacePattern &pattern, QRect exported, int minimumY, int maximumY,
                  const CaveLayerSettings &settings, TunnelCuts *cuts, const BlockCatalog &catalog) {
    std::vector<quint8> traits;
    const auto area = exported.adjusted(-16, -16, 16, 16);
    const auto spawnArea = exported.adjusted(-132, -132, 132, 132).intersected(world.bounds);
    if (spawnArea.isEmpty()) { return; }
    const int floor = std::max(settings.minimumY, minimumY + int(!pattern.bottomless()));
    const int maxSpawnY = std::min(settings.maximumY, maximumY);
    const quint64 seed = quint64(world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed);
    for (int tx = spawnArea.left() >> 7; tx <= spawnArea.right() >> 7; ++tx) {
        for (int tz = spawnArea.top() >> 7; tz <= spawnArea.bottom() >> 7; ++tz) {
            const QRect tile = QRect(tx * 128, tz * 128, 128, 128).intersected(world.bounds);
            for (int x = tile.left(); x <= tile.right(); ++x) {
                for (int z = tile.top(); z <= tile.bottom(); ++z) {
                    if (!world.contains({x, z})) { continue; }
                    const auto &cell = world.at({x, z});
                    const int value = std::max(settings.minimumIntensity, cell.caveLevel);
                    if (value == 0) { continue; }
                    const int terrain = int(std::floor(double(cell.height) + 0.5));
                    const int ceiling = std::min(maxSpawnY, terrain - (settings.surfaceBreaking ? 0 : pattern.depth(world, {x, z}, terrain, false)));
                    JavaRandom select(qint64(seed + quint64(qint64(x) * 65537 + z)));
                    for (int y = floor; y <= ceiling; ++y) {
                        if (select.nextInt(131072) >= value) { continue; }
                        const int steps = std::clamp(int(std::floor((select.nextGaussian() + 2.0) * (128.0 / 3.0) + 0.5)), 0, 128);
                        JavaRandom directionRandom(select.nextLong());
                        TunnelPoint point{x + directionRandom.nextDouble() - 0.5, z + directionRandom.nextDouble() - 0.5,
                                          y + directionRandom.nextDouble() - 0.5};
                        auto direction = tunnelDirection(directionRandom);
                        directionRandom.nextLong(); // The reference draws a seed for each tunnel's wall variation.
                        float radius = 2.375f, radiusChange = 0;
                        for (float distance = 0; distance < steps;) {
                            const QPoint block(int(point.x), int(point.z));
                            if (settings.minimumIntensity == 0 && (!world.contains(block) || world.at(block).caveLevel == 0)) { break; }
                            excavateTunnel(chunks, world, pattern, area, exported, settings, floor, point, radius, cuts, catalog, traits);
                            distance += direction.length();
                            point.add(direction);
                            auto change = tunnelDirection(directionRandom);
                            change.scale(directionRandom.nextDouble() / 2);
                            direction.add(change);
                            direction.scale(1 / direction.length());
                            radius = std::clamp(radius + radiusChange, 1.5f, 3.25f);
                            radiusChange += directionRandom.nextDouble() * 2 * 0.2f - 0.2f;
                        }
                    }
                }
            }
        }
    }
}


// WorldPainter's NoiseHeightMap over NoiseSettings (range, roughness, scale), seeded with the dimension seed plus an offset.
class NoiseHeight {
public:
    NoiseHeight(const CustomTerrain::Variation &settings, qint64 seed, qint64 offset)
        : noise_(qint64(quint64(seed) + quint64(offset))), height_(settings.range * 2.0), scale_(double(settings.scale / 5.0f)),
          octaves_(settings.roughness + 1) {}
    double height() const { return height_; }
    double value(int x, int y) const {
        const double sx = x / double(65.537f) / scale_, sy = y / double(65.537f) / scale_;
        if (octaves_ == 1) { return (noise_.sample(sx, sy) + 0.5) * height_; }
        double sum = 0;
        for (int i = 0; i < octaves_; ++i) { sum += noise_.sample(sx * (1 << i), sy * (1 << i)); }
        return (sum / octaves_ + 0.5) * height_;
    }
    double value(int x, int y, int z) const {
        const double sx = x / double(65.537f) / scale_, sy = y / double(65.537f) / scale_, sz = z / double(65.537f) / scale_;
        if (octaves_ == 1) { return (noise_.sample(sx, sy, sz) + 0.5) * height_; }
        double sum = 0;
        for (int i = 0; i < octaves_; ++i) { sum += noise_.sample(sx * (1 << i), sy * (1 << i), sz * (1 << i)); }
        return (sum / octaves_ + 0.5) * height_;
    }
private:
    PerlinNoise noise_;
    double height_, scale_;
    int octaves_;
};

int javaRound(double value) { return int(qint64(std::floor(value + 0.5))); }
int clampInt(int minimum, int value, int maximum) { return value < minimum ? minimum : value > maximum ? maximum : value; }

// The tiles holding a bit layer and Dimension.getDistancesToEdge over them.
class TunnelDistances {
public:
    TunnelDistances(const World &world, const QBitArray &painted, float maximum) : world_(world), painted_(painted), maximum_(maximum) {
        const auto bounds = world.bounds;
        if (painted.isEmpty()) { return; }
        for (qsizetype i = 0; i < painted.size(); ++i) {
            if (!painted.testBit(i)) { continue; }
            const QPoint point(bounds.left() + int(i % bounds.width()), bounds.top() + int(i / bounds.width()));
            tiles_.insert({point.x() >> 7, point.y() >> 7});
        }
        if (tiles_.empty()) { return; }
        int x1 = std::numeric_limits<int>::max(), x2 = std::numeric_limits<int>::min(), y1 = x1, y2 = x2;
        for (const auto &[x, y] : tiles_) { x1 = std::min(x1, x); x2 = std::max(x2, x); y1 = std::min(y1, y); y2 = std::max(y2, y); }
        range_ = QRect(QPoint(x1, y1), QPoint(x2, y2));
        for (const auto &tile : tiles_) { cache_[tile].fill(maximum); }
        std::set<std::pair<int, int>> process = tiles_;
        for (const auto &[x, y] : tiles_) {
            for (const QPoint step : {QPoint(0, -1), QPoint(1, 0), QPoint(0, 1), QPoint(-1, 0)}) { process.insert({x + step.x(), y + step.y()}); }
        }
        const int r = int(std::ceil(maximum));
        std::vector<float> distances((r * 2 + 1) * (r * 2 + 1));
        for (int dx = 0; dx <= r; ++dx) {
            for (int dy = 0; dy <= r; ++dy) {
                const float d = float(std::sqrt(double(dx * dx + dy * dy)));
                for (const int sx : {r + dx, r - dx}) {
                    for (const int sy : {r + dy, r - dy}) { distances[sx * (r * 2 + 1) + sy] = d; }
                }
            }
        }
        for (const auto &[tileX, tileY] : process) {
            for (int x = 0; x < 128; ++x) {
                for (int y = 0; y < 128; ++y) {
                    const int worldX = (tileX << 7) | x, worldY = (tileY << 7) | y;
                    if (set(worldX, worldY) || !(set(worldX - 1, worldY) || set(worldX, worldY - 1) || set(worldX + 1, worldY) || set(worldX, worldY + 1))) {
                        continue;
                    }
                    for (int dx = -r; dx <= r; ++dx) {
                        for (int dy = -r; dy <= r; ++dy) { lower(worldX + dx, worldY + dy, distances[(dx + r) * (r * 2 + 1) + dy + r]); }
                    }
                }
            }
        }
    }
    bool set(int x, int y) const {
        if (!tiles_.contains({x >> 7, y >> 7})) { return false; }
        const QPoint point(x, y);
        return world_.bounds.contains(point) && painted_.testBit(world_.index(point));
    }
    bool tileHasLayer(int tileX, int tileY) const { return tiles_.contains({tileX, tileY}); }
    const std::set<std::pair<int, int>> &tiles() const { return tiles_; }
    QRect range() const { return range_; }
    double height(int x, int y) const {
        const auto found = cache_.find({x >> 7, y >> 7});
        return found == cache_.end() ? 0.0 : double(found->second[(x & 127) * 128 + (y & 127)]);
    }
private:
    void lower(int x, int y, float value) {
        const auto tile = std::pair{x >> 7, y >> 7};
        // Java's cache only covers the tiles in the range of the painted tiles; other entries are dropped.
        if (!range_.contains(tile.first, tile.second)) { return; }
        const auto found = cache_.find(tile);
        if (found == cache_.end()) { return; }
        auto &cell = found->second[(x & 127) * 128 + (y & 127)];
        if (value < cell) { cell = value; }
    }
    const World &world_;
    const QBitArray &painted_;
    float maximum_;
    std::set<std::pair<int, int>> tiles_;
    QRect range_;
    std::map<std::pair<int, int>, std::array<float, 128 * 128>> cache_;
};

// Dimension.getEdgeHeights: for a floating layer with a fixed bottom height, the highest floor dimension height of the
// layer's edge pixels within the wall depth (GeometryUtil.visitFilledCircle). The cache covers the tiles with the
// layer, starts at the dimension's minimum height, and reads 0 elsewhere.
class TunnelEdgeHeights {
public:
    TunnelEdgeHeights(const TunnelDistances &distances, const World &floor, float maximum, int minHeight) {
        const int r = int(std::ceil(maximum));
        std::set<std::pair<int, int>> circle;
        {
            int dx = r, dy = 0, error = 1 - dx;
            while (dx >= dy) {
                circle.insert({0, -dy});
                circle.insert({0, dy});
                for (int i = 1; i <= dx; ++i) { for (const int sx : {-i, i}) { circle.insert({sx, -dy}); circle.insert({sx, dy}); } }
                if (dx > 0) { circle.insert({0, -dx}); circle.insert({0, dx}); }
                for (int i = 1; i <= dy; ++i) { for (const int sx : {-i, i}) { circle.insert({sx, -dx}); circle.insert({sx, dx}); } }
                ++dy;
                if (error < 0) { error += 2 * dy + 1; }
                else { --dx; error += 2 * (dy - dx + 1); }
            }
        }
        for (const auto &tile : distances.tiles()) { cache_[tile].fill(float(minHeight)); }
        std::set<std::pair<int, int>> process = distances.tiles();
        for (const auto &[x, y] : distances.tiles()) {
            for (const QPoint step : {QPoint(0, -1), QPoint(1, 0), QPoint(0, 1), QPoint(-1, 0)}) { process.insert({x + step.x(), y + step.y()}); }
        }
        range_ = distances.range();
        for (const auto &[tileX, tileY] : process) {
            for (int x = 0; x < 128; ++x) {
                for (int y = 0; y < 128; ++y) {
                    const int worldX = (tileX << 7) | x, worldY = (tileY << 7) | y;
                    if (!distances.set(worldX, worldY) || (distances.set(worldX - 1, worldY) && distances.set(worldX, worldY - 1) &&
                                                          distances.set(worldX + 1, worldY) && distances.set(worldX, worldY + 1))) {
                        continue;
                    }
                    const QPoint edge(worldX, worldY);
                    const float height = floor.bounds.contains(edge) ? floor.at(edge).height : float(minHeight);
                    for (const auto &[dx, dy] : circle) { raise(worldX + dx, worldY + dy, height); }
                }
            }
        }
    }
    double height(int x, int y) const {
        const auto found = cache_.find({x >> 7, y >> 7});
        return found == cache_.end() ? 0.0 : double(found->second[(x & 127) * 128 + (y & 127)]);
    }
private:
    void raise(int x, int y, float value) {
        const auto tile = std::pair{x >> 7, y >> 7};
        if (!range_.contains(tile.first, tile.second)) { return; }
        const auto found = cache_.find(tile);
        if (found == cache_.end()) { return; }
        auto &cell = found->second[(x & 127) * 128 + (y & 127)];
        if (value > cell) { cell = value; }
    }
    QRect range_;
    std::map<std::pair<int, int>, std::array<float, 128 * 128>> cache_;
};

// TunnelLayerHelper: floor and roof levels and ledges of a Custom Cave/Tunnel layer.
class TunnelHelper {
public:
    TunnelHelper(const World &world, const TunnelLayer &layer, qint64 seed, const World *floor = nullptr, int minHeight = MinY)
        : layer_(layer), floor_(floor), distances_(world, layer.painted, float(std::max(layer.floorWallDepth, layer.roofWallDepth))) {
        if (layer.floorNoise) { floorNoise_.emplace(*layer.floorNoise, seed, 177766561LL); floorOffset_ = layer.floorNoise->range; }
        if (layer.roofNoise) { roofNoise_.emplace(*layer.roofNoise, seed, 184818453LL); roofOffset_ = layer.roofNoise->range; }
        if (layer.floating && layer.roofMode == TunnelLayer::Mode::FixedHeight && floor) {
            edgeHeights_.emplace(distances_, *floor, float(std::max(layer.floorWallDepth, layer.roofWallDepth)), minHeight);
        }
    }
    const TunnelDistances &distances() const { return distances_; }
    int roofLevel(int x, int y, int terrainHeight, int minZ, int maxZ, int floorLevel) const {
        const int noise = roofNoise_ ? int(roofNoise_->value(x, y)) - roofOffset_ : 0;
        switch (layer_.roofMode) {
            case TunnelLayer::Mode::ConstantDepth:
                return clampInt(minZ, clampInt(layer_.roofMin, terrainHeight - layer_.roofLevel, layer_.roofMax) + noise, maxZ);
            case TunnelLayer::Mode::FixedHeight: return clampInt(minZ, layer_.roofLevel + noise, maxZ);
            case TunnelLayer::Mode::InvertedDepth:
                return clampInt(minZ, clampInt(layer_.roofMin, layer_.roofLevel - (terrainHeight - layer_.roofLevel), layer_.roofMax) + noise, maxZ);
            case TunnelLayer::Mode::FixedHeightAboveFloor:
                return clampInt(minZ, clampInt(layer_.roofMin, floorLevel + layer_.roofLevel, layer_.roofMax) + noise, maxZ);
            default: throw std::runtime_error("This Custom Cave/Tunnel roof mode is not supported.");
        }
    }
    int floorLevel(int x, int y, int terrainHeight, int minZ, int maxZ) const {
        const int noise = floorNoise_ ? int(floorNoise_->value(x, y)) - floorOffset_ : 0;
        switch (layer_.floorMode) {
            case TunnelLayer::Mode::ConstantDepth:
                return clampInt(minZ, clampInt(layer_.floorMin, terrainHeight - layer_.floorLevel, layer_.floorMax) + noise, maxZ);
            case TunnelLayer::Mode::FixedHeight: return clampInt(minZ, layer_.floorLevel + noise, maxZ);
            case TunnelLayer::Mode::InvertedDepth:
                return clampInt(minZ, clampInt(layer_.floorMin, layer_.floorLevel - (terrainHeight - layer_.floorLevel), layer_.floorMax) + noise, maxZ);
            case TunnelLayer::Mode::CustomDimension: {
                // The floor dimension's height (Dimension.getIntHeightAt), or 32 without one.
                if (!floor_) { return clampInt(minZ, 32, maxZ); }
                const QPoint point(x, y);
                const int height = floor_->bounds.contains(point) ? javaRound(floor_->at(point).height) : std::numeric_limits<int>::min();
                return clampInt(minZ, height, maxZ);
            }
            default: throw std::runtime_error("This Custom Cave/Tunnel floor mode is not supported.");
        }
    }
    // TunnelLayerHelper.calculateBottomLevel: the underside of a floating island.
    int bottomLevel(int x, int y, int minZ, int maxZ, int floorLevel) const {
        const double distance = double(float(distances_.height(x, y)));
        double multiplier;
        switch (layer_.bottomEdge) {
            case TunnelLayer::Edge::Linear: multiplier = std::min(distance / layer_.roofWallDepth, 1.0); break;
            case TunnelLayer::Edge::Rounded: multiplier = std::min(std::sqrt(distance / layer_.roofWallDepth), 1.0); break;
            case TunnelLayer::Edge::Sheer: multiplier = 1.0; break;
            default: throw std::runtime_error("The smooth bottom edge of floating dimensions is not implemented by WorldPainter either.");
        }
        const double noise = roofNoise_ ? roofNoise_->value(x, y) - roofOffset_ : 0.0;
        const auto clampDouble = [](double low, double value, double high) { return value < low ? low : value > high ? high : value; };
        switch (layer_.roofMode) {
            case TunnelLayer::Mode::FixedHeight:
                if (multiplier >= 1.0) { return int(javaRound(clampDouble(minZ, layer_.roofLevel + noise, maxZ))); }
                {
                    const double edge = edgeHeights_ ? edgeHeights_->height(x, y) : double(layer_.floorLevel);
                    return int(javaRound(clampDouble(minZ, edge * (1.0 - multiplier) + layer_.roofLevel * multiplier + noise * multiplier, maxZ)));
                }
            case TunnelLayer::Mode::FixedHeightAboveFloor:
                return int(javaRound(clampDouble(minZ, clampDouble(layer_.roofMin, floorLevel - (multiplier * layer_.roofLevel), layer_.roofMax) +
                                                          noise * multiplier, maxZ)));
            default: throw std::runtime_error("This floating dimension bottom mode is not supported.");
        }
    }
    static int ledge(int depth, float distanceToWall) {
        if (distanceToWall > depth) { return 0; }
        const float a = depth - distanceToWall;
        return javaRound(depth - std::sqrt(double(float(depth * depth) - a * a)));
    }
    int topLedge(int x, int y) const { return ledge(layer_.roofWallDepth, float(distances_.height(x, y)) - 1); }
    int bottomLedge(int x, int y) const { return ledge(layer_.floorWallDepth, float(distances_.height(x, y)) - 1); }
private:
    const TunnelLayer &layer_;
    const World *floor_;
    TunnelDistances distances_;
    std::optional<TunnelEdgeHeights> edgeHeights_;
    std::optional<NoiseHeight> floorNoise_, roofNoise_;
    int floorOffset_ = 0, roofOffset_ = 0;
};

struct TunnelColumn { int x, y, terrainHeight, floor, floorLedge, roof, roofLedge; };

// AbstractTunnelLayerExporter.visitChunksForLayerInAreaForEditing with whereTunnelIsRealisedDo: the columns of the area where
// the tunnel has room, in Java's order (tiles, then chunks, X before Z).
template <class Visit>
void visitTunnelColumns(RenderCache &chunks, const World &world, const TunnelLayer &layer, const TunnelHelper &helper, QRect area,
                        int minZ, int maxZ, Visit visit) {
    const int chunkX1 = area.left() >> 4, chunkX2 = area.right() >> 4, chunkZ1 = area.top() >> 4, chunkZ2 = area.bottom() >> 4;
    for (int tileX = chunkX1 >> 3; tileX <= chunkX2 >> 3; ++tileX) {
        for (int tileY = chunkZ1 >> 3; tileY <= chunkZ2 >> 3; ++tileY) {
            if (!helper.distances().tileHasLayer(tileX, tileY)) { continue; }
            for (int cx = 0; cx < 8; ++cx) {
                for (int cz = 0; cz < 8; ++cz) {
                    const int chunkX = (tileX << 3) | cx, chunkZ = (tileY << 3) | cz;
                    if (chunkX < chunkX1 || chunkX > chunkX2 || chunkZ < chunkZ1 || chunkZ > chunkZ2) { continue; }
                    const auto found = chunks.find({chunkX, chunkZ});
                    if (found == chunks.end() || found->second.blocks.empty()) { continue; }
                    for (int dx = 0; dx < 16; ++dx) {
                        for (int dz = 0; dz < 16; ++dz) {
                            const int x = (chunkX << 4) | dx, y = (chunkZ << 4) | dz;
                            if (!helper.distances().set(x, y)) { continue; }
                            const int terrainHeight = javaRound(world.at({x, y}).height);
                            int floor = helper.floorLevel(x, y, terrainHeight, minZ, maxZ);
                            int roof = helper.roofLevel(x, y, terrainHeight, minZ, maxZ, floor);
                            if (roof <= floor) { continue; }
                            const int floorLedge = helper.bottomLedge(x, y), roofLedge = helper.topLedge(x, y);
                            floor += floorLedge;
                            roof -= roofLedge;
                            if (roof <= floor) { continue; }
                            visit(found->second, TunnelColumn{x, y, terrainHeight, floor, floorLedge, roof, roofLedge});
                        }
                    }
                }
            }
        }
    }
}

// TunnelLayerExporter.carve for a Custom Cave/Tunnel layer without a floor dimension.
void carveTunnelLayer(RenderCache &chunks, const World &world, const TunnelLayer &layer, QRect area, int minHeight, int minZ,
                      int maxZ, qint64 seed, BlockCatalog &catalog, bool nameBased, bool biomes3D, const ExportSettings &settings,
                      const World *floor = nullptr, const SurfacePattern *floorPattern = nullptr) {
    const TunnelHelper helper(world, layer, seed, floor);
    constexpr qint64 MaterialSeed = 0x688b2af137c77e0cLL;
    std::optional<CustomTerrainPattern> floorMaterial, wallMaterial, roofMaterial, fillMaterial;
    if (layer.floorMaterial && !floor) { floorMaterial.emplace(*layer.floorMaterial, catalog, MaterialSeed); }
    if (layer.wallMaterial) { wallMaterial.emplace(*layer.wallMaterial, catalog, MaterialSeed); }
    if (layer.roofMaterial) { roofMaterial.emplace(*layer.roofMaterial, catalog, MaterialSeed); }
    const auto present = [&](int x, int y) { return world.contains({x, y}); };
    const auto heightAt = [&](int x, int y) { return present(x, y) ? javaRound(world.at({x, y}).height) : std::numeric_limits<int>::min(); };
    const auto waterAt = [&](int x, int y) { return present(x, y) ? int(world.at({x, y}).water) : std::numeric_limits<int>::min(); };
    const auto voidAt = [&](int x, int y) { return present(x, y) && hasLayer(world.at({x, y}), Layer::Void); };
    const bool removeWater = layer.removeWater;
    const auto setIfSolid = [&](RenderedChunk &chunk, int x, int y, int z, const CustomTerrainPattern &material, bool flooded,
                                int terrainHeight, int waterLevel) {
        if (z < minZ || z > maxZ) { return; }
        if (!(removeWater || !flooded || z <= terrainHeight || z > waterLevel)) { return; }
        (void)chunk;
        Block *block = blockForEditing(chunks, x, y, z);
        if (!block || catalog.empty(*block) || catalog.info(*block).insubstantial) { return; }
        *block = material.sample({x, y}, float(z), 0, false);
    };
    if (floorMaterial || wallMaterial || roofMaterial) {
        visitTunnelColumns(chunks, world, layer, helper, area, minZ, maxZ, [&](RenderedChunk &chunk, const TunnelColumn &column) {
            const int x = column.x, y = column.y;
            if (voidAt(x, y)) { return; }
            int terrainHeight = column.terrainHeight;
            int waterLevel = waterAt(x, y);
            bool flooded = waterLevel > terrainHeight;
            const int start = std::min(removeWater ? std::max(terrainHeight, waterLevel) : terrainHeight, column.roof);
            for (int z = start; z > column.floor; --z) {
                if (column.floorLedge == 0 && floorMaterial) { setIfSolid(chunk, x, y, z - 1, *floorMaterial, flooded, terrainHeight, waterLevel); }
                if (wallMaterial) {
                    if (column.floorLedge > 0) { setIfSolid(chunk, x, y, z - 1, *wallMaterial, flooded, terrainHeight, waterLevel); }
                    if (column.roofLedge > 0) { setIfSolid(chunk, x, y, z + 1, *wallMaterial, flooded, terrainHeight, waterLevel); }
                }
                if (column.roofLedge == 0 && roofMaterial) { setIfSolid(chunk, x, y, z + 1, *roofMaterial, flooded, terrainHeight, waterLevel); }
            }
            if (wallMaterial) {
                for (const QPoint step : {QPoint(-1, 0), QPoint(0, -1), QPoint(1, 0), QPoint(0, 1)}) {
                    const int nx = x + step.x(), ny = y + step.y();
                    terrainHeight = heightAt(nx, ny);
                    waterLevel = waterAt(nx, ny);
                    flooded = waterLevel > terrainHeight;
                    const int top = std::min(removeWater ? std::max(terrainHeight, waterLevel) : terrainHeight, column.roof);
                    for (int z = top; z > column.floor; --z) { setIfSolid(chunk, nx, ny, z, *wallMaterial, flooded, terrainHeight, waterLevel); }
                }
            }
        });
    }
    std::optional<Block> single;
    switch (layer.fill) {
        case TunnelLayer::Fill::CaveAir:
            single = nameBased ? catalog.add(resolveTerrainMaterial("minecraft:cave_air", {})) : Block::Air;
            break;
        case TunnelLayer::Fill::Air: single = Block::Air; break;
        case TunnelLayer::Fill::Light:
            {
                auto light = resolveTerrainMaterial("minecraft:light", {{"level", "8"}, {"waterlogged", "false"}});
                light.propertyOrder = {"level", "waterlogged"};
                single = catalog.add(light);
            }
            break;
        case TunnelLayer::Fill::MixedMaterial: fillMaterial.emplace(*layer.fillMaterial, catalog, seed); break;
    }
    const Block water = catalog.addFlowing(true), lava = catalog.addFlowing(false);
    std::optional<Biome> biome;
    if (layer.tunnelBiome && biomes3D && !floor) {
        const auto known = std::find(std::begin(JavaBiomeIds), std::end(JavaBiomeIds), *layer.tunnelBiome);
        if (known == std::end(JavaBiomeIds)) { throw std::runtime_error("This Custom Cave/Tunnel layer uses a biome the exporter does not support."); }
        biome = Biome(known - std::begin(JavaBiomeIds));
    }
    const auto setBlock = [&](RenderedChunk &chunk, int x, int y, int z, Block block) {
        const int section = floorDiv(z, ChunkSize) - chunk.firstSection;
        if (section < 0 || section >= int(chunk.blocks.size())) { return false; }
        chunk.blocks[section][(z & 15) * ChunkColumns + (y & 15) * ChunkSize + (x & 15)] = block;
        return true;
    };
    // With a floor dimension the flooding and the cave biome come from that dimension, column by column.
    const auto floorCell = [&](int x, int y) -> const Cell * {
        if (!floor || !floor->bounds.contains({x, y})) { return nullptr; }
        return &floor->at({x, y});
    };
    visitTunnelColumns(chunks, world, layer, helper, area, minZ, maxZ, [&](RenderedChunk &chunk, const TunnelColumn &column) {
        const int x = column.x, y = column.y;
        if (voidAt(x, y)) { return; }
        const int waterLevel = waterAt(x, y), terrainHeight = column.terrainHeight;
        const auto *below = floorCell(x, y);
        const int flood = floor ? (below ? int(below->water) : std::numeric_limits<int>::min()) : layer.floodLevel;
        const bool floodWithLava = floor ? (below && hasLayer(*below, Layer::Lava)) : layer.floodWithLava;
        std::optional<Biome> columnBiome = biome;
        if (floor && biomes3D) {
            columnBiome = below ? resolvedBiome(*floor, *below, javaRound(below->height), Overworld) : Biome::Plains;
        }
        for (int z = std::min(removeWater ? std::max(terrainHeight, waterLevel) : terrainHeight, column.roof); z > column.floor; --z) {
            if (!(removeWater || z <= terrainHeight || z > waterLevel)) { continue; }
            if (z <= flood) { setBlock(chunk, x, y, z, floodWithLava ? lava : water); }
            else { setBlock(chunk, x, y, z, single ? *single : fillMaterial->sample({x, y}, float(z), 0, false)); }
            if (const auto biome = columnBiome) {
                const int section = floorDiv(z, ChunkSize) - chunk.firstSection;
                if (section >= 0 && section < int(chunk.blocks.size())) {
                    setSectionBiome(chunk, section, ((z & 15) / 4) * 16 + ((y & 15) / 4) * 4 + (x & 15) / 4, *biome);
                }
            }
        }
        if (column.floor == minHeight) {
            if (flood > minHeight) { setBlock(chunk, x, y, minHeight, floodWithLava ? Block::Lava : Block::Water); }
            else { setBlock(chunk, x, y, minHeight, single ? *single : fillMaterial->sample({x, y}, float(minHeight), 0, false)); }
        }
    });
    if (!floor) { return; }
    // The floor dimension's top layer where the cave has room (WorldPainterChunkFactory.applyTopLayer with
    // onlyWhereSolid), from the bottom of the world.
    const auto &pattern = *floorPattern;
    const bool bedrock = !pattern.bottomless();
    const auto floorHeight = [&](QPoint point) {
        if (!floor->bounds.contains(point)) { return std::numeric_limits<int>::max(); }
        const auto &cell = floor->at(point);
        if (!cell.present && !cell.hasHiddenHeightSample) { return std::numeric_limits<int>::max(); }
        return javaRound(cell.height);
    };
    visitTunnelColumns(chunks, world, layer, helper, area, minZ, maxZ, [&](RenderedChunk &chunk, const TunnelColumn &column) {
        const int x = column.x, y = column.y;
        if (voidAt(x, y)) { return; }
        const auto *cell = floorCell(x, y);
        if (!cell) { return; }
        const QPoint point(x, y);
        const int height = javaRound(cell->height);
        int subsurfaceMax = height - pattern.depth(*floor, point, height, false);
        if (floor->surfaceSettings && floor->surfaceSettings->coverSteepTerrain) {
            for (const auto step : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
                subsurfaceMax = std::min(subsurfaceMax, floorHeight(point + step));
            }
        }
        const int top = std::min(std::max(height, int(cell->water)), maxZ);
        const bool lavaFlood = cell->water > height && hasLayer(*cell, Layer::Lava);
        for (int z = std::max(subsurfaceMax + 1, minHeight + (bedrock ? 1 : 0)); z <= top; ++z) {
            const int section = floorDiv(z, ChunkSize) - chunk.firstSection;
            if (section < 0 || section >= int(chunk.blocks.size())) { continue; }
            auto &existing = chunk.blocks[section][(z & 15) * ChunkColumns + (y & 15) * ChunkSize + (x & 15)];
            if (catalog.info(existing).veryInsubstantial) { continue; }
            if (z <= height) {
                const Block base = z == height && hasLayer(*cell, Layer::Sand) ? Block::Sand : terrainBlock(cell->terrain);
                existing = pattern.topMaterial(*cell, point, z, height, base);
            } else {
                existing = lavaFlood ? Block::Lava : Block::Water;
            }
        }
    });
    // Then the floor dimension's first pass layers (Ground Cover) render over each visited chunk as a whole, measured
    // against the floor dimension's heights, also outside the cave.
    if (!pattern.groundCover().empty()) {
        const int chunkX1 = area.left() >> 4, chunkX2 = area.right() >> 4, chunkZ1 = area.top() >> 4, chunkZ2 = area.bottom() >> 4;
        for (int tileX = chunkX1 >> 3; tileX <= chunkX2 >> 3; ++tileX) {
            for (int tileY = chunkZ1 >> 3; tileY <= chunkZ2 >> 3; ++tileY) {
                if (!helper.distances().tileHasLayer(tileX, tileY)) { continue; }
                for (int cx = 0; cx < 8; ++cx) {
                    for (int cz = 0; cz < 8; ++cz) {
                        const int chunkX = (tileX << 3) | cx, chunkZ = (tileY << 3) | cz;
                        if (chunkX < chunkX1 || chunkX > chunkX2 || chunkZ < chunkZ1 || chunkZ > chunkZ2) { continue; }
                        const auto found = chunks.find({chunkX, chunkZ});
                        if (found == chunks.end() || found->second.blocks.empty()) { continue; }
                        auto &chunk = found->second;
                        const auto surfaceGround = chunk.ground;
                        const QPoint origin(chunkX * ChunkSize, chunkZ * ChunkSize);
                        for (int column = 0; column < ChunkColumns; ++column) {
                            const QPoint point = origin + QPoint(column % ChunkSize, column / ChunkSize);
                            const int height = floorHeight(point);
                            chunk.ground[column] = height == std::numeric_limits<int>::max() ? std::numeric_limits<int>::min() : height;
                        }
                        const int bottom = chunk.firstSection * ChunkSize;
                        const int top = bottom + int(chunk.blocks.size()) * ChunkSize - 1;
                        for (const auto &cover : pattern.groundCover()) { applyGroundCover(*floor, chunk, cover, catalog, origin, bottom, top); }
                        chunk.ground = surfaceGround;
                    }
                }
            }
        }
    }
    Q_UNUSED(settings)
}

// AbstractTunnelLayerExporter.addFeatures without a floor dimension: the floor layers (TunnelLayer.LayerSettings), applied
// to the column above the floor through their IncidentalLayerExporter.
void tunnelFloorLayers(RenderCache &chunks, const World &world, const TunnelLayer &layer, QRect area, QRect exported, int minZ, int maxZ,
                       qint64 seed, ObjectWorld &target, JavaRandom &plantsRandom, bool bottomless, BlockCatalog &catalog,
                       std::vector<ObjectPlacementFixup> &fixups, const World *floor = nullptr) {
    if (layer.floorLayers.isEmpty() && layer.roofLayers.isEmpty()) { return; }
    for (const auto &entry : layer.roofLayers) {
        if (!entry.plants && !entry.groundCover && !entry.objects) {
            throw std::runtime_error("Only Plants, Ground Cover and Custom Objects layers are supported as Custom Cave/Tunnel roof layers by this exporter yet.");
        }
    }
    std::vector<std::optional<CustomTerrainPattern>> covers;
    std::vector<std::optional<NoiseHeight>> coverNoise;
    for (const auto &entry : layer.floorLayers) {
        if (!entry.plants && !entry.groundCover && !entry.objects) {
            throw std::runtime_error("Only Plants, Ground Cover and Custom Objects layers are supported as Custom Cave/Tunnel floor layers by this exporter yet.");
        }
        covers.push_back(entry.groundCover ? std::optional<CustomTerrainPattern>(std::in_place, entry.groundCover->material, catalog, seed) : std::nullopt);
        coverNoise.push_back(entry.groundCover && entry.groundCover->variation
            ? std::optional<NoiseHeight>(std::in_place, *entry.groundCover->variation, seed, qint64(135101785)) : std::nullopt);
    }
    // GroundCoverLayerExporter.apply.
    const auto applyCover = [&](int i, int x, int y, int z) {
        const auto &cover = *layer.floorLayers[i].groundCover;
        const auto below = blockAt(chunks, x, y, z - 1);
        if (catalog.empty(below) || catalog.info(below).insubstantial) { return; }
        int thickness = std::abs(cover.thickness);
        if (coverNoise[i]) { thickness = int(thickness + coverNoise[i]->value(x, y) - cover.variation->range); }
        if (cover.thickness > 0) {
            for (int dz = 0; dz < thickness; ++dz) {
                const int at = z + dz;
                if (at > maxZ) { break; }
                auto *existing = blockForEditing(chunks, x, y, at);
                const Block material = covers[i]->sample({x, y}, float(at), 0, false);
                const Block current = existing ? *existing : Block::Air;
                if (!catalog.empty(material) && (!catalog.info(material).veryInsubstantial || catalog.empty(current) || catalog.info(current).insubstantial)) {
                    if (existing) { *existing = material; }
                }
            }
        } else {
            for (int dz = 0; dz < thickness; ++dz) {
                const int at = z - 1 - dz;
                if (at < minZ) { break; }
                auto *existing = blockForEditing(chunks, x, y, at);
                if (existing && !catalog.empty(*existing)) { *existing = covers[i]->sample({x, y}, float(at), 0, false); }
            }
        }
    };
    const auto shared = std::make_shared<const TunnelHelper>(world, layer, seed, floor);
    const TunnelHelper &helper = *shared;
    std::vector<std::optional<NoiseHeight>> noise;
    for (int i = 0; i < int(layer.floorLayers.size()); ++i) {
        const auto &variation = layer.floorLayers[i].variation;
        noise.push_back(variation ? std::optional<NoiseHeight>(std::in_place, *variation, seed, qint64(i)) : std::nullopt);
    }
    // TunnelFloorDimension: inside the tunnel the terrain is the tunnel floor.
    // Kept by object fixups, which run after this region is written.
    const std::function<int(int, int)> floorHeight = [&world, shared, minZ, maxZ](int x, int y) {
        const TunnelHelper &helper = *shared;
        if (!world.contains({x, y})) { return std::numeric_limits<int>::min(); }
        const float height = world.at({x, y}).height;
        if (!helper.distances().set(x, y)) { return javaRound(height); }
        const int terrainHeight = javaRound(height);
        int floor = helper.floorLevel(x, y, terrainHeight, minZ, maxZ);
        int roof = helper.roofLevel(x, y, terrainHeight, minZ, maxZ, floor);
        if (roof <= floor) { return javaRound(height); }
        floor += helper.bottomLedge(x, y);
        roof -= helper.topLedge(x, y);
        return roof > floor ? floor : javaRound(height);
    };
    std::vector<qint32> hashes;
    for (const auto &entry : layer.floorLayers) { hashes.push_back(qint32(javaHash(entry.id))); }
    // With a floor dimension Java renders that dimension's layers instead of the floor layers.
    if (!layer.floorLayers.isEmpty() && !floor) {
    visitTunnelColumns(chunks, world, layer, helper, area, minZ, maxZ, [&](RenderedChunk &, const TunnelColumn &column) {
        const int z = column.floor + 1;
        for (int i = 0; i < int(layer.floorLayers.size()); ++i) {
            const auto &entry = layer.floorLayers[i];
            if (z < entry.minLevel || z > entry.maxLevel) { continue; }
            const int intensity = noise[i]
                ? int(std::clamp<qint64>(qint64(std::floor(entry.intensity + noise[i]->value(column.x, column.y, z) - noise[i]->height() / 2 + 0.5)), 0, 100))
                : entry.intensity;
            if (intensity > 0) {
                if (entry.groundCover) { applyCover(i, column.x, column.y, z); }
                else if (entry.objects) {
                    if (auto fixup = applyCustomObject(world, *entry.objects, hashes[i], target, column.x, column.y, z, intensity, seed, exported,
                                                       bottomless, floorHeight)) {
                        fixups.push_back(std::move(*fixup));
                    }
                }
                else { applyIncidentalPlant(*entry.plants, hashes[i], target, column.x, column.y, z, intensity, seed, plantsRandom, floorHeight, bottomless); }
            }
        }
    });
    }
    if (layer.roofLayers.isEmpty()) { return; }
    // Roof layers are applied upside down (AbstractTunnelLayerExporter with an InvertedWorld), measured against
    // TunnelRoofDimension. Java drops their object fixups.
    const int minHeight = target.minHeight(), maxHeight = target.maxHeight();
    const int reflection = maxHeight + minHeight - 1;
    InvertedObjectWorld inverted(target);
    const std::function<int(int, int)> roofHeight = [&world, shared, minZ, maxZ, reflection](int x, int y) {
        const TunnelHelper &helper = *shared;
        if (!world.contains({x, y})) { return std::numeric_limits<int>::min(); }
        const float height = world.at({x, y}).height;
        if (!helper.distances().set(x, y)) { return javaRound(float(reflection) - height); }
        const int terrainHeight = javaRound(height);
        int floor = helper.floorLevel(x, y, terrainHeight, minZ, maxZ);
        int roof = helper.roofLevel(x, y, terrainHeight, minZ, maxZ, floor);
        if (roof <= floor) { return javaRound(float(reflection) - height); }
        floor += helper.bottomLedge(x, y);
        roof -= helper.topLedge(x, y);
        return roof > floor ? reflection - (roof + 1) : javaRound(float(reflection) - height);
    };
    std::vector<std::optional<NoiseHeight>> roofNoise;
    std::vector<std::optional<CustomTerrainPattern>> roofCovers;
    std::vector<std::optional<NoiseHeight>> roofCoverNoise;
    std::vector<qint32> roofHashes;
    for (int i = 0; i < int(layer.roofLayers.size()); ++i) {
        const auto &entry = layer.roofLayers[i];
        roofNoise.push_back(entry.variation ? std::optional<NoiseHeight>(std::in_place, *entry.variation, seed, qint64(i)) : std::nullopt);
        roofCovers.push_back(entry.groundCover ? std::optional<CustomTerrainPattern>(std::in_place, entry.groundCover->material, catalog, seed) : std::nullopt);
        roofCoverNoise.push_back(entry.groundCover && entry.groundCover->variation
            ? std::optional<NoiseHeight>(std::in_place, *entry.groundCover->variation, seed, qint64(135101785)) : std::nullopt);
        roofHashes.push_back(qint32(javaHash(entry.id)));
    }
    // GroundCoverLayerExporter.apply through the inverted world.
    const auto roofCover = [&](int i, int x, int y, int z) {
        const auto &cover = *layer.roofLayers[i].groundCover;
        const auto &below = inverted.blockAt(x, y, z - 1);
        if (below.empty || below.info.insubstantial) { return; }
        int thickness = std::abs(cover.thickness);
        if (roofCoverNoise[i]) { thickness = int(thickness + roofCoverNoise[i]->value(x, y) - cover.variation->range); }
        if (cover.thickness > 0) {
            for (int dz = 0; dz < thickness; ++dz) {
                const int at = z + dz;
                if (at > maxZ) { break; }
                const auto material = catalog.material(roofCovers[i]->sample({x, y}, float(at), 0, false));
                const auto described = describeBlock(material);
                const auto &existing = inverted.blockAt(x, y, at);
                if (!described.empty && (!described.info.veryInsubstantial || existing.empty || existing.info.insubstantial)) {
                    inverted.setBlock(x, y, at, material);
                }
            }
        } else {
            for (int dz = 0; dz < thickness; ++dz) {
                const int at = z - 1 - dz;
                if (at < minZ) { break; }
                if (!inverted.blockAt(x, y, at).empty) {
                    inverted.setBlock(x, y, at, catalog.material(roofCovers[i]->sample({x, y}, float(at), 0, false)));
                }
            }
        }
    };
    visitTunnelColumns(chunks, world, layer, helper, area, minZ, maxZ, [&](RenderedChunk &, const TunnelColumn &column) {
        const int z = column.roof;
        const int flipped = maxHeight + minHeight - 1 - z;
        for (int i = 0; i < int(layer.roofLayers.size()); ++i) {
            const auto &entry = layer.roofLayers[i];
            if (z < entry.minLevel || z > entry.maxLevel) { continue; }
            const int intensity = roofNoise[i]
                ? int(std::clamp<qint64>(qint64(std::floor(entry.intensity + roofNoise[i]->value(column.x, column.y, z) - roofNoise[i]->height() / 2 + 0.5)), 0, 100))
                : entry.intensity;
            if (intensity <= 0) { continue; }
            if (entry.groundCover) { roofCover(i, column.x, column.y, flipped); }
            else if (entry.objects) {
                applyCustomObject(world, *entry.objects, roofHashes[i], inverted, column.x, column.y, flipped, intensity, seed, exported,
                                  bottomless, roofHeight);
            } else {
                applyIncidentalPlant(*entry.plants, roofHashes[i], inverted, column.x, column.y, flipped, intensity, seed, plantsRandom,
                                     roofHeight, bottomless);
            }
        }
    });
}

void scheduleFluidUpdates(RenderCache &chunks, const QRect &target, JavaRandom &random, const BlockCatalog &catalog,
                          bool flowWater = true, bool flowLava = true) {
    // Catalogue blocks follow Java's Material rules: plants that hold water count as water, and a block is solid unless
    // it is very insubstantial. Any block named water or lava counts, whatever its level.
    const auto named = [&](Block block, QStringView name) { return block >= Block::Count && catalog.material(block).id == name; };
    const auto anyWater = [&](Block block) {
        if (block < Block::Count) { return containsWater(block); }
        return catalog.containsWater(block) || named(block, u"minecraft:water");
    };
    const auto lava = [&](Block block) { return block == Block::Lava || named(block, u"minecraft:lava"); };
    const auto solid = [&](Block block) { return block < Block::Count ? solidForFluids(block) : !catalog.info(block).veryInsubstantial; };
    // MC118AnvilChunk.addFluidTick: the tick names flowing water and lava (a non-zero level) separately.
    const auto tickId = [&](Block block) -> QString {
        if (block < Block::Count) { return id(block == Block::Lava ? "lava" : "water"); }
        if (catalog.containsWater(block)) { return id("water"); }
        const auto &material = catalog.material(block);
        if (material.id == u"minecraft:water") { return id("flowing_water"); }
        if (material.id == u"minecraft:lava") { return id(material.properties.value("level", "0") == "0" ? "lava" : "flowing_lava"); }
        return material.id;
    };
    std::vector<FluidUpdate> updates;
    for (const auto &[coordinate, chunk] : chunks) {
        const auto [cx, cz] = coordinate;
        if (!target.contains(cx, cz)) { continue; }
        for (int section = 0; section < int(chunk.blocks.size()); ++section) {
            const auto &states = chunk.blocks[section];
            for (int i = section == 0 ? ChunkColumns : 0; i < int(states.size()); ++i) {
                const auto block = states[i];
                const bool water = anyWater(block);
                if (water ? !flowWater : !(flowLava && lava(block))) { continue; }
                const int x = cx * ChunkSize + i % ChunkSize, z = cz * ChunkSize + i / ChunkSize % ChunkSize;
                const int y = (chunk.firstSection + section) * ChunkSize + i / ChunkColumns;
                const auto below = blockAt(chunks, x, z, y - 1);
                const auto matchesFluid = [&](Block other) { return water ? anyWater(other) : lava(other); };
                if (matchesFluid(below)) { continue; }
                const auto contains = [&](int neighborX, int neighborZ) {
                    const auto neighbor = blockAt(chunks, neighborX, neighborZ, y);
                    return matchesFluid(neighbor) || solid(neighbor);
                };
                if (!solid(below) || !contains(x, z - 1) || !contains(x + 1, z) || !contains(x, z + 1) || !contains(x - 1, z)) {
                    updates.push_back({x, z, y, block});
                }
            }
        }
    }
    std::sort(updates.begin(), updates.end());
    for (const auto update : updates) {
        auto &chunk = chunks.at({floorDiv(update.x, ChunkSize), floorDiv(update.z, ChunkSize)});
        chunk.fluidTicks.push_back(ordered({{"p", integer(0)}, {"t", integer(random.nextInt(30) + 1)},
            {"x", integer(update.x)}, {"y", integer(update.y)}, {"i", string(tickId(update.material))},
            {"z", integer(update.z)}}));
    }
}

// The fluids pass of WorldPainter's Minecraft 1.12 and McRegion post processor: stationary water and lava that can flow
// down or sideways become flowing blocks, column by column from the bottom up.
void flowLegacyFluids(RenderCache &chunks, const QRect &target, BlockCatalog &catalog, bool flowWater = true, bool flowLava = true) {
    const auto named = [&](Block block, QStringView a, QStringView b) {
        if (block < Block::Count) { return false; }
        const auto &id = catalog.material(block).id;
        return id == a || id == b;
    };
    const auto anyWater = [&](Block block) {
        if (block < Block::Count) { return containsWater(block); }
        return catalog.containsWater(block) || named(block, u"minecraft:water", u"minecraft:flowing_water");
    };
    const auto lava = [&](Block block) { return block == Block::Lava || named(block, u"minecraft:lava", u"minecraft:flowing_lava"); };
    const auto solid = [&](Block block) { return block < Block::Count ? solidForFluids(block) : !catalog.info(block).veryInsubstantial; };
    // Flowing blocks keep the fluid's name (for its block properties) with a level that no stationary block uses.
    const auto flowingWater = catalog.add(TerrainMaterial{"minecraft:water", {{"level", "8"}}, 8, 0});
    const auto flowingLava = catalog.add(TerrainMaterial{"minecraft:lava", {{"level", "8"}}, 10, 0});
    // Java's fluids pass turns any stationary water or lava (block 9 or 11, whatever its data) into the flowing block
    // with the same data.
    const auto stationaryType = [&](Block block) {
        if (block == Block::Water) { return 9; }
        if (block == Block::Lava) { return 11; }
        if (block < Block::Count) { return 0; }
        const int type = catalog.material(block).blockType;
        return type == 9 || type == 11 ? type : 0;
    };
    const auto flowing = [&](Block block, bool water) {
        if (block < Block::Count) { return water ? flowingWater : flowingLava; }
        auto material = catalog.material(block);
        material.blockType = water ? 8 : 10;
        return catalog.add(material);
    };
    for (int cx = target.left(); cx <= target.right(); ++cx) {
        for (int x = cx * ChunkSize; x < (cx + 1) * ChunkSize; ++x) {
            for (int cz = target.top(); cz <= target.bottom(); ++cz) {
                const auto found = chunks.find({cx, cz});
                if (found == chunks.end() || found->second.blocks.empty()) { continue; }
                const int minY = found->second.firstSection * ChunkSize;
                const int maxY = minY + int(found->second.blocks.size()) * ChunkSize - 1;
                for (int z = cz * ChunkSize; z < (cz + 1) * ChunkSize; ++z) {
                    for (int y = minY + 1; y <= maxY; ++y) {
                        auto *block = blockForEditing(chunks, x, z, y);
                        if (!block) { continue; }
                        const int stationary = stationaryType(*block);
                        if (!stationary) { continue; }
                        const bool water = stationary == 9;
                        if (water ? !flowWater : !flowLava) { continue; }
                        const auto matches = [&](Block other) { return water ? anyWater(other) : lava(other); };
                        const auto below = blockAt(chunks, x, z, y - 1);
                        bool contained;
                        if (matches(below)) { contained = true; }
                        else if (!(water && anyWater(below)) && !solid(below)) { contained = false; }
                        else {
                            const auto side = [&](int sx, int sz) { const auto other = blockAt(chunks, sx, sz, y); return matches(other) || solid(other); };
                            contained = side(x, z - 1) && side(x + 1, z) && side(x, z + 1) && side(x - 1, z);
                        }
                        if (!contained) { *block = flowing(*block, water); }
                    }
                }
            }
        }
    }
}

// Java1_2PostProcessor's fluids pass over a fixup's box (x and z horizontal, y up, all inclusive): stationary water and
// lava that can flow down or sideways become flowing blocks.
void flowLegacyFluidsBox(FixupWorld &target, RenderCache &chunks, int x1, int x2, int z1, int z2, int minY, int maxY, BlockCatalog &catalog,
                         bool flowWater = true, bool flowLava = true) {
    const auto named = [&](Block block, QStringView a, QStringView b) {
        if (block < Block::Count) { return false; }
        const auto &id = catalog.material(block).id;
        return id == a || id == b;
    };
    const auto anyWater = [&](Block block) {
        if (block < Block::Count) { return containsWater(block); }
        return catalog.containsWater(block) || named(block, u"minecraft:water", u"minecraft:flowing_water");
    };
    const auto lava = [&](Block block) { return block == Block::Lava || named(block, u"minecraft:lava", u"minecraft:flowing_lava"); };
    const auto solid = [&](Block block) { return block < Block::Count ? solidForFluids(block) : !catalog.info(block).veryInsubstantial; };
    const auto flowingWater = catalog.add(TerrainMaterial{"minecraft:water", {{"level", "8"}}, 8, 0});
    const auto flowingLava = catalog.add(TerrainMaterial{"minecraft:lava", {{"level", "8"}}, 10, 0});
    const auto at = [&](int x, int z, int y) {
        target.loadChunk(floorDiv(x, ChunkSize), floorDiv(z, ChunkSize));
        return blockAt(chunks, x, z, y);
    };
    for (int x = x1; x <= x2; ++x) {
        for (int z = z1; z <= z2; ++z) {
            const int top = std::min(target.highestNonAirBlock(x, z), maxY);
            for (int y = minY + 1; y <= top; ++y) {
                const auto current = at(x, z, y);
                const int stationary = current == Block::Water ? 9 : current == Block::Lava ? 11 :
                    current >= Block::Count && (catalog.material(current).blockType == 9 || catalog.material(current).blockType == 11)
                        ? catalog.material(current).blockType : 0;
                if (!stationary) { continue; }
                const bool water = stationary == 9;
                if (water ? !flowWater : !flowLava) { continue; }
                const auto matches = [&](Block other) { return water ? anyWater(other) : lava(other); };
                const auto below = at(x, z, y - 1);
                bool contained;
                if (matches(below)) { contained = true; }
                else if (!solid(below)) { contained = false; }
                else {
                    const auto side = [&](int sx, int sz) { const auto other = at(sx, sz, y); return matches(other) || solid(other); };
                    contained = side(x, z - 1) && side(x + 1, z) && side(x, z + 1) && side(x - 1, z);
                }
                if (!contained && target.editChunk(floorDiv(x, ChunkSize), floorDiv(z, ChunkSize))) {
                    if (current < Block::Count) { *blockForEditing(chunks, x, z, y) = water ? flowingWater : flowingLava; }
                    else {
                        auto material = catalog.material(current);
                        material.blockType = water ? 8 : 10;
                        *blockForEditing(chunks, x, z, y) = catalog.add(material);
                    }
                }
            }
        }
    }
}

struct SurfaceObjectContext {
    const SurfaceObjects &objects;
    BlockCatalog &catalog;
    JavaRandom &plantsRandom;
    qint64 seed;
};

// fillOnly renders just the terrain columns and may run on any thread; the chunk is then finished by calling
// renderChunk again with it as prefilled, in Java's chunk order.
RenderedChunk renderChunk(const World &world, int chunkX, int chunkZ, const ExportSettings &settings, DimensionKey key,
                          const SurfacePattern &pattern, const SurfaceObjectContext *surfaceObjects = nullptr,
                          bool fillOnly = false, RenderedChunk *prefilled = nullptr) {
    const bool oldHeight = usesOldBuildHeight(settings.edition) || world.maxHeight;
    const auto range = exportRange(world, settings.edition, key);
    const int minimumY = range.minY;
    RenderedChunk chunk{.firstSection = int(std::floor(minimumY / double(ChunkSize)))};
    const int firstSection = chunk.firstSection;
    const int lastSection = int(std::floor(range.maxY / double(ChunkSize)));
    const int maximumY = (lastSection + 1) * ChunkSize - 1;
    const bool referenceFormat = usesWorldPainterCodec(settings);
    const QPoint origin(chunkX * ChunkSize, chunkZ * ChunkSize);
    const QRect chunkBounds(origin, QSize(ChunkSize, ChunkSize));
    const auto overlap = chunkBounds.intersected(world.bounds);
    if (overlap.isEmpty() || world.at(overlap.topLeft()).readOnly) { return {}; }
    constexpr int ColumnCount = ChunkColumns;
    const bool separateResources = pattern.needsSeparateResourcePass();
    auto &columns = chunk.columns;
    auto &ground = chunk.ground;
    std::array<int, ColumnCount> topDepth{};
    bool hasTerrain = false;
    for (int z = 0; z < ChunkSize; ++z) {
        for (int x = 0; x < ChunkSize; ++x) {
            auto &column = columns[z * ChunkSize + x];
            const QPoint point = origin + QPoint(x, z);
            column.present = world.contains(point);
            if (column.present) {
                column = world.at(point);
                ground[z * ChunkSize + x] = int(std::floor(double(column.height) + 0.5));
                if (oldHeight) { ground[z * ChunkSize + x] = std::clamp(ground[z * ChunkSize + x], minimumY, maximumY); }
                if (referenceFormat) { column.biome = resolvedBiome(world, column, ground[z * ChunkSize + x], key); }
                topDepth[z * ChunkSize + x] = pattern.depth(world, point, ground[z * ChunkSize + x]);
                hasTerrain = true;
            }
        }
    }
    if (!hasTerrain) { return {}; }
    if (world.surfaceSettings && world.surfaceSettings->undergroundBiome) {
        chunk.undergroundBiome = world.surfaceSettings->undergroundBiome;
        int lowest = maximumY;
        for (int z = 0; z < 4; ++z) {
            for (int x = 0; x < 4; ++x) {
                const int column = z * ChunkSize + x;
                if (!columns[column].present) { continue; }
                lowest = std::min(lowest, ground[column] - pattern.depth(world, origin + QPoint(x, z), ground[column], false));
            }
        }
        chunk.undergroundTop = lowest / 4 * 4;
    }

    auto &terrainSections = chunk.blocks;
    const auto fillBlock = [&](int column, int y) {
        const auto &cell = columns[column];
        const auto point = origin + QPoint(column % ChunkSize, column / ChunkSize);
        const int height = ground[column];
        const int subsurface = height - topDepth[column];
        auto base = columnBlock(cell, height, y, minimumY, pattern.bottomless());
        if (base != Block::Bedrock) {
            if (y <= subsurface) { base = pattern.subsurface(settings, point, y, height); }
            else if (y <= height) { base = pattern.topMaterial(cell, point, y, height, base); }
        }
        const int index = y - minimumY;
        terrainSections[index / ChunkSize][(index % ChunkSize) * ColumnCount + column] = separateResources
            ? base : pattern.resources(cell, base, point, y, subsurface);
    };
    if (prefilled && prefilled->filled) {
        terrainSections = std::move(prefilled->blocks);
        for (const auto entry : prefilled->deferredStone) { fillBlock(int(entry >> 16), int(entry & 0xffff) + minimumY); }
    } else {
        chunk.blocks.resize(lastSection - firstSection + 1);
        SurfacePattern::deferStoneDraws = fillOnly;
        for (int x = 0; x < ChunkSize; ++x) {
            for (int z = 0; z < ChunkSize; ++z) {
                const int column = z * ChunkSize + x;
                const auto &cell = columns[column];
                if (!cell.present || hasLayer(cell, Layer::Void)) { continue; }
                const int top = std::min(maximumY, std::max(ground[column] + 1, int(cell.water)));
                for (int y = minimumY; y <= top; ++y) {
                    SurfacePattern::stoneDrawDeferred = false;
                    fillBlock(column, y);
                    if (SurfacePattern::stoneDrawDeferred) { chunk.deferredStone.push_back(quint32(column) << 16 | quint32(y - minimumY)); }
                }
            }
        }
        SurfacePattern::deferStoneDraws = false;
        if (fillOnly) {
            chunk.filled = true;
            return chunk;
        }
    }
    if (surfaceObjects) {
        // WorldPainterChunkFactory: sugar cane at the water's edge, then the terrain's surface object, one column at a time.
        const int maxHeight = maximumY + 1;
        const int tileOffsetX = (chunkX & 7) << 4, tileOffsetZ = (chunkZ & 7) << 4;
        JavaRandom random(qint64(quint64(surfaceObjects->seed) + quint64(tileOffsetX * 3 + tileOffsetZ * 5)));
        auto &catalog = surfaceObjects->catalog;
        const auto blockIndex = [&](int column, int y) -> Block & {
            const int index = y - minimumY;
            return terrainSections[index / ChunkSize][(index % ChunkSize) * ColumnCount + column];
        };
        const auto adjacentWater = [&](QPoint point, QPoint step, int height) {
            const QPoint local((point.x() & 127) + step.x(), (point.y() & 127) + step.y());
            const auto neighbour = point + step;
            if (local.x() < 0 || local.x() > 127 || local.y() < 0 || local.y() > 127 || !world.contains(neighbour)) { return false; }
            const auto &cell = world.at(neighbour);
            return cell.water == height && !hasLayer(cell, Layer::Lava) && !hasLayer(cell, Layer::Frost) &&
                   int(std::floor(double(cell.height) + 0.5)) < height;
        };
        for (int x = 0; x < ChunkSize; ++x) {
            for (int z = 0; z < ChunkSize; ++z) {
                const int column = z * ChunkSize + x;
                const auto &cell = columns[column];
                if (!cell.present || hasLayer(cell, Layer::Void)) { continue; }
                const auto point = origin + QPoint(x, z);
                const int height = ground[column];
                const int water = cell.water;
                std::optional<RealisedPlant> object;
                if (water <= height) {
                    if (SurfaceObjects::growsSugarCane(cell.terrain) && surfaceObjects->objects.sugarCaneNoise(point.x(), point.y(), z) &&
                        (adjacentWater(point, {-1, 0}, height) || adjacentWater(point, {1, 0}, height) ||
                         adjacentWater(point, {0, -1}, height) || adjacentWater(point, {0, 1}, height))) {
                        const int below = height >= minimumY && height <= maximumY ? numericBlock(blockIndex(column, height), false, catalog).id : 0;
                        if (random.nextInt(5) > 0 && (below == 2 || below == 3 || below == 12 || below == 83)) {
                            object = surfaceObjects->objects.sugarCane(random.nextInt(3) + 1, surfaceObjects->plantsRandom);
                        }
                    }
                    if (!object) { object = surfaceObjects->objects.object(cell.terrain, point.x(), point.y(), 0, surfaceObjects->plantsRandom); }
                } else if (!hasLayer(cell, Layer::Lava)) {
                    object = surfaceObjects->objects.object(cell.terrain, point.x(), point.y(), water - height, surfaceObjects->plantsRandom);
                }
                if (!object) { continue; }
                const int y = height + 1;
                if (y < minimumY || y + object->height >= maxHeight) { continue; }
                for (int dy = 0; dy < object->height; ++dy) {
                    const auto material = object->material(dy);
                    auto &existing = blockIndex(column, y + dy);
                    if (existing == Block::Water) {
                        if (describeBlock(material).containsWater) { existing = catalog.add(material); }
                        else if (material.properties.contains("waterlogged")) { existing = catalog.add(withProperty(material, "waterlogged", "true")); }
                    } else {
                        existing = catalog.add(material);
                    }
                }
            }
        }
    }
    if (world.edges.roof != Boundary::None) {
        chunk.covered = true;
        auto &section = terrainSections.back();
        for (int column = 0; column < ColumnCount; ++column) {
            if (columns[column].present) { section[15 * ColumnCount + column] = boundaryBlock(world.edges.roof); }
        }
    }
    if (separateResources) {
        applyCustomTerrainLayers(world, chunk, pattern, origin, minimumY, maximumY, true);
        for (int i = 0; i < ColumnCount; ++i) {
            if (!columns[i].present || hasLayer(columns[i], Layer::Void)) { continue; }
            const auto point = origin + QPoint(i % ChunkSize, i / ChunkSize);
            const int subsurface = ground[i] - topDepth[i];
            for (int y = minimumY + !pattern.bottomless(); y <= std::min(maximumY, subsurface); ++y) {
                const int index = y - minimumY;
                auto &block = terrainSections[index / ChunkSize][(index % ChunkSize) * ColumnCount + i];
                block = pattern.resources(columns[i], block, point, y, subsurface);
            }
        }
        applyCustomTerrainLayers(world, chunk, pattern, origin, minimumY, maximumY, false);
    } else {
        applyCustomTerrainLayers(world, chunk, pattern, origin, minimumY, maximumY);
    }
    if (settings.includeCaverns) {
        const auto caverns = world.cavernSettings.value_or(CaveLayerSettings{});
        const auto chasms = world.chasmSettings.value_or(CaveLayerSettings{});
        for (auto layer : {Layer::Caverns, Layer::Chasms}) {
            const auto &caveSettings = layer == Layer::Caverns ? caverns : chasms;
            for (int column = 0; column < ColumnCount; ++column) {
                const auto point = origin + QPoint(column % ChunkSize, column / ChunkSize);
                carveCaveColumn(world, point, column, ground[column], columns[column], minimumY, maximumY,
                                layer, caveSettings, pattern, terrainSections);
            }
        }
    }

    const QPoint chest = world.spawn + QPoint(3, 3);
    const int chestY = key == Overworld && settings.starterChest && chunkBounds.contains(chest) && world.contains(chest)
        ? int(std::floor(double(world.at(chest).height) + 0.5)) + 1 : std::numeric_limits<int>::min();
    if (chestY >= minimumY && chestY <= maximumY) { chunk.blockEntities.push_back(starterChest(chest, chestY, referenceFormat, settings.edition)); }
    for (int section = firstSection; section <= lastSection; ++section) {
        auto &states = terrainSections[section - firstSection];
        if (chestY >= minimumY && floorDiv(chestY, ChunkSize) == section) {
            const auto local = chest - origin;
            states[(chestY - section * ChunkSize) * ColumnCount + local.y() * ChunkSize + local.x()] = Block::Chest;
        }
    }
    return chunk;
}

class BorderTerrain {
public:
    explicit BorderTerrain(qint64 seed)
        : floor_(seed), sand_(qint64(quint64(seed) + 26796036)), clay_(qint64(quint64(seed) + 161603308)) {}

    int floor(QPoint point, int level) const {
        const int base = std::max(level - 20, 0);
        const int variation = std::min(15, (level - base) / 2);
        return int(std::floor(base + (floor_.sample(point.x() / 32.771f, point.y() / 32.771f) + 0.5f) * variation + 0.5));
    }

    Block beach(QPoint point, int y) const {
        static const float clayThreshold = perlinThreshold(40);
        static const float sandThreshold = perlinThreshold(400) * 1.5f;
        static const float gravelThreshold = perlinThreshold(200) * 1.5f;
        const float x = point.x() / 16.411f, z = point.y() / 16.411f, height = y / 16.411f;
        if (clay_.sample(x, z, height) >= clayThreshold) { return Block::Clay; }
        const float sand = sand_.sample(point.x() / 131.101f, point.y() / 131.101f, height) + sand_.sample(x, z, height) / 2;
        if (sand >= sandThreshold) { return Block::Sand; }
        if (-sand >= gravelThreshold) { return Block::Gravel; }
        return Block::Grass;
    }

private:
    PerlinNoise floor_, sand_, clay_;
};

// A Custom Cave/Tunnel layer in Floating Dimension mode with the dimension that holds its islands.
struct FloatingIslands {
    const TunnelLayer *layer;
    const World *floor;
    std::unique_ptr<TunnelHelper> helper;
    std::unique_ptr<SurfacePattern> pattern;
    std::unique_ptr<SurfaceObjects> objects;
    qint64 seed;
};

// FloatingLayerExporter.render (a first pass exporter): the islands of one chunk, built from the floating dimension's
// terrain down to the layer's bottom level, with the surface objects of their terrain.
void renderFloating(RenderedChunk &chunk, int chunkX, int chunkZ, const World &outer, const FloatingIslands &islands,
                    const ExportSettings &settings, BlockCatalog &catalog, JavaRandom &plantsRandom) {
    if (chunk.blocks.empty()) { return; }
    const auto &layer = *islands.layer;
    const auto &floor = *islands.floor;
    const auto &pattern = *islands.pattern;
    const int minimumY = chunk.firstSection * ChunkSize;
    const int maxY = (chunk.firstSection + int(chunk.blocks.size())) * ChunkSize - 1;
    const int maxHeight = maxY + 1;
    const bool bedrock = !pattern.bottomless();
    const int minZ = bedrock ? minimumY + 1 : minimumY;
    const auto block = [&](int x, int y, int z) -> Block & {
        const int index = y - minimumY;
        return chunk.blocks[index / ChunkSize][(index % ChunkSize) * ChunkColumns + z * ChunkSize + x];
    };
    const int tileOffsetX = (chunkX & 7) << 4, tileOffsetZ = (chunkZ & 7) << 4;
    JavaRandom random(qint64(quint64(islands.seed) + quint64(tileOffsetX * 3 + tileOffsetZ * 5)));
    // Dimension.getIntHeightAt with Integer.MAX_VALUE for missing tiles, which NotPresentBlock does not affect.
    const auto floorHeight = [&](QPoint point) {
        if (!floor.bounds.contains(point)) { return std::numeric_limits<int>::max(); }
        const auto &cell = floor.at(point);
        if (!cell.present && !cell.hasHiddenHeightSample) { return std::numeric_limits<int>::max(); }
        return javaRound(cell.height);
    };
    const auto adjacentWater = [&](QPoint point, QPoint step, int height) {
        const QPoint local((point.x() & 127) + step.x(), (point.y() & 127) + step.y());
        const auto neighbour = point + step;
        if (local.x() < 0 || local.x() > 127 || local.y() < 0 || local.y() > 127 || !floor.bounds.contains(neighbour)) { return false; }
        const auto &cell = floor.at(neighbour);
        return cell.water == height && !hasLayer(cell, Layer::Lava) && !hasLayer(cell, Layer::Frost) && javaRound(cell.height) < height;
    };
    // FloatingLayerExporter.applyBiomes. Java passes the column's chunk coordinates where the floating dimension's
    // world coordinates belong, so the height, top layer depth and biome come from that point near the origin.
    const bool applyBiomes = settings.edition <= ExportSettings::Edition::Java115 && (layer.applyBiomesBelowGround || layer.applyBiomesAboveGround);
    const auto floatingBiomes = [&](int x, int z, int bottom) {
        const QPoint origin(x, z);
        const bool known = floor.bounds.contains(origin) && (floor.at(origin).present || floor.at(origin).hasHiddenHeightSample);
        const int height = known ? javaRound(floor.at(origin).height) : std::numeric_limits<int>::min();
        const int topLayerStart = height - pattern.depth(floor, origin, height, false);
        Biome surfaceBiome = Biome::Plains;
        if (known) { surfaceBiome = resolvedBiome(floor, floor.at(origin), height, DimensionKey{}); }
        const auto set = [&](int y, Biome biome) {
            const int section = floorDiv(y, ChunkSize) - chunk.firstSection;
            if (section < 0 || section >= int(chunk.blocks.size())) { return; }
            setSectionBiome(chunk, section, ((y & 15) / 4) * 16 + (z / 4) * 4 + x / 4, biome);
        };
        if (layer.applyBiomesBelowGround) {
            const Biome underground = floor.surfaceSettings && floor.surfaceSettings->undergroundBiome ? *floor.surfaceSettings->undergroundBiome : surfaceBiome;
            for (int y = bottom; y < topLayerStart; ++y) { set(y, underground); }
        }
        const int surfaceBiomeHeight = layer.applyBiomesAboveGround ? layer.biomeHeightAboveGround : 0;
        if (surfaceBiomeHeight > 0) {
            const int top = int(std::min<qint64>(qint64(height) + surfaceBiomeHeight, maxHeight));
            for (int y = topLayerStart; y < top; ++y) { set(y, surfaceBiome); }
        }
    };
    for (int x = 0; x < ChunkSize; ++x) {
        for (int z = 0; z < ChunkSize; ++z) {
            const QPoint point(chunkX * ChunkSize + x, chunkZ * ChunkSize + z);
            if (!islands.helper->distances().set(point.x(), point.y())) { continue; }
            if (!floor.bounds.contains(point)) { continue; }
            const auto &cell = floor.at(point);
            if (hasLayer(cell, Layer::Void)) { continue; }
            const int height = javaRound(cell.height);
            const int floorLevel = islands.helper->floorLevel(point.x(), point.y(), height, minZ, maxY);
            const int bottom = islands.helper->bottomLevel(point.x(), point.y(), minZ, maxY, floorLevel);
            const int water = cell.water;
            const bool underWater = water > height;
            const bool lava = underWater && hasLayer(cell, Layer::Lava);
            int subsurfaceMax = height - pattern.depth(floor, point, height, false);
            if (floor.surfaceSettings && floor.surfaceSettings->coverSteepTerrain) {
                for (const auto step : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
                    subsurfaceMax = std::min(subsurfaceMax, floorHeight(point + step));
                }
            }
            // WorldPainterChunkFactory.applySubSurface and applyTopLayer from the bottom level.
            const int lowest = std::max(minimumY + (bedrock ? 1 : 0), bottom);
            for (int y = lowest; y <= std::min(subsurfaceMax, maxY); ++y) { block(x, y, z) = pattern.subsurface(settings, point, y, height); }
            const int top = std::min(std::max(height, water), maxY);
            for (int y = std::max(subsurfaceMax + 1, lowest); y <= top; ++y) {
                if (y <= height) {
                    const Block base = y == height && hasLayer(cell, Layer::Sand) ? Block::Sand : terrainBlock(cell.terrain);
                    block(x, y, z) = pattern.topMaterial(cell, point, y, height, base);
                } else if (y <= water) {
                    block(x, y, z) = lava ? Block::Lava : Block::Water;
                }
            }
            if (applyBiomes) { floatingBiomes(x, z, bottom); }
            std::optional<RealisedPlant> object;
            if (!underWater) {
                if (SurfaceObjects::growsSugarCane(cell.terrain) && islands.objects->sugarCaneNoise(point.x(), point.y(), z) &&
                    (adjacentWater(point, {-1, 0}, height) || adjacentWater(point, {1, 0}, height) ||
                     adjacentWater(point, {0, -1}, height) || adjacentWater(point, {0, 1}, height))) {
                    const int below = height >= minimumY && height <= maxY ? numericBlock(block(x, height, z), false, catalog).id : 0;
                    if (random.nextInt(5) > 0 && (below == 2 || below == 3 || below == 12 || below == 83)) {
                        object = islands.objects->sugarCane(random.nextInt(3) + 1, plantsRandom);
                    }
                }
                if (!object) { object = islands.objects->object(cell.terrain, point.x(), point.y(), 0, plantsRandom); }
            } else if (!lava) {
                object = islands.objects->object(cell.terrain, point.x(), point.y(), water - height, plantsRandom);
            }
            if (!object) { continue; }
            // WorldPainterChunkFactory.renderObject.
            const int y = height + 1;
            if (y < minimumY || y + object->height >= maxHeight) { continue; }
            for (int dy = 0; dy < object->height; ++dy) {
                const auto material = object->material(dy);
                auto &existing = block(x, y + dy, z);
                if (existing == Block::Water) {
                    if (describeBlock(material).containsWater) { existing = catalog.add(material); }
                    else if (material.properties.contains("waterlogged")) { existing = catalog.add(withProperty(material, "waterlogged", "true")); }
                } else {
                    existing = catalog.add(material);
                }
            }
        }
    }
    // FloatingLayerExporter.render then applies the floating dimension's first pass layers (Ground Cover) to the whole
    // chunk, measured against the floating dimension's heights.
    if (!pattern.groundCover().empty()) {
        const auto surfaceGround = chunk.ground;
        const QPoint origin(chunkX * ChunkSize, chunkZ * ChunkSize);
        for (int column = 0; column < ChunkColumns; ++column) {
            const QPoint point = origin + QPoint(column % ChunkSize, column / ChunkSize);
            const bool known = floor.bounds.contains(point) && (floor.at(point).present || floor.at(point).hasHiddenHeightSample);
            chunk.ground[column] = known ? javaRound(floor.at(point).height) : std::numeric_limits<int>::min();
        }
        for (const auto &cover : pattern.groundCover()) { applyGroundCover(floor, chunk, cover, catalog, origin, minimumY, maxY); }
        chunk.ground = surfaceGround;
    }
    Q_UNUSED(outer)
}

RenderedChunk renderEdge(const World &world, int chunkX, int chunkZ, const ExportSettings &settings, DimensionKey key,
                         const SurfacePattern &pattern, const BorderTerrain &terrain, bool wall) {
    const auto range = exportRange(world, settings.edition, key);
    const int minimum = range.minY;
    const int maximum = range.maxY;
    const Border border = world.edges.border;
    const bool solid = wall || border == Border::Barrier;
    const bool fluid = !wall && (border == Border::Water || border == Border::Lava);
    const Biome biome = wall ? Biome::Plains : key == Nether ? Biome::NetherWastes : key == End ? Biome::TheEnd :
        border == Border::Water ? Biome::Ocean :
        (border == Border::Void || border == Border::Barrier) && settings.edition < Edition::Java112 ? Biome::TheVoid : Biome::Plains;
    const int level = std::min(world.edges.level, maximum);
    RenderedChunk chunk{.firstSection = minimum / ChunkSize, .covered = solid || world.edges.roof != Boundary::None};
    chunk.blocks.resize((maximum - minimum + 1) / ChunkSize);
    chunk.columns.fill(Cell{.water = qint16(fluid ? level : minimum), .biome = biome,
                            .layers = quint8(!solid && !fluid ? Layer::Void : Layer{})});
    if (solid) {
        const auto block = wall ? boundaryBlock(world.edges.wall) : Block::Barrier;
        for (auto &section : chunk.blocks) { section.fill(block); }
    } else if (fluid) {
        const auto liquid = border == Border::Water ? Block::Water : Block::Lava;
        for (int i = 0; i < ChunkColumns; ++i) {
            const int column = (i % ChunkSize) * ChunkSize + i / ChunkSize;
            const QPoint point(chunkX * ChunkSize + i / ChunkSize, chunkZ * ChunkSize + i % ChunkSize);
            const int floor = terrain.floor(point, world.edges.level);
            const int subfloor = floor - pattern.depth(world, point, floor, false);
            chunk.ground[column] = floor;
            for (int y = minimum; y <= std::min(maximum, std::max(floor, level)); ++y) {
                Block block;
                if (y == minimum && !pattern.bottomless()) { block = Block::Bedrock; }
                else if (y <= subfloor) { block = pattern.subsurface(settings, point, y, floor); }
                else if (y <= floor) { block = terrain.beach(point, y); }
                else { block = liquid; }
                chunk.blocks[(y - minimum) / ChunkSize][(y & 15) * ChunkColumns + column] =
                    pattern.resources(chunk.columns[column], block, point, y, subfloor);
            }
        }
    }
    if (!wall && world.edges.roof != Boundary::None) {
        std::fill_n(chunk.blocks.back().begin() + 15 * ChunkColumns, ChunkColumns, boundaryBlock(world.edges.roof));
    }
    return chunk;
}

void mergeCeiling(RenderedChunk &ground, const RenderedChunk &ceiling, const World &roof, bool skipBedrockFloor) {
    if (ceiling.blocks.empty()) { return; }
    if (ground.blocks.empty()) {
        ground.firstSection = ceiling.firstSection;
        ground.blocks.resize(ceiling.blocks.size());
        for (auto &column : ground.columns) { column.present = false; }
    }
    const int minimum = ground.firstSection * ChunkSize;
    const int maximum = minimum + int(ground.blocks.size()) * ChunkSize - 1;
    const int roofTop = std::clamp(roof.ceilingHeight.value_or(maximum + 1), minimum + 1, maximum + 1) - 1;
    const bool preserveBedrockRoof = !roof.surfaceSettings || !roof.surfaceSettings->bottomless;
    const auto at = [minimum](const RenderedChunk &chunk, int y, int column) {
        return chunk.blocks[(y - minimum) / ChunkSize][(y & 15) * ChunkColumns + column];
    };
    for (int y = minimum + int(skipBedrockFloor); y <= roofTop; ++y) {
        const int reverseY = roofTop + minimum - y;
        auto &destination = ground.blocks[(y - minimum) / ChunkSize];
        for (int column = 0; column < ChunkColumns; ++column) {
            const auto upper = at(ceiling, reverseY, column);
            auto &lower = destination[(y & 15) * ChunkColumns + column];
            if ((preserveBedrockRoof && y == roofTop) || (lower == Block::Air ? upper != Block::Air :
                (!solidForFluids(lower) && solidForFluids(upper)))) {
                lower = upper;
            }
        }
    }
}

// Covered grass becomes dirt and grass under snow becomes snowy, like WorldPainter's post-processing. Only reads and
// writes the chunk itself, and does nothing the second time.
void finishGrass(RenderedChunk &chunk, const BlockCatalog &catalog) {
    if (std::exchange(chunk.grassFinished, true)) { return; }
    for (int section = 0; section < int(chunk.blocks.size()); ++section) {
        for (int i = 0; i < int(chunk.blocks[section].size()); ++i) {
            auto &block = chunk.blocks[section][i];
            if (block != Block::Grass) { continue; }
            const int aboveIndex = i + ChunkColumns;
            const bool nextSection = aboveIndex >= int(chunk.blocks[section].size());
            if (nextSection && section + 1 == int(chunk.blocks.size())) { continue; }
            const Block above = chunk.blocks[section + int(nextSection)][aboveIndex % (ChunkSize * ChunkColumns)];
            if (containsWater(above) || (above >= Block::Count && catalog.containsWater(above)) || above == Block::Ice ||
                opacity(above, catalog) == 15) {
                block = Block::Dirt;
            } else if (snowThickness(above)) {
                block = Block::SnowyGrass;
            }
        }
    }
}

// Runs work(0) .. work(count - 1) on all cores. Background work (filling the next region, encoding the previous one)
// runs at utility priority so it yields to the thread doing the stages that must stay in order.
template <class Work>
void parallelFor(int count, Work &&work, bool background = false) {
    const int threads = std::max(1, std::min(count, int(std::thread::hardware_concurrency())));
    if (threads <= 1) {
        for (int i = 0; i < count; ++i) { work(i); }
        return;
    }
    std::atomic<int> next{0};
    std::exception_ptr failure;
    std::mutex failureLock;
    std::vector<std::thread> pool;
    pool.reserve(threads);
    for (int t = 0; t < threads; ++t) {
        pool.emplace_back([&] {
#ifdef __APPLE__
            if (background) { pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0); }
#endif
            for (int i = next++; i < count; i = next++) {
                try {
                    work(i);
                } catch (...) {
                    std::lock_guard guard(failureLock);
                    if (!failure) { failure = std::current_exception(); }
                }
            }
        });
    }
    for (auto &thread : pool) { thread.join(); }
    if (failure) { std::rethrow_exception(failure); }
}

// WorldPainter's leaf distance pass: every leaf block gets the distance to the nearest log through other leaves, capped
// at 7, over the region and its ring of neighbouring chunks (the chunks Java's per-region world holds). The result is the
// fixed point of Java's repeated passes, computed here as a breadth-first search from the leaves next to a log.
void calculateLeafDistances(RenderCache &chunks, QRect area, BlockCatalog &catalog) {
    enum : quint8 { Known = 1, Leaf = 2, Sustains = 4 };
    const auto classify = [&](Block block) -> quint8 {
        quint8 entry = Known;
        if (block >= Block::Count) {
            const auto &material = catalog.material(block);
            const auto name = QStringView(material.id).mid(material.id.indexOf(':') + 1);
            if (name.endsWith(u"_leaves")) { entry |= Leaf; }
            if (name.endsWith(u"_log") || name.endsWith(u"_wood") || name == u"crimson_hyphae" || name == u"crimson_stem" ||
                name == u"warped_hyphae" || name == u"warped_stem") { entry |= Sustains; }
        } else if (block == Block::OakLog) {
            entry |= Sustains;
        }
        return entry;
    };
    struct Position { int x, z, y; };
    std::vector<std::pair<int, int>> coordinates;
    for (int cx = area.left(); cx <= area.right(); ++cx) {
        for (int cz = area.top(); cz <= area.bottom(); ++cz) {
            const auto found = chunks.find({cx, cz});
            if (found != chunks.end() && !found->second.blocks.empty()) { coordinates.emplace_back(cx, cz); }
        }
    }
    // Classify every block type once, then scan the chunks in parallel for leaves.
    std::vector<quint8> traits(std::size_t(int(Block::Count) + catalog.count()));
    for (std::size_t at = 0; at < traits.size(); ++at) { traits[at] = classify(Block(at)); }
    std::vector<std::vector<Position>> found(coordinates.size());
    parallelFor(int(coordinates.size()), [&](int index) {
        const auto [cx, cz] = coordinates[std::size_t(index)];
        const auto &chunk = chunks.at({cx, cz});
        auto &leaves = found[std::size_t(index)];
        for (int section = 0; section < int(chunk.blocks.size()); ++section) {
            const auto &blocks = chunk.blocks[std::size_t(section)];
            for (int i = 0; i < int(blocks.size()); ++i) {
                const auto at = std::size_t(blocks[std::size_t(i)]);
                if (at >= traits.size() || !(traits[at] & Leaf)) { continue; }
                leaves.push_back({cx * ChunkSize + (i & 15), cz * ChunkSize + ((i >> 4) & 15),
                                  (chunk.firstSection + section) * ChunkSize + (i >> 8)});
            }
        }
    });
    std::vector<Position> queue;
    for (auto &leaves : found) { queue.insert(queue.end(), leaves.begin(), leaves.end()); }
    if (queue.empty()) { return; }
    const auto traitsOf = [&](Block block) {
        const auto at = std::size_t(block);
        return at < traits.size() ? traits[at] : classify(block);
    };
    std::unordered_map<qint64, quint8> distance;
    distance.reserve(queue.size() * 2);
    const auto key = [](int x, int z, int y) { return (qint64(x + 0x100000) << 42) | (qint64(z + 0x100000) << 21) | qint64(y + 0x1000); };
    for (const auto &leaf : queue) { distance.emplace(key(leaf.x, leaf.z, leaf.y), 7); }
    const auto inArea = [&](int x, int z) { return area.contains(floorDiv(x, ChunkSize), floorDiv(z, ChunkSize)); };
    constexpr std::array<std::array<int, 3>, 6> steps{{{0, 1, 0}, {-1, 0, 0}, {0, 0, -1}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}}};
    std::vector<Position> frontier;
    for (const auto &leaf : queue) {
        for (const auto &[dx, dz, dy] : steps) {
            const int x = leaf.x + dx, z = leaf.z + dz;
            if (inArea(x, z) && (traitsOf(blockAt(chunks, x, z, leaf.y + dy)) & Sustains)) {
                distance[key(leaf.x, leaf.z, leaf.y)] = 1;
                frontier.push_back(leaf);
                break;
            }
        }
    }
    for (quint8 level = 1; level < 7 && !frontier.empty(); ++level) {
        std::vector<Position> next;
        for (const auto &leaf : frontier) {
            for (const auto &[dx, dz, dy] : steps) {
                const auto entry = distance.find(key(leaf.x + dx, leaf.z + dz, leaf.y + dy));
                if (entry == distance.end() || entry->second <= level + 1) { continue; }
                entry->second = level + 1;
                next.push_back({leaf.x + dx, leaf.z + dz, leaf.y + dy});
            }
        }
        frontier = std::move(next);
    }
    std::map<std::pair<Block, int>, Block> withDistance;
    for (const auto &leaf : queue) {
        auto *block = blockForEditing(chunks, leaf.x, leaf.z, leaf.y);
        const int value = distance[key(leaf.x, leaf.z, leaf.y)];
        auto [cached, added] = withDistance.try_emplace({*block, value});
        if (added) {
            auto material = catalog.material(*block);
            const auto text = QString::number(value);
            if (material.properties.value("distance") == text) { cached->second = *block; }
            else {
                material.properties.insert("distance", text);
                cached->second = catalog.add(material);
            }
        }
        *block = cached->second;
    }
}


QByteArray chunkData(RenderedChunk &chunk, int chunkX, int chunkZ, qint64 now, const ExportSettings &settings, const BlockCatalog &catalog,
                     const ChunkLight &lighting = {}, std::vector<int> *writtenSections = nullptr) {
    if (chunk.blocks.empty()) { return {}; }
    if (!settings.firstPassesOnly) { finishGrass(chunk, catalog); }
    // Chunks that a fixup may read back keep their entities and ticks, so copy rather than move them.
    auto blockEntities = chunk.blockEntities;
    if (chunk.reread) {
        for (std::size_t i = 0; i < std::min(chunk.diskBlockEntities, blockEntities.size()); ++i) { applyJavaReread(blockEntities[i]); }
    }
    if (usesOldBuildHeight(settings.edition)) {
        auto entities = chunk.entities;
        if (chunk.reread) {
            for (std::size_t i = 0; i < std::min(chunk.diskEntities, entities.size()); ++i) { applyJavaReread(entities[i]); }
        }
        return legacyChunkData(chunkX, chunkZ, settings.edition, now, chunk.columns, chunk.ground, chunk.blocks,
                              std::move(blockEntities), chunk.covered, chunk.undergroundBiome, chunk.undergroundTop, catalog, lighting,
                              chunk.caveBiomes, Tag::List(chunk.fluidTicks),
                              chunk.reread ? &chunk.diskSections : nullptr, std::move(entities), chunk.populate);
    }
    const int firstSection = chunk.firstSection;
    const bool referenceFormat = usesWorldPainterCodec(settings);
    constexpr int ColumnCount = ChunkColumns;
    std::array<int, ColumnCount> surfaceHeight{};
    std::array<int, ColumnCount> motionHeight{};
    std::array<int, ColumnCount> motionNoLeaves{};
    std::array<int, ColumnCount> floorHeight{};
    Tag::List sections;
    Tag::List postProcessing;
    std::array<Biome, 64> climates;
    for (int i = 0; i < 64; ++i) {
        const int row = i / 4 % 4 * 4, col = i % 4 * 4;
        climates[i] = referenceFormat ? quartBiome(chunk.columns, col, row) : chunk.columns[(row + 2) * ChunkSize + col + 2].biome;
    }
    for (int section = firstSection; section < firstSection + int(chunk.blocks.size()); ++section) {
        const auto &states = chunk.blocks[section - firstSection];
        for (int y = 0; y < ChunkSize; ++y) {
            const int height = (section - firstSection) * ChunkSize + y + 1;
            for (int column = 0; column < ColumnCount; ++column) {
                const auto block = states[y * ColumnCount + column];
                if (block == Block::Air) { continue; }
                surfaceHeight[column] = height;
                const auto info = block >= Block::Count ? catalog.info(block) : TerrainMaterialInfo{};
                if (snowThickness(block) || block == Block::BrownMushroom || (isLichen(block) && !waterlogged(block)) ||
                    (info.veryInsubstantial && !info.watery)) { continue; }
                motionHeight[column] = height;
                if (block != Block::OakLeaves && !info.leaf) { motionNoLeaves[column] = height; }
                if (!containsWater(block) && block != Block::Lava && !info.watery) { floorHeight[column] = height; }
            }
        }
        const auto *light = lighting.sections.empty() ? nullptr : &lighting.sections[section - firstSection];
        const bool hasBlocks = std::any_of(states.begin(), states.end(), [](Block block) { return block != Block::Air; });
        auto sectionBiomes = climates;
        if (chunk.undergroundBiome) {
            const int quartLayers = std::clamp((chunk.undergroundTop - section * ChunkSize) / 4, 0, 4);
            std::fill_n(sectionBiomes.begin(), quartLayers * 16, *chunk.undergroundBiome);
        }
        if (!chunk.caveBiomes.empty()) {
            const auto &caves = chunk.caveBiomes[section - firstSection];
            for (std::size_t i = 0; i < caves.size(); ++i) {
                if (caves[i] != Biome::None) { sectionBiomes[i] = caves[i]; }
            }
        }
        for (auto &biome : sectionBiomes) { biome = namedBiome(biome); }
        const bool hasBiomes = std::any_of(sectionBiomes.begin(), sectionBiomes.end(), [](Biome biome) { return biome != Biome::Plains; });
        // A section that a fixup adds to a chunk read back from disk has no biomes (MC118AnvilChunk.Section(level)).
        const bool addedSection = referenceFormat && chunk.reread &&
            std::find(chunk.diskSections.cbegin(), chunk.diskSections.cend(), section) == chunk.diskSections.cend();
        if (addedSection) {
            if (hasBlocks) {
                auto blocksTag = palette<Block, int(Block::Count)>(states, 4, Type::Compound, true,
                    [&](Block block) { return catalog.state(block, referenceFormat); });
                sections.push_back(ordered({{"block_states", std::move(blocksTag)}, {"Y", byte(section)}}));
                // Light that a fixup set in the new section (MC118AnvilChunk.Section.toNBT).
                if (light && !light->sky.isEmpty()) {
                    sections.back().fields["SkyLight"] = byteArray(light->sky);
                    sections.back().keyOrder.insert(1, "SkyLight");
                }
                if (light && !light->block.isEmpty()) {
                    sections.back().fields["BlockLight"] = byteArray(light->block);
                    sections.back().keyOrder.insert(sections.back().keyOrder.size() - 1, "BlockLight");
                }
                if (writtenSections) { writtenSections->push_back(section); }
            }
            postProcessing.push_back(list(Type::Short));
            continue;
        }
        if (!referenceFormat || hasBlocks || hasBiomes || (light && (!light->sky.isEmpty() || !light->block.isEmpty()))) {
            if (writtenSections) { writtenSections->push_back(section); }
            auto blocksTag = palette<Block, int(Block::Count)>(states, 4, Type::Compound, referenceFormat && hasBlocks,
                [&](Block block) { return catalog.state(block, referenceFormat); });
            const bool mixed = referenceFormat && section - firstSection < int(chunk.mixedBiomes.size()) &&
                               chunk.mixedBiomes[section - firstSection] == 2;
            auto biomeTag = palette<Biome, BiomeSlots>(sectionBiomes, 1, Type::String, referenceFormat,
                                                      [](Biome biome) { return string(modernBiomeName(biome)); }, false, mixed);
            if (referenceFormat) {
                sections.push_back(ordered({{"block_states", std::move(blocksTag)}, {"biomes", std::move(biomeTag)},
                                            {"Y", byte(section)}}));
            } else {
                sections.push_back(compound({{"Y", byte(section)}, {"block_states", std::move(blocksTag)},
                                             {"biomes", std::move(biomeTag)}}));
            }
            if (light && !light->sky.isEmpty()) {
                sections.back().fields["SkyLight"] = byteArray(light->sky);
                if (referenceFormat) { sections.back().keyOrder.insert(1, "SkyLight"); }
            }
            if (light && !light->block.isEmpty()) {
                sections.back().fields["BlockLight"] = byteArray(light->block);
                if (referenceFormat) { sections.back().keyOrder.push_back("BlockLight"); }
            }
            if (referenceFormat && chunk.reread) { sections.back().keyOrder = javaRereadOrder(sections.back().keyOrder); }
        }
        postProcessing.push_back(list(Type::Short));
    }
    if (referenceFormat) {
        auto root = ordered({
            {"Status", string(chunk.populate ? "liquid_carvers" : "full")}, {"isLightOn", byte(1)}, {"block_entities", list(Type::Compound, std::move(blockEntities))},
            {"zPos", integer(chunkZ)}, {"yPos", integer(firstSection)}, {"LastUpdate", longInt(0)},
            {"InhabitedTime", longInt(0)}, {"xPos", integer(chunkX)}, {"DataVersion", integer(DataVersion118)},
            {"Heightmaps", compound({})}, {"fluid_ticks", list(Type::Compound, chunk.fluidTicks)},
            {"sections", list(Type::Compound, std::move(sections))}
        });
        if (chunk.reread) { root.keyOrder = javaRereadOrder(root.keyOrder); }
        return zip(write(root));
    }
    return zip(write(compound({
        {"DataVersion", integer(settings.edition == ExportSettings::Edition::Java261 ? DataVersion261 : DataVersion12111)}, {"xPos", integer(chunkX)}, {"zPos", integer(chunkZ)},
        {"yPos", integer(firstSection)}, {"Status", string(id(chunk.populate ? "liquid_carvers" : "full"))}, {"InhabitedTime", longInt(0)},
        {"LastUpdate", longInt(0)}, {"isLightOn", byte(!lighting.sections.empty())}, {"sections", list(Type::Compound, std::move(sections))},
        {"Heightmaps", compound({{"WORLD_SURFACE", longArray(pack(surfaceHeight, 9))},
                                 {"MOTION_BLOCKING", longArray(pack(motionHeight, 9))},
                                 {"MOTION_BLOCKING_NO_LEAVES", longArray(pack(motionNoLeaves, 9))},
                                 {"OCEAN_FLOOR", longArray(pack(floorHeight, 9))}})},
        {"PostProcessing", list(Type::List, std::move(postProcessing))}, {"block_ticks", list(Type::Compound)},
        {"fluid_ticks", list(Type::Compound, chunk.fluidTicks)}, {"block_entities", list(Type::Compound, std::move(blockEntities))},
        {"structures", compound({{"starts", compound({})}, {"References", compound({})}})}
    })));
}

// MC118AnvilChunk's ENTITIES data: the chunk in the entities region files, written only when the chunk has entities.
// Its compound is a HashMap filled with Entities, DataVersion and Position; a fixup that read it back keeps Java's
// reread order.
QByteArray entityChunkData(const RenderedChunk &chunk, int chunkX, int chunkZ, const ExportSettings &settings) {
    if (chunk.entities.empty() || usesOldBuildHeight(settings.edition)) { return {}; }
    auto entities = chunk.entities;
    const bool reread = chunk.reread && chunk.diskEntities > 0;
    if (reread) {
        for (std::size_t i = 0; i < std::min(chunk.diskEntities, entities.size()); ++i) { applyJavaReread(entities[i]); }
    }
    const bool referenceFormat = usesWorldPainterCodec(settings);
    const int version = referenceFormat ? DataVersion118 : settings.edition == ExportSettings::Edition::Java261 ? DataVersion261 : DataVersion12111;
    auto root = compound({{"Entities", list(Type::Compound, std::move(entities))}, {"DataVersion", integer(version)},
                          {"Position", intArray({chunkX, chunkZ})}});
    root.keyOrder = javaIterationOrder({"Entities", "DataVersion", "Position"}, 16);
    if (reread) { root.keyOrder = javaRereadOrder(root.keyOrder); }
    return zip(write(root));
}

struct FlatBorder {
    Biome biome = Biome::Plains;
    bool features = false;
    std::vector<std::pair<QString, int>> layers;
};

FlatBorder endlessBorder(const World &world, DimensionKey key, Edition edition) {
    const auto range = exportRange(world, edition, key);
    const int minimum = range.minY;
    const int maximum = range.maxY;
    const auto border = world.edges.border;
    const auto roof = world.edges.roof;
    const bool floor = !world.surfaceSettings || !world.surfaceSettings->bottomless;
    FlatBorder preset;
    const auto add = [&](const char *block, int thickness) {
        if (thickness > 0) { preset.layers.emplace_back(id(block), thickness); }
    };
    if (border == Border::EndlessVoid) {
        add("air", 1);
        if (edition < Edition::Java112) { preset.biome = Biome::TheVoid; }
    } else if (border == Border::EndlessBarrier) {
        add("barrier", maximum - minimum + 1 - int(roof == Boundary::Bedrock));
        if (roof == Boundary::Bedrock) { add("bedrock", 1); }
        if (edition < Edition::Java112) { preset.biome = Biome::TheVoid; }
    } else {
        const int borderHeight = std::clamp(world.edges.level, minimum, maximum) - minimum + 1;
        const int fluid = std::clamp(borderHeight / 2, 1, 20);
        const int deep = minimum < 0 ? std::clamp(borderHeight - fluid - int(floor) - 5, 0, 64 - int(floor)) : 0;
        const int stone = std::max(borderHeight - fluid - deep - int(floor) - 5, 0);
        const int dirt = std::max(borderHeight - fluid - deep - stone - int(floor), 0);
        if (floor) { add("bedrock", 1); }
        add("deepslate", deep);
        add("stone", stone);
        add("dirt", dirt);
        add(border == Border::EndlessWater ? "water" : "lava", fluid);
        if (border == Border::EndlessWater) { preset.biome = Biome::Ocean; }
        preset.features = key == Overworld;
    }
    if (roof != Boundary::None && border != Border::EndlessBarrier) {
        int height = 0;
        for (const auto &layer : preset.layers) { height += layer.second; }
        add("air", maximum - minimum - height);
        add(blocks[int(boundaryBlock(roof))], 1);
    }
    if (key == Nether) { preset.biome = Biome::NetherWastes; }
    if (key == End) { preset.biome = Biome::TheEnd; }
    return preset;
}

Tag flatGeneratorOptions(const FlatBorder &preset, Edition edition) {
    if (edition >= Edition::Java112) {
        QStringList layers;
        for (const auto &[block, height] : preset.layers) {
            layers.push_back(height == 1 ? block : QString::number(height) + u'*' + block);
        }
        const auto structures = preset.features ? "oceanmonument,biome_1,decoration,mineshaft,dungeon" : "";
        return string(QStringLiteral("3;%1;%2;%3").arg(layers.join(u','), QString::number(legacyBiome(preset.biome)), structures));
    }
    Tag::List layers;
    for (const auto &[block, height] : preset.layers) {
        auto thickness = integer(height);
        if (edition == Edition::Java115) { thickness.type = Type::Short; }
        layers.push_back(ordered({{"block", string(block)}, {"height", thickness}}));
    }
    const auto biome = string(id(biomes[int(preset.biome)]));
    if (edition == Edition::Java115) {
        const auto structures = preset.features ? ordered({{"oceanmonument", compound({})}, {"biome_1", compound({})},
            {"decoration", compound({})}, {"mineshaft", compound({})}, {"dungeon", compound({})}}) : compound({});
        return ordered({{"layers", list(Type::Compound, std::move(layers))}, {"structures", structures}, {"biome", biome}});
    }
    return ordered({{"layers", list(Type::Compound, std::move(layers))},
                    {"structures", ordered({{"structures", compound({})}, {"stronghold", compound({})}})},
                    {"features", byte(preset.features)}, {"lakes", byte(0)}, {"biome", biome}});
}

#include "data/superflat_biomes.inc"

// SuperflatPreset.toMinecraft1_12_2, toMinecraft1_15_2 and toMinecraft1_18_0 for a preset from the project.
Tag superflatOptions(const SuperflatSettings &preset, Edition edition) {
    if (edition >= Edition::Java112) {
        QStringList layers, structures;
        for (const auto &[block, thickness] : preset.layers) { layers.push_back(thickness == 1 ? block : QString::number(thickness) + u'*' + block); }
        for (const auto &[name, attributes] : preset.structures) {
            QStringList values;
            for (const auto &[key, value] : attributes) { values.push_back(key + u'=' + value); }
            structures.push_back(values.isEmpty() ? name : name + u'(' + values.join(u' ') + u')');
        }
        return string(QStringLiteral("3;%1;%2;%3").arg(layers.join(u','), QString::number(preset.biome), structures.join(u',')));
    }
    const auto copyOrder = [](const QStringList &keys) { return javaIterationOrder(keys, javaCopyCapacity(int(keys.size()))); };
    QString biome = preset.biomeName;
    const bool legacy = edition == Edition::Java115;
    if (biome.isNull() && preset.biome >= 0) {
        if (legacy && preset.biome < int(std::size(SuperflatLegacyNames)) && SuperflatLegacyNames[preset.biome]) {
            biome = QString::fromUtf16(SuperflatLegacyNames[preset.biome]);
        } else if (!legacy && preset.biome < int(std::size(SuperflatModernIds)) && SuperflatModernIds[preset.biome]) {
            biome = QString::fromUtf16(SuperflatModernIds[preset.biome]);
        }
    }
    if (biome.isNull()) { biome = QStringLiteral("minecraft:plains"); }
    Tag::List layers;
    for (const auto &[block, thickness] : preset.layers) {
        auto height = integer(thickness);
        if (legacy) { height = Tag{.type = Type::Short, .number = qint16(thickness)}; }
        auto layer = compound({{"block", string(block)}, {"height", height}});
        layer.keyOrder = copyOrder({"block", "height"});
        layers.push_back(std::move(layer));
    }
    if (legacy) {
        // toMap into a HashMap, then CompoundTag's copy: the order of a map read back.
        Tag structures = compound({});
        QStringList names;
        for (const auto &[name, attributes] : preset.structures) {
            Tag values = compound({});
            QStringList keys;
            for (const auto &[key, value] : attributes) { values.fields[key] = string(value); keys.push_back(key); }
            values.keyOrder = javaRereadOrder(keys);
            structures.fields[name] = std::move(values);
            names.push_back(name);
        }
        structures.keyOrder = javaRereadOrder(names);
        auto root = compound({{"biome", string(biome)}, {"layers", list(Type::Compound, std::move(layers))}, {"structures", std::move(structures)}});
        root.keyOrder = copyOrder({"biome", "layers", "structures"});
        return root;
    }
    auto structures = compound({{"stronghold", compound({})}, {"structures", compound({})}});
    structures.keyOrder = copyOrder({"stronghold", "structures"});
    auto root = compound({{"biome", string(biome)}, {"features", byte(preset.features)}, {"lakes", byte(preset.lakes)},
                          {"layers", list(Type::Compound, std::move(layers))}, {"structures", std::move(structures)}});
    root.keyOrder = copyOrder({"biome", "features", "lakes", "layers", "structures"});
    return root;
}

// Java115Level and Java116Level cannot export Buffet or Customized worlds, nor a custom generator from 1.16.
void requireExportableGenerator(const ExportSettings &settings) {
    using Generator = WorldOptions::Generator;
    if (settings.generator == Generator::Buffet || settings.generator == Generator::Customized) {
        throw std::runtime_error("WorldPainter cannot export a world with the Buffet or Customized Minecraft generator.");
    }
    if (settings.generator == Generator::Custom && !usesOldBuildHeight(settings.edition) &&
        (settings.edition == Edition::Java117 || nbt::read(settings.customGeneratorSettings).type != Type::Compound)) {
        throw std::runtime_error("This Minecraft version needs the custom generator's settings as an NBT compound.");
    }
}

Tag generationDimensions(qint64 seed, Edition edition, const Project &project, WorldOptions::Generator overworldGenerator = {},
                         const ExportSettings *custom = nullptr) {
    const bool legacy = edition == Edition::Java117;
    using Generator = WorldOptions::Generator;
    const auto dimension = [seed, edition, legacy, &project, overworldGenerator, custom](DimensionKey key, const char *name, const char *preset) {
        const auto it = project.dimensions.constFind(key);
        if (it != project.dimensions.cend() && it->edges.endless()) {
            return ordered({{"generator", ordered({{"settings", flatGeneratorOptions(endlessBorder(*it, key, edition), edition)},
                                                    {"type", string(id("flat"))}})}, {"type", string(id(name))}});
        }
        if (key == Overworld && custom && overworldGenerator == Generator::Flat) {
            return ordered({{"generator", ordered({{"settings", superflatOptions(custom->superflat, edition)},
                                                    {"type", string(id("flat"))}})}, {"type", string(id(name))}});
        }
        if (key == Overworld && custom && overworldGenerator == Generator::Custom) {
            // The settings tag sits where the generator goes, written under its own name.
            const auto key = custom->customGeneratorSettingsName.isNull() ? QStringLiteral("generator") : custom->customGeneratorSettingsName;
            auto tag = compound({{key, nbt::read(custom->customGeneratorSettings)}, {"type", string(id(name))}});
            tag.keyOrder = {key, "type"};
            return tag;
        }
        auto biomeSource = preset == std::string_view("end")
            ? ordered({{"seed", longInt(seed)}, {"type", string(id("the_end"))}})
            : ordered({{"preset", string(id(preset))}, {"type", string(id("multi_noise"))}});
        // Large Biomes and Amplified change the Overworld's noise settings (1.17: its layered biome source).
        auto settings = string(id(preset));
        const bool overworld = preset == std::string_view("overworld");
        if (overworld && overworldGenerator == Generator::Amplified) { settings = string(id("amplified")); }
        if (overworld && overworldGenerator == Generator::LargeBiomes && !legacy) { settings = string(id("large_biomes")); }
        if (legacy && overworld) {
            biomeSource = ordered({{"seed", longInt(seed)}, {"large_biomes", byte(overworldGenerator == Generator::LargeBiomes)},
                                   {"type", string(id("vanilla_layered"))}});
        } else if (legacy && preset == std::string_view("nether")) {
            biomeSource = ordered({{"seed", longInt(seed)}, {"preset", string(id(preset))}, {"type", string(id("multi_noise"))}});
        }
        return ordered({{"generator", ordered({{"settings", settings}, {"seed", longInt(seed)},
            {"biome_source", biomeSource}, {"type", string(id("noise"))}})}, {"type", string(id(name))}});
    };
    return ordered({{"minecraft:overworld", dimension(Overworld, "overworld", "overworld")},
                    {"minecraft:the_nether", dimension(Nether, "the_nether", "nether")},
                    {"minecraft:the_end", dimension(End, "the_end", "end")}});
}

// World2's export options in level.dat: game type, difficulty, commands and the world border. Hardcore exports as
// survival with the hardcore flag and a hard, locked difficulty, without commands (JavaWorldExporter.export).
Tag withOptions(const ExportSettings &settings, Tag data) {
    const auto set = [&](const char *key, Tag value) {
        if (data.fields.contains(key)) { data.fields[key] = std::move(value); }
    };
    set("GameType", integer(settings.hardcore ? 0 : int(settings.mode)));
    set("hardcore", byte(settings.hardcore));
    set("Difficulty", byte(settings.hardcore ? 3 : settings.difficulty));
    set("allowCommands", byte(!settings.hardcore && settings.allowCommands));
    const auto &border = settings.border;
    set("BorderCenterX", decimal(border.centreX));
    set("BorderCenterZ", decimal(border.centreZ));
    set("BorderSize", decimal(border.size));
    set("BorderSafeZone", decimal(border.safeZone));
    set("BorderWarningBlocks", decimal(border.warningBlocks));
    set("BorderWarningTime", decimal(border.warningTime));
    set("BorderSizeLerpTarget", decimal(border.sizeLerpTarget));
    set("BorderSizeLerpTime", longInt(border.sizeLerpTime));
    set("BorderDamagePerBlock", decimal(border.damagePerBlock));
    // Minecraft 1.2–1.16 name the Overworld generator in the level (JavaLevel.setGenerator).
    if (const auto name = data.fields.find("generatorName"); name != data.fields.end() && name->second.text == u"default" &&
        settings.generator != WorldOptions::Generator::Default) {
        name->second = string(settings.generator == WorldOptions::Generator::LargeBiomes ? "largeBiomes" : "amplified");
        set("generatorVersion", integer(0));
    }
    if (settings.hardcore && data.fields.contains("hardcore")) {
        data.fields["DifficultyLocked"] = byte(1);
        if (!data.keyOrder.isEmpty()) {
            // The level is a HashMap: the new key joins the end of its bucket, and when it pushes the map past its
            // load factor the table doubles and every key moves to its bucket in the larger table.
            data.keyOrder.append("DifficultyLocked");
            int capacity = 16;
            while (data.keyOrder.size() > capacity * 3 / 4) { capacity *= 2; }
            const auto bucket = [capacity](const QString &key) {
                quint32 hash = 0;
                for (const auto letter : key) { hash = hash * 31 + letter.unicode(); }
                return (hash ^ (hash >> 16)) & quint32(capacity - 1);
            };
            std::stable_sort(data.keyOrder.begin(), data.keyOrder.end(), [&](const QString &a, const QString &b) { return bucket(a) < bucket(b); });
        }
    }
    return data;
}

QByteArray legacyLevelData(const World &world, const ExportSettings &settings, int spawnHeight, qint64 now, const Project &project) {
    const auto spawnX = integer(world.spawn.x()), spawnY = integer(spawnHeight), spawnZ = integer(world.spawn.y());
    const auto player = ordered({{"SpawnY", spawnY}, {"SpawnZ", spawnZ}, {"Pos", list(Type::Double,
        {decimal(world.spawn.x() + 0.5), decimal(spawnHeight), decimal(world.spawn.y() + 0.5)})}, {"SpawnX", spawnX}, {"SpawnForced", byte(1)}});
    const auto writeEarlyLevel = [&](Tag data, const char *flat, const char *anchor) {
        using Generator = WorldOptions::Generator;
        std::optional<Tag> options;
        if (world.edges.endless()) {
            data.fields["generatorName"] = string(flat);
            options = flatGeneratorOptions(endlessBorder(world, Overworld, settings.edition), settings.edition);
        } else if (settings.generator == Generator::Flat) {
            data.fields["generatorName"] = string(flat);
            options = superflatOptions(settings.superflat, settings.edition);
        } else if (settings.generator == Generator::Custom) {
            // CustomGenerator: its name, and its settings as the generator options when it has them.
            data.fields["generatorName"] = string(settings.customGeneratorName);
            if (!settings.customGeneratorSettings.isEmpty()) { options = nbt::read(settings.customGeneratorSettings); }
        }
        if (world.edges.endless() || settings.generator == Generator::Flat || settings.generator == Generator::Custom) {
            data.fields.erase("generatorVersion");
            data.keyOrder.removeAll("generatorVersion");
        }
        if (options) {
            // A custom generator's settings tag keeps its own name in the file.
            const auto key = settings.generator == Generator::Custom && !world.edges.endless() && !settings.customGeneratorSettingsName.isNull()
                ? settings.customGeneratorSettingsName : QStringLiteral("generatorOptions");
            data.fields[key] = std::move(*options);
            data.keyOrder.insert(data.keyOrder.indexOf(QLatin1String(anchor)), key);
        }
        return zip(write(compound({{"Data", withOptions(settings, std::move(data))}})), true);
    };
    if (settings.edition == Edition::McRegion) {
        auto level = ordered({{"RandomSeed", longInt(world.seed)}, {"generatorName", string("DEFAULT")},
            {"Player", player}, {"SpawnY", spawnY}, {"SpawnZ", spawnZ}, {"hardcore", byte(0)}, {"Difficulty", byte(2)},
            {"SpawnX", spawnX}, {"GameType", integer(int(settings.mode))}, {"MapFeatures", byte(settings.structures)},
            {"version", integer(19132)}, {"LastPlayed", longInt(now)}, {"LevelName", string(world.name)},
            {"allowCommands", byte(settings.allowCommands)}, {"SpawnDimension", string(id("overworld"))}});
        // JavaLevel: a height other than the platform's standard 128 is recorded as MapHeight.
        if (world.maxHeight && world.maxHeight != 128) {
            level.fields["MapHeight"] = integer(world.maxHeight);
            level.keyOrder.insert(level.keyOrder.indexOf(QLatin1String("SpawnDimension")), QStringLiteral("MapHeight"));
        }
        return writeEarlyLevel(std::move(level), "FLAT", "LastPlayed");
    }
    const auto version = integer(currentDataVersion(settings.edition));
    const auto versionTag = ordered({{"Snapshot", byte(0)}, {"Id", version}, {"Name", string("WorldPainter")}});
    if (settings.edition == Edition::Java117) {
        auto level = ordered({{"Player", player}, {"BorderCenterZ", decimal(0)},
            {"SpawnY", spawnY}, {"SpawnZ", spawnZ}, {"hardcore", byte(0)}, {"Difficulty", byte(2)}, {"SpawnX", spawnX},
            {"BorderSizeLerpTime", longInt(0)}, {"GameType", integer(int(settings.mode))}, {"BorderCenterX", decimal(0)},
            {"version", integer(19133)}, {"BorderSafeZone", decimal(5)}, {"BorderWarningBlocks", decimal(5)},
            {"BorderDamagePerBlock", decimal(0.2f)}, {"BorderWarningTime", decimal(15)}, {"LastPlayed", longInt(now)},
            {"WorldGenSettings", ordered({{"seed", longInt(world.seed)}, {"generate_features", byte(settings.structures)},
                {"dimensions", generationDimensions(world.seed, settings.edition, project, settings.generator, &settings)}})},
            {"BorderSizeLerpTarget", decimal(60000000)}, {"Version", versionTag}, {"LevelName", string(world.name)},
            {"BorderSize", decimal(60000000)}, {"DataVersion", version}, {"allowCommands", byte(settings.allowCommands)},
            {"SpawnDimension", string(id("overworld"))}});
        if (world.maxHeight && world.maxHeight != 256) {
            // JavaLevel records a height other than 256 as MapHeight; the larger HashMap Java reads back orders the keys anew.
            level.fields["MapHeight"] = integer(world.maxHeight);
            level.keyOrder = {"BorderCenterZ", "Difficulty", "BorderSizeLerpTime", "GameType", "BorderCenterX", "BorderWarningBlocks",
                "BorderDamagePerBlock", "WorldGenSettings", "BorderSizeLerpTarget", "Version", "allowCommands", "SpawnDimension", "Player",
                "SpawnY", "SpawnZ", "hardcore", "SpawnX", "version", "BorderSafeZone", "BorderWarningTime", "LastPlayed", "LevelName",
                "BorderSize", "DataVersion", "MapHeight"};
        }
        return zip(write(compound({{"Data", withOptions(settings, std::move(level))}})), true);
    }
    return writeEarlyLevel(ordered({{"RandomSeed", longInt(world.seed)}, {"generatorName", string("default")},
        {"BorderCenterZ", decimal(0)}, {"Difficulty", byte(2)}, {"BorderSizeLerpTime", longInt(0)}, {"GameType", integer(int(settings.mode))},
        {"MapFeatures", byte(settings.structures)}, {"BorderCenterX", decimal(0)}, {"BorderWarningBlocks", decimal(5)},
        {"BorderDamagePerBlock", decimal(0.2f)}, {"BorderSizeLerpTarget", decimal(60000000)}, {"Version", versionTag},
        {"allowCommands", byte(settings.allowCommands)}, {"SpawnDimension", string(id("overworld"))}, {"Player", player},
        {"SpawnY", spawnY}, {"SpawnZ", spawnZ}, {"hardcore", byte(0)}, {"SpawnX", spawnX}, {"generatorVersion", integer(1)},
        {"version", integer(19133)}, {"BorderSafeZone", decimal(5)}, {"BorderWarningTime", decimal(15)}, {"LastPlayed", longInt(now)},
        {"LevelName", string(world.name)}, {"BorderSize", decimal(60000000)}, {"DataVersion", version}}), "flat", "BorderWarningTime");
}

QByteArray generationData(const World &world, const ExportSettings &settings, const Project &project) {
    return zip(write(ordered({{"data", ordered({{"generate_structures", byte(settings.structures)},
        {"seed", longInt(world.seed)}, {"dimensions", generationDimensions(world.seed, settings.edition, project, settings.generator, &settings)}})},
        {"DataVersion", integer(DataVersion261)}})), true);
}

QByteArray levelData(const World &world, const ExportSettings &settings, qint64 now, const Project &project) {
    requireExportableGenerator(settings);
    const auto &spawn = world.at(world.spawn);
    const bool oldHeight = usesOldBuildHeight(settings.edition);
    const auto range = exportRange(world, settings.edition, Overworld);
    const int spawnHeight = std::clamp(std::max(int(std::lround(spawn.height)), int(spawn.water)) + 1, range.minY + 1, range.maxY);
    if (oldHeight) { return legacyLevelData(world, settings, spawnHeight, now, project); }
    if (settings.edition == ExportSettings::Edition::Java261) {
        const bool compatible = settings.layout == ExportSettings::Layout::WorldPainter;
        return zip(write(compound({{"Data", withOptions(settings, ordered({
            {"BorderCenterZ", decimal(0)}, {"hardcore", byte(0)}, {"Difficulty", byte(2)},
            {"BorderSizeLerpTime", longInt(0)}, {"GameType", integer(int(settings.mode))}, {"BorderCenterX", decimal(0)},
            {"version", integer(19133)}, {"BorderSafeZone", decimal(5)}, {"BorderWarningBlocks", decimal(5)},
            {"BorderDamagePerBlock", decimal(0.2f)}, {"BorderWarningTime", decimal(15)}, {"LastPlayed", longInt(now)},
            {"spawn", ordered({{"pitch", integer(0)}, {"pos", intArray({world.spawn.x(), spawnHeight, world.spawn.y()})},
                               {"dimension", string(id("overworld"))}, {"yaw", integer(0)}})},
            {"BorderSizeLerpTarget", decimal(60000000)},
            {"Version", ordered({{"Snapshot", byte(0)}, {"Id", integer(DataVersion261)},
                                 {"Name", string(compatible ? "WorldPainter" : "26.1")}})},
            {"LevelName", string(world.name)}, {"BorderSize", decimal(60000000)}, {"DataVersion", integer(DataVersion261)},
            {"allowCommands", byte(settings.allowCommands)}, {"MapHeight", integer(range.maxY + 1)}
        }))}})), true);
    }
    if (usesWorldPainterCodec(settings)) {
        const auto spawnX = integer(world.spawn.x());
        const auto spawnY = integer(spawnHeight);
        const auto spawnZ = integer(world.spawn.y());
        const auto version = integer(currentDataVersion(settings.edition));
        return zip(write(compound({{"Data", withOptions(settings, ordered({
            {"BorderCenterZ", decimal(0)}, {"Difficulty", byte(2)}, {"BorderSizeLerpTime", longInt(0)},
            {"GameType", integer(int(settings.mode))}, {"BorderCenterX", decimal(0)}, {"BorderWarningBlocks", decimal(5)},
            {"BorderDamagePerBlock", decimal(0.2f)},
            {"WorldGenSettings", ordered({{"seed", longInt(world.seed)}, {"generate_features", byte(settings.structures)},
                {"dimensions", generationDimensions(world.seed, settings.edition, project, settings.generator, &settings)}})},
            {"BorderSizeLerpTarget", decimal(60000000)},
            {"Version", ordered({{"Snapshot", byte(0)}, {"Id", version}, {"Name", string("WorldPainter")}})},
            {"allowCommands", byte(settings.allowCommands)}, {"SpawnDimension", string(id("overworld"))},
            {"Player", ordered({{"SpawnY", spawnY}, {"SpawnZ", spawnZ}, {"Pos", list(Type::Double,
                {decimal(world.spawn.x() + 0.5), decimal(spawnHeight), decimal(world.spawn.y() + 0.5)})},
                {"SpawnX", spawnX}, {"SpawnForced", byte(1)}})}, {"SpawnY", spawnY}, {"SpawnZ", spawnZ},
            {"hardcore", byte(0)}, {"SpawnX", spawnX}, {"version", integer(19133)}, {"BorderSafeZone", decimal(5)},
            {"BorderWarningTime", decimal(15)}, {"LastPlayed", longInt(now)}, {"LevelName", string(world.name)},
            {"BorderSize", decimal(60000000)}, {"DataVersion", version}, {"MapHeight", integer(range.maxY + 1)}
        }))}})), true);
    }
    auto noiseDimension = [](const char *name, const char *biomePreset) {
        return compound({{"type", string(id(name))}, {"generator", compound({{"type", string(id("noise"))},
            {"settings", string(id(name))}, {"biome_source", compound({{"type", string(id(biomePreset))},
                                                                      {"preset", string(id(name))}})}})}});
    };
    auto overworld = noiseDimension("overworld", "multi_noise");
    auto nether = noiseDimension("nether", "multi_noise");
    nether.fields["type"] = string(id("the_nether"));
    auto end = compound({{"type", string(id("the_end"))}, {"generator", compound({{"type", string(id("noise"))},
        {"settings", string(id("end"))}, {"biome_source", compound({{"type", string(id("the_end"))}})}})}});
    const auto generated = generationDimensions(world.seed, settings.edition, project, settings.generator, &settings);
    for (const auto &[name, dimension] : {std::pair{"overworld", &overworld}, std::pair{"the_nether", &nether}, std::pair{"the_end", &end}}) {
        const auto &flat = generated.get(id(name));
        if (flat.get("generator").get("type").text == "minecraft:flat") { *dimension = flat; }
    }
    return zip(write(compound({{"Data", withOptions(settings, compound({
        {"DataVersion", integer(DataVersion12111)}, {"version", integer(19133)},
        {"Version", compound({{"Name", string("1.21.11")}, {"Id", integer(DataVersion12111)}, {"Series", string("main")},
                              {"Snapshot", byte(0)}})},
        {"LevelName", string(world.name)}, {"LastPlayed", longInt(now)}, {"initialized", byte(1)},
        {"GameType", integer(int(settings.mode))}, {"Difficulty", byte(2)}, {"hardcore", byte(0)},
        {"allowCommands", byte(settings.allowCommands)}, {"Time", longInt(0)}, {"DayTime", longInt(6000)},
        {"SpawnX", integer(world.spawn.x())}, {"SpawnY", integer(spawnHeight)}, {"SpawnZ", integer(world.spawn.y())},
        {"SpawnAngle", floating(0)}, {"DataPacks", compound({{"Enabled", list(Type::String, {string("vanilla")})},
                                                             {"Disabled", list(Type::String)}})},
        {"WorldGenSettings", compound({{"seed", longInt(world.seed)}, {"generate_features", byte(settings.structures)},
                                        {"bonus_chest", byte(0)}, {"dimensions", compound({
                                            {"minecraft:overworld", overworld}, {"minecraft:the_nether", nether},
                                            {"minecraft:the_end", end}})}})}
    }))}})), true);
}

void writeFile(const QString &path, QByteArrayView data) {
    QFile file(path);
    require(file.open(QIODevice::WriteOnly), file.errorString());
    require(file.write(data.constData(), data.size()) == data.size() && file.flush(), file.errorString());
}

class RegionWriter {
public:
    explicit RegionWriter(const QString &path, quint32 timestamp)
        : file_(path), header_(2 * Sector, '\0'), timestamp_(timestamp) {}
    void add(int x, int z, const QByteArray &chunk) {
        if (chunk.isEmpty()) { return; }
        if (!file_.isOpen()) {
            require(file_.open(QIODevice::WriteOnly), file_.errorString());
            require(file_.write(header_) == header_.size(), file_.errorString());
        }
        const int slot = wrap(z, RegionSize) * RegionSize + wrap(x, RegionSize);
        // RegionFile.write: (length + 5) / 4096 + 1 sectors, one more than needed when the chunk fills its sectors.
        const int sectors = int((chunk.size() + 5) / Sector + 1);
        const auto offset = file_.pos() / Sector;
        require(sectors < 256 && offset < (1 << 24), "Chunk exceeds the Anvil region limits.");
        qToBigEndian<quint32>((quint32(offset) << 8) | sectors, header_.data() + slot * 4);
        qToBigEndian<quint32>(timestamp_, header_.data() + Sector + slot * 4);
        QByteArray payload(sectors * Sector, '\0');
        qToBigEndian<quint32>(chunk.size() + 1, payload.data());
        payload[4] = 2;
        std::copy(chunk.cbegin(), chunk.cend(), payload.begin() + 5);
        require(file_.write(payload) == payload.size(), file_.errorString());
    }
    void finish() {
        if (!file_.isOpen()) { return; }
        require(file_.seek(0) && file_.write(header_) == header_.size() && file_.flush(), file_.errorString());
    }
private:
    QFile file_;
    QByteArray header_;
    quint32 timestamp_;
};

QByteArray regionChunk(QFile &file, quint32 entry, int x, int z) {
    const qsizetype sectorOffset = entry >> 8;
    const int sectors = entry & 0xff;
    require(sectorOffset >= 2 && sectors > 0 && file.seek(sectorOffset * Sector), "Invalid region sector offset.");
    const auto header = file.read(5);
    require(header.size() == 5, "Truncated region chunk header.");
    const auto size = qFromBigEndian<quint32>(header.constData());
    require(size > 0 && size <= quint32(sectors * Sector - 4), "Invalid region chunk length.");
    const auto method = quint8(header[4]);
    QByteArray payload;
    if (method & 0x80) {
        const auto path = QFileInfo(file.fileName()).dir().filePath(QStringLiteral("c.%1.%2.mcc").arg(x).arg(z));
        QFile external(path);
        require(external.open(QIODevice::ReadOnly), external.errorString());
        require(external.size() <= 16 * 1024 * 1024, "External region chunk exceeds the size limit.");
        payload = external.readAll();
    } else {
        payload = file.read(size - 1);
        require(payload.size() == size - 1, "Truncated region chunk payload.");
    }
    switch (method & 0x7f) {
        case 1:
        case 2: return unzip(payload, 16 * 1024 * 1024);
        case 3: return payload;
        default: throw std::runtime_error("Unsupported Minecraft region compression method.");
    }
}

Terrain chooseTerrain(QStringView block) {
    for (int i = 0; i <= int(Terrain::Mud); ++i) {
        if (block == id(blocks[i + 1])) { return Terrain(i); }
    }
    // Otherwise the first plain WorldPainter terrain with this surface block, in Java order.
    for (int i = int(Terrain::CustomFirst); i < BuiltinTerrainCount; ++i) {
        const auto terrain = builtinTerrain(i);
        if (terrain == Terrain::Water || terrain == Terrain::Lava || isNoiseTerrain(terrain)) { continue; }
        if (block == QLatin1String(builtinTerrainSpec(terrain).top.id)) { return terrain; }
    }
    if (block == u"minecraft:coarse_dirt") { return Terrain::CoarseDirt; }
    if (block == u"minecraft:netherrack") { return Terrain::Netherrack; }
    if (block == u"minecraft:end_stone") { return Terrain::EndStone; }
    if (block == u"minecraft:sandstone") { return Terrain::Sandstone; }
    if (block.contains(u"terracotta")) { return Terrain::Terracotta; }
    if (block.contains(u"sand")) { return Terrain::Sand; }
    if (block.contains(u"snow") || block.contains(u"ice")) { return Terrain::Snow; }
    if (block.contains(u"stone") || block.contains(u"ore") || block.contains(u"andesite") || block.contains(u"granite") ||
        block.contains(u"diorite") || block.contains(u"calcite") || block == u"minecraft:bedrock") { return Terrain::Stone; }
    return Terrain::Grass;
}

Biome chooseBiome(const QString &biome) {
    for (int i = 0; i < int(Biome::Count); ++i) {
        if (biome == id(biomes[i])) { return Biome(i); }
    }
    if (biome.contains("ocean") || biome.contains("river")) { return Biome::Ocean; }
    if (biome.contains("forest")) { return Biome::Forest; }
    if (biome.contains("taiga")) { return Biome::Taiga; }
    if (biome.contains("jungle")) { return Biome::Jungle; }
    if (biome.contains("snow") || biome.contains("frozen")) { return Biome::SnowyPlains; }
    if (biome.contains("badlands")) { return Biome::Badlands; }
    if (biome.contains("swamp")) { return Biome::Swamp; }
    return Biome::Plains;
}

const QString &legacyBlock(int numeric) {
    // Legacy maps store block IDs separately from the terrain height and biome columns.
    static const std::map<int, QString> names{
        {0, "minecraft:air"}, {1, "minecraft:stone"}, {2, "minecraft:grass_block"}, {3, "minecraft:dirt"},
        {4, "minecraft:cobblestone"}, {6, "minecraft:oak_sapling"}, {7, "minecraft:bedrock"},
        {8, "minecraft:water"}, {9, "minecraft:water"}, {10, "minecraft:lava"}, {11, "minecraft:lava"},
        {12, "minecraft:sand"}, {13, "minecraft:gravel"}, {17, "minecraft:oak_log"}, {18, "minecraft:oak_leaves"},
        {24, "minecraft:sandstone"}, {31, "minecraft:short_grass"}, {32, "minecraft:dead_bush"},
        {37, "minecraft:dandelion"}, {38, "minecraft:poppy"}, {39, "minecraft:brown_mushroom"},
        {40, "minecraft:red_mushroom"}, {78, "minecraft:snow"}, {79, "minecraft:ice"}, {80, "minecraft:snow_block"},
        {82, "minecraft:clay"}, {83, "minecraft:sugar_cane"}, {87, "minecraft:netherrack"}, {106, "minecraft:vine"},
        {111, "minecraft:lily_pad"}, {121, "minecraft:end_stone"}, {159, "minecraft:terracotta"},
        {161, "minecraft:oak_leaves"}, {162, "minecraft:oak_log"}, {172, "minecraft:terracotta"}, {175, "minecraft:tall_grass"}
    };
    static const QString unknown("minecraft:unknown_block");
    const auto it = names.find(numeric);
    return it != names.end() ? it->second : unknown;
}

Biome oldBiome(const Tag &values, QPoint local, int elevation, Biome fallback) {
    const qsizetype quart = std::clamp(elevation / 4, 0, 63) * 16 + (local.y() / 4) * 4 + local.x() / 4;
    const int column = local.y() * 16 + local.x();
    int id = -1;
    if (values.ints.size() >= 1024) { id = values.ints[quart]; }
    else if (values.ints.size() > column) { id = values.ints[column]; }
    else if (values.bytes.size() > column) { id = quint8(values.bytes[column]); }
    switch (id) {
        case 0: return Biome::Ocean;
        case 1: case 3: return Biome::Plains;
        case 2: case 17: return Biome::Desert;
        case 4: case 18: case 27: case 28: case 29: return Biome::Forest;
        case 5: case 19: case 32: case 33: return Biome::Taiga;
        case 6: return Biome::Swamp;
        case 7: return Biome::River;
        case 8: return Biome::NetherWastes;
        case 9: return Biome::TheEnd;
        case 10: return Biome::FrozenOcean;
        case 11: return Biome::FrozenRiver;
        case 12: case 13: return Biome::SnowyPlains;
        case 21: case 22: case 23: return Biome::Jungle;
        case 24: return Biome::DeepOcean;
        case 30: case 31: return Biome::SnowyTaiga;
        case 37: case 38: case 39: return Biome::Badlands;
        case 127: return Biome::TheVoid;
        case 174: return Biome::DripstoneCaves;
        case 175: return Biome::LushCaves;
        case 14: case 15: return Biome::MushroomFields;
        case 16: return Biome::Beach;
        default: return fallback;
    }
}

int oldPaletteIndex(const QVector<qint64> &words, int paletteSize, int index, bool padded) {
    if (paletteSize <= 0) { return -1; }
    if (paletteSize == 1) { return 0; }
    const int bits = std::max(4, int(std::bit_width(unsigned(paletteSize - 1))));
    const int perLong = 64 / bits;
    const int word = padded ? index / perLong : index * bits / 64;
    const int offset = padded ? (index % perLong) * bits : (index * bits) % 64;
    require(word < words.size(), "Minecraft chunk palette data is truncated.");
    quint64 value = quint64(words[word]) >> offset;
    if (offset + bits > 64) {
        require(word + 1 < words.size(), "Minecraft chunk palette data is truncated across a word boundary.");
        value |= quint64(words[word + 1]) << (64 - offset);
    }
    value &= (1ULL << bits) - 1;
    require(value < quint64(paletteSize), "Minecraft chunk palette index is out of range.");
    return int(value);
}

struct ChunkSections {
    const Tag &root;
    const Tag &legacy;
    const Tag &columns;
    qint64 version;
    bool mcRegion;
    std::array<const Tag *, HighestSection - LowestSection + 1> heights{};

    explicit ChunkSections(const Tag &chunk) : root(chunk), legacy(root.get("Level")), columns(legacy.get("Blocks")),
        version(root.get("DataVersion").number), mcRegion(!columns.bytes.isEmpty()) {
        const auto &sections = legacy.type == Type::Compound ? legacy.get("Sections") : root.get("sections");
        for (const auto &section : sections.children) {
            const auto y = section.get("Y").number;
            if (y >= LowestSection && y <= HighestSection) { heights[y - LowestSection] = &section; }
        }
        if (mcRegion) { require(columns.bytes.size() == 32768, "Invalid McRegion block array."); }
    }

    QStringView block(int section, int y, QPoint local) const {
        static const QString air("minecraft:air");
        if (mcRegion) {
            if (section < 0 || section > 7) { return air; }
            const auto index = y + section * 16 + (local.y() + local.x() * 16) * 128;
            return legacyBlock(quint8(columns.bytes[index]));
        }
        const auto *tag = heights[section - LowestSection];
        if (!tag) { return air; }
        const int index = y * 256 + local.y() * 16 + local.x();
        const auto &states = tag->get("block_states");
        if (states.type == Type::Compound) {
            const auto &blocks = states.get("palette").children;
            const int material = unpack(states, int(blocks.size()), index, 4);
            return material < 0 ? QStringView(air) : QStringView(blocks[material].get("Name").text);
        }
        const auto &oldPalette = tag->get("Palette").children;
        if (!oldPalette.empty()) {
            const int material = oldPaletteIndex(tag->get("BlockStates").longs, int(oldPalette.size()), index, version >= 2529);
            return oldPalette[material].get("Name").text;
        }
        const auto &blocks = tag->get("Blocks").bytes;
        if (blocks.isEmpty()) { return air; }
        require(blocks.size() == 4096, "Invalid legacy Anvil block array.");
        const auto &high = tag->get("Add").bytes;
        const int floor = index / 2;
        const int extension = high.size() > floor ? (quint8(high[floor]) >> ((index & 1) * 4)) & 15 : 0;
        return legacyBlock(quint8(blocks[index]) | (extension << 8));
    }

    Biome biome(int section, int y, QPoint local, Biome fallback) const {
        if (legacy.type == Type::Compound) { return oldBiome(legacy.get("Biomes"), local, section * 16 + y, fallback); }
        const auto *tag = heights[section - LowestSection];
        if (!tag) { return fallback; }
        const auto &container = tag->get("biomes");
        const auto &names = container.get("palette").children;
        const int quart = (y / 4) * 16 + (local.y() / 4) * 4 + local.x() / 4;
        const int biome = unpack(container, int(names.size()), quart, 1);
        return biome < 0 ? fallback : chooseBiome(names[biome].text);
    }
};

class MergeSection {
public:
    explicit MergeSection(const Tag &original) : section_(original) {
        const auto &blocks = section_.get("block_states");
        palette_ = blocks.get("palette").children;
        if (palette_.empty()) { palette_.push_back(blockState(Block::Air, false)); }
        if (palette_.size() > 1) {
            for (int i = 0; i < int(data_.size()); ++i) { data_[i] = unpack(blocks, int(palette_.size()), i, 4); }
        }
        introduced_.fill(-1);
    }

    bool set(int index, Block block) {
        const auto &previous = palette_[data_[index]];
        const auto blockId = id(blocks[int(block)]);
        if (previous.get("Name").text == blockId && block != Block::Water && block != Block::Lava) { return false; }
        if (previous.get("Name").text == blockId && previous.get("Properties").get("level").text == "0") { return false; }
        auto &replacement = introduced_[int(block)];
        if (replacement < 0) {
            replacement = int(palette_.size());
            palette_.push_back(blockState(block, false));
        }
        data_[index] = replacement;
        return true;
    }

    Tag finish() {
        QVector<int> used(int(palette_.size()), -1);
        Tag::List resultingPalette;
        for (auto &id : data_) {
            if (used[id] < 0) {
                used[id] = int(resultingPalette.size());
                resultingPalette.push_back(palette_[id]);
            }
            id = used[id];
        }
        Tag::Compound state{{"palette", list(Type::Compound, std::move(resultingPalette))}};
        const auto size = state.at("palette").children.size();
        if (size > 1) { state["data"] = longArray(pack(data_, std::max(4, int(std::bit_width(size - 1))))); }
        section_.fields["block_states"] = compound(std::move(state));
        return std::move(section_);
    }
private:
    Tag section_;
    Tag::List palette_;
    std::array<int, 4096> data_{};
    std::array<int, int(Block::Count)> introduced_;
};

void importJavaChunk(World &world, QPoint position, const Tag &root, DimensionKey key, MinecraftImportOptions::ReadOnly readOnlyMode,
                     int minHeight, bool mcRegion, QStringList *warnings);

bool mergeChunk(Tag &chunk, const World &terrain, QPoint origin, DimensionKey key) {
    const auto &sourceSections = chunk.get("sections");
    if (sourceSections.type != Type::List || chunk.get("DataVersion").number < 2860) { return false; }
    const QRect bounds(origin, QSize(16, 16));
    const auto overlap = bounds.intersected(terrain.bounds);
    if (overlap.isEmpty() || terrain.at(overlap.topLeft()).readOnly) { return false; }
    World original{terrain.name, terrain.seed, terrain.seaLevel, bounds, bounds.center(), {}};
    original.cells.fill(Cell{.present = false}, 256);
    // The chunk as the importer reads it, so that only the edited columns differ from the project.
    importJavaChunk(original, origin, chunk, key, MinecraftImportOptions::ReadOnly::None, key == Overworld ? MinY : 0, false, nullptr);
    std::map<int, Tag> sections;
    for (const auto &section : sourceSections.children) { sections.emplace(int(section.get("Y").number), section); }
    std::map<int, MergeSection> touched;
    std::set<std::tuple<int, int, int>> replaced;
    std::map<int, Biome> paintedBiomes;
    const int minY = key == Overworld ? MinY : 0;
    const int maxY = key == Overworld ? MaxY : 255;
    const ExportSettings settings;
    for (int z = overlap.top(); z <= overlap.bottom(); ++z) {
        for (int x = overlap.left(); x <= overlap.right(); ++x) {
            const QPoint point(x, z);
            if (!terrain.contains(point) || !original.contains(point)) { continue; }
            const auto &next = terrain.at(point), &old = original.at(point);
            const auto local = point - origin;
            const int quart = (local.y() / 4) * 4 + local.x() / 4;
            if (old.biome != next.biome) { paintedBiomes[quart] = next.biome; }
            const int oldGround = int(std::floor(double(old.height) + 0.5));
            const int ground = std::clamp(int(std::floor(double(next.height) + 0.5)), minY, maxY);
            constexpr quint8 blockLayerMask = quint8(Layer::Snow) | quint8(Layer::Frost) | quint8(Layer::Sand) |
                                               quint8(Layer::Void) | quint8(Layer::Lava);
            if (ground == oldGround && old.water == next.water && old.terrain == next.terrain &&
                ((old.layers ^ next.layers) & blockLayerMask) == 0) { continue; }
            const bool clear = hasLayer(next, Layer::Void);
            const int start = clear ? minY : std::max(minY, std::min(oldGround, ground) - 3);
            const int finish = clear ? maxY : std::min(maxY, std::max({oldGround + 1, ground + 1, int(old.water), int(next.water)}));
            for (int y = start; y <= finish; ++y) {
                const int sectionY = floorDiv(y, 16);
                auto section = touched.find(sectionY);
                if (section == touched.end()) {
                    const auto previous = sections.find(sectionY);
                    if (previous == sections.end()) {
                        const auto defaultBiome = key == Nether ? "nether_wastes" : key == End ? "the_end" : "plains";
                        auto blank = compound({{"Y", byte(sectionY)}, {"biomes", compound({{"palette",
                                                     list(Type::String, {string(id(defaultBiome))})}})}});
                        section = touched.emplace(sectionY, std::move(blank)).first;
                    } else { section = touched.emplace(sectionY, previous->second).first; }
                }
                const int index = (y - sectionY * 16) * 256 + local.y() * 16 + local.x();
                const auto base = !clear && y > minY && y <= ground - 4 ? subsurfaceBlock(y, settings, key)
                    : columnBlock(next, ground, y, minY, false);
                if (section->second.set(index, base)) { replaced.emplace(x, y, z); }
            }
        }
    }
    if (replaced.empty() && paintedBiomes.empty()) { return false; }
    for (auto &[y, changed] : touched) { sections.insert_or_assign(y, changed.finish()); }
    Tag::List updated;
    for (auto &[y, section] : sections) {
        if (!replaced.empty()) {
            section.fields.erase("SkyLight");
            section.fields.erase("BlockLight");
        }
        if (!paintedBiomes.empty()) {
            const auto &container = section.get("biomes");
            const auto &old = container.get("palette").children;
            Tag::List palette;
            QMap<QString, int> lookup;
            std::array<int, 64> data;
            for (int i = 0; i < 64; ++i) {
                QString biome;
                if (const auto next = paintedBiomes.find(i % 16); next != paintedBiomes.end()) {
                    biome = modernBiomeName(next->second);
                } else {
                    const int found = unpack(container, int(old.size()), i, 1);
                    biome = found >= 0 ? old[found].text : id(key == Nether ? "nether_wastes" : key == End ? "the_end" : "plains");
                }
                if (!lookup.contains(biome)) { lookup.insert(biome, int(palette.size())); palette.push_back(string(biome)); }
                data[i] = lookup.value(biome);
            }
            Tag::Compound containerFields;
            if (palette.size() > 1) { containerFields["data"] = longArray(pack(data, int(std::bit_width(palette.size() - 1)))); }
            containerFields["palette"] = list(Type::String, std::move(palette));
            section.fields["biomes"] = compound(std::move(containerFields));
        }
        updated.push_back(std::move(section));
    }
    chunk.fields["sections"] = list(Type::Compound, std::move(updated));
    if (!replaced.empty()) {
        chunk.fields.erase("Heightmaps");
        chunk.fields["isLightOn"] = byte(0);
        for (const auto *name : {"block_entities", "block_ticks", "fluid_ticks"}) {
            if (auto list = chunk.fields.find(QString::fromLatin1(name)); list != chunk.fields.end()) {
                std::erase_if(list->second.children, [&](const Tag &entity) {
                    return replaced.contains({entity.get("x").number, entity.get("y").number, entity.get("z").number});
                });
            }
        }
    }
    return true;
}

void replaceRegionChunk(QFile &file, quint32 entry, int slot, const QByteArray &chunk, quint32 time) {
    const int needed = (chunk.size() + 5 + Sector - 1) / Sector;
    qsizetype offset = entry >> 8;
    require(needed < 256, "An edited chunk exceeds the region format's supported size.");
    if (needed > (entry & 255)) { offset = (file.size() + Sector - 1) / Sector; }
    require(offset >= 2 && offset < (1 << 24) && file.seek(offset * Sector), "Edited chunk has an invalid sector location.");
    QByteArray payload(needed * Sector, '\0');
    qToBigEndian<quint32>(chunk.size() + 1, payload.data());
    payload[4] = 2;
    std::copy(chunk.cbegin(), chunk.cend(), payload.begin() + 5);
    require(file.write(payload) == payload.size(), file.errorString());
    char word[4];
    qToBigEndian<quint32>((quint32(offset) << 8) | needed, word);
    require(file.seek(slot * 4) && file.write(word, 4) == 4, file.errorString());
    qToBigEndian<quint32>(time, word);
    require(file.seek(Sector + slot * 4) && file.write(word, 4) == 4, file.errorString());
}

} // namespace

// The region cache as Java's InvertedWorld shows it to the ceiling's exporters: height maxZ - y, every block inverted.
// Heights that fall outside the world read as air. restoreInvertedCache writes the changed blocks, biomes and block
// entities back.
static RenderCache invertedCache(RenderCache &cache, CacheObjectWorld &target, int maxZ, int minHeight, int maxHeight) {
    RenderCache flipped;
    for (auto &[position, chunk] : cache) {
        RenderedChunk view;
        view.columns = chunk.columns;
        view.ground = chunk.ground;
        view.firstSection = chunk.firstSection;
        if (!chunk.blocks.empty()) {
            view.blocks.resize(chunk.blocks.size());
            const int sections = int(chunk.blocks.size());
            for (int section = 0; section < sections; ++section) {
                auto &into = view.blocks[section];
                for (int level = 0; level < ChunkSize; ++level) {
                    const int height = maxZ - ((chunk.firstSection + section) * ChunkSize + level);
                    const int source = floorDiv(height, ChunkSize) - chunk.firstSection;
                    const bool inside = height >= minHeight && height < maxHeight && source >= 0 && source < sections;
                    for (int column = 0; column < ChunkColumns; ++column) {
                        into[level * ChunkColumns + column] = inside
                            ? target.invert(chunk.blocks[source][(height & 15) * ChunkColumns + column]) : Block::Air;
                    }
                }
            }
        }
        flipped.emplace(position, std::move(view));
    }
    return flipped;
}

static void restoreInvertedCache(RenderCache &cache, RenderCache &flipped, CacheObjectWorld &target, int maxZ, int minHeight, int maxHeight) {
    for (auto &[position, chunk] : cache) {
        const auto found = flipped.find(position);
        if (found == flipped.end()) { continue; }
        auto &view = found->second;
        const int sections = int(chunk.blocks.size());
        for (int section = 0; section < int(view.blocks.size()); ++section) {
            const auto &from = view.blocks[section];
            for (int level = 0; level < ChunkSize; ++level) {
                const int height = maxZ - ((view.firstSection + section) * ChunkSize + level);
                const int target_section = floorDiv(height, ChunkSize) - chunk.firstSection;
                if (height < minHeight || height >= maxHeight || target_section < 0 || target_section >= sections) { continue; }
                auto *into = &chunk.blocks[target_section][(height & 15) * ChunkColumns];
                for (int column = 0; column < ChunkColumns; ++column) {
                    const Block block = from[level * ChunkColumns + column];
                    if (block != target.invert(into[column])) { into[column] = target.invert(block); }
                }
            }
        }
        // InvertedChunk.set3DBiome: quart y maps to (maxY - (y << 2)) >> 2.
        for (int section = 0; section < int(view.caveBiomes.size()); ++section) {
            for (int index = 0; index < 64; ++index) {
                const Biome biome = view.caveBiomes[section][index];
                if (biome == Biome::None) { continue; }
                const int quart = (view.firstSection + section) * 4 + index / 16;
                const int height = maxZ - quart * 4;
                if (height < minHeight || height >= maxHeight) { continue; }
                const int realQuart = height >> 2;
                const int realSection = floorDiv(realQuart, 4) - chunk.firstSection;
                if (realSection < 0 || realSection >= sections) { continue; }
                setSectionBiome(chunk, realSection, (realQuart & 3) * 16 + index % 16, biome);
            }
        }
        for (auto &entity : view.blockEntities) {
            const auto found_y = entity.fields.find("y");
            if (found_y == entity.fields.end()) { continue; }
            const int height = int(found_y->second.number);
            if (height > maxZ) { continue; }
            found_y->second = integer(maxZ - height);
            chunk.blockEntities.push_back(std::move(entity));
        }
    }
}

// VoidExporter.carve: the terrain around the Void is tapered inward, and water or lava next to the edge is rendered as
// a falling column (not on inverted ceilings).
void carveVoidEdges(ObjectWorld &target, const World &world, QRect area, qint64 seed, bool inverted) {
    const auto voidAt = [&](int x, int y) { return world.contains({x, y}) && hasLayer(world.at({x, y}), Layer::Void); };
    const PerlinNoise noise(qint64(quint64(seed) + 142644289));
    constexpr float SmallBlobs = 16.411f;
    const int minHeight = target.minHeight();
    const auto air = resolveTerrainMaterial("minecraft:air", {});
    const auto flowingWater = resolveTerrainMaterial("minecraft:water", {{"level", "1"}}),
               fallingWater = resolveTerrainMaterial("minecraft:water", {{"level", "8"}});
    const auto flowingLava = resolveTerrainMaterial("minecraft:lava", {{"level", "1"}}),
               fallingLava = resolveTerrainMaterial("minecraft:lava", {{"level", "8"}});
    for (int x = area.left(); x <= area.right(); ++x) {
        for (int y = area.top(); y <= area.bottom(); ++y) {
            if (!voidAt(x, y)) { continue; }
            bool edge = false;
            for (int dx = -1; dx <= 1 && !edge; ++dx) {
                for (int dy = -1; dy <= 1 && !edge; ++dy) { edge = (dx || dy) && !voidAt(x + dx, y + dy); }
            }
            if (!edge) { continue; }
            for (int dx = -3; dx <= 3; ++dx) {
                for (int dy = -3; dy <= 3; ++dy) {
                    if (!dx && !dy) { continue; }
                    const int x2 = x + dx, y2 = y + dy;
                    if (voidAt(x2, y2) || !world.contains({x2, y2})) { continue; }
                    const float distance = std::sqrt(float(dx * dx + dy * dy));
                    const float height = world.at({x2, y2}).height - float(minHeight);
                    const double scale = std::pow(2.0, double(distance + noise.sample(double(float(x2) / SmallBlobs), double(float(y2) / SmallBlobs))));
                    const int depth = int(std::floor(double(height) / scale + 0.5));
                    for (int z = 0; z < depth; ++z) { target.setBlock(x2, y2, z + minHeight, air); }
                }
            }
            if (inverted) { continue; }
            int highest = std::numeric_limits<int>::min();
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dy = -1; dy <= 1; ++dy) { highest = std::max(highest, target.highestNonAirBlock(x + dx, y + dy)); }
            }
            const auto fluidNotVoid = [&](int xx, int yy, int z, std::u16string_view name) {
                return !voidAt(xx, yy) && target.blockAt(xx, yy, z).named(name);
            };
            for (int z = highest; z >= minHeight; --z) {
                const auto &here = target.blockAt(x, y, z);
                if (here.named(u"minecraft:water") || here.named(u"minecraft:lava")) { break; }
                bool water = false, lava = false;
                for (const QPoint side : {QPoint(-1, 0), QPoint(0, -1), QPoint(1, 0), QPoint(0, 1)}) {
                    water = water || fluidNotVoid(x + side.x(), y + side.y(), z, u"minecraft:water");
                }
                if (!water) {
                    for (const QPoint side : {QPoint(-1, 0), QPoint(0, -1), QPoint(1, 0), QPoint(0, 1)}) {
                        lava = lava || fluidNotVoid(x + side.x(), y + side.y(), z, u"minecraft:lava");
                    }
                }
                if (water || lava) {
                    target.setBlock(x, y, z, water ? flowingWater : flowingLava);
                    for (--z; z >= minHeight; --z) { target.setBlock(x, y, z, water ? fallingWater : fallingLava); }
                    break;
                }
            }
        }
    }
}

static void exportDimension(const World &world, const World *ceiling, const QMap<int, const World *> &floatingFloors,
                            const QMap<int, const World *> &caveFloors, const QMap<int, const World *> &ceilingFloatingFloors,
                            const QMap<int, const World *> &ceilingCaveFloors, const QDir &output,
                            DimensionKey key, bool separated, qint64 now,
                            const ExportSettings &requested, const std::optional<QRect> &selection, const Progress &progress) {
    registerCustomBiomes(world);
    if (ceiling) { registerCustomBiomes(*ceiling); }
    // The dimension's JavaExportSettings narrow the world export settings: a step runs only when both ask for it.
    auto settings = requested;
    settings.dimension = world.exportSettings.value_or(requested.dimension);
    settings.includeLighting = requested.includeLighting && (settings.dimension.skyLight || settings.dimension.blockLight);
    settings.calculateLeafDistances = requested.calculateLeafDistances && settings.dimension.leafDistance;
    settings.scheduleFluids = requested.scheduleFluids && (settings.dimension.flowWater || settings.dimension.flowLava);
    // Skipping the leaves step makes every leaf block persistent (AbstractWorldExporter), as does the dimension setting.
    const bool persistentLeaves = !requested.calculateLeafDistances || settings.dimension.persistentLeaves;
    const auto regionDirectory = regionPath(key, separated);
    require(output.mkpath(regionDirectory), "Could not create the region directory.");
    const auto selected = [&](QRect extent) { return selection ? extent.intersected(*selection) : extent; };
    const bool finiteBorder = !selection && world.edges.border != Border::None && !world.edges.endless() && world.edges.width > 0;
    const bool wall = !selection && !world.edges.endless() && world.edges.wall != Boundary::None;
    require(!finiteBorder || world.edges.width <= MaxExtent / TileSize, "The border width exceeds 32 tiles.");
    const int extension = (finiteBorder ? world.edges.width * TileSize : 0) + (wall ? ChunkSize : 0);
    std::set<std::pair<int, int>> tiles;
    if (extension) {
        for (int z = world.bounds.top(); z <= world.bounds.bottom(); ++z) {
            for (int x = world.bounds.left(); x <= world.bounds.right(); ++x) {
                const auto &cell = world.at({x, z});
                if (cell.present || cell.hasHiddenHeightSample) { tiles.emplace(floorDiv(x, TileSize), floorDiv(z, TileSize)); }
            }
        }
    }
    const auto worldTile = [&](int x, int z) { return tiles.contains({floorDiv(x, 8), floorDiv(z, 8)}); };
    const auto borderTile = [&](int x, int z) {
        if (!finiteBorder || worldTile(x, z)) { return false; }
        const int tx = floorDiv(x, 8), tz = floorDiv(z, 8), width = world.edges.width;
        const auto first = tiles.lower_bound({tx - width, tz - width});
        for (auto tile = first; tile != tiles.end() && tile->first <= tx + width; ++tile) {
            if (std::abs(tile->second - tz) <= width) { return true; }
        }
        return false;
    };
    QRect groundBounds = world.bounds;
    if (extension) {
        const QPoint topLeft(floorDiv(world.bounds.left(), TileSize) * TileSize, floorDiv(world.bounds.top(), TileSize) * TileSize);
        const QPoint bottomRight(floorDiv(world.bounds.right(), TileSize) * TileSize + TileSize - 1,
                                 floorDiv(world.bounds.bottom(), TileSize) * TileSize + TileSize - 1);
        groundBounds = QRect(topLeft, bottomRight).adjusted(-extension, -extension, extension, extension);
        constexpr int worldLimit = 29995904;
        require(QRect(-worldLimit, -worldLimit, worldLimit * 2, worldLimit * 2).contains(groundBounds),
                "The dimension border extends beyond the Minecraft world limit.");
    }
    const QRect span = selected(ceiling ? groundBounds.united(ceiling->bounds) : groundBounds);
    const int left = floorDiv(span.left(), ChunkSize), right = floorDiv(span.right(), ChunkSize);
    const int top = floorDiv(span.top(), ChunkSize), bottom = floorDiv(span.bottom(), ChunkSize);
    std::set<std::pair<int, int>> regions;
    const auto addRegions = [&](QRect bounds) {
        bounds = selected(bounds);
        if (bounds.isEmpty()) { return; }
        for (int z = floorDiv(bounds.top(), 512); z <= floorDiv(bounds.bottom(), 512); ++z) {
            for (int x = floorDiv(bounds.left(), 512); x <= floorDiv(bounds.right(), 512); ++x) { regions.emplace(z, x); }
        }
    };
    addRegions(groundBounds);
    if (ceiling) { addRegions(ceiling->bounds); }
    int count = 0;
    for (const auto [z, x] : regions) {
        const int width = std::min(right, (x + 1) * RegionSize - 1) - std::max(left, x * RegionSize) + 1;
        const int length = std::min(bottom, (z + 1) * RegionSize - 1) - std::max(top, z * RegionSize) + 1;
        count += width * length;
    }
    int done = 0;
    BlockCatalog catalog;
    const bool annotations = world.annotationSettings && world.annotationSettings->exportAnnotations;
    std::array<Block, 16> annotationWool{};
    if (annotations) {
        for (int i = 1; i < int(annotationWool.size()); ++i) { annotationWool[i] = catalog.add(legacyTerrainMaterial(35, annotationWoolData(i))); }
    }
    SurfacePattern pattern(world, settings, key, catalog);
    StoneMixRandom stoneMixRandom;
    pattern.shareStoneRandom(&stoneMixRandom);
    const BorderTerrain borderTerrain(world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed);
    auto ceilingOptions = settings;
    ceilingOptions.starterChest = false;
    std::optional<SurfacePattern> ceilingPattern;
    if (ceiling) { ceilingPattern.emplace(*ceiling, ceilingOptions, key, catalog); }
    JavaRandom plantsRandom(settings.plantSeed.value_or(now ^ 0x5deece66dLL));
    const bool nameBasedFormat = settings.edition != Edition::Java112 && settings.edition != Edition::McRegion;
    const qint64 dimensionSeed = world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed;
    const bool surfacePlants = std::any_of(world.cells.cbegin(), world.cells.cend(), [](const Cell &cell) {
        return cell.present && SurfaceObjects::places(cell.terrain);
    });
    std::optional<SurfaceObjects> surfaceObjects;
    if (surfacePlants) { surfaceObjects.emplace(dimensionSeed, nameBasedFormat); }
    std::optional<SurfaceObjectContext> surfaceContext;
    if (surfaceObjects) { surfaceContext.emplace(SurfaceObjectContext{*surfaceObjects, catalog, plantsRandom, dimensionSeed}); }
    // Floating Dimension layers (FloatingLayerExporter), in Layer.compareTo order like the other first pass exporters.
    const auto buildFloatingIslands = [&](const World &world, const QMap<int, const World *> &floatingFloors, std::vector<FloatingIslands> &floatingIslands) {
        std::vector<std::pair<QString, const TunnelLayer *>> ordered;
        for (auto it = world.tunnelLayers.cbegin(); it != world.tunnelLayers.cend(); ++it) {
            if (it->floating && it->exportLayer && !it->painted.isEmpty() && it->painted.count(true)) { ordered.emplace_back(it.key(), &it.value()); }
        }
        std::stable_sort(ordered.begin(), ordered.end(), [](const auto &a, const auto &b) {
            const auto &x = *a.second, &y = *b.second;
            if (x.exportIndex || y.exportIndex) {
                if (x.exportIndex && y.exportIndex) { return *x.exportIndex < *y.exportIndex; }
                return x.exportIndex.has_value();
            }
            if (!x.palette.isNull() && !y.palette.isNull() && x.palette != y.palette) { return x.palette < y.palette; }
            if (x.palette.isNull() != y.palette.isNull()) { return !x.palette.isNull(); }
            return x.name < y.name || (x.name == y.name && a.first < b.first);
        });
        const qint64 outerSeed = world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed;
        for (const auto &[id, layer] : ordered) {
            require(layer->floorDimensionId && floatingFloors.contains(*layer->floorDimensionId),
                    "A Floating Dimension layer has no floating dimension in this project.");
            const auto *floor = floatingFloors.value(*layer->floorDimensionId);
            // The floating dimension's second pass layers (Plants, trees, Custom Objects, Frost) run with the layer's
            // ADD_FEATURES stage; its first pass and carving layers are not exported yet.
            // WorldPainter does not support Caves, Caverns, Chasms, Resources, tunnel layers and Underground Pockets on
            // floor dimensions (TunnelLayer.isLayerTypeSupportedForFloatingFloorDimension), and fails on Combined
            // Layers there.
            require(floor->tunnelLayers.isEmpty() && floor->combinedLayers.isEmpty() && floor->undergroundPockets.isEmpty() &&
                    std::none_of(floor->cells.cbegin(), floor->cells.cend(), [](const Cell &cell) {
                        return cell.present && (cell.resourceLevel || cell.cavernLevel || cell.chasmLevel || cell.caveLevel);
                    }),
                    "WorldPainter does not export Resources, Underground Pockets, Combined, tunnel and cave layers on a floating dimension.");
            const qint64 floorSeed = floor->surfaceSettings ? floor->surfaceSettings->terrainSeed : floor->seed;
            floatingIslands.push_back(FloatingIslands{layer, floor, std::make_unique<TunnelHelper>(world, *layer, outerSeed, floor,
                                                          exportRange(world, settings.edition, key).minY),
                                                      std::make_unique<SurfacePattern>(*floor, settings, key, catalog),
                                                      std::make_unique<SurfaceObjects>(floorSeed, nameBasedFormat), floorSeed});
            floatingIslands.back().pattern->shareStoneRandom(&stoneMixRandom);
        }
    };
    std::vector<FloatingIslands> floatingIslands, roofIslands;
    buildFloatingIslands(world, floatingFloors, floatingIslands);
    if (ceiling) { buildFloatingIslands(*ceiling, ceilingFloatingFloors, roofIslands); }
    // Cave floor dimensions of Custom Cave/Tunnel layers with a floor dimension.
    std::map<const TunnelLayer *, std::pair<const World *, std::unique_ptr<SurfacePattern>>> caveFloorPatterns;
    const auto buildCaveFloors = [&](const World &world, const QMap<int, const World *> &caveFloors) {
    for (const auto &layer : world.tunnelLayers) {
        if (layer.floating || layer.floorMode != TunnelLayer::Mode::CustomDimension || !layer.floorDimensionId) { continue; }
        if (!layer.exportLayer || layer.painted.isEmpty() || !layer.painted.count(true)) { continue; }
        require(caveFloors.contains(*layer.floorDimensionId), "A Custom Cave/Tunnel layer has no floor dimension in this project.");
        const auto *floor = caveFloors.value(*layer.floorDimensionId);
        // The cave floor dimension's second pass layers (Plants, trees, Custom Objects, Frost) run with the tunnel's
        // ADD_FEATURES stage; its first pass and carving layers are not exported yet.
        // WorldPainter does not support Caves, Caverns, Chasms, Resources, tunnel layers and Underground Pockets on
        // cave floor dimensions (TunnelLayer.isLayerTypeSupportedForCaveFloorDimension), and fails on Combined Layers
        // there.
        require(floor->tunnelLayers.isEmpty() && floor->combinedLayers.isEmpty() && floor->undergroundPockets.isEmpty() &&
                std::none_of(floor->cells.cbegin(), floor->cells.cend(), [](const Cell &cell) {
                    return cell.present && (cell.resourceLevel || cell.cavernLevel || cell.chasmLevel || cell.caveLevel);
                }),
                "WorldPainter does not export Resources, Underground Pockets, Combined, tunnel and cave layers on a cave floor dimension.");
        auto floorPattern = std::make_unique<SurfacePattern>(*floor, settings, key, catalog);
        floorPattern->shareStoneRandom(&stoneMixRandom);
        caveFloorPatterns.emplace(&layer, std::pair{floor, std::move(floorPattern)});
    }
    };
    buildCaveFloors(world, caveFloors);
    if (ceiling) { buildCaveFloors(*ceiling, ceilingCaveFloors); }
    const auto renderTerrain = [&](int x, int z, RenderedChunk *prefilled = nullptr) {
        if (selection && !selection->contains(x * ChunkSize, z * ChunkSize)) { return RenderedChunk{}; }
        auto surface = renderChunk(world, x, z, settings, key, pattern, surfaceContext ? &*surfaceContext : nullptr, false, prefilled);
        surface.populate = !surface.blocks.empty() && (world.populate || surface.columns[0].populate);
        if (surface.blocks.empty() && extension) {
            const QPoint position(x * ChunkSize, z * ChunkSize);
            const bool inside = worldTile(x, z);
            if (borderTile(x, z) || (finiteBorder && inside && world.bounds.contains(position) &&
                                     world.at(position).hasHiddenHeightSample)) {
                surface = renderEdge(world, x, z, settings, key, pattern, borderTerrain, false);
                surface.populate = world.populate;
            } else if (wall && !inside) {
                for (const QPoint step : {QPoint(-1, 0), QPoint(0, -1), QPoint(1, 0), QPoint(0, 1)}) {
                    if (finiteBorder ? borderTile(x + step.x(), z + step.y()) : worldTile(x + step.x(), z + step.y())) {
                        surface = renderEdge(world, x, z, settings, key, pattern, borderTerrain, true);
                        surface.populate = world.populate;
                        break;
                    }
                }
            }
        }
        for (const auto &island : floatingIslands) { renderFloating(surface, x, z, world, island, settings, catalog, plantsRandom); }
        if (ceiling) {
            auto roof = renderChunk(*ceiling, x, z, ceilingOptions, key, *ceilingPattern);
            // The ceiling's first pass includes its Floating Dimension layers, in the ceiling's own frame.
            for (const auto &island : roofIslands) { renderFloating(roof, x, z, *ceiling, island, ceilingOptions, catalog, plantsRandom); }
            mergeCeiling(surface, roof, *ceiling, !pattern.bottomless());
        }
        return surface;
    };
    JavaRandom fluidRandom(now);
    const auto caverns = world.cavernSettings.value_or(defaultCaveSettings(Layer::Caverns));
    const auto chasms = world.chasmSettings.value_or(defaultCaveSettings(Layer::Chasms));
    const auto caves = world.caveSettings.value_or(defaultCaveSettings(Layer::Caves));
    const auto present = [&](Layer layer, const CaveLayerSettings &cave) {
        return cave.minimumIntensity || std::any_of(world.cells.cbegin(), world.cells.cend(),
            [&](const Cell &cell) { return cell.present && caveIntensity(layer, cell, cave) > 0; });
    };
    const bool tunnels = settings.includeCaverns && present(Layer::Caves, caves);
    const bool decorations = settings.includeCaverns && settings.includeCaveDecorations;
    const bool decorateTunnels = decorations && tunnels && decoratesCaves(caves, settings.edition);
    const bool decorateCaverns = decorations && decoratesCaves(caverns, settings.edition) && present(Layer::Caverns, caverns);
    const bool decorateChasms = decorations && decoratesCaves(chasms, settings.edition) && present(Layer::Chasms, chasms);
    // The ceiling's second pass carves its Caves and decorates its Caverns and Chasms through an inverted view of the
    // region, after the surface's second pass (AbstractWorldExporter with an InvertedWorld). Its Caverns and Chasms
    // themselves are carved with its terrain.
    struct RoofCaves {
        CaveLayerSettings caverns, chasms, caves;
        bool tunnels = false, decorateTunnels = false, decorateCaverns = false, decorateChasms = false;
        std::vector<const TunnelLayer *> tunnelLayers;
        FrostSettings frostSettings;
        bool frost = false;
    };
    std::optional<RoofCaves> roofCaves;
    if (ceiling) {
        const auto &roof = *ceiling;
        RoofCaves plan;
        plan.caverns = roof.cavernSettings.value_or(defaultCaveSettings(Layer::Caverns));
        plan.chasms = roof.chasmSettings.value_or(defaultCaveSettings(Layer::Chasms));
        plan.caves = roof.caveSettings.value_or(defaultCaveSettings(Layer::Caves));
        const auto roofPresent = [&](Layer layer, const CaveLayerSettings &cave) {
            return cave.minimumIntensity || std::any_of(roof.cells.cbegin(), roof.cells.cend(),
                [&](const Cell &cell) { return cell.present && caveIntensity(layer, cell, cave) > 0; });
        };
        plan.tunnels = settings.includeCaverns && roofPresent(Layer::Caves, plan.caves);
        plan.decorateTunnels = decorations && plan.tunnels && decoratesCaves(plan.caves, settings.edition);
        plan.decorateCaverns = decorations && decoratesCaves(plan.caverns, settings.edition) && roofPresent(Layer::Caverns, plan.caverns);
        plan.decorateChasms = decorations && decoratesCaves(plan.chasms, settings.edition) && roofPresent(Layer::Chasms, plan.chasms);
        if (settings.includeCaverns) {
            std::vector<std::pair<QString, const TunnelLayer *>> ordered;
            for (auto it = roof.tunnelLayers.cbegin(); it != roof.tunnelLayers.cend(); ++it) {
                if (it->exportLayer && !it->painted.isEmpty() && it->painted.count(true)) { ordered.emplace_back(it.key(), &it.value()); }
            }
            std::stable_sort(ordered.begin(), ordered.end(), [](const auto &a, const auto &b) {
                const auto &x = *a.second, &y = *b.second;
                if (x.exportIndex || y.exportIndex) {
                    if (x.exportIndex && y.exportIndex) { return *x.exportIndex < *y.exportIndex; }
                    return x.exportIndex.has_value();
                }
                if (!x.palette.isNull() && !y.palette.isNull() && x.palette != y.palette) { return x.palette < y.palette; }
                if (x.palette.isNull() != y.palette.isNull()) { return !x.palette.isNull(); }
                return x.name < y.name || (x.name == y.name && a.first < b.first);
            });
            for (const auto &[id, layer] : ordered) {
                if (!layer->floating) { plan.tunnelLayers.push_back(layer); }
            }
        }
        plan.frostSettings = roof.frostSettings.value_or(FrostSettings{});
        plan.frost = plan.frostSettings.everywhere ||
            std::any_of(roof.cells.cbegin(), roof.cells.cend(), [](const Cell &cell) { return cell.present && hasLayer(cell, Layer::Frost); });
        roofCaves = std::move(plan);
    }
    const auto roofNeeds = [&](auto member) {
        return roofCaves && ((roofCaves->decorateTunnels && roofCaves->caves.*member) || (roofCaves->decorateCaverns && roofCaves->caverns.*member) ||
                             (roofCaves->decorateChasms && roofCaves->chasms.*member));
    };
    std::optional<DripstoneBlocks> dripstone;
    if (settings.edition <= Edition::Java117 &&
        ((decorateTunnels && caves.dripstone) || (decorateCaverns && caverns.dripstone) || (decorateChasms && chasms.dripstone) ||
         roofNeeds(&CaveLayerSettings::dripstone))) {
        dripstone.emplace(catalog);
    }
    const auto *dripstoneBlocks = dripstone ? &*dripstone : nullptr;
    std::optional<LushCaveBlocks> lush;
    if (settings.edition <= Edition::Java117 &&
        ((decorateTunnels && caves.lush) || (decorateCaverns && caverns.lush) || (decorateChasms && chasms.lush) ||
         roofNeeds(&CaveLayerSettings::lush))) {
        lush.emplace(catalog);
    }
    const auto *lushBlocks = lush ? &*lush : nullptr;
    JavaRandom plantVariants(world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed);
    // Java's fluids pass marks uncontained water and lava for update; Minecraft 1.15 and later store those as ticks.
    const bool fluids = settings.scheduleFluids && (!usesOldBuildHeight(settings.edition) || settings.edition == Edition::Java115 ||
                                                    settings.edition == Edition::Java117);
    std::vector<std::pair<QString, const PlantLayer *>> plantLayers;
    for (auto it = world.plantLayers.cbegin(); it != world.plantLayers.cend(); ++it) {
        if (it->exportLayer && !it->painted.isEmpty() && it->painted.count(true)) { plantLayers.emplace_back(it.key(), &it.value()); }
    }
    std::stable_sort(plantLayers.begin(), plantLayers.end(), [](const auto &a, const auto &b) {
        return plantLayerOrder(*a.second, a.first, *b.second, b.first);
    });
    // Custom Cave/Tunnel layers (priority 22) carve between Chasms and Caves, in Layer.compareTo order.
    std::vector<const TunnelLayer *> tunnelLayers;
    if (settings.includeCaverns) {
        std::vector<std::pair<QString, const TunnelLayer *>> ordered;
        for (auto it = world.tunnelLayers.cbegin(); it != world.tunnelLayers.cend(); ++it) {
            if (it->floating) { continue; }
            if (it->exportLayer && !it->painted.isEmpty() && it->painted.count(true)) { ordered.emplace_back(it.key(), &it.value()); }
        }
        std::stable_sort(ordered.begin(), ordered.end(), [](const auto &a, const auto &b) {
            const auto &x = *a.second, &y = *b.second;
            if (x.exportIndex || y.exportIndex) {
                if (x.exportIndex && y.exportIndex) { return *x.exportIndex < *y.exportIndex; }
                return x.exportIndex.has_value();
            }
            if (!x.palette.isNull() && !y.palette.isNull() && x.palette != y.palette) { return x.palette < y.palette; }
            if (x.palette.isNull() != y.palette.isNull()) { return !x.palette.isNull(); }
            return x.name < y.name || (x.name == y.name && a.first < b.first);
        });
        for (const auto &[id, layer] : ordered) { tunnelLayers.push_back(layer); }
    }
    // Second pass custom layers in Layer.compareTo order: export index, then priority (Plants 35, Custom Objects 50),
    // palette and name.
    struct FeatureLayer {
        std::optional<int> exportIndex;
        int priority;
        QString palette, name, id;
        const PlantLayer *plants = nullptr;
        const CustomObjectLayer *objects = nullptr;
        // A built-in tree layer when neither plants nor objects are set.
        Layer tree = Layer::Trees;
    };
    std::vector<FeatureLayer> featureLayers;
    // The built-in tree layers export where they are painted, or everywhere when their settings set a minimum level.
    for (int i = 0; i < int(TreeLayers.size()); ++i) {
        const auto tree = TreeLayers[i];
        const bool everywhere = world.treeSettings[i] && world.treeSettings[i]->minimumLevel > 0;
        if (everywhere || std::any_of(world.cells.cbegin(), world.cells.cend(), [i](const Cell &cell) { return cell.forest[i] != 0; })) {
            featureLayers.push_back({std::nullopt, treeLayerPriority(tree), QString(), QString::fromLatin1(name(tree)), QString(), nullptr, nullptr, tree});
        }
    }
    for (const auto &[id, layer] : plantLayers) { featureLayers.push_back({layer->exportIndex, 35, layer->palette, layer->name, id, layer, nullptr}); }
    for (auto it = world.objectLayers.cbegin(); it != world.objectLayers.cend(); ++it) {
        if (!it->exportLayer || it->painted.isEmpty() || it->painted.count('\0') == it->painted.size()) { continue; }
        featureLayers.push_back({it->exportIndex, 50, it->palette, it->name, it.key(), nullptr, &it.value()});
    }
    std::stable_sort(featureLayers.begin(), featureLayers.end(), [](const FeatureLayer &a, const FeatureLayer &b) {
        if (a.exportIndex || b.exportIndex) {
            if (a.exportIndex && b.exportIndex) { return *a.exportIndex < *b.exportIndex; }
            return a.exportIndex.has_value();
        }
        if (a.priority != b.priority) { return a.priority < b.priority; }
        if (!a.palette.isNull() && !b.palette.isNull() && a.palette != b.palette) { return a.palette < b.palette; }
        if (a.palette.isNull() != b.palette.isNull()) { return !a.palette.isNull(); }
        return a.name < b.name || (a.name == b.name && a.id < b.id);
    });
    // A floor dimension's second pass layers in Layer.compareTo order, for AbstractTunnelLayerExporter.addFeatures.
    struct FloorFeatures {
        std::vector<FeatureLayer> layers;
        bool frost = false;
        FrostSettings frostSettings;
        // The floor dimension with every column of its tiles present, as its Java exporters see it.
        std::shared_ptr<World> whole;
    };
    const auto floorFeaturesOf = [&](const World &floor) {
        FloorFeatures result;
        result.whole = std::make_shared<World>(floor);
        for (auto &cell : result.whole->cells) {
            if (cell.hasHiddenHeightSample) { cell.present = true; }
        }
        for (int i = 0; i < int(TreeLayers.size()); ++i) {
            const auto tree = TreeLayers[i];
            const bool everywhere = floor.treeSettings[i] && floor.treeSettings[i]->minimumLevel > 0;
            if (everywhere || std::any_of(floor.cells.cbegin(), floor.cells.cend(), [i](const Cell &cell) { return cell.forest[i] != 0; })) {
                result.layers.push_back({std::nullopt, treeLayerPriority(tree), QString(), QString::fromLatin1(name(tree)), QString(), nullptr, nullptr, tree});
            }
        }
        for (auto it = floor.plantLayers.cbegin(); it != floor.plantLayers.cend(); ++it) {
            if (it->exportLayer && !it->painted.isEmpty() && it->painted.count(true)) {
                result.layers.push_back({it->exportIndex, 35, it->palette, it->name, it.key(), &it.value(), nullptr});
            }
        }
        for (auto it = floor.objectLayers.cbegin(); it != floor.objectLayers.cend(); ++it) {
            if (!it->exportLayer || it->painted.isEmpty() || it->painted.count('\0') == it->painted.size()) { continue; }
            result.layers.push_back({it->exportIndex, 50, it->palette, it->name, it.key(), nullptr, &it.value()});
        }
        std::stable_sort(result.layers.begin(), result.layers.end(), [](const FeatureLayer &a, const FeatureLayer &b) {
            if (a.exportIndex || b.exportIndex) {
                if (a.exportIndex && b.exportIndex) { return *a.exportIndex < *b.exportIndex; }
                return a.exportIndex.has_value();
            }
            if (a.priority != b.priority) { return a.priority < b.priority; }
            if (a.plants && b.plants) { return plantLayerOrder(*a.plants, a.id, *b.plants, b.id); }
            if (!a.palette.isNull() && !b.palette.isNull() && a.palette != b.palette) { return a.palette < b.palette; }
            if (a.palette.isNull() != b.palette.isNull()) { return !a.palette.isNull(); }
            return a.name < b.name || (a.name == b.name && a.id < b.id);
        });
        result.frostSettings = floor.frostSettings.value_or(FrostSettings{});
        result.frost = result.frostSettings.everywhere ||
            std::any_of(floor.cells.cbegin(), floor.cells.cend(), [](const Cell &cell) { return cell.present && hasLayer(cell, Layer::Frost); });
        return result;
    };
    // The surface's Custom Cave/Tunnel and Floating Dimension layers in Layer.compareTo order, with the floor dimension
    // whose second pass layers their ADD_FEATURES stage runs.
    std::map<const World *, FloorFeatures> floorFeatures;
    const auto tunnelFeaturesOf = [&](const World &world, const std::vector<FloatingIslands> &floatingIslands) {
        std::vector<std::pair<const TunnelLayer *, const World *>> featureTunnels;
        std::vector<std::pair<QString, const TunnelLayer *>> ordered;
        if (settings.includeCaverns) {
            for (auto it = world.tunnelLayers.cbegin(); it != world.tunnelLayers.cend(); ++it) {
                if (it->floating) { continue; }
                if (it->exportLayer && !it->painted.isEmpty() && it->painted.count(true)) { ordered.emplace_back(it.key(), &it.value()); }
            }
        }
        for (const auto &island : floatingIslands) {
            for (auto it = world.tunnelLayers.cbegin(); it != world.tunnelLayers.cend(); ++it) {
                if (&it.value() == island.layer) { ordered.emplace_back(it.key(), island.layer); }
            }
        }
        std::stable_sort(ordered.begin(), ordered.end(), [](const auto &a, const auto &b) {
            const auto &x = *a.second, &y = *b.second;
            if (x.exportIndex || y.exportIndex) {
                if (x.exportIndex && y.exportIndex) { return *x.exportIndex < *y.exportIndex; }
                return x.exportIndex.has_value();
            }
            if (!x.palette.isNull() && !y.palette.isNull() && x.palette != y.palette) { return x.palette < y.palette; }
            if (x.palette.isNull() != y.palette.isNull()) { return !x.palette.isNull(); }
            return x.name < y.name || (x.name == y.name && a.first < b.first);
        });
        for (const auto &[id, layer] : ordered) {
            const World *floor = nullptr;
            if (layer->floating) {
                for (const auto &island : floatingIslands) { if (island.layer == layer) { floor = island.floor; } }
            } else if (const auto found = caveFloorPatterns.find(layer); found != caveFloorPatterns.end()) {
                floor = found->second.first;
            }
            if (floor && !floorFeatures.contains(floor)) {
                auto features = floorFeaturesOf(*floor);
                if (features.layers.empty() && !features.frost) { floor = nullptr; }
                else { floorFeatures.emplace(floor, std::move(features)); }
            }
            featureTunnels.emplace_back(layer, floor);
        }
        return featureTunnels;
    };
    const auto featureTunnels = tunnelFeaturesOf(world, floatingIslands);
    const auto roofFeatureTunnels = ceiling ? tunnelFeaturesOf(*ceiling, roofIslands) : std::vector<std::pair<const TunnelLayer *, const World *>>{};
    // The ceiling's second pass (AbstractWorldExporter with an InvertedWorld): its Plants, tree and Custom Objects layers,
    // after the surface's. Java drops the ceiling's object fixups.
    std::vector<FeatureLayer> ceilingFeatures;
    if (ceiling) {
        const auto &roof = *ceiling;
        for (int i = 0; i < int(TreeLayers.size()); ++i) {
            const auto tree = TreeLayers[i];
            const bool everywhere = roof.treeSettings[i] && roof.treeSettings[i]->minimumLevel > 0;
            if (everywhere || std::any_of(roof.cells.cbegin(), roof.cells.cend(), [i](const Cell &cell) { return cell.forest[i] != 0; })) {
                ceilingFeatures.push_back({std::nullopt, treeLayerPriority(tree), QString(), QString::fromLatin1(name(tree)), QString(), nullptr, nullptr, tree});
            }
        }
        for (auto it = roof.plantLayers.cbegin(); it != roof.plantLayers.cend(); ++it) {
            if (it->exportLayer && !it->painted.isEmpty() && it->painted.count(true)) {
                ceilingFeatures.push_back({it->exportIndex, 35, it->palette, it->name, it.key(), &it.value(), nullptr});
            }
        }
        for (auto it = roof.objectLayers.cbegin(); it != roof.objectLayers.cend(); ++it) {
            if (!it->exportLayer || it->painted.isEmpty() || it->painted.count('\0') == it->painted.size()) { continue; }
            ceilingFeatures.push_back({it->exportIndex, 50, it->palette, it->name, it.key(), nullptr, &it.value()});
        }
        std::stable_sort(ceilingFeatures.begin(), ceilingFeatures.end(), [](const FeatureLayer &a, const FeatureLayer &b) {
            if (a.exportIndex || b.exportIndex) {
                if (a.exportIndex && b.exportIndex) { return *a.exportIndex < *b.exportIndex; }
                return a.exportIndex.has_value();
            }
            if (a.priority != b.priority) { return a.priority < b.priority; }
            if (a.plants && b.plants) { return plantLayerOrder(*a.plants, a.id, *b.plants, b.id); }
            if (!a.palette.isNull() && !b.palette.isNull() && a.palette != b.palette) { return a.palette < b.palette; }
            if (a.palette.isNull() != b.palette.isNull()) { return !a.palette.isNull(); }
            return a.name < b.name || (a.name == b.name && a.id < b.id);
        });
    }
    const bool legacyFlow = settings.scheduleFluids && (settings.edition == Edition::Java112 || settings.edition == Edition::McRegion);
    // Java post processes every export, so every region is rendered into a cache first.
    const bool cacheRegion = true;
    const bool hasVoid = std::any_of(world.cells.cbegin(), world.cells.cend(), [](const Cell &cell) { return hasLayer(cell, Layer::Void); });
    // Java computes leaf distances (the LEAVES step) for 1.15 and later.
    const bool leafDistances = settings.calculateLeafDistances && settings.edition <= Edition::Java115;
    const bool legacyWriter = settings.edition == Edition::Java112 || settings.edition == Edition::Java115 || settings.edition == Edition::Java117;
    // Java exports the Frost layer when the dimension uses it or its settings apply it everywhere.
    const FrostSettings frostSettings = world.frostSettings.value_or(FrostSettings{});
    const bool frostLayer = frostSettings.everywhere ||
        std::any_of(world.cells.cbegin(), world.cells.cend(), [](const Cell &cell) { return cell.present && hasLayer(cell, Layer::Frost); });
    // Objects that cross a region border are placed by WorldPainter's fixups after the surrounding regions have been
    // written. The exporter keeps the chunks those objects can reach: a band along each region edge as wide as the
    // largest object, plus the blocks the post-processing reads around it.
    const bool objectFixups = std::any_of(featureLayers.cbegin(), featureLayers.cend(), [](const FeatureLayer &layer) { return layer.objects; }) ||
        std::any_of(floorFeatures.cbegin(), floorFeatures.cend(), [](const auto &entry) {
            return std::any_of(entry.second.layers.cbegin(), entry.second.layers.cend(), [](const FeatureLayer &layer) { return layer.objects; }); });
    int fixupReach = 0;
    for (const auto &layer : featureLayers) {
        if (!layer.objects) { continue; }
        for (const auto &object : layer.objects->objects) { fixupReach = std::max({fixupReach, object.size.x, object.size.y}); }
    }
    for (const auto &[floor, features] : floorFeatures) {
        for (const auto &layer : features.layers) {
            if (!layer.objects) { continue; }
            for (const auto &object : layer.objects->objects) { fixupReach = std::max({fixupReach, object.size.x, object.size.y}); }
        }
    }
    // Objects are anchored up to 16 blocks outside the region (its border chunks) and reach one object width further;
    // the post-processing reads one block around them.
    const int fixupBand = (16 + fixupReach + 2 + ChunkSize - 1) / ChunkSize;
    RenderCache retained;
    std::set<std::pair<int, int>> written;
    std::set<std::pair<int, int>> exportedRegions;
    JavaPointMap<std::vector<ObjectPlacementFixup>> pendingFixups;
    const int fixupMinHeight = exportRange(world, settings.edition, key).minY;
    const int fixupMaxHeight = exportRange(world, settings.edition, key).maxY + 1;
    // MC118AnvilChunk entities go into region files of their own, next to the region directory.
    const QString entityDirectory = QFileInfo(regionDirectory).path() == u"." ? QStringLiteral("entities")
                                                                           : QFileInfo(regionDirectory).path() + QStringLiteral("/entities");
    const auto entityRegionFile = [&](int chunkX, int chunkZ) {
        require(output.mkpath(entityDirectory), "Could not create the entities directory.");
        return output.filePath(QStringLiteral("%1/r.%2.%3.mca").arg(entityDirectory).arg(floorDiv(chunkX, RegionSize)).arg(floorDiv(chunkZ, RegionSize)));
    };
    const auto regionFile = [&](int chunkX, int chunkZ) {
        const auto extension = settings.edition == Edition::McRegion ? "mcr" : "mca";
        return output.filePath(QStringLiteral("%1/r.%2.%3.%4").arg(regionDirectory).arg(floorDiv(chunkX, RegionSize))
                                   .arg(floorDiv(chunkZ, RegionSize)).arg(extension));
    };
    // AbstractWorldExporter.performFixups.
    const auto performFixups = [&](const std::vector<std::pair<QPoint, std::vector<ObjectPlacementFixup> *>> &batches) {
        std::map<QString, std::unique_ptr<JavaRegionFile>> files;
        FixupWorld target(retained, written, catalog, fixupMinHeight, fixupMaxHeight, nameBasedFormat, [&](QPoint position) {
            auto &chunk = retained.at({position.x(), position.y()});
            chunk.reread = true;
            std::vector<int> sections;
            const auto data = chunkData(chunk, position.x(), position.y(), now, settings, catalog, chunk.light, &sections);
            chunk.diskSections = std::move(sections);
            chunk.diskBlockEntities = chunk.blockEntities.size();
            auto &file = files[regionFile(position.x(), position.y())];
            if (!file) { file = std::make_unique<JavaRegionFile>(regionFile(position.x(), position.y())); }
            file->write(position.x(), position.y(), data, quint32(now / 1000));
            if (const auto entityData = entityChunkData(chunk, position.x(), position.y(), settings); !entityData.isEmpty()) {
                const auto path = entityRegionFile(position.x(), position.y());
                auto &entityFile = files[path];
                if (!entityFile) { entityFile = std::make_unique<JavaRegionFile>(path); }
                entityFile->write(position.x(), position.y(), entityData, quint32(now / 1000));
            }
            chunk.diskEntities = chunk.entities.size();
        });
        JavaRandom fixupFrostRandom(now);
        std::optional<FixupBlockProperties> fixupProperties;
        if ((settings.includeLighting || leafDistances) && settings.edition != Edition::McRegion) {
            fixupProperties.emplace(FixupChunkAccess{&target}, catalog, fixupMinHeight, fixupMaxHeight, settings.includeLighting && settings.dimension.skyLight,
                                    settings.includeLighting && settings.dimension.blockLight, leafDistances,
                                    settings.edition == Edition::Java112 ? 3 : 1, settings.dimension.removeFloatingLeaves);
        }
        for (const auto &[region, fixups] : batches) {
            for (const auto &fixup : *fixups) {
                // WPObjectFixup.fixup measures against the exported dimension, also for a floor dimension's objects.
                const World &placedIn = world;
                if (!applyObjectFixup(placedIn, fixup, target, pattern.bottomless())) { continue; }
                const int x1 = fixup.x1(), x2 = fixup.x2() - 1, y1 = fixup.y1(), y2 = fixup.y2() - 1;
                // WPObjectFixup reapplies Frost over the object: with default settings where the object stands on Frost,
                // otherwise only when the dimension's Frost settings apply everywhere.
                const QPoint origin(fixup.x, fixup.y);
                if (placedIn.contains(origin) && hasLayer(placedIn.at(origin), Layer::Frost)) {
                    frostColumns(target, placedIn, x1, x2, y1, y2, FrostSettings{}, fixupFrostRandom);
                } else if (placedIn.frostSettings && placedIn.frostSettings->everywhere) {
                    frostColumns(target, placedIn, x1, x2, y1, y2, *placedIn.frostSettings, fixupFrostRandom);
                }
                const int minZ = std::max(fixup.z1() - 1, fixupMinHeight), maxZ = std::min(fixup.z2() + 1, fixupMaxHeight) - 1;
                postProcessObjects(target, x1, x2, y1, y2, minZ, maxZ, persistentLeaves);
                removeUnsupportedPlants(target, x1, x2, y1, y2, minZ, maxZ, settings.dimension);
                if (fluids && !legacyFlow) { markFluidUpdates(target, x1, x2, y1, y2, minZ, maxZ, fluidRandom, settings.dimension.flowWater, settings.dimension.flowLava); }
                if (legacyFlow) { flowLegacyFluidsBox(target, retained, x1, x2, y1, y2, minZ, maxZ, catalog, settings.dimension.flowWater, settings.dimension.flowLava); }
                if (fixupProperties) {
                    // Java's box: one block around the object, from four blocks below it, in Minecraft coordinates.
                    const int boxMinZ = minZ, boxMaxZ = maxZ + 1;
                    fixupProperties->run(fixup.x1() - 1, fixup.x2() + 1, std::clamp(boxMinZ - 4, fixupMinHeight, fixupMaxHeight - 1), boxMaxZ,
                                         fixup.y1() - 1, fixup.y2() + 1);
                }
            }
        }
        target.close();
    };
    // AbstractWorldExporter.performFixupsIfNecessary, then release the chunks no further fixup can reach.
    const auto performReadyFixups = [&] {
        const auto ready = [&](QPoint region) {
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dz == 0) { continue; }
                    const std::pair neighbor(region.y() + dz, region.x() + dx);
                    if (regions.contains(neighbor) && !exportedRegions.contains(neighbor)) { return false; }
                }
            }
            return true;
        };
        JavaPointMap<std::vector<ObjectPlacementFixup>> mine;
        for (const auto &[region, fixups] : pendingFixups.ordered()) {
            if (ready(region)) { mine[region] = std::move(*fixups); }
        }
        for (const auto &[region, fixups] : mine.ordered()) { pendingFixups.remove(region); }
        if (!mine.empty() && !settings.firstPassesOnly) {
            std::vector<std::pair<QPoint, std::vector<ObjectPlacementFixup> *>> batches;
            for (const auto &[region, fixups] : mine.ordered()) { batches.emplace_back(region, fixups); }
            performFixups(batches);
        }
        for (auto it = retained.begin(); it != retained.end();) {
            const int rx = floorDiv(it->first.first, RegionSize), rz = floorDiv(it->first.second, RegionSize);
            bool done = true;
            for (int dz = -1; dz <= 1 && done; ++dz) {
                for (int dx = -1; dx <= 1 && done; ++dx) {
                    const std::pair neighbor(rz + dz, rx + dx);
                    if (regions.contains(neighbor) && (!exportedRegions.contains(neighbor) || pendingFixups.contains({rx + dx, rz + dz}))) {
                        done = false;
                    }
                }
            }
            it = done ? retained.erase(it) : std::next(it);
        }
    };
    // Custom terrain in noise mode draws from one random generator in chunk order while filling the columns.
    const bool parallelFill = std::none_of(world.customTerrain.cbegin(), world.customTerrain.cend(), [](const CustomTerrain &terrain) {
        return terrain.mode == CustomTerrain::Mode::Noise;
    }) && !(ceiling && std::any_of(ceiling->customTerrain.cbegin(), ceiling->customTerrain.cend(), [](const CustomTerrain &terrain) {
        return terrain.mode == CustomTerrain::Mode::Noise;
    }));
    const bool profiling = qEnvironmentVariableIsSet("WP_PROFILE");
    std::map<QString, qint64> phaseNanos;
    QElapsedTimer phaseTimer;
    const auto phase = [&](const char *name) {
        if (!profiling) { return; }
        static QString current;
        if (!current.isEmpty()) { phaseNanos[current] += phaseTimer.nsecsElapsed(); }
        current = QString::fromLatin1(name);
        phaseTimer.restart();
    };
    // Regions are processed as a pipeline. Filling the next region's terrain and encoding the previous region's chunks
    // have no order-dependent state, so they run on other threads while this thread does the stages that draw from
    // shared random generators or add blocks to the catalog, in Java's region order.
    struct RegionJob {
        int rx = 0, rz = 0, minX = 0, maxX = 0, minZ = 0, maxZ = 0;
        RenderCache cache;
        std::vector<ObjectPlacementFixup> fixups;
        std::vector<std::pair<int, int>> writeOrder;
        std::vector<QByteArray> bytes;
        std::vector<std::vector<int>> sections;
        std::future<void> encoding;
    };
    const bool xMajor = usesWorldPainterCodec(settings);
    const bool light = settings.includeLighting;
    const auto regionBounds = [&](int rx, int rz) {
        return std::array<int, 4>{std::max(left, rx * RegionSize), std::min(right, rx * RegionSize + RegionSize - 1),
                                  std::max(top, rz * RegionSize), std::min(bottom, rz * RegionSize + RegionSize - 1)};
    };
    const auto fillRegion = [&](int rx, int rz) {
        RenderCache prefilled;
        if (!parallelFill) { return prefilled; }
        const auto [minX, maxX, minZ, maxZ] = regionBounds(rx, rz);
        std::vector<std::pair<int, int>> fill;
        for (int x = minX - 1; x <= maxX + 1; ++x) {
            for (int z = minZ - 1; z <= maxZ + 1; ++z) {
                if (!selection || selection->contains(x * ChunkSize, z * ChunkSize)) { fill.emplace_back(x, z); }
            }
        }
        std::vector<RenderedChunk> filled(fill.size());
        parallelFor(int(fill.size()), [&](int i) {
            filled[i] = renderChunk(world, fill[i].first, fill[i].second, settings, key, pattern, nullptr, true);
        }, true);
        for (std::size_t i = 0; i < fill.size(); ++i) {
            if (filled[i].filled) { prefilled.emplace(fill[i], std::move(filled[i])); }
        }
        return prefilled;
    };
    // Lighting, NBT and compression of every chunk, on all cores.
    // BlockPropertiesCalculator.finalise: leaves no log sustains (distance 7) that are not persistent become air.
    const bool removeFloating = leafDistances && settings.dimension.removeFloatingLeaves;
    std::vector<qint8> floatingTraits, receivingTraits;
    std::mutex traitLock;
    const auto traitOf = [&](std::vector<qint8> &traits, Block block, auto &&compute) {
        std::lock_guard guard(traitLock);
        const auto index = std::size_t(block);
        if (index >= traits.size()) { traits.resize(index + 1, -1); }
        if (traits[index] < 0) { traits[index] = compute(block) ? 1 : 0; }
        return traits[index] == 1;
    };
    const auto floatingLeaf = [&](Block block) {
        if (block < Block::Count) { return false; }
        return traitOf(floatingTraits, block, [&](Block value) {
            const auto &material = catalog.material(value);
            bool valid = false;
            const int distance = material.properties.value("distance").toInt(&valid);
            return material.id.endsWith(u"_leaves") && valid && distance > 6 && material.properties.value("persistent") != u"true";
        });
    };
    const auto receivesLight = [&](Block block) {
        return block >= Block::Count && traitOf(receivingTraits, block, [&](Block value) { return catalog.info(value).receivesLight; });
    };
    const auto encodeRegion = [&](RegionJob &job) {
        auto &cache = job.cache;
        std::vector<RenderedChunk *> targets;
        for (const auto &[x, z] : job.writeOrder) { targets.push_back(&cache.at({x, z})); }
        if (!settings.firstPassesOnly) {
            parallelFor(int(targets.size()), [&](int i) { if (!targets[i]->blocks.empty()) { finishGrass(*targets[i], catalog); } }, true);
        }
        static const RenderedChunk missing;
        const auto lookup = [&](int x, int z) -> const RenderedChunk & {
            const auto found = cache.find({x, z});
            return found == cache.end() ? missing : found->second;
        };
        std::optional<LightVolume> regionLighting;
        if (light && settings.edition == Edition::McRegion) {
            const QRect envelope(QPoint(job.minX - 1, job.minZ - 1), QPoint(job.maxX + 1, job.maxZ + 1));
            regionLighting.emplace(envelope, (exportRange(world, settings.edition, key).maxY + 1) / ChunkSize, settings.edition, catalog, lookup);
        }
        if (removeFloating) {
            // Java removes floating leaves after lighting the whole region, so every chunk is lit (with its leaves) first.
            std::vector<ChunkLight> lights(job.writeOrder.size());
            std::vector<std::vector<std::pair<int, int>>> removed(job.writeOrder.size());
            parallelFor(int(job.writeOrder.size()), [&](int i) {
                const auto [x, z] = job.writeOrder[i];
                auto &center = *targets[i];
                if (center.blocks.empty()) { return; }
                if (light) {
                    LightVolume volume(QRect(x - 1, z - 1, 3, 3), int(center.blocks.size()), settings.edition, catalog, lookup);
                    removed[i] = volume.removeFloatingLeaves(x, z, center, floatingLeaf, receivesLight);
                    lights[i] = volume.forChunk(x, z);
                    withoutSkippedLight(lights[i], settings.dimension, settings.edition);
                } else {
                    for (int section = 0; section < int(center.blocks.size()); ++section) {
                        for (int index = 0; index < int(center.blocks[section].size()); ++index) {
                            if (floatingLeaf(center.blocks[section][index])) { removed[i].emplace_back(section, index); }
                        }
                    }
                }
            }, true);
            parallelFor(int(job.writeOrder.size()), [&](int i) {
                const auto [x, z] = job.writeOrder[i];
                auto &center = *targets[i];
                if (center.blocks.empty()) { return; }
                for (const auto &[section, index] : removed[i]) { center.blocks[section][index] = Block::Air; }
                job.bytes[i] = chunkData(center, x, z, now, settings, catalog, light ? lights[i] : ChunkLight{}, &job.sections[i]);
                if (light && objectFixups) { center.light = std::move(lights[i]); }
            }, true);
            return;
        }
        parallelFor(int(job.writeOrder.size()), [&](int i) {
            const auto [x, z] = job.writeOrder[i];
            auto &center = *targets[i];
            if (light) {
                if (center.blocks.empty()) { return; }
                auto lighting = regionLighting ? regionLighting->forChunk(x, z)
                    : LightVolume(QRect(x - 1, z - 1, 3, 3), int(center.blocks.size()), settings.edition, catalog, lookup).forChunk(x, z);
                withoutSkippedLight(lighting, settings.dimension, settings.edition);
                job.bytes[i] = chunkData(center, x, z, now, settings, catalog, lighting, &job.sections[i]);
                if (objectFixups) { center.light = lighting; }
            } else {
                job.bytes[i] = chunkData(center, x, z, now, settings, catalog, {}, &job.sections[i]);
            }
        }, true);
    };
    // Writes the encoded chunks in Java's order, keeps the ones fixups may reach and performs the fixups that are ready.
    const auto finishRegion = [&](RegionJob &job) {
        phase("encode-wait");
        job.encoding.get();
        phase("write");
        const auto extension = settings.edition == Edition::McRegion ? "mcr" : "mca";
        RegionWriter region(output.filePath(QStringLiteral("%1/r.%2.%3.%4").arg(regionDirectory).arg(job.rx).arg(job.rz).arg(extension)),
                            now / 1000);
        std::optional<RegionWriter> entityRegion;
        for (std::size_t index = 0; index < job.writeOrder.size(); ++index) {
            const auto [x, z] = job.writeOrder[index];
            report(progress, 99 * done / count);
            auto &center = job.cache.at({x, z});
            const auto &data = job.bytes[index];
            region.add(x, z, data);
            if (!data.isEmpty() && !center.entities.empty()) {
                if (const auto entityData = entityChunkData(center, x, z, settings); !entityData.isEmpty()) {
                    if (!entityRegion) { entityRegion.emplace(entityRegionFile(x, z), now / 1000); }
                    entityRegion->add(x, z, entityData);
                }
            }
            if (objectFixups && !data.isEmpty()) {
                written.insert({x, z});
                const int localX = x - job.rx * RegionSize, localZ = z - job.rz * RegionSize;
                if (localX < fixupBand || localX >= RegionSize - fixupBand || localZ < fixupBand || localZ >= RegionSize - fixupBand) {
                    center.diskSections = std::move(job.sections[index]);
                    if (legacyWriter) {
                        // The legacy writers write a section when it has blocks or light other than the default.
                        center.legacyLight = settings.edition == Edition::Java112;
                        center.diskSections.clear();
                        for (int at = 0; at < int(center.blocks.size()); ++at) {
                            const auto &states = center.blocks[std::size_t(at)];
                            const bool hasBlocks = std::any_of(states.cbegin(), states.cend(), [](Block block) { return block != Block::Air; });
                            const auto *light = at < int(center.light.sections.size()) ? &center.light.sections[std::size_t(at)] : nullptr;
                            const auto lit = [](const QByteArray &array) {
                                return std::any_of(array.cbegin(), array.cend(), [](char value) { return value != 0; });
                            };
                            const bool numeric = settings.edition == Edition::Java112;
                            // McRegion stores the whole 128 block column, so Java reads every section back with its light.
                            if (settings.edition == Edition::McRegion || hasBlocks || (light && (lit(light->block) ||
                                (numeric ? light->sky.count(char(0xff)) != light->sky.size() : lit(light->sky))))) {
                                center.diskSections.push_back(center.firstSection + at);
                            }
                        }
                    }
                    // Sections that were not written have no light when Java reads the chunk back.
                    for (int at = 0; at < int(center.light.sections.size()); ++at) {
                        if (std::find(center.diskSections.cbegin(), center.diskSections.cend(), center.firstSection + at) ==
                            center.diskSections.cend()) { center.light.sections[std::size_t(at)] = {}; }
                    }
                    for (const int section : center.diskSections) {
                        const int at = section - center.firstSection;
                        if (at >= 0 && at < int(center.light.sections.size()) && !center.light.sections[std::size_t(at)].sky.isEmpty()) {
                            center.highestSkySection = std::max(center.highestSkySection, section);
                        }
                    }
                    center.diskBlockEntities = center.blockEntities.size();
                    center.diskEntities = center.entities.size();
                    retained[{x, z}] = center;
                }
            }
            ++done;
        }
        region.finish();
        if (entityRegion) { entityRegion->finish(); }
        phase("fixups");
        if (objectFixups) {
            if (settings.fixupSink && !job.fixups.empty()) {
                auto &collected = settings.fixupSink->fixups[key.id][{job.rx, job.rz}];
                collected.insert(collected.end(), job.fixups.cbegin(), job.fixups.cend());
            }
            if (!job.fixups.empty()) { pendingFixups[QPoint(job.rx, job.rz)] = std::move(job.fixups); }
            exportedRegions.insert({job.rz, job.rx});
            performReadyFixups();
        }
    };
    // AbstractWorldExporter's region order: the first two rows column by column, then row by row. A single row keeps
    // the iteration order of Java's HashSet of points.
    std::vector<std::pair<int, int>> regionOrder;
    if (!regions.empty()) {
        int lowX = std::numeric_limits<int>::max(), highX = std::numeric_limits<int>::min();
        for (const auto &[z, x] : regions) { lowX = std::min(lowX, x); highX = std::max(highX, x); }
        const int lowZ = regions.cbegin()->first, highZ = regions.crbegin()->first;
        if (lowZ == highZ) {
            JavaPointMap<bool> set;
            for (const auto &[z, x] : regions) { set[QPoint(x, z)] = true; }
            for (const auto &[point, value] : set.ordered()) { regionOrder.emplace_back(point.y(), point.x()); }
        } else {
            for (int x = lowX; x <= highX; ++x) {
                for (int z = lowZ; z <= lowZ + 1; ++z) {
                    if (regions.contains({z, x})) { regionOrder.emplace_back(z, x); }
                }
            }
            for (int z = lowZ + 2; z <= highZ; ++z) {
                for (int x = lowX; x <= highX; ++x) {
                    if (regions.contains({z, x})) { regionOrder.emplace_back(z, x); }
                }
            }
        }
    }

    std::unique_ptr<RegionJob> previous;
    std::future<RenderCache> nextFill;
    for (std::size_t regionIndex = 0; regionIndex < regionOrder.size(); ++regionIndex) {
        const auto [rz, rx] = regionOrder[regionIndex];
        auto job = std::make_unique<RegionJob>();
        job->rx = rx;
        job->rz = rz;
        const auto [minX, maxX, minZ, maxZ] = regionBounds(rx, rz);
        job->minX = minX;
        job->maxX = maxX;
        job->minZ = minZ;
        job->maxZ = maxZ;
        auto &regionFixups = job->fixups;
        JavaRandom frostRandom(qint64(quint64(now) + quint64(qint64(rx) * 65537 + rz)));
        const auto addFeatures = [&](RenderedChunk &chunk, int x, int z) {
            if (annotations) { applyAnnotations(chunk, world, {x * ChunkSize, z * ChunkSize}, annotationWool, catalog); }
        };
        auto &cache = job->cache;
        phase("render-fill");
        RenderCache prefilled = nextFill.valid() ? nextFill.get() : fillRegion(rx, rz);
        if (regionIndex + 1 < regionOrder.size() && parallelFill) {
            const auto [nextZ, nextX] = regionOrder[regionIndex + 1];
            nextFill = std::async(std::launch::async, fillRegion, nextX, nextZ);
        }
        const auto render = [&](int x, int z) -> RenderedChunk & {
            auto [it, added] = cache.try_emplace({x, z});
            if (added) {
                const auto filled = prefilled.find({x, z});
                it->second = renderTerrain(x, z, filled == prefilled.end() ? nullptr : &filled->second);
                if (filled != prefilled.end()) { prefilled.erase(filled); }
            }
            return it->second;
        };
        phase("render-finish");
        // Java's first pass creates chunks column by column (X outer); surface kelp draws from the shared plant random.
        for (int x = minX - 1; x <= maxX + 1; ++x) {
            for (int z = minZ - 1; z <= maxZ + 1; ++z) { render(x, z); }
        }
        prefilled.clear();
        const auto range = exportRange(world, settings.edition, key);
        const int minY = range.minY;
        const int maxY = range.maxY;
        const QRect core(rx * 512, rz * 512, 512, 512);
        const auto area = core.adjusted(-16, -16, 16, 16);
        const auto carveRegion = [&](RenderCache &target, const World &w, const SurfacePattern &p, const std::vector<const TunnelLayer *> &layers,
                                     bool carveCaves, bool decTunnels, bool decCaverns, bool decChasms, const CaveLayerSettings &cavesSettings,
                                     const CaveLayerSettings &cavernsSettings, const CaveLayerSettings &chasmsSettings,
                                     const std::vector<std::pair<const TunnelLayer *, const World *>> &tunnelFeatures,
                                     decltype(job->fixups) &fixups) {
            TunnelCuts cuts;
            if (!layers.empty()) {
                const auto seed = w.surfaceSettings ? w.surfaceSettings->terrainSeed : w.seed;
                const bool nameBased = settings.edition != Edition::Java112 && settings.edition != Edition::McRegion;
                for (const auto *layer : layers) {
                    const auto floor = caveFloorPatterns.find(layer);
                    carveTunnelLayer(target, w, *layer, area, minY, p.bottomless() ? minY : minY + 1, maxY, seed, catalog, nameBased,
                                     settings.edition <= Edition::Java115, settings, floor == caveFloorPatterns.end() ? nullptr : floor->second.first,
                                     floor == caveFloorPatterns.end() ? nullptr : floor->second.second.get());
                }
            }
            if (carveCaves) { carveTunnels(target, w, p, core, minY, maxY, cavesSettings, decTunnels ? &cuts : nullptr, catalog); }
            if (decCaverns) { decorateCaveLayer(target, w, p, area, Layer::Caverns, cavernsSettings, settings.edition, minY, maxY, dripstoneBlocks, lushBlocks, plantVariants); }
            if (decChasms) { decorateCaveLayer(target, w, p, area, Layer::Chasms, chasmsSettings, settings.edition, minY, maxY, dripstoneBlocks, lushBlocks, plantVariants); }
            if (std::any_of(tunnelFeatures.cbegin(), tunnelFeatures.cend(), [](const auto &entry) {
                    return entry.second || (!entry.first->floating && (!entry.first->floorLayers.isEmpty() || !entry.first->roofLayers.isEmpty())); })) {
                const int maxHeight = maxY + 1;
                CacheObjectWorld objects(target, catalog, minY, maxHeight, settings.edition != Edition::Java112 && settings.edition != Edition::McRegion);
                const auto seed = w.surfaceSettings ? w.surfaceSettings->terrainSeed : w.seed;
                for (const auto &[layer, floorWorld] : tunnelFeatures) {
                    if (floorWorld) {
                        // AbstractTunnelLayerExporter.addFeatures with a floor dimension: that dimension's second pass
                        // layers, measured against its own heights.
                        const auto &features = floorFeatures.at(floorWorld);
                        const World &floorWhole = *features.whole;
                        const auto floorSeed = floorWorld->surfaceSettings ? floorWorld->surfaceSettings->terrainSeed : floorWorld->seed;
                        const bool floorBottomless = floorWorld->surfaceSettings && floorWorld->surfaceSettings->bottomless;
                        const PlantExportArea tiles{rx * 4, rx * 4 + 3, rz * 4, rz * 4 + 3};
                        const QRect regionArea(rx * 512 - 16, rz * 512 - 16, 544, 544), exportedArea(rx * 512, rz * 512, 512, 512);
                        for (const auto &feature : features.layers) {
                            if (feature.plants) { exportPlants(floorWhole, *feature.plants, objects, tiles, floorSeed, plantsRandom, floorBottomless); }
                            else if (!feature.objects) { exportTrees(floorWhole, feature.tree, objects, regionArea, floorSeed, floorBottomless); }
                            else {
                                auto placed = exportCustomObjects(floorWhole, *feature.objects, objects, regionArea, exportedArea, floorSeed, floorBottomless);
                                std::move(placed.begin(), placed.end(), std::back_inserter(fixups));
                            }
                        }
                        if (features.frost) {
                            for (auto &[position, chunk] : target) {
                                if (chunk.blocks.empty()) { continue; }
                                const int x = position.first * ChunkSize, z = position.second * ChunkSize;
                                frostColumns(objects, floorWhole, x, x + 15, z, z + 15, features.frostSettings, frostRandom);
                            }
                        }
                        continue;
                    }
                    if (layer->floating) { continue; }
                    const auto floor = caveFloorPatterns.find(layer);
                    tunnelFloorLayers(target, w, *layer, area, core, p.bottomless() ? minY : minY + 1, maxY, seed, objects, plantsRandom,
                                      p.bottomless(), catalog, fixups, floor == caveFloorPatterns.end() ? nullptr : floor->second.first);
                }
            }
            if (decTunnels) {
                const auto seed = quint64(w.surfaceSettings ? w.surfaceSettings->terrainSeed : w.seed);
                JavaRandom random(qint64((seed + quint64(core.x())) & quint64(65537 + core.y())));
                const CaveDecoration decoration(w, p, cavesSettings, settings.edition, minY, maxY, dripstoneBlocks, lushBlocks, plantVariants);
                for (const auto &[y, z, x] : cuts) { decorateCaveBlock(target, x, z, y, decoration, random); }
            }
        };
        phase("caves");
        if (hasVoid) {
            const int maxHeight = maxY + 1;
            CacheObjectWorld target(cache, catalog, minY, maxHeight, settings.edition != Edition::Java112 && settings.edition != Edition::McRegion);
            carveVoidEdges(target, world, area, world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed, false);
        }
        carveRegion(cache, world, pattern, tunnelLayers, tunnels, decorateTunnels, decorateCaverns, decorateChasms, caves, caverns, chasms,
                    featureTunnels, regionFixups);
        phase("layers");
        if (!featureLayers.empty()) {
            const int maxHeight = maxY + 1;
            CacheObjectWorld target(cache, catalog, minY, maxHeight, settings.edition != Edition::Java112 && settings.edition != Edition::McRegion);
            const PlantExportArea tiles{rx * 4, rx * 4 + 3, rz * 4, rz * 4 + 3};
            const auto seed = world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed;
            const QRect regionArea(rx * 512 - 16, rz * 512 - 16, 544, 544), exportedArea(rx * 512, rz * 512, 512, 512);
            for (const auto &layer : featureLayers) {
                if (layer.plants) { exportPlants(world, *layer.plants, target, tiles, seed, plantsRandom, pattern.bottomless()); }
                else if (!layer.objects) { exportTrees(world, layer.tree, target, regionArea, seed, pattern.bottomless()); }
                else {
                    auto fixups = exportCustomObjects(world, *layer.objects, target, regionArea, exportedArea, seed, pattern.bottomless());
                    std::move(fixups.begin(), fixups.end(), std::back_inserter(regionFixups));
                }
            }
        }
        // Objects placed by hand: each region writes the part of every object that falls inside it.
        if (!world.stamps.isEmpty()) {
            const QRect exportedArea(rx * 512, rz * 512, 512, 512);
            CacheObjectWorld target(cache, catalog, minY, maxY + 1, settings.edition != Edition::Java112 && settings.edition != Edition::McRegion);
            for (const auto &stamp : world.stamps) {
                if (stampFootprint(stamp).intersects(exportedArea)) { renderStamp(world, stamp, target, exportedArea, pattern.bottomless()); }
            }
        }
        phase("frost+annotations");
        if (frostLayer) {
            const int maxHeight = maxY + 1;
            CacheObjectWorld target(cache, catalog, minY, maxHeight, settings.edition != Edition::Java112 && settings.edition != Edition::McRegion);
            for (auto &[position, chunk] : cache) {
                if (chunk.blocks.empty()) { continue; }
                const int x = position.first * ChunkSize, z = position.second * ChunkSize;
                frostColumns(target, world, x, x + 15, z, z + 15, frostSettings, frostRandom);
            }
        }
        if (roofCaves || !ceilingFeatures.empty()) {
            const int maxHeight = maxY + 1;
            CacheObjectWorld target(cache, catalog, minY, maxHeight, settings.edition != Edition::Java112 && settings.edition != Edition::McRegion);
            const int roofTop = std::clamp(ceiling->ceilingHeight.value_or(maxHeight), minY + 1, maxHeight) - 1;
            const int delta = maxHeight - 1 - roofTop;
            if (roofCaves && (roofCaves->tunnels || roofCaves->decorateCaverns || roofCaves->decorateChasms || !roofCaves->tunnelLayers.empty() ||
                              !roofFeatureTunnels.empty())) {
                // The ceiling's carve stage, on an inverted copy of the region.
                const int maxZ = maxHeight + minY - delta - 1;
                auto flipped = invertedCache(cache, target, maxZ, minY, maxHeight);
                decltype(job->fixups) dropped;
                carveRegion(flipped, *ceiling, *ceilingPattern, roofCaves->tunnelLayers, roofCaves->tunnels, roofCaves->decorateTunnels,
                            roofCaves->decorateCaverns, roofCaves->decorateChasms, roofCaves->caves, roofCaves->caverns, roofCaves->chasms,
                            roofFeatureTunnels, dropped);
                restoreInvertedCache(cache, flipped, target, maxZ, minY, maxHeight);
            }
            InvertedObjectWorld inverted(target, delta);
            const PlantExportArea tiles{rx * 4, rx * 4 + 3, rz * 4, rz * 4 + 3};
            const auto roofSeed = ceiling->surfaceSettings ? ceiling->surfaceSettings->terrainSeed : ceiling->seed;
            const bool roofBottomless = ceilingPattern->bottomless();
            const QRect regionArea(rx * 512 - 16, rz * 512 - 16, 544, 544), exportedArea(rx * 512, rz * 512, 512, 512);
            for (const auto &layer : ceilingFeatures) {
                if (layer.plants) { exportPlants(*ceiling, *layer.plants, inverted, tiles, roofSeed, plantsRandom, roofBottomless); }
                else if (!layer.objects) { exportTrees(*ceiling, layer.tree, inverted, regionArea, roofSeed, roofBottomless); }
                else { exportCustomObjects(*ceiling, *layer.objects, inverted, regionArea, exportedArea, roofSeed, roofBottomless); }
            }
            if (roofCaves && roofCaves->frost) {
                for (auto &[position, chunk] : cache) {
                    if (chunk.blocks.empty()) { continue; }
                    const int x = position.first * ChunkSize, z = position.second * ChunkSize;
                    frostColumns(inverted, *ceiling, x, x + 15, z, z + 15, roofCaves->frostSettings, frostRandom);
                }
            }
        }
        for (auto &[position, chunk] : cache) { addFeatures(chunk, position.first, position.second); }
        // JavaWorldMerger merges each region with its own rendering of the surrounding chunks (WorldRegion).
        if (settings.fixupSink && settings.firstPassesOnly) {
            auto &ring = settings.fixupSink->rings[key.id][{rx, rz}];
            for (auto &[position, chunk] : cache) {
                const auto [x, z] = position;
                if (x >= minX && x <= maxX && z >= minZ && z <= maxZ) { continue; }
                if (const auto data = chunkData(chunk, x, z, now, settings, catalog); !data.isEmpty()) { ring[position] = data; }
            }
        }
        phase("postprocess");
        if (!settings.firstPassesOnly) {
            for (auto &[position, chunk] : cache) { if (!chunk.blocks.empty()) { finishGrass(chunk, catalog); } }
            const int maxHeight = maxY + 1;
            CacheObjectWorld target(cache, catalog, minY, maxHeight, settings.edition != Edition::Java112 && settings.edition != Edition::McRegion);
            if (std::any_of(featureLayers.cbegin(), featureLayers.cend(), [](const FeatureLayer &layer) { return !layer.plants; }) ||
                std::any_of(floorFeatures.cbegin(), floorFeatures.cend(), [](const auto &entry) {
                    return std::any_of(entry.second.layers.cbegin(), entry.second.layers.cend(), [](const FeatureLayer &layer) { return !layer.plants; }); })) {
                postProcessObjects(target, minX * ChunkSize, maxX * ChunkSize + 15, minZ * ChunkSize, maxZ * ChunkSize + 15,
                                   std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), persistentLeaves);
            }
            removeUnsupportedPlants(target, minX * ChunkSize, maxX * ChunkSize + 15, minZ * ChunkSize, maxZ * ChunkSize + 15,
                                    std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), settings.dimension);
        }
        // The previous region's fixups draw from the fluid random generator before this region's fluids do.
        if (previous) {
            finishRegion(*previous);
            previous.reset();
        }
        phase("fluids");
        if (lush && !settings.firstPassesOnly) { validateCavePlants(cache, core, *lush, catalog); }
        if (legacyFlow && !settings.firstPassesOnly) {
            flowLegacyFluids(cache, QRect(QPoint(minX, minZ), QPoint(maxX, maxZ)), catalog, settings.dimension.flowWater, settings.dimension.flowLava);
        }
        if (fluids) { scheduleFluidUpdates(cache, QRect(QPoint(minX, minZ), QPoint(maxX, maxZ)), fluidRandom, catalog, settings.dimension.flowWater, settings.dimension.flowLava); }
        phase("leaves");
        if (leafDistances) { calculateLeafDistances(cache, QRect(QPoint(rx * 32 - 1, rz * 32 - 1), QPoint(rx * 32 + 32, rz * 32 + 32)), catalog); }
        phase("encode-start");
        const int inner = xMajor ? maxZ - minZ + 1 : maxX - minX + 1;
        const int outer = xMajor ? maxX - minX + 1 : maxZ - minZ + 1;
        for (int i = 0; i < outer; ++i) {
            for (int j = 0; j < inner; ++j) { job->writeOrder.emplace_back(minX + (xMajor ? i : j), minZ + (xMajor ? j : i)); }
        }
        for (const auto &[x, z] : job->writeOrder) { render(x, z); }
        job->bytes.resize(job->writeOrder.size());
        job->sections.resize(job->writeOrder.size());
        auto *pending = job.get();
        job->encoding = std::async(std::launch::async, [&encodeRegion, pending] { encodeRegion(*pending); });
        previous = std::move(job);
    }
    if (previous) {
        finishRegion(*previous);
        previous.reset();
    }
    if (!pendingFixups.empty() && !settings.firstPassesOnly) {
        std::vector<std::pair<QPoint, std::vector<ObjectPlacementFixup> *>> batches;
        for (const auto &[region, fixups] : pendingFixups.ordered()) { batches.emplace_back(region, fixups); }
        performFixups(batches);
    }
    phase("end");
    for (const auto &[name, nanos] : phaseNanos) { std::fprintf(stderr, "phase %-20s %8.3f s\n", qPrintable(name), nanos / 1e9); }
}

ExportSettings exportSettingsFor(const WorldOptions &options) {
    ExportSettings settings;
    const bool hardcore = options.gameType == WorldOptions::GameType::Hardcore;
    settings.mode = hardcore ? ExportSettings::Mode::Survival : ExportSettings::Mode(int(options.gameType));
    settings.hardcore = hardcore;
    settings.difficulty = options.difficulty;
    settings.allowCommands = options.allowCheats;
    settings.structures = options.mapFeatures;
    settings.starterChest = options.starterChest;
    settings.border = options.border;
    settings.generator = options.generator;
    settings.superflat = options.superflat;
    settings.customGeneratorName = options.customName;
    settings.customGeneratorSettings = options.customSettings;
    settings.customGeneratorSettingsName = options.customSettingsName;
    settings.dataPacks = options.dataPacks;
    return settings;
}

void exportAnvil(const World &world, const QString &destination, const ExportSettings &settings, const Progress &progress) {
    exportAnvil(Project{{{Overworld, world}}}, destination, settings, progress);
}

// TunnelLayer.updateFloorDimensionTiles, which Java runs before exporting: every tile where a Custom Cave/Tunnel or
// Floating Dimension layer is painted gets a floor dimension tile, made by that dimension's tile factory.
static std::optional<World> withFloorTiles(const World &detail, const World &floor, DimensionKey floorKey, QByteArrayView legacySource) {
    const bool floating = floorKey.role == DimensionKey::Role::FloatingFloor;
    std::set<std::pair<int, int>> painted;
    for (const auto &layer : detail.tunnelLayers) {
        if (layer.floating != floating || !layer.floorDimensionId || *layer.floorDimensionId != floorKey.layer) { continue; }
        if (!floating && layer.floorMode != TunnelLayer::Mode::CustomDimension) { continue; }
        if (layer.painted.isEmpty()) { continue; }
        for (qsizetype i = 0; i < layer.painted.size(); ++i) {
            if (!layer.painted.testBit(i)) { continue; }
            const QPoint point(detail.bounds.left() + int(i % detail.bounds.width()), detail.bounds.top() + int(i / detail.bounds.width()));
            painted.insert({point.x() >> 7, point.y() >> 7});
        }
    }
    const auto hasTile = [&](int tileX, int tileY) {
        const QRect tile = QRect(tileX * TileSize, tileY * TileSize, TileSize, TileSize).intersected(floor.bounds);
        for (int z = tile.top(); z <= tile.bottom(); ++z) {
            for (int x = tile.left(); x <= tile.right(); ++x) {
                const auto &cell = floor.at({x, z});
                if (cell.present || cell.hasHiddenHeightSample) { return true; }
            }
        }
        return false;
    };
    std::set<std::pair<int, int>> missing;
    for (const auto &[x, y] : painted) { if (!hasTile(x, y)) { missing.insert({x, y}); } }
    if (missing.empty()) { return std::nullopt; }
    QRect bounds = floor.bounds;
    for (const auto &[x, y] : missing) { bounds |= QRect(x * TileSize, y * TileSize, TileSize, TileSize); }
    World next = floor;
    next.bounds = bounds;
    next.cells.assign(qsizetype(bounds.width()) * bounds.height(), Cell{.present = false});
    bool filled = false;
    if (next.tileFactory) {
        fillUpstreamTileFactory(next);
        filled = true;
    } else if (!legacySource.isEmpty()) {
        filled = fillLegacyFactoryTerrain(legacySource, floorKey, next, {});
    }
    require(filled, "A Custom Cave/Tunnel or Floating Dimension layer is painted beyond its floor dimension, whose terrain generator this exporter cannot reproduce. Paint the layer only over existing floor dimension tiles.");
    for (int z = bounds.top(); z <= bounds.bottom(); ++z) {
        for (int x = bounds.left(); x <= bounds.right(); ++x) {
            const QPoint point(x, z);
            auto &cell = next.at(point);
            if (missing.contains({x >> 7, z >> 7})) {
                cell.present = true;
                cell.hasHiddenHeightSample = false;
            } else {
                cell = floor.bounds.contains(point) ? floor.at(point) : Cell{.present = false};
            }
        }
    }
    return next;
}

namespace {
#include "data/datapack_templates.inc"

// A zip archive with stored (uncompressed) entries.
QByteArray storedZip(const std::vector<std::pair<QString, QByteArray>> &entries) {
    QByteArray archive, directory;
    const auto le16 = [](QByteArray &out, quint16 value) { out.append(char(value & 0xff)).append(char(value >> 8)); };
    const auto le32 = [&](QByteArray &out, quint32 value) { le16(out, quint16(value & 0xffff)); le16(out, quint16(value >> 16)); };
    for (const auto &[name, data] : entries) {
        const auto path = name.toUtf8();
        const auto crc = quint32(::crc32(::crc32(0, nullptr, 0), reinterpret_cast<const Bytef *>(data.constData()), uInt(data.size())));
        const auto offset = quint32(archive.size());
        le32(archive, 0x04034b50); le16(archive, 10); le16(archive, 0); le16(archive, 0); le16(archive, 0); le16(archive, 0x21);
        le32(archive, crc); le32(archive, quint32(data.size())); le32(archive, quint32(data.size()));
        le16(archive, quint16(path.size())); le16(archive, 0);
        archive.append(path).append(data);
        le32(directory, 0x02014b50); le16(directory, 20); le16(directory, 10); le16(directory, 0); le16(directory, 0); le16(directory, 0);
        le16(directory, 0x21); le32(directory, crc); le32(directory, quint32(data.size())); le32(directory, quint32(data.size()));
        le16(directory, quint16(path.size())); le16(directory, 0); le16(directory, 0); le16(directory, 0); le16(directory, 0);
        le32(directory, 0); le32(directory, offset);
        directory.append(path);
    }
    const auto start = quint32(archive.size());
    archive.append(directory);
    le32(archive, 0x06054b50); le16(archive, 0); le16(archive, 0); le16(archive, quint16(entries.size())); le16(archive, quint16(entries.size()));
    le32(archive, quint32(directory.size())); le32(archive, start); le16(archive, 0);
    return archive;
}

const char *platformOf(Edition edition) {
    switch (edition) {
        case Edition::Java117: return "org.pepsoft.anvil.1.17";
        case Edition::Java118: return "org.pepsoft.anvil.1.18";
        case Edition::Java119: return "org.pepsoft.anvil.1.19";
        case Edition::Java1205: return "org.pepsoft.anvil.1.20.5";
        case Edition::Java12111: return "org.pepsoft.anvil.1.21.11";
        case Edition::Java261: return "org.pepsoft.anvil.26.1";
        default: return nullptr;
    }
}
}

// JavaLevel.save: Minecraft 1.18 and later reads build limits other than -64 and 320 from a WorldPainter datapack
// (JavaPlatformProvider.createWorldPainterDataPack), written to datapacks/worldpainter.zip.
QByteArray worldPainterDatapack(Edition edition, int minHeight, int maxHeight) {
    const char *platform = platformOf(edition);
    require(platform, "Build limits other than the standard ones export to Minecraft 1.18 or later only.");
    for (const auto &entry : DatapackTemplates) {
        if (qstrcmp(entry.platform, platform) != 0) { continue; }
        const auto overworld = QString::fromUtf8(entry.overworld).arg(maxHeight - minHeight).arg(minHeight).toUtf8();
        return storedZip({{QStringLiteral("data/minecraft/dimension_type/overworld.json"), overworld},
                          {QStringLiteral("pack.mcmeta"), QByteArray(entry.meta)}});
    }
    throw std::runtime_error("No WorldPainter datapack is known for this Minecraft version.");
}

void exportAnvil(const Project &project, const QString &destination, const ExportSettings &settings, const Progress &progress) {
    require(project.dimensions.contains(Overworld), "The project needs an Overworld detail dimension.");
    for (const auto &dimension : project.dimensions) {
        if (!dimension.maxHeight || !usesOldBuildHeight(settings.edition)) { continue; }
        // WorldPainter's platforms: McRegion takes any power of two from 32 to 2048, 1.17 heights up to 2032, both from 0;
        // Minecraft 1.2 - 1.16 only the standard 0 to 256.
        const int height = dimension.maxHeight;
        const bool fits = dimension.heightMapBase == 0 &&
            (settings.edition == Edition::McRegion ? height >= 32 && height <= 2048 && (height & (height - 1)) == 0
             : settings.edition == Edition::Java117 ? height >= 256 && height <= 2032 && height % 16 == 0 : height == 256);
        require(fits, "These build limits cannot be exported to this Minecraft version. Use Change height to choose limits it supports.");
    }
    const auto &world = project.dimensions.constFind(Overworld).value();
    require(world.contains(world.spawn), "Place the spawn point on an existing terrain column before exporting.");
    require(!hasLayer(world.at(world.spawn), Layer::Void), "Place the spawn point outside the void before exporting.");
    if (settings.objectSeed) { seedBo3Random(*settings.objectSeed); }
    seedEntityUuids(settings.entityUuidSeed);
    const QFileInfo target(destination);
    auto parent = target.dir();
    require(parent.exists() && !target.exists(), "Choose a new world folder inside an existing directory.");
    QTemporaryDir staging(parent.filePath(".worldpainter-XXXXXX"));
    require(staging.isValid(), "Could not create an export staging directory.");
    const QDir output(staging.path());
    const auto now = settings.clockMillis.value_or(QDateTime::currentMSecsSinceEpoch());
    const bool separated = settings.edition == ExportSettings::Edition::Java261;
    const auto selection = settings.selectedOverworldTiles ? std::optional<QRect>(tileBlockBounds(*settings.selectedOverworldTiles)) : std::nullopt;
    const int count = selection ? 1 : 1 + int(project.dimensions.contains(Nether)) + int(project.dimensions.contains(End));
    JavaRandom combinedRandom(world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed);
    const auto expanded = [&](const World &source) -> std::optional<World> {
        if (source.combinedLayers.isEmpty()) { return {}; }
        auto copy = source;
        expandCombinedLayers(copy, combinedRandom, selection);
        return copy;
    };
    std::optional<World> levelWorld;
    int completed = 0;
    for (const auto key : {Overworld, Nether, End}) {
        if (selection && key != Overworld) { continue; }
        const auto terrain = project.dimensions.constFind(key);
        if (terrain == project.dimensions.cend()) { continue; }
        const auto expandedTerrain = expanded(terrain.value());
        const auto &surface = expandedTerrain ? *expandedTerrain : terrain.value();
        const auto master = project.dimensions.constFind(DimensionKey{.id = key.id, .role = DimensionKey::Role::Master});
        std::optional<World> flattened;
        if (master != project.dimensions.cend()) {
            const auto expandedMaster = expanded(master.value());
            flattened = flattenMasterTerrain(surface, expandedMaster ? *expandedMaster : master.value());
        }
        const auto &detail = flattened ? *flattened : surface;
        if (selection && !selection->contains(world.spawn)) {
            const QPoint center((selection->left() + selection->right()) / 2, (selection->top() + selection->bottom()) / 2);
            const auto occupied = selection->intersected(detail.bounds);
            int closest = std::numeric_limits<int>::max();
            QPoint spawn;
            for (int z = occupied.top(); z <= occupied.bottom(); ++z) {
                for (int x = occupied.left(); x <= occupied.right(); ++x) {
                    const QPoint point(x, z);
                    const int distance = (point - center).manhattanLength();
                    if (distance < closest && detail.contains(point) && !hasLayer(detail.at(point), Layer::Void)) {
                        closest = distance;
                        spawn = point;
                    }
                }
            }
            require(closest != std::numeric_limits<int>::max(), "The selected tiles contain no terrain suitable for spawn.");
            levelWorld = detail;
            levelWorld->spawn = spawn;
        }
        const auto ceiling = project.dimensions.constFind(DimensionKey{.id = key.id, .inverted = true});
        const auto expandedCeiling = ceiling == project.dimensions.cend() ? std::optional<World>{} : expanded(ceiling.value());
        const auto *roof = expandedCeiling ? &*expandedCeiling : ceiling == project.dimensions.cend() ? nullptr : &ceiling.value();
        QMap<int, const World *> floatingFloors, caveFloors, ceilingFloatingFloors, ceilingCaveFloors;
        std::list<World> extendedFloors;
        for (auto it = project.dimensions.cbegin(); it != project.dimensions.cend(); ++it) {
            if (it.key().id != key.id) { continue; }
            if (it.key().role != DimensionKey::Role::FloatingFloor && it.key().role != DimensionKey::Role::CaveFloor) { continue; }
            if (it.key().inverted && !roof) { continue; }
            const World *floor = &it.value();
            if (auto extended = withFloorTiles(it.key().inverted ? *roof : detail, it.value(), it.key(), project.legacySource)) {
                extendedFloors.push_back(std::move(*extended));
                floor = &extendedFloors.back();
            }
            auto &into = it.key().role == DimensionKey::Role::FloatingFloor ? (it.key().inverted ? ceilingFloatingFloors : floatingFloors)
                                                                            : (it.key().inverted ? ceilingCaveFloors : caveFloors);
            into.insert(it.key().layer, floor);
        }
        exportDimension(detail, roof, floatingFloors, caveFloors, ceilingFloatingFloors, ceilingCaveFloors, output, key, separated, now,
                        settings, selection, [&](int percent) {
            return !progress || progress((completed * 99 + percent) / count);
        });
        ++completed;
    }
    if (settings.edition == Edition::McRegion && world.maxHeight && world.maxHeight != 128) {
        // JavaLevel.save: a non-standard McRegion height also writes the DynamicHeight and HeightMod files.
        int exponent = 0;
        while ((1 << (exponent + 1)) <= world.maxHeight) { ++exponent; }
        // java.util.Date.toString.
        const auto current = QDateTime::currentDateTime();
        const auto date = QLocale::c().toString(current, QStringLiteral("ddd MMM dd HH:mm:ss ")) + current.timeZoneAbbreviation() +
                          QLocale::c().toString(current, QStringLiteral(" yyyy"));
        writeFile(output.filePath("maxheight.txt"),
                  QStringLiteral("#DynamicHeight Save Format 2\n#%1\nheight=%2\n").arg(date).arg(exponent).toLatin1());
        writeFile(output.filePath("Height.txt"),
                  QStringLiteral("#HeightMod 1.5\n#%1\nheight=%2\nversion=1\nmidheight=%3.0\nwaterlevel=%4.0\ngenheight=%3.0\n")
                      .arg(date).arg(exponent).arg(world.maxHeight).arg(world.maxHeight / 2 - 2).toLatin1());
    } else if (settings.edition == Edition::Java117 ? world.maxHeight && world.maxHeight != 256
               : world.maxHeight && !usesOldBuildHeight(settings.edition) && !(world.heightMapBase == MinY && world.maxHeight == MaxY + 1)) {
        require(output.mkpath("datapacks"), "Could not create the datapacks directory.");
        writeFile(output.filePath("datapacks/worldpainter.zip"), worldPainterDatapack(settings.edition, world.heightMapBase, world.maxHeight));
    }
    writeFile(output.filePath("level.dat"), levelData(levelWorld ? *levelWorld : world, settings, now, project));
    // JavaWorldExporter.copyDataPacks: readable files go into datapacks/; missing ones are skipped.
    for (const auto &pack : settings.dataPacks) {
        const QFileInfo info(pack);
        if (!info.isFile() || !info.isReadable()) { continue; }
        QDir(output.path()).mkpath("datapacks");
        const auto target = output.filePath("datapacks/" + info.fileName());
        QFile::remove(target);
        require(QFile::copy(pack, target), QStringLiteral("Could not copy the data pack %1.").arg(info.fileName()));
    }
    if (separated) {
        require(output.mkpath("data/minecraft"), "Could not create the Minecraft data directory.");
        writeFile(output.filePath(WorldGenPath), generationData(world, settings, project));
    }
    {
        QByteArray lock(8, Qt::Uninitialized);
        qToBigEndian(now, lock.data());
        writeFile(output.filePath("session.lock"), lock);
    }
    report(progress, 100);
    require(parent.rename(QFileInfo(staging.path()).fileName(), target.fileName()),
            "Could not move the finished world into its destination folder.");
}

struct LevelMetadata {
    Tag data;
    qint64 seed;
    bool separated;
};

static LevelMetadata readLevelMetadata(const QDir &root) {
    QFile level(root.filePath("level.dat"));
    require(level.open(QIODevice::ReadOnly), "Choose a Minecraft save folder containing level.dat.");
    require(level.size() < 32 * 1024 * 1024, "Minecraft level metadata exceeds the size limit.");
    const auto levelTag = read(unzip(level.readAll(), 32 * 1024 * 1024));
    auto data = levelTag.get("Data");
    const bool separated = data.get("DataVersion").number >= DataVersion261;
    const auto &generator = data.get("WorldGenSettings");
    qint64 seed = generator.type == Type::Compound ? generator.get("seed").number : data.get("RandomSeed").number;
    if (separated) {
        QFile options(root.filePath(WorldGenPath));
        require(options.open(QIODevice::ReadOnly), "Minecraft 26.1+ world generation metadata is missing.");
        require(options.size() <= 32 * 1024 * 1024, "Minecraft world generation metadata exceeds the size limit.");
        seed = read(unzip(options.readAll(), 32 * 1024 * 1024)).get("data").get("seed").number;
    }
    return {std::move(data), seed, separated};
}

// ---- JavaMapImporter ----

namespace {

// JavaMapImporter.TERRAIN_MAPPING, by Java terrain name.
const QHash<QString, QString> &javaImportTerrainNames() {
    static const QHash<QString, QString> names{
        {"stone", "STONE"}, {"andesite", "ANDESITE"}, {"diorite", "DIORITE"}, {"granite", "GRANITE"},
        {"grass_block", "BARE_GRASS"}, {"dirt", "DIRT"}, {"coarse_dirt", "PERMADIRT"}, {"podzol", "PODZOL"},
        {"farmland", "DIRT"}, {"rooted_dirt", "DIRT"}, {"bedrock", "BEDROCK"}, {"sand", "SAND"}, {"red_sand", "RED_SAND"},
        {"gravel", "GRAVEL"}, {"gold_ore", "STONE"}, {"iron_ore", "STONE"}, {"coal_ore", "STONE"}, {"lapis_ore", "STONE"},
        {"diamond_ore", "STONE"}, {"redstone_ore", "STONE"}, {"copper_ore", "STONE"}, {"emerald_ore", "STONE"},
        {"infested_stone", "STONE"}, {"sandstone", "SANDSTONE"}, {"red_sandstone", "RED_SANDSTONE"},
        {"obsidian", "OBSIDIAN"}, {"snow_block", "DEEP_SNOW"}, {"clay", "CLAY"}, {"netherrack", "NETHERRACK"},
        {"nether_quartz_ore", "NETHERRACK"}, {"nether_gold_ore", "NETHERRACK"}, {"ancient_debris", "NETHERRACK"},
        {"soul_sand", "SOUL_SAND"}, {"mycelium", "MYCELIUM"}, {"end_stone", "END_STONE"}, {"terracotta", "HARDENED_CLAY"},
        {"grass_path", "GRASS_PATH"}, {"dirt_path", "GRASS_PATH"}, {"magma_block", "MAGMA"},
        {"white_terracotta", "WHITE_STAINED_CLAY"}, {"orange_terracotta", "ORANGE_STAINED_CLAY"},
        {"magenta_terracotta", "MAGENTA_STAINED_CLAY"}, {"light_blue_terracotta", "LIGHT_BLUE_STAINED_CLAY"},
        {"yellow_terracotta", "YELLOW_STAINED_CLAY"}, {"lime_terracotta", "LIME_STAINED_CLAY"},
        {"pink_terracotta", "PINK_STAINED_CLAY"}, {"gray_terracotta", "GREY_STAINED_CLAY"},
        {"light_gray_terracotta", "LIGHT_GREY_STAINED_CLAY"}, {"cyan_terracotta", "CYAN_STAINED_CLAY"},
        {"purple_terracotta", "PURPLE_STAINED_CLAY"}, {"blue_terracotta", "BLUE_STAINED_CLAY"},
        {"brown_terracotta", "BROWN_STAINED_CLAY"}, {"green_terracotta", "GREEN_STAINED_CLAY"},
        {"red_terracotta", "RED_STAINED_CLAY"}, {"black_terracotta", "BLACK_STAINED_CLAY"}, {"deepslate", "DEEPSLATE"},
        {"infested_deepslate", "DEEPSLATE"}, {"deepslate_coal_ore", "DEEPSLATE"}, {"deepslate_copper_ore", "DEEPSLATE"},
        {"deepslate_lapis_ore", "DEEPSLATE"}, {"deepslate_iron_ore", "DEEPSLATE"}, {"deepslate_gold_ore", "DEEPSLATE"},
        {"deepslate_redstone_ore", "DEEPSLATE"}, {"deepslate_diamond_ore", "DEEPSLATE"}, {"deepslate_emerald_ore", "DEEPSLATE"},
        {"tuff", "TUFF"}, {"basalt", "BASALT"}, {"blackstone", "BLACKSTONE"}, {"soul_soil", "SOUL_SOIL"},
        {"warped_nylium", "WARPED_NYLIUM"}, {"crimson_nylium", "CRIMSON_NYLIUM"}, {"calcite", "CALCITE"}, {"mud", "MUD"},
        {"muddy_mangrove_roots", "MUD"}, {"moss_block", "MOSS"}, {"suspicious_sand", "SAND"},
        {"suspicious_gravel", "GRAVEL"}, {"pale_moss_block", "PALE_MOSS"}};
    return names;
}

std::optional<Terrain> javaImportTerrain(const QString &block) {
    static const QHash<QString, Terrain> byBlock = [] {
        QHash<QString, Terrain> nativeByName;
        for (int i = 0; i < int(Terrain::Count); ++i) {
            const auto terrain = Terrain(i);
            if (isCustomTerrain(terrain)) { continue; }
            nativeByName.insert(javaTerrainName(terrain), terrain);
        }
        QHash<QString, Terrain> result;
        const auto &names = javaImportTerrainNames();
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            const auto terrain = nativeByName.constFind(it.value());
            if (terrain != nativeByName.cend()) { result.insert(QStringLiteral("minecraft:") + it.key(), terrain.value()); }
        }
        return result;
    }();
    const auto found = byBlock.constFind(block);
    if (found == byBlock.cend()) { return std::nullopt; }
    return found.value();
}

// What JavaMapImporter reads from a block's Material.
struct ImportBlock {
    QString name;
    bool air = false, natural = false, watery = false, waterlogged = false;
    std::optional<int> level, layers;
    std::optional<Terrain> terrain;
};

const ImportBlock &importBlock(const TerrainMaterial &material, const QString &key) {
    // Node-based, so references stay valid while the cache grows.
    static std::unordered_map<QString, ImportBlock> cache;
    static std::mutex lock;
    std::lock_guard guard(lock);
    const auto found = cache.find(key);
    if (found != cache.end()) { return found->second; }
    const auto info = terrainMaterialInfo(material);
    ImportBlock block{.name = material.id, .air = material.id == u"minecraft:air", .natural = info.natural, .watery = info.watery,
        .waterlogged = material.properties.value("waterlogged") == u"true", .terrain = javaImportTerrain(material.id)};
    bool valid = false;
    if (const auto level = material.properties.value("level").toInt(&valid); valid) { block.level = level; }
    if (const auto layers = material.properties.value("layers").toInt(&valid); valid) { block.layers = layers; }
    return cache.emplace(key, std::move(block)).first->second;
}

const ImportBlock &paletteBlock(const Tag &entry) {
    TerrainMaterial material{.id = entry.get("Name").text};
    QString key = material.id;
    const auto &properties = entry.get("Properties");
    for (const auto &[name, value] : properties.fields) {
        material.properties.insert(name, value.text);
        key += QLatin1Char(',') + name + QLatin1Char('=') + value.text;
    }
    return importBlock(material, key);
}

const ImportBlock &numericBlock(int type, int data) {
    return importBlock(legacyTerrainMaterial(type, data), QStringLiteral("#%1:%2").arg(type).arg(data));
}

// One chunk in any supported format, as JavaMapImporter's Chunk sees it.
class ImportChunk {
public:
    enum class Biomes { None, Flat, Quarts, Named };

    explicit ImportChunk(const Tag &root) : root_(root), level_(root.get("Level")) {
        if (level_.type == Type::Compound && !level_.get("Blocks").bytes.isEmpty()) {
            format_ = Format::McRegion;
            minHeight_ = 0;
            maxHeight_ = 128;
            populated_ = level_.get("TerrainPopulated").number != 0;
            return;
        }
        const auto &sections = level_.type == Type::Compound ? level_.get("Sections") : root.get("sections");
        modern_ = level_.type != Type::Compound;
        minHeight_ = modern_ ? MinY : 0;
        maxHeight_ = modern_ ? MaxY + 1 : 256;
        for (const auto &section : sections.children) {
            const int y = int(qint8(section.get("Y").number));
            const int index = y - minHeight_ / 16;
            if (index < 0 || index >= int(sections_.size())) { continue; }
            auto &decoded = sections_[index];
            if (modern_) {
                const auto &states = section.get("block_states");
                const auto &palette = states.get("palette").children;
                if (palette.empty()) { continue; }
                decoded.present = true;
                for (const auto &entry : palette) { decoded.palette.push_back(&paletteBlock(entry)); }
                for (int i = 0; i < 4096; ++i) { decoded.blocks[i] = quint16(std::max(0, unpack(states, int(palette.size()), i, 4))); }
                const auto &biomes = section.get("biomes");
                for (const auto &name : biomes.get("palette").children) { decoded.biomeNames.push_back(name.text); }
                for (int i = 0; i < 64; ++i) { decoded.biomes[i] = qint16(unpack(biomes, int(decoded.biomeNames.size()), i, 1)); }
            } else if (const auto &palette = section.get("Palette").children; !palette.empty()) {
                format_ = Format::Palette;
                decoded.present = true;
                for (const auto &entry : palette) { decoded.palette.push_back(&paletteBlock(entry)); }
                const bool padded = root.get("DataVersion").number >= 2529;
                for (int i = 0; i < 4096; ++i) {
                    decoded.blocks[i] = quint16(oldPaletteIndex(section.get("BlockStates").longs, int(palette.size()), i, padded));
                }
            } else if (const auto &blocks = section.get("Blocks").bytes; blocks.size() == 4096) {
                format_ = Format::Numeric;
                decoded.present = true;
                const auto &add = section.get("Add").bytes;
                const auto &data = section.get("Data").bytes;
                QHash<int, quint16> indices;
                for (int i = 0; i < 4096; ++i) {
                    const int extension = add.size() > i / 2 ? (quint8(add[i / 2]) >> ((i & 1) * 4)) & 15 : 0;
                    const int value = data.size() > i / 2 ? (quint8(data[i / 2]) >> ((i & 1) * 4)) & 15 : 0;
                    const int key = ((quint8(blocks[i]) | (extension << 8)) << 4) | value;
                    auto found = indices.find(key);
                    if (found == indices.end()) {
                        found = indices.insert(key, quint16(decoded.palette.size()));
                        decoded.palette.push_back(&numericBlock(key >> 4, key & 15));
                    }
                    decoded.blocks[i] = found.value();
                }
            }
        }
        if (modern_) {
            biomes_ = Biomes::Named;
        } else {
            const auto &values = level_.get("Biomes");
            if (values.ints.size() >= 1024) { biomes_ = Biomes::Quarts; }
            else if (values.ints.size() >= 256 || values.bytes.size() >= 256) { biomes_ = Biomes::Flat; }
            populated_ = format_ != Format::Numeric || level_.get("TerrainPopulated").number != 0;
        }
    }

    int minHeight() const { return minHeight_; }
    int maxHeight() const { return maxHeight_; }
    bool populated() const { return populated_; }
    bool numericBlocks() const { return format_ == Format::Numeric || format_ == Format::McRegion; }
    Biomes biomes() const { return biomes_; }

    const ImportBlock *at(int x, int y, int z) const {
        if (y < minHeight_ || y >= maxHeight_) { return &air(); }
        if (format_ == Format::McRegion) {
            const auto &blocks = level_.get("Blocks").bytes;
            const auto &data = level_.get("Data").bytes;
            const int index = y + (z + x * 16) * 128;
            const int value = data.size() > index / 2 ? (quint8(data[index / 2]) >> ((index & 1) * 4)) & 15 : 0;
            return &numericBlock(quint8(blocks[index]), value);
        }
        const auto &section = sections_[(y - minHeight_) >> 4];
        if (!section.present) { return &air(); }
        return section.palette[section.blocks[((y & 15) << 8) | (z << 4) | x]];
    }

    int highestNonAir(int x, int z) const {
        for (int y = maxHeight_ - 1; y >= minHeight_; --y) {
            if (format_ != Format::McRegion && !sections_[(y - minHeight_) >> 4].present) { y &= ~15; continue; }
            if (!at(x, y, z)->air && !(numericBlocks() && at(x, y, z)->name == u"minecraft:air")) { return y; }
        }
        return std::numeric_limits<int>::min();
    }

    // Chunk.getBiome for 2D biomes, get3DBiome for quarts.
    int numericBiome(int x, int quartY, int z) const {
        const auto &values = level_.get("Biomes");
        if (biomes_ == Biomes::Quarts) {
            const int index = std::clamp(quartY, 0, 63) * 16 + (z >> 2) * 4 + (x >> 2);
            return values.ints[index];
        }
        const int column = z * 16 + x;
        return values.ints.size() > column ? values.ints[column] : quint8(values.bytes[column]);
    }

    // Chunk.getNamedBiome: null where the section is missing.
    std::optional<QString> namedBiome(int x, int quartY, int z) const {
        const int section = (quartY >> 2) - minHeight_ / 16;
        if (section < 0 || section >= int(sections_.size()) || !sections_[section].present) { return std::nullopt; }
        const auto &decoded = sections_[section];
        const int index = decoded.biomes[((quartY & 3) << 4) | ((z >> 2) << 2) | (x >> 2)];
        if (index < 0 || index >= decoded.biomeNames.size()) { return std::nullopt; }
        return decoded.biomeNames[index];
    }

private:
    enum class Format { Modern, Palette, Numeric, McRegion };
    struct Section {
        bool present = false;
        std::vector<const ImportBlock *> palette;
        std::array<quint16, 4096> blocks{};
        QStringList biomeNames;
        std::array<qint16, 64> biomes{};
    };
    static const ImportBlock &air() {
        static const ImportBlock block = importBlock(TerrainMaterial{.id = "minecraft:air"}, "minecraft:air");
        return block;
    }

    const Tag &root_;
    const Tag &level_;
    Format format_ = Format::Modern;
    bool modern_ = false;
    int minHeight_ = 0, maxHeight_ = 256;
    bool populated_ = true;
    Biomes biomes_ = Biomes::None;
    std::array<Section, (MaxY + 1 - MinY) / 16> sections_{};
};

int javaRound(float value) { return int(std::floor(value + 0.5f)); }

// Dimension.getAutoBiome at import: no tree or river layers are present yet.
int importAutoBiome(const Cell &cell, DimensionKey key) {
    if (key == Nether) { return 8; }
    if (key == End) { return 9; }
    const int depth = cell.water - javaRound(cell.height);
    const bool lava = hasLayer(cell, Layer::Lava);
    if (hasLayer(cell, Layer::Frost)) {
        if (cell.terrain == Terrain::Water) { return 11; }
        if (depth > 0 && !lava) { return depth <= 5 ? 11 : 10; }
        return 12;
    }
    if (depth > 0 && !lava) { return depth <= 5 ? 7 : depth <= 20 ? 0 : 24; }
    return JavaBiomeIds[int(builtinDefaultBiome(cell.terrain))];
}

} // namespace

namespace {

// JavaMapImporter.importDimension's chunk visitor: one chunk's columns.
void importJavaChunk(World &world, QPoint position, const Tag &root, DimensionKey key, MinecraftImportOptions::ReadOnly readOnlyMode,
                     int minHeight, bool mcRegion, QStringList *warnings) {
    const ImportChunk source(root);
    const int maxY = (mcRegion ? 128 : minHeight == MinY ? MaxY + 1 : 256) - 1;
    const int chunkMinHeight = std::max(minHeight, source.minHeight());
    bool aboveGround = false, belowGround = false, markReadOnly = false;
    for (int xx = 0; xx < 16; ++xx) {
        for (int zz = 0; zz < 16; ++zz) {
            float height = -std::numeric_limits<float>::max();
            int water = std::numeric_limits<int>::min();
            bool lava = false, frost = false;
            auto terrain = Terrain::Bedrock;
            for (int y = std::min(maxY, source.highestNonAir(xx, zz)); y >= chunkMinHeight; --y) {
                const auto &block = *source.at(xx, y, zz);
                if (!block.natural) {
                    if (height == -std::numeric_limits<float>::max()) { aboveGround = true; }
                    else { belowGround = true; }
                }
                const bool snow = block.name == u"minecraft:snow", ice = block.name == u"minecraft:ice";
                if (snow || ice) { frost = true; }
                const bool fluid = block.name == u"minecraft:water" || block.name == u"minecraft:lava";
                if (water == std::numeric_limits<int>::min() &&
                    (ice || block.name == u"minecraft:frosted_ice" || block.watery || (fluid && block.level.value_or(-1) == 0) ||
                     block.waterlogged)) {
                    water = y;
                    if (block.name == u"minecraft:lava") { lava = true; }
                } else if (height == -std::numeric_limits<float>::max() && block.terrain) {
                    height = y - 0.4375f;
                    terrain = *block.terrain;
                    if (water == std::numeric_limits<int>::min()) { water = y >= 62 ? 62 : minHeight; }
                    if (readOnlyMode != MinecraftImportOptions::ReadOnly::ManMade) { break; }
                }
            }
            const int intHeight = javaRound(height);
            if (height != -std::numeric_limits<float>::max() && intHeight < maxY) {
                const auto &above = *source.at(xx, intHeight + 1, zz);
                if (above.name == u"minecraft:snow") { height += above.layers.value_or(1) * 0.125f; }
            }
            if (water == std::numeric_limits<int>::min()) { water = height >= 61.5f ? 62 : minHeight; }
            const QPoint point = position + QPoint(xx, zz);
            auto &cell = world.at(point);
            cell.present = true;
            cell.hasHiddenHeightSample = false;
            cell.storedAbsent = false;
            cell.terrain = terrain;
            cell.height = std::max(height, float(minHeight));
            cell.water = qint16(std::clamp(water, MinY, MaxY));
            if (frost) { cell.layers |= quint8(Layer::Frost); }
            if (lava) { cell.layers |= quint8(Layer::Lava); }
            if (height == -std::numeric_limits<float>::max()) { cell.layers |= quint8(Layer::Void); }
            if (source.biomes() == ImportChunk::Biomes::None || mcRegion) { continue; }
            int biome = 255;
            const int quartY = javaRound(cell.height) >> 2;
            const auto recordCustom = [&](int id, const QString &name) {
                for (const auto &entry : world.customBiomes) { if (entry.id == id) { return; } }
                world.customBiomes.push_back({id, name, customBiomeColour(id)});
            };
            if (source.biomes() == ImportChunk::Biomes::Named) {
                if (const auto name = source.namedBiome(xx, quartY, zz)) {
                    biome = -1;
                    for (int i = 0; i < int(Biome::Count); ++i) {
                        if (*name == id(biomes[i])) { biome = JavaBiomeIds[i]; break; }
                    }
                    if (biome == -1) {
                        // A biome WorldPainter does not know (newer or modded): JavaMapImporter gives each name a custom id,
                        // counting up from FIRST_UNALLOCATED_ID and skipping the ids of WorldPainter's biomes.
                        int next = 51;
                        for (const auto &entry : world.customBiomes) {
                            if (entry.name == *name) { biome = entry.id; break; }
                            next = std::max(next, entry.id + 1);
                        }
                        if (biome == -1) {
                            while (next < 255 && !isCustomBiome(biomeForJavaId(next).value_or(Biome::Plains))) { ++next; }
                            require(next < 255, "The map has more unknown biomes than WorldPainter has custom biome ids.");
                            biome = next;
                            recordCustom(biome, *name);
                        }
                    }
                }
            } else {
                biome = source.numericBiome(xx, quartY, zz);
                // JavaMapImporter keeps every numbered biome its scheme does not know as a custom biome named after its id.
                if (const auto known = biomeForJavaId(biome); !known || isCustomBiome(*known)) {
                    recordCustom(biome, QStringLiteral("Biome %1").arg(biome));
                }
            }
            if (biome == 255 || biome == importAutoBiome(cell, key)) { continue; }
            if (biome < 0 || biome > 255) { markReadOnly = true; continue; }
            cell.biome = *biomeForJavaId(biome);
            cell.biomeExplicit = true;
        }
    }
    // JavaMapImporter: an unpopulated McRegion or 1.12 chunk gets the Populate layer.
    if (!source.populated()) {
        for (int zz = 0; zz < 16; ++zz) {
            for (int xx = 0; xx < 16; ++xx) { world.at(position + QPoint(xx, zz)).populate = true; }
        }
    }
    using ReadOnly = MinecraftImportOptions::ReadOnly;
    if (markReadOnly || (readOnlyMode == ReadOnly::ManMade && (belowGround || aboveGround)) ||
        (readOnlyMode == ReadOnly::ManMadeAboveGround && aboveGround) || readOnlyMode == ReadOnly::All) {
        for (int zz = 0; zz < 16; ++zz) {
            for (int xx = 0; xx < 16; ++xx) { world.at(position + QPoint(xx, zz)).readOnly = true; }
        }
    }
}

} // namespace

static std::optional<World> importJavaDimension(const QDir &root, const LevelMetadata &metadata, DimensionKey key,
                                                const MinecraftImportOptions &options, const Progress &progress,
                                                QStringList &warnings) {
    const QDir region(root.filePath(regionPath(key, metadata.separated)));
    if (!region.exists()) { return std::nullopt; }
    const auto &data = metadata.data;
    struct Chunk { QString file; QPoint position; quint32 entry; };
    std::vector<Chunk> chunks;
    QSet<QPoint> tiles;
    const QRegularExpression regionPattern(R"(^r\.(-?\d+)\.(-?\d+)\.mc[ar]$)");
    const bool mcRegion = data.get("version").number == 19132;
    QSet<QPoint> loaded;
    for (const auto &fileName : region.entryList({mcRegion ? "r.*.mcr" : "r.*.mca"}, QDir::Files, QDir::Name)) {
        const auto match = regionPattern.match(fileName);
        if (!match.hasMatch()) { continue; }
        bool validX, validZ;
        const int rx = match.captured(1).toInt(&validX), rz = match.captured(2).toInt(&validZ);
        if (!validX || !validZ || std::abs(qint64(rx)) > 58600 || std::abs(qint64(rz)) > 58600) { continue; }
        const QRect regionBounds(rx * 512, rz * 512, 512, 512);
        if (options.selection.isValid() && !options.selection.intersects(regionBounds)) { continue; }
        const auto path = region.filePath(fileName);
        QFile file(path);
        require(file.open(QIODevice::ReadOnly), file.errorString());
        const auto entries = file.read(Sector);
        require(entries.size() == Sector, "Truncated Minecraft region header.");
        for (int i = 0; i < 1024; ++i) {
            const auto entry = qFromBigEndian<quint32>(entries.constData() + i * 4);
            if (entry == 0) { continue; }
            const QPoint chunkOrigin(regionBounds.x() + i % RegionSize * ChunkSize, regionBounds.y() + i / RegionSize * ChunkSize);
            // Chunks outside the selection are the importer's chunks to skip.
            if ((options.selection.isValid() && !options.selection.intersects(QRect(chunkOrigin, QSize(ChunkSize, ChunkSize)))) ||
                loaded.contains(chunkOrigin)) { continue; }
            loaded.insert(chunkOrigin);
            chunks.push_back({path, chunkOrigin, entry});
            tiles.insert(QPoint(chunkOrigin.x() >> 7, chunkOrigin.y() >> 7));
        }
    }
    if (tiles.isEmpty()) { return std::nullopt; }
    QRect tileRect;
    for (const auto tile : tiles) { tileRect |= QRect(tile, QSize(1, 1)); }
    require(tileRect.width() * TileSize <= MaxExtent && tileRect.height() * TileSize <= MaxExtent,
            "The save exceeds 4096 blocks per side. Select a smaller area to import.");

    // MapImportDialog: a noise tile factory from the save's build limits, seeded with the Minecraft seed.
    const qint64 seed = metadata.seed + (key == Nether ? 1 : key == End ? 2 : 0);
    const int waterLevel = mcRegion ? 128 / 2 - 2 : 62;
    TileFactorySettings factory{.shape = TileFactorySettings::Shape::Noise, .baseHeight = waterLevel - 4, .waterLevel = waterLevel,
                                .range = 20, .scale = 1, .beaches = true, .floodWithLava = false, .topTerrain = Terrain::Grass};
    if (key == Nether) { factory = {.baseHeight = 188, .waterLevel = 192, .beaches = false, .floodWithLava = true, .topTerrain = Terrain::Netherrack}; }
    if (key == End) { factory = {.baseHeight = 32, .waterLevel = 0, .beaches = false, .topTerrain = Terrain::EndStone}; }
    auto world = generateUpstreamTerrain(data.get("LevelName").text.trimmed(), tileRect, seed, factory);
    if (key != Overworld) {
        // JavaMapImporter builds the Nether and End from 0 up to at most 256.
        world.heightMapBase = 0;
        fillUpstreamTileFactory(world);
    }
    world.seed = seed;
    world.surfaceSettings->coverSteepTerrain = false;
    world.surfaceSettings->subsurface = key == Nether ? Terrain::Netherrack : key == End ? Terrain::EndStone : Terrain::Stone;
    world.surfaceSettings->resourceMinimum = 0;
    if (key == Overworld) { world.frostSettings = FrostSettings{.mode = FrostSettings::Mode::Flat}; }
    // Every column starts as a chunk that is not present, keeping the factory's terrain as Java's tiles do.
    QSet<QPoint> tilesPresent;
    for (auto &cell : world.cells) {
        cell.present = false;
        cell.hasHiddenHeightSample = true;
        cell.storedAbsent = true;
        // Java's automatic biome there, as a project read from Java keeps it.
        if (key == Nether) { cell.biome = Biome::NetherWastes; }
        else if (key == End) { cell.biome = Biome::TheEnd; }
    }
    QSet<QPoint> imported;
    const auto minHeight = mcRegion ? 0 : metadata.data.get("DataVersion").number >= 2860 ? MinY : 0;
    int done = 0;
    QFile file;
    for (const auto &chunk : chunks) {
        report(progress, 99 * done / int(chunks.size()));
        if (file.fileName() != chunk.file) {
            file.close();
            file.setFileName(chunk.file);
            require(file.open(QIODevice::ReadOnly), file.errorString());
        }
        Tag root;
        try {
            root = read(regionChunk(file, chunk.entry, chunk.position.x() / ChunkSize, chunk.position.y() / ChunkSize));
        } catch (const std::exception &error) {
            warnings.append(QStringLiteral("\"%1\" while reading chunk %2,%3; skipping chunk")
                                .arg(QString::fromUtf8(error.what())).arg(chunk.position.x() >> 4).arg(chunk.position.y() >> 4));
            ++done;
            continue;
        }
        // ChunkUtils.skipChunk: empty chunks Minecraft has only started to generate.
        const auto &status = (root.get("Level").type == Type::Compound ? root.get("Level") : root).get("Status").text;
        if (status == u"structure_starts" || status == u"biomes") {
            const auto &sections = root.get("Level").type == Type::Compound ? root.get("Level").get("Sections") : root.get("sections");
            const bool empty = std::all_of(sections.children.cbegin(), sections.children.cend(), [](const Tag &section) {
                const auto &palette = section.get("block_states").get("palette").children;
                const auto &old = section.get("Palette").children;
                const bool air = std::all_of(palette.cbegin(), palette.cend(), [](const Tag &e) { return e.get("Name").text == u"minecraft:air"; }) &&
                                 std::all_of(old.cbegin(), old.cend(), [](const Tag &e) { return e.get("Name").text == u"minecraft:air"; });
                const auto zero = [](const QByteArray &bytes) { return std::all_of(bytes.cbegin(), bytes.cend(), [](char b) { return b == 0; }); };
                return air && zero(section.get("SkyLight").bytes) && zero(section.get("BlockLight").bytes);
            });
            if (empty) { ++done; continue; }
        }
        importJavaChunk(world, chunk.position, root, key, options.readOnly, minHeight, mcRegion, &warnings);
        imported.insert(chunk.position);
        ++done;
    }
    // A tile whose 64 chunks are all missing is removed.
    for (const auto tile : tiles) {
        bool any = false;
        for (int c = 0; c < 64 && !any; ++c) { any = imported.contains(QPoint(tile.x() * TileSize + c % 8 * 16, tile.y() * TileSize + c / 8 * 16)); }
        if (any) { continue; }
        for (int z = 0; z < TileSize; ++z) {
            for (int x = 0; x < TileSize; ++x) {
                auto &cell = world.at(QPoint(tile.x() * TileSize + x, tile.y() * TileSize + z));
                cell = Cell{.present = false};
            }
        }
    }
    // Columns of tiles the save does not reach have no Java tile at all.
    for (int tz = tileRect.top(); tz <= tileRect.bottom(); ++tz) {
        for (int tx = tileRect.left(); tx <= tileRect.right(); ++tx) {
            if (tiles.contains(QPoint(tx, tz))) { continue; }
            for (int z = 0; z < TileSize; ++z) {
                for (int x = 0; x < TileSize; ++x) { world.at(QPoint(tx * TileSize + x, tz * TileSize + z)) = Cell{.present = false}; }
            }
        }
    }
    const auto &spawn = data.get("spawn").get("pos").ints;
    world.spawn = QPoint(spawn.size() == 3 ? spawn[0] : data.get("SpawnX").number, spawn.size() == 3 ? spawn[2] : data.get("SpawnZ").number);
    if (!world.contains(world.spawn) || !world.at(world.spawn).present) {
        const auto centre = world.bounds.center();
        int distance = std::numeric_limits<int>::max();
        for (int z = world.bounds.top(); z <= world.bounds.bottom(); ++z) {
            for (int x = world.bounds.left(); x <= world.bounds.right(); ++x) {
                if (!world.at({x, z}).present) { continue; }
                const int candidate = (QPoint(x, z) - centre).manhattanLength();
                if (candidate < distance) { distance = candidate; world.spawn = {x, z}; }
            }
        }
    }
    report(progress, 100);
    return world;
}

MinecraftImport importMinecraftMap(const QString &directory, const MinecraftImportOptions &options, const Progress &progress) {
    const QDir root(directory);
    const auto metadata = readLevelMetadata(root);
    MinecraftImport result;
    QList<DimensionKey> keys{Overworld};
    if (options.nether && QDir(root.filePath(regionPath(Nether, metadata.separated))).exists()) { keys.append(Nether); }
    if (options.end && QDir(root.filePath(regionPath(End, metadata.separated))).exists()) { keys.append(End); }
    int completed = 0;
    for (const auto key : keys) {
        QStringList warnings;
        auto dimension = importJavaDimension(root, metadata, key, options, [&](int percent) {
            return !progress || progress((completed * 100 + percent) / int(keys.size()));
        }, warnings);
        if (dimension) { result.project.dimensions.insert(key, std::move(*dimension)); }
        for (const auto &warning : warnings) { result.warnings.append(warning); }
        ++completed;
    }
    require(result.project.dimensions.contains(Overworld), "No generated Overworld chunks were found in the selected area.");
    // JavaMapImporter.importWorld: the level's settings become the project's.
    const auto &data = metadata.data;
    auto &world = result.project.options;
    world.starterChest = false;
    world.mapFeatures = data.get("MapFeatures").number != 0 ||
        data.get("WorldGenSettings").get("generate_features").number != 0;
    if (data.get("hardcore").number != 0) { world.gameType = WorldOptions::GameType::Hardcore; }
    else { world.gameType = WorldOptions::GameType(std::clamp<qint64>(data.get("GameType").number, 0, 2)); }
    world.difficulty = int(data.get("Difficulty").number);
    if (data.get("version").number != 19132 && data.get("BorderSize").real > 0) {
        auto &border = world.border;
        const auto value = [&](const char *key) { return data.get(key).real; };
        border.centreX = int(std::llround(value("BorderCenterX")));
        border.centreZ = int(std::llround(value("BorderCenterZ")));
        border.size = int(std::llround(value("BorderSize")));
        border.safeZone = int(std::llround(value("BorderSafeZone")));
        border.warningBlocks = int(std::llround(value("BorderWarningBlocks")));
        border.warningTime = int(std::llround(value("BorderWarningTime")));
        border.sizeLerpTarget = int(std::llround(value("BorderSizeLerpTarget")));
        border.sizeLerpTime = int(data.get("BorderSizeLerpTime").number);
        border.damagePerBlock = float(value("BorderDamagePerBlock"));
    }
    report(progress, 100);
    return result;
}

World importAnvil(const QString &directory, QRect selection, const Progress &progress) {
    return importMinecraftMap(directory, {.selection = selection, .nether = false, .end = false}, progress)
        .project.dimensions.value(Overworld);
}

Project importAnvilProject(const QString &directory, QRect selection, const Progress &progress) {
    return importMinecraftMap(directory, {.selection = selection}, progress).project;
}


// --- Merging into an existing Minecraft map (JavaWorldMerger) ------------------------------------------------------
// WorldPainter exports each region's first and second passes, merges every chunk of the region into the chunk read
// from the existing map (MC118AnvilChunk), post processes the merged region (Java1_15PostProcessor) and writes it
// out again. Regions without new terrain are copied unchanged, and regions that only the new terrain has are exported
// as usual.

namespace {

// The key order of a java.util.HashMap: the current iteration order and the table capacity.
struct JavaKeys {
    QStringList keys;
    int capacity = 16;
    // A compound jnbt read from a file (puts in file order into a HashMap, then CompoundTag copies it).
    static JavaKeys reread(const QStringList &fileOrder) { return {javaRereadOrder(fileOrder), javaCopyCapacity(int(fileOrder.size()))}; }
    // new CompoundTag(name, map): a copy of a map with this iteration order.
    static JavaKeys copied(const QStringList &order) {
        JavaKeys result;
        result.capacity = javaCopyCapacity(int(order.size()));
        result.keys = javaIterationOrder(order, result.capacity);
        return result;
    }
    void put(const QString &key) {
        if (keys.contains(key)) { return; }
        keys.push_back(key);
        while (keys.size() > capacity * 3 / 4) { capacity <<= 1; }
        keys = javaIterationOrder(keys, capacity);
    }
};

QStringList fileOrder(const Tag &tag) {
    if (!tag.keyOrder.isEmpty()) { return tag.keyOrder; }
    QStringList keys;
    for (const auto &[name, value] : tag.fields) { keys.push_back(name); }
    return keys;
}

// The ordering of a block entity, entity or fluid tick read from the existing map and written back unchanged.
Tag rereadTag(Tag tag) {
    applyJavaReread(tag);
    return tag;
}

struct ChunkSkipped : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Block descriptions for the merge rules (Material's flags).
struct MergeMaterial {
    ObjectBlock block;
    int category = 6;
    bool air = false;
    bool waterloggedProperty = false;
    bool waterlogged = false;
};

class MergeMaterials {
public:
    explicit MergeMaterials(BlockCatalog &catalog) : catalog_(catalog) {}
    BlockCatalog &catalog() { return catalog_; }
    TerrainMaterial material(Block block) {
        if (block >= Block::Count) { return catalog_.material(block); }
        const auto state = blockState(block, true);
        TerrainMaterial result{.id = state.get("Name").text};
        if (state.fields.contains("Properties")) {
            const auto &properties = state.get("Properties");
            for (const auto &name : fileOrder(properties)) {
                result.properties.insert(name, properties.get(name).text);
                result.propertyOrder.push_back(name);
            }
        }
        return result;
    }
    const MergeMaterial &describe(Block block) {
        const auto index = std::size_t(block);
        if (index >= described_.size()) { described_.resize(index + 1); }
        auto &slot = described_[index];
        if (!slot) {
            MergeMaterial value;
            value.block = describeBlock(material(block));
            const auto &id = value.block.material.id;
            const auto &info = value.block.info;
            value.air = id == u"minecraft:air" || id == u"minecraft:cave_air" || id == u"minecraft:void_air";
            if (!info.known) {
                value.category = 6;
                value.block.info.treeRelated = info.leaf || id.endsWith(u"_log") || id.endsWith(u"_wood") || id.endsWith(u"_stem") ||
                                               id.endsWith(u"_hyphea") || id.endsWith(u"_sapling");
            } else if (value.air) { value.category = 0; }
            else if (id == u"minecraft:water" || id == u"minecraft:lava") { value.category = 1; }
            else if (info.veryInsubstantial) { value.category = 2; }
            else if (!info.natural) { value.category = 3; }
            else if (info.resource) { value.category = 4; }
            else { value.category = 5; }
            value.waterloggedProperty = info.properties.contains("waterlogged");
            value.waterlogged = value.block.material.properties.value("waterlogged") == u"true";
            slot = std::make_unique<MergeMaterial>(std::move(value));
        }
        return *slot;
    }
    Block block(const TerrainMaterial &material) {
        if (material.id == u"minecraft:air" && material.properties.isEmpty()) { return Block::Air; }
        return catalog_.add(material);
    }
    Block named(const QString &id, QMap<QString, QString> properties = {}) {
        auto material = resolveTerrainMaterial(id, properties);
        material.propertyOrder = properties.keys();
        return block(material);
    }
    Block withProperty(Block block, const QString &name, const QString &value) {
        return this->block(wp::withProperty(material(block), name, value));
    }

private:
    BlockCatalog &catalog_;
    std::vector<std::unique_ptr<MergeMaterial>> described_;
};

constexpr int SectionVolume = 4096;

// MC118AnvilChunk.Section.
struct Section118 {
    int level = 0;
    bool fresh = true;
    // MC115AnvilChunk packs indices across longs for 1.15 and for sections it creates.
    bool straddle = true;
    Tag tag = compound({});
    std::optional<Block> single = Block::Air;
    std::vector<Block> blocks;
    std::optional<QString> singleBiome;
    std::vector<QString> biomes;
    QByteArray sky, light;

    bool isEmpty() const {
        if (single && *single != Block::Air) { return false; }
        if (!single && std::any_of(blocks.cbegin(), blocks.cend(), [](Block block) { return block != Block::Air; })) { return false; }
        if (std::any_of(sky.cbegin(), sky.cend(), [](char value) { return value != 0; })) { return false; }
        if (std::any_of(light.cbegin(), light.cend(), [](char value) { return value != 0; })) { return false; }
        return true;
    }
    bool hasBiomes() const { return (singleBiome && *singleBiome != u"minecraft:plains") || !biomes.empty(); }
};

int paletteBits(qsizetype words, int count, int paletteSize, int minimumBits) {
    const int bits = std::max(minimumBits, int(std::bit_width(unsigned(std::max(paletteSize - 1, 0)))));
    if ((count + 64 / bits - 1) / (64 / bits) == words) { return bits; }
    for (int candidate = 1; candidate <= 32; ++candidate) {
        if ((count + 64 / candidate - 1) / (64 / candidate) == words) { return candidate; }
    }
    throw std::runtime_error("Minecraft chunk palette data has an unexpected length.");
}

std::vector<int> unpackAll(const QVector<qint64> &words, int count, int bits) {
    std::vector<int> result(count);
    const int perLong = 64 / bits;
    for (int i = 0; i < count; ++i) {
        result[i] = int((quint64(words[i / perLong]) >> ((i % perLong) * bits)) & ((1ULL << bits) - 1));
    }
    return result;
}

// The chunk formats JavaWorldMerger merges into: MC118AnvilChunk (named 3D biomes), MC115AnvilChunk (numeric 3D
// biomes), MC12AnvilChunk (2D biomes) and MCRegionChunk (no biomes).
struct QuartBiome {
    int id = -1;
    std::optional<QString> name;
};

class MergeChunk;
void normaliseBlockEntities(MergeChunk &chunk, class MergeMaterials &materials);

class MergeChunk {
public:
    enum class Biomes { None, Flat, Numeric3D, Named3D };
    virtual ~MergeChunk() = default;
    virtual int x() const = 0;
    virtual int z() const = 0;
    virtual bool holds(int y) const = 0;
    virtual int minHeight() const = 0;
    virtual int maxHeight() const = 0;
    virtual bool fresh() const = 0;
    virtual Tag::List &blockEntities() = 0;
    virtual Tag::List &entities() = 0;
    virtual Block block(int x, int y, int z) const = 0;
    virtual void setBlock(int x, int y, int z, Block block) = 0;
    virtual int skyLight(int x, int y, int z) const = 0;
    virtual void setSkyLight(int x, int y, int z, int value) = 0;
    virtual int blockLight(int x, int y, int z) const = 0;
    virtual void setBlockLight(int x, int y, int z, int value) = 0;
    virtual int highestNonAir(int x, int z) const = 0;
    virtual int highestNonAir() const = 0;
    virtual void addFluidTick(int x, int y, int z, const MergeMaterial &material, JavaRandom &random) = 0;
    // The region compound and, for formats that keep entities apart, the entities compound.
    virtual std::pair<Tag, std::optional<Tag>> write(MergeMaterials &materials) = 0;
    // What the format supports (isBiomesSupported, is3DBiomesSupported, isNamedBiomesSupported) and whether this
    // chunk has that data (isBiomesAvailable and friends).
    virtual Biomes biomeSupport() const = 0;
    // MCNumberedBlocksChunk (1.2 - 1.12 and Beta) rather than MCNamedBlocksChunk.
    virtual bool numberedBlocks() const { return false; }
    virtual bool biomesAvailable() const = 0;
    virtual int flatBiome(int x, int z) const { Q_UNUSED(x) Q_UNUSED(z) return 0; }
    virtual void setFlatBiome(int x, int z, int biome) { Q_UNUSED(x) Q_UNUSED(z) Q_UNUSED(biome) }
    virtual QuartBiome quartBiome(int x, int y, int z) const { Q_UNUSED(x) Q_UNUSED(y) Q_UNUSED(z) return {}; }
    virtual void setQuartBiome(int x, int y, int z, const QuartBiome &biome) { Q_UNUSED(x) Q_UNUSED(y) Q_UNUSED(z) Q_UNUSED(biome) }
    virtual void setTerrainPopulated(bool populated) { Q_UNUSED(populated) }
    // The height map, which only MC12AnvilChunk keeps (the others answer the default water level).
    virtual int height(int x, int z) const { Q_UNUSED(x) Q_UNUSED(z) return 62; }
    virtual void setHeight(int x, int z, int height) { Q_UNUSED(x) Q_UNUSED(z) Q_UNUSED(height) }
};

// MC118AnvilChunk, holding a chunk read from the existing map or created by WorldPainter's chunk factory (fresh).
class Chunk118 final : public MergeChunk {
public:
    Chunk118(const Tag &root, const Tag *entities, int minHeight, int maxHeight, MergeMaterials &materials, bool fresh)
        : fresh_(fresh), maxHeight_(maxHeight), under_((-minHeight) >> 4), sections_((maxHeight >> 4) + ((-minHeight) >> 4)) {
        root_ = root;
        rootKeys_ = fresh ? JavaKeys{} : JavaKeys::reread(fileOrder(root));
        if (entities) {
            entitiesRoot_ = *entities;
            entityKeys_ = JavaKeys::reread(fileOrder(*entities));
        }
        dataVersion_ = int(root.get("DataVersion").number);
        if (root.fields.contains("sections")) {
            for (const auto &section : root.get("sections").children) { readSection(section, materials); }
        }
        if (fresh) {
            // WorldPainterChunkFactory sets a biome in every section, so sections that were not written hold plains.
            for (std::size_t i = 0; i < sections_.size(); ++i) {
                if (!sections_[i]) {
                    sections_[i].emplace();
                    sections_[i]->level = int(i) - under_;
                    sections_[i]->singleBiome = QStringLiteral("minecraft:plains");
                }
            }
        }
        if (root.fields.contains("Heightmaps")) {
            const auto &maps = root.get("Heightmaps");
            heightmapOrder_ = fresh ? fileOrder(maps) : JavaKeys::reread(fileOrder(maps)).keys;
            for (const auto &name : heightmapOrder_) { heightmaps_[name] = maps.get(name); }
        }
        if (entities && entities->fields.contains("Entities")) {
            for (const auto &entity : entities->get("Entities").children) { entities_.push_back(fresh ? entity : rereadTag(entity)); }
        }
        if (root.fields.contains("block_entities")) {
            for (const auto &entity : root.get("block_entities").children) { blockEntities_.push_back(fresh ? entity : rereadTag(entity)); }
        }
        if (root.fields.contains("fluid_ticks")) {
            for (const auto &tick : root.get("fluid_ticks").children) { fluidTicks_.push_back(fresh ? tick : rereadTag(tick)); }
        }
        x_ = int(root.get("xPos").number);
        z_ = int(root.get("zPos").number);
        lastUpdate_ = root.get("LastUpdate").number;
        inhabited_ = root.get("InhabitedTime").number;
        status_ = root.get("Status").text;
        lightOn_ = root.fields.contains("isLightOn") && root.get("isLightOn").number != 0;
    }

    int x() const override { return x_; }
    int z() const override { return z_; }
    std::optional<Section118> &checkedSection(int index) {
        if (index < 0 || index >= int(sections_.size())) {
            throw std::runtime_error(QStringLiteral("chunk %1,%2 section index %3 of %4").arg(x_).arg(z_).arg(index).arg(sections_.size()).toStdString());
        }
        return sections_[std::size_t(index)];
    }
    const std::optional<Section118> &checkedSection(int index) const { return const_cast<Chunk118 *>(this)->checkedSection(index); }
    bool holds(int y) const override { const int index = (y >> 4) + under_; return index >= 0 && index < int(sections_.size()); }
    int minHeight() const override { return -(under_ << 4); }
    int maxHeight() const override { return maxHeight_; }
    bool fresh() const override { return fresh_; }
    Tag::List &blockEntities() override { return blockEntities_; }
    Tag::List &entities() override { return entities_; }

    Block block(int x, int y, int z) const override {
        const auto &section = checkedSection((y >> 4) + under_);
        if (!section) { return Block::Air; }
        if (section->single) { return *section->single; }
        return section->blocks[std::size_t(x | (z << 4) | ((y & 15) << 8))];
    }
    void setBlock(int x, int y, int z, Block block) override {
        const int level = y >> 4;
        auto &section = checkedSection(level + under_);
        if (!section) {
            if (block == Block::Air) { return; }
            section.emplace();
            section->level = level;
        }
        if (section->single) {
            if (block == *section->single) { return; }
            section->blocks.assign(SectionVolume, *section->single);
            section->single.reset();
        }
        section->blocks[std::size_t(x | (z << 4) | ((y & 15) << 8))] = block;
    }
    int skyLight(int x, int y, int z) const override {
        const int level = y >> 4;
        const auto &section = checkedSection(level + under_);
        if (!section || section->sky.isEmpty()) { return level > highestSky_ ? 15 : 0; }
        return nibble(section->sky, x, y, z);
    }
    void setSkyLight(int x, int y, int z, int value) override {
        const int level = y >> 4;
        auto &section = checkedSection(level + under_);
        const int implied = level > highestSky_ ? 15 : 0;
        if (!section) {
            if (value == implied) { return; }
            section.emplace();
            section->level = level;
        }
        if (section->sky.isEmpty()) {
            if (value == implied) { return; }
            section->sky = QByteArray(2048, '\0');
            if (level > highestSky_) {
                section->sky.fill(char(0xff));
                highestSky_ = level;
            }
        }
        setNibble(section->sky, x, y, z, value);
    }
    int blockLight(int x, int y, int z) const override {
        const auto &section = checkedSection((y >> 4) + under_);
        if (!section || section->light.isEmpty()) { return 0; }
        return nibble(section->light, x, y, z);
    }
    void setBlockLight(int x, int y, int z, int value) override {
        const int level = y >> 4;
        auto &section = checkedSection(level + under_);
        if (!section) {
            if (value == 0) { return; }
            section.emplace();
            section->level = level;
        }
        if (section->light.isEmpty()) {
            if (value == 0) { return; }
            section->light = QByteArray(2048, '\0');
        }
        setNibble(section->light, x, y, z, value);
    }
    Biomes biomeSupport() const override { return Biomes::Named3D; }
    bool biomesAvailable() const override { return true; }
    QuartBiome quartBiome(int x, int y, int z) const override { return QuartBiome{.name = namedBiome(x, y, z)}; }
    void setQuartBiome(int x, int y, int z, const QuartBiome &biome) override { setNamedBiome(x, y, z, biome.name); }
    std::optional<QString> namedBiome(int x, int y, int z) const {
        const auto index = (y >> 2) + under_;
        if (index < 0 || index >= int(sections_.size())) { throw ChunkSkipped("biome out of range"); }
        const auto &section = sections_[std::size_t(index)];
        if (!section) { return std::nullopt; }
        if (section->singleBiome) { return section->singleBiome; }
        if (!section->biomes.empty()) { return section->biomes[std::size_t(x | (z << 2) | ((y & 3) << 4))]; }
        return std::nullopt;
    }
    void setNamedBiome(int x, int y, int z, const std::optional<QString> &biome) {
        if (!biome) { throw ChunkSkipped("null biome"); }
        const int level = y >> 2;
        const auto index = level + under_;
        if (index < 0 || index >= int(sections_.size())) { throw ChunkSkipped("biome out of range"); }
        auto &section = sections_[std::size_t(index)];
        if (!section) {
            section.emplace();
            section->level = level;
            section->singleBiome = *biome;
        } else if (section->singleBiome) {
            if (*biome != *section->singleBiome) {
                section->biomes.assign(64, *section->singleBiome);
                section->biomes[std::size_t(x | (z << 2) | ((y & 3) << 4))] = *biome;
                section->singleBiome.reset();
            }
        } else if (section->biomes.empty()) {
            section->singleBiome = *biome;
        } else {
            section->biomes[std::size_t(x | (z << 2) | ((y & 3) << 4))] = *biome;
        }
    }
    int highestNonAir(int x, int z) const override {
        for (int index = int(sections_.size()) - 1; index >= 0; --index) {
            const auto &section = sections_[std::size_t(index)];
            if (!section) { continue; }
            if (section->single) {
                if (*section->single == Block::Air) { continue; }
                return ((index - under_) << 4) | 15;
            }
            for (int y = 15; y >= 0; --y) {
                if (section->blocks[std::size_t(x | (z << 4) | (y << 8))] != Block::Air) { return ((index - under_) << 4) | y; }
            }
        }
        return std::numeric_limits<int>::min();
    }
    int highestNonAir() const override {
        for (int index = int(sections_.size()) - 1; index >= 0; --index) {
            const auto &section = sections_[std::size_t(index)];
            if (!section) { continue; }
            if (section->single) {
                if (*section->single == Block::Air) { continue; }
                return ((index - under_) << 4) | 15;
            }
            for (int y = 15; y >= 0; --y) {
                for (int column = 0; column < 256; ++column) {
                    if (section->blocks[std::size_t(column | (y << 8))] != Block::Air) { return ((index - under_) << 4) | y; }
                }
            }
        }
        return std::numeric_limits<int>::min();
    }
    // MC118AnvilChunk.addFluidTick.
    void addFluidTick(int x, int y, int z, const MergeMaterial &material, JavaRandom &random) override {
        x = (x_ << 4) | x;
        z = (z_ << 4) | z;
        const auto &state = material.block.material;
        QString identity;
        if (material.block.containsWater) { identity = QStringLiteral("minecraft:water"); }
        else if (state.id == u"minecraft:water") { identity = QStringLiteral("minecraft:flowing_water"); }
        else if (state.id == u"minecraft:lava") {
            identity = state.properties.value("level", "0") == u"0" ? QStringLiteral("minecraft:lava") : QStringLiteral("minecraft:flowing_lava");
        } else { identity = state.id; }
        for (auto tick = fluidTicks_.begin(); tick != fluidTicks_.end(); ++tick) {
            if (tick->get("x").number == x && tick->get("y").number == y && tick->get("z").number == z) {
                if (tick->get("i").text == identity) { return; }
                fluidTicks_.erase(tick);
                break;
            }
        }
        auto tick = compound({{"x", integer(x)}, {"y", integer(y)}, {"z", integer(z)}, {"i", string(identity)}, {"p", integer(0)},
                              {"t", integer(random.nextInt(30) + 1)}});
        tick.keyOrder = JavaKeys::copied({"x", "y", "z", "i", "p", "t"}).keys;
        fluidTicks_.push_back(std::move(tick));
    }

    // MC118AnvilChunk.toMultipleNBT: the region compound and, when there is one, the entities compound.
    std::pair<Tag, std::optional<Tag>> write(MergeMaterials &materials) override {
        Tag::List sections;
        for (auto &section : sections_) {
            if (section && (!section->isEmpty() || section->hasBiomes())) { sections.push_back(writeSection(*section, materials)); }
        }
        auto &root = root_;
        const auto set = [&](const QString &name, Tag value) {
            root.fields[name] = std::move(value);
            rootKeys_.put(name);
        };
        set("sections", list(Type::Compound, std::move(sections)));
        {
            // heightMaps (a HashMap filled from the file), copied into new HashMap(size) and then into the compound.
            const int count = int(heightmapOrder_.size());
            auto order = javaIterationOrder(heightmapOrder_, javaGrownCapacity(count));
            int sized = javaTableSizeFor(std::max(count, 1));
            while (count > sized * 3 / 4) { sized <<= 1; }
            order = javaIterationOrder(order, sized);
            auto maps = compound({});
            for (const auto &name : order) { maps.fields[name] = heightmaps_[name]; }
            maps.keyOrder = JavaKeys::copied(order).keys;
            set("Heightmaps", std::move(maps));
        }
        std::optional<Tag> entityRoot;
        if (!entities_.empty() || entitiesRoot_) {
            entityRoot = entitiesRoot_ ? *entitiesRoot_ : compound({});
            if (!entitiesRoot_) { entityKeys_ = JavaKeys{}; }
            const auto setEntity = [&](const QString &name, Tag value) {
                entityRoot->fields[name] = std::move(value);
                entityKeys_.put(name);
            };
            // MC118AnvilChunk writes an empty list under "entities" rather than "Entities".
            setEntity(entities_.empty() ? QStringLiteral("entities") : QStringLiteral("Entities"), list(Type::Compound, entities_));
            setEntity("DataVersion", integer(dataVersion_));
            setEntity("Position", intArray({x_, z_}));
            entityRoot->keyOrder = entityKeys_.keys;
        }
        set("block_entities", list(Type::Compound, blockEntities_));
        set("LastUpdate", longInt(lastUpdate_));
        set("xPos", integer(x_));
        set("yPos", integer(-under_));
        set("zPos", integer(z_));
        set("Status", string(status_));
        set("isLightOn", byte(lightOn_ ? 1 : 0));
        set("InhabitedTime", longInt(inhabited_));
        set("fluid_ticks", list(Type::Compound, fluidTicks_));
        set("DataVersion", integer(dataVersion_));
        root.keyOrder = rootKeys_.keys;
        return {root, entityRoot};
    }

private:
    static int nibble(const QByteArray &array, int x, int y, int z) {
        const int offset = x | ((z | ((y & 15) << 4)) << 4);
        const auto value = quint8(array[offset / 2]);
        return offset % 2 == 0 ? value & 0x0f : value >> 4;
    }
    static void setNibble(QByteArray &array, int x, int y, int z, int value) {
        const int offset = x | ((z | ((y & 15) << 4)) << 4);
        auto current = quint8(array[offset / 2]);
        current = offset % 2 == 0 ? quint8((current & 0xf0) | (value & 0x0f)) : quint8((current & 0x0f) | ((value & 0x0f) << 4));
        array[offset / 2] = char(current);
    }

    void readSection(const Tag &tag, MergeMaterials &materials) {
        if (!tag.fields.contains("block_states")) { return; }
        const auto &states = tag.get("block_states");
        if (!states.fields.contains("palette")) { return; }
        Section118 section;
        section.fresh = fresh_;
        section.tag = tag;
        section.level = int(tag.get("Y").number);
        std::vector<Block> palette;
        for (const auto &entry : states.get("palette").children) {
            TerrainMaterial material{.id = entry.get("Name").text};
            if (entry.fields.contains("Properties")) {
                const auto &properties = entry.get("Properties");
                for (const auto &name : JavaKeys::reread(fileOrder(properties)).keys) {
                    if (properties.get(name).type != Type::String) { continue; }
                    material.properties.insert(name, properties.get(name).text);
                    material.propertyOrder.push_back(name);
                }
            }
            const bool plainAir = material.id == u"minecraft:air" && !entry.fields.contains("Properties");
            palette.push_back(plainAir ? Block::Air : materials.block(resolveMaterial(std::move(material))));
        }
        if (states.fields.contains("data")) {
            const auto &words = states.get("data").longs;
            const auto indexes = unpackAll(words, SectionVolume, paletteBits(words.size(), SectionVolume, int(palette.size()), 4));
            section.single.reset();
            section.blocks.resize(SectionVolume);
            for (int i = 0; i < SectionVolume; ++i) {
                require(indexes[i] < int(palette.size()), "Minecraft chunk palette index is out of range.");
                section.blocks[i] = palette[indexes[i]];
            }
        } else if (palette.size() == 1) {
            section.single = palette[0];
        } else {
            return;
        }
        if (tag.fields.contains("biomes")) {
            const auto &biomes = tag.get("biomes");
            if (!biomes.fields.contains("palette")) { return; }
            QStringList names;
            for (const auto &entry : biomes.get("palette").children) { names.push_back(entry.text); }
            if (biomes.fields.contains("data")) {
                const auto &words = biomes.get("data").longs;
                const auto indexes = unpackAll(words, 64, paletteBits(words.size(), 64, int(names.size()), 1));
                section.biomes.resize(64);
                for (int i = 0; i < 64; ++i) { section.biomes[i] = names.value(indexes[i]); }
            } else if (names.size() == 1) {
                section.singleBiome = names[0];
            } else {
                return;
            }
        }
        if (tag.fields.contains("SkyLight")) { section.sky = tag.get("SkyLight").bytes; }
        if (tag.fields.contains("BlockLight")) { section.light = tag.get("BlockLight").bytes; }
        const int index = section.level + under_;
        if (index < 0 || index >= int(sections_.size())) { return; }
        if (!section.sky.isEmpty() && section.level > highestSky_) { highestSky_ = section.level; }
        sections_[std::size_t(index)] = std::move(section);
    }

    static TerrainMaterial resolveMaterial(TerrainMaterial material) {
        material.properties.remove("");
        auto order = material.propertyOrder;
        auto resolved = resolveTerrainMaterial(material.id, material.properties);
        resolved.propertyOrder = std::move(order);
        return resolved;
    }

    Tag writeSection(Section118 &section, MergeMaterials &materials) {
        auto keys = section.fresh ? JavaKeys{} : JavaKeys::reread(fileOrder(section.tag));
        auto &tag = section.tag;
        const auto set = [&](const QString &name, Tag value) {
            tag.fields[name] = std::move(value);
            keys.put(name);
        };
        set("Y", byte(qint8(section.level)));
        auto &catalog = materials.catalog();
        if (section.single) {
            auto states = compound({{"palette", list(Type::Compound, {catalog.state(*section.single, true)})}});
            states.keyOrder = {"palette"};
            set("block_states", std::move(states));
        } else {
            std::array<Block, SectionVolume> values;
            std::copy(section.blocks.cbegin(), section.blocks.cend(), values.begin());
            set("block_states", palette<Block, int(Block::Count)>(values, 4, Type::Compound, true,
                [&](Block block) { return catalog.state(block, true); }));
        }
        if (section.singleBiome) {
            auto biomes = compound({{"palette", list(Type::String, {string(*section.singleBiome)})}});
            biomes.keyOrder = {"palette"};
            set("biomes", std::move(biomes));
        } else if (!section.biomes.empty()) {
            QStringList names;
            std::array<int, 64> values;
            for (int i = 0; i < 64; ++i) {
                auto found = names.indexOf(section.biomes[i]);
                if (found < 0) {
                    found = names.size();
                    names.push_back(section.biomes[i]);
                }
                values[i] = int(found);
            }
            set("biomes", palette<int, 64>(values, 1, Type::String, true, [&](int value) { return string(names[value]); }, false, true));
        }
        if (!section.sky.isEmpty()) {
            Tag value;
            value.type = Type::Bytes;
            value.bytes = section.sky;
            set("SkyLight", std::move(value));
        }
        if (!section.light.isEmpty()) {
            Tag value;
            value.type = Type::Bytes;
            value.bytes = section.light;
            set("BlockLight", std::move(value));
        }
        tag.keyOrder = keys.keys;
        return tag;
    }

    bool fresh_;
    int maxHeight_;
    int under_;
    std::vector<std::optional<Section118>> sections_;
    int highestSky_ = std::numeric_limits<int>::min();
    Tag root_;
    JavaKeys rootKeys_;
    std::optional<Tag> entitiesRoot_;
    JavaKeys entityKeys_;
    QStringList heightmapOrder_;
    std::map<QString, Tag> heightmaps_;
    Tag::List entities_, blockEntities_, fluidTicks_;
    int x_ = 0, z_ = 0, dataVersion_ = 2860;
    qint64 lastUpdate_ = 0, inhabited_ = 0;
    QString status_;
    bool lightOn_ = false;
};

// MC115AnvilChunk (Minecraft 1.15 to 1.17): sections with a palette under "Level", numeric 3D biomes, entities in the
// chunk. A chunk read from the existing map keeps its compound and is written back with the keys WorldPainter sets.
class Chunk115 final : public MergeChunk {
public:
    Chunk115(const Tag &root, int maxHeight, MergeMaterials &materials, bool fresh)
        : fresh_(fresh), maxHeight_(maxHeight), sections_(std::size_t(maxHeight >> 4)) {
        level_ = root.get("Level");
        levelKeys_ = fresh ? JavaKeys{} : JavaKeys::reread(fileOrder(level_));
        dataVersion_ = int(root.get("DataVersion").number);
        if (level_.fields.contains("Sections")) {
            for (const auto &section : level_.get("Sections").children) { readSection(section, materials); }
        }
        if (level_.fields.contains("Biomes")) {
            const auto &tag = level_.get("Biomes");
            if (tag.type == Type::Ints) {
                biomes_.assign(tag.ints.cbegin(), tag.ints.cend());
            } else if (tag.type == Type::Bytes) {
                for (const char value : tag.bytes) { biomes_.push_back(quint8(value)); }
            }
            for (auto &biome : biomes_) { if (biome < 0) { biome &= 0xff; } }
            if (biomes_.size() == 256) { migrateFlatBiomes(); }
        }
        if (level_.fields.contains("Entities")) {
            for (const auto &entity : level_.get("Entities").children) { entities_.push_back(fresh ? entity : rereadTag(entity)); }
        }
        if (level_.fields.contains("TileEntities")) {
            for (const auto &entity : level_.get("TileEntities").children) { blockEntities_.push_back(fresh ? entity : rereadTag(entity)); }
        }
        if (level_.fields.contains("LiquidTicks")) {
            for (const auto &tick : level_.get("LiquidTicks").children) { liquidTicks_.push_back(fresh ? tick : rereadTag(tick)); }
        }
        lastUpdate_ = level_.get("LastUpdate").number;
        x_ = int(level_.get("xPos").number);
        z_ = int(level_.get("zPos").number);
        status_ = level_.get("Status").text;
        lightOn_ = level_.fields.contains("isLightOn") && level_.get("isLightOn").number != 0;
        inhabited_ = level_.get("InhabitedTime").number;
    }

    int x() const override { return x_; }
    int z() const override { return z_; }
    bool holds(int y) const override { return y >= 0 && y < maxHeight_; }
    int minHeight() const override { return 0; }
    int maxHeight() const override { return maxHeight_; }
    bool fresh() const override { return fresh_; }
    Tag::List &blockEntities() override { return blockEntities_; }
    Tag::List &entities() override { return entities_; }

    Block block(int x, int y, int z) const override {
        if (y < 0 || y >= maxHeight_) { return Block::Air; }
        const auto &section = sections_[std::size_t(y >> 4)];
        if (!section) { return Block::Air; }
        if (section->single) { return *section->single; }
        return section->blocks[std::size_t(x | (z << 4) | ((y & 15) << 8))];
    }
    void setBlock(int x, int y, int z, Block block) override {
        if (y < 0 || y >= maxHeight_) { return; }
        auto &section = sections_[std::size_t(y >> 4)];
        if (!section) {
            if (block == Block::Air) { return; }
            section.emplace();
            section->level = y >> 4;
        }
        if (section->single) {
            if (block == *section->single) { return; }
            section->blocks.assign(SectionVolume, *section->single);
            section->single.reset();
        }
        section->blocks[std::size_t(x | (z << 4) | ((y & 15) << 8))] = block;
    }
    int skyLight(int x, int y, int z) const override {
        const int level = y >> 4;
        if (y < 0 || y >= maxHeight_) { return level > highestSky_ ? 15 : 0; }
        const auto &section = sections_[std::size_t(level)];
        if (!section || section->sky.isEmpty()) { return level > highestSky_ ? 15 : 0; }
        return nibble(section->sky, x, y, z);
    }
    void setSkyLight(int x, int y, int z, int value) override {
        if (y < 0 || y >= maxHeight_) { return; }
        const int level = y >> 4;
        auto &section = sections_[std::size_t(level)];
        const int implied = level > highestSky_ ? 15 : 0;
        if (!section) {
            if (value == implied) { return; }
            section.emplace();
            section->level = level;
        }
        if (section->sky.isEmpty()) {
            if (value == implied) { return; }
            section->sky = QByteArray(2048, '\0');
            if (level > highestSky_) {
                section->sky.fill(char(0xff));
                highestSky_ = level;
            }
        }
        setNibble(section->sky, x, y, z, value);
    }
    int blockLight(int x, int y, int z) const override {
        if (y < 0 || y >= maxHeight_) { return 0; }
        const auto &section = sections_[std::size_t(y >> 4)];
        if (!section || section->light.isEmpty()) { return 0; }
        return nibble(section->light, x, y, z);
    }
    void setBlockLight(int x, int y, int z, int value) override {
        if (y < 0 || y >= maxHeight_) { return; }
        const int level = y >> 4;
        auto &section = sections_[std::size_t(level)];
        if (!section) {
            if (value == 0) { return; }
            section.emplace();
            section->level = level;
        }
        if (section->light.isEmpty()) {
            if (value == 0) { return; }
            section->light = QByteArray(2048, '\0');
        }
        setNibble(section->light, x, y, z, value);
    }
    int highestNonAir(int x, int z) const override {
        for (int index = int(sections_.size()) - 1; index >= 0; --index) {
            const auto &section = sections_[std::size_t(index)];
            if (!section) { continue; }
            for (int y = 15; y >= 0; --y) {
                if (blockIn(*section, x | (z << 4) | (y << 8)) != Block::Air) { return (index << 4) | y; }
            }
        }
        return std::numeric_limits<int>::min();
    }
    int highestNonAir() const override {
        for (int index = int(sections_.size()) - 1; index >= 0; --index) {
            const auto &section = sections_[std::size_t(index)];
            if (!section) { continue; }
            for (int y = 15; y >= 0; --y) {
                for (int column = 0; column < 256; ++column) {
                    if (blockIn(*section, column | (y << 8)) != Block::Air) { return (index << 4) | y; }
                }
            }
        }
        return std::numeric_limits<int>::min();
    }
    // MC115AnvilChunk.addLiquidTick.
    void addFluidTick(int x, int y, int z, const MergeMaterial &material, JavaRandom &random) override {
        x = (x_ << 4) | x;
        z = (z_ << 4) | z;
        const auto &state = material.block.material;
        QString identity;
        if (material.block.containsWater) { identity = QStringLiteral("minecraft:water"); }
        else if (state.id == u"minecraft:water") { identity = QStringLiteral("minecraft:flowing_water"); }
        else if (state.id == u"minecraft:lava") {
            identity = state.properties.value("level", "0") == u"0" ? QStringLiteral("minecraft:lava") : QStringLiteral("minecraft:flowing_lava");
        } else { identity = state.id; }
        for (auto tick = liquidTicks_.begin(); tick != liquidTicks_.end(); ++tick) {
            if (tick->get("x").number == x && tick->get("y").number == y && tick->get("z").number == z) {
                if (tick->get("i").text == identity) { return; }
                liquidTicks_.erase(tick);
                break;
            }
        }
        auto tick = compound({{"x", integer(x)}, {"y", integer(y)}, {"z", integer(z)}, {"i", string(identity)}, {"p", integer(0)},
                              {"t", integer(random.nextInt(30) + 1)}});
        tick.keyOrder = JavaKeys::copied({"x", "y", "z", "i", "p", "t"}).keys;
        liquidTicks_.push_back(std::move(tick));
    }

    Biomes biomeSupport() const override { return Biomes::Numeric3D; }
    bool biomesAvailable() const override { return !biomes_.empty(); }
    QuartBiome quartBiome(int x, int y, int z) const override {
        const int index = x + z * 4 + y * 16;
        return QuartBiome{.id = index >= 0 && index < int(biomes_.size()) ? biomes_[std::size_t(index)] : 1};
    }
    void setQuartBiome(int x, int y, int z, const QuartBiome &biome) override {
        if (biomes_.empty()) { biomes_.assign(std::size_t(16 * (maxHeight_ / 4)), 0); }
        biomes_.at(std::size_t(x + z * 4 + y * 16)) = biome.id;
    }
    void setTerrainPopulated(bool populated) override {
        if (!populated) { throw std::runtime_error("Terrain population is not supported for Minecraft 1.15 - 1.17."); }
        status_ = QStringLiteral("full");
    }

    // MC115AnvilChunk.toNBT.
    std::pair<Tag, std::optional<Tag>> write(MergeMaterials &materials) override {
        Tag::List sections;
        for (auto &section : sections_) {
            if (section && !section->isEmpty()) { sections.push_back(writeSection(*section, materials)); }
        }
        const auto set = [&](const QString &name, Tag value) {
            level_.fields[name] = std::move(value);
            levelKeys_.put(name);
        };
        set("Sections", list(Type::Compound, std::move(sections)));
        if (!biomes_.empty()) { set("Biomes", intArray(QVector<qint32>(biomes_.cbegin(), biomes_.cend()))); }
        set("Entities", list(Type::Compound, entities_));
        set("TileEntities", list(Type::Compound, blockEntities_));
        set("LastUpdate", longInt(lastUpdate_));
        set("xPos", integer(x_));
        set("zPos", integer(z_));
        set("Status", string(status_));
        set("isLightOn", byte(lightOn_ ? 1 : 0));
        set("InhabitedTime", longInt(inhabited_));
        set("LiquidTicks", list(Type::Compound, liquidTicks_));
        level_.keyOrder = levelKeys_.keys;
        auto root = compound({{"Level", level_}, {"DataVersion", integer(dataVersion_)}});
        JavaKeys rootKeys;
        rootKeys.put("Level");
        rootKeys.put("DataVersion");
        root.keyOrder = rootKeys.keys;
        return {root, std::nullopt};
    }

private:
    static Block blockIn(const Section118 &section, int index) { return section.single ? *section.single : section.blocks[std::size_t(index)]; }
    static int nibble(const QByteArray &array, int x, int y, int z) {
        const int offset = x | ((z | ((y & 15) << 4)) << 4);
        const auto value = quint8(array[offset / 2]);
        return offset % 2 == 0 ? value & 0x0f : value >> 4;
    }
    static void setNibble(QByteArray &array, int x, int y, int z, int value) {
        const int offset = x | ((z | ((y & 15) << 4)) << 4);
        auto current = quint8(array[offset / 2]);
        current = offset % 2 == 0 ? quint8((current & 0xf0) | (value & 0x0f)) : quint8((current & 0x0f) | ((value & 0x0f) << 4));
        array[offset / 2] = char(current);
    }

    // MC115AnvilChunk.migrate2DBiomesTo3D: the most prevalent biome of each 4x4 column, lowest id on ties.
    void migrateFlatBiomes() {
        std::vector<int> result(1024);
        for (int x = 0; x < 4; ++x) {
            for (int z = 0; z < 4; ++z) {
                std::array<int, 256> buckets{};
                for (int dx = 0; dx < 4; ++dx) {
                    for (int dz = 0; dz < 4; ++dz) { ++buckets[std::size_t(biomes_[std::size_t((x << 2) + dx + ((z << 2) + dz) * 16)] & 0xff)]; }
                }
                int best = 0, count = 0;
                for (int i = 0; i < 256; ++i) {
                    if (buckets[std::size_t(i)] > count) {
                        best = i;
                        count = buckets[std::size_t(i)];
                    }
                }
                for (int y = 0; y < 64; ++y) { result[std::size_t((y << 4) | (z << 2) | x)] = best; }
            }
        }
        biomes_ = std::move(result);
    }

    void readSection(const Tag &tag, MergeMaterials &materials) {
        // Sections without block states are dropped, like MC115AnvilChunk's IncompleteSectionException.
        if (!tag.fields.contains("BlockStates") || !tag.fields.contains("Palette")) { return; }
        Section118 section;
        section.fresh = fresh_;
        section.tag = tag;
        section.level = int(tag.get("Y").number);
        section.straddle = fresh_ || dataVersion_ <= DataVersion115;
        std::vector<Block> palette;
        for (const auto &entry : tag.get("Palette").children) {
            TerrainMaterial material{.id = entry.get("Name").text};
            if (entry.fields.contains("Properties")) {
                const auto &properties = entry.get("Properties");
                for (const auto &name : JavaKeys::reread(fileOrder(properties)).keys) {
                    if (properties.get(name).type != Type::String) { continue; }
                    material.properties.insert(name, properties.get(name).text);
                    material.propertyOrder.push_back(name);
                }
            }
            const bool plainAir = material.id == u"minecraft:air" && !entry.fields.contains("Properties");
            palette.push_back(plainAir ? Block::Air : materials.block(resolveMaterial(std::move(material))));
        }
        const auto &words = tag.get("BlockStates").longs;
        section.single.reset();
        section.blocks.resize(SectionVolume);
        for (int i = 0; i < SectionVolume; ++i) {
            const int index = oldPaletteIndex(words, int(palette.size()), i, !section.straddle);
            require(index >= 0 && index < int(palette.size()), "Minecraft chunk palette index is out of range.");
            section.blocks[std::size_t(i)] = palette[std::size_t(index)];
        }
        if (tag.fields.contains("SkyLight")) { section.sky = tag.get("SkyLight").bytes; }
        if (tag.fields.contains("BlockLight")) { section.light = tag.get("BlockLight").bytes; }
        if (section.level < 0 || section.level >= int(sections_.size())) { return; }
        if (!section.sky.isEmpty() && section.level > highestSky_) { highestSky_ = section.level; }
        sections_[std::size_t(section.level)] = std::move(section);
    }

    static TerrainMaterial resolveMaterial(TerrainMaterial material) {
        material.properties.remove("");
        auto order = material.propertyOrder;
        auto resolved = resolveTerrainMaterial(material.id, material.properties);
        resolved.propertyOrder = std::move(order);
        return resolved;
    }

    // MC115AnvilChunk.Section.toNBT: PackedArrayCube.pack(AIR) with four-bit minimum indices.
    Tag writeSection(Section118 &section, MergeMaterials &materials) {
        auto keys = section.fresh ? JavaKeys{} : JavaKeys::reread(fileOrder(section.tag));
        auto &tag = section.tag;
        const auto set = [&](const QString &name, Tag value) {
            tag.fields[name] = std::move(value);
            keys.put(name);
        };
        set("Y", byte(qint8(section.level)));
        auto &catalog = materials.catalog();
        std::array<Block, SectionVolume> values;
        if (section.single) { values.fill(*section.single); }
        else { std::copy(section.blocks.cbegin(), section.blocks.cend(), values.begin()); }
        const auto states = palette<Block, int(Block::Count)>(values, 4, Type::Compound, true,
            [&](Block block) { return catalog.state(block, true); }, section.straddle);
        set("Palette", states.get("palette"));
        set("BlockStates", states.get("data"));
        if (!section.sky.isEmpty()) { set("SkyLight", byteArray(section.sky)); }
        if (!section.light.isEmpty()) { set("BlockLight", byteArray(section.light)); }
        tag.keyOrder = keys.keys;
        return tag;
    }

    bool fresh_;
    int maxHeight_;
    std::vector<std::optional<Section118>> sections_;
    int highestSky_ = std::numeric_limits<int>::min();
    Tag level_;
    JavaKeys levelKeys_;
    std::vector<int> biomes_;
    Tag::List entities_, blockEntities_, liquidTicks_;
    int x_ = 0, z_ = 0, dataVersion_ = DataVersion115;
    qint64 lastUpdate_ = 0, inhabited_ = 0;
    QString status_;
    bool lightOn_ = false;
};

// A legacy block as MC12AnvilChunk holds it: flowing water and lava (ids 8 and 10) stay apart from the still blocks they
// share a name and properties with.
Block legacyMergeBlock(MergeMaterials &materials, int type, int data) {
    if ((type == 8 || type == 10) && data == 0) { return materials.catalog().addFlowing(type == 8); }
    return materials.block(legacyTerrainMaterial(type, data));
}

// MC12AnvilChunk (Minecraft 1.2 to 1.12): numeric block ids, data values and light per section under "Level", flat
// biomes and a height map. Like WorldPainter, the written chunk has no DataVersion.
class Chunk112 final : public MergeChunk {
public:
    struct Section {
        int level = 0;
        bool fresh = true;
        Tag tag = compound({});
        QByteArray blocks, add, data, sky, light;
        bool hadAdd = false;
        bool isEmpty() const {
            const auto all = [](const QByteArray &array, char value) {
                return std::all_of(array.cbegin(), array.cend(), [&](char entry) { return entry == value; });
            };
            return all(blocks, 0) && (add.isEmpty() || all(add, 0)) && all(sky, char(0xff)) && all(light, 0) && all(data, 0);
        }
    };

    Chunk112(const Tag &root, int maxHeight, MergeMaterials &materials, bool fresh)
        : materials_(materials), fresh_(fresh), maxHeight_(maxHeight), sections_(std::size_t(maxHeight >> 4)) {
        level_ = root.get("Level");
        levelKeys_ = fresh ? JavaKeys{} : JavaKeys::reread(fileOrder(level_));
        if (level_.fields.contains("Sections")) {
            for (const auto &tag : level_.get("Sections").children) {
                Section section;
                section.fresh = fresh;
                section.tag = tag;
                section.level = int(tag.get("Y").number);
                section.blocks = tag.get("Blocks").bytes;
                if (tag.fields.contains("Add")) {
                    section.add = tag.get("Add").bytes;
                    section.hadAdd = true;
                }
                section.data = tag.get("Data").bytes;
                section.sky = tag.get("SkyLight").bytes;
                section.light = tag.get("BlockLight").bytes;
                require(section.blocks.size() == 4096 && section.data.size() == 2048 && section.sky.size() == 2048 &&
                        section.light.size() == 2048 && (section.add.isEmpty() || section.add.size() == 2048),
                        "A Minecraft 1.12 chunk section has invalid arrays.");
                if (section.level >= 0 && section.level < int(sections_.size())) { sections_[std::size_t(section.level)] = std::move(section); }
            }
        }
        if (level_.fields.contains("Biomes")) {
            hasBiomes_ = true;
            biomes_ = level_.get("Biomes").bytes;
        }
        if (level_.fields.contains("HeightMap")) { heightMap_ = level_.get("HeightMap").ints; }
        else { heightMap_ = QVector<qint32>(256, 0); }
        if (level_.fields.contains("Entities")) {
            for (const auto &entity : level_.get("Entities").children) { entities_.push_back(fresh ? entity : rereadTag(entity)); }
        }
        if (level_.fields.contains("TileEntities")) {
            for (const auto &entity : level_.get("TileEntities").children) { blockEntities_.push_back(fresh ? entity : rereadTag(entity)); }
        }
        lastUpdate_ = level_.get("LastUpdate").number;
        x_ = int(level_.get("xPos").number);
        z_ = int(level_.get("zPos").number);
        terrainPopulated_ = level_.fields.contains("TerrainPopulated") && level_.get("TerrainPopulated").number != 0;
        lightPopulated_ = level_.fields.contains("LightPopulated") && level_.get("LightPopulated").number != 0;
        inhabited_ = level_.get("InhabitedTime").number;
    }

    int x() const override { return x_; }
    int z() const override { return z_; }
    bool holds(int y) const override { return y >= 0 && y < maxHeight_; }
    int minHeight() const override { return 0; }
    int maxHeight() const override { return maxHeight_; }
    bool fresh() const override { return fresh_; }
    Tag::List &blockEntities() override { return blockEntities_; }
    Tag::List &entities() override { return entities_; }

    Block block(int x, int y, int z) const override {
        if (y < 0 || y >= maxHeight_) { return Block::Air; }
        const auto &section = sections_[std::size_t(y >> 4)];
        if (!section) { return Block::Air; }
        const int offset = blockOffset(x, y, z);
        int type = quint8(section->blocks[offset]);
        if (!section->add.isEmpty()) { type |= nibble(section->add, offset) << 8; }
        if (type == 0) { return Block::Air; }
        return legacyBlock(type, nibble(section->data, offset));
    }
    void setBlock(int x, int y, int z, Block block) override {
        if (y < 0 || y >= maxHeight_) { return; }
        auto &section = sectionFor(y, block == Block::Air);
        if (!section) { return; }
        const auto legacy = block == Block::Air ? LegacyBlock{0} : numericBlock(block, false, materials_.catalog());
        const int offset = blockOffset(x, y, z);
        section->blocks[offset] = char(legacy.id & 0xff);
        if (legacy.id > 255) {
            if (section->add.isEmpty()) { section->add = QByteArray(2048, '\0'); }
            setNibble(section->add, offset, legacy.id >> 8);
        } else if (!section->add.isEmpty()) {
            setNibble(section->add, offset, 0);
        }
        setNibble(section->data, offset, legacy.data);
    }
    int skyLight(int x, int y, int z) const override {
        if (y < 0 || y >= maxHeight_) { return 15; }
        const auto &section = sections_[std::size_t(y >> 4)];
        return section ? nibble(section->sky, blockOffset(x, y, z)) : 15;
    }
    void setSkyLight(int x, int y, int z, int value) override {
        if (y < 0 || y >= maxHeight_) { return; }
        auto &section = sectionFor(y, value == 15);
        if (section) { setNibble(section->sky, blockOffset(x, y, z), value); }
    }
    int blockLight(int x, int y, int z) const override {
        if (y < 0 || y >= maxHeight_) { return 0; }
        const auto &section = sections_[std::size_t(y >> 4)];
        return section ? nibble(section->light, blockOffset(x, y, z)) : 0;
    }
    void setBlockLight(int x, int y, int z, int value) override {
        if (y < 0 || y >= maxHeight_) { return; }
        auto &section = sectionFor(y, value == 0);
        if (section) { setNibble(section->light, blockOffset(x, y, z), value); }
    }
    // Like MC12AnvilChunk, these look at the low eight bits of the block ids only.
    int highestNonAir(int x, int z) const override {
        for (int index = int(sections_.size()) - 1; index >= 0; --index) {
            const auto &section = sections_[std::size_t(index)];
            if (!section) { continue; }
            for (int y = 15; y >= 0; --y) {
                if (section->blocks[blockOffset(x, y, z)] != 0) { return (index << 4) | y; }
            }
        }
        return std::numeric_limits<int>::min();
    }
    int highestNonAir() const override {
        for (int index = int(sections_.size()) - 1; index >= 0; --index) {
            const auto &section = sections_[std::size_t(index)];
            if (!section) { continue; }
            for (int i = 4095; i >= 0; --i) {
                if (section->blocks[i] != 0) { return (index << 4) | (i >> 8); }
            }
        }
        return std::numeric_limits<int>::min();
    }
    void addFluidTick(int, int, int, const MergeMaterial &, JavaRandom &) override {}

    Biomes biomeSupport() const override { return Biomes::Flat; }
    bool numberedBlocks() const override { return true; }
    bool biomesAvailable() const override { return hasBiomes_; }
    int flatBiome(int x, int z) const override { return quint8(biomes_[x + z * 16]); }
    void setFlatBiome(int x, int z, int biome) override {
        if (!hasBiomes_) {
            biomes_ = QByteArray(256, '\0');
            hasBiomes_ = true;
        }
        biomes_[x + z * 16] = char(biome);
    }
    void setTerrainPopulated(bool populated) override { terrainPopulated_ = populated; }
    int height(int x, int z) const override { return heightMap_[x + z * 16]; }
    void setHeight(int x, int z, int height) override { heightMap_[x + z * 16] = height; }

    // MC12AnvilChunk.toNBT.
    std::pair<Tag, std::optional<Tag>> write(MergeMaterials &) override {
        Tag::List sections;
        for (auto &section : sections_) {
            if (section && !section->isEmpty()) { sections.push_back(writeSection(*section)); }
        }
        const auto set = [&](const QString &name, Tag value) {
            level_.fields[name] = std::move(value);
            levelKeys_.put(name);
        };
        set("Sections", list(Type::Compound, std::move(sections)));
        if (hasBiomes_) { set("Biomes", byteArray(biomes_)); }
        set("HeightMap", intArray(heightMap_));
        set("Entities", list(Type::Compound, entities_));
        set("TileEntities", list(Type::Compound, blockEntities_));
        set("LastUpdate", longInt(lastUpdate_));
        set("xPos", integer(x_));
        set("zPos", integer(z_));
        set("TerrainPopulated", byte(terrainPopulated_ ? 1 : 0));
        set("LightPopulated", byte(lightPopulated_ ? 1 : 0));
        set("InhabitedTime", longInt(inhabited_));
        level_.keyOrder = levelKeys_.keys;
        return {compound({{"Level", level_}}), std::nullopt};
    }

private:
    static int blockOffset(int x, int y, int z) { return x | ((z | ((y & 15) << 4)) << 4); }
    static int nibble(const QByteArray &array, int offset) {
        const auto value = quint8(array[offset / 2]);
        return offset % 2 == 0 ? value & 0x0f : value >> 4;
    }
    static void setNibble(QByteArray &array, int offset, int value) {
        auto current = quint8(array[offset / 2]);
        current = offset % 2 == 0 ? quint8((current & 0xf0) | (value & 0x0f)) : quint8((current & 0x0f) | ((value & 0x0f) << 4));
        array[offset / 2] = char(current);
    }
    // A missing section is created for any value but the implied one, like MC12AnvilChunk's setters.
    std::optional<Section> &sectionFor(int y, bool implied) {
        auto &section = sections_[std::size_t(y >> 4)];
        if (!section && !implied) {
            section.emplace();
            section->level = y >> 4;
            section->blocks = QByteArray(4096, '\0');
            section->data = QByteArray(2048, '\0');
            section->sky = QByteArray(2048, char(0xff));
            section->light = QByteArray(2048, '\0');
        }
        return section;
    }
    Block legacyBlock(int type, int data) const {
        const int key = (type << 4) | data;
        if (const auto found = legacyBlocks_.find(key); found != legacyBlocks_.end()) { return found->second; }
        const auto block = legacyMergeBlock(materials_, type, data);
        legacyBlocks_.emplace(key, block);
        return block;
    }

    // MC12AnvilChunk.Section.toNBT: "Add" is written when any block id needs it.
    Tag writeSection(Section &section) {
        auto keys = section.fresh ? JavaKeys{} : JavaKeys::reread(fileOrder(section.tag));
        auto &tag = section.tag;
        const auto set = [&](const QString &name, Tag value) {
            tag.fields[name] = std::move(value);
            keys.put(name);
        };
        set("Y", byte(qint8(section.level)));
        set("Blocks", byteArray(section.blocks));
        if (!section.add.isEmpty() && std::any_of(section.add.cbegin(), section.add.cend(), [](char value) { return value != 0; })) {
            set("Add", byteArray(section.add));
        } else if (section.hadAdd) {
            tag.fields["Add"] = byteArray(section.add);
        }
        set("Data", byteArray(section.data));
        set("SkyLight", byteArray(section.sky));
        set("BlockLight", byteArray(section.light));
        tag.keyOrder = keys.keys;
        return tag;
    }

    MergeMaterials &materials_;
    bool fresh_;
    int maxHeight_;
    std::vector<std::optional<Section>> sections_;
    mutable std::unordered_map<int, Block> legacyBlocks_;
    Tag level_;
    JavaKeys levelKeys_;
    bool hasBiomes_ = false;
    QByteArray biomes_;
    QVector<qint32> heightMap_;
    Tag::List entities_, blockEntities_;
    int x_ = 0, z_ = 0;
    qint64 lastUpdate_ = 0, inhabited_ = 0;
    bool terrainPopulated_ = false, lightPopulated_ = false;
};

// MCRegionChunk (Minecraft Beta 1.3 to 1.1): one block, data and light array for the whole 128 block high chunk, a byte
// height map and no biomes.
class ChunkMcRegion final : public MergeChunk {
public:
    ChunkMcRegion(const Tag &root, int maxHeight, MergeMaterials &materials, bool fresh, qint64 now)
        : materials_(materials), fresh_(fresh), maxHeight_(maxHeight), now_(now) {
        level_ = root.get("Level");
        levelKeys_ = fresh ? JavaKeys{} : JavaKeys::reread(fileOrder(level_));
        blocks_ = level_.get("Blocks").bytes;
        data_ = level_.get("Data").bytes;
        sky_ = level_.get("SkyLight").bytes;
        light_ = level_.get("BlockLight").bytes;
        heightMap_ = level_.get("HeightMap").bytes;
        require(blocks_.size() == 256 * maxHeight && data_.size() == 128 * maxHeight && sky_.size() == 128 * maxHeight &&
                light_.size() == 128 * maxHeight && heightMap_.size() == 256, "A Minecraft Beta chunk has invalid arrays.");
        if (level_.fields.contains("Entities")) {
            for (const auto &entity : level_.get("Entities").children) { entities_.push_back(fresh ? entity : rereadTag(entity)); }
        }
        if (level_.fields.contains("TileEntities")) {
            for (const auto &entity : level_.get("TileEntities").children) { blockEntities_.push_back(fresh ? entity : rereadTag(entity)); }
        }
        x_ = int(level_.get("xPos").number);
        z_ = int(level_.get("zPos").number);
        terrainPopulated_ = level_.fields.contains("TerrainPopulated") && level_.get("TerrainPopulated").number != 0;
    }

    int x() const override { return x_; }
    int z() const override { return z_; }
    bool holds(int y) const override { return y >= 0 && y < maxHeight_; }
    int minHeight() const override { return 0; }
    int maxHeight() const override { return maxHeight_; }
    bool fresh() const override { return fresh_; }
    Tag::List &blockEntities() override { return blockEntities_; }
    Tag::List &entities() override { return entities_; }

    Block block(int x, int y, int z) const override {
        if (y < 0 || y >= maxHeight_) { return Block::Air; }
        const int offset = blockOffset(x, y, z);
        const int type = quint8(blocks_[offset]);
        if (type == 0) { return Block::Air; }
        const int data = nibble(data_, offset);
        const int key = (type << 4) | data;
        if (const auto found = legacyBlocks_.find(key); found != legacyBlocks_.end()) { return found->second; }
        const auto block = legacyMergeBlock(materials_, type, data);
        legacyBlocks_.emplace(key, block);
        return block;
    }
    void setBlock(int x, int y, int z, Block block) override {
        if (y < 0 || y >= maxHeight_) { return; }
        const auto legacy = block == Block::Air ? LegacyBlock{0} : numericBlock(block, true, materials_.catalog());
        const int offset = blockOffset(x, y, z);
        blocks_[offset] = char(legacy.id);
        setNibble(data_, offset, legacy.data);
    }
    int skyLight(int x, int y, int z) const override { return y < 0 || y >= maxHeight_ ? 15 : nibble(sky_, blockOffset(x, y, z)); }
    void setSkyLight(int x, int y, int z, int value) override { if (y >= 0 && y < maxHeight_) { setNibble(sky_, blockOffset(x, y, z), value); } }
    int blockLight(int x, int y, int z) const override { return y < 0 || y >= maxHeight_ ? 0 : nibble(light_, blockOffset(x, y, z)); }
    void setBlockLight(int x, int y, int z, int value) override { if (y >= 0 && y < maxHeight_) { setNibble(light_, blockOffset(x, y, z), value); } }
    int highestNonAir(int x, int z) const override {
        const int base = blockOffset(x, 0, z);
        for (int i = blockOffset(x, maxHeight_ - 1, z); i >= base; --i) {
            if (blocks_[i] != 0) { return i - base; }
        }
        return std::numeric_limits<int>::min();
    }
    int highestNonAir() const override {
        for (int y = maxHeight_ - 1; y >= 0; --y) {
            for (int i = 0; i < blocks_.size(); i += maxHeight_) {
                if (blocks_[i | y] != 0) { return y; }
            }
        }
        return std::numeric_limits<int>::min();
    }
    void addFluidTick(int, int, int, const MergeMaterial &, JavaRandom &) override {}
    Biomes biomeSupport() const override { return Biomes::None; }
    bool numberedBlocks() const override { return true; }
    bool biomesAvailable() const override { return false; }
    void setTerrainPopulated(bool populated) override { terrainPopulated_ = populated; }
    int height(int x, int z) const override { return quint8(heightMap_[x + z * 16]); }
    void setHeight(int x, int z, int height) override { heightMap_[x + z * 16] = char(std::min(height, 255)); }

    // MCRegionChunk.toNBT, which stamps LastUpdate with the current time (the merge's clock here).
    std::pair<Tag, std::optional<Tag>> write(MergeMaterials &) override {
        const auto set = [&](const QString &name, Tag value) {
            level_.fields[name] = std::move(value);
            levelKeys_.put(name);
        };
        set("Blocks", byteArray(blocks_));
        set("Data", byteArray(data_));
        set("SkyLight", byteArray(sky_));
        set("BlockLight", byteArray(light_));
        set("HeightMap", byteArray(heightMap_));
        set("Entities", list(Type::Compound, entities_));
        set("TileEntities", list(Type::Compound, blockEntities_));
        set("LastUpdate", longInt(now_));
        set("xPos", integer(x_));
        set("zPos", integer(z_));
        set("TerrainPopulated", byte(terrainPopulated_ ? 1 : 0));
        level_.keyOrder = levelKeys_.keys;
        return {compound({{"Level", level_}}), std::nullopt};
    }

private:
    int blockOffset(int x, int y, int z) const { return y + (z + x * 16) * maxHeight_; }
    static int nibble(const QByteArray &array, int offset) {
        const auto value = quint8(array[offset / 2]);
        return offset % 2 == 0 ? value & 0x0f : value >> 4;
    }
    static void setNibble(QByteArray &array, int offset, int value) {
        auto current = quint8(array[offset / 2]);
        current = offset % 2 == 0 ? quint8((current & 0xf0) | (value & 0x0f)) : quint8((current & 0x0f) | ((value & 0x0f) << 4));
        array[offset / 2] = char(current);
    }

    MergeMaterials &materials_;
    bool fresh_;
    int maxHeight_;
    qint64 now_;
    mutable std::unordered_map<int, Block> legacyBlocks_;
    Tag level_;
    JavaKeys levelKeys_;
    QByteArray blocks_, data_, sky_, light_, heightMap_;
    Tag::List entities_, blockEntities_;
    int x_ = 0, z_ = 0;
    bool terrainPopulated_ = false;
};

// The chunk class JavaWorldMerger's platform uses for the existing map (AnvilPlatformProvider.createChunk).
// MCNamedBlocksChunk.normalise, run before a chunk is written: block entities whose block is not one of their tile
// entity's blocks are removed, and so are further block entities at an occupied position. Unknown ids are kept.
// MCNumberedBlocksChunk.LEGACY_TILE_ENTITY_MAP: the block IDs each tile entity id (in either naming) belongs to.
const QHash<QString, std::vector<int>> &legacyTileEntityBlocks() {
    static const QHash<QString, std::vector<int>> map{
        {"Airportal", {119}}, {"Banner", {176, 177}}, {"Beacon", {138}}, {"Cauldron", {117}}, {"Chest", {54, 146}},
        {"Comparator", {149, 150}}, {"Control", {137, 210, 211}}, {"DLDetector", {151, 178}}, {"Dropper", {158}},
        {"EnchantTable", {116}}, {"EnderChest", {130}}, {"FlowerPot", {140}}, {"Furnace", {61, 62}}, {"Hopper", {154}},
        {"MobSpawner", {52}}, {"Music", {25}}, {"Piston", {34}}, {"RecordPlayer", {84}}, {"Sign", {63, 68}}, {"Skull", {144}},
        {"Structure", {255}}, {"Trap", {23}},
        {"minecraft:banner", {176, 177}}, {"minecraft:beacon", {138}}, {"minecraft:brewing_stand", {117}},
        {"minecraft:chest", {54, 146}}, {"minecraft:command_block", {137, 210, 211}}, {"minecraft:comparator", {149, 150}},
        {"minecraft:daylight_detector", {151, 178}}, {"minecraft:dispenser", {23}}, {"minecraft:dropper", {158}},
        {"minecraft:enchanting_table", {116}}, {"minecraft:end_portal", {119}}, {"minecraft:ender_chest", {130}},
        {"minecraft:flower_pot", {140}}, {"minecraft:furnace", {61, 62}}, {"minecraft:hopper", {154}},
        {"minecraft:jukebox", {84}}, {"minecraft:mob_spawner", {52}}, {"minecraft:noteblock", {25}}, {"minecraft:piston", {34}},
        {"minecraft:shulker_box", {219, 220, 221, 222, 223, 224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234}},
        {"minecraft:sign", {63, 68}}, {"minecraft:skull", {144}}, {"minecraft:structure_block", {255}},
        {"shulker_box", {219, 220, 221, 222, 223, 224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234}}};
    return map;
}

void normaliseBlockEntities(MergeChunk &chunk, MergeMaterials &materials) {
    auto &entities = chunk.blockEntities();
    const auto &known = tileEntityBlocks();
    const bool numbered = chunk.numberedBlocks();
    Tag::List kept;
    for (auto &entity : entities) {
        const auto *id = entity.fields.contains("id") ? &entity.get("id") : nullptr;
        if (!id || !entity.fields.contains("x") || !entity.fields.contains("y") || !entity.fields.contains("z")) { kept.push_back(std::move(entity)); continue; }
        if (numbered) {
            // MCNumberedBlocksChunk.normalise compares the raw block ID with the ids the tile entity id belongs to.
            const auto ids = legacyTileEntityBlocks().constFind(id->text);
            if (ids != legacyTileEntityBlocks().cend()) {
                const int x = int(entity.get("x").number), y = int(entity.get("y").number), z = int(entity.get("z").number);
                const bool inside = y >= chunk.minHeight() && y < chunk.maxHeight();
                const auto block = inside ? chunk.block(wrap(x, ChunkSize), y, wrap(z, ChunkSize)) : Block::Air;
                const int type = block == Block::Air ? 0 : materials.describe(block).block.material.blockType;
                if (std::find(ids->cbegin(), ids->cend(), type) == ids->cend()) { continue; }
            }
            kept.push_back(std::move(entity));
            continue;
        }
        auto name = id->text;
        if (!name.contains(':')) { name = QStringLiteral("minecraft:") + name; }
        const auto blocks = known.constFind(name);
        if (blocks != known.cend()) {
            const int x = int(entity.get("x").number), y = int(entity.get("y").number), z = int(entity.get("z").number);
            const bool inside = y >= chunk.minHeight() && y < chunk.maxHeight();
            const auto block = inside ? chunk.block(wrap(x, ChunkSize), y, wrap(z, ChunkSize)) : Block::Air;
            const auto &material = materials.describe(block).block.material;
            if (!blocks->contains(block == Block::Air ? QStringLiteral("minecraft:air") : material.id)) { continue; }
        }
        kept.push_back(std::move(entity));
    }
    std::set<std::tuple<qint64, qint64, qint64>> occupied;
    entities.clear();
    for (auto &entity : kept) {
        if (entity.fields.contains("x") && entity.fields.contains("y") && entity.fields.contains("z") &&
            !occupied.insert({entity.get("x").number, entity.get("z").number, entity.get("y").number}).second) { continue; }
        entities.push_back(std::move(entity));
    }
}

enum class MergeFormat { Anvil118, Anvil115, Anvil112, McRegion };

std::unique_ptr<MergeChunk> makeMergeChunk(MergeFormat format, const Tag &tag, const Tag *entities, int minHeight, int maxHeight,
                                           MergeMaterials &materials, bool fresh, qint64 now = 0) {
    switch (format) {
        case MergeFormat::Anvil118: return std::make_unique<Chunk118>(tag, entities, minHeight, maxHeight, materials, fresh);
        case MergeFormat::Anvil115: return std::make_unique<Chunk115>(tag, maxHeight, materials, fresh);
        case MergeFormat::Anvil112: return std::make_unique<Chunk112>(tag, maxHeight, materials, fresh);
        case MergeFormat::McRegion: return std::make_unique<ChunkMcRegion>(tag, maxHeight, materials, fresh, now);
        default: throw std::runtime_error("This Minecraft chunk format cannot be merged yet.");
    }
}

// A WorldRegion during a merge: the region's chunks (merged or new) and the new chunks of the ring around it.
class MergeRegion : public ObjectWorld {
public:
    MergeRegion(MergeMaterials &materials, int minHeight, int maxHeight) : materials_(materials), minHeight_(minHeight), maxHeight_(maxHeight) {}
    std::map<std::pair<int, int>, MergeChunk *> chunks;

    MergeChunk *chunkAt(int x, int y) {
        const auto found = chunks.find({floorDiv(x, ChunkSize), floorDiv(y, ChunkSize)});
        return found == chunks.end() ? nullptr : found->second;
    }
    Block blockOf(int x, int y, int z) {
        if (z < minHeight_ || z >= maxHeight_) { return Block::Air; }
        auto *chunk = chunkAt(x, y);
        return chunk ? chunk->block(wrap(x, ChunkSize), z, wrap(y, ChunkSize)) : Block::Air;
    }
    const MergeMaterial &materialAt(int x, int y, int z) { return materials_.describe(blockOf(x, y, z)); }
    void setBlockOf(int x, int y, int z, Block block) {
        if (z < minHeight_ || z >= maxHeight_) { return; }
        if (auto *chunk = chunkAt(x, y)) { chunk->setBlock(wrap(x, ChunkSize), z, wrap(y, ChunkSize), block); }
    }

    const ObjectBlock &blockAt(int x, int y, int z) override { return materialAt(x, y, z).block; }
    void setBlock(int x, int y, int z, const TerrainMaterial &material) override { setBlockOf(x, y, z, materials_.block(material)); }
    int highestNonAirBlock(int x, int y) override {
        auto *chunk = chunkAt(x, y);
        return chunk ? chunk->highestNonAir(wrap(x, ChunkSize), wrap(y, ChunkSize)) : std::numeric_limits<int>::min();
    }
    int minHeight() const override { return minHeight_; }
    int maxHeight() const override { return maxHeight_; }
    bool nameBased() const override { return true; }

private:
    MergeMaterials &materials_;
    int minHeight_, maxHeight_;
};

// Chunk access for BlockPropertiesCalculator over a merged region (MC118AnvilChunk in a WorldRegion).
struct MergeChunkAccess {
    using Chunk = MergeChunk;
    MergeRegion *region;
    Chunk *loadChunk(int x, int z) {
        const auto found = region->chunks.find({x, z});
        return found == region->chunks.end() ? nullptr : found->second;
    }
    Chunk *editChunk(int x, int z) { return loadChunk(x, z); }
    static int chunkX(const Chunk &chunk) { return chunk.x(); }
    static int chunkZ(const Chunk &chunk) { return chunk.z(); }
    static bool holds(const Chunk &chunk, int y) { return chunk.holds(y); }
    static Block get(Chunk &chunk, int x, int y, int z) { return chunk.block(x & 15, y, z & 15); }
    static void set(Chunk &chunk, int x, int y, int z, Block block) { chunk.setBlock(x & 15, y, z & 15, block); }
    template <typename IsAir> static int highestNonAir(const Chunk &chunk, IsAir) { return chunk.highestNonAir(); }
    static quint8 sky(const Chunk &chunk, int x, int y, int z) { return quint8(chunk.skyLight(x & 15, y, z & 15)); }
    static quint8 block(const Chunk &chunk, int x, int y, int z) { return quint8(chunk.blockLight(x & 15, y, z & 15)); }
    static void setSky(Chunk &chunk, int x, int y, int z, quint8 value) { chunk.setSkyLight(x & 15, y, z & 15, value); }
    static void setBlock(Chunk &chunk, int x, int y, int z, quint8 value) { chunk.setBlockLight(x & 15, y, z & 15, value); }
    static int height(const Chunk &chunk, int x, int z) { return chunk.height(x, z); }
    static void setHeight(Chunk &chunk, int x, int z, int value) { chunk.setHeight(x, z, value); }
};

// Java1_15PostProcessor with WorldPainter's default Java export settings (blocks left floating, fluids dropped and
// flowing).
void javaPostProcess(MergeRegion &world, MergeMaterials &materials, QRect area, bool persistentLeaves, JavaRandom &fluidRandom) {
    const int worldMinZ = world.minHeight(), worldMaxZ = world.maxHeight() - 1;
    const int minZ = worldMinZ, maxZ = worldMaxZ;
    const Block dirt = materials.named("minecraft:dirt"), netherrack = materials.named("minecraft:netherrack");
    const Block water = materials.named("minecraft:water", {{"level", "0"}});
    const Block fallingWater = materials.named("minecraft:water", {{"level", "8"}});
    const Block fallingLava = materials.named("minecraft:lava", {{"level", "8"}});
    const Block ice = materials.named("minecraft:ice"), packedIce = materials.named("minecraft:packed_ice");
    const Block sand = materials.named("minecraft:sand"), redSand = materials.named("minecraft:red_sand");
    const Block soulSand = materials.named("minecraft:soul_sand"), endStone = materials.named("minecraft:end_stone");
    const auto clear = [&](int x, int y, int z) {
        if (world.materialAt(x, y, z).block.containsWater) {
            world.setBlockOf(x, y, z, water);
            return water;
        }
        world.setBlockOf(x, y, z, Block::Air);
        return Block::Air;
    };
    const auto namedOneOf = [](const MergeMaterial &material, std::initializer_list<std::u16string_view> names) {
        return std::any_of(names.begin(), names.end(), [&](std::u16string_view name) { return material.block.named(name); });
    };
    const auto dropFluid = [&](int x, int y, int z) {
        const bool lava = world.materialAt(x, y, z).block.named(u"minecraft:lava");
        int floor = z - 1;
        for (; floor > worldMinZ; --floor) {
            const auto &material = world.materialAt(x, y, floor);
            const bool sameFluid = material.block.named(lava ? u"minecraft:lava" : u"minecraft:water");
            if (material.block.empty || (material.block.info.insubstantial && !sameFluid)) {
                world.setBlockOf(x, y, floor, lava ? fallingLava : fallingWater);
            } else {
                break;
            }
        }
        if (floor >= worldMinZ && floor < z - 1 &&
            namedOneOf(world.materialAt(x, y, floor), {u"minecraft:grass_block", u"minecraft:mycelium", u"minecraft:farmland"})) {
            world.setBlockOf(x, y, floor, dirt);
        }
    };
    static constexpr std::u16string_view soils[]{u"minecraft:grass_block", u"minecraft:dirt", u"minecraft:coarse_dirt", u"minecraft:podzol",
        u"minecraft:farmland", u"minecraft:rooted_dirt", u"minecraft:moss_block", u"minecraft:mud"};
    const auto onSoil = [&](const MergeMaterial &below) {
        return std::any_of(std::begin(soils), std::end(soils), [&](std::u16string_view name) { return below.block.named(name); });
    };
    for (int x = area.left(); x <= area.right(); ++x) {
        for (int y = area.top(); y <= area.bottom(); ++y) {
            Block belowBlock = minZ <= worldMinZ ? Block::Air : world.blockOf(x, y, minZ - 1);
            Block aboveBlock = minZ < worldMinZ ? Block::Air : world.blockOf(x, y, minZ);
            const int columnMaxZ = std::min(world.highestNonAirBlock(x, y), maxZ);
            for (int z = minZ; z <= columnMaxZ; ++z) {
                Block block = aboveBlock;
                aboveBlock = z < worldMaxZ ? world.blockOf(x, y, z + 1) : Block::Air;
                const auto *material = &materials.describe(block);
                const auto *below = &materials.describe(belowBlock);
                if (below->block.coveredToDirt && (material->block.containsWater || block == ice || material->block.opaque())) {
                    world.setBlockOf(x, y, z - 1, dirt);
                    belowBlock = dirt;
                } else if (below->block.nylium && material->block.opaque()) {
                    world.setBlockOf(x, y, z - 1, netherrack);
                    belowBlock = netherrack;
                } else if (persistentLeaves && material->block.info.leaf &&
                           material->block.material.properties.value("persistent") != u"true") {
                    block = materials.withProperty(block, "persistent", "true");
                    world.setBlockOf(x, y, z, block);
                }
                material = &materials.describe(block);
                below = &materials.describe(belowBlock);
                if (below->block.snowy) {
                    const bool snow = material->block.named(u"minecraft:snow") || material->block.named(u"minecraft:snow_block") ||
                                      material->block.named(u"minecraft:powder_snow");
                    if (snow != (below->block.snowy == 2)) {
                        belowBlock = materials.withProperty(belowBlock, "snowy", snow ? "true" : "false");
                        world.setBlockOf(x, y, z - 1, belowBlock);
                        below = &materials.describe(belowBlock);
                    }
                }
                if (material->block.named(u"minecraft:lava")) {
                    if (below->block.info.veryInsubstantial && !below->block.named(u"minecraft:lava")) { dropFluid(x, y, z); }
                } else if (material->block.named(u"minecraft:snow")) {
                    if (belowBlock == ice || below->block.named(u"minecraft:snow") || below->block.empty || belowBlock == packedIce) {
                        block = clear(x, y, z);
                    }
                } else if (material->block.named(u"minecraft:fire")) {
                    if (below->block.empty && materials.describe(aboveBlock).block.empty && world.materialAt(x - 1, y, z).block.empty &&
                        world.materialAt(x + 1, y, z).block.empty && world.materialAt(x, y - 1, z).block.empty &&
                        world.materialAt(x, y + 1, z).block.empty) {
                        block = clear(x, y, z);
                    }
                }
                material = &materials.describe(block);
                if (!below->block.modded()) {
                    const auto &name = material->block.material.id;
                    bool remove = false;
                    if (name == u"minecraft:dead_bush") {
                        remove = !namedOneOf(*below, {u"minecraft:grass_block", u"minecraft:sand", u"minecraft:red_sand", u"minecraft:dirt",
                                                      u"minecraft:terracotta", u"minecraft:podzol", u"minecraft:coarse_dirt",
                                                      u"minecraft:rooted_dirt", u"minecraft:moss_block", u"minecraft:mud"}) &&
                                 !below->block.material.id.endsWith(u"_terracotta");
                    } else if (namedOneOf(*material, {u"minecraft:grass", u"minecraft:short_grass", u"minecraft:fern", u"minecraft:dandelion",
                                                      u"minecraft:poppy", u"minecraft:blue_orchid", u"minecraft:allium", u"minecraft:azure_bluet",
                                                      u"minecraft:red_tulip", u"minecraft:orange_tulip", u"minecraft:white_tulip",
                                                      u"minecraft:pink_tulip", u"minecraft:oxeye_daisy", u"minecraft:cornflower",
                                                      u"minecraft:lily_of_the_valley", u"minecraft:wither_rose", u"minecraft:sweet_berry_bush"})) {
                        remove = !onSoil(*below);
                    } else if (namedOneOf(*material, {u"minecraft:red_mushroom", u"minecraft:brown_mushroom"})) {
                        remove = !namedOneOf(*below, {u"minecraft:grass_block", u"minecraft:dirt", u"minecraft:podzol", u"minecraft:coarse_dirt",
                                                      u"minecraft:mycelium", u"minecraft:stone", u"minecraft:granite", u"minecraft:diorite",
                                                      u"minecraft:andesite"});
                    } else if (name == u"minecraft:wheat") {
                        remove = !below->block.named(u"minecraft:farmland");
                    } else if (namedOneOf(*material, {u"minecraft:sunflower", u"minecraft:lilac", u"minecraft:tall_grass", u"minecraft:large_fern",
                                                      u"minecraft:rose_bush", u"minecraft:peony"})) {
                        remove = material->block.material.properties.value("half") == u"lower" && !onSoil(*below);
                    } else if (name == u"minecraft:cactus") {
                        remove = belowBlock != sand && belowBlock != redSand && !below->block.named(u"minecraft:cactus");
                    } else if (name == u"minecraft:sugar_cane") {
                        remove = !namedOneOf(*below, {u"minecraft:grass_block", u"minecraft:dirt", u"minecraft:podzol", u"minecraft:coarse_dirt",
                                                      u"minecraft:rooted_dirt", u"minecraft:moss_block", u"minecraft:mud", u"minecraft:sand",
                                                      u"minecraft:red_sand", u"minecraft:sugar_cane"});
                    } else if (name == u"minecraft:nether_wart") {
                        remove = belowBlock != soulSand;
                    } else if (namedOneOf(*material, {u"minecraft:chorus_flower", u"minecraft:chorus_plant"})) {
                        remove = belowBlock != endStone && !below->block.named(u"minecraft:chorus_plant");
                    } else if (namedOneOf(*material, {u"minecraft:kelp", u"minecraft:kelp_plant", u"minecraft:tall_seagrass"})) {
                        remove = !((below->block.solid() && below->block.opaque() && below->block.info.natural) ||
                                   namedOneOf(*below, {u"minecraft:kelp", u"minecraft:kelp_plant", u"minecraft:tall_seagrass"}));
                    } else if (name == u"minecraft:seagrass" || name == u"minecraft:sea_pickle" || name.endsWith(u"_coral") ||
                               name.endsWith(u"_coral_fan")) {
                        remove = !(below->block.solid() && below->block.opaque() && below->block.info.natural);
                    } else if (name == u"minecraft:lily_pad") {
                        remove = !below->block.containsWater;
                    }
                    if (remove) {
                        block = clear(x, y, z);
                        material = &materials.describe(block);
                    }
                }
                if (material->block.info.vegetation && material->block.material.properties.contains("half")) {
                    const auto half = material->block.material.properties.value("half");
                    if (half == u"upper") {
                        if (below->block.material.id != material->block.material.id || below->block.material.properties.value("half") != u"lower") {
                            block = clear(x, y, z);
                            material = &materials.describe(block);
                        }
                    } else {
                        const auto &above = materials.describe(aboveBlock).block.material;
                        const bool youngPitcher = material->block.named(u"minecraft:pitcher_crop") &&
                                                  material->block.material.properties.value("age", "0").toInt() < 3;
                        if ((above.id != material->block.material.id || above.properties.value("half") != u"upper") && !youngPitcher) {
                            block = clear(x, y, z);
                            material = &materials.describe(block);
                        }
                    }
                }
                if (material->block.containsWater && below->block.info.veryInsubstantial && !below->block.containsWater) { dropFluid(x, y, z); }
                belowBlock = block;
            }
        }
    }
    // Pass 2: water and lava that can flow are marked for an update.
    const auto anyWater = [&](const MergeMaterial &material) { return material.block.containsWater || material.block.named(u"minecraft:water"); };
    for (int x = area.left(); x <= area.right(); ++x) {
        for (int y = area.top(); y <= area.bottom(); ++y) {
            const MergeMaterial *below = &(minZ + 1 <= worldMinZ ? materials.describe(Block::Air) : world.materialAt(x, y, minZ));
            Block aboveBlock = world.blockOf(x, y, minZ + 1);
            const int columnMaxZ = std::min(world.highestNonAirBlock(x, y), maxZ);
            for (int z = minZ + 1; z <= columnMaxZ; ++z) {
                const auto &material = materials.describe(aboveBlock);
                aboveBlock = z < worldMaxZ ? world.blockOf(x, y, z + 1) : Block::Air;
                const auto contained = [&](bool lava) {
                    const auto fluid = [&](const MergeMaterial &value) { return lava ? value.block.named(u"minecraft:lava") : anyWater(value); };
                    if (fluid(*below)) { return true; }
                    if (!(lava ? false : below->block.containsWater) && !below->block.solid()) { return false; }
                    for (const QPoint side : {QPoint(0, -1), QPoint(1, 0), QPoint(0, 1), QPoint(-1, 0)}) {
                        const auto &neighbour = world.materialAt(x + side.x(), y + side.y(), z);
                        if (!fluid(neighbour) && !neighbour.block.solid()) { return false; }
                    }
                    return true;
                };
                if ((anyWater(material) && !contained(false)) || (material.block.named(u"minecraft:lava") && !contained(true))) {
                    if (auto *chunk = world.chunkAt(x, y)) { chunk->addFluidTick(wrap(x, ChunkSize), z, wrap(y, ChunkSize), material, fluidRandom); }
                }
                below = &material;
            }
        }
    }
}

// Java1_2PostProcessor with WorldPainter's default Java export settings (sand, gravel and concrete powder left floating,
// water and lava dropped and flowing, plants removed where they cannot stand). It works on block ids, like Java.
// Over a region (the whole height) or, for an object fixup (WPObjectFixup runs the platform's post processor over the
// object's box), between minZ and maxZ.
template <typename MergeWorld>
void javaPostProcess12(MergeWorld &world, MergeMaterials &materials, QRect area, bool persistentLeaves,
                       std::optional<std::pair<int, int>> heights = {}) {
    const int worldMinZ = world.minHeight(), worldMaxZ = world.maxHeight() - 1;
    const int minZ = heights ? heights->first : worldMinZ, maxZ = heights ? heights->second : worldMaxZ;
    auto &catalog = materials.catalog();
    std::unordered_map<int, LegacyBlock> numbers;
    const auto number = [&](Block block) -> LegacyBlock {
        if (block == Block::Air) { return {0}; }
        const int key = int(block);
        if (const auto found = numbers.find(key); found != numbers.end()) { return found->second; }
        const auto value = numericBlock(block, false, catalog);
        numbers.emplace(key, value);
        return value;
    };
    // Block.BLOCKS and BLOCK_TRANSPARENCY are by block id.
    std::unordered_map<int, TerrainMaterialInfo> idInfo;
    const auto info = [&](int id) -> const TerrainMaterialInfo & {
        auto found = idInfo.find(id);
        if (found == idInfo.end()) { found = idInfo.emplace(id, describeBlock(legacyTerrainMaterial(id, 0)).info).first; }
        return found->second;
    };
    const Block dirt = materials.named("minecraft:dirt");
    // Material.FALLING_WATER and FALLING_LAVA are the legacy materials 9:9 and 11:10.
    const Block fallingWater = legacyMergeBlock(materials, 9, 9);
    const Block fallingLava = legacyMergeBlock(materials, 11, 10);
    const auto at = [&](int x, int y, int z) { return world.blockOf(x, y, z); };
    const auto dropFluid = [&](int x, int y, int z) {
        const bool lava = world.materialAt(x, y, z).block.named(u"minecraft:lava");
        int floor = z - 1;
        for (; floor > worldMinZ; --floor) {
            const auto &material = world.materialAt(x, y, floor);
            const bool sameFluid = material.block.named(lava ? u"minecraft:lava" : u"minecraft:water");
            if (material.block.empty || (material.block.info.insubstantial && !sameFluid)) {
                world.setBlockOf(x, y, floor, lava ? fallingLava : fallingWater);
            } else {
                break;
            }
        }
        if (floor >= worldMinZ && floor < z - 1) {
            const auto &material = world.materialAt(x, y, floor);
            if (material.block.named(u"minecraft:grass_block") || material.block.named(u"minecraft:mycelium") || material.block.named(u"minecraft:farmland")) {
                world.setBlockOf(x, y, floor, dirt);
            }
        }
    };
    const auto remove = [&](int x, int y, int z, int &type, int &data) {
        world.setBlockOf(x, y, z, Block::Air);
        type = 0;
        data = 0;
    };
    for (int x = area.left(); x <= area.right(); ++x) {
        for (int y = area.top(); y <= area.bottom(); ++y) {
            LegacyBlock below = minZ <= 0 ? LegacyBlock{0} : number(at(x, y, minZ - 1));
            int typeBelow = below.id, dataBelow = below.data;
            LegacyBlock above = number(at(x, y, minZ));
            int typeAbove = above.id, dataAbove = above.data;
            const int columnMaxZ = std::min(world.highestNonAirBlock(x, y), maxZ);
            for (int z = minZ; z <= columnMaxZ; ++z) {
                int type = typeAbove, data = dataAbove;
                above = z < worldMaxZ ? number(at(x, y, z + 1)) : LegacyBlock{0};
                typeAbove = above.id;
                dataAbove = above.data;
                if ((typeBelow == 2 || typeBelow == 110 || typeBelow == 60) &&
                    (type == 8 || type == 9 || type == 79 || (type <= 255 && info(type).opacity == 15))) {
                    world.setBlockOf(x, y, z - 1, dirt);
                    typeBelow = 3;
                    dataBelow = 0;
                }
                switch (type) {
                    case 8: case 9:
                        if (typeBelow != 8 && typeBelow != 9 && info(typeBelow).veryInsubstantial) { dropFluid(x, y, z); }
                        break;
                    case 10: case 11:
                        if (typeBelow != 10 && typeBelow != 11 && info(typeBelow).veryInsubstantial) { dropFluid(x, y, z); }
                        break;
                    case 78:
                        if (typeBelow == 79 || typeBelow == 78 || typeBelow == 0 || typeBelow == 174) { remove(x, y, z, type, data); }
                        break;
                    case 51:
                        if (typeBelow == 0 && typeAbove == 0 && number(at(x - 1, y, z)).id == 0 && number(at(x + 1, y, z)).id == 0 &&
                            number(at(x, y - 1, z)).id == 0 && number(at(x, y + 1, z)).id == 0) { remove(x, y, z, type, data); }
                        break;
                    case 18: case 161:
                        if (persistentLeaves && (data & 4) == 0) {
                            world.setBlockOf(x, y, z, legacyMergeBlock(materials, type, data | 4));
                        }
                        break;
                    default: break;
                }
                // Plants that cannot stand on the block below (leavePlants is off by default).
                switch (type) {
                    case 32:
                        if (typeBelow != 12 && typeBelow != 3 && typeBelow != 159 && typeBelow != 172) { remove(x, y, z, type, data); }
                        break;
                    case 31: case 38: case 37:
                        if (typeBelow != 2 && typeBelow != 3) { remove(x, y, z, type, data); }
                        break;
                    case 40: case 39:
                        if (typeBelow != 2 && typeBelow != 3 && typeBelow != 110 && typeBelow != 1) { remove(x, y, z, type, data); }
                        break;
                    case 59:
                        if (typeBelow != 60) { remove(x, y, z, type, data); }
                        break;
                    case 175:
                        if ((data & 8) == 0 && typeBelow != 2 && typeBelow != 3) { remove(x, y, z, type, data); }
                        break;
                    case 81:
                        if (typeBelow != 12 && typeBelow != 81) { remove(x, y, z, type, data); }
                        break;
                    case 83:
                        if (typeBelow != 2 && typeBelow != 3 && typeBelow != 12 && typeBelow != 83) { remove(x, y, z, type, data); }
                        break;
                    case 115:
                        if (typeBelow != 88) { remove(x, y, z, type, data); }
                        break;
                    case 200: case 199:
                        if (typeBelow != 121 && typeBelow != 199) { remove(x, y, z, type, data); }
                        break;
                    case 111:
                        if (!materials.describe(materials.block(legacyTerrainMaterial(typeBelow, dataBelow))).block.containsWater) {
                            remove(x, y, z, type, data);
                        }
                        break;
                    default: break;
                }
                if (type == 175) {
                    if ((data & 8) == 8) {
                        if (typeBelow != 175) { remove(x, y, z, type, data); }
                    } else if (typeAbove == 175) {
                        if ((number(at(x, y, z + 1)).data & 8) == 0) { remove(x, y, z, type, data); }
                    } else {
                        remove(x, y, z, type, data);
                    }
                }
                typeBelow = type;
                dataBelow = data;
            }
        }
    }
    // The fluids pass: stationary water and lava that can flow become flowing.
    const auto anyWater = [&](const MergeMaterial &material) { return material.block.containsWater || material.block.named(u"minecraft:water"); };
    for (int x = area.left(); x <= area.right(); ++x) {
        for (int y = area.top(); y <= area.bottom(); ++y) {
            const int columnMaxZ = std::min(world.highestNonAirBlock(x, y), maxZ);
            for (int z = minZ + 1; z <= columnMaxZ; ++z) {
                const auto current = number(at(x, y, z));
                if (current.id != 9 && current.id != 11) { continue; }
                const bool water = current.id == 9;
                const auto &below = world.materialAt(x, y, z - 1);
                const auto matches = [&](const MergeMaterial &material) { return water ? anyWater(material) : material.block.named(u"minecraft:lava"); };
                bool contained;
                if (matches(below)) { contained = true; }
                else if ((water ? !below.block.containsWater : true) && !below.block.solid()) { contained = false; }
                else {
                    const auto side = [&](int sx, int sy) { const auto &other = world.materialAt(sx, sy, z); return matches(other) || other.block.solid(); };
                    contained = side(x, y - 1) && side(x + 1, y) && side(x, y + 1) && side(x - 1, y);
                }
                if (!contained) { world.setBlockOf(x, y, z, legacyMergeBlock(materials, water ? 8 : 10, current.data)); }
            }
        }
    }
}

// The block-level rules of JavaWorldMerger.
class ChunkMerger {
public:
    ChunkMerger(const MergeOptions &options, MergeMaterials &materials, const World &world, bool populateSupported = false,
                bool platform3DBiomes = true)
        : options_(options), materials_(materials), world_(world), populateSupported_(populateSupported), platform3DBiomes_(platform3DBiomes) {
        stone_ = materials.named("minecraft:stone");
        deepslateY_ = materials.named("minecraft:deepslate", {{"axis", "y"}});
        netherrack_ = materials.named("minecraft:netherrack");
        water_ = materials.named("minecraft:water", {{"level", "0"}});
        mud_ = materials.named("minecraft:mud");
        dirt_ = materials.named("minecraft:dirt");
        rootedDirt_ = materials.named("minecraft:rooted_dirt");
        infestedStone_ = materials.named("minecraft:infested_stone");
        ice_ = materials.named("minecraft:ice");
        sand_ = materials.named("minecraft:sand");
        gravel_ = materials.named("minecraft:gravel");
    }

    // JavaWorldMerger.processExistingChunk.
    void processExisting(MergeChunk &chunk) {
        const auto &o = options_;
        if (!(o.clearTrees || o.fillCaves || o.clearResources || o.clearVegetation || o.clearManMadeAboveGround || o.clearManMadeBelowGround)) { return; }
        const int minHeight = chunk.minHeight();
        for (int x = 0; x < 16; ++x) {
            for (int z = 0; z < 16; ++z) {
                bool aboveGround = true;
                for (int y = chunk.highestNonAir(x, z); y >= minHeight; --y) {
                    Block existing = chunk.block(x, y, z);
                    const auto *material = &materials_.describe(existing);
                    if (aboveGround) {
                        if ((o.clearTrees && material->block.info.treeRelated) || (o.clearVegetation && material->block.info.vegetation) ||
                            (o.clearManMadeAboveGround && !material->block.info.natural)) {
                            clearBlock(chunk, x, z, y, *material);
                        } else if (material->block.info.terrain) {
                            aboveGround = false;
                        }
                    }
                    if (!aboveGround) {
                        if (o.clearManMadeBelowGround && !material->block.info.natural) {
                            const Block replacement = mostPrevalentSolid(chunk, x, z, y);
                            if (materials_.describe(replacement).air) {
                                clearBlock(chunk, x, z, y, *material);
                            } else {
                                chunk.setBlock(x, y, z, replacement);
                                chunk.setSkyLight(x, y, z, 0);
                                chunk.setBlockLight(x, y, z, 0);
                            }
                            existing = chunk.block(x, y, z);
                            material = &materials_.describe(existing);
                        }
                        if (o.fillCaves && material->block.info.veryInsubstantial) {
                            const Block replacement = mostPrevalentSolid(chunk, x, z, y);
                            chunk.setBlock(x, y, z, materials_.describe(replacement).air ? stone_ : replacement);
                            chunk.setSkyLight(x, y, z, 0);
                            chunk.setBlockLight(x, y, z, 0);
                        } else if (o.clearResources && material->block.info.resource) {
                            const auto &id = material->block.material.id;
                            if (id == u"minecraft:nether_quartz_ore" || id == u"minecraft:nether_gold_ore" || id == u"minecraft:ancient_debris") {
                                chunk.setBlock(x, y, z, netherrack_);
                            } else if (deepslateOre(*material)) {
                                chunk.setBlock(x, y, z, deepslateY_);
                            } else {
                                chunk.setBlock(x, y, z, stone_);
                            }
                        }
                    }
                }
            }
        }
    }

    // JavaWorldMerger.mergeChunk.
    void merge(MergeChunk &existing, MergeChunk &fresh) {
        const auto &o = options_;
        const int minHeight = existing.minHeight(), oldMaxY = existing.highestNonAir(), newMaxY = fresh.highestNonAir(),
                  maxHeight = existing.maxHeight();
        const int chunkX = existing.x() << 4, chunkZ = existing.z() << 4;
        using Biomes = MergeChunk::Biomes;
        const auto support = existing.biomeSupport();
        const bool available = fresh.biomeSupport() == support && fresh.biomesAvailable();
        const bool copy2DBiomes = support == Biomes::Flat && available;
        const bool copy3DBiomes = (support == Biomes::Numeric3D || support == Biomes::Named3D) && available;
        // Platforms without 3D biomes (whose chunks may still store them) merge the whole biome column when they merge any of it.
        const bool mergeBiomesUnderground = o.mergeBiomesUnderground || (!platform3DBiomes_ && o.mergeBiomesAboveGround);
        const bool copyBiomes = (o.mergeBiomesAboveGround || mergeBiomesUnderground) && copy3DBiomes;
        if (populateSupported_ && world_.contains(QPoint(chunkX, chunkZ)) && world_.at(QPoint(chunkX, chunkZ)).populate) {
            existing.setTerrainPopulated(false);
        }
        for (int x = 0; x < 16; ++x) {
            for (int z = 0; z < 16; ++z) {
                if (o.mergeBiomesAboveGround && copy2DBiomes) { existing.setFlatBiome(x, z, fresh.flatBiome(x, z)); }
                const bool biomeCopyColumn = copyBiomes && x % 4 == 1 && z % 4 == 1;
                const QPoint point(chunkX | x, chunkZ | z);
                const Cell *cell = world_.contains(point) ? &world_.at(point) : nullptr;
                if (cell && hasLayer(*cell, Layer::Void)) {
                    for (int y = existing.highestNonAir(x, z); y >= minHeight; --y) {
                        existing.setBlock(x, y, z, Block::Air);
                        existing.setBlockLight(x, y, z, 0);
                        existing.setSkyLight(x, y, z, 15);
                        if (biomeCopyColumn) { existing.setQuartBiome(x >> 2, y >> 2, z >> 2, fresh.quartBiome(x >> 2, y >> 2, z >> 2)); }
                    }
                    continue;
                }
                const int newHeight = cell ? int(std::floor(cell->height + 0.5f)) : std::numeric_limits<int>::min();
                const bool frost = cell && hasLayer(*cell, Layer::Frost);
                int oldHeight = minHeight - 1;
                for (int y = oldMaxY; y >= minHeight; --y) {
                    if (materials_.describe(existing.block(x, y, z)).block.info.terrain) {
                        oldHeight = y;
                        break;
                    }
                }
                const int dy = newHeight - oldHeight;
                const int depth = o.surfaceMergeDepth;
                if (dy > 0) {
                    const int mergeLimit = std::min(newHeight - depth, oldHeight);
                    if (o.mergeBlocksAboveGround) {
                        for (int y = std::min(std::max(oldMaxY + dy, newMaxY), maxHeight - 1); y >= newHeight + 1; --y) {
                            mergeAboveGround(existing, fresh, x, y, z, dy, frost);
                        }
                        for (int y = newHeight; y >= mergeLimit + 1; --y) { mergeSurface(existing, fresh, x, y, z, dy, minHeight, y < oldHeight); }
                    }
                    if (o.mergeBlocksUnderground) {
                        for (int y = mergeLimit; y >= minHeight; --y) { mergeUnderground(existing, fresh, x, y, z); }
                    }
                    existing.setHeight(x, z, std::min(std::max(existing.height(x, z) + dy, fresh.height(x, z)), maxHeight - 1));
                    moveEntities(existing, chunkX + x, chunkZ + z, [&](double height) {
                        return height > oldHeight ? std::min(height + dy, double(maxHeight - 1)) : height;
                    });
                } else if (dy < 0) {
                    const int mergeLimit = std::max(newHeight - depth, minHeight - 1);
                    if (o.mergeBlocksUnderground) {
                        for (int y = minHeight; y <= mergeLimit; ++y) { mergeUnderground(existing, fresh, x, y, z); }
                    }
                    if (o.mergeBlocksAboveGround) {
                        for (int y = mergeLimit + 1; y <= newHeight; ++y) { mergeSurface(existing, fresh, x, y, z, dy, minHeight, y < newHeight); }
                        const int maxY = std::min(std::max(oldMaxY, newMaxY), maxHeight - 1);
                        for (int y = newHeight + 1; y <= maxY; ++y) { mergeAboveGround(existing, fresh, x, y, z, dy, frost); }
                    }
                    existing.setHeight(x, z, std::min(std::max(existing.height(x, z) + dy, fresh.height(x, z)), maxHeight - 1));
                    moveEntities(existing, chunkX + x, chunkZ + z, [&](double height) {
                        return height > newHeight ? std::min(std::max(height + dy, double(newHeight)), double(maxHeight - 1)) : height;
                    });
                } else {
                    const int mergeLimit = std::max(newHeight - depth, minHeight - 1);
                    if (o.mergeBlocksUnderground) {
                        for (int y = minHeight; y <= mergeLimit; ++y) { mergeUnderground(existing, fresh, x, y, z); }
                    }
                    if (o.mergeBlocksAboveGround) {
                        for (int y = mergeLimit + 1; y <= newHeight; ++y) { mergeSurface(existing, fresh, x, y, z, 0, minHeight, y < newHeight); }
                        const int maxY = std::min(std::max(oldMaxY, newMaxY), maxHeight - 1);
                        for (int y = newHeight + 1; y <= maxY; ++y) { mergeAboveGround(existing, fresh, x, y, z, 0, frost); }
                    }
                }
                if (biomeCopyColumn) {
                    const int biomesMaxY = std::min(std::max(std::max(oldMaxY, newMaxY) + 64, 319), maxHeight - 1) >> 2;
                    const int biomesNewHeight = (newHeight - depth) >> 2;
                    for (int y = minHeight >> 2; y <= biomesMaxY; ++y) {
                        if (y >= biomesNewHeight ? o.mergeBiomesAboveGround : mergeBiomesUnderground) {
                            existing.setQuartBiome(x >> 2, y, z >> 2, fresh.quartBiome(x >> 2, y, z >> 2));
                        }
                    }
                }
            }
        }
        auto &entities = existing.entities();
        for (auto &entity : fresh.entities()) { entities.push_back(entity); }
    }

private:
    bool deepslateOre(const MergeMaterial &material) const {
        const auto &id = material.block.material.id;
        return id.startsWith(u"minecraft:deepslate_") && id.endsWith(u"_ore") &&
               (id != u"minecraft:deepslate_redstone_ore" || material.block.material.properties.value("lit") == u"false");
    }
    bool stoneOre(const MergeMaterial &material) const {
        static constexpr std::u16string_view ores[]{u"minecraft:coal_ore", u"minecraft:iron_ore", u"minecraft:copper_ore",
            u"minecraft:gold_ore", u"minecraft:redstone_ore", u"minecraft:emerald_ore", u"minecraft:lapis_ore", u"minecraft:diamond_ore"};
        const auto &id = material.block.material.id;
        return std::any_of(std::begin(ores), std::end(ores), [&](std::u16string_view name) { return material.block.named(name); }) &&
               (id != u"minecraft:redstone_ore" || material.block.material.properties.value("lit") == u"false");
    }

    void clearBlock(MergeChunk &chunk, int x, int z, int height, const MergeMaterial &existing) {
        const int minZ = chunk.minHeight(), maxZ = chunk.maxHeight() - 1;
        if (existing.block.info.watery || existing.waterlogged) {
            chunk.setBlock(x, height, z, water_);
        } else if (existing.block.named(u"minecraft:muddy_mangrove_roots")) {
            chunk.setBlock(x, height, z, mud_);
        } else {
            chunk.setBlock(x, height, z, Block::Air);
            const int above = height < maxZ ? chunk.skyLight(x, height + 1, z) : 15;
            if (above == 15) {
                chunk.setSkyLight(x, height, z, 15);
            } else {
                const int below = height > minZ ? chunk.skyLight(x, height - 1, z) : 0;
                chunk.setSkyLight(x, height, z, std::max(std::max(above, below) - 1, 0));
            }
        }
        // JavaWorldMerger reads the sky light above for the block light.
        const int blockAbove = height < maxZ ? chunk.skyLight(x, height + 1, z) : 0;
        const int blockBelow = height > minZ ? chunk.blockLight(x, height - 1, z) : 0;
        chunk.setBlockLight(x, height, z, std::max(std::max(blockAbove, blockBelow) - 1, 0));
    }

    // findMostPrevalentSolidSurroundingMaterial, with its horizontal bounds check on the height and vertical coordinates.
    Block mostPrevalentSolid(MergeChunk &chunk, int x, int y, int z) {
        std::vector<std::pair<Block, int>> counts;
        int best = 0;
        Block result = Block::Air;
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dz = -1; dz <= 1; ++dz) {
                    if (dx == 0 && dy == 0 && dz == 0) { continue; }
                    const int xx = x + dx, yy = y + dy, zz = z + dz;
                    if (xx < 0 || xx > 15 || yy < 0 || yy > 15 || zz < 0 || zz >= chunk.maxHeight()) { continue; }
                    const Block block = chunk.block(xx, zz, yy);
                    const auto &material = materials_.describe(block);
                    if (material.block.solid() && !material.block.info.resource && material.block.opaque()) {
                        auto found = std::find_if(counts.begin(), counts.end(), [&](const auto &entry) { return entry.first == block; });
                        if (found == counts.end()) {
                            counts.emplace_back(block, 0);
                            found = counts.end() - 1;
                        }
                        if (++found->second > best) {
                            best = found->second;
                            result = block;
                        }
                    }
                }
            }
        }
        return result;
    }

    // AbstractWorldExporter.moveEntityTileData.
    void moveTileEntity(MergeChunk &to, MergeChunk &from, int x, int y, int z, int dy) {
        if (&to == &from && dy == 0) { return; }
        const int fromX = from.x() << 4, fromZ = from.z() << 4;
        const auto at = [&](const Tag &entity, int height) {
            return entity.get("y").number == height && entity.get("x").number - fromX == x && entity.get("z").number - fromZ == z;
        };
        auto &target = to.blockEntities();
        std::erase_if(target, [&](const Tag &entity) { return at(entity, y); });
        auto &source = from.blockEntities();
        std::optional<Tag> moved;
        for (const auto &entity : source) {
            if (at(entity, y - dy)) {
                moved = entity;
                moved->fields["y"] = integer(y);
                break;
            }
        }
        std::erase_if(source, [&](const Tag &entity) { return at(entity, y - dy); });
        if (moved) { to.blockEntities().push_back(std::move(*moved)); }
    }

    template <typename Move> void moveEntities(MergeChunk &chunk, int blockX, int blockZ, Move move) {
        for (auto &entity : chunk.entities()) {
            if (!entity.fields.contains("Pos")) { continue; }
            auto &position = entity.fields["Pos"].children;
            if (position.size() != 3) { continue; }
            if (position[0].real >= blockX && position[0].real < blockX + 1 && position[2].real >= blockZ && position[2].real < blockZ + 1) {
                position[1].real = move(position[1].real);
            }
        }
    }

    void mergeSurface(MergeChunk &existing, MergeChunk &fresh, int x, int y, int z, int dy, int minHeight, bool preserveCaves) {
        const bool inRange = y - dy >= minHeight;
        const Block existingBlock = inRange ? existing.block(x, y - dy, z) : Block::Air;
        const auto *existingMaterial = inRange ? &materials_.describe(existingBlock) : nullptr;
        if (preserveCaves && existingMaterial && (existingMaterial->block.info.veryInsubstantial || !existingMaterial->block.info.natural)) { return; }
        Block block = fresh.block(x, y, z);
        if (existingMaterial) {
            const auto &e = *existingMaterial;
            const auto &n = materials_.describe(block);
            if ((block == dirt_ && e.block.named(u"minecraft:farmland")) || (block == dirt_ && existingBlock == rootedDirt_) ||
                (block == stone_ && (existingBlock == infestedStone_ || stoneOre(e))) ||
                (n.block.named(u"minecraft:deepslate") && (e.block.named(u"minecraft:infested_deepslate") || deepslateOre(e))) ||
                (block == ice_ && e.block.named(u"minecraft:frosted_ice")) || (block == mud_ && e.block.named(u"minecraft:muddy_mangrove_roots")) ||
                (block == sand_ && e.block.named(u"minecraft:suspicious_sand")) || (block == gravel_ && e.block.named(u"minecraft:suspicious_gravel"))) {
                block = existingBlock;
            }
        }
        existing.setBlock(x, y, z, block);
        existing.setSkyLight(x, y, z, fresh.skyLight(x, y, z));
        existing.setBlockLight(x, y, z, fresh.blockLight(x, y, z));
        if (materials_.describe(block).block.info.tileEntity) { moveTileEntity(existing, fresh, x, y, z, 0); }
    }

    void mergeUnderground(MergeChunk &existing, MergeChunk &fresh, int x, int y, int z) {
        static constexpr bool matrix[6][6]{{false, false, true, true, false, false}, {false, false, false, true, false, false},
                                           {false, false, false, true, false, false}, {false, false, false, false, false, false},
                                           {true, true, true, true, false, false}, {true, true, true, true, true, false}};
        const Block block = fresh.block(x, y, z);
        const auto &material = materials_.describe(block);
        const auto &old = materials_.describe(existing.block(x, y, z));
        if (material.category > 5 || old.category > 5) { throw ChunkSkipped("unknown block category"); }
        if (!matrix[material.category][old.category]) {
            existing.setBlock(x, y, z, block);
            existing.setSkyLight(x, y, z, fresh.skyLight(x, y, z));
            existing.setBlockLight(x, y, z, fresh.blockLight(x, y, z));
            if (material.block.info.tileEntity) { moveTileEntity(existing, fresh, x, y, z, 0); }
        }
    }

    void mergeAboveGround(MergeChunk &existing, MergeChunk &fresh, int x, int y, int z, int dy, bool frost) {
        Block existingBlock;
        const int minHeight = existing.minHeight(), maxHeight = existing.maxHeight();
        const bool biomeColumn = x % 4 == 1 && z % 4 == 1 && (dy < -2 || dy > 1);
        if (y - dy < minHeight || y - dy >= maxHeight) {
            existingBlock = Block::Air;
            if (dy != 0) {
                existing.setBlock(x, y, z, Block::Air);
                existing.setSkyLight(x, y, z, y - dy < minHeight ? 0 : 15);
                existing.setBlockLight(x, y, z, 0);
                if (biomeColumn) {
                    existing.setQuartBiome(x >> 2, y >> 2, z >> 2, y - dy < minHeight ? existing.quartBiome(x >> 2, minHeight >> 2, z >> 2)
                                                                                     : existing.quartBiome(x >> 2, (maxHeight >> 2) - 1, z >> 2));
                }
            }
        } else {
            existingBlock = existing.block(x, y - dy, z);
            if (dy != 0) {
                existing.setBlock(x, y, z, existingBlock);
                existing.setSkyLight(x, y, z, existing.skyLight(x, y - dy, z));
                existing.setBlockLight(x, y, z, existing.blockLight(x, y - dy, z));
                if (materials_.describe(existingBlock).block.info.tileEntity) { moveTileEntity(existing, existing, x, y, z, dy); }
                if (dy < 0) {
                    existing.setBlock(x, y - dy, z, Block::Air);
                    existing.setSkyLight(x, y - dy, z, y - dy + 1 < maxHeight ? existing.skyLight(x, y - dy + 1, z) : 15);
                    existing.setBlockLight(x, y - dy, z, 0);
                }
                if (biomeColumn) {
                    const int shift = (dy + 2) >> 2;
                    const int quart = std::clamp((y >> 2) - shift, minHeight >> 2, (maxHeight >> 2) - 1);
                    existing.setQuartBiome(x >> 2, y >> 2, z >> 2, existing.quartBiome(x >> 2, quart, z >> 2));
                }
            }
        }
        const Block block = fresh.block(x, y, z);
        if (block == existingBlock) { return; }
        const auto *e = &materials_.describe(existingBlock);
        const auto &n = materials_.describe(block);
        bool existingWatery = e->block.named(u"minecraft:water") || e->waterlogged || e->block.info.watery;
        const bool newWatery = n.block.named(u"minecraft:water") || n.waterlogged || n.block.info.watery;
        if (e->block.named(u"minecraft:water") || e->block.named(u"minecraft:ice") || e->block.named(u"minecraft:lava") || e->air ||
            !n.block.info.veryInsubstantial || (e->block.info.insubstantial && n.block.info.insubstantial) ||
            (!frost && e->block.named(u"minecraft:snow")) ||
            (newWatery && e->block.info.veryInsubstantial && !e->waterloggedProperty && !e->block.info.watery) ||
            (n.block.named(u"minecraft:lava") && e->block.info.veryInsubstantial) || (e->block.info.watery && !newWatery)) {
            if (e->block.named(u"minecraft:snow") && n.block.named(u"minecraft:snow")) {
                const int layers = std::max(e->block.material.properties.value("layers", "1").toInt(), n.block.material.properties.value("layers", "1").toInt());
                existing.setBlock(x, y, z, materials_.named("minecraft:snow", {{"layers", QString::number(layers)}}));
            } else {
                existing.setBlock(x, y, z, block);
                if (n.block.info.tileEntity) { moveTileEntity(existing, fresh, x, y, z, 0); }
            }
            existing.setSkyLight(x, y, z, fresh.skyLight(x, y, z));
            existing.setBlockLight(x, y, z, fresh.blockLight(x, y, z));
            existingBlock = block;
            e = &n;
            existingWatery = newWatery;
        }
        if (e->waterloggedProperty && newWatery != existingWatery) {
            existing.setBlock(x, y, z, materials_.withProperty(existingBlock, "waterlogged", newWatery ? "true" : "false"));
        }
    }

    const MergeOptions &options_;
    MergeMaterials &materials_;
    const World &world_;
    bool populateSupported_, platform3DBiomes_;
    Block stone_, deepslateY_, netherrack_, water_, mud_, dirt_, rootedDirt_, infestedStone_, ice_, sand_, gravel_;
};

struct RegionChunks {
    std::array<std::optional<Tag>, 1024> region;
    std::array<std::optional<Tag>, 1024> entities;
};

void readRegionFile(const QString &path, std::array<std::optional<Tag>, 1024> &chunks, int rx, int rz) {
    QFile file(path);
    if (!file.exists() || file.size() == 0) { return; }
    require(file.open(QIODevice::ReadOnly), file.errorString());
    const auto header = file.read(Sector);
    require(header.size() == Sector, "The save contains an incomplete region header.");
    for (int slot = 0; slot < 1024; ++slot) {
        const auto entry = qFromBigEndian<quint32>(header.constData() + slot * 4);
        if (entry == 0) { continue; }
        chunks[slot] = read(regionChunk(file, entry, rx * 32 + slot % 32, rz * 32 + slot / 32));
    }
}

RegionChunks readRegion(const QDir &dimension, int rx, int rz, MergeFormat format = MergeFormat::Anvil118) {
    RegionChunks result;
    const auto name = QStringLiteral("r.%1.%2.%3").arg(rx).arg(rz).arg(format == MergeFormat::McRegion ? "mcr" : "mca");
    readRegionFile(dimension.filePath("region/" + name), result.region, rx, rz);
    // Only MC118AnvilChunk reads the entities folder; older platforms leave entities in the chunk.
    if (format == MergeFormat::Anvil118) { readRegionFile(dimension.filePath("entities/" + name), result.entities, rx, rz); }
    return result;
}

// AbstractWorldExporter.performFixups during a merge: a CachingMinecraftWorld over the merged dimension's region files,
// reading MC118AnvilChunks back from disk and writing the edited ones when closed or evicted.
class DiskMergeWorld : public ObjectWorld {
public:
    DiskMergeWorld(QDir dimension, MergeMaterials &materials, int minHeight, int maxHeight, quint32 timestamp,
                   MergeFormat format = MergeFormat::Anvil118)
        : dimension_(std::move(dimension)), materials_(materials), minHeight_(minHeight), maxHeight_(maxHeight), timestamp_(timestamp),
          format_(format) {}
    ~DiskMergeWorld() override = default;

    const ObjectBlock &blockAt(int x, int y, int z) override { return materials_.describe(blockOf(x, y, z)).block; }
    Block blockOf(int x, int y, int z) {
        if (z < minHeight_ || z >= maxHeight_) { return Block::Air; }
        auto *chunk = loadChunk(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize));
        return chunk ? chunk->block(wrap(x, ChunkSize), z, wrap(y, ChunkSize)) : Block::Air;
    }
    const MergeMaterial &materialAt(int x, int y, int z) { return materials_.describe(blockOf(x, y, z)); }
    void setBlockOf(int x, int y, int z, Block block) {
        if (z < minHeight_ || z >= maxHeight_) { return; }
        if (auto *chunk = editChunk(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize))) {
            chunk->setBlock(wrap(x, ChunkSize), z, wrap(y, ChunkSize), block);
        }
    }
    void setBlock(int x, int y, int z, const TerrainMaterial &material) override {
        if (z < minHeight_ || z >= maxHeight_) { return; }
        if (auto *chunk = editChunk(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize))) {
            chunk->setBlock(wrap(x, ChunkSize), z, wrap(y, ChunkSize), materials_.block(material));
        }
    }
    int highestNonAirBlock(int x, int y) override {
        auto *chunk = loadChunk(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize));
        return chunk ? chunk->highestNonAir(wrap(x, ChunkSize), wrap(y, ChunkSize)) : std::numeric_limits<int>::min();
    }
    int minHeight() const override { return minHeight_; }
    int maxHeight() const override { return maxHeight_; }
    bool nameBased() const override { return true; }
    void addBlockEntity(int x, int y, const QByteArray &compound) override {
        if (auto *chunk = editChunk(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize))) { chunk->blockEntities().push_back(nbt::read(compound)); }
    }
    void addEntity(double x, double y, double height, const QByteArray &compound) override {
        Q_UNUSED(height)
        if (auto *chunk = editChunk(floorDiv(int(std::floor(x)), ChunkSize), floorDiv(int(std::floor(y)), ChunkSize))) {
            chunk->entities().push_back(nbt::read(compound));
        }
    }
    // MinecraftWorld.markForUpdateWorld with MC118AnvilChunk.markForUpdateChunk.
    void markForUpdate(int x, int y, int z, bool lava, JavaRandom &random) {
        Q_UNUSED(lava)
        if (auto *chunk = editChunk(floorDiv(x, ChunkSize), floorDiv(y, ChunkSize))) {
            chunk->addFluidTick(wrap(x, ChunkSize), z, wrap(y, ChunkSize), materials_.describe(chunk->block(wrap(x, ChunkSize), z, wrap(y, ChunkSize))), random);
        }
    }
    MergeChunk *loadChunk(int x, int z) {
        const QPoint point(x, z);
        auto found = cache_.find({x, z});
        if (found == cache_.end()) {
            while (int(cache_.size()) >= CacheSize) {
                const auto oldest = lru_.front();
                lru_.pop_front();
                if (dirty_.contains(oldest)) {
                    save(oldest);
                    dirty_.remove(oldest);
                }
                cache_.erase({oldest.x(), oldest.y()});
            }
            found = cache_.emplace(std::pair(x, z), read(x, z)).first;
        } else {
            lru_.remove(point);
        }
        lru_.push_back(point);
        return found->second.get();
    }
    MergeChunk *editChunk(int x, int z) {
        auto *chunk = loadChunk(x, z);
        if (chunk) { dirty_[QPoint(x, z)] = true; }
        return chunk;
    }
    void close() {
        for (const auto &[point, value] : dirty_.ordered()) { save(point); }
        dirty_ = JavaPointMap<bool>(CacheSize);
        cache_.clear();
        lru_.clear();
        files_.clear();
    }

private:
    static constexpr int CacheSize = 512;

    QString file(const QString &type, int x, int z) const {
        return dimension_.filePath(QStringLiteral("%1/r.%2.%3.%4").arg(type).arg(floorDiv(x, RegionSize)).arg(floorDiv(z, RegionSize))
                                   .arg(format_ == MergeFormat::McRegion ? "mcr" : "mca"));
    }
    std::unique_ptr<MergeChunk> read(int x, int z) {
        const int rx = floorDiv(x, RegionSize), rz = floorDiv(z, RegionSize);
        auto region = regions_.find({rx, rz});
        if (region == regions_.end()) { region = regions_.emplace(std::pair(rx, rz), readRegion(dimension_, rx, rz, format_)).first; }
        const auto slot = std::size_t(wrap(z, RegionSize) * 32 + wrap(x, RegionSize));
        const auto &tag = region->second.region[slot];
        if (!tag) { return nullptr; }
        const auto &entities = region->second.entities[slot];
        return makeMergeChunk(format_, *tag, entities ? &*entities : nullptr, minHeight_, maxHeight_, materials_, false, qint64(timestamp_) * 1000);
    }
    void save(QPoint point) {
        const auto found = cache_.find({point.x(), point.y()});
        if (found == cache_.end() || !found->second) { return; }
        normaliseBlockEntities(*found->second, materials_);
        auto [tag, entities] = found->second->write(materials_);
        const auto bytes = write(tag);
        const auto writeTo = [&](const QString &path, const QByteArray &data) {
            auto &target = files_[path];
            if (!target) { target = std::make_unique<JavaRegionFile>(path); }
            target->write(point.x(), point.y(), zip(data), timestamp_);
        };
        writeTo(file("region", point.x(), point.y()), bytes);
        const int rx = floorDiv(point.x(), RegionSize), rz = floorDiv(point.y(), RegionSize);
        const auto slot = std::size_t(wrap(point.y(), RegionSize) * 32 + wrap(point.x(), RegionSize));
        auto &region = regions_[{rx, rz}];
        region.region[slot] = nbt::read(bytes);
        if (entities) {
            const auto entityBytes = write(*entities);
            writeTo(file("entities", point.x(), point.y()), entityBytes);
            region.entities[slot] = nbt::read(entityBytes);
        }
    }

    QDir dimension_;
    MergeMaterials &materials_;
    int minHeight_, maxHeight_;
    quint32 timestamp_;
    MergeFormat format_;
    std::map<std::pair<int, int>, std::unique_ptr<MergeChunk>> cache_;
    std::list<QPoint> lru_;
    JavaPointMap<bool> dirty_{CacheSize};
    std::map<std::pair<int, int>, RegionChunks> regions_;
    std::map<QString, std::unique_ptr<JavaRegionFile>> files_;
};

struct DiskChunkAccess {
    using Chunk = MergeChunk;
    DiskMergeWorld *world;
    Chunk *loadChunk(int x, int z) { return world->loadChunk(x, z); }
    Chunk *editChunk(int x, int z) { return world->editChunk(x, z); }
    static int chunkX(const Chunk &chunk) { return chunk.x(); }
    static int chunkZ(const Chunk &chunk) { return chunk.z(); }
    static bool holds(const Chunk &chunk, int y) { return chunk.holds(y); }
    static Block get(Chunk &chunk, int x, int y, int z) { return chunk.block(x & 15, y, z & 15); }
    static void set(Chunk &chunk, int x, int y, int z, Block block) { chunk.setBlock(x & 15, y, z & 15, block); }
    template <typename IsAir> static int highestNonAir(const Chunk &chunk, IsAir) { return chunk.highestNonAir(); }
    static quint8 sky(const Chunk &chunk, int x, int y, int z) { return quint8(chunk.skyLight(x & 15, y, z & 15)); }
    static quint8 block(const Chunk &chunk, int x, int y, int z) { return quint8(chunk.blockLight(x & 15, y, z & 15)); }
    static void setSky(Chunk &chunk, int x, int y, int z, quint8 value) { chunk.setSkyLight(x & 15, y, z & 15, value); }
    static void setBlock(Chunk &chunk, int x, int y, int z, quint8 value) { chunk.setBlockLight(x & 15, y, z & 15, value); }
    static int height(const Chunk &chunk, int x, int z) { return chunk.height(x, z); }
    static void setHeight(Chunk &chunk, int x, int z, int value) { chunk.setHeight(x, z, value); }
};

ExportSettings::Edition editionFor(int dataVersion) {
    using Edition = ExportSettings::Edition;
    if (dataVersion >= DataVersion261) { return Edition::Java261; }
    if (dataVersion >= DataVersion12111) { return Edition::Java12111; }
    if (dataVersion >= 3837) { return Edition::Java1205; }
    if (dataVersion >= 3105) { return Edition::Java119; }
    return Edition::Java118;
}

void copyTree(const QDir &from, const QDir &to, const std::function<bool(const QString &relative)> &skip) {
    QDirIterator entries(from.path(), QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDirIterator::Subdirectories);
    while (entries.hasNext()) {
        const QFileInfo entry(entries.next());
        require(!entry.isSymLink(), "The source save contains symbolic links. Copy their targets into the save before merging.");
        const auto relative = from.relativeFilePath(entry.absoluteFilePath());
        if (skip(relative)) { continue; }
        if (entry.isDir()) { require(to.mkpath(relative), "Could not copy a world directory."); }
        else if (entry.isFile()) {
            require(to.mkpath(QFileInfo(relative).path()) && QFile::copy(entry.filePath(), to.filePath(relative)), "Could not copy a world file.");
        }
    }
}

} // namespace

MergeResult mergeAnvil(const Project &project, const QString &source, const QString &destination, const Progress &progress) {
    return mergeAnvil(project, source, destination, MergeOptions{.mergeBlocksAboveGround = true, .mergeBlocksUnderground = true,
                                                                  .mergeBiomesAboveGround = true}, std::nullopt, progress);
}

MergeResult mergeAnvil(const Project &project, const QString &source, const QString &destination, const MergeOptions &options,
                       std::optional<ExportSettings> baseSettings, const Progress &progress) {
    require(options.replaceChunks || options.mergeBlocksAboveGround || options.mergeBlocksUnderground || options.mergeBiomesAboveGround ||
            options.mergeBiomesUnderground || options.clearTrees || options.clearResources || options.fillCaves || options.clearVegetation ||
            options.clearManMadeAboveGround || options.clearManMadeBelowGround, "Choose at least one merge option.");
    require(!options.replaceChunks || !(options.mergeBlocksAboveGround || options.mergeBlocksUnderground || options.mergeBiomesAboveGround ||
            options.mergeBiomesUnderground || options.clearTrees || options.clearResources || options.fillCaves || options.clearVegetation ||
            options.clearManMadeAboveGround || options.clearManMadeBelowGround), "Replacing chunks cannot be combined with other merge options.");
    const QDir origin(source);
    for (const auto &world : project.dimensions) { registerCustomBiomes(world); }
    const auto metadata = readLevelMetadata(origin);
    const bool hasDataVersion = metadata.data.fields.contains("DataVersion");
    const int dataVersion = hasDataVersion ? int(metadata.data.get("DataVersion").number) : 0;
    const int levelVersion = metadata.data.fields.contains("version") ? int(metadata.data.get("version").number) : 19133;
    // AnvilPlatformProvider.createChunk picks the chunk class from the data version.
    const MergeFormat format = levelVersion == 19132 ? MergeFormat::McRegion : !hasDataVersion || dataVersion <= 1343 ? MergeFormat::Anvil112
        : dataVersion <= 2730 ? MergeFormat::Anvil115 : MergeFormat::Anvil118;
    const bool modern = format == MergeFormat::Anvil118;
    const QString extension = format == MergeFormat::McRegion ? QStringLiteral("mcr") : QStringLiteral("mca");
    const QFileInfo target(destination);
    auto parent = target.dir();
    const auto originalPath = origin.canonicalPath();
    const auto targetParent = parent.canonicalPath();
    require(parent.exists() && !target.exists() && targetParent != originalPath && !targetParent.startsWith(originalPath + '/'),
            "Choose a new world folder outside the source save.");
    QTemporaryDir staging(parent.filePath(".worldpainter-merge-XXXXXX"));
    require(staging.isValid(), "Could not create a merge staging directory.");
    if (qEnvironmentVariableIsSet("WP_MERGE_KEEP")) {
        staging.setAutoRemove(false);
        std::fprintf(stderr, "merge staging: %s\n", qPrintable(staging.path()));
    }
    const QDir output(staging.path());
    const QDir save(output.filePath("save"));
    require(output.mkpath("save"), "Could not create the merged save folder.");

    ExportSettings settings = baseSettings.value_or(ExportSettings{});
    if (!baseSettings) {
        settings.edition = format == MergeFormat::Anvil115 ? (dataVersion >= 2724 ? ExportSettings::Edition::Java117 : ExportSettings::Edition::Java115)
                         : format == MergeFormat::Anvil112 ? ExportSettings::Edition::Java112
                         : format == MergeFormat::McRegion ? ExportSettings::Edition::McRegion : editionFor(dataVersion);
        settings.layout = ExportSettings::Layout::WorldPainter;
        settings.subsurface = ExportSettings::Subsurface::Project;
        settings.mode = ExportSettings::Mode::Survival;
        settings.allowCommands = false;
    }
    const qint64 now = settings.clockMillis.value_or(QDateTime::currentMSecsSinceEpoch());
    settings.clockMillis = now;
    // JavaWorldMerger.performSanityChecks: the platform's biome capabilities.
    using Edition = ExportSettings::Edition;
    const bool platform3DBiomes = settings.edition != Edition::Java115 && settings.edition != Edition::Java112 && settings.edition != Edition::McRegion;
    require(!options.mergeBiomesAboveGround || settings.edition != Edition::McRegion, "Minecraft Beta maps do not support biomes.");
    require(!options.mergeBiomesUnderground || platform3DBiomes, "This Minecraft version does not support 3D biomes.");
    // The post processors make leaves persistent when the leaves step is skipped; leaf distances themselves exist from
    // Minecraft 1.13 (the LEAF_DISTANCES capability).
    const bool persistentLeaves = !settings.calculateLeafDistances;
    if (settings.edition == Edition::Java112 || settings.edition == Edition::McRegion) { settings.calculateLeafDistances = false; }

    std::vector<DimensionKey> keys;
    for (const auto key : {Overworld, Nether, End}) {
        if (project.dimensions.contains(key) && (!options.dimensions || options.dimensions->contains(key.id))) { keys.push_back(key); }
    }
    // Everything WorldPainter does not regenerate is copied.
    QStringList skipped{"level.dat", "level.dat_old", "session.lock", "maxheight.txt", "Height.txt"};
    for (const auto key : keys) {
        const auto dimension = QFileInfo(regionPath(key, metadata.separated)).path();
        const auto prefix = dimension == "." ? QString() : dimension + '/';
        skipped << prefix + "region" << prefix + "entities";
    }
    copyTree(origin, save, [&](const QString &relative) {
        return std::any_of(skipped.cbegin(), skipped.cend(), [&](const QString &skip) { return relative == skip || relative.startsWith(skip + '/'); });
    });
    {
        // JavaWorldMerger updates the level's seed and spawn.
        QFile level(origin.filePath("level.dat"));
        require(level.open(QIODevice::ReadOnly), level.errorString());
        auto root = read(unzip(level.readAll(), 32 * 1024 * 1024));
        auto &data = root.fields["Data"];
        const auto &surface = project.dimensions.constFind(Overworld);
        if (surface != project.dimensions.cend() && std::find(keys.cbegin(), keys.cend(), Overworld) != keys.cend()) {
            const auto spawn = surface->spawn;
            const auto &cell = surface->at(spawn);
            const int height = std::max(int(std::floor(cell.height + 0.5f)), int(cell.water)) + 1;
            data.fields["SpawnX"] = integer(spawn.x());
            data.fields["SpawnY"] = integer(height);
            data.fields["SpawnZ"] = integer(spawn.y());
            // JavaLevel.setSeed: the surface dimension's Minecraft seed replaces the level's world generation seed.
            if (auto generation = data.fields.find("WorldGenSettings"); generation != data.fields.end()) {
                generation->second.fields["seed"] = longInt(surface->seed);
            } else if (data.fields.contains("RandomSeed")) {
                data.fields["RandomSeed"] = longInt(surface->seed);
            }
            // Minecraft 26.1 keeps the world generation settings in their own file.
            QFile settingsFile(save.filePath("data/minecraft/world_gen_settings.dat"));
            if (settingsFile.exists()) {
                require(settingsFile.open(QIODevice::ReadOnly), settingsFile.errorString());
                auto settingsRoot = read(unzip(settingsFile.readAll(), 32 * 1024 * 1024));
                settingsFile.close();
                if (auto inner = settingsRoot.fields.find("data"); inner != settingsRoot.fields.end() && inner->second.fields.contains("seed")) {
                    inner->second.fields["seed"] = longInt(surface->seed);
                    require(settingsFile.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                            settingsFile.write(zip(write(settingsRoot), true)) >= 0, settingsFile.errorString());
                }
            }
        }
        // JavaLevel.load reads the level into jnbt compounds (hash maps), so the saved file has their key order.
        applyJavaReread(root);
        QFile written(save.filePath("level.dat"));
        require(written.open(QIODevice::WriteOnly) && written.write(zip(write(root), true)) >= 0, written.errorString());
        QFile lock(save.filePath("session.lock"));
        QByteArray stamp(8, Qt::Uninitialized);
        qToBigEndian<qint64>(now, stamp.data());
        require(lock.open(QIODevice::WriteOnly) && lock.write(stamp) == 8, lock.errorString());
    }

    // The new terrain, exported twice: as WorldPainter's first passes leave it (to merge) and in full (new regions).
    Project only = project;
    for (auto it = only.dimensions.begin(); it != only.dimensions.end();) {
        const bool kept = std::any_of(keys.cbegin(), keys.cend(), [&](DimensionKey key) { return key.id == it.key().id; });
        it = kept ? std::next(it) : only.dimensions.erase(it);
    }
    auto rawSettings = settings;
    rawSettings.firstPassesOnly = true;
    MergeFixupSink fixupSink;
    rawSettings.fixupSink = &fixupSink;
    rawSettings.includeLighting = false;
    rawSettings.calculateLeafDistances = false;
    rawSettings.scheduleFluids = false;
    const auto rawPath = output.filePath("raw"), fullPath = output.filePath("full");
    exportAnvil(only, rawPath, rawSettings, [&](int percent) { return report(progress, percent / 4), true; });

    exportAnvil(only, fullPath, settings, [&](int percent) { return report(progress, 25 + percent / 4), true; });

    BlockCatalog catalog;
    MergeMaterials materials(catalog);
    JavaRandom fluidRandom(now);
    const bool blockMerge = options.mergeBlocksAboveGround || options.mergeBlocksUnderground || options.clearTrees || options.clearVegetation ||
                            options.clearManMadeAboveGround || options.clearResources || options.fillCaves || options.clearManMadeBelowGround;
    MergeResult result;
    const QRegularExpression names(R"(^r\.(-?\d+)\.(-?\d+)\.mc[ar]$)");
    for (const auto key : keys) {
        // JavaWorldMerger merges the detail dimension flattened over its Master dimension, when there is one.
        const auto &detailWorld = project.dimensions.constFind(key).value();
        const auto master = project.dimensions.constFind(DimensionKey{.id = key.id, .role = DimensionKey::Role::Master});
        std::optional<World> flattened;
        if (master != project.dimensions.cend()) { flattened = flattenMasterTerrain(detailWorld, master.value()); }
        const auto &world = flattened ? *flattened : detailWorld;
        ChunkMerger dimensionMerger(options, materials, world, format == MergeFormat::Anvil112 || format == MergeFormat::McRegion, platform3DBiomes);
        const auto relative = regionPath(key, metadata.separated);
        const auto dimensionRelative = QFileInfo(relative).path();
        const QDir existing(origin.filePath(dimensionRelative)), raw(QDir(rawPath).filePath(dimensionRelative)),
            full(QDir(fullPath).filePath(dimensionRelative)), merged(save.filePath(dimensionRelative));
        require(merged.mkpath("region") && (!modern || merged.mkpath("entities")), "Could not create the merged region folders.");
        const int minHeight = key == Overworld && modern ? MinY : 0;
        const int maxHeight = key == Overworld && modern ? MaxY + 1 : format == MergeFormat::McRegion ? 128 : 256;

        // Regions of the existing map, and regions with new tiles that are not entirely read-only.
        std::set<std::pair<int, int>> existingRegions, newRegions;
        for (const auto &name : QDir(existing.filePath("region")).entryList({"r.*." + extension}, QDir::Files)) {
            const auto match = names.match(name);
            if (match.hasMatch() && QFileInfo(existing.filePath("region/" + name)).size() > 0) {
                existingRegions.emplace(match.captured(1).toInt(), match.captured(2).toInt());
            }
        }
        const auto tilesOf = [](const World &from) {
            std::set<std::pair<int, int>> result;
            for (int z = from.bounds.top(); z <= from.bounds.bottom(); ++z) {
                for (int x = from.bounds.left(); x <= from.bounds.right(); ++x) {
                    const auto &cell = from.at({x, z});
                    if ((cell.present || cell.hasHiddenHeightSample) && !cell.readOnly) { result.emplace(floorDiv(x, TileSize), floorDiv(z, TileSize)); }
                }
            }
            return result;
        };
        // Chunks merge wherever the combined dimension has terrain, but FlatteningDimension does not override getTiles, so
        // only the detail dimension's own tiles pick the regions to merge: a Master dimension adds no regions.
        const auto tiles = tilesOf(world);
        for (const auto &[tx, tz] : flattened ? tilesOf(detailWorld) : tiles) { newRegions.emplace(floorDiv(tx, 4), floorDiv(tz, 4)); }
        std::set<std::pair<int, int>> all = existingRegions;
        all.insert(newRegions.cbegin(), newRegions.cend());
        // JavaWorldMerger's region order: the first two rows column by column, then row by row.
        std::vector<std::pair<int, int>> order;
        if (!all.empty()) {
            int lowX = INT_MAX, highX = INT_MIN, lowZ = INT_MAX, highZ = INT_MIN;
            for (const auto &[x, z] : all) { lowX = std::min(lowX, x); highX = std::max(highX, x); lowZ = std::min(lowZ, z); highZ = std::max(highZ, z); }
            if (lowZ == highZ) {
                order.assign(all.cbegin(), all.cend());
            } else {
                for (int x = lowX; x <= highX; ++x) {
                    for (int z = lowZ; z <= lowZ + 1; ++z) { if (all.contains({x, z})) { order.emplace_back(x, z); } }
                }
                for (int z = lowZ + 2; z <= highZ; ++z) {
                    for (int x = lowX; x <= highX; ++x) { if (all.contains({x, z})) { order.emplace_back(x, z); } }
                }
            }
        }
        const auto copyFile = [&](const QDir &from, const QString &name) {
            const auto path = from.filePath(name);
            if (!QFileInfo::exists(path) || QFileInfo(path).size() == 0) { return; }
            require(QFile::copy(path, merged.filePath(name)), "Could not copy a region file.");
        };
        // JavaWorldMerger's fixups: objects that reach past their region are placed on the merged map once every
        // neighbouring region has been written (AbstractWorldExporter.performFixupsIfNecessary and performFixups).
        JavaPointMap<std::vector<ObjectPlacementFixup>> pendingFixups;
        std::set<std::pair<int, int>> exportedRegions;
        const bool bottomless = world.surfaceSettings && world.surfaceSettings->bottomless;
        const bool fixupFluids = settings.scheduleFluids;
        const auto performFixups = [&](const std::vector<std::pair<QPoint, std::vector<ObjectPlacementFixup> *>> &batches) {
            DiskMergeWorld target(merged, materials, minHeight, maxHeight, quint32(now / 1000), format);
            std::optional<BlockPropertiesCalculator<DiskChunkAccess>> properties;
            if (settings.includeLighting || settings.calculateLeafDistances) {
                properties.emplace(DiskChunkAccess{&target}, materials.catalog(), minHeight, maxHeight,
                                   settings.includeLighting && settings.dimension.skyLight, settings.includeLighting && settings.dimension.blockLight,
                                   settings.calculateLeafDistances, (format == MergeFormat::Anvil112 || format == MergeFormat::McRegion) ? 3 : 1, settings.dimension.removeFloatingLeaves);
            }
            JavaRandom fixupFrostRandom(now);
            for (const auto &[regionPoint, fixups] : batches) {
                for (const auto &fixup : *fixups) {
                    if (!applyObjectFixup(world, fixup, target, bottomless)) { continue; }
                    const int x1 = fixup.x1(), x2 = fixup.x2() - 1, y1 = fixup.y1(), y2 = fixup.y2() - 1;
                    const QPoint at(fixup.x, fixup.y);
                    if (world.contains(at) && hasLayer(world.at(at), Layer::Frost)) {
                        frostColumns(target, world, x1, x2, y1, y2, FrostSettings{}, fixupFrostRandom);
                    } else if (world.frostSettings && world.frostSettings->everywhere) {
                        frostColumns(target, world, x1, x2, y1, y2, *world.frostSettings, fixupFrostRandom);
                    }
                    const int minZ = std::max(fixup.z1() - 1, minHeight), maxZ = std::min(fixup.z2() + 1, maxHeight) - 1;
                    if (format == MergeFormat::Anvil112 || format == MergeFormat::McRegion) {
                        // Minecraft 1.2 to 1.12 and Beta: Java1_2PostProcessor, which schedules no fluid updates.
                        javaPostProcess12(target, materials, QRect(QPoint(x1, y1), QPoint(x2, y2)), persistentLeaves, std::pair(minZ, maxZ));
                    } else {
                        postProcessObjects(target, x1, x2, y1, y2, minZ, maxZ, persistentLeaves);
                        removeUnsupportedPlants(target, x1, x2, y1, y2, minZ, maxZ, settings.dimension);
                        if (fixupFluids) {
                            markFluidUpdates(target, x1, x2, y1, y2, minZ, maxZ, fluidRandom, settings.dimension.flowWater, settings.dimension.flowLava);
                        }
                    }
                    if (properties) {
                        properties->run(fixup.x1() - 1, fixup.x2() + 1, std::clamp(minZ - 4, minHeight, maxHeight - 1), maxZ + 1,
                                        fixup.y1() - 1, fixup.y2() + 1);
                    }
                }
            }
            target.close();
        };
        const auto performReadyFixups = [&] {
            const auto ready = [&](QPoint regionPoint) {
                for (int dz = -1; dz <= 1; ++dz) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dz == 0) { continue; }
                        const std::pair neighbor(regionPoint.x() + dx, regionPoint.y() + dz);
                        if (all.contains(neighbor) && !exportedRegions.contains(neighbor)) { return false; }
                    }
                }
                return true;
            };
            JavaPointMap<std::vector<ObjectPlacementFixup>> mine;
            for (const auto &[regionPoint, fixups] : pendingFixups.ordered()) {
                if (ready(regionPoint)) { mine[regionPoint] = std::move(*fixups); }
            }
            for (const auto &[regionPoint, fixups] : mine.ordered()) { pendingFixups.remove(regionPoint); }
            if (!mine.empty()) {
                std::vector<std::pair<QPoint, std::vector<ObjectPlacementFixup> *>> batches;
                for (const auto &[regionPoint, fixups] : mine.ordered()) { batches.emplace_back(regionPoint, fixups); }
                performFixups(batches);
            }
        };
        auto &dimensionFixups = fixupSink.fixups[key.id];
        int finished = 0;
        for (const auto &[rx, rz] : order) {
            report(progress, 50 + 49 * finished++ / int(order.size()));
            const auto name = QStringLiteral("r.%1.%2.%3").arg(rx).arg(rz).arg(extension);
            if (!newRegions.contains({rx, rz})) {
                copyFile(existing, "region/" + name);
                copyFile(existing, "entities/" + name);
                exportedRegions.emplace(rx, rz);
                continue;
            }
            if (!existingRegions.contains({rx, rz})) {
                // The full export already performed this region's own fixups.
                copyFile(full, "region/" + name);
                copyFile(full, "entities/" + name);
                exportedRegions.emplace(rx, rz);
                performReadyFixups();
                continue;
            }
            // Merge: the new chunks of this region and the ring around it, and the existing chunks.
            std::map<std::pair<int, int>, std::unique_ptr<MergeChunk>> owned;
            MergeRegion region(materials, minHeight, maxHeight);
            std::map<std::pair<int, int>, RegionChunks> rawRegions;
            const auto rawChunk = [&](int cx, int cz) -> const Tag * {
                const int nx = floorDiv(cx, RegionSize), nz = floorDiv(cz, RegionSize);
                auto found = rawRegions.find({nx, nz});
                if (found == rawRegions.end()) { found = rawRegions.emplace(std::pair(nx, nz), readRegion(raw, nx, nz, format)).first; }
                const auto &chunk = found->second.region[std::size_t(wrap(cz, RegionSize) * 32 + wrap(cx, RegionSize))];
                return chunk ? &*chunk : nullptr;
            };
            const auto tileAt = [&](int cx, int cz) { return tiles.contains({floorDiv(cx, 8), floorDiv(cz, 8)}); };
            const auto &ringChunks = fixupSink.rings[key.id][{rx, rz}];
            std::map<std::pair<int, int>, Tag> ringTags;
            for (const auto &[position, data] : ringChunks) { ringTags.emplace(position, read(unzip(data, 64 * 1024 * 1024))); }
            for (int cz = rz * 32 - 1; cz <= rz * 32 + 32; ++cz) {
                for (int cx = rx * 32 - 1; cx <= rx * 32 + 32; ++cx) {
                    if (!tileAt(cx, cz)) { continue; }
                    const bool inRegion = floorDiv(cx, RegionSize) == rx && floorDiv(cz, RegionSize) == rz;
                    const auto ringTag = ringTags.find({cx, cz});
                    if (const auto *tag = inRegion ? rawChunk(cx, cz) : ringTag != ringTags.end() ? &ringTag->second : nullptr) {
                        auto chunk = makeMergeChunk(format, *tag, nullptr, minHeight, maxHeight, materials, true, now);
                        region.chunks[{cx, cz}] = chunk.get();
                        owned[{cx, cz}] = std::move(chunk);
                    }
                }
            }
            const auto existingChunks = readRegion(existing, rx, rz, format);
            std::map<std::pair<int, int>, std::unique_ptr<MergeChunk>> kept;
            for (int cx = rx * 32; cx < rx * 32 + 32; ++cx) {
                for (int cz = rz * 32; cz < rz * 32 + 32; ++cz) {
                    const auto slot = std::size_t(wrap(cz, RegionSize) * 32 + wrap(cx, RegionSize));
                    MergeChunk *fresh = tileAt(cx, cz) && owned.contains({cx, cz}) ? owned[{cx, cz}].get() : nullptr;
                    if (options.replaceChunks && fresh) { continue; }
                    if (!existingChunks.region[slot]) { continue; }
                    const auto &entities = existingChunks.entities[slot];
                    auto chunk = makeMergeChunk(format, *existingChunks.region[slot], entities ? &*entities : nullptr, minHeight, maxHeight,
                                                materials, false, now);
                    if (fresh) {
                        dimensionMerger.processExisting(*chunk);
                        try {
                            dimensionMerger.merge(*chunk, *fresh);
                        } catch (const ChunkSkipped &) {
                            continue;
                        }
                        ++result.changedChunks;
                    }
                    region.chunks[{cx, cz}] = chunk.get();
                    kept[{cx, cz}] = std::move(chunk);
                }
            }
            if (blockMerge) {
                if (format == MergeFormat::Anvil112 || format == MergeFormat::McRegion) {
                    javaPostProcess12(region, materials, QRect(rx * 512, rz * 512, 512, 512), persistentLeaves);
                } else {
                    javaPostProcess(region, materials, QRect(rx * 512, rz * 512, 512, 512), !settings.calculateLeafDistances, fluidRandom);
                }
                // AbstractWorldExporter.blockPropertiesPass: lighting and leaf distances over the merged region.
                if (settings.includeLighting || settings.calculateLeafDistances) {
                    BlockPropertiesCalculator<MergeChunkAccess>(MergeChunkAccess{&region}, materials.catalog(), minHeight, maxHeight,
                                                                settings.includeLighting && settings.dimension.skyLight,
                                                                settings.includeLighting && settings.dimension.blockLight,
                                                                settings.calculateLeafDistances, (format == MergeFormat::Anvil112 || format == MergeFormat::McRegion) ? 3 : 1,
                                                                settings.dimension.removeFloatingLeaves)
                        .runRegion(rx, rz);
                }
            }
            RegionWriter regionFile(merged.filePath("region/" + name), quint32(now / 1000));
            std::optional<RegionWriter> entityFile;
            const bool xMajor = usesWorldPainterCodec(settings);
            for (int i = 0; i < 32; ++i) {
                for (int j = 0; j < 32; ++j) {
                    const int cx = rx * 32 + (xMajor ? i : j), cz = rz * 32 + (xMajor ? j : i);
                    const auto found = region.chunks.find({cx, cz});
                    if (found == region.chunks.end()) { continue; }
                    normaliseBlockEntities(*found->second, materials);
                    auto [tag, entities] = found->second->write(materials);
                    regionFile.add(cx, cz, zip(write(tag)));
                    if (entities) {
                        if (!entityFile) { entityFile.emplace(merged.filePath("entities/" + name), quint32(now / 1000)); }
                        entityFile->add(cx, cz, zip(write(*entities)));
                    }
                }
            }
            regionFile.finish();
            if (entityFile) { entityFile->finish(); }
            ++result.changedRegions;
            if (const auto found = dimensionFixups.find({rx, rz}); found != dimensionFixups.end() && !found->second.empty()) {
                pendingFixups[QPoint(rx, rz)] = std::move(found->second);
            }
            exportedRegions.emplace(rx, rz);
            performReadyFixups();
        }
        // Fixups left over, like those of regions next to copied ones.
        if (!pendingFixups.empty()) {
            std::vector<std::pair<QPoint, std::vector<ObjectPlacementFixup> *>> batches;
            for (const auto &[regionPoint, fixups] : pendingFixups.ordered()) { batches.emplace_back(regionPoint, fixups); }
            performFixups(batches);
        }
    }
    report(progress, 100);
    require(QDir().rename(save.path(), QFileInfo(destination).absoluteFilePath()), "Could not move the merged world into its destination folder.");
    return result;
}


} // namespace wp
