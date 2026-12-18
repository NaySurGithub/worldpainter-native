#include <limits>
#include "mcp_server.h"
#include "generation.h"
#include "custom_objects.h"
#include "plants.h"
#include "biome_studio.h"
#include "anvil.h"
#include "legacy_world.h"
#include "upstream_terrain.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHash>
#include <QLockFile>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace wp {
namespace {
constexpr auto Revision = "2025-11-25";
constexpr auto Modern = "2026-07-28";
constexpr auto ProtocolKey = "io.modelcontextprotocol/protocolVersion";
const QJsonObject ServerInfo{{"name", "worldpainter-native"}, {"version", "0.1.0"}};
constexpr std::array paintLayers{Layer::Deciduous, Layer::Pine, Layer::Swamp, Layer::Jungle, Layer::Snow, Layer::Frost, Layer::Sand, Layer::Void, Layer::Lava,
                                 Layer::Resources, Layer::Caverns, Layer::Chasms, Layer::Caves, Layer::ReadOnly, Layer::Populate, Layer::Annotations};
const QStringList editions{"1.21.11", "26.1", "1.20.5", "1.19", "1.18", "1.17", "1.15", "1.12", "mcregion"};

QByteArray fingerprint(const QString &path) {
    if (!QFileInfo::exists(path)) { return {}; }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { throw std::runtime_error(file.errorString().toStdString()); }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) { throw std::runtime_error(file.errorString().toStdString()); }
    return hash.result();
}

QJsonObject schema(QJsonObject fields = {}, QJsonArray required = {}) {
    return {{"type", "object"}, {"properties", std::move(fields)}, {"required", std::move(required)},
            {"additionalProperties", false}};
}

QJsonObject integerSchema(int minimum, int maximum) {
    return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

bool boolean(const QJsonObject &params, const QString &name, bool fallback = false) {
    const auto value = params.value(name);
    if (value.isUndefined()) { return fallback; }
    if (!value.isBool()) { throw std::invalid_argument(QStringLiteral("%1 must be a boolean.").arg(name).toStdString()); }
    return value.toBool();
}

template <typename Enum> Enum paletteValue(const QString &entry, Enum count) {
    for (int i = 0; i < int(count); ++i) {
        const auto choice = Enum(i);
        if (entry.compare(QString::fromLatin1(name(choice)), Qt::CaseInsensitive) == 0) { return choice; }
    }
    throw std::invalid_argument("Choose a known palette name for the specified brush.");
}

QJsonArray brushNames() {
    QJsonArray shapes;
    for (int i = 0; i < int(BrushShape::Count); ++i) { shapes.append(QString::fromLatin1(name(BrushShape(i)))); }
    return shapes;
}

QJsonObject tool(const char *name, const char *description, QJsonObject input, bool readOnly) {
    return {{"name", QString::fromLatin1(name)}, {"description", QString::fromLatin1(description)},
        {"inputSchema", std::move(input)}, {"annotations", QJsonObject{{"readOnlyHint", readOnly}}}};
}

int integer(const QJsonObject &params, const QString &name, int min, int max, std::optional<int> fallback = {}) {
    const auto value = params.value(name);
    if (value.isUndefined() && fallback) { return *fallback; }
    const auto number = value.toDouble(std::numeric_limits<double>::quiet_NaN());
    if (!std::isfinite(number) || std::trunc(number) != number || number < min || number > max) {
        throw std::invalid_argument(QStringLiteral("%1 must be an integer from %2 to %3.").arg(name).arg(min).arg(max).toStdString());
    }
    return int(number);
}

QPoint location(const QJsonObject &arguments) {
    return {integer(arguments, "x", -30000000, 30000000), integer(arguments, "z", -30000000, 30000000)};
}

QJsonArray customLayers(const World &world, std::optional<QPoint> point = std::nullopt) {
    QJsonArray layers;
    for (auto it = world.groundCover.cbegin(); it != world.groundCover.cend(); ++it) {
        QJsonObject layer{{"id", it.key()}, {"name", it->settings.name}, {"type", "Ground Cover"}};
        if (point) { layer["value"] = world.hasGroundCover(it.value(), *point); }
        layers.append(layer);
    }
    for (auto it = world.tunnelLayers.cbegin(); it != world.tunnelLayers.cend(); ++it) {
        QJsonObject layer{{"id", it.key()}, {"name", it->name}, {"type", "Custom Cave/Tunnel"}};
        if (point) { layer["value"] = world.hasBitLayer(it.key(), *point); }
        else {
            static const char *modes[]{"fixed height", "constant depth", "inverted depth", "floor dimension", "fixed height above floor"};
            layer["floorMode"] = modes[int(it->floorMode)];
            layer["floorLevel"] = it->floorLevel;
            layer["roofMode"] = modes[int(it->roofMode)];
            layer["roofLevel"] = it->roofLevel;
            if (it->floodLevel != std::numeric_limits<int>::min()) { layer["floodLevel"] = it->floodLevel; layer["floodWithLava"] = it->floodWithLava; }
        }
        layers.append(layer);
    }
    for (auto it = world.plantLayers.cbegin(); it != world.plantLayers.cend(); ++it) {
        QJsonObject layer{{"id", it.key()}, {"name", it->name}, {"type", "Plants"}};
        if (point) {
            layer["value"] = world.hasBitLayer(it.key(), *point);
        } else {
            QJsonArray plants;
            const auto &catalog = plantCatalog();
            for (int i = 0; i < int(it->plants.size()) && i < int(catalog.size()); ++i) {
                const auto &plant = it->plants[i];
                if (!plant || plant->occurrence <= 0) { continue; }
                plants.append(QJsonObject{{"plant", QString::fromUtf8(catalog[i].name)}, {"occurrence", plant->occurrence},
                                          {"growthFrom", plant->growthFrom}, {"growthTo", plant->growthTo}});
            }
            layer["plants"] = plants;
        }
        layers.append(layer);
    }
    for (auto it = world.undergroundPockets.cbegin(); it != world.undergroundPockets.cend(); ++it) {
        QJsonObject layer{{"id", it.key()}, {"name", it->name}, {"type", "Underground Pockets"}};
        if (point) { layer["value"] = world.pocketIntensity(it.value(), *point); }
        layers.append(layer);
    }
    for (auto it = world.objectLayers.cbegin(); it != world.objectLayers.cend(); ++it) {
        QJsonObject layer{{"id", it.key()}, {"name", it->name}, {"type", "Custom Objects"}};
        if (point) {
            layer["value"] = world.objectIntensity(it.value(), *point);
        } else {
            QJsonArray objects;
            for (const auto &object : it->objects) {
                objects.append(QJsonObject{{"name", object.name}, {"frequency", object.attributes.frequency},
                                           {"size", QJsonArray{object.size.x, object.size.y, object.size.z}}});
            }
            layer["objects"] = objects;
            layer["density"] = it->density;
        }
        layers.append(layer);
    }
    for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
        QJsonObject layer{{"id", it.key()}, {"name", it->name}, {"type", "Combined Layer"}, {"paintable", true},
                          {"export", it->exportLayer}};
        if (point) {
            layer["value"] = it->intensityAt(*point);
        } else {
            QJsonArray components;
            for (const auto &component : it->components) {
                components.append(QJsonObject{{"id", component.id}, {"factor", component.factor}});
            }
            layer["components"] = components;
            layer["terrain"] = it->terrain;
            layer["biome"] = it->biome;
            layer["applyTerrainAndBiome"] = it->applyTerrainAndBiome;
        }
        layers.append(layer);
    }
    return layers;
}

