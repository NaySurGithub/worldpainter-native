#pragma once

#include "java_random.h"

#include <QByteArray>
#include <QBitArray>
#include <QImage>
#include <QMap>
#include <QPoint>
#include <QRandomGenerator>
#include <QRect>
#include <QSet>
#include <QString>
#include <QUndoStack>
#include <QUuid>
#include <QVector>
#include <array>
#include <compare>
#include <limits>
#include <functional>
#include <optional>
#include <unordered_map>
#include <variant>

namespace wp {

inline constexpr int MinY = -64;
inline constexpr int MaxY = 319;
inline constexpr int MinExtent = 16;
inline constexpr int MaxExtent = 4096;
inline constexpr qsizetype MaxLegacyProjectBytes = 256 * 1024 * 1024;

inline constexpr int CustomTerrainCount = 96;
// The first fifteen built-in terrains come before the custom slots for compatibility with existing native projects;
// the other WorldPainter terrains follow them in Java ordinal order. Count also marks "no terrain".
enum class Terrain : quint8 {
    Grass, Sand, Stone, Dirt, Gravel, Snow, Terracotta, Deepslate, Mud, Beach, CoarseDirt, StoneMix, Netherrack, EndStone, Sandstone,
    CustomFirst, CustomEnd = int(CustomFirst) + CustomTerrainCount,
    Rock = int(CustomEnd), Water, Lava, SnowOnRock, Clay, Cobblestone, MossyCobblestone, SoulSand, Obsidian,
    Bedrock, Desert, Netherlike, Resources, Mycelium, BareGrass, Podzol, RedSand, WhiteTerracotta, OrangeTerracotta,
    MagentaTerracotta, LightBlueTerracotta, YellowTerracotta, LimeTerracotta, PinkTerracotta, GreyTerracotta,
    LightGreyTerracotta, CyanTerracotta, PurpleTerracotta, BlueTerracotta, BrownTerracotta, GreenTerracotta,
    RedTerracotta, BlackTerracotta, Mesa, RedDesert, RedSandstone, Granite, Diorite, Andesite, DirtPath, Magma,
    Tuff, Basalt, Blackstone, SoulSoil, WarpedNylium, CrimsonNylium, Calcite, BareBeaches, Moss, PaleMoss,
    Count
};
inline bool isCustomTerrain(Terrain terrain) { return terrain >= Terrain::CustomFirst && terrain < Terrain::CustomEnd; }
inline constexpr int BuiltinTerrainCount = int(Terrain::CustomFirst) + int(Terrain::Count) - int(Terrain::CustomEnd);
// Index of a built-in terrain in the built-in tables, which skip the custom slots.
inline int builtinTerrainIndex(Terrain terrain) {
    return terrain < Terrain::CustomFirst ? int(terrain) : int(terrain) - CustomTerrainCount;
}
inline Terrain builtinTerrain(int index) {
    return index < int(Terrain::CustomFirst) ? Terrain(index) : Terrain(index + CustomTerrainCount);
}
enum class Biome : quint8 {
    Plains, Forest, Desert, Ocean, SnowyPlains, Taiga, Badlands, Jungle, Swamp, NetherWastes, TheEnd,
    River, FrozenOcean, FrozenRiver, DeepOcean, SnowyTaiga, TheVoid, DripstoneCaves, LushCaves, Beach, MushroomFields,
    // Every other WorldPainter biome follows, in Java id order (see BiomeTable); format 30 and earlier stored only the 21 above.
    LegacyCount = 21, Count = 91,
    // Values from Count up to 254 are custom biomes: the Java ids no WorldPainter biome uses (CustomBiomeIds), such as a
    // modded biome from an imported map. None marks "no biome" in per-quart tables.
    None = 255
};
struct BiomeInfo {
    quint8 javaId;
    const char *modernId;
    const char *label;
    quint32 colour;
};
inline constexpr BiomeInfo BiomeTable[]{
#include "data/biomes.inc"
};
static_assert(std::size(BiomeTable) == std::size_t(Biome::Count));
// Every Java biome id from 0 to 254 has a native value: the WorldPainter biomes, then the custom ids.
inline constexpr int BiomeSlots = 255;
inline constexpr auto CustomBiomeIds = [] {
    std::array<quint8, BiomeSlots - int(Biome::Count)> ids{};
    std::size_t next = 0;
    for (int id = 0; id < BiomeSlots; ++id) {
        bool known = false;
        for (const auto &info : BiomeTable) { known = known || info.javaId == id; }
        if (!known) { ids[next++] = quint8(id); }
    }
    return ids;
}();
constexpr bool isCustomBiome(Biome biome) { return int(biome) >= int(Biome::Count) && int(biome) < BiomeSlots; }
constexpr int javaBiomeId(Biome biome) {
    return isCustomBiome(biome) ? CustomBiomeIds[int(biome) - int(Biome::Count)] : BiomeTable[int(biome)].javaId;
}
constexpr std::optional<Biome> biomeForJavaId(int id) {
    if (id < 0 || id >= BiomeSlots) { return std::nullopt; }
    for (int i = 0; i < int(Biome::Count); ++i) { if (BiomeTable[i].javaId == id) { return Biome(i); } }
    for (int i = 0; i < int(CustomBiomeIds.size()); ++i) { if (CustomBiomeIds[i] == id) { return Biome(int(Biome::Count) + i); } }
    return std::nullopt;
}
// A custom biome has no modern id, a "Biome <id>" label and CustomBiome.pickColour's colour.
const BiomeInfo &biomeInfo(Biome biome);
// CustomBiome.pickColour.
constexpr quint32 customBiomeColour(int id) {
    const auto pick = [id](int high, int low) { return (id & high) ? ((id & low) ? 255 : 192) : ((id & low) ? 128 : 0); };
    return quint32(pick(0x02, 0x01) << 16 | pick(0x08, 0x04) << 8 | pick(0x20, 0x10));
}
// Dimension.customBiomes: a name (the namespaced id Minecraft writes) and a colour for a custom biome id.
struct CustomBiomeEntry {
    int id = 0;
    QString name;
    quint32 colour = 0;
    bool operator==(const CustomBiomeEntry &) const = default;
};
// Trees is the bit of an old native layer that projects before format 28 stored; it now loads as Deciduous.
enum class Layer : quint32 {
    Trees = 1, Snow = 2, Frost = 4, Sand = 8, Void = 16, Lava = 32, Resources = 64, Caverns = 128, Chasms = 256, Caves = 512,
    ReadOnly = 1024, Annotations = 2048, Deciduous = 4096, Pine = 8192, Swamp = 16384, Jungle = 32768,
    Populate = 65536
};
// WorldPainter's built-in tree layers (DeciduousForest, PineForest, SwampLand and Jungle), in export priority order.
inline constexpr std::array<Layer, 4> TreeLayers{Layer::Deciduous, Layer::Pine, Layer::Swamp, Layer::Jungle};
// The ids of the tree layers in WorldPainter (Layer.getId), in TreeLayers order.
inline constexpr std::array<const char *, 4> TreeComponentIds{"Deciduous", "Pine", "Swamp", "Jungle"};
// The Deciduous intensity that the old native Trees bit loads as: WorldPainter's half strength brush.
inline constexpr quint8 LegacyTreesLevel = 8;
inline int treeLayerIndex(Layer layer) {
    for (int i = 0; i < int(TreeLayers.size()); ++i) { if (TreeLayers[i] == layer) { return i; } }
    return -1;
}
enum class Tool { Raise, Lower, Smooth, Flatten, Ridge, Erode, Paint, Biome, Layer, Flood, Drain, Pick, Spawn, Pan, Pyramid, RotatedPyramid, Select, River };
enum class BrushShape {
    Soft, Hard, Square, LinearCircle, LinearSquare, SineSquare, PlateauCircle, PlateauSquare,
    SpikeCircle, SpikeSquare, DomeCircle, DomeSquare, Count
};
enum class FillMode { Brush, Paint, Raise, RaiseAndPaint, RaiseAndTheme };
enum class FlattenMode { Both, RaiseOnly, LowerOnly };
enum class SelectionFilter { Anywhere, Inside, Outside };
enum class Landscape { Archipelago, Mountains, Hills, Flat };
struct CustomLayerTarget {
    enum class Type { GroundCover, UndergroundPockets, Combined, Plants, Objects, Tunnel };
    Type type;
    QString id;
    bool operator==(const CustomLayerTarget &) const = default;
};
using BrushTarget = std::variant<std::monostate, Terrain, Biome, Layer, CustomLayerTarget>;

struct Cell {
    float height = 64;
    qint16 water = MinY;
    Terrain terrain = Terrain::Grass;
    Biome biome = Biome::Plains;
    quint8 layers = 0;
    bool present = true;
    quint8 resourceLevel = 0;
    quint8 cavernLevel = 0;
    quint8 chasmLevel = 0;
    quint8 caveLevel = 0;
    bool hasHiddenHeightSample = false;
    // An absent column whose full data is kept, like the factory terrain Java stores in a NotPresent chunk after scaling.
    bool storedAbsent = false;
    bool biomeExplicit = false;
    bool selected = false;
    bool readOnly = false;
    // WorldPainter's Populate layer (a bit per chunk): let Minecraft populate the chunk.
    bool populate = false;
    static constexpr qint32 NoRawOverride = std::numeric_limits<qint32>::max();
    qint32 rawHeightOverride = NoRawOverride;
    quint8 annotation = 0;
    // Intensities of the tree layers, in TreeLayers order.
    std::array<quint8, 4> forest{};
    qint32 rawHeight() const;
    // The elevation is bounded by the given build limits (inclusive); values outside them are kept as a raw override.
    void setRawHeight(qint32 raw, int lowest = MinY, int highest = MaxY);
    bool operator==(const Cell &) const = default;
};

using TerrainTheme = std::function<void(QPoint, Cell &)>;

struct Brush {
    Tool tool = Tool::Raise;
    BrushShape shape = BrushShape::Soft;
    int radius = 24;
    int strength = 55;
    Terrain terrain = Terrain::Grass;
    Biome biome = Biome::Plains;
    Layer layer = Layer::Deciduous;
    int minHeight = MinY;
    int maxHeight = MaxY;
    bool onlyLand = false;
    bool floodWithLava = false;
    FlattenMode flattenMode = FlattenMode::Both;
    bool featherElevation = false;
    bool outsideElevation = false;
    int slopeDegrees = -1;
    bool slopeAbove = true;
    BrushTarget onlyOn;
    BrushTarget exceptOn;
    SelectionFilter selection = SelectionFilter::Anywhere;
    QString groundCover;
    // A layer painted with intensities 0 to 15: Underground Pockets or Custom Objects.
    QString undergroundPockets;
    QString combinedLayer;
    quint8 annotation = 14;
    FillMode fillMode = FillMode::Brush;
    // WorldPainter's Pencil instead of Spray Paint: no dithering, full pressure, a radius of 0 paints single columns, and
    // dragging draws straight lines between the brush positions.
    bool pencil = false;
    // Brush rotation in degrees, clockwise, like WorldPainter's RotatedBrush (bicubic resampling of the brush shape).
    int rotation = 0;
};
// The strength of a brush at an offset from its centre, including its rotation, and how far that strength reaches.
float brushStrength(const Brush &brush, int dx, int dz);
int brushReach(const Brush &brush);

struct ResourceDeposit {
    QString material;
    int minY = 0;
    int maxY = MaxY;
    int chance = 0;
    qint64 seedOffset = 0;
    bool operator==(const ResourceDeposit &) const = default;
};

struct SurfaceSettings {
    qint64 terrainSeed = 0;
    int minimumTopDepth = 3;
    int topDepthVariation = 0;
    bool coverSteepTerrain = false;
    bool bottomless = false;
    quint8 resourceMinimum = 0;
    QVector<ResourceDeposit> deposits;
    std::optional<Terrain> subsurface;
    std::optional<Biome> undergroundBiome;
    bool topLayersFollowTerrain = false;
    bool subsurfaceLayersFollowTerrain = false;
    bool operator==(const SurfaceSettings &) const = default;
};

struct TerrainMaterial {
    QString id;
    QMap<QString, QString> properties;
    int blockType = -1;
    int blockData = 0;
    QStringList propertyOrder;
    QStringList orderedPropertyNames() const;
    bool operator==(const TerrainMaterial &other) const;
};

struct CustomTerrain {
    enum class Mode : quint8 { Simple, Noise, Blobs, Layered };
    struct Row {
        TerrainMaterial material;
        int occurrence = 1;
        float scale = 1;
        bool operator==(const Row &) const = default;
    };
    struct Variation {
        int range = 0;
        int roughness = 0;
        float scale = 1;
        qint64 seed = 0;
        bool operator==(const Variation &) const = default;
    };
    QString name;
    Mode mode = Mode::Simple;
    QVector<Row> rows;
    std::optional<Biome> biome;
    std::optional<QRgb> color;
    float scale = 1;
    bool repeat = false;
    double xSlope = 0;
    double zSlope = 0;
    std::optional<Variation> variation;
    QUuid identity;
    std::optional<qint32> javaBiomeId;
    bool operator==(const CustomTerrain &) const = default;
};

struct GroundCoverSettings {
    enum class Edge : quint8 { Sheer, Linear, Smooth, Rounded };
    enum class Anchor : quint8 { Bedrock, Terrain, Top };
    QString name;
    QString palette = "Custom Layers";
    CustomTerrain material;
    std::optional<int> exportIndex;
    int priority = 30;
    QRgb color = 0xff80776c;
    float opacity = 1;
    bool hidden = false;
    bool exportLayer = true;
    int thickness = 1;
    int edgeWidth = 1;
    Edge edge = Edge::Sheer;
    Anchor anchor = Anchor::Terrain;
    bool smooth = false;
    std::optional<CustomTerrain::Variation> variation;
    QString description;
    int biome = -1;
    std::optional<int> paletteIndex;
    bool discrete = false;
    QByteArray icon;
    QByteArray pattern;
    bool operator==(const GroundCoverSettings &) const = default;
};

struct GroundCoverLayer {
    GroundCoverSettings settings;
    QBitArray painted;
    bool operator==(const GroundCoverLayer &) const = default;
};

// WorldPainter's Plants layer. Index i of plants matches Java's Plants.ALL_PLANTS order.
struct PlantSetting {
    int occurrence = 0;
    int growthFrom = 1;
    int growthTo = 1;
    bool operator==(const PlantSetting &) const = default;
};

struct PlantLayer {
    QString name;
    QString description;
    QString palette = "Custom Layers";
    std::optional<int> exportIndex;
    std::optional<int> paletteIndex;
    QRgb color = 0xff00ff00;
    float opacity = 1;
    int biome = -1;
    bool hidden = false;
    bool exportLayer = true;
    bool discrete = false;
    QByteArray icon;
    QByteArray pattern;
    bool generateFarmland = true;
    bool onlyOnValidBlocks = true;
    // A CustomAnnotationLayer: a one-bit layer for notes on the map that never exports and has no plants.
    bool annotation = false;
    QVector<std::optional<PlantSetting>> plants;
    QBitArray painted;
    bool operator==(const PlantLayer &) const = default;
};

// A WorldPainter custom object (org.pepsoft.worldpainter.objects.WPObject) with its export attributes.
struct ObjectVector {
    int x = 0, y = 0, z = 0;
    bool operator==(const ObjectVector &) const = default;
};

struct CustomObjectAttributes {
    enum Collision : quint8 { CollideAll = 1, CollideSolid = 2, CollideNone = 3 };
    enum LeafDecay : quint8 { LeafDecayUnchanged = 1, LeafDecayOn = 2, LeafDecayOff = 3 };
    enum HeightMode : quint8 { HeightTerrain = 1, HeightFixed = 2 };
    std::optional<ObjectVector> offset;
    bool randomRotation = true, needsFoundation = true, spawnInWater = false, spawnInLava = false, spawnOnLand = true;
    bool spawnOnWater = false, spawnOnLava = false, spawnOnWaterNoCollide = false;
    int frequency = 100;
    int collisionMode = CollideSolid, undergroundMode = CollideAll, leafDecay = LeafDecayUnchanged, heightMode = HeightTerrain;
    int verticalOffset = 0, yVariation = 0;
    std::optional<TerrainMaterial> replaceWithAir;
    bool extendFoundation = false, randomRotationOnly = false, randomMirroringOnly = false, connectBlocks = false, manageWaterlogged = true;
    QString file;
    bool operator==(const CustomObjectAttributes &) const = default;
};

// An entity in a custom object (org.pepsoft.minecraft.Entity): its NBT compound, keys in the order WorldPainter holds
// them at rest, and its position relative to the object in Minecraft coordinates (x, height, z).
struct ObjectEntity {
    QByteArray nbt;
    std::array<double, 3> relPos{};
    // The compound came from a deserialized Java object (HashMap.readObject) rather than a file (new HashMap(map)).
    bool deserialized = false;
    bool operator==(const ObjectEntity &) const = default;
};

struct CustomObject {
    enum class Kind : quint8 { Bo2, Bo3, Schematic, Schem, Structure };
    // A bo3 RandomBlock alternative: a palette index and its chance in percent.
    struct RandomChoice {
        qint32 palette;
        int chance;
        bool operator==(const RandomChoice &) const = default;
    };
    // Block values from RandomBlock up select randomBlocks[value - RandomBlock]: WorldPainter picks one alternative
    // each time it reads the block.
    static constexpr qint32 RandomBlock = 1 << 28;
    QVector<QVector<RandomChoice>> randomBlocks;
    Kind kind = Kind::Bo2;
    QString name;
    ObjectVector size;
    // Palette index per block, x-major then y then z (WorldPainter coordinates: z is up); -1 is no block.
    QVector<qint32> blocks;
    QVector<TerrainMaterial> palette;
    CustomObjectAttributes attributes;
    // Block entities as NBT compounds (keys in the order WorldPainter holds them) with x, y (height) and z relative to
    // the object.
    QVector<QByteArray> blockEntities;
    QVector<ObjectEntity> entities;
    // Structure objects (Structure.ignoreAir): leave explicit air blocks out.
    bool ignoreAir = false;
    // Per palette entry: the material was first created by reading a Java project, so WorldPainter holds its block
    // name as an uninterned string (which its connecting-block test compares by reference).
    QVector<bool> deserializedNames;
    // The serialized Java object (with its class graph) for objects imported from Java projects, kept for Java saves.
    QByteArray java;
    // The original object file for objects loaded natively.
    QByteArray source;
    ObjectVector offset() const { return attributes.offset.value_or(ObjectVector{}); }
    qint32 blockAt(int x, int y, int z) const { return blocks[(qsizetype(x) * size.y + y) * size.z + z]; }
    // The palette index of a block value without drawing: a random block's first alternative.
    qint32 firstChoice(qint32 value) const { return value >= RandomBlock ? randomBlocks[value - RandomBlock].front().palette : value; }
    bool operator==(const CustomObject &) const = default;
};

struct CustomObjectLayer {
    QString name;
    QString description;
    QString palette = "Custom Layers";
    std::optional<int> exportIndex;
    std::optional<int> paletteIndex;
    QRgb color = 0xff00ff00;
    float opacity = 1;
    int biome = -1;
    bool hidden = false;
    bool exportLayer = true;
    bool discrete = false;
    QByteArray icon;
    QByteArray pattern;
    QString providerName;
    int density = 20;
    int gridX = 1, gridY = 1, randomDisplacement = 0;
    QVector<CustomObject> objects;
    // The layer as Java serializes it (one object stream), kept for layers read from Java projects or presets while
    // their definition is unchanged.
    QByteArray java;
    // Intensity per column, two columns per byte like Underground Pockets.
    QByteArray painted;
    bool operator==(const CustomObjectLayer &) const = default;
};

// WorldPainter's TunnelLayer (Custom Cave/Tunnel). Mode values follow TunnelLayer.Mode, FillMode and EdgeShape.
struct TunnelLayer {
    enum class Mode : quint8 { FixedHeight, ConstantDepth, InvertedDepth, CustomDimension, FixedHeightAboveFloor };
    enum class Fill : quint8 { CaveAir, Air, Light, MixedMaterial };
    enum class Edge : quint8 { Sheer, Linear, Smooth, Rounded };
    using Noise = CustomTerrain::Variation;
    QString name;
    QString description;
    QString palette = "Custom Layers";
    std::optional<int> exportIndex;
    std::optional<int> paletteIndex;
    QRgb color = 0xffff8000;
    float opacity = 1;
    int biome = -1;
    bool hidden = false;
    bool exportLayer = true;
    bool discrete = false;
    QByteArray icon;
    QByteArray pattern;
    bool floating = false;
    Mode roofMode = Mode::FixedHeightAboveFloor, floorMode = Mode::FixedHeight;
    int roofLevel = 16, floorLevel = 32, floorWallDepth = 4, roofWallDepth = 4;
    int roofMin = std::numeric_limits<int>::min(), roofMax = std::numeric_limits<int>::max();
    int floorMin = std::numeric_limits<int>::min(), floorMax = std::numeric_limits<int>::max();
    int floodLevel = std::numeric_limits<int>::min();
    bool stalactites = false, stalagmites = false, floodWithLava = false, removeWater = false;
    std::optional<CustomTerrain> floorMaterial, wallMaterial, roofMaterial, fillMaterial;
    std::optional<Noise> floorNoise, roofNoise, wallNoise;
    std::optional<int> tunnelBiome;
    Fill fill = Fill::CaveAir;
    int fillLightLevel = 8;
    std::optional<int> floorDimensionId;
    Edge bottomEdge = Edge::Smooth;
    bool applyBiomesAboveGround = false, applyBiomesBelowGround = false;
    int biomeHeightAboveGround = 16;
    // A layer applied on the floor or the roof (TunnelLayer.LayerSettings). Plants layers are supported; the others are
    // only kept in the Java definition.
    struct LayerSettings {
        QString id;
        int intensity = 50, minLevel = 0, maxLevel = 0;
        bool invert = false;
        std::optional<Noise> variation;
        std::optional<PlantLayer> plants;
        std::optional<GroundCoverSettings> groundCover;
        std::optional<CustomObjectLayer> objects;
        bool operator==(const LayerSettings &) const = default;
    };
    QVector<LayerSettings> floorLayers, roofLayers;
    // The layer as Java serializes it (one object stream), kept while the definition is unchanged.
    QByteArray java;
    QBitArray painted;
    bool operator==(const TunnelLayer &) const = default;
};

bool validTunnelLayer(const TunnelLayer &layer);
QByteArray encodeTunnelLayers(const QMap<QString, TunnelLayer> &layers);
QMap<QString, TunnelLayer> decodeTunnelLayers(const QByteArray &bytes, qsizetype cells);

struct AnnotationSettings {
    bool exportAnnotations = false;
    QString font = "SansSerif";
    int size = 18;
    bool operator==(const AnnotationSettings &) const = default;
};

struct UndergroundPockets {
    QString name;
    QString palette;
    std::optional<CustomTerrain> material;
    std::optional<Terrain> terrain;
    std::optional<int> exportIndex;
    int priority = 15;
    QRgb color = 0xffa68362;
    float opacity = 1;
    int frequency = 100;
    int minimum = MinY;
    int maximum = MaxY;
    int scale = 100;
    bool hidden = false;
    bool exportLayer = true;
    bool discrete = false;
    QString description;
    int biome = -1;
    std::optional<int> paletteIndex;
    QByteArray icon;
    QByteArray pattern;
    QByteArray painted;
    bool operator==(const UndergroundPockets &) const = default;
};


struct CombinedLayer {
    struct Component {
        enum class Size : quint8 { Nibble, Byte, Bit, ChunkBit };
        QString id;
        float factor = 1;
        Size size = Size::Nibble;
        bool operator==(const Component &) const = default;
    };
    QString name;
    QString description;
    QString palette;
    QString terrain;
    int biome = -1;
    QRgb color = 0xffa68362;
    float opacity = 1;
    bool hidden = false;
    bool exportLayer = true;
    bool applyTerrainAndBiome = true;
    QVector<Component> components;
    QHash<QPoint, QByteArray> tiles;
    quint8 intensityAt(QPoint point) const;
    void setIntensityAt(QPoint point, quint8 value);
    bool operator==(const CombinedLayer &) const = default;
};

// An object placed by hand at one spot (a native addition: Java WorldPainter has no such feature). It exports block
// for block where it was placed: position is the WorldPainter column (x, Minecraft z), z the height of its origin,
// rotation the quarter turns clockwise and mirror 0 none, 1 in the X axis, 2 in the Y axis, applied before turning.
struct ObjectStamp {
    CustomObject object;
    QPoint position;
    int z = 0;
    int rotation = 0;
    int mirror = 0;
    bool operator==(const ObjectStamp &) const = default;
};

// A Combined Layer preset carries the layer, every custom layer it references and its custom terrain.
struct CombinedLayerPreset {
    QMap<QString, CombinedLayer> combinedLayers;
    QMap<QString, GroundCoverLayer> groundCover;
    QMap<QString, UndergroundPockets> undergroundPockets;
    QMap<Terrain, CustomTerrain> customTerrain;
    QMap<QString, PlantLayer> plantLayers;
    QMap<QString, CustomObjectLayer> objectLayers;
    bool operator==(const CombinedLayerPreset &) const = default;
};

using CustomLayerPreset = std::variant<GroundCoverSettings, UndergroundPockets, CombinedLayerPreset, PlantLayer, CustomObjectLayer, TunnelLayer>;

bool validPlantLayer(const PlantLayer &layer);
bool groundCoverOrder(const GroundCoverSettings &a, const GroundCoverSettings &b);
QString groundCoverDescription(const GroundCoverSettings &settings);
QString undergroundPocketsDescription(const UndergroundPockets &settings);

enum class CavePatchKind { Dripstone, Lush };

struct CaveLayerSettings {
    struct ElevationRange {
        int bottom = std::numeric_limits<int>::min();
        int top = std::numeric_limits<int>::max();
        bool contains(int y) const { return y >= bottom && y <= top; }
        bool operator==(const ElevationRange &) const = default;
    };
    struct Patch {
        ElevationRange elevations;
        CustomTerrain::Variation noise{500, 1, 2.5f, 1};
        bool valid() const;
        bool operator==(const Patch &) const = default;
    };
    int minimumY = std::numeric_limits<int>::min();
    int maximumY = std::numeric_limits<int>::max();
    int waterLevel = std::numeric_limits<int>::min();
    quint8 minimumIntensity = 0;
    bool floodWithLava = false;
    bool surfaceBreaking = false;
    bool leaveWater = true;
    bool glassCeiling = false;
    std::optional<ElevationRange> mushrooms;
    std::optional<ElevationRange> lichen;
    std::optional<Patch> dripstone;
    std::optional<Patch> lush;
    bool operator==(const CaveLayerSettings &) const = default;
};

CaveLayerSettings defaultCaveSettings(Layer layer);
CaveLayerSettings::Patch defaultCavePatch(CavePatchKind kind);

struct FrostSettings {
    enum class Mode : quint8 { Flat, Random, Smooth, SmoothEverywhere };
    Mode mode = Mode::Smooth;
    bool everywhere = false;
    bool underTrees = true;
    bool operator==(const FrostSettings &) const = default;
};

// TreesExporter.TreeLayerSettings of a built-in tree layer.
struct TreeLayerSettings {
    int minimumLevel = 0;
    int maxWaterDepth = 0;
    int treeChance = 1280;
    int mushroomIncidence = 25;
    float mushroomChance = 0;
    int layerStrengthCap = std::numeric_limits<int>::max();
    bool operator==(const TreeLayerSettings &) const = default;
};
// The defaults of DeciduousForest, PineForest, SwampLand or Jungle.
TreeLayerSettings defaultTreeLayerSettings(Layer layer);

struct MapOverlay {
    QString path;
    QPoint origin;
    float scale = 1;
    float opacity = 0.5f;
    bool visible = true;
    bool operator==(const MapOverlay &) const = default;
};

struct DimensionEdges {
    enum class Border : quint8 { None, Void, Water, Lava, Barrier, EndlessVoid, EndlessWater, EndlessLava, EndlessBarrier };
    enum class Boundary : quint8 { None, Bedrock, Barrier };
    Border border = Border::None;
    int width = 2;
    int level = 62;
    Boundary wall = Boundary::None;
    Boundary roof = Boundary::None;
    bool endless() const { return border >= Border::EndlessVoid; }
    bool operator==(const DimensionEdges &) const = default;
};

struct TileFactorySettings {
    enum class Shape : quint8 { Flat, Noise };
    Shape shape = Shape::Noise;
    int baseHeight = 58;
    int waterLevel = 62;
    float range = 20;
    double scale = 1;
    bool beaches = true;
    bool floodWithLava = false;
    Terrain topTerrain = Terrain::Grass;
    qint64 themeRandomSeed = 0;
    bool operator==(const TileFactorySettings &) const = default;
};

// A TransformingHeightMap that WorldPainter wraps around a dimension's tile factory height map when the dimension is
// scaled (scale), rotated (rotation, in float radians as CoordinateTransform uses) or shifted (offset).
struct HeightMapTransform {
    float scaleX = 1, scaleY = 1;
    qint32 offsetX = 0, offsetY = 0;
    float rotation = 0;
    // Translation and rotation copy the wrapped height map's name; scaling leaves the name empty.
    bool copyName = true;
    bool translateOnly() const { return scaleX == 1.0f && scaleY == 1.0f && rotation == 0; }
    // The java.awt.geom.AffineTransform that TransformingHeightMap builds: m00, m10, m01, m11, m02, m12.
    std::array<double, 6> matrix() const;
    bool operator==(const HeightMapTransform &) const = default;
};

// WorldPainter's per-dimension JavaExportSettings: what the post processor and block properties pass do.
struct DimensionExportSettings {
    // JavaExportSettings.FloatMode
    enum class FloatMode : quint8 { Drop, Support, LeaveFloating };
    FloatMode water = FloatMode::Drop, lava = FloatMode::Drop;
    FloatMode sand = FloatMode::LeaveFloating, gravel = FloatMode::LeaveFloating, cement = FloatMode::LeaveFloating;
    bool flowWater = true, flowLava = true;
    bool skyLight = true, blockLight = true, leafDistance = true;
    bool removeFloatingLeaves = false, persistentLeaves = false, removePlants = true;
    bool operator==(const DimensionExportSettings &) const = default;
};

struct World;
// The lowest and highest elevations of a dimension, inclusive: its explicit build limits, or the native default range.
int lowestY(const World &world);
int highestY(const World &world);

struct World {
    QString name;
    qint64 seed = 0;
    int seaLevel = 62;
    QRect bounds;
    QPoint spawn;
    QVector<Cell> cells;
    std::optional<SurfaceSettings> surfaceSettings;
    // Dimension.minHeight (inclusive).
    int heightMapBase = MinY;
    // Dimension.maxHeight (exclusive) when the build limits were chosen explicitly (Change height, or a Java project with
    // limits other than a platform's standard ones). 0: the limits follow the Minecraft version chosen at export.
    int maxHeight = 0;
    std::optional<CaveLayerSettings> cavernSettings;
    std::optional<CaveLayerSettings> chasmSettings;
    std::optional<CaveLayerSettings> caveSettings;
    std::optional<int> ceilingHeight;
    std::optional<float> flatFactoryHeight;
    std::optional<FrostSettings> frostSettings;
    QVector<MapOverlay> overlays;
    bool showOverlays = true;
    DimensionEdges edges;
    std::optional<TileFactorySettings> tileFactory;
    // Transforms added to the tile factory since the project was opened or created, innermost first.
    QVector<HeightMapTransform> factoryTransforms;
    QMap<Terrain, CustomTerrain> customTerrain;
    QMap<QString, GroundCoverLayer> groundCover;
    QMap<QString, UndergroundPockets> undergroundPockets;
    QMap<QString, CombinedLayer> combinedLayers;
    QMap<QString, PlantLayer> plantLayers;
    QMap<QString, CustomObjectLayer> objectLayers;
    QMap<QString, TunnelLayer> tunnelLayers;
    QVector<ObjectStamp> stamps;
    QVector<QPoint> combinedTileOrder;
    std::optional<AnnotationSettings> annotationSettings;
    // Settings of the tree layers in TreeLayers order; none means the layer's defaults.
    std::array<std::optional<TreeLayerSettings>, 4> treeSettings;
    // Dimension.exportSettings; none means the platform defaults.
    std::optional<DimensionExportSettings> exportSettings;

