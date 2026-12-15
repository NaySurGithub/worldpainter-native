#include "mcp_server.h"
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
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace wp {
namespace {
constexpr auto Revision = "2025-11-25";
constexpr auto Modern = "2026-07-28";
constexpr auto ProtocolKey = "io.modelcontextprotocol/protocolVersion";
const QJsonObject ServerInfo{{"name", "worldpainter-native"}, {"version", "0.1.0"}};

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
        QJsonArray tools{
            tool("world_info", "Describe the open terrain project and its editable bounds.", schema(), true),
            tool("terrain_sample", "Read one terrain column at Minecraft X and Z.", schema({{"x", coordinate}, {"z", coordinate}},
                                                                                       {"x", "z"}), true),
            tool("terrain_stamp", "Apply a single brush tick to the open terrain as one undoable edit.",
                schema({{"x", coordinate}, {"z", coordinate}, {"radius", integerSchema(1, 256)},
                        {"strength", integerSchema(1, 100)}, {"tool", QJsonObject{{"type", "string"}, {"enum", QJsonArray{
                             "raise", "lower", "smooth", "flatten", "erode", "flood", "lava", "sponge", "mountain", "pyramid", "rotated_pyramid"}}}},
                        {"invert", QJsonObject{{"type", "boolean"}}}}, {"x", "z", "tool"}), false),
            tool("dimension_select", "Switch to a playable dimension in the open project.",
                schema({{"dimension", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"overworld", "nether", "end"}}}}},
                       {"dimension"}), false),
            tool("terrain_undo", "Undo the most recent terrain edit in this MCP session.", schema(), false),
            tool("terrain_redo", "Redo the most recently undone terrain edit in this MCP session.", schema(), false)
        };
        if (nativeTarget()) { tools.append(tool("project_save", "Save the current terrain to the configured native project.", schema(), false)); }
        if (!exportTarget_.isEmpty()) { tools.append(tool("minecraft_export", "Write a new Java 1.21.11 save to the configured destination.", schema(), false)); }
        return tools;
    }

    QJsonObject call(const QString &tool, const QJsonObject &arguments) {
        const auto &world = document_.world();
        if (tool == "world_info") {
            QJsonArray dimensions;
            for (const auto key : document_.dimensions()) { dimensions.append(dimensionName(key)); }
            return {{"name", world.name}, {"seed", QString::number(world.seed)}, {"seaLevel", world.seaLevel},
                {"dimension", dimensionName(document_.activeDimension())}, {"dimensions", dimensions},
                {"bounds", QJsonObject{{"x", world.bounds.x()}, {"z", world.bounds.y()},
                                       {"width", world.bounds.width()}, {"length", world.bounds.height()}}},
                {"spawn", QJsonObject{{"x", world.spawn.x()}, {"z", world.spawn.y()}}},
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
            return {{"x", point.x()}, {"z", point.y()}, {"height", cell.height}, {"rawHeight", cell.rawHeight()},
                    {"water", cell.water}, {"material", name(cell.terrain)}, {"biome", name(cell.biome)}};
        }
        if (tool == "terrain_stamp") {
            static const QHash<QString, Tool> types{{"raise", Tool::Raise}, {"lower", Tool::Lower}, {"smooth", Tool::Smooth},
                {"flatten", Tool::Flatten}, {"erode", Tool::Erode}, {"flood", Tool::Flood}, {"lava", Tool::Flood}, {"sponge", Tool::Drain},
                {"mountain", Tool::Ridge}, {"pyramid", Tool::Pyramid}, {"rotated_pyramid", Tool::RotatedPyramid}};
            const auto point = location(arguments);
            const auto selected = arguments.value("tool").toString();
            if (!world.contains(point) || !types.contains(selected)) { throw std::invalid_argument("Choose a supported tool and a point inside the map."); }
            Brush brush;
            brush.tool = types.value(selected);
            brush.radius = integer(arguments, "radius", 1, 256, 24);
            brush.strength = integer(arguments, "strength", 1, 100, 55);
            brush.floodWithLava = selected == "lava";
            const auto invert = arguments.value("invert");
            if (!invert.isUndefined() && !invert.isBool()) { throw std::invalid_argument("invert must be a boolean."); }
            const auto step = document_.history().index();
            document_.applyBrush(brush, point, invert.toBool());
            return {{"changed", document_.history().index() != step}, {"height", world.at(point).height}};
        }
        if (tool == "terrain_undo" || tool == "terrain_redo") {
            auto &history = document_.history();
            const int previous = history.index();
            if (tool == "terrain_undo") { history.undo(); }
            else { history.redo(); }
            return {{"changed", history.index() != previous}};
        }
        if (tool == "project_save" && nativeTarget()) {
            QLockFile lock(target_ + ".mcp.lock");
            if (!lock.tryLock(0)) { throw std::runtime_error("Another MCP process is saving this project."); }
            if (fingerprint(target_) != version_) { throw std::runtime_error("The project file changed after it was opened. Restart this MCP session to load it."); }
            writeWorkspace(document_.project(), target_);
            version_ = fingerprint(target_);
            document_.history().setClean();
            return {{"path", target_}};
        }
        if (tool == "minecraft_export" && !exportTarget_.isEmpty()) {
            exportAnvil(document_.project(), exportTarget_);
            return {{"path", exportTarget_}};
        }
        throw std::invalid_argument("Unknown or unavailable tool.");
    }

    bool nativeTarget() const { return target_.endsWith(".wpnative", Qt::CaseInsensitive); }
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
    parser.addOption({"project", "Open a .wpnative or .world project. Native paths also allow project_save.", "path"});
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