CustomLayerTarget customLayerTarget(const World &world, const QJsonValue &value) {
    const auto id = value.toString();
    const bool cover = world.groundCover.contains(id), pockets = world.undergroundPockets.contains(id), combined = world.combinedLayers.contains(id);
    const bool plants = world.plantLayers.contains(id), objects = world.objectLayers.contains(id), tunnel = world.tunnelLayers.contains(id);
    if (int(cover) + int(pockets) + int(combined) + int(plants) + int(objects) + int(tunnel) != 1) { throw std::invalid_argument("Choose a unique custom layer ID from world_info."); }
    using Type = CustomLayerTarget::Type;
    return {cover ? Type::GroundCover : pockets ? Type::UndergroundPockets : plants ? Type::Plants : objects ? Type::Objects
            : tunnel ? Type::Tunnel : Type::Combined, id};
}

void chooseBrushLayer(const World &world, Brush &brush, const QString &name, const QJsonValue &layerId) {
    if (!layerId.isUndefined()) {
        auto layer = customLayerTarget(world, layerId);
        if (layer.type == CustomLayerTarget::Type::GroundCover || layer.type == CustomLayerTarget::Type::Plants ||
            layer.type == CustomLayerTarget::Type::Tunnel) {
            brush.groundCover = std::move(layer.id);
        }
        else if (layer.type == CustomLayerTarget::Type::UndergroundPockets || layer.type == CustomLayerTarget::Type::Objects) {
            brush.undergroundPockets = std::move(layer.id);
        }
        else { brush.combinedLayer = std::move(layer.id); }
        return;
    }
    if (name.isEmpty()) { throw std::invalid_argument("Supply a layer name or a layerId from world_info."); }
    // The old native Trees layer is now WorldPainter's Deciduous forest.
    if (name.compare(QStringLiteral("Trees"), Qt::CaseInsensitive) == 0) {
        brush.layer = Layer::Deciduous;
        return;
    }
    for (const auto layer : paintLayers) {
        if (name.compare(QString::fromLatin1(wp::name(layer)), Qt::CaseInsensitive) == 0) {
            brush.layer = layer;
            return;
        }
    }
    int matches = 0;
    for (auto it = world.groundCover.cbegin(); it != world.groundCover.cend(); ++it) {
        if (name.compare(it->settings.name, Qt::CaseInsensitive) == 0) { brush.groundCover = it.key(); ++matches; }
    }
    for (auto it = world.plantLayers.cbegin(); it != world.plantLayers.cend(); ++it) {
        if (name.compare(it->name, Qt::CaseInsensitive) == 0) { brush.groundCover = it.key(); ++matches; }
    }
    for (auto it = world.tunnelLayers.cbegin(); it != world.tunnelLayers.cend(); ++it) {
        if (name.compare(it->name, Qt::CaseInsensitive) == 0) { brush.groundCover = it.key(); ++matches; }
    }
    for (auto it = world.undergroundPockets.cbegin(); it != world.undergroundPockets.cend(); ++it) {
        if (name.compare(it->name, Qt::CaseInsensitive) == 0) { brush.undergroundPockets = it.key(); ++matches; }
    }
    for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
        if (name.compare(it->name, Qt::CaseInsensitive) == 0) { brush.combinedLayer = it.key(); ++matches; }
    }
    for (auto it = world.objectLayers.cbegin(); it != world.objectLayers.cend(); ++it) {
        if (name.compare(it->name, Qt::CaseInsensitive) == 0) { brush.undergroundPockets = it.key(); ++matches; }
    }
    if (matches == 0) { throw std::invalid_argument("Choose a known layer name for the layer brush."); }
    if (matches > 1) { throw std::invalid_argument("Several custom layers have that name. Supply a layerId from world_info."); }
}