    qsizetype index(QPoint point) const;
    const Cell &at(QPoint point) const;
    Cell &at(QPoint point);
    bool contains(QPoint point) const;
    QString terrainName(Terrain terrain) const;
    QColor terrainColor(Terrain terrain) const;
    bool hasGroundCover(const GroundCoverLayer &layer, QPoint point) const;
    // Paint of a one-bit custom layer (Ground Cover or Plants), or null.
    QBitArray *bitLayerPaint(const QString &id);
    const QBitArray *bitLayerPaint(const QString &id) const;
    bool hasBitLayer(const QString &id, QPoint point) const;
    bool hasCustomLayer(const QString &id) const;
    quint8 pocketIntensity(const UndergroundPockets &pockets, QPoint point) const;
    void setPocketIntensity(UndergroundPockets &pockets, QPoint point, quint8 value) const;
    quint8 objectIntensity(const CustomObjectLayer &layer, QPoint point) const;
    // Paint of an intensity custom layer (Underground Pockets or Custom Objects), or null.
    QByteArray *nibbleLayerPaint(const QString &id);
    const QByteArray *nibbleLayerPaint(const QString &id) const;
    quint8 nibbleIntensity(const QString &id, QPoint point) const;
    void setNibbleIntensity(const QString &id, QPoint point, quint8 value);
    void setObjectIntensity(CustomObjectLayer &layer, QPoint point, quint8 value) const;
    // Dimension.isPopulate: every chunk of the dimension, including border chunks, is left for Minecraft to populate.
    bool populate = false;
    // Dimension.customBiomes, in the stored order; empty when the dimension has none.
    QVector<CustomBiomeEntry> customBiomes;
    QString customBiomeName(Biome biome) const;
};

struct DimensionKey {
    enum class Role : quint8 { Detail, Master, CaveFloor, FloatingFloor };
    int id = 0;
    Role role = Role::Detail;
    bool inverted = false;
    int layer = 0;
    auto operator<=>(const DimensionKey &) const = default;
};

inline constexpr DimensionKey Overworld{};
inline constexpr DimensionKey Nether{.id = 1};
inline constexpr DimensionKey End{.id = 2};

// World2.BorderSettings: the Minecraft world border written to level.dat.
struct WorldBorderSettings {
    int centreX = 0, centreZ = 0, size = 60000000, safeZone = 5, warningBlocks = 5, warningTime = 15;
    int sizeLerpTarget = 60000000, sizeLerpTime = 0;
    float damagePerBlock = 0.2f;
    bool operator==(const WorldBorderSettings &) const = default;
};

// The World2 settings WorldPainter keeps with a project and applies when it exports.
// org.pepsoft.minecraft.SuperflatPreset: the layers bottom up, a legacy biome ID or a biome name, structures with
// their attributes (in the order WorldPainter holds them), and the 1.18 features and lakes flags.
struct SuperflatSettings {
    int biome = -1;
    QString biomeName;
    QVector<std::pair<QString, int>> layers;
    QVector<std::pair<QString, QVector<std::pair<QString, QString>>>> structures;
    bool features = false, lakes = false;
    bool operator==(const SuperflatSettings &) const = default;
};

struct WorldOptions {
    enum class GameType : quint8 { Survival, Creative, Adventure, Hardcore };
    GameType gameType = GameType::Survival;
    int difficulty = 2;  // 0 peaceful, 1 easy, 2 normal, 3 hard
    bool allowCheats = false;
    // The schema project's value (and the native editor's old default): structures stay off unless chosen.
    bool mapFeatures = false;
    bool starterChest = true;
    WorldBorderSettings border;
    // The Overworld's Minecraft generator beyond the painted land (Dimension.generator).
    enum class Generator : quint8 { Default, LargeBiomes, Amplified, Flat, Custom, Buffet, Customized };
    Generator generator = Generator::Default;
    // Flat: the Superflat preset. Custom: the generator name and its settings (an NBT tag, empty for none).
    SuperflatSettings superflat;
    QString customName;
    QByteArray customSettings;
    // The settings tag's own name: jnbt writes a tag under its own name, whatever key holds it.
    QString customSettingsName;
    // World2.dataPacks: files copied into the save's datapacks folder on export.
    QStringList dataPacks;
    // World2.platform: the WorldPainter platform id the world targets (empty: not recorded).
    QString platform;
    bool operator==(const WorldOptions &) const = default;
};

struct Project {
    QMap<DimensionKey, World> dimensions;
    QByteArray legacySource;
    WorldOptions options;
};

struct SelectionCopy {
    bool height = true;
    bool material = true;
    bool fluids = true;
    bool layers = true;
    bool biomes = true;
    bool replaceLayers = true;
    bool annotations = false;
    bool createNewTiles = false;
    bool blendEdges = false;
};

QString dimensionName(DimensionKey key);
SurfaceSettings defaultSurfaceSettings(qint64 seed, DimensionKey key = Overworld);

class Document : public QObject {
    Q_OBJECT
public:
    explicit Document(QObject *parent = nullptr);

