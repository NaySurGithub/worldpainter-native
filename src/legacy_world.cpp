#include "legacy_world.h"
#include "plants.h"
#include "custom_objects.h"
#include "custom_terrain.h"
#include "java_project.h"
#include "java_serialization.h"
#include "nbt.h"

#include <QFile>
#include <QSaveFile>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <atomic>
#include <thread>
#include <bit>
#include <cmath>
#include <set>
#include <stdexcept>
#include <tuple>

namespace wp {
namespace {
using java::Object;
constexpr int TileSize = 128;
constexpr int TileArea = TileSize * TileSize;

void require(bool condition, const char *description) {
    if (!condition) { throw std::runtime_error(description); }
}

const Object *findWorld(const java::Stream &stream) {
    for (const auto *root : stream.roots) {
        if (root && (root->is("org.pepsoft.worldpainter.World2") || root->is("org.pepsoft.worldpainter.World"))) {
            return root;
        }
    }
    throw std::runtime_error("The file contains no WorldPainter world.");
}

QMap<DimensionKey, const Object *> findDimensions(const Object &root) {
    if (root.is("org.pepsoft.worldpainter.World")) { return {{Overworld, &root}}; }
    const auto *dimensions = root.get("dimensionsByAnchor");
    if (!dimensions || dimensions->children.empty()) { dimensions = root.get("dimensions"); }
    QMap<DimensionKey, const Object *> found;
    if (!dimensions) { return found; }
    for (const auto *dimension : dimensions->children) {
        if (!dimension || !dimension->is("org.pepsoft.worldpainter.Dimension")) { continue; }
        const auto *anchor = dimension->get("anchor");
        DimensionKey key;
        key.id = anchor ? anchor->number("dim") : dimension->number("dim");
        if (anchor) {
            key.inverted = anchor->number("invert");
            key.layer = anchor->number("id");
            if (const auto *role = anchor->get("role")) {
                if (role->text == "MASTER") { key.role = DimensionKey::Role::Master; }
                else if (role->text == "CAVE_FLOOR") { key.role = DimensionKey::Role::CaveFloor; }
                else if (role->text == "FLOATING_FLOOR") { key.role = DimensionKey::Role::FloatingFloor; }
                else if (role->text != "DETAIL") { continue; }
            }
        }
        found.insert(key, dimension);
    }
    return found;
}

Terrain convertTerrain(int ordinal, bool &converted) {
    const auto custom = std::find(std::begin(JavaCustomTerrainIds), std::end(JavaCustomTerrainIds), ordinal);
    if (custom != std::end(JavaCustomTerrainIds)) {
        return Terrain(int(Terrain::CustomFirst) + (custom - std::begin(JavaCustomTerrainIds)));
    }
    const auto builtin = std::find(std::begin(JavaTerrainIds), std::end(JavaTerrainIds), ordinal);
    if (builtin != std::end(JavaTerrainIds)) { return builtinTerrain(int(builtin - std::begin(JavaTerrainIds))); }
    converted = true;
    return Terrain::Grass;
}

Biome convertBiome(int value, bool &converted) {
    if (value == 255) { return Biome::Plains; }
    // Every id below 255 has a native value; the ones WorldPainter does not know are custom biomes (Dimension.customBiomes).
    if (const auto known = biomeForJavaId(value)) { return *known; }
    converted = true;
    return Biome::Plains;
}

} // namespace

TerrainMaterial readJavaMaterial(const java::Object &material) {
    const int block = material.number("blockType", -1), data = material.number("data");
    const auto *identity = material.get("identity");
    const auto *id = identity ? identity->get("name") : material.get("name");
    if (!id && block >= 0) { return legacyTerrainMaterial(block, data); }
    TerrainMaterial result{id ? id->text : QString{}, {}, block, data};
    const auto *properties = identity ? identity->get("properties") : material.get("properties");
    if (properties) {
        const auto append = [&](const Object *key, const Object *value) {
            if (key && value && key->kind == Object::Kind::String && value->kind == Object::Kind::String) {
                if (!result.properties.contains(key->text)) { result.propertyOrder.append(key->text); }
                result.properties.insert(key->text, value->text);
            }
        };
        if (const auto *keys = properties->get("keys"); keys && properties->get("values")) {
            const auto &values = properties->get("values")->children;
            for (std::size_t i = 0; i < std::min(keys->children.size(), values.size()); ++i) { append(keys->children[i], values[i]); }
        } else {
            for (std::size_t i = 1; i < properties->children.size(); i += 2) {
                append(properties->children[i - 1], properties->children[i]);
            }
        }
    }
    // Material.readResolve: a material with an identity is Material.get(identity), which picks the legacy block ID and
    // data value itself.
    if (identity && !result.id.isEmpty()) {
        auto order = result.propertyOrder;
        result = resolveTerrainMaterial(result.id, result.properties);
        result.propertyOrder = std::move(order);
    }
    return result;
}

namespace {

std::optional<CustomTerrain> decodeMixedMaterial(const Object &definition) {
    if (!definition.is("org.pepsoft.worldpainter.MixedMaterial")) { return std::nullopt; }
    const auto *rows = definition.get("rows");
    if (!rows || rows->children.size() > 1024) { return std::nullopt; }
    CustomTerrain terrain;
    if (const auto *name = definition.get("name")) { terrain.name = name->text; }
    if (const auto *id = definition.get("id")) {
        QByteArray bytes(16, Qt::Uninitialized);
        qToBigEndian(id->number("mostSigBits"), bytes.data());
        qToBigEndian(id->number("leastSigBits"), bytes.data() + 8);
        terrain.identity = QUuid::fromRfc4122(bytes);
    }
    if (const auto *mode = definition.get("mode")) {
        if (mode->text == "NOISE") { terrain.mode = CustomTerrain::Mode::Noise; }
        else if (mode->text == "BLOBS") { terrain.mode = CustomTerrain::Mode::Blobs; }
        else if (mode->text == "LAYERED") { terrain.mode = CustomTerrain::Mode::Layered; }
        else if (mode->text != "SIMPLE") { return std::nullopt; }
    } else if (rows->children.size() > 1) {
        terrain.mode = definition.number("noise") ? CustomTerrain::Mode::Noise : CustomTerrain::Mode::Blobs;
    }
    const int biome = definition.number("biome", -1);
    if (biome >= 0) {
        const auto known = std::find(std::begin(JavaBiomeIds), std::end(JavaBiomeIds), biome);
        if (known == std::end(JavaBiomeIds)) { terrain.javaBiomeId = biome; }
        else { terrain.biome = Biome(known - std::begin(JavaBiomeIds)); }
    }
    if (const auto *color = definition.get("colour")) { terrain.color = QRgb(color->number("value")); }
    terrain.scale = std::bit_cast<float>(quint32(definition.number("scale", 0x3f800000)));
    terrain.repeat = definition.number("repeat");
    terrain.xSlope = std::bit_cast<double>(quint64(definition.number("layerXSlope")));
    terrain.zSlope = std::bit_cast<double>(quint64(definition.number("layerYSlope")));
    if (const auto *variation = definition.get("variation")) {
        terrain.variation = CustomTerrain::Variation{int(variation->number("range")), int(variation->number("roughness")),
            std::bit_cast<float>(quint32(variation->number("scale", 0x3f800000))), variation->number("seed")};
    }
    for (const auto *row : rows->children) {
        const auto *material = row ? row->get("material") : nullptr;
        if (!material) { return std::nullopt; }
        terrain.rows.append({readJavaMaterial(*material), int(row->number("occurrence")),
            std::bit_cast<float>(quint32(row->number("scale", 0x3f800000)))});
    }
    if (!validCustomTerrain(terrain)) { return std::nullopt; }
    return terrain;
}

static QMap<Terrain, CustomTerrain> customTerrain(const Object &root, bool &converted) {
    const auto *mixed = root.get("mixedMaterials");
    const auto *legacy = root.get("customMaterials");
    QMap<Terrain, CustomTerrain> result;
    for (int i = 0; i < CustomTerrainCount; ++i) {
        const auto *definition = mixed && i < std::ssize(mixed->children) ? mixed->children[i] : nullptr;
        std::optional<CustomTerrain> terrain;
        if (definition) {
            terrain = decodeMixedMaterial(*definition);
        } else if (legacy && i < std::ssize(legacy->children) && legacy->children[i]) {
            auto material = readJavaMaterial(*legacy->children[i]);
            terrain.emplace(CustomTerrain{.name = material.id, .rows = {{std::move(material)}}});
        } else {
            continue;
        }
        if (terrain && validCustomTerrain(*terrain)) { result.insert(Terrain(int(Terrain::CustomFirst) + i), std::move(*terrain)); }
        else { converted = true; }
    }
    return result;
}

QByteArrayView array(const Object &tile, const QString &name) {
    const auto *value = tile.get(name);
    return value ? value->data : QByteArrayView{};
}

bool isGroundCover(const Object &layer) {
    return layer.is("org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer");
}

QString customLayerId(const Object &layer) {
    if (const auto *id = layer.get("id")) { return id->text; }
    if (const auto *name = layer.get("name")) { return name->text; }
    return {};
}

bool isUndergroundPockets(const Object &layer) {
    return layer.is("org.pepsoft.worldpainter.layers.pockets.UndergroundPocketsLayer");
}

bool isPlantLayer(const Object &layer) {
    return layer.is("org.pepsoft.worldpainter.layers.plants.PlantLayer");
}

std::optional<PlantLayer> readPlantLayer(const Object &layer) {
    PlantLayer result;
    if (const auto *name = layer.get("name")) { result.name = name->text; }
    if (const auto *description = layer.get("description")) { result.description = description->text; }
    if (const auto *palette = layer.get("palette")) { result.palette = palette->text; }
    else { result.palette = QString(); }
    if (const auto *index = layer.get("index")) { result.exportIndex = int(index->number("value")); }
    if (const auto *index = layer.get("paletteIndex")) { result.paletteIndex = int(index->number("value")); }
    // CustomLayer and PlantLayer both declare "version"; the scalars hold the subclass value.
    int plantVersion = int(layer.number("version", 2)), layerVersion = 4;
    for (const auto &[field, value] : layer.shadowScalars) {
        if (field->name == "colour") { result.color = QRgb(value); }
        if (field->name == "version") { layerVersion = int(value); }
    }
    if (layer.scalars.contains("colour")) { result.color = QRgb(layer.number("colour")); }
    result.opacity = layerVersion < 4 ? 1 : std::bit_cast<float>(quint32(layer.number("opacity", 0x3f800000)));
    if (!std::isfinite(result.opacity)) { return std::nullopt; }
    result.biome = layerVersion < 1 ? -1 : int(layer.number("biome", -1));
    result.hidden = layer.number("hide");
    result.exportLayer = layerVersion < 3 || layer.number("export");
    result.discrete = layer.number("discrete");
    result.icon = array(layer, "storedIcon").toByteArray();
    result.pattern = array(layer, "storedPattern").toByteArray();
    result.generateFarmland = layer.number("generateTilledDirt", 1);
    result.onlyOnValidBlocks = plantVersion < 2 || layer.number("onlyOnValidBlocks", 1);
    const auto *settings = layer.get("settings");
    if (!settings) { return std::nullopt; }
    for (const auto *setting : settings->children) {
        if (!setting) { result.plants.push_back(std::nullopt); continue; }
        PlantSetting plant{int(qint16(setting->number("occurrence"))), int(setting->number("growthFrom")), int(setting->number("growthTo"))};
        if (plantVersion < 1) { return std::nullopt; }
        result.plants.push_back(plant);
    }
    while (result.plants.size() < qsizetype(plantCatalog().size())) { result.plants.push_back(std::nullopt); }
    return result;
}

bool isTunnelLayer(const Object &layer) {
    return layer.is("org.pepsoft.worldpainter.layers.tunnel.TunnelLayer");
}

std::optional<GroundCoverSettings> readGroundCover(const Object &layer);

std::optional<TunnelLayer> readTunnelLayer(const Object &layer) {
    TunnelLayer result;
    if (const auto *name = layer.get("name")) { result.name = name->text; }
    if (const auto *description = layer.get("description")) { result.description = description->text; }
    if (const auto *palette = layer.get("palette")) { result.palette = palette->text; }
    else { result.palette = QString(); }
    if (const auto *index = layer.get("index")) { result.exportIndex = int(index->number("value")); }
    if (const auto *index = layer.get("paletteIndex")) { result.paletteIndex = int(index->number("value")); }
    const int layerVersion = int(layer.number("version", 4));
    result.color = QRgb(layer.number("colour", qint64(result.color)));
    result.opacity = layerVersion < 4 ? 1 : std::bit_cast<float>(quint32(layer.number("opacity", 0x3f800000)));
    if (!std::isfinite(result.opacity)) { return std::nullopt; }
    result.biome = layerVersion < 1 ? -1 : int(layer.number("biome", -1));
    result.hidden = layer.number("hide");
    result.exportLayer = layerVersion < 3 || layer.number("export");
    result.discrete = layer.number("discrete");
    result.icon = array(layer, "storedIcon").toByteArray();
    result.pattern = array(layer, "storedPattern").toByteArray();
    const auto mode = [&](const char *field, TunnelLayer::Mode fallback) {
        const auto *value = layer.get(field);
        if (!value) { return std::optional(fallback); }
        static const QStringList names{"FIXED_HEIGHT", "CONSTANT_DEPTH", "INVERTED_DEPTH", "CUSTOM_DIMENSION", "FIXED_HEIGHT_ABOVE_FLOOR"};
        const auto found = names.indexOf(value->text);
        return found < 0 ? std::optional<TunnelLayer::Mode>() : std::optional(TunnelLayer::Mode(found));
    };
    const auto roofMode = mode("roofMode", TunnelLayer::Mode::FixedHeightAboveFloor), floorMode = mode("floorMode", TunnelLayer::Mode::FixedHeight);
    if (!roofMode || !floorMode) { return std::nullopt; }
    result.roofMode = *roofMode;
    result.floorMode = *floorMode;
    const int wpVersion = int(layer.number("wpVersion"));
    result.roofLevel = int(layer.number("roofLevel"));
    result.floorLevel = int(layer.number("floorLevel"));
    result.floorWallDepth = int(layer.number("floorWallDepth"));
    result.roofWallDepth = int(layer.number("roofWallDepth"));
    result.roofMin = int(layer.number("roofMin"));
    result.roofMax = int(layer.number("roofMax"));
    result.floorMin = int(layer.number("floorMin"));
    result.floorMax = int(layer.number("floorMax"));
    result.floodLevel = int(layer.number("floodLevel"));
    if (wpVersion < 1) {
        if (result.roofMin == 0) { result.roofMin = std::numeric_limits<int>::min(); }
        if (result.floorMin == 0) { result.floorMin = std::numeric_limits<int>::min(); }
        if (result.floodLevel == 0) { result.floodLevel = std::numeric_limits<int>::min(); }
    }
    result.stalactites = layer.number("stalactites");
    result.stalagmites = layer.number("stalagmites");
    result.floodWithLava = layer.number("floodWithLava");
    result.removeWater = layer.number("removeWater");
    const auto material = [&](const char *field, std::optional<CustomTerrain> &target) {
        const auto *value = layer.get(field);
        if (!value) { return true; }
        target = decodeMixedMaterial(*value);
        return target.has_value();
    };
    if (!material("floorMaterial", result.floorMaterial) || !material("wallMaterial", result.wallMaterial) ||
        !material("roofMaterial", result.roofMaterial) || !material("fillMaterial", result.fillMaterial)) { return std::nullopt; }
    const auto noise = [&](const char *field) -> std::optional<TunnelLayer::Noise> {
        const auto *value = layer.get(field);
        if (!value) { return std::nullopt; }
        return TunnelLayer::Noise{int(value->number("range")), int(value->number("roughness")),
                                  std::bit_cast<float>(quint32(value->number("scale", 0x3f800000))), value->number("seed")};
    };
    result.floorNoise = noise("floorNoise");
    result.roofNoise = noise("roofNoise");
    result.wallNoise = noise("wallNoise");
    if (const auto *biome = layer.get("tunnelBiome")) { result.tunnelBiome = int(biome->number("value")); }
    if (wpVersion < 3) {
        result.fill = TunnelLayer::Fill::Air;
        result.fillLightLevel = 8;
    } else {
        static const QStringList fills{"CAVE_AIR", "AIR", "LIGHT", "MIXED_MATERIAL"};
        const auto *fill = layer.get("fillMode");
        const auto found = fill ? fills.indexOf(fill->text) : 0;
        if (found < 0) { return std::nullopt; }
        result.fill = TunnelLayer::Fill(found);
        result.fillLightLevel = int(layer.number("fillLightLevel", 8));
    }
    if (const auto *layerMode = layer.get("mode"); layerMode && wpVersion >= 4) { result.floating = layerMode->text == "FLOATING"; }
    if (const auto *floor = layer.get("floorDimensionId")) { result.floorDimensionId = int(floor->number("value")); }
    if (wpVersion < 5) {
        result.bottomEdge = TunnelLayer::Edge::Linear;
        result.biomeHeightAboveGround = 16;
    } else {
        static const QStringList edges{"SHEER", "LINEAR", "SMOOTH", "ROUNDED"};
        const auto *edge = layer.get("bottomEdgeShape");
        const auto found = edge ? edges.indexOf(edge->text) : 2;
        if (found < 0) { return std::nullopt; }
        result.bottomEdge = TunnelLayer::Edge(found);
        result.biomeHeightAboveGround = int(layer.number("biomeHeightAboveGround", 16));
    }
    result.applyBiomesAboveGround = layer.number("applyBiomesAboveGround");
    result.applyBiomesBelowGround = layer.number("applyBiomesBelowGround");
    const auto settings = [&](const Object &entry, const Object *key) -> std::optional<TunnelLayer::LayerSettings> {
        TunnelLayer::LayerSettings result;
        const auto *component = key ? key : entry.get("layer");
        if (!component) { return std::nullopt; }
        result.id = customLayerId(*component);
        if (result.id.isEmpty()) { result.id = component->descriptor ? component->descriptor->text : QString(); }
        result.intensity = int(entry.number("intensity", 50));
        result.minLevel = int(entry.number("minLevel"));
        result.maxLevel = int(entry.number("maxLevel"));
        result.invert = entry.number("invert");
        if (const auto *variation = entry.get("variation")) {
            result.variation = TunnelLayer::Noise{int(variation->number("range")), int(variation->number("roughness")),
                                                  std::bit_cast<float>(quint32(variation->number("scale", 0x3f800000))), variation->number("seed")};
        }
        if (isPlantLayer(*component)) {
            result.plants = readPlantLayer(*component);
            if (!result.plants) { return std::nullopt; }
        } else if (isGroundCover(*component)) {
            result.groundCover = readGroundCover(*component);
            if (!result.groundCover) { return std::nullopt; }
        } else if (isCustomObjectLayer(*component)) {
            result.objects = readCustomObjectLayer(*component);
            if (!result.objects) { return std::nullopt; }
        }
        return result;
    };
    const auto list = [&](const char *field, QVector<TunnelLayer::LayerSettings> &target) {
        const auto *value = layer.get(field);
        if (!value) { return true; }
        const auto *items = value->get("elementData");
        for (const auto *entry : (items ? items : value)->children) {
            if (!entry) { continue; }
            auto parsed = settings(*entry, nullptr);
            if (!parsed) { return false; }
            target.push_back(std::move(*parsed));
        }
        return true;
    };
    if (!list("orderedFloorLayers", result.floorLayers) || !list("orderedRoofLayers", result.roofLayers)) { return std::nullopt; }
    if (const auto *legacy = layer.get("floorLayers"); legacy && wpVersion < 2) {
        for (std::size_t i = 1; i < legacy->children.size(); i += 2) {
            if (!legacy->children[i - 1] || !legacy->children[i]) { continue; }
            auto parsed = settings(*legacy->children[i], legacy->children[i - 1]);
            if (!parsed) { return std::nullopt; }
            result.floorLayers.push_back(std::move(*parsed));
        }
    }
    if (!validTunnelLayer(result)) { return std::nullopt; }
    return result;
}

bool isAnnotationLayer(const Object &layer) {
    return layer.is("org.pepsoft.worldpainter.layers.CustomAnnotationLayer");
}

// CustomAnnotationLayer: the CustomLayer fields only.
std::optional<PlantLayer> readAnnotationLayer(const Object &layer) {
    PlantLayer result{.exportLayer = false, .annotation = true};
    if (const auto *name = layer.get("name")) { result.name = name->text; }
    if (const auto *description = layer.get("description")) { result.description = description->text; }
    if (const auto *palette = layer.get("palette")) { result.palette = palette->text; }
    else { result.palette = QString(); }
    if (const auto *index = layer.get("index")) { result.exportIndex = int(index->number("value")); }
    if (const auto *index = layer.get("paletteIndex")) { result.paletteIndex = int(index->number("value")); }
    if (layer.scalars.contains("colour")) { result.color = QRgb(layer.number("colour")); }
    result.opacity = std::bit_cast<float>(quint32(layer.number("opacity", 0x3f800000)));
    if (!std::isfinite(result.opacity)) { return std::nullopt; }
    result.biome = int(layer.number("biome", -1));
    result.hidden = layer.number("hide");
    result.discrete = layer.number("discrete");
    result.icon = array(layer, "storedIcon").toByteArray();
    result.pattern = array(layer, "storedPattern").toByteArray();
    if (result.name.isEmpty()) { return std::nullopt; }
    return result;
}

bool isCombinedLayer(const Object &layer) {
    return layer.is("org.pepsoft.worldpainter.layers.CombinedLayer");
}

std::optional<UndergroundPockets> readUndergroundPockets(const Object &layer) {
    UndergroundPockets result;
    if (const auto *name = layer.get("name")) { result.name = name->text; }
    if (const auto *mixed = layer.get("mixedMaterial")) {
        result.material = decodeMixedMaterial(*mixed);
    } else if (const auto *legacy = layer.get("material")) {
        auto material = readJavaMaterial(*legacy);
        result.material = CustomTerrain{.name = material.id, .rows = {{std::move(material), 3, 1}}};
    }
    if (const auto *terrain = layer.get("terrain")) {
        for (int i = 0; i < int(Terrain::Count); ++i) {
            if (terrain->text == javaTerrainName(Terrain(i))) { result.terrain = Terrain(i); break; }
        }
    }
    const auto version = layer.number("version");
    if (const auto *palette = layer.get("palette")) { result.palette = palette->text; }
    else if (version < 2) { result.palette = "Custom Layers"; }
    if (const auto *index = layer.get("index")) { result.exportIndex = int(index->number("value")); }
    result.priority = layer.number("priority", 15);
    result.color = QRgb(layer.number("colour", result.color));
    result.opacity = version < 4 ? 1 : std::bit_cast<float>(quint32(layer.number("opacity", 0x3f800000)));
    result.frequency = layer.number("frequency");
    result.minimum = layer.number("minLevel");
    result.maximum = layer.number("maxLevel");
    result.scale = layer.number("scale");
    result.hidden = layer.number("hide");
    result.exportLayer = version < 3 || layer.number("export");
    result.discrete = layer.number("discrete");
    result.biome = version < 1 ? -1 : int(layer.number("biome", -1));
    if (const auto *index = layer.get("paletteIndex")) { result.paletteIndex = int(index->number("value")); }
    result.icon = array(layer, "storedIcon").toByteArray();
    result.pattern = array(layer, "storedPattern").toByteArray();
    if (const auto *description = layer.get("description"); description && description->text != undergroundPocketsDescription(result)) {
        result.description = description->text;
    }
    return validUndergroundPockets(result) ? std::optional(std::move(result)) : std::nullopt;
}

std::optional<GroundCoverSettings> readGroundCover(const Object &layer) {
    GroundCoverSettings result;
    if (const auto *name = layer.get("name")) { result.name = name->text; }
    if (const auto *material = layer.get("mixedMaterial")) {
        auto decoded = decodeMixedMaterial(*material);
        if (!decoded) { return std::nullopt; }
        result.material = std::move(*decoded);
    } else if (const auto *material = layer.get("material")) {
        auto decoded = readJavaMaterial(*material);
        result.material = CustomTerrain{.name = decoded.id, .rows = {{std::move(decoded), 3, 1}}};
    } else {
        return std::nullopt;
    }
    const auto version = layer.number("version");
    if (const auto *palette = layer.get("palette")) { result.palette = palette->text; }
    else if (version >= 2) { result.palette = QString{}; }
    if (const auto *index = layer.get("index")) { result.exportIndex = int(index->number("value")); }
    result.priority = layer.number("priority", 30);
    const auto legacyColor = layer.number("colour");
    if (legacyColor) { result.color = QRgb(legacyColor); }
    else {
        for (const auto &[field, value] : layer.shadowScalars) {
            if (field->name == "colour") { result.color = QRgb(value); break; }
        }
    }
    result.opacity = version < 4 ? 1 : std::bit_cast<float>(quint32(layer.number("opacity", 0x3f800000)));
    result.biome = version < 1 ? -1 : int(layer.number("biome", -1));
    result.discrete = layer.number("discrete");
    if (const auto *index = layer.get("paletteIndex")) { result.paletteIndex = int(index->number("value")); }
    result.icon = array(layer, "storedIcon").toByteArray();
    result.pattern = array(layer, "storedPattern").toByteArray();
    result.hidden = layer.number("hide");
    result.exportLayer = version < 3 || layer.number("export");
    result.thickness = layer.number("thickness", 1);
    if (result.thickness == 0) { result.thickness = 1; }
    if (const auto *edge = layer.get("edgeShape")) {
        result.edgeWidth = layer.number("edgeWidth", 1);
        if (edge->text == "LINEAR") { result.edge = GroundCoverSettings::Edge::Linear; }
        else if (edge->text == "SMOOTH") { result.edge = GroundCoverSettings::Edge::Smooth; }
        else if (edge->text == "ROUNDED") { result.edge = GroundCoverSettings::Edge::Rounded; }
        else if (edge->text != "SHEER") { return std::nullopt; }
    } else if (result.thickness != 1) {
        result.edge = GroundCoverSettings::Edge::Rounded;
    }
    if (const auto *anchor = layer.get("layerAnchor")) {
        if (anchor->text == "TOP_OF_LAYER") { result.anchor = GroundCoverSettings::Anchor::Top; }
        else if (anchor->text == "TERRAIN") { result.anchor = GroundCoverSettings::Anchor::Terrain; }
        else if (anchor->text == "BEDROCK") { result.anchor = GroundCoverSettings::Anchor::Bedrock; }
        else { return std::nullopt; }
    } else {
        result.anchor = GroundCoverSettings::Anchor::Bedrock;
    }
    result.smooth = layer.number("smooth");
    if (const auto *description = layer.get("description"); description && description->text != groundCoverDescription(result)) {
        result.description = description->text;
    }
    if (const auto *variation = layer.get("noiseSettings")) {
        result.variation = CustomTerrain::Variation{int(variation->number("range")), int(variation->number("roughness")),
            std::bit_cast<float>(quint32(variation->number("scale", 0x3f800000))), variation->number("seed")};
    }
    if (!validGroundCover(result)) { return std::nullopt; }
    return result;
}

// The Java classes of the tree layers in TreeLayers order.
const std::array<QString, 4> JavaTreeLayerClasses{"DeciduousForest", "PineForest", "SwampLand", "Jungle"};

int javaTreeLayerIndex(const QString &simpleName) {
    for (int i = 0; i < int(JavaTreeLayerClasses.size()); ++i) {
        if (simpleName == JavaTreeLayerClasses[i]) { return i; }
    }
    return -1;
}

struct Masks {
    QByteArrayView lava, frost, empty, absent, biomes, resources, caverns, chasms, caves;
    QByteArrayView selectedBlocks, selectedChunks, readOnly, populate, absentBlocks, annotations;
    // The tree layers in TreeLayers order: DeciduousForest, PineForest, SwampLand and Jungle.
    std::array<QByteArrayView, 4> forests;
    QMap<QString, std::pair<const Object *, QByteArrayView>> groundCover;
    QMap<QString, std::pair<const Object *, QByteArrayView>> undergroundPockets;
    QMap<QString, std::pair<const Object *, QByteArrayView>> combined;
    QMap<QString, std::pair<const Object *, QByteArrayView>> objects;
};

Masks layers(const Object &tile, bool &converted) {
    Masks masks;
    for (const char *name : {"bitLayerData", "layerData"}) {
        const auto *map = tile.get(QString::fromLatin1(name));
        if (!map) { continue; }
        const auto &items = map->children;
        for (std::size_t i = 1; i < items.size(); i += 2) {
            const auto *key = items[i - 1];
            const auto *value = items[i];
            if (!key || !key->descriptor || !value) { continue; }
            const auto layer = key->descriptor->text.section('.', -1);
            if (layer == "FloodWithLava") { masks.lava = array(*value, "bits"); }
            else if (layer == "Frost") { masks.frost = array(*value, "bits"); }
            else if (layer == "Void") { masks.empty = array(*value, "bits"); }
            else if (layer == "NotPresent") { masks.absent = array(*value, "bits"); }
            else if (layer == "NotPresentBlock") { masks.absentBlocks = array(*value, "bits"); }
            else if (layer == "SelectionBlock") { masks.selectedBlocks = array(*value, "bits"); }
            else if (layer == "SelectionChunk") { masks.selectedChunks = array(*value, "bits"); }
            else if (layer == "ReadOnly") { masks.readOnly = array(*value, "bits"); }
            else if (layer == "Populate") { masks.populate = array(*value, "bits"); }
            else if (layer == "Biome") { masks.biomes = value->data; }
            else if (layer == "Resources") { masks.resources = value->data; }
            else if (layer == "Caverns") { masks.caverns = value->data; }
            else if (layer == "Chasms") { masks.chasms = value->data; }
            else if (layer == "Caves") { masks.caves = value->data; }
            else if (layer == "Annotations") { masks.annotations = value->data; }
            else if (const int tree = javaTreeLayerIndex(layer); tree >= 0) { masks.forests[tree] = value->data; } else if (isGroundCover(*key) || isPlantLayer(*key) || isAnnotationLayer(*key) || isTunnelLayer(*key)) {
                masks.groundCover.insert(customLayerId(*key), {key, array(*value, "bits")});
            } else if (isUndergroundPockets(*key)) {
                masks.undergroundPockets.insert(customLayerId(*key), {key, value->data});
            } else if (isCombinedLayer(*key)) {
                masks.combined.insert(customLayerId(*key), {key, value->data});
            } else if (isCustomObjectLayer(*key)) {
                masks.objects.insert(customLayerId(*key), {key, value->data});
            } else {
                converted = true;
            }
        }
    }
    return masks;
}

bool bit(QByteArrayView data, int index) {
    const int word = index / 64;
    return (word + 1) * 8 <= data.size() &&
        (qFromBigEndian<quint64>(data.constData() + word * 8) & (1ULL << (index % 64)));
}
quint8 nibble(QByteArrayView data, int index) {
    return index / 2 < data.size() ? (quint8(data[index / 2]) >> ((index % 2) * 4)) & 15 : 0;
}

static SurfaceSettings surfaceSettings(const Object &dimension) {
    SurfaceSettings settings;
    settings.terrainSeed = dimension.number("seed");
    settings.minimumTopDepth = std::clamp<qint64>(dimension.number("topLayerMinDepth", 3), 0, 2048);
    settings.topDepthVariation = std::clamp<qint64>(dimension.number("topLayerVariation", 4), 0, 2048);
    settings.coverSteepTerrain = dimension.number("coverSteepTerrain", 1);
    settings.bottomless = dimension.number("bottomless");
    if (const auto *anchor = dimension.get("topLayerAnchor")) { settings.topLayersFollowTerrain = anchor->text == "TERRAIN"; }
    if (const auto *anchor = dimension.get("subsurfaceLayerAnchor")) { settings.subsurfaceLayersFollowTerrain = anchor->text == "TERRAIN"; }
    if (const auto *biome = dimension.get("undergroundBiome")) {
        bool converted = false;
        const auto value = convertBiome(int(biome->number("value", 255)), converted);
        if (!converted) { settings.undergroundBiome = value; }
    }
    if (const auto *terrain = dimension.get("subsurfaceMaterial")) {
        for (int i = 0; i < int(std::size(JavaTerrainNames)); ++i) {
            if (terrain->text == QLatin1String(JavaTerrainNames[i])) { settings.subsurface = builtinTerrain(i); break; }
        }
        if (terrain->text.startsWith("CUSTOM_")) {
            const int index = terrain->text.sliced(7).toInt() - 1;
            if (index >= 0 && index < CustomTerrainCount) { settings.subsurface = Terrain(int(Terrain::CustomFirst) + index); }
        }
    }
    const auto *layers = dimension.get("layerSettings");
    if (!layers) { return settings; }
    for (std::size_t i = 1; i < layers->children.size(); i += 2) {
        const auto *key = layers->children[i - 1];
        const auto *value = layers->children[i];
        if (!key || !value || !key->is("org.pepsoft.worldpainter.layers.Resources")) { continue; }
        settings.resourceMinimum = std::clamp<qint64>(value->number("minimumLevel"), 0, 15);
        const auto *deposits = value->get("settings");
        if (!deposits) { continue; }
        for (std::size_t entry = 1; entry < deposits->children.size(); entry += 2) {
            const auto *configuration = deposits->children[entry];
            if (!configuration) { continue; }
            const auto *material = configuration->get("material");
            if (!material) { material = deposits->children[entry - 1]; }
            const auto *identity = material ? material->get("identity") : nullptr;
            const auto *name = identity ? identity->get("name") : nullptr;
            if (!name && material) { name = material->get("name"); }
            if (name && !name->text.isEmpty()) {
                settings.deposits.push_back({name->text, int(configuration->number("minLevel")),
                    int(configuration->number("maxLevel")), int(std::clamp<qint64>(configuration->number("chance"), 0, 1000)),
                    configuration->number("seedOffset")});
            }
        }
        break;
    }
    return settings;
}

static const Object *layerSettingsOf(const Object &dimension, const QString &type) {
    const auto *layers = dimension.get("layerSettings");
    if (!layers) { return nullptr; }
    for (std::size_t i = 1; i < layers->children.size(); i += 2) {
        const auto *key = layers->children[i - 1];
        const auto *value = layers->children[i];
        if (key && value && key->is(type)) { return value; }
    }
    return nullptr;
}

static std::optional<CaveLayerSettings> caveLayerSettings(const Object &dimension, Layer layer) {
    const auto type = QStringLiteral("org.pepsoft.worldpainter.layers.") + QString::fromLatin1(name(layer));
    if (const auto *value = layerSettingsOf(dimension, type)) {
        const auto minimum = QString::fromLatin1(name(layer)).toLower() + "EverywhereLevel";
        const CaveLayerSettings defaults;
        CaveLayerSettings settings{.minimumY = int(value->number("minimumLevel", defaults.minimumY)),
            .maximumY = int(value->number("maximumLevel", defaults.maximumY)),
            .waterLevel = int(value->number("waterLevel", defaults.waterLevel)),
            .minimumIntensity = quint8(std::clamp<qint64>(value->number(minimum), 0, 15)),
            .floodWithLava = bool(value->number("floodWithLava")), .surfaceBreaking = bool(value->number("surfaceBreaking", layer == Layer::Caves)),
            .leaveWater = bool(value->number("leaveWater", 1)), .glassCeiling = bool(value->number("glassCeiling"))};
        const auto *decoration = value->get("decorationSettings");
        const auto *enabled = decoration ? decoration->get("enabledDecorations") : nullptr;
        if (enabled) {
            const auto *noiseSettings = decoration->get("noiseSettingsMap");
            for (std::size_t i = 1; i < enabled->children.size(); i += 2) {
                const auto *name = enabled->children[i - 1];
                const auto *limit = enabled->children[i];
                if (!name) { continue; }
                CaveLayerSettings::ElevationRange range;
                if (limit && limit->data.size() == 8) {
                    range.bottom = qFromBigEndian<qint32>(limit->data.data());
                    range.top = std::max(range.bottom, qFromBigEndian<qint32>(limit->data.data() + 4));
                }
                if (name->text == "BROWN_MUSHROOM") { settings.mushrooms = range; }
                if (name->text == "GLOW_LICHEN") { settings.lichen = range; }
                const bool lush = name->text == "LUSH_CAVE_PATCHES";
                if (lush || name->text == "DRIPSTONE_CAVE_PATCHES") {
                    auto patch = defaultCavePatch(lush ? CavePatchKind::Lush : CavePatchKind::Dripstone);
                    patch.elevations = range;
                    if (noiseSettings) {
                        for (std::size_t j = 1; j < noiseSettings->children.size(); j += 2) {
                            const auto *key = noiseSettings->children[j - 1];
                            const auto *noise = noiseSettings->children[j];
                            if (!key || key->text != name->text || !noise) { continue; }
                            patch.noise.range = int(noise->number("range", patch.noise.range));
                            patch.noise.roughness = int(noise->number("roughness", patch.noise.roughness));
                            patch.noise.scale = std::bit_cast<float>(quint32(noise->number("scale", std::bit_cast<quint32>(patch.noise.scale))));
                            patch.noise.seed = noise->number("seed", patch.noise.seed);
                            break;
                        }
                    }
                    if (patch.valid()) { (lush ? settings.lush : settings.dripstone) = patch; }
                }
            }
        } else if (!decoration) {
            settings.mushrooms.emplace();
        }
        return settings;
    }
    return std::nullopt;
}



} // namespace

struct SurfaceTile { QPoint origin; const Object *tile; };
struct Surface {
    const Object *root = nullptr;
    const Object *dimension = nullptr;
    DimensionKey key;
    QRect bounds;
    std::vector<SurfaceTile> tiles;
};

static Surface surfaceOf(const Object &root, DimensionKey key, const Object *dimension) {
    Surface result{.root = &root, .dimension = dimension, .key = key};
    require(result.dimension, "The WorldPainter file has no editable Overworld detail dimension.");
    const auto *map = result.dimension->get("tiles");
    require(map, "The WorldPainter surface has no tile map.");
    std::set<std::pair<int, int>> used;
    for (const auto *tile : map->children) {
        if (!tile || !tile->is("org.pepsoft.worldpainter.Tile")) { continue; }
        const auto x = tile->number("x");
        const auto z = tile->number("y");
        require(x >= -234375 && x < 234375 && z >= -234375 && z < 234375,
                "A WorldPainter tile is beyond the Minecraft world border.");
        if (!used.emplace(x, z).second) { continue; }
        const QPoint origin(int(x * TileSize), int(z * TileSize));
        result.tiles.push_back({origin, tile});
        result.bounds |= QRect(origin, QSize(TileSize, TileSize));
        require(result.bounds.width() <= MaxExtent && result.bounds.height() <= MaxExtent,
                "This WorldPainter world exceeds the 4096-block import extent.");
    }
    require(!result.tiles.empty(), "The WorldPainter surface contains no readable tiles.");
    return result;
}

class CustomLayerReader {
public:
    CustomLayerReader(World &world, bool &converted) : world_(world), converted_(converted) {}
    void addGroundCover(const Object &definition, const QString &id) {
        if (world_.groundCover.contains(id)) { return; }
        const auto settings = readGroundCover(definition);
        if (settings && !id.isEmpty()) { world_.groundCover.insert(id, GroundCoverLayer{*settings}); }
        else { converted_ = true; }
    }
    void addPockets(const Object &definition, const QString &id) {
        if (world_.undergroundPockets.contains(id)) { return; }
        auto pockets = readUndergroundPockets(definition);
        if (pockets && !id.isEmpty()) { world_.undergroundPockets.insert(id, std::move(*pockets)); }
        else { converted_ = true; }
    }
    void addPlants(const Object &definition, const QString &id) {
        if (world_.plantLayers.contains(id)) { return; }
        auto plants = readPlantLayer(definition);
        if (plants && !id.isEmpty()) { world_.plantLayers.insert(id, std::move(*plants)); }
        else { converted_ = true; }
    }
    void addTunnel(const Object &definition, const QString &id) {
        if (world_.tunnelLayers.contains(id)) { return; }
        auto tunnel = readTunnelLayer(definition);
        if (tunnel && !id.isEmpty()) {
            tunnel->java = reserializeJavaLayer(definition);
            world_.tunnelLayers.insert(id, std::move(*tunnel));
        }
        else { converted_ = true; }
    }
    void addObjects(const Object &definition, const QString &id) {
        if (world_.objectLayers.contains(id)) { return; }
        auto objects = readCustomObjectLayer(definition);
        if (objects && !id.isEmpty()) {
            objects->java = reserializeJavaLayer(definition);
            world_.objectLayers.insert(id, std::move(*objects));
        }
        else { converted_ = true; }
    }
    void addLayer(const Object &definition) {
        const auto id = customLayerId(definition);
        if (isCustomObjectLayer(definition)) { addObjects(definition, id); }
        else if (isPlantLayer(definition)) { addPlants(definition, id); }
        else if (isAnnotationLayer(definition)) {
            if (world_.plantLayers.contains(id)) { return; }
            auto notes = readAnnotationLayer(definition);
            if (notes && !id.isEmpty()) { world_.plantLayers.insert(id, std::move(*notes)); }
            else { converted_ = true; }
        }
        else if (isTunnelLayer(definition)) { addTunnel(definition, id); }
        else if (isGroundCover(definition)) { addGroundCover(definition, id); }
        else if (isUndergroundPockets(definition)) { addPockets(definition, id); }
        else if (isCombinedLayer(definition) && !world_.combinedLayers.contains(id)) {
            CombinedLayer combined;
            if (const auto *name = definition.get("name")) { combined.name = name->text; }
            if (const auto *description = definition.get("description")) { combined.description = description->text; }
            if (const auto *palette = definition.get("palette")) { combined.palette = palette->text; }
            if (const auto *terrain = definition.get("terrain")) { combined.terrain = terrain->text; }
            combined.biome = int(definition.number("biome", -1));
            combined.color = QRgb(definition.number("colour", combined.color));
            const auto opacity = std::bit_cast<float>(quint32(definition.number("opacity", 0x3f800000)));
            if (std::isfinite(opacity)) { combined.opacity = std::clamp(opacity, 0.f, 1.f); }
            combined.hidden = definition.number("hide");
            combined.exportLayer = definition.number("export", 1);
            combined.applyTerrainAndBiome = definition.number("applyTerrainAndBiomeOnExport", 1);
            const auto *components = definition.get("layers");
            const auto *factors = definition.get("factors");
            QMap<QString, float> weights;
            if (factors) {
                for (std::size_t i = 1; i < factors->children.size(); i += 2) {
                    const auto *key = factors->children[i - 1];
                    const auto *value = factors->children[i];
                    if (key && value) { weights.insert(customLayerId(*key), std::bit_cast<float>(quint32(value->number("value")))); }
                }
            }
            if (components) {
                for (const auto *component : components->children) {
                    if (component) {
                        const auto componentId = customLayerId(*component);
                        const float weight = weights.value(componentId, 1);
                        if (!std::isfinite(weight)) { converted_ = true; continue; }
                        using Size = CombinedLayer::Component::Size;
                        auto size = Size::Nibble;
                        if (const auto *value = component->get("dataSize")) {
                            if (value->text == "BIT") { size = Size::Bit; }
                            else if (value->text == "BIT_PER_CHUNK") { size = Size::ChunkBit; }
                            else if (value->text == "BYTE") { size = Size::Byte; }
                        }
                        combined.components.push_back({componentId, weight, size});
                    }
                }
            }
            world_.combinedLayers.insert(id, std::move(combined));
            if (components) {
                for (const auto *component : components->children) {
                    if (component) { addLayer(*component); }
                }
            }
            if (definition.number("customTerrainPresent") && !definition.children.empty() && definition.children.back()) {
                const auto &material = *definition.children.back();
                const auto &terrainName = world_.combinedLayers.constFind(id)->terrain;
                for (int i = int(Terrain::CustomFirst); i < int(Terrain::CustomEnd); ++i) {
                    const auto slot = Terrain(i);
                    if (javaTerrainName(slot) == terrainName && !world_.customTerrain.contains(slot)) {
                        if (auto mixed = decodeMixedMaterial(material)) { world_.customTerrain.insert(slot, std::move(*mixed)); }
                        break;
                    }
                }
            }
        }
    }

private:
    World &world_;
    bool &converted_;
};

static LegacyImport decode(const Surface &surface) {
    LegacyImport result;
    auto &world = result.world;
    world.bounds = surface.bounds;
    if (const auto *name = surface.root->get("name")) { world.name = name->text; }
    world.seed = surface.dimension->number("minecraftSeed", surface.dimension->number("seed"));
    world.surfaceSettings = surfaceSettings(*surface.dimension);
    if (const auto *exportSettings = surface.dimension->get("exportSettings");
        exportSettings && exportSettings->is("org.pepsoft.worldpainter.platforms.JavaExportSettings")) {
        using FloatMode = DimensionExportSettings::FloatMode;
        DimensionExportSettings settings;
        const auto mode = [&](const char *name, FloatMode fallback) {
            const auto *value = exportSettings->get(name);
            if (!value) { return fallback; }
            if (value->text == "DROP") { return FloatMode::Drop; }
            if (value->text == "SUPPORT") { return FloatMode::Support; }
            if (value->text == "LEAVE_FLOATING") { return FloatMode::LeaveFloating; }
            return fallback;
        };
        settings.water = mode("waterMode", settings.water);
        settings.lava = mode("lavaMode", settings.lava);
        settings.sand = mode("sandMode", settings.sand);
        settings.gravel = mode("gravelMode", settings.gravel);
        settings.cement = mode("cementMode", settings.cement);
        settings.flowWater = exportSettings->number("flowWater", 1);
        settings.flowLava = exportSettings->number("flowLava", 1);
        // JavaExportSettings.readObject: version 0 settings calculate light and leaf distances.
        const bool current = exportSettings->number("version") >= 1;
        settings.skyLight = !current || exportSettings->number("calculateSkyLight", 1);
        settings.blockLight = !current || exportSettings->number("calculateBlockLight", 1);
        settings.leafDistance = !current || exportSettings->number("calculateLeafDistance", 1);
        settings.removeFloatingLeaves = exportSettings->number("removeFloatingLeaves");
        settings.persistentLeaves = exportSettings->number("makeAllLeavesPersistent");
        settings.removePlants = !exportSettings->number("leavePlants");
        world.exportSettings = settings;
    }
    world.customTerrain = customTerrain(*surface.root, result.convertedMaterials);
    world.cavernSettings = caveLayerSettings(*surface.dimension, Layer::Caverns);
    world.chasmSettings = caveLayerSettings(*surface.dimension, Layer::Chasms);
    world.caveSettings = caveLayerSettings(*surface.dimension, Layer::Caves);
    if (const auto *frost = layerSettingsOf(*surface.dimension, "org.pepsoft.worldpainter.layers.Frost")) {
        world.frostSettings = FrostSettings{FrostSettings::Mode(std::clamp<qint64>(frost->number("mode", 2), 0, 3)),
            bool(frost->number("frostEverywhere")), bool(frost->number("snowUnderTrees", 1))};
    }
    for (int tree = 0; tree < int(TreeLayers.size()); ++tree) {
        const auto *value = layerSettingsOf(*surface.dimension, "org.pepsoft.worldpainter.layers." + JavaTreeLayerClasses[tree]);
        if (!value) { continue; }
        // TreeLayerSettings, or the DeciduousSettings and PineSettings of old projects, which only hold the minimum level.
        auto settings = defaultTreeLayerSettings(TreeLayers[tree]);
        settings.minimumLevel = int(std::clamp<qint64>(value->number("minimumLevel"), 0, 15));
        if (value->number("treeChance") > 0) {
            settings.maxWaterDepth = int(value->number("maxWaterDepth"));
            settings.treeChance = int(value->number("treeChance"));
            settings.mushroomIncidence = int(std::max<qint64>(value->number("mushroomIncidence"), 1));
            const auto chance = std::bit_cast<float>(quint32(value->number("mushroomChance")));
            if (std::isfinite(chance)) { settings.mushroomChance = chance; }
            settings.layerStrengthCap = int(std::max<qint64>(value->number("layerStrengthCap"), 0));
        }
        world.treeSettings[tree] = settings;
    }
    if (const auto *annotation = layerSettingsOf(*surface.dimension, "org.pepsoft.worldpainter.layers.Annotations")) {
        const auto *font = annotation->get("defaultFont");
        world.annotationSettings = AnnotationSettings{bool(annotation->number("export")), font ? font->text : QString{},
                                                     int(annotation->number("defaultSize", 18))};
    }
    if (surface.key.inverted) {
        world.ceilingHeight = int(surface.dimension->number("ceilingHeight", surface.dimension->number("maxHeight", MaxY + 1)));
    }
    world.heightMapBase = surface.dimension->number("minHeight", surface.tiles.front().tile->number("minHeight"));
    {
        // Explicit build limits only when they are not a platform's standard ones (WorldPainter's Change height).
        const int minimum = world.heightMapBase;
        const int maximum = int(surface.dimension->number("maxHeight", surface.tiles.front().tile->number("maxHeight", 256)));
        // The platform's standard limits stay implicit; without a known platform, any standard pair does.
        QString platform;
        if (const auto *root = surface.dimension->get("world")) {
            if (const auto *object = root->get("platform")) {
                if (const auto *id = object->get("id")) { platform = id->text; }
            }
        }
        const bool modern = platform.startsWith(u"org.pepsoft.anvil.1.1") ? platform != u"org.pepsoft.anvil.1.13" && platform != u"org.pepsoft.anvil.1.17"
                          : platform.startsWith(u"org.pepsoft.anvil.1.2") || platform.startsWith(u"org.pepsoft.anvil.26");
        const bool legacy = platform == u"org.pepsoft.anvil" || platform == u"org.pepsoft.anvil.1.13" || platform == u"org.pepsoft.anvil.1.17";
        const bool overworld = surface.key.id == Overworld.id;
        bool standard;
        if (!overworld) { standard = minimum == 0 && maximum == 256; }
        else if (modern) { standard = minimum == MinY && maximum == MaxY + 1; }
        else if (legacy) { standard = minimum == 0 && maximum == 256; }
        else if (platform == u"org.pepsoft.mcregion") { standard = minimum == 0 && maximum == 128; }
        else { standard = (minimum == MinY && maximum == MaxY + 1) || (minimum == 0 && (maximum == 256 || maximum == 128)); }
        if (!standard && maximum > minimum && maximum <= 2032 && minimum >= -2032) { world.maxHeight = maximum; }
    }
    if (const auto *border = surface.dimension->get("border")) {
        static constexpr const char *names[]{"", "VOID", "WATER", "LAVA", "BARRIER", "ENDLESS_VOID", "ENDLESS_WATER",
                                             "ENDLESS_LAVA", "ENDLESS_BARRIER"};
        for (int i = 1; i < int(std::size(names)); ++i) {
            if (border->text == QLatin1String(names[i])) { world.edges.border = DimensionEdges::Border(i); }
        }
    }
    const auto boundary = [&](const char *name) {
        const auto *value = surface.dimension->get(QLatin1String(name));
        if (!value) { return DimensionEdges::Boundary::None; }
        return value->text == "BEDROCK" ? DimensionEdges::Boundary::Bedrock : DimensionEdges::Boundary::Barrier;
    };
    world.edges.width = std::clamp<qint64>(surface.dimension->number("borderSize", 2), 0, std::numeric_limits<int>::max());
    world.edges.level = std::clamp<qint64>(surface.dimension->number("borderLevel", 62), lowestY(world), highestY(world));
    world.edges.wall = boundary("wallType");
    world.edges.roof = boundary("roofType");
    world.showOverlays = surface.dimension->number("overlayEnabled", 1);
    world.populate = surface.dimension->number("populate");
    if (const auto *custom = surface.dimension->get("customBiomes")) {
        for (const auto *entry : custom->children) {
            if (!entry || !entry->is("org.pepsoft.worldpainter.biomeschemes.CustomBiome")) { continue; }
            const auto *biomeName = entry->get("name");
            world.customBiomes.push_back({int(entry->number("id")), biomeName ? biomeName->text : QString{},
                                          quint32(entry->number("colour")) & 0xffffffu});
        }
    }
    if (const auto *overlays = surface.dimension->get("overlays")) {
        for (const auto *entry : overlays->children) {
            if (!entry || !entry->is("org.pepsoft.worldpainter.Overlay")) { continue; }
            const auto *file = entry->get("file");
            const auto *path = file ? file->get("path") : nullptr;
            if (!path || path->text.isEmpty()) { continue; }
            const auto scale = std::bit_cast<float>(quint32(entry->number("scale", 0x3f800000)));
            const auto transparency = std::bit_cast<float>(quint32(entry->number("transparency", 0x3f000000)));
            if (!std::isfinite(scale) || scale <= 0 || !std::isfinite(transparency)) { continue; }
            world.overlays.push_back({path->text, QPoint(entry->number("offsetX"), entry->number("offsetY")), scale,
                                      1 - std::clamp(transparency, 0.0f, 1.0f), bool(entry->number("enabled", 1))});
        }
    }
    const auto *factory = surface.dimension->get("tileFactory");
    const auto *heightMap = factory ? factory->get("heightMap") : nullptr;
    if (heightMap && heightMap->is("org.pepsoft.worldpainter.heightMaps.ConstantHeightMap")) {
        const auto fallback = heightMap->number("version") > 0 ?
            std::bit_cast<double>(quint64(heightMap->number("dHeight"))) : double(std::bit_cast<float>(quint32(heightMap->number("height"))));
        if (std::isfinite(fallback)) { world.flatFactoryHeight = float(std::clamp(fallback, double(lowestY(world)), double(highestY(world)))); }
    }
    const auto *theme = factory ? factory->get("theme") : nullptr;
    world.seaLevel = std::clamp<qint64>(theme ? theme->number("waterHeight", 62) : 62, lowestY(world), highestY(world));
    world.cells.fill(Cell{.present = false}, qsizetype(world.bounds.width()) * world.bounds.height());
    CustomLayerReader reader(world, result.convertedLayers);
    const auto addLayer = [&](const Object &definition) { reader.addLayer(definition); };
    const auto addPockets = [&](const Object &definition, const QString &id) { reader.addPockets(definition, id); };
    const auto addGroundCover = [&](const Object &definition, const QString &id) { reader.addGroundCover(definition, id); };
    if (const auto *custom = surface.dimension->get("customLayers")) {
        for (const auto *definition : custom->children) {
            if (definition) { addLayer(*definition); }
        }
    }
    // Layer definitions and their paint buffers are set up tile by tile; the columns of each tile are then decoded in
    // parallel, since tiles write disjoint cells and disjoint bytes of the nibble buffers.
    struct TileJob {
        QPoint origin;
        int offset = 0;
        bool tall = false;
        QByteArrayView heights, waters, materials;
        Masks masks;
        std::vector<std::pair<char *, QByteArrayView>> nibbles;
    };
    std::vector<TileJob> jobs;
    jobs.reserve(surface.tiles.size());
    for (const auto &[origin, tile] : surface.tiles) {
        TileJob job;
        job.origin = origin;
        job.offset = tile->number("minHeight");
        job.tall = tile->number("tall");
        job.heights = array(*tile, job.tall ? "tallHeightMap" : "heightMap");
        job.waters = array(*tile, job.tall ? "tallWaterLevel" : "waterLevel");
        job.materials = array(*tile, "terrain");
        require(job.heights.size() == TileArea * (job.tall ? 4 : 2) && job.waters.size() == TileArea * (job.tall ? 2 : 1) &&
                job.materials.size() == TileArea, "A WorldPainter tile has invalid terrain buffers.");
        job.masks = layers(*tile, result.convertedLayers);
        const auto &masks = job.masks;
        for (auto it = masks.combined.cbegin(); it != masks.combined.cend(); ++it) {
            addLayer(*it->first);
            require(it->second.size() == TileArea / 2, "A Combined Layer has an invalid tile buffer.");
            world.combinedLayers[it.key()].tiles.insert(origin, it->second.toByteArray());
        }
        const auto nibbleBuffer = [&](QByteArray &painted, QByteArrayView buffer) {
            const bool any = std::any_of(buffer.cbegin(), buffer.cend(), [](char value) { return value != 0; });
            if (painted.isEmpty() && !any) { return; }
            if (painted.isEmpty()) { painted = QByteArray((world.cells.size() + 1) / 2, 0); }
            job.nibbles.emplace_back(painted.data(), buffer);
        };
        for (auto it = masks.objects.cbegin(); it != masks.objects.cend(); ++it) {
            addLayer(*it->first);
            auto imported = world.objectLayers.find(it.key());
            if (imported == world.objectLayers.end()) { continue; }
            nibbleBuffer(imported->painted, it->second);
        }
        for (auto it = masks.undergroundPockets.cbegin(); it != masks.undergroundPockets.cend(); ++it) {
            addPockets(*it->first, it.key());
            auto imported = world.undergroundPockets.find(it.key());
            if (imported == world.undergroundPockets.end()) { continue; }
            nibbleBuffer(imported->painted, it->second);
        }
        for (auto it = masks.groundCover.cbegin(); it != masks.groundCover.cend(); ++it) {
            addLayer(*it->first);
            auto *imported = world.bitLayerPaint(it.key());
            if (!imported) { continue; }
            const auto buffer = it->second;
            for (int i = 0; i < std::min(TileArea / 64, int(buffer.size() / 8)); ++i) {
                auto word = qFromBigEndian<quint64>(buffer.constData() + i * 8);
                while (word) {
                    const int index = i * 64 + std::countr_zero(word);
                    if (imported->isEmpty()) { imported->resize(world.cells.size()); }
                    imported->setBit(world.index(origin + QPoint(index % TileSize, index / TileSize)));
                    word &= word - 1;
                }
            }
        }
        jobs.push_back(std::move(job));
    }
    // Nibble buffers may have been reallocated while later layers were added; resolve them again by layer.
    for (auto &job : jobs) {
        job.nibbles.clear();
        for (auto it = job.masks.objects.cbegin(); it != job.masks.objects.cend(); ++it) {
            const auto imported = world.objectLayers.find(it.key());
            if (imported != world.objectLayers.end() && !imported->painted.isEmpty()) { job.nibbles.emplace_back(imported->painted.data(), it->second); }
        }
        for (auto it = job.masks.undergroundPockets.cbegin(); it != job.masks.undergroundPockets.cend(); ++it) {
            const auto imported = world.undergroundPockets.find(it.key());
            if (imported != world.undergroundPockets.end() && !imported->painted.isEmpty()) { job.nibbles.emplace_back(imported->painted.data(), it->second); }
        }
    }
    std::atomic<bool> convertedMaterials = false, convertedLayers = false;
    const auto decodeTile = [&](const TileJob &job) {
        const auto &masks = job.masks;
        const auto origin = job.origin;
        const auto row = world.bounds.width();
        const auto base = world.index(origin);
        for (const auto &[painted, buffer] : job.nibbles) {
            for (int i = 0; i < std::min(TileArea, int(buffer.size() * 2)); ++i) {
                const auto offset = base + qsizetype(i / TileSize) * row + i % TileSize;
                const int shift = offset % 2 * 4;
                auto &byte = painted[offset / 2];
                byte = char((quint8(byte) & ~(15 << shift)) | ((nibble(buffer, i) & 15) << shift));
            }
        }
        bool materials = false, layersConverted = false;
        for (int i = 0; i < TileArea; ++i) {
            auto &cell = world.cells[base + qsizetype(i / TileSize) * row + i % TileSize];
            const int height = job.tall ? qFromBigEndian<qint32>(job.heights.constData() + i * 4)
                                        : qFromBigEndian<quint16>(job.heights.constData() + i * 2);
            const qint64 rebased = qint64(height) + qint64(job.offset - MinY) * 256;
            cell.setRawHeight(qint32(std::clamp<qint64>(rebased, std::numeric_limits<qint32>::min(),
                                                       std::numeric_limits<qint32>::max() - 1)), lowestY(world), highestY(world));
            const int chunk = ((i / TileSize) / 16) * 8 + ((i % TileSize) / 16);
            cell.present = !bit(masks.absent, chunk) && !bit(masks.absentBlocks, i);
            cell.selected = bit(masks.selectedBlocks, i) || bit(masks.selectedChunks, chunk);
            cell.readOnly = bit(masks.readOnly, chunk);
            cell.populate = bit(masks.populate, chunk);
            cell.hasHiddenHeightSample = !cell.present;
            cell.annotation = nibble(masks.annotations, i);
            // Floor dimensions keep the data of the columns outside their cave or island: Java's exporters for their
            // second pass layers read them.
            if (!cell.present && surface.key.role != DimensionKey::Role::CaveFloor && surface.key.role != DimensionKey::Role::FloatingFloor) { continue; }
            const int water = job.tall ? qFromBigEndian<quint16>(job.waters.constData() + i * 2) : quint8(job.waters[i]);
            cell.water = std::clamp(water + job.offset, std::min(MinY, lowestY(world)), highestY(world));
            const int material = quint8(job.materials[i]);
            cell.terrain = convertTerrain(material, materials);
            if (isCustomTerrain(cell.terrain) && !world.customTerrain.contains(cell.terrain)) {
                cell.terrain = Terrain::Grass;
                materials = true;
            }
            if (bit(masks.lava, i)) { cell.layers |= quint8(Layer::Lava); }
            if (bit(masks.frost, i)) { cell.layers |= quint8(Layer::Frost); }
            if (bit(masks.empty, i)) { cell.layers |= quint8(Layer::Void); }
            for (int tree = 0; tree < int(TreeLayers.size()); ++tree) { cell.forest[tree] = nibble(masks.forests[tree], i); }
            cell.resourceLevel = nibble(masks.resources, i);
            cell.cavernLevel = nibble(masks.caverns, i);
            cell.chasmLevel = nibble(masks.chasms, i);
            cell.caveLevel = nibble(masks.caves, i);
            if (i < masks.biomes.size() && quint8(masks.biomes[i]) != 255) {
                cell.biome = convertBiome(quint8(masks.biomes[i]), layersConverted);
                cell.biomeExplicit = true;
            }
            else if (surface.key.id == Nether.id) { cell.biome = Biome::NetherWastes; }
            else if (surface.key.id == End.id) { cell.biome = Biome::TheEnd; }
            // Java picks an automatic biome at export from the current terrain and water depth. A guess stored here would
            // override that choice (for example a column whose rounded height reaches the water surface), so leave it neutral.
            else { cell.biome = Biome::Plains; }
        }
        if (materials) { convertedMaterials = true; }
        if (layersConverted) { convertedLayers = true; }
    };
    {
        const int threads = std::clamp(int(std::thread::hardware_concurrency()), 1, 16);
        std::atomic<std::size_t> next = 0;
        std::vector<std::thread> workers;
        for (int t = 1; t < threads && jobs.size() > 1; ++t) {
            workers.emplace_back([&] { for (std::size_t i; (i = next++) < jobs.size();) { decodeTile(jobs[i]); } });
        }
        for (std::size_t i; (i = next++) < jobs.size();) { decodeTile(jobs[i]); }
        for (auto &worker : workers) { worker.join(); }
    }
    result.convertedMaterials = result.convertedMaterials || convertedMaterials;
    result.convertedLayers = result.convertedLayers || convertedLayers;
    if (!world.combinedLayers.isEmpty()) {
        for (const auto &tile : surface.tiles) { world.combinedTileOrder.push_back(tile.origin); }
    }
    const auto *spawn = surface.key == Overworld ? surface.root->get("spawnPoint") : nullptr;
    const QPoint requested = spawn ? QPoint(spawn->number("x"), spawn->number("y")) : world.bounds.center();
    world.spawn = world.contains(requested) ? requested : surface.tiles.front().origin + QPoint(64, 64);
    return result;
}

QString javaCustomLayerId(const Object &layer) { return customLayerId(layer); }
std::optional<GroundCoverSettings> javaGroundCover(const Object &layer) { return readGroundCover(layer); }

TerrainTheme legacyFactoryTheme(QByteArrayView source, DimensionKey key, const World &world) {
    const auto stream = java::read(nbt::unzip(source, 512 * 1024 * 1024));
    const auto *dimension = findDimensions(*findWorld(stream)).value(key);
    const auto *factory = dimension ? dimension->get("tileFactory") : nullptr;
    return factory && factory->is("org.pepsoft.worldpainter.HeightMapTileFactory") ? javaFactoryTheme(*factory, world) : TerrainTheme{};
}

bool fillLegacyFactoryTerrain(QByteArrayView source, DimensionKey key, World &world, QRect retained) {
    const auto stream = java::read(nbt::unzip(source, 512 * 1024 * 1024));
    const auto *dimension = findDimensions(*findWorld(stream)).value(key);
    const auto *factory = dimension ? dimension->get("tileFactory") : nullptr;
    return factory && factory->is("org.pepsoft.worldpainter.HeightMapTileFactory") && fillJavaTileFactory(*factory, key, world, retained);
}


static QByteArray readJavaFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { throw std::runtime_error(file.errorString().toStdString()); }
    require(file.size() <= MaxLegacyProjectBytes, "WorldPainter file exceeds the supported import size.");
    return file.readAll();
}