QJsonObject invalidRequest(QJsonValue id, int code, QString message, QJsonObject data = {}) {
    QJsonObject error{{"code", code}, {"message", std::move(message)}};
    if (!data.isEmpty()) { error["data"] = std::move(data); }
    return {{"jsonrpc", "2.0"}, {"id", std::move(id)}, {"error", std::move(error)}};
}

class Session {
public:
    Session(QString target, QString exportTarget) : target_(std::move(target)), exportTarget_(std::move(exportTarget)) {
        if (!target_.isEmpty()) {
            version_ = fingerprint(target_);
            if (!version_.isEmpty()) {
                document_.replace(target_.endsWith(".world", Qt::CaseInsensitive) ? readLegacyWorld(target_).project()
                                                                                 : readWorkspace(target_));
                return;
            }
        }
        document_.replace(generateUpstreamTerrain("Untitled World", QRect(-1, -1, 2, 2), 0, {}));
    }

    QJsonObject message(const QJsonObject &request) {
        const auto id = request.value("id");
        const auto method = request.value("method").toString();
        if (request.value("jsonrpc") != "2.0" || method.isEmpty()) {
            return invalidRequest(id.isUndefined() ? QJsonValue::Null : id, -32600, "Invalid JSON-RPC request");
        }
        const auto params = request.value("params").toObject();
        const auto requestedVersion = params.value("_meta").toObject().value(ProtocolKey).toString();
        const bool modern = requestedVersion == Modern;
        if (id.isUndefined()) {
            if (method == "notifications/initialized" && legacyInitializing_) { legacyReady_ = true; }
            return {};
        }
        if (!requestedVersion.isEmpty() && !modern) {
            return invalidRequest(id, -32022, "Unsupported protocol version",
                                  {{"requested", requestedVersion}, {"supported", QJsonArray{Modern, Revision, "2025-06-18", "2025-03-26"}}});
        }
        QJsonObject result;
        if (method == "server/discover" && modern) {
            result = {{"supportedVersions", QJsonArray{Modern, Revision, "2025-06-18", "2025-03-26"}},
                      {"capabilities", QJsonObject{{"tools", QJsonObject{}}}},
                      {"_meta", QJsonObject{{"io.modelcontextprotocol/serverInfo", ServerInfo}}}};
        } else if (method == "initialize" && !modern) {
            const auto protocol = params.value("protocolVersion").toString();
            auto selected = protocol == "2025-06-18" || protocol == "2025-03-26" ? protocol : QString::fromLatin1(Revision);
            result = {{"protocolVersion", selected}, {"capabilities", QJsonObject{{"tools", QJsonObject{}}}},
                      {"serverInfo", ServerInfo}};
            legacyInitializing_ = true;
            legacyReady_ = false;
        } else if (method == "ping") {
            result = {};
        } else if (!modern && !legacyReady_) {
            return invalidRequest(id, -32002, "Initialize the MCP session first");
        } else if (method == "tools/list") {
            result["tools"] = availableTools();
        } else if (method == "tools/call") {
            const auto name = params.value("name").toString();
            try {
                if (!params.value("arguments").isUndefined() && !params.value("arguments").isObject()) {
                    throw std::invalid_argument("Tool arguments must be a JSON object.");
                }
                const auto payload = call(name, params.value("arguments").toObject());
                result = {{"structuredContent", payload}, {"content", QJsonArray{QJsonObject{{"type", "text"},
                    {"text", QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))}}}}};
            } catch (const std::exception &error) {
                result = {{"isError", true}, {"content", QJsonArray{QJsonObject{{"type", "text"},
                    {"text", QString::fromUtf8(error.what())}}}}};
            }
        } else {
            return invalidRequest(id, -32601, "Unknown method");
        }
        if (modern) { result["resultType"] = "complete"; }
        return {{"jsonrpc", "2.0"}, {"id", id}, {"result", result}};
    }