    const World &world() const { return world_; }
    bool hasLegacySource() const { return !legacySource_.isEmpty(); }
    const WorldOptions &options() const { return options_; }
    void setOptions(WorldOptions options) { options_ = std::move(options); }
    QUndoStack &history() { return history_; }
    void replace(World world);
    void replace(Project project);
    Project project() const;
    QList<DimensionKey> dimensions() const;
    DimensionKey activeDimension() const { return active_; }
    void setActiveDimension(DimensionKey key);
    void addDimension(DimensionKey key, World world);
    void beginStroke(const Brush &brush, QPointF point, bool inverted, float pressure = 1);
    void moveStroke(QPointF point, float pressure = 1);
    void tickStroke();
    void endStroke();
    void setSpawn(QPoint point);
    void applyBrush(const Brush &brush, QPointF point, bool inverted = false, float pressure = 1);
    // Seeds the random numbers of dithered (Spray Paint) painting, like seeding Java's Math.random().
    void setPaintSeed(qint64 seed) { paintRandom_.setSeed(seed); }
    void resizeWorld(QRect bounds);
    void setOverlays(QVector<MapOverlay> overlays, bool visible);
    void setDimensionEdges(DimensionEdges edges);
    void setUndergroundBiome(std::optional<Biome> biome);
    void setCavePatch(Layer layer, CavePatchKind kind, std::optional<CaveLayerSettings::Patch> patch);
    void setTerrainLayers(std::optional<Terrain> subsurface, bool topFollowsTerrain, bool subsurfaceFollowsTerrain);
    void setCustomTerrain(Terrain slot, std::optional<CustomTerrain> definition);
    void setGroundCover(QString id, std::optional<GroundCoverSettings> settings);
    // Creates, edits (keeping the painted area) or removes a Plants layer as one undoable step.
    void setPlantLayer(QString id, std::optional<PlantLayer> settings);
    void setTunnelLayer(QString id, std::optional<TunnelLayer> settings);
    void setObjectLayer(QString id, std::optional<CustomObjectLayer> settings);
    void setUndergroundPockets(QString id, std::optional<UndergroundPockets> settings);
    void setCombinedLayer(QString id, std::optional<CombinedLayer> settings);
    // Places an object by hand as one undoable edit. The height is the terrain at its origin plus heightOffset.
    void stampObject(CustomObject object, QPoint position, int rotation, int mirror, int heightOffset = 0);
    void removeStamps(QRect area);
    // Replaces the active dimension's whole state as one undoable edit.
    void replaceWorld(World world, QString label);
    QRect applyCombinedLayer(const QString &id, std::optional<qint64> seed = {});
    void setAnnotationSettings(AnnotationSettings settings);
    // Dimension.transform for rotations and shifts: rotates the active dimension clockwise by 0, 90, 180 or 270 degrees
    // around the origin, then moves it by whole tiles (east, south). Like WorldPainter, shifts round down to tiles.
    void transformWorld(int degrees, QPoint shift);
    // Dimension.transform with a scaling transform (World → Scale), by a percentage other than 100.
    void scaleWorld(int percent);
    // World → Change height without retargeting: scale every elevation and water level by a percentage, then shift it.
    // WorldUtils.resizeWorld and ChangeHeightDialog.changePlatform: scale and shift heights, optionally move to new build
    // limits (minimum inclusive, maximum exclusive; the Nether and End stay within 0 and 256) and retarget the world to
    // another WorldPainter platform id.
    void changeHeight(int percent, int translate, bool adjustLayers = false, std::optional<std::pair<int, int>> limits = {},
                      const QString &platform = {});
    World scaledWorld(int percent) const;
    World factoryWorld(QRect bounds, std::optional<HeightMapTransform> extra = {}) const;
    // Replaces the settings of a built-in tree layer; none restores the layer's defaults.
    void setTreeLayerSettings(Layer layer, std::optional<TreeLayerSettings> settings);
    // The active dimension's export settings (WorldPainter's Dimension.exportSettings); none means the defaults.
    void setDimensionExportSettings(std::optional<DimensionExportSettings> settings);
    void setDimensionPopulate(bool populate);
    void importGroundCoverPresets(QMap<QString, GroundCoverSettings> presets);
    void importLayerPresets(QMap<QString, CustomLayerPreset> presets);
    QList<Terrain> importCustomTerrains(QVector<CustomTerrain> definitions, bool duplicateIdentities);
    bool usesTerrain(Terrain terrain) const;
    void setSelection(bool selected);
    QRect selectionBounds() const;
    bool copySelection(QPoint destination, const SelectionCopy &options = {});
    void paintText(QPoint topLeft, const QImage &image, const Brush &paint, AnnotationSettings settings);

signals:
    void reset();
    void changed(QRect area);
    void spawnChanged();
    void dimensionsChanged();
    void overlaysChanged();
    void customTerrainChanged();
    void customLayersChanged();

private:
    friend class StrokeCommand;
    friend class StampsCommand;
    friend class SpawnCommand;
    friend class ResizeCommand;
    friend class AddDimensionCommand;
    friend class OverlayCommand;
    friend class DimensionEdgesCommand;
    friend class SurfaceSettingsCommand;
    friend class CaveSettingsCommand;
    friend class AnnotationSettingsCommand;
    friend class CustomTerrainCommand;
    template <typename Layer> friend class CustomLayerCommand;
    friend class SelectionCommand;
    void applyStamp(QPointF point);
    // AbstractPaint.apply or remove of a terrain, biome or one-bit paint (Spray Paint dithers, the Pencil does not).
    void paintPoint(QPoint center, float dynamicLevel);
    // DimensionPainter.drawLine for the Pencil.
    void paintLine(QPoint from, QPoint to);
    bool discretePaint() const;
    World resizedWorld(QRect bounds, const QSet<QPoint> &newTiles = {}) const;
    QSet<QPoint> missingSelectionTiles(QRect selection, QPoint offset) const;
    float filterStrength(QPoint point, float strength) const;
    void flood(QPoint point);
    void paintRiver(QPoint point);
    void fillArea(QPoint point);
    void paintPixel(QPoint point, Cell &cell, const Brush &paint, bool erase, QRect &dirty);
    void erode(QPoint point);
    void raisePyramid(QPoint point, bool rotated);
    void changeCell(QPoint point, const Cell &next, QRect &dirty);
    void changeGroundCover(const QString &id, QPoint point, bool painted, QRect &dirty);
    void changeUndergroundPockets(const QString &id, QPoint point, quint8 value, QRect &dirty);
    void changeCombinedLayer(const QString &id, QPoint point, quint8 value, QRect &dirty);
    World &worldFor(DimensionKey key);