CustomTerrain readJavaTerrainPreset(const QString &path) {
    const auto stream = java::read(nbt::unzip(readJavaFile(path), 512 * 1024 * 1024));
    require(stream.roots.size() == 1 && stream.roots.front(), "A WorldPainter terrain preset contains one material definition.");
    auto material = decodeMixedMaterial(*stream.roots.front());
    require(material.has_value(), "The file does not contain a supported WorldPainter terrain preset.");
    return std::move(*material);
}

std::pair<QString, GroundCoverSettings> readJavaGroundCoverPreset(const QString &path) {
    auto [id, settings] = readJavaLayerPreset(path);
    const auto *cover = std::get_if<GroundCoverSettings>(&settings);
    require(cover, "The file does not contain a WorldPainter Ground Cover layer.");
    return {std::move(id), *cover};
}

std::pair<QString, CustomLayerPreset> readJavaLayerPreset(const QString &path) {
    const auto stream = java::read(nbt::unzip(readJavaFile(path), 64 * 1024 * 1024));
    require(stream.roots.size() == 1 && stream.roots.front(), "A WorldPainter layer preset contains one layer definition.");
    const auto &layer = *stream.roots.front();
    auto id = customLayerId(layer);
    require(!id.isEmpty() && id.size() <= 4096, "This WorldPainter layer preset has an invalid identity.");
    if (isGroundCover(layer)) {
        if (auto settings = readGroundCover(layer)) { return {std::move(id), std::move(*settings)}; }
    } else if (isUndergroundPockets(layer)) {
        if (auto settings = readUndergroundPockets(layer)) { return {std::move(id), std::move(*settings)}; }
    } else if (isPlantLayer(layer)) {
        if (auto settings = readPlantLayer(layer)) { return {std::move(id), std::move(*settings)}; }
    } else if (isAnnotationLayer(layer)) {
        if (auto settings = readAnnotationLayer(layer)) { return {std::move(id), std::move(*settings)}; }
    } else if (isTunnelLayer(layer)) {
        if (auto settings = readTunnelLayer(layer)) {
            settings->java = reserializeJavaLayer(layer);
            return {std::move(id), std::move(*settings)};
        }
    } else if (isCustomObjectLayer(layer)) {
        if (auto settings = readCustomObjectLayer(layer)) {
            settings->java = reserializeJavaLayer(layer);
            return {std::move(id), std::move(*settings)};
        }
    } else if (isCombinedLayer(layer)) {
        World scratch;
        bool converted = false;
        CustomLayerReader(scratch, converted).addLayer(layer);
        require(!converted && scratch.combinedLayers.contains(id), "This Combined Layer preset references layers this editor cannot read.");
        return {std::move(id), CombinedLayerPreset{std::move(scratch.combinedLayers), std::move(scratch.groundCover),
                                                   std::move(scratch.undergroundPockets), std::move(scratch.customTerrain),
                                                   std::move(scratch.plantLayers), std::move(scratch.objectLayers)}};
    }
    throw std::runtime_error("Choose a supported WorldPainter Ground Cover, Underground Pockets, Plants or Combined Layer preset.");
}