private:
    QJsonArray availableTools() const {
        const auto coordinate = integerSchema(-30000000, 30000000);
        const QJsonObject ruleSchema{{"type", "array"}, {"items", QJsonObject{{"type", "object"}, {"properties", QJsonObject{
            {"biome", QJsonObject{{"type", "string"}, {"description", "A studio preset name (Forest, Pine taiga, Desert, Beach, Snowy mountain, "
                                                                     "Swamp, Jungle, Mesa, Mushroom island, Flower meadow) or a studio biome id."}}},
            {"minHeight", QJsonObject{{"type", "integer"}}}, {"maxHeight", QJsonObject{{"type", "integer"}}},
            {"minSlope", QJsonObject{{"type", "number"}}}, {"maxSlope", QJsonObject{{"type", "number"}}},
            {"underwater", QJsonObject{{"type", "boolean"}}}}}, {"required", QJsonArray{"biome"}}}}};
        const QJsonObject flag{{"type", "boolean"}};
        QJsonArray tools{
            tool("world_info", "Describe the open terrain project, its bounds, custom materials, and custom layers.", schema(), true),
            tool("terrain_sample", "Read one terrain column at Minecraft X and Z.", schema({{"x", coordinate}, {"z", coordinate}},
                                                                                       {"x", "z"}), true),
            tool("terrain_stamp", "Apply a single brush tick to the open terrain as one undoable edit.",
                schema({{"x", coordinate}, {"z", coordinate}, {"radius", integerSchema(0, 256)}, {"rotation", integerSchema(-360, 360)},
                        {"strength", integerSchema(1, 100)}, {"tool", QJsonObject{{"type", "string"}, {"enum", QJsonArray{
                             "raise", "lower", "smooth", "flatten", "erode", "flood", "lava", "river", "sponge", "mountain", "pyramid", "rotated_pyramid",
                             "material", "biome", "layer", "select"}}}},
                        {"shape", QJsonObject{{"type", "string"}, {"enum", brushNames()}}},
                        {"selection", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"anywhere", "inside", "outside"}}}},
                        {"target", QJsonObject{{"type", "string"}, {"description", "The WorldPainter palette name for material, biome, or layer painting."}}},
                        {"layerId", QJsonObject{{"type", "string"}, {"description", "A custom layer ID from world_info for the layer brush."}}},
                        {"onlyOnLayerId", QJsonObject{{"type", "string"}, {"description", "Only edit columns painted with this custom layer."}}},
                        {"exceptOnLayerId", QJsonObject{{"type", "string"}, {"description", "Skip columns painted with this custom layer."}}},
                        {"annotationColor", integerSchema(1, 15)},
                        {"fillMode", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"paint", "raise", "raise_and_paint", "raise_and_theme"}}}},
                        {"pressure", QJsonObject{{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
                        {"pencil", QJsonObject{{"type", "boolean"}, {"description", "Paint like WorldPainter's Pencil: no dithering, and radius 0 paints single columns."}}},
                        {"toX", QJsonObject{{"type", "integer"}, {"description", "With pencil, draw a straight line from x, z to toX, toZ."}}},
                        {"toZ", QJsonObject{{"type", "integer"}}},
                        {"invert", QJsonObject{{"type", "boolean"}}}}, {"x", "z", "tool"}), false),
            tool("selection_copy", "Paste the current selection with its upper-left corner at X and Z as one undoable edit.",
                schema({{"x", coordinate}, {"z", coordinate}, {"height", flag}, {"materials", flag}, {"fluids", flag},
                        {"layers", flag}, {"biomes", flag}, {"replaceLayers", flag}, {"annotations", flag},
                        {"createNewTiles", flag}, {"blendEdges", flag}}, {"x", "z"}), false),
            tool("combined_layer_apply", "Convert a Combined Layer's paint into its terrain, biome and component layers as one undoable edit.",
                schema({{"layerId", QJsonObject{{"type", "string"}, {"description", "A Combined Layer ID from world_info."}}}}, {"layerId"}), false),
            tool("object_place", "Stamp an object file (.schematic, .schem, .nbt, .bo2 or .bo3) onto the terrain at X and Z as one undoable edit. "
                 "It exports block for block where placed; its origin sits on the terrain plus heightOffset.",
                schema({{"file", QJsonObject{{"type", "string"}, {"description", "Absolute path of the object file."}}},
                        {"x", coordinate}, {"z", coordinate}, {"rotation", integerSchema(0, 3)}, {"mirror", integerSchema(0, 2)},
                        {"heightOffset", integerSchema(-256, 256)}}, {"file", "x", "z"}), false),
            tool("generate_terrain",
                 "Replace the open project with new terrain and paint Biome Studio biomes on it by elevation, slope and water. "
                 "Give a plain description (for example \"a snowy mountain range with pine forests and beaches, seed 7\") and/or explicit "
                 "settings; explicit settings win. Rules are tried in order and the first match paints a column.",
                 schema({{"description", QJsonObject{{"type", "string"}}},
                         {"name", QJsonObject{{"type", "string"}}},
                         {"landscape", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"archipelago", "mountains", "hills", "flat"}}}},
                         {"width", integerSchema(64, 4096)}, {"depth", integerSchema(64, 4096)},
                         {"seed", QJsonObject{{"type", "integer"}}}, {"seaLevel", integerSchema(-64, 300)},
                         {"rules", ruleSchema}}, {}), false),
            tool("paint_biome_rules", "Paint Biome Studio biomes on the existing terrain by elevation, slope and water, as one undoable edit.",
                 schema({{"rules", ruleSchema}}, {"rules"}), false),
            tool("object_list", "List the objects placed by hand in the open dimension with their footprints.", schema(), true),
            tool("object_remove", "Remove the hand-placed objects whose footprint touches a rectangle, as one undoable edit.",
                schema({{"x", coordinate}, {"z", coordinate}, {"width", integerSchema(1, 65536)}, {"depth", integerSchema(1, 65536)}},
                       {"x", "z", "width", "depth"}), false),
            tool("studio_presets", "List the Biome Studio's ready-made biomes as JSON descriptions to start from.", schema(), true),
            tool("studio_list", "List the Biome Studio biomes in the open dimension with their JSON descriptions.", schema(), true),
            tool("studio_save",
                 "Create or update a Biome Studio biome from a JSON description, as one undoable edit. The biome is saved as a "
                 "Combined Layer that WorldPainter reads; paint it with terrain_stamp (tool layer, layerId). Description fields: "
                 "name, description, color (#rrggbb), ground [{block, weight}], cover {blocks, thickness, density}, "
                 "plants {density 0-100, list [{plant, weight, growthFrom, growthTo}]}, trees {deciduous, pine, swamp, jungle: 0-100}, "
                 "objects {density, spacing, list [{file, frequency, randomRotation}]}, minecraftBiome (for example forest).",
                 schema({{"biome", QJsonObject{{"type", "object"}}},
                         {"id", QJsonObject{{"type", "string"}, {"description", "A biome id from studio_list to update it."}}},
                         {"objectsDirectory", QJsonObject{{"type", "string"}, {"description", "Folder for relative object file paths."}}}},
                        {"biome"}), false),
            tool("studio_remove", "Remove a Biome Studio biome and its parts as one undoable edit.",
                 schema({{"id", QJsonObject{{"type", "string"}}}}, {"id"}), false),
            tool("dimension_select", "Switch to a playable dimension in the open project.",
                schema({{"dimension", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"overworld", "nether", "end"}}}}},
                       {"dimension"}), false),
            tool("terrain_undo", "Undo the most recent terrain edit in this MCP session.", schema(), false),
            tool("terrain_redo", "Redo the most recently undone terrain edit in this MCP session.", schema(), false)
        };
        if (!target_.isEmpty()) { tools.append(tool("project_save", "Save the current terrain to the configured project file.", schema(), false)); }
        if (!exportTarget_.isEmpty()) {
            tools.append(tool("minecraft_export", "Write a new Minecraft Java save to the configured destination.",
                schema({{"version", QJsonObject{{"type", "string"}, {"enum", QJsonArray::fromStringList(editions)}}},
                        {"worldPainterEncoding", flag},
                        {"subsurface", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"project", "stone_and_deepslate", "stone"}}}},
                        {"resources", flag}, {"caves", flag}, {"caveDecorations", flag},
                        {"lighting", flag}, {"fluidTicks", flag}}), false));
        }
        return tools;
    }

    QJsonObject call(const QString &tool, const QJsonObject &arguments) {
        const auto &world = document_.world();
        if (tool == "world_info") {
            QJsonArray dimensions;
            for (const auto key : document_.dimensions()) { dimensions.append(dimensionName(key)); }
            QJsonArray materials;
            for (auto it = world.customTerrain.cbegin(); it != world.customTerrain.cend(); ++it) {
                materials.append(QJsonObject{{"slot", int(it.key()) - int(Terrain::CustomFirst) + 1}, {"name", world.terrainName(it.key())}});
            }
            const auto selection = document_.selectionBounds();
            return {{"name", world.name}, {"seed", QString::number(world.seed)}, {"seaLevel", world.seaLevel},
                {"dimension", dimensionName(document_.activeDimension())}, {"dimensions", dimensions},
                {"bounds", QJsonObject{{"x", world.bounds.x()}, {"z", world.bounds.y()},
                                       {"width", world.bounds.width()}, {"length", world.bounds.height()}}},
                {"spawn", QJsonObject{{"x", world.spawn.x()}, {"z", world.spawn.y()}}},
                {"selection", selection.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(QJsonObject{
                    {"x", selection.x()}, {"z", selection.y()}, {"width", selection.width()}, {"length", selection.height()}})},
                {"customMaterials", materials}, {"customLayers", customLayers(world)},
                {"modified", !document_.history().isClean()}};
        }
        if (tool == "dimension_select") {
            static const QHash<QString, DimensionKey> keys{{"overworld", Overworld}, {"nether", Nether}, {"end", End}};
            const auto dimension = arguments.value("dimension").toString();
            if (!keys.contains(dimension) || !document_.dimensions().contains(keys.value(dimension))) {
                throw std::invalid_argument("This project does not contain the requested playable dimension.");
            }
            document_.setActiveDimension(keys.value(dimension));
            return {{"dimension", dimensionName(document_.activeDimension())}};
        }
        if (tool == "terrain_sample") {
            const auto point = location(arguments);
            if (!world.contains(point)) { throw std::invalid_argument("This terrain column is outside the editable world."); }
            const auto &cell = world.at(point);
            QJsonObject layers{{"Resources", cell.resourceLevel}, {"Caverns", cell.cavernLevel}, {"Chasms", cell.chasmLevel},
                               {"Caves", cell.caveLevel}, {"Annotations", cell.annotation}};
            for (int i = 0; i < int(TreeLayers.size()); ++i) {
                if (cell.forest[i]) { layers[QString::fromLatin1(name(TreeLayers[i]))] = cell.forest[i]; }
            }
            for (const auto layer : paintLayers) {
                if ((layer >= Layer::Resources && layer <= Layer::Caves) || layer == Layer::Annotations || treeLayerIndex(layer) >= 0) { continue; }
                if (hasLayer(cell, layer)) { layers[QString::fromLatin1(name(layer))] = true; }
            }
            return {{"x", point.x()}, {"z", point.y()}, {"height", cell.height}, {"rawHeight", cell.rawHeight()},
                    {"water", cell.water}, {"material", world.terrainName(cell.terrain)}, {"biome", name(cell.biome)},
                    {"selected", cell.selected}, {"layers", layers}, {"customLayers", customLayers(world, point)}};
        }
        if (tool == "terrain_stamp") {
            static const QHash<QString, Tool> types{{"raise", Tool::Raise}, {"lower", Tool::Lower}, {"smooth", Tool::Smooth},
                {"flatten", Tool::Flatten}, {"erode", Tool::Erode}, {"flood", Tool::Flood}, {"lava", Tool::Flood}, {"river", Tool::River}, {"sponge", Tool::Drain},
                {"mountain", Tool::Ridge}, {"pyramid", Tool::Pyramid}, {"rotated_pyramid", Tool::RotatedPyramid},
                {"material", Tool::Paint}, {"biome", Tool::Biome}, {"layer", Tool::Layer}, {"select", Tool::Select}};
            const auto point = location(arguments);
            const auto selected = arguments.value("tool").toString();
            if (!world.contains(point) || !types.contains(selected)) { throw std::invalid_argument("Choose a supported tool and a point inside the map."); }
            Brush brush;
            brush.tool = types.value(selected);
            brush.pencil = boolean(arguments, "pencil");
            brush.radius = integer(arguments, "radius", brush.pencil ? 0 : 1, 256, 24);
            brush.rotation = integer(arguments, "rotation", -360, 360, 0);
            brush.strength = integer(arguments, "strength", 1, 100, 55);
            brush.floodWithLava = selected == "lava";
            if (arguments.contains("shape")) { brush.shape = paletteValue(arguments.value("shape").toString(), BrushShape::Count); }
            if (arguments.contains("selection")) {
                static const QStringList filters{"anywhere", "inside", "outside"};
                const int filter = filters.indexOf(arguments.value("selection").toString());
                if (filter < 0) { throw std::invalid_argument("Choose a supported selection filter."); }
                brush.selection = SelectionFilter(filter);
            }
            if (arguments.contains("fillMode")) {
                static const QStringList modes{"paint", "raise", "raise_and_paint", "raise_and_theme"};
                const int mode = modes.indexOf(arguments.value("fillMode").toString());
                if (mode < 0 || (brush.tool != Tool::Paint && brush.tool != Tool::Biome && brush.tool != Tool::Layer)) {
                    throw std::invalid_argument("Choose a supported fill mode and a material, biome, or layer tool.");
                }
                brush.fillMode = FillMode(mode + 1);
            }
            const auto target = arguments.value("target").toString();
            if (arguments.contains("onlyOnLayerId")) { brush.onlyOn = customLayerTarget(world, arguments.value("onlyOnLayerId")); }
            if (arguments.contains("exceptOnLayerId")) { brush.exceptOn = customLayerTarget(world, arguments.value("exceptOnLayerId")); }
            const bool paints = brush.fillMode != FillMode::Raise && brush.fillMode != FillMode::RaiseAndTheme;
            if (paints && brush.tool == Tool::Paint) {
                const auto custom = std::find_if(world.customTerrain.cbegin(), world.customTerrain.cend(), [&](const auto &material) {
                    return !material.name.isEmpty() && target.compare(material.name, Qt::CaseInsensitive) == 0;
                });
                brush.terrain = custom == world.customTerrain.cend() ? paletteValue(target, Terrain::Count) : custom.key();
                if (isCustomTerrain(brush.terrain) && !world.customTerrain.contains(brush.terrain)) {
                    throw std::invalid_argument("This custom material is not configured in the project.");
                }
            }
            if (paints && brush.tool == Tool::Biome) { brush.biome = paletteValue(target, Biome::Count); }
            if (paints && brush.tool == Tool::Layer) {
                chooseBrushLayer(world, brush, target, arguments.value("layerId"));
                if (brush.layer == Layer::Annotations) { brush.annotation = integer(arguments, "annotationColor", 1, 15, 14); }
            }
            const auto pressureValue = arguments.value("pressure");
            const double pressure = pressureValue.isUndefined() ? 1 : pressureValue.toDouble(-1);
            if (!std::isfinite(pressure) || pressure < 0 || pressure > 1) { throw std::invalid_argument("pressure must be a number from 0 to 1."); }
            const auto step = document_.history().index();
            if (brush.pencil && arguments.contains("toX") && arguments.contains("toZ")) {
                const QPoint to(integer(arguments, "toX", -30000000, 30000000, point.x()), integer(arguments, "toZ", -30000000, 30000000, point.y()));
                document_.beginStroke(brush, point, boolean(arguments, "invert"), float(pressure));
                document_.moveStroke(to, float(pressure));
                document_.endStroke();
            } else {
                document_.applyBrush(brush, point, boolean(arguments, "invert"), float(pressure));
            }
            return {{"changed", document_.history().index() != step}, {"height", world.at(point).height}};
        }
        if (tool == "selection_copy") {
            const auto point = location(arguments);
            const SelectionCopy options{
                .height = boolean(arguments, "height", true), .material = boolean(arguments, "materials", true),
                .fluids = boolean(arguments, "fluids", true), .layers = boolean(arguments, "layers", true),
                .biomes = boolean(arguments, "biomes", true), .replaceLayers = boolean(arguments, "replaceLayers", true),
                .annotations = boolean(arguments, "annotations"), .createNewTiles = boolean(arguments, "createNewTiles"),
                .blendEdges = boolean(arguments, "blendEdges")};
            return {{"changed", document_.copySelection(point, options)}};
        }
        if (tool == "studio_presets") {
            QJsonArray presets;
            for (const auto &preset : builtInStudioBiomes()) { presets.append(studioBiomeToJson(preset)); }
            return {{"presets", presets}};
        }
        if (tool == "studio_list") {
            QJsonArray biomes;
            for (const auto &id : studioBiomeIds(document_.world())) {
                biomes.append(QJsonObject{{"id", id}, {"biome", studioBiomeToJson(*readStudioBiome(document_.world(), id))}});
            }
            return {{"biomes", biomes}};
        }
        if (tool == "studio_save") {
            const auto id = arguments.value("id").toString();
            if (!id.isEmpty() && !readStudioBiome(document_.world(), id)) { throw std::invalid_argument("Choose a biome id from studio_list."); }
            auto biome = studioBiomeFromJson(arguments.value("biome").toObject(), arguments.value("objectsDirectory").toString());
            return {{"id", applyStudioBiome(document_, std::move(biome), id)}};
        }
        if (tool == "studio_remove") {
            const auto id = arguments.value("id").toString();
            if (!readStudioBiome(document_.world(), id)) { throw std::invalid_argument("Choose a biome id from studio_list."); }
            removeStudioBiome(document_, id);
            return {{"changed", true}};
        }
        if (tool == "generate_terrain" || tool == "paint_biome_rules") {
            const auto readRules = [&](const QJsonValue &value) {
                QVector<GenerationRule> rules;
                for (const auto &entry : value.toArray()) {
                    const auto rule = entry.toObject();
                    GenerationRule parsed{rule.value("biome").toString()};
                    if (parsed.biome.isEmpty()) { throw std::invalid_argument("Each rule needs a biome."); }
                    if (rule.contains("minHeight")) { parsed.minHeight = rule.value("minHeight").toInt(); }
                    if (rule.contains("maxHeight")) { parsed.maxHeight = rule.value("maxHeight").toInt(); }
                    if (rule.contains("minSlope")) { parsed.minSlope = rule.value("minSlope").toDouble(); }
                    if (rule.contains("maxSlope")) { parsed.maxSlope = rule.value("maxSlope").toDouble(); }
                    if (rule.contains("underwater")) { parsed.underwater = rule.value("underwater").toBool(); }
                    rules.append(parsed);
                }
                return rules;
            };
            GenerationResult result;
            QJsonObject summary;
            if (tool == "paint_biome_rules") {
                result = paintBiomeRules(document_, readRules(arguments.value("rules")));
            } else {
                auto request = generationFromDescription(arguments.value("description").toString());
                if (arguments.contains("name")) { request.name = arguments.value("name").toString(); }
                if (arguments.contains("landscape")) {
                    const auto landscape = arguments.value("landscape").toString();
                    request.landscape = landscape == "archipelago" ? Landscape::Archipelago : landscape == "mountains" ? Landscape::Mountains
                                      : landscape == "flat" ? Landscape::Flat : Landscape::Hills;
                }
                if (arguments.contains("width")) { request.width = arguments.value("width").toInt(); }
                if (arguments.contains("depth")) { request.depth = arguments.value("depth").toInt(); }
                if (arguments.contains("seed")) { request.seed = arguments.value("seed").toInteger(); }
                if (arguments.contains("seaLevel")) { request.seaLevel = arguments.value("seaLevel").toInt(); }
                if (arguments.contains("rules")) { request.rules = readRules(arguments.value("rules")); }
                result = generateTerrain(document_, request);
                static const char *landscapes[]{"archipelago", "mountains", "hills", "flat"};
                summary = QJsonObject{{"name", request.name}, {"landscape", landscapes[int(request.landscape)]}, {"width", request.width},
                                      {"depth", request.depth}, {"seed", request.seed}, {"seaLevel", request.seaLevel}};
            }
            QJsonObject painted;
            for (auto it = result.paintedColumns.cbegin(); it != result.paintedColumns.cend(); ++it) { painted.insert(it.key(), it.value()); }
            summary.insert("changed", true);
            summary.insert("biomes", QJsonArray::fromStringList(result.biomeIds));
            summary.insert("paintedColumns", painted);
            return summary;
        }
        if (tool == "object_place") {
            const auto file = arguments.value("file").toString();
            if (file.isEmpty() || !QFileInfo(file).isFile()) { throw std::invalid_argument("file must be an existing object file."); }
            document_.stampObject(loadCustomObject(file), location(arguments), arguments.value("rotation").toInt(),
                                  arguments.value("mirror").toInt(), arguments.value("heightOffset").toInt());
            const auto &stamp = document_.world().stamps.last();
            const auto footprint = stampFootprint(stamp);
            return {{"changed", true}, {"index", int(document_.world().stamps.size()) - 1}, {"y", stamp.z},
                    {"footprint", QJsonObject{{"x", footprint.x()}, {"z", footprint.y()}, {"width", footprint.width()}, {"depth", footprint.height()}}}};
        }
        if (tool == "object_list") {
            QJsonArray objects;
            for (const auto &stamp : document_.world().stamps) {
                const auto footprint = stampFootprint(stamp);
                objects.append(QJsonObject{{"name", stamp.object.name}, {"x", stamp.position.x()}, {"z", stamp.position.y()}, {"y", stamp.z},
                    {"rotation", stamp.rotation}, {"mirror", stamp.mirror},
                    {"footprint", QJsonObject{{"x", footprint.x()}, {"z", footprint.y()}, {"width", footprint.width()}, {"depth", footprint.height()}}}});
            }
            return {{"objects", objects}};
        }
        if (tool == "object_remove") {
            const auto before = document_.world().stamps.size();
            document_.removeStamps(QRect(location(arguments), QSize(arguments.value("width").toInt(), arguments.value("depth").toInt())));
            return {{"changed", document_.world().stamps.size() != before}, {"removed", int(before - document_.world().stamps.size())}};
        }
        if (tool == "combined_layer_apply") {
            const auto area = document_.applyCombinedLayer(arguments.value("layerId").toString());
            return {{"changed", !area.isEmpty()}};
        }
        if (tool == "terrain_undo" || tool == "terrain_redo") {
            auto &history = document_.history();
            const int previous = history.index();
            if (tool == "terrain_undo") { history.undo(); }
            else { history.redo(); }
            return {{"changed", history.index() != previous}};
        }
        if (tool == "project_save" && !target_.isEmpty()) {
            QLockFile lock(target_ + ".mcp.lock");
            if (!lock.tryLock(0)) { throw std::runtime_error("Another MCP process is saving this project."); }
            if (fingerprint(target_) != version_) { throw std::runtime_error("The project file changed after it was opened. Restart this MCP session to load it."); }
            const auto project = document_.project();
            if (target_.endsWith(".world", Qt::CaseInsensitive)) { writeLegacyCopy(project.legacySource, project, target_); }
            else { writeWorkspace(project, target_); }
            version_ = fingerprint(target_);
            document_.history().setClean();
            return {{"path", target_}};
        }
        if (tool == "minecraft_export" && !exportTarget_.isEmpty()) {
            const auto version = arguments.contains("version") ? arguments.value("version").toString() : editions.front();
            const int edition = editions.indexOf(version);
            if (edition < 0) { throw std::invalid_argument("Choose a supported Minecraft Java format."); }
            const bool compatible = boolean(arguments, "worldPainterEncoding");
            auto subsurface = compatible ? ExportSettings::Subsurface::Stone : ExportSettings::Subsurface::StoneAndDeepslate;
            if (arguments.contains("subsurface")) {
                static const QStringList materials{"project", "stone_and_deepslate", "stone"};
                const int material = materials.indexOf(arguments.value("subsurface").toString());
                if (material < 0) { throw std::invalid_argument("Choose a supported subsurface material setting."); }
                subsurface = ExportSettings::Subsurface(material);
            }
            // The project's game type, difficulty, commands, structures and world border, as WorldPainter exports them.
            auto settings = exportSettingsFor(document_.options());
            settings.edition = ExportSettings::Edition(edition);
            settings.layout = compatible ? ExportSettings::Layout::WorldPainter : ExportSettings::Layout::ModernAnvil;
            settings.subsurface = subsurface;
            settings.starterChest = false;
            settings.includeResources = boolean(arguments, "resources");
            settings.includeCaverns = boolean(arguments, "caves");
            settings.includeCaveDecorations = boolean(arguments, "caveDecorations", true);
            settings.includeLighting = boolean(arguments, "lighting");
            settings.calculateLeafDistances = true;
            settings.scheduleFluids = boolean(arguments, "fluidTicks");
            exportAnvil(document_.project(), exportTarget_, settings);
            return {{"path", exportTarget_}};
        }
        throw std::invalid_argument("Unknown or unavailable tool.");
    }

    Document document_;
    QString target_;
    QString exportTarget_;
    QByteArray version_;
    bool legacyInitializing_ = false;
    bool legacyReady_ = false;
};

} // namespace