    World world_;
    QMap<DimensionKey, World> inactive_;
    DimensionKey active_;
    QUndoStack history_;
    Brush brush_;
    std::unordered_map<qsizetype, Cell> original_;
    QMap<QString, QBitArray> originalGroundCover_;
    QMap<QString, QByteArray> originalUndergroundPockets_;
    QMap<QString, QHash<QPoint, QByteArray>> originalCombinedLayers_;
    QPointF lastStamp_;
    QRect strokeBounds_;
    float flattenHeight_ = 64;
    float riverDepth_ = -1;
    qint16 riverLevel_ = 0;
    bool riverLava_ = false;
    float pressure_ = 1;
    JavaRandom erosionRandom_{0};
    // Stands in for the Math.random() that WorldPainter's dithered paints draw from.
    JavaRandom paintRandom_{qint64(QRandomGenerator::global()->generate64())};
    QPoint pencilLast_;
    QByteArray legacySource_;
    WorldOptions options_;
    bool stroking_ = false;
    bool inverted_ = false;
};

bool usesTimedBrush(Tool tool);
bool isSquareBrush(BrushShape shape);
const char *name(BrushShape shape);
const char *name(Tool tool);
const char *name(Terrain terrain);
const char *name(Biome biome);
const char *name(Layer layer);
QColor color(Terrain terrain);
QColor color(Biome biome);
QColor color(Layer layer);
QColor annotationColor(int value);
const char *annotationColorName(int value);
inline int annotationWoolData(int value) { return value - (value < 8 ? 1 : 0); }
bool hasLayer(const Cell &cell, Layer layer);
World generate(QString name, QRect bounds, qint64 seed, int seaLevel, Landscape landscape);
World readHeightMap(const QString &path, QString name, int minY, int maxY, int seaLevel);
void writeHeightMap(const World &world, const QString &path);
World readProject(const QString &path);
void writeProject(const World &world, const QString &path);
Project readWorkspace(const QString &path);
void writeWorkspace(const Project &project, const QString &path);
quint32 locationHash(int x, int z, quint64 seed);

} // namespace wp