QMap<Terrain, CustomTerrain> readLegacyTerrainPresets(const QString &path) {
    const auto stream = java::read(nbt::unzip(readJavaFile(path), 512 * 1024 * 1024));
    bool converted = false;
    return customTerrain(*findWorld(stream), converted);
}

// Write the export options into a World2 that already holds them (WorldPainter 2.x projects always do).
void patchWorldOptions(java::Stream &graph, Object &root, const WorldOptions &options) {
    static const char *names[]{"SURVIVAL", "CREATIVE", "ADVENTURE", "HARDCORE"};
    auto *type = const_cast<Object *>(root.get("gameTypeObj"));
    auto *border = const_cast<Object *>(root.get("borderSettings"));
    require(type && type->kind == Object::Kind::Enum && border, "This Java project is too old to store export options; convert it in WorldPainter first.");
    if (type->text != QLatin1String(names[int(options.gameType)])) {
        // A new enum reference: the constant may be shared with other fields.
        auto &value = graph.create(Object::Kind::Enum);
        value = *type;
        auto &name = graph.create(Object::Kind::String);
        name.text = QString::fromLatin1(names[int(options.gameType)]);
        value.text = name.text;
        value.enumName = &name;
        root.fields["gameTypeObj"] = &value;
    }
    if (auto *surface = const_cast<Object *>(findDimensions(root).value(Overworld))) {
        auto *generator = const_cast<Object *>(surface->get("generator"));
        const auto *type = generator ? generator->get("type") : nullptr;
        static const char *names[]{"DEFAULT", "LARGE_BIOMES", "AMPLIFIED", "FLAT", "CUSTOM", "BUFFET", "CUSTOMIZED"};
        const char *wanted = names[int(options.generator)];
        if (type && type->kind == Object::Kind::Enum && type->text != QLatin1String(wanted)) {
            require(int(options.generator) <= int(WorldOptions::Generator::Amplified),
                    "The native editor can switch a Java project between the Default, Large Biomes and Amplified generators only.");
            require(type->text == u"DEFAULT" || type->text == u"LARGE_BIOMES" || type->text == u"AMPLIFIED",
                    "This Java project uses a Minecraft generator the native editor cannot change.");
            auto &value = graph.create(Object::Kind::Enum);
            value = *type;
            auto &name = graph.create(Object::Kind::String);
            name.text = QString::fromLatin1(wanted);
            value.text = name.text;
            value.enumName = &name;
            generator->fields["type"] = &value;
        }
    }
    root.scalars["difficulty"] = options.difficulty;
    root.scalars["allowCheats"] = options.allowCheats;
    root.scalars["mapFeatures"] = options.mapFeatures;
    root.scalars["createGoodiesChest"] = options.starterChest;
    const auto &b = options.border;
    border->scalars["centreX"] = b.centreX;
    border->scalars["centreY"] = b.centreZ;
    border->scalars["size"] = b.size;
    border->scalars["safeZone"] = b.safeZone;
    border->scalars["warningBlocks"] = b.warningBlocks;
    border->scalars["warningTime"] = b.warningTime;
    border->scalars["sizeLerpTarget"] = b.sizeLerpTarget;
    border->scalars["sizeLerpTime"] = b.sizeLerpTime;
    border->scalars["damagePerBlock"] = std::bit_cast<quint32>(b.damagePerBlock);
}