int runMcpServer(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    app.setApplicationName("WorldPainter Native");
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"mcp", "Run the MCP server over standard input and output."});
    parser.addOption({"project", "Open a .wpnative or .world project and enable project_save.", "path"});
    parser.addOption({"export", "An optional new save folder available to minecraft_export.", "directory"});
    parser.process(app);
    try {
        const auto project = parser.value("project");
        if (!project.isEmpty() && !project.endsWith(".world", Qt::CaseInsensitive) &&
            !project.endsWith(".wpnative", Qt::CaseInsensitive)) {
            throw std::invalid_argument("The project must have a .wpnative or .world extension.");
        }
        if (project.endsWith(".world", Qt::CaseInsensitive) && !QFileInfo(project).isFile()) {
            throw std::invalid_argument("The Java WorldPainter project does not exist.");
        }
        const auto destination = parser.value("export");
        Session server(project.isEmpty() ? QString{} : QFileInfo(project).absoluteFilePath(),
                       destination.isEmpty() ? QString{} : QFileInfo(destination).absoluteFilePath());
        constexpr qsizetype Limit = 16 * 1024 * 1024;
        QByteArray frame;
        while (std::cin.good()) {
            frame.clear();
            char byte = 0;
            bool exceeded = false;
            while (std::cin.get(byte) && byte != '\n') {
                if (frame.size() < Limit) { frame.push_back(byte); }
                else { exceeded = true; }
            }
            if (frame.isEmpty() && !exceeded) { continue; }
            const auto parsed = exceeded ? QJsonDocument{} : QJsonDocument::fromJson(frame);
            const auto response = parsed.isObject() ? server.message(parsed.object()) :
                invalidRequest(QJsonValue::Null, -32700, exceeded ? "Message exceeds the size limit" : "Invalid JSON request");
            if (!response.isEmpty()) { std::cout << QJsonDocument(response).toJson(QJsonDocument::Compact).constData() << std::endl; }
        }
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

} // namespace wp