WorldOptions readWorldOptions(const Object &root) {
    WorldOptions options;
    if (const auto *type = root.get("gameTypeObj")) {
        static const QStringList names{"SURVIVAL", "CREATIVE", "ADVENTURE", "HARDCORE"};
        if (const auto index = names.indexOf(type->text); index >= 0) { options.gameType = WorldOptions::GameType(index); }
    } else {
        options.gameType = WorldOptions::GameType(std::clamp<qint64>(root.number("gameType"), 0, 3));
    }
    options.difficulty = int(std::clamp<qint64>(root.number("difficulty", 2), 0, 3));
    options.allowCheats = root.number("allowCheats");
    options.mapFeatures = root.number("mapFeatures", 1);
    options.starterChest = root.number("createGoodiesChest", 1);
    if (const auto *platform = root.get("platform")) {
        if (const auto *id = platform->get("id")) { options.platform = id->text; }
    }
    if (const auto *packs = root.get("dataPacks")) {
        const auto *items = packs->get("elements") ? packs->get("elements") : packs;
        for (const auto *file : items->children) {
            if (const auto *path = file ? file->get("path") : nullptr) { options.dataPacks.append(path->text); }
        }
    }
    if (const auto *surface = findDimensions(root).value(Overworld)) {
        const auto *generator = surface->get("generator");
        const auto *type = generator ? generator->get("type") : nullptr;
        if (type && type->text == u"LARGE_BIOMES") { options.generator = WorldOptions::Generator::LargeBiomes; }
        if (type && type->text == u"AMPLIFIED") { options.generator = WorldOptions::Generator::Amplified; }
        if (type && type->text == u"BUFFET") { options.generator = WorldOptions::Generator::Buffet; }
        if (type && type->text == u"CUSTOMIZED") { options.generator = WorldOptions::Generator::Customized; }
        if (type && type->text == u"CUSTOM") {
            // CustomGenerator: a generator name and its settings tag.
            options.generator = WorldOptions::Generator::Custom;
            if (const auto *name = generator->get("name")) { options.customName = name->text; }
            if (const auto tag = readJavaNbtTag(generator->get("settings"))) {
                options.customSettings = nbt::write(*tag);
                if (const auto *name = generator->get("settings")->get("name")) { options.customSettingsName = name->text; }
            }
        }
        if (type && type->text == u"FLAT") {
            // SuperflatGenerator with its SuperflatPreset (none: WorldPainter's default preset, not stored).
            options.generator = WorldOptions::Generator::Flat;
            if (const auto *preset = generator->get("settings")) {
                auto &flat = options.superflat;
                flat.biome = int(preset->number("biome", -1));
                if (const auto *name = preset->get("biomeName")) { flat.biomeName = name->text; }
                flat.features = preset->number("features");
                flat.lakes = preset->number("lakes");
                if (const auto *layers = preset->get("layers")) {
                    const auto *items = layers->get("elements") ? layers->get("elements") : layers;
                    for (const auto *layer : items->children) {
                        if (!layer) { continue; }
                        const auto *block = layer->get("materialName");
                        flat.layers.append({block ? block->text : QString(), int(layer->number("thickness"))});
                    }
                }
                const auto pairs = [](const Object *map) {
                    QVector<std::pair<const Object *, const Object *>> entries;
                    if (!map) { return entries; }
                    for (std::size_t i = 1; i < map->children.size(); i += 2) { entries.append(std::pair(map->children[i - 1], map->children[i])); }
                    return entries;
                };
                if (const auto *structures = preset->get("structuresMap")) {
                    for (const auto &[key, value] : pairs(structures)) {
                        if (!key) { continue; }
                        QVector<std::pair<QString, QString>> attributes;
                        for (const auto &[name, text] : pairs(value)) {
                            if (name && text) { attributes.append({name->text, text->text}); }
                        }
                        flat.structures.append({key->text.toLower(), attributes});
                    }
                } else if (const auto *structures = preset->get("structures")) {
                    const auto *items = structures->get("map") ? structures->get("map") : structures;
                    for (std::size_t i = 0; i < items->children.size(); i += items->get("map") ? 2 : 1) {
                        if (const auto *key = items->children[i]) { flat.structures.append({key->text.toLower(), {}}); }
                    }
                }
            }
        }
    }
    if (const auto *border = root.get("borderSettings")) {
        auto &b = options.border;
        b.centreX = int(border->number("centreX"));
        b.centreZ = int(border->number("centreY"));
        b.size = int(border->number("size", b.size));
        b.safeZone = int(border->number("safeZone", b.safeZone));
        b.warningBlocks = int(border->number("warningBlocks", b.warningBlocks));
        b.warningTime = int(border->number("warningTime", b.warningTime));
        b.sizeLerpTarget = int(border->number("sizeLerpTarget", b.sizeLerpTarget));
        b.sizeLerpTime = int(border->number("sizeLerpTime"));
        b.damagePerBlock = std::bit_cast<float>(quint32(border->number("damagePerBlock", std::bit_cast<quint32>(0.2f))));
    }
    return options;
}

LegacyImport readLegacyWorld(const QString &path) {
    auto bytes = readJavaFile(path);
    const auto stream = java::read(nbt::unzip(bytes, 512 * 1024 * 1024));
    const auto *root = findWorld(stream);
    const auto dimensions = findDimensions(*root);
    auto result = decode(surfaceOf(*root, Overworld, dimensions.value(Overworld)));
    for (auto it = dimensions.cbegin(); it != dimensions.cend(); ++it) {
        if (it.key() == Overworld) { continue; }
        try {
            auto extra = decode(surfaceOf(*root, it.key(), it.value()));
            result.otherDimensions.insert(it.key(), std::move(extra.world));
            result.convertedMaterials |= extra.convertedMaterials;
            result.convertedLayers |= extra.convertedLayers;
        } catch (const std::runtime_error &) {
            ++result.skippedDimensions;
        }
    }
    result.options = readWorldOptions(*root);
    result.sourceBytes = std::move(bytes);
    return result;
}

Project LegacyImport::project() const {
    Project project{otherDimensions, sourceBytes, options};
    project.dimensions.insert(Overworld, world);
    return project;
}

void writeLegacyCopy(QByteArrayView source, const World &world, const QString &path) {
    writeLegacyCopy(source, Project{{{Overworld, world}}}, path);
}

struct DeferredLayer {
    DimensionKey dimension;
    std::size_t tileIndex;
    QString layer;
    bool bitLayer;
    QByteArray bytes;
    bool custom = false;
    bool remove = false;
};

struct DeferredTileMap {
    DimensionKey dimension;
    const World *world;
    std::vector<QPoint> addedTiles;
};

static int tileChunk(int index) {
    return (index / TileSize / 16) * 8 + (index % TileSize / 16);
}

static bool hasTileData(const World &world, QRect bounds) {
    const auto overlap = bounds.intersected(world.bounds);
    if (overlap.isEmpty()) { return false; }
    for (int z = overlap.top(); z <= overlap.bottom(); ++z) {
        const auto start = world.cells.cbegin() + world.index({overlap.left(), z});
        if (std::any_of(start, start + overlap.width(), [](const Cell &cell) {
            return cell.present || cell.hasHiddenHeightSample;
        })) { return true; }
    }
    return false;
}

static bool usesCustomTerrain(const java::Stream &stream, const Object &root, Terrain slot,
                              const QList<DimensionKey> &editableDimensions) {
    const auto name = javaTerrainName(slot);
    const auto reference = [&](const Object *value) {
        return value && value->is("org.pepsoft.worldpainter.Terrain") && value->text == name;
    };
    for (const auto &object : stream.objects) {
        const auto *table = object->get("terrainRangesTable");
        if (reference(object->get("terrain")) ||
            (table && std::any_of(table->children.cbegin(), table->children.cend(), reference))) { return true; }
    }
    const auto dimensions = findDimensions(root);
    for (auto it = dimensions.cbegin(); it != dimensions.cend(); ++it) {
        if (editableDimensions.contains(it.key())) { continue; }
        if (reference(it.value()->get("subsurfaceMaterial"))) { return true; }
        if (const auto *tiles = it.value()->get("tiles")) {
            for (const auto *tile : tiles->children) {
                if (tile && tile->is("org.pepsoft.worldpainter.Tile") &&
                    array(*tile, "terrain").contains(char(javaTerrainId(slot)))) { return true; }
            }
        }
    }
    return false;
}

bool legacyTerrainDependency(QByteArrayView source, Terrain slot, const QList<DimensionKey> &editableDimensions) {
    const auto stream = java::read(nbt::unzip(source, 512 * 1024 * 1024));
    return usesCustomTerrain(stream, *findWorld(stream), slot, editableDimensions);
}

void writeLegacyCopy(QByteArrayView source, const Project &project, const QString &path) {
    const auto stream = java::read(nbt::unzip(source, 512 * 1024 * 1024));
    const auto *root = findWorld(stream);
    const auto dimensions = findDimensions(*root);
    require(project.dimensions.contains(Overworld), "The Java project needs an Overworld detail dimension.");
    const auto &definitions = project.dimensions.constFind(Overworld)->customTerrain;
    bool converted = false;
    const auto initialMaterials = customTerrain(*root, converted);
    std::vector<JavaCustomTerrainEdit> materialEdits;
    for (int i = int(Terrain::CustomFirst); i < int(Terrain::CustomEnd); ++i) {
        const auto slot = Terrain(i);
        const auto before = initialMaterials.constFind(slot);
        const auto after = definitions.constFind(slot);
        if (after != definitions.cend()) {
            auto material = *after;
            if (material.identity.isNull() && before != initialMaterials.cend()) { material.identity = before->identity; }
            if (before == initialMaterials.cend()) {
                const auto *raw = root->get("mixedMaterials");
                const auto index = std::size_t(i - int(Terrain::CustomFirst));
                require(!raw || index >= raw->children.size() || !raw->children[index],
                        "A Java custom terrain definition the editor could not read already uses this slot.");
            }
            if (before == initialMaterials.cend() || material != *before) { materialEdits.push_back({slot, std::move(material)}); }
        } else if (before != initialMaterials.cend()) {
            require(!usesCustomTerrain(stream, *root, slot, project.dimensions.keys()),
                    "This custom terrain is still used by a Java layer, tile factory, or unedited dimension.");
            materialEdits.push_back({slot, std::nullopt});
        }
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) { throw std::runtime_error(file.errorString().toStdString()); }
    bool altered = !materialEdits.empty();
    const auto originalOptions = readWorldOptions(*root);
    auto requestedOptions = project.options;
    if (requestedOptions.platform.isEmpty()) { requestedOptions.platform = originalOptions.platform; }
    const bool optionsChanged = originalOptions != requestedOptions;
    const bool dataPacksChanged = originalOptions.dataPacks != project.options.dataPacks;
    require(originalOptions.platform == requestedOptions.platform,
            "A changed Minecraft target cannot be written to this Java project yet. Save as a new Java WorldPainter project instead.");
    altered |= optionsChanged;
    auto data = stream.bytes;
    auto *writable = data.data();
    const auto offsetOf = [&](QByteArrayView array, const char *description, qsizetype offset, qsizetype size) {
        require(offset >= 0 && offset + size <= array.size(), description);
        return writable + (array.data() - stream.bytes.constData()) + offset;
    };
    std::vector<DeferredLayer> deferred;
    std::vector<DeferredTileMap> deferredMaps;
    std::vector<JavaNewDimension> newDimensions;
    std::vector<std::tuple<DimensionKey, const SurfaceSettings *, bool>> layerEdits;
    std::vector<std::pair<DimensionKey, const std::optional<AnnotationSettings> *>> annotationEdits;
    std::vector<std::pair<DimensionKey, const std::array<std::optional<TreeLayerSettings>, 4> *>> treeEdits;
    std::vector<std::pair<DimensionKey, const QVector<HeightMapTransform> *>> factoryEdits;
    std::vector<std::tuple<DimensionKey, const std::optional<DimensionExportSettings> *, std::optional<bool>, const QVector<CustomBiomeEntry> *>> exportSettingsEdits;
    std::vector<std::tuple<DimensionKey, Layer, const CaveLayerSettings *, std::array<bool, 2>>> caveEdits;
    std::vector<std::tuple<DimensionKey, const World *, QString, JavaLayerDefinition>> customLayerEdits;
    std::vector<std::tuple<DimensionKey, const World *, QMap<QString, std::optional<CombinedLayer>>>> combinedLayerEdits;
    for (auto it = project.dimensions.cbegin(); it != project.dimensions.cend(); ++it) {
        const auto key = it.key();
        const auto &world = it.value();
        require(world.customTerrain == definitions, "Java projects use the same custom terrain definitions in every dimension.");
        require(!world.bounds.isEmpty() && world.bounds.width() <= MaxExtent && world.bounds.height() <= MaxExtent &&
                world.cells.size() == qsizetype(world.bounds.width()) * world.bounds.height(),
                "The edited Java dimension has invalid terrain bounds.");
        if (!dimensions.contains(key)) {
            require(root->get("dimensionsByAnchor"), "This historical Java project cannot store added dimensions.");
            newDimensions.push_back({key, &world});
            altered = true;
            continue;
        }
        const auto surface = surfaceOf(*root, key, dimensions.value(key));
        const auto initial = decode(surface).world;
        QMap<QString, std::optional<CombinedLayer>> combined;
        for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
            const auto original = initial.combinedLayers.constFind(it.key());
            if (original == initial.combinedLayers.cend()) {
                combined.insert(it.key(), std::nullopt);
            } else {
                auto before = original.value();
                before.tiles = it->tiles;
                const bool terrainUpdated = std::any_of(materialEdits.begin(), materialEdits.end(), [&](const auto &edit) {
                    return it->terrain == javaTerrainName(edit.slot);
                });
                if (before != it.value() || terrainUpdated) {
                    before.tiles.clear();
                    combined.insert(it.key(), std::move(before));
                }
            }
        }
        for (auto it = initial.combinedLayers.cbegin(); it != initial.combinedLayers.cend(); ++it) {
            if (!world.combinedLayers.contains(it.key())) {
                auto before = it.value();
                before.tiles.clear();
                combined.insert(it.key(), std::move(before));
            }
        }
        if (!combined.isEmpty()) {
            combinedLayerEdits.emplace_back(key, &world, std::move(combined));
            altered = true;
        }
        if (world.annotationSettings != initial.annotationSettings) {
            annotationEdits.emplace_back(key, &world.annotationSettings);
            altered = true;
        }
        if (world.treeSettings != initial.treeSettings) {
            treeEdits.emplace_back(key, &world.treeSettings);
            altered = true;
        }
        if (world.factoryTransforms != initial.factoryTransforms) {
            factoryEdits.emplace_back(key, &world.factoryTransforms);
            altered = true;
        }
        if (world.exportSettings != initial.exportSettings || world.populate != initial.populate || world.customBiomes != initial.customBiomes) {
            exportSettingsEdits.emplace_back(key, world.exportSettings != initial.exportSettings ? &world.exportSettings : nullptr,
                                             world.populate != initial.populate ? std::optional(world.populate) : std::nullopt,
                                             world.customBiomes != initial.customBiomes ? &world.customBiomes : nullptr);
            altered = true;
        }
        auto unchangedSettings = world.surfaceSettings;
        if (world.surfaceSettings && initial.surfaceSettings) {
            const auto &before = *initial.surfaceSettings;
            unchangedSettings->subsurface = before.subsurface;
            unchangedSettings->topLayersFollowTerrain = before.topLayersFollowTerrain;
            unchangedSettings->subsurfaceLayersFollowTerrain = before.subsurfaceLayersFollowTerrain;
            if (unchangedSettings != world.surfaceSettings) {
                layerEdits.emplace_back(key, &*world.surfaceSettings, world.surfaceSettings->subsurface != before.subsurface);
                altered = true;
            }
        }
        const auto checkCaveSettings = [&](Layer layer, const std::optional<CaveLayerSettings> &current,
                                           const std::optional<CaveLayerSettings> &before) {
            if (current == before) { return; }
            auto remaining = current;
            if (remaining) { remaining->dripstone.reset(); remaining->lush.reset(); }
            auto original = before;
            if (original) { original->dripstone.reset(); original->lush.reset(); }
            require(current && remaining == original.value_or(defaultCaveSettings(layer)),
                    "Changed cave carving settings cannot be written to this Java dimension yet.");
            const auto prior = before.value_or(defaultCaveSettings(layer));
            caveEdits.emplace_back(key, layer, &*current, std::array{current->dripstone != prior.dripstone, current->lush != prior.lush});
            altered = true;
        };
        checkCaveSettings(Layer::Caverns, world.cavernSettings, initial.cavernSettings);
        checkCaveSettings(Layer::Chasms, world.chasmSettings, initial.chasmSettings);
        checkCaveSettings(Layer::Caves, world.caveSettings, initial.caveSettings);
        require(world.heightMapBase == initial.heightMapBase && world.maxHeight == initial.maxHeight,
                "Changed build limits cannot be written to this Java project yet. Save as a new Java WorldPainter project instead.");
        require(world.seed == initial.seed && world.seaLevel == initial.seaLevel &&
                world.name == initial.name && unchangedSettings == initial.surfaceSettings &&
                world.heightMapBase == initial.heightMapBase &&
                world.ceilingHeight == initial.ceilingHeight && world.flatFactoryHeight == initial.flatFactoryHeight &&
                world.frostSettings == initial.frostSettings && world.overlays == initial.overlays &&
                world.showOverlays == initial.showOverlays && world.edges == initial.edges,
                "Changed generator settings, borders, reference images or name cannot be written to this Java dimension yet.");
        for (auto layer = world.undergroundPockets.cbegin(); layer != world.undergroundPockets.cend(); ++layer) {
            auto settings = layer.value();
            const auto before = initial.undergroundPockets.constFind(layer.key());
            if (before == initial.undergroundPockets.cend()) {
                customLayerEdits.emplace_back(key, &world, layer.key(), std::optional<UndergroundPockets>{});
            } else {
                settings.painted = before->painted;
                if (settings != before.value()) { customLayerEdits.emplace_back(key, &world, layer.key(), std::optional(before.value())); }
            }
        }
        for (auto before = initial.undergroundPockets.cbegin(); before != initial.undergroundPockets.cend(); ++before) {
            if (!world.undergroundPockets.contains(before.key())) {
                customLayerEdits.emplace_back(key, &world, before.key(), std::optional(before.value()));
            }
        }
        for (auto after = world.groundCover.cbegin(); after != world.groundCover.cend(); ++after) {
            const auto before = initial.groundCover.constFind(after.key());
            if (before == initial.groundCover.cend() || before->settings != after->settings) {
                customLayerEdits.emplace_back(key, &world, after.key(), before == initial.groundCover.cend()
                    ? std::nullopt : std::optional(before->settings));
            }
        }
        for (auto before = initial.groundCover.cbegin(); before != initial.groundCover.cend(); ++before) {
            if (!world.groundCover.contains(before.key())) { customLayerEdits.emplace_back(key, &world, before.key(), std::optional(before->settings)); }
        }
        const auto plantDefinition = [](PlantLayer layer) { layer.painted.clear(); return layer; };
        for (auto after = world.plantLayers.cbegin(); after != world.plantLayers.cend(); ++after) {
            const auto before = initial.plantLayers.constFind(after.key());
            if (before == initial.plantLayers.cend() || plantDefinition(before.value()) != plantDefinition(after.value())) {
                customLayerEdits.emplace_back(key, &world, after.key(), before == initial.plantLayers.cend()
                    ? std::optional<PlantLayer>() : std::optional(plantDefinition(before.value())));
            }
        }
        for (auto before = initial.plantLayers.cbegin(); before != initial.plantLayers.cend(); ++before) {
            if (!world.plantLayers.contains(before.key())) { customLayerEdits.emplace_back(key, &world, before.key(), std::optional(plantDefinition(before.value()))); }
        }
        {
            const auto definitions = [](QMap<QString, CustomObjectLayer> layers) {
                for (auto &layer : layers) { layer.painted.clear(); }
                return layers;
            };
            // Changed, added and removed Custom Objects layers are written like the other custom layers.
            const auto after = definitions(world.objectLayers), before = definitions(initial.objectLayers);
            for (auto layer = after.cbegin(); layer != after.cend(); ++layer) {
                const auto old = before.constFind(layer.key());
                if (old == before.cend() || old.value() != layer.value()) {
                    customLayerEdits.emplace_back(key, &world, layer.key(), old == before.cend() ? std::optional<CustomObjectLayer>() : std::optional(old.value()));
                }
            }
            for (auto old = before.cbegin(); old != before.cend(); ++old) {
                if (!after.contains(old.key())) { customLayerEdits.emplace_back(key, &world, old.key(), std::optional(old.value())); }
            }
            const auto tunnels = [](QMap<QString, TunnelLayer> layers) {
                for (auto &layer : layers) { layer.painted.clear(); }
                return layers;
            };
            require(tunnels(world.tunnelLayers) == tunnels(initial.tunnelLayers),
                    "Changed Custom Cave/Tunnel layers can only be saved in a native project for now.");
        }
        if (world.bounds == initial.bounds && world.cells == initial.cells && world.spawn == initial.spawn &&
            world.groundCover == initial.groundCover && world.undergroundPockets == initial.undergroundPockets &&
            world.combinedLayers == initial.combinedLayers && world.plantLayers == initial.plantLayers &&
            world.tunnelLayers == initial.tunnelLayers &&
            world.objectLayers == initial.objectLayers) { continue; }
        altered = true;
        if (surface.key == Overworld && world.spawn != initial.spawn) {
            const auto *spawn = surface.root->get("spawnPoint");
            require(spawn && spawn->is("java.awt.Point") && spawn->scalarOffsets.contains("x") &&
                    spawn->scalarOffsets.contains("y"), "The Java project has no writable spawn point.");
            qToBigEndian<qint32>(world.spawn.x(), writable + spawn->scalarOffsets.at("x"));
            qToBigEndian<qint32>(world.spawn.y(), writable + spawn->scalarOffsets.at("y"));
        }
        bool removedTiles = false;
        std::set<std::pair<int, int>> oldTiles;
        for (std::size_t tileIndex = 0; tileIndex < surface.tiles.size(); ++tileIndex) {
            const auto &[origin, tile] = surface.tiles[tileIndex];
            oldTiles.emplace(origin.x() / TileSize, origin.y() / TileSize);
            if (!world.bounds.intersects(QRect(origin, QSize(TileSize, TileSize)))) {
                removedTiles = true;
                continue;
            }
            const int offset = tile->number("minHeight");
            const int ceiling = tile->number("maxHeight", 128) > offset ? int(tile->number("maxHeight")) : 128;
            const bool tall = tile->number("tall");
            const auto heights = array(*tile, tall ? "tallHeightMap" : "heightMap");
            const auto waters = array(*tile, tall ? "tallWaterLevel" : "waterLevel");
            const auto materials = array(*tile, "terrain");
            bool ignored = false;
            const auto masks = layers(*tile, ignored);
            for (auto original = masks.combined.cbegin(); original != masks.combined.cend(); ++original) {
                if (!world.combinedLayers.contains(original.key())) {
                    deferred.push_back({key, tileIndex, original.key(), false, {}, true, true});
                }
            }
            std::map<std::tuple<QString, bool, bool>, std::size_t> pending;
            const auto writableLayer = [&](const QString &name, QByteArrayView original, int index, int width, int length, bool bits, bool custom = false) {
                if (const auto previous = pending.find({name, custom, bits}); previous != pending.end()) {
                    auto &bytes = deferred[previous->second].bytes;
                    if (index + width > bytes.size()) { bytes.resize(index + width, '\0'); }
                    return bytes.data() + index;
                }
                if (index + width <= original.size()) { return offsetOf(original, "Missing Java tile layer buffer.", index, width); }
                QByteArray bytes(original.isEmpty() ? length : index + width, name == "Biome" && !custom ? char(255) : char(0));
                if (!original.isEmpty()) {
                    const auto *current = offsetOf(original, "Missing Java tile layer buffer.", 0, original.size());
                    std::copy_n(current, original.size(), bytes.data());
                }
                pending.emplace(std::tuple{name, custom, bits}, deferred.size());
                return deferred.emplace_back(DeferredLayer{key, tileIndex, name, bits, std::move(bytes), custom}).bytes.data() + index;
            };
            const auto patchBit = [&](const QString &name, QByteArrayView bits, int index, bool enabled, bool chunk = false, bool custom = false) {
                auto *word = writableLayer(name, bits, index / 64 * 8, 8, chunk ? 8 : TileArea / 8, true, custom);
                const quint64 mask = 1ULL << (index % 64);
                const auto previous = qFromBigEndian<quint64>(word);
                qToBigEndian(enabled ? previous | mask : previous & ~mask, word);
            };
            for (auto layer = world.groundCover.cbegin(); layer != world.groundCover.cend(); ++layer) {
                const auto before = masks.groundCover.constFind(layer.key());
                const auto bits = before != masks.groundCover.cend() ? before->second : QByteArrayView{};
                if (bits.isEmpty() && layer->painted.isEmpty()) { continue; }
                for (int i = 0; i < TileArea; ++i) {
                    const QPoint point = origin + QPoint(i % TileSize, i / TileSize);
                    const bool painted = world.hasGroundCover(layer.value(), point);
                    if (painted != bit(bits, i)) { patchBit(layer.key(), bits, i, painted, false, true); }
                }
            }
            for (auto layer = world.tunnelLayers.cbegin(); layer != world.tunnelLayers.cend(); ++layer) {
                const auto before = masks.groundCover.constFind(layer.key());
                const auto bits = before != masks.groundCover.cend() ? before->second : QByteArrayView{};
                if (bits.isEmpty() && layer->painted.isEmpty()) { continue; }
                for (int i = 0; i < TileArea; ++i) {
                    const bool painted = world.hasBitLayer(layer.key(), origin + QPoint(i % TileSize, i / TileSize));
                    if (painted != bit(bits, i)) { patchBit(layer.key(), bits, i, painted, false, true); }
                }
            }
            for (auto layer = world.plantLayers.cbegin(); layer != world.plantLayers.cend(); ++layer) {
                const auto before = masks.groundCover.constFind(layer.key());
                const auto bits = before != masks.groundCover.cend() ? before->second : QByteArrayView{};
                if (bits.isEmpty() && layer->painted.isEmpty()) { continue; }
                for (int i = 0; i < TileArea; ++i) {
                    const bool painted = world.hasBitLayer(layer.key(), origin + QPoint(i % TileSize, i / TileSize));
                    if (painted != bit(bits, i)) { patchBit(layer.key(), bits, i, painted, false, true); }
                }
            }
            for (auto layer = world.undergroundPockets.cbegin(); layer != world.undergroundPockets.cend(); ++layer) {
                const auto before = masks.undergroundPockets.constFind(layer.key());
                const auto nibbles = before != masks.undergroundPockets.cend() ? before->second : QByteArrayView{};
                if (nibbles.isEmpty() && layer->painted.isEmpty()) { continue; }
                for (int i = 0; i < TileArea; ++i) {
                    const auto value = world.pocketIntensity(layer.value(), origin + QPoint(i % TileSize, i / TileSize));
                    if (value == nibble(nibbles, i)) { continue; }
                    auto *byte = writableLayer(layer.key(), nibbles, i / 2, 1, TileArea / 2, false, true);
                    const int shift = i % 2 * 4;
                    *byte = char((quint8(*byte) & ~(15 << shift)) | (value << shift));
                }
            }
            for (auto layer = world.objectLayers.cbegin(); layer != world.objectLayers.cend(); ++layer) {
                const auto before = masks.objects.constFind(layer.key());
                const auto nibbles = before != masks.objects.cend() ? before->second : QByteArrayView{};
                if (nibbles.isEmpty() && layer->painted.isEmpty()) { continue; }
                for (int i = 0; i < TileArea; ++i) {
                    const auto value = world.objectIntensity(layer.value(), origin + QPoint(i % TileSize, i / TileSize));
                    if (value == nibble(nibbles, i)) { continue; }
                    auto *byte = writableLayer(layer.key(), nibbles, i / 2, 1, TileArea / 2, false, true);
                    const int shift = i % 2 * 4;
                    *byte = char((quint8(*byte) & ~(15 << shift)) | (value << shift));
                }
            }
            for (auto layer = world.combinedLayers.cbegin(); layer != world.combinedLayers.cend(); ++layer) {
                const auto old = masks.combined.constFind(layer.key());
                const auto current = layer->tiles.constFind(origin);
                if (current == layer->tiles.cend()) {
                    if (old != masks.combined.cend()) { deferred.push_back({key, tileIndex, layer.key(), false, {}, true, true}); }
                    continue;
                }
                require(current->size() == TileArea / 2, "A Combined Layer has an invalid tile buffer.");
                if (old == masks.combined.cend()) {
                    deferred.push_back({key, tileIndex, layer.key(), false, *current, true});
                } else if (QByteArrayView(*current) != old->second) {
                    auto *target = offsetOf(old->second, "Missing Combined Layer buffer.", 0, current->size());
                    std::copy(current->cbegin(), current->cend(), target);
                }
            }
            const Cell cropped{.present = false};
            const auto editedAt = [&](QPoint point) -> const Cell & {
                return world.bounds.contains(point) ? world.at(point) : cropped;
            };
            std::array<int, 64> presentPerChunk{};
            std::array<bool, 64> changedPresence{};
            for (int i = 0; i < TileArea; ++i) {
                const QPoint point = origin + QPoint(i % TileSize, i / TileSize);
                const int chunk = tileChunk(i);
                const bool present = editedAt(point).present;
                presentPerChunk[chunk] += present;
                changedPresence[chunk] |= present != initial.at(point).present;
            }
            for (int chunk = 0; chunk < 64; ++chunk) {
                const bool absent = presentPerChunk[chunk] == 0;
                if (changedPresence[chunk] && absent != bit(masks.absent, chunk)) {
                    patchBit("NotPresent", masks.absent, chunk, absent, true);
                }
            }
            std::array<bool, 64> expandedSelection{};
            for (int i = 0; i < TileArea; ++i) {
                const QPoint point = origin + QPoint(i % TileSize, i / TileSize);
                const auto &old = initial.at(point);
                const auto &edited = editedAt(point);
                const int chunk = tileChunk(i);
                if (!edited.present && presentPerChunk[chunk] != 0 && (old.present || bit(masks.absent, chunk))) {
                    if (!bit(masks.absentBlocks, i)) { patchBit("NotPresentBlock", masks.absentBlocks, i, true); }
                    if (!bit(masks.empty, i)) { patchBit("Void", masks.empty, i, true); }
                }
                if (old == edited) { continue; }
                if (edited.present && !old.present && bit(masks.absentBlocks, i)) {
                    patchBit("NotPresentBlock", masks.absentBlocks, i, false);
                }
                if (edited.present && old.readOnly != edited.readOnly) {
                    patchBit("ReadOnly", masks.readOnly, chunk, edited.readOnly, true);
                }
                if (edited.present && old.populate != edited.populate) {
                    patchBit("Populate", masks.populate, chunk, edited.populate, true);
                }
                if (edited.present && old.selected != edited.selected) {
                    if (!bit(masks.selectedChunks, chunk)) {
                        patchBit("SelectionBlock", masks.selectedBlocks, i, edited.selected);
                    } else if (!expandedSelection[chunk]) {
                        expandedSelection[chunk] = true;
                        patchBit("SelectionChunk", masks.selectedChunks, chunk, false, true);
                        const QPoint corner(i % TileSize & ~15, i / TileSize & ~15);
                        for (int z = corner.y(); z < corner.y() + 16; ++z) {
                            for (int x = corner.x(); x < corner.x() + 16; ++x) {
                                const auto &cell = editedAt(origin + QPoint(x, z));
                                const bool selected = cell.present && cell.selected;
                                const int index = z * TileSize + x;
                                if (selected || bit(masks.selectedBlocks, index)) {
                                    patchBit("SelectionBlock", masks.selectedBlocks, index, selected);
                                }
                            }
                        }
                    }
                }
                if ((edited.present || (edited.hasHiddenHeightSample && (!old.present || edited.storedAbsent))) &&
                    old.rawHeight() != edited.rawHeight()) {
                    const qint64 raw = qint64(edited.rawHeight()) + qint64(MinY - offset) * 256;
                    require(tall ? raw >= std::numeric_limits<qint32>::min() && raw <= std::numeric_limits<qint32>::max()
                                 : (edited.height >= offset && edited.height <= ceiling - 1 && raw >= 0 && raw <= 65535),
                            "An edited column is outside the Java project's raw height range.");
                    if (tall) { qToBigEndian<qint32>(raw, offsetOf(heights, "Missing Java height buffer.", i * 4, 4)); }
                    else { qToBigEndian<quint16>(raw, offsetOf(heights, "Missing Java height buffer.", i * 2, 2)); }
                }
                // Absent columns with a hidden height sample keep their full data, as Java stores it under NotPresent.
                if (!edited.present && !edited.storedAbsent) { continue; }
                if (!old.present || old.water != edited.water) {
                    require(edited.water >= offset && edited.water <= ceiling - 1,
                            "An edited water level is outside the Java project's build height.");
                    const int raw = edited.water - offset;
                    if (tall) { qToBigEndian<quint16>(raw, offsetOf(waters, "Missing Java water buffer.", i * 2, 2)); }
                    else { *offsetOf(waters, "Missing Java water buffer.", i, 1) = char(raw); }
                }
                if (!old.present || old.terrain != edited.terrain) {
                    *offsetOf(materials, "Missing Java terrain buffer.", i, 1) = char(javaTerrainId(edited.terrain));
                }
                const bool storedBiome = i < masks.biomes.size() && quint8(masks.biomes[i]) != 255;
                if (old.present ? old.biome != edited.biome || old.biomeExplicit != edited.biomeExplicit
                                : storedBiome || edited.biomeExplicit) {
                    *writableLayer("Biome", masks.biomes, i, 1, TileArea, false) =
                        char(edited.biomeExplicit || (old.present && edited.biome != Biome::Plains) ?
                             javaBiomeId(edited.biome) : 255);
                }
                const auto patchNibble = [&](const QString &name, quint8 before, quint8 after, QByteArrayView mask) {
                    if (before == after) { return; }
                    auto *byte = writableLayer(name, mask, i / 2, 1, TileArea / 2, false);
                    const int shift = (i % 2) * 4;
                    *byte = char((quint8(*byte) & ~(15 << shift)) | (after << shift));
                };
                patchNibble("Resources", old.present ? old.resourceLevel : nibble(masks.resources, i), edited.resourceLevel, masks.resources);
                patchNibble("Caverns", old.present ? old.cavernLevel : nibble(masks.caverns, i), edited.cavernLevel, masks.caverns);
                patchNibble("Chasms", old.present ? old.chasmLevel : nibble(masks.chasms, i), edited.chasmLevel, masks.chasms);
                patchNibble("Caves", old.present ? old.caveLevel : nibble(masks.caves, i), edited.caveLevel, masks.caves);
                patchNibble("Annotations", old.annotation, edited.annotation, masks.annotations);
                const auto storedLayers = old.present ? old.layers :
                    (bit(masks.lava, i) ? quint8(Layer::Lava) : 0) | (bit(masks.frost, i) ? quint8(Layer::Frost) : 0) |
                    (bit(masks.empty, i) ? quint8(Layer::Void) : 0);
                const auto changed = quint8(storedLayers ^ edited.layers);
                constexpr quint8 supported = quint8(Layer::Lava) | quint8(Layer::Frost) | quint8(Layer::Void);
                require((changed & ~supported) == 0, "An edited layer cannot be written to the original Java project yet.");
                if (changed & quint8(Layer::Lava)) { patchBit("FloodWithLava", masks.lava, i, hasLayer(edited, Layer::Lava)); }
                if (changed & quint8(Layer::Frost)) { patchBit("Frost", masks.frost, i, hasLayer(edited, Layer::Frost)); }
                if (changed & quint8(Layer::Void)) { patchBit("Void", masks.empty, i, hasLayer(edited, Layer::Void)); }
                for (int tree = 0; tree < int(TreeLayers.size()); ++tree) {
                    patchNibble(JavaTreeLayerClasses[tree], old.present ? old.forest[tree] : nibble(masks.forests[tree], i), edited.forest[tree],
                                masks.forests[tree]);
                }
            }
        }
        std::vector<QPoint> addedTiles;
        for (int z = world.bounds.top() >> 7; z <= world.bounds.bottom() >> 7; ++z) {
            for (int x = world.bounds.left() >> 7; x <= world.bounds.right() >> 7; ++x) {
                const QRect tile(x * TileSize, z * TileSize, TileSize, TileSize);
                if (!oldTiles.contains({x, z}) && hasTileData(world, tile)) { addedTiles.push_back({x, z}); }
            }
        }
        if (removedTiles || !addedTiles.empty()) { deferredMaps.push_back({key, &world, std::move(addedTiles)}); }
    }
    if (!deferred.empty() || !deferredMaps.empty() || !newDimensions.empty() || !materialEdits.empty() ||
        !layerEdits.empty() || !customLayerEdits.empty() || !combinedLayerEdits.empty() || !annotationEdits.empty() || !caveEdits.empty() || !treeEdits.empty() ||
        !factoryEdits.empty() || !exportSettingsEdits.empty() || optionsChanged) {
        auto graph = java::read(std::move(data));
        const auto *structuralRoot = findWorld(graph);
        if (optionsChanged) { patchWorldOptions(graph, const_cast<Object &>(*structuralRoot), project.options); }
        const auto structuralDimensions = findDimensions(*structuralRoot);
        QMap<DimensionKey, Surface> surfaces;
        std::vector<JavaTileLayerBuffer> updates;
        updates.reserve(deferred.size());
        for (auto &edit : deferred) {
            auto surface = surfaces.constFind(edit.dimension);
            if (surface == surfaces.cend()) {
                surface = surfaces.insert(edit.dimension, surfaceOf(*structuralRoot, edit.dimension, structuralDimensions.value(edit.dimension)));
            }
            updates.push_back({surface->tiles.at(edit.tileIndex).tile, std::move(edit.layer), edit.bitLayer, std::move(edit.bytes),
                               edit.custom, surface->dimension, edit.remove});
        }
        std::vector<JavaTileMapEdit> tileMaps;
        for (auto &edit : deferredMaps) {
            tileMaps.push_back({structuralDimensions.value(edit.dimension), edit.world, std::move(edit.addedTiles)});
        }
        std::vector<JavaTerrainLayerEdit> terrainLayers;
        for (const auto &[key, settings, subsurface] : layerEdits) {
            terrainLayers.push_back({structuralDimensions.value(key), settings, subsurface});
        }
        std::vector<JavaCustomLayerEdit> customLayers;
        for (auto &[key, world, id, original] : customLayerEdits) {
            customLayers.push_back({structuralDimensions.value(key), world, std::move(id), std::move(original)});
        }
        std::vector<JavaCombinedLayerEdit> combinedLayers;
        for (auto &[key, world, original] : combinedLayerEdits) {
            combinedLayers.push_back({structuralDimensions.value(key), world, std::move(original)});
        }
        std::vector<JavaAnnotationEdit> annotations;
        for (const auto &[key, settings] : annotationEdits) { annotations.push_back({structuralDimensions.value(key), settings}); }
        std::vector<JavaTreeSettingsEdit> trees;
        for (const auto &[key, settings] : treeEdits) { trees.push_back({structuralDimensions.value(key), settings}); }
        std::vector<JavaExportSettingsEdit> exportSettings;
        for (const auto &[key, settings, populate, biomes] : exportSettingsEdits) { exportSettings.push_back({structuralDimensions.value(key), settings, populate, biomes}); }
        std::vector<JavaCavePatchEdit> cavePatches;
        for (const auto &[key, layer, settings, changes] : caveEdits) {
            cavePatches.push_back({structuralDimensions.value(key), layer, settings, changes});
        }
        std::vector<JavaFactoryTransformEdit> factoryTransforms;
        for (const auto &[key, transforms] : factoryEdits) { factoryTransforms.push_back({structuralDimensions.value(key), transforms}); }
        patchJavaProject(graph, *structuralRoot, std::move(updates), tileMaps, newDimensions, materialEdits, terrainLayers, customLayers, combinedLayers,
                         annotations, cavePatches, trees,
                         dataPacksChanged ? std::optional(project.options.dataPacks) : std::nullopt, factoryTransforms, exportSettings);
        data = java::write(graph);
    }
    const auto compressed = altered ? nbt::zip(data, true) : QByteArray{};
    const auto output = altered ? QByteArrayView(compressed) : source;
    if (file.write(output.constData(), output.size()) != output.size() || !file.commit()) {
        throw std::runtime_error(file.errorString().toStdString());
    }
}

} // namespace wp
