#include "biome_studio.h"
#include "mcp.h"
#include "anvil.h"
#include "custom_terrain.h"
#include "legacy_world.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>
#include <iostream>

namespace {
QJsonObject answer(const QJsonObject &message, bool modern = false) {
    const auto id = message.value("id");
    const auto method = message.value("method").toString();
    const auto params = message.value("params").toObject();
    QJsonObject result;
    if (method == "server/discover") {
        if (!modern) {
            return {{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", -32601}, {"message", "Unknown method"}}}};
        }
        result = {{"resultType", "complete"}, {"supportedVersions", QJsonArray{"2026-07-28"}},
                  {"capabilities", QJsonObject{{"tools", QJsonObject{}}}}, {"_meta", QJsonObject{
                    {"io.modelcontextprotocol/serverInfo", QJsonObject{{"name", "Modern Fixture"}, {"version", "1"}}}}}};
    } else if (method == "initialize") {
        result = {{"protocolVersion", "2025-11-25"}, {"capabilities", QJsonObject{{"tools", QJsonObject{}}}},
                  {"serverInfo", QJsonObject{{"name", "Fixture"}, {"version", "1"}}}};
    } else if (method == "tools/list") {
        const bool second = params.value("cursor") == "page-2";
        const QJsonObject schema{{"type", "object"}, {"properties", QJsonObject{
            {"biome", QJsonObject{{"type", "string"}, {"x-mcp-header", "Biome"}}}}}};
        result["tools"] = QJsonArray{QJsonObject{{"name", second ? "sample_biome" : "sample_height"},
                                               {"inputSchema", schema}}};
        if (!second) { result["nextCursor"] = "page-2"; }
    } else if (method == "tools/call") {
        result = {{"structuredContent", params.value("arguments")},
                  {"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", "Sample received"}}}}};
    }
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", result}};
}

int fixture() {
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto message = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        if (!message.contains("id")) { continue; }
        const auto bytes = QJsonDocument(answer(message)).toJson(QJsonDocument::Compact);
        std::cout << bytes.constData() << std::endl;
    }
    return 0;
}

class McpChecks : public QObject {
    Q_OBJECT
private slots:
    void stdio();
    void streamableHttp_data();
    void streamableHttp();
    void nativeServer();
    void nativeCustomLayers();
    void nativeObjectLayers();
    void placeObjectsAndGenerate();
    void editCombinedLayerInJavaProject();
    void paintPlantsInJavaProject();
};

void McpChecks::stdio() {
    wp::McpClient client;
    QSignalSpy tools(&client, &wp::McpClient::toolsChanged);
    QSignalSpy result(&client, &wp::McpClient::toolResult);
    QSignalSpy errors(&client, &wp::McpClient::error);
    client.connectLocal(QCoreApplication::applicationFilePath(), {"--fixture"});
    QTRY_VERIFY_WITH_TIMEOUT(tools.size() >= 2, 4000);
    QCOMPARE(tools.last().first().toJsonArray().size(), 2);
    client.callTool("sample_height", {{"x", -17}, {"z", 4}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 1, 4000);
    QCOMPARE(result[0][0].toJsonObject().value("structuredContent").toObject().value("x").toInt(), -17);
    QCOMPARE(errors.size(), 0);
    client.disconnectServer();
    QCOMPARE(tools.last().first().toJsonArray().size(), 0);
    QTest::qWait(100);
}

void McpChecks::streamableHttp_data() {
    QTest::addColumn<bool>("modern");
    QTest::newRow("session transport (2025-11-25)") << false;
    QTest::newRow("stateless transport (2026-07-28)") << true;
}

void McpChecks::streamableHttp() {
    QFETCH(bool, modern);
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    int rejected = 0;
    bool closed = false;
    bool initialized = false;
    connect(&server, &QTcpServer::newConnection, this, [&] {
        auto *socket = server.nextPendingConnection();
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
            auto request = socket->property("buffer").toByteArray() + socket->readAll();
            socket->setProperty("buffer", request);
            const auto bodyStart = request.indexOf("\r\n\r\n");
            if (bodyStart < 0) { return; }
            const auto header = request.first(bodyStart).toLower();
            QByteArray body = request.sliced(bodyStart + 4);
            const auto size = header.indexOf("content-length:");
            if (size >= 0) {
                const auto end = header.indexOf("\r\n", size);
                const int count = header.sliced(size + 15, end < 0 ? header.size() - size - 15 : end - size - 15).trimmed().toInt();
                if (body.size() < count) { return; }
                body.truncate(count);
            }
            const auto message = QJsonDocument::fromJson(body).object();
            const auto method = message.value("method").toString();
            const bool opening = method == "initialize";
            const bool discovery = method == "server/discover";
            const bool unsupported = discovery && !modern;
            const bool closing = request.startsWith("DELETE ");
            const bool allowsPost = header.contains("accept: application/json, text/event-stream");
            const auto protocol = message.value("params").toObject().value("_meta").toObject()
                .value("io.modelcontextprotocol/protocolVersion");
            const bool modernHeaders = !closing && !opening && header.contains("mcp-protocol-version: 2026-07-28") &&
                header.contains("mcp-method: " + method.toLatin1()) && protocol == "2026-07-28" &&
                (method != "tools/call" || (header.contains("mcp-name: sample_biome") &&
                                            request.first(bodyStart).contains("=?base64?asO2a3VsbAp0cmFpbA==?=")));
            const bool legacyHeaders = discovery || ((opening || (header.contains("mcp-session-id: test-mcp-session") &&
                header.contains("mcp-protocol-version: 2025-11-25"))) && (method != "tools/list" || initialized));
            const bool valid = (closing || allowsPost) && header.contains("authorization: bearer tool-test") &&
                (modern ? modernHeaders : legacyHeaders);
            const bool stream = method == "tools/call";
            const bool notification = !message.contains("id");
            QByteArray response;
            if (valid && !notification) {
                response = QJsonDocument(answer(message, modern)).toJson(QJsonDocument::Compact);
                if (stream) { response = QByteArray("event: message\r\ndata: ") + response + "\r\n\r\n"; }
            }
            if (!valid) { ++rejected; }
            if (valid && closing) { closed = true; }
            if (valid && method == "notifications/initialized") { initialized = true; }
            QByteArray headers = valid && !unsupported ? (notification ? "HTTP/1.1 202 Accepted\r\n" : "HTTP/1.1 200 OK\r\n")
                                       : "HTTP/1.1 400 Bad Request\r\n";
            if (opening) { headers += "Mcp-Session-Id: test-mcp-session\r\n"; }
            headers += stream ? "Content-Type: text/event-stream\r\n" : "Content-Type: application/json\r\n";
            socket->write(headers + "Connection: close\r\nContent-Length: " + QByteArray::number(response.size()) +
                          "\r\n\r\n" + response);
            socket->disconnectFromHost();
        });
    });
    wp::McpClient client;
    QSignalSpy result(&client, &wp::McpClient::toolResult);
    QSignalSpy tools(&client, &wp::McpClient::toolsChanged);
    QSignalSpy errors(&client, &wp::McpClient::error);
    client.connectHttp(QUrl(QStringLiteral("http://127.0.0.1:%1/mcp").arg(server.serverPort())), "tool-test");
    QTRY_VERIFY_WITH_TIMEOUT(tools.size() >= 2, 4000);
    QCOMPARE(tools.last().first().toJsonArray().size(), 2);
    const auto biome = modern ? QStringLiteral("jökull\ntrail") : QStringLiteral("taiga");
    client.callTool("sample_biome", {{"biome", biome}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 1, 4000);
    QCOMPARE(result[0][0].toJsonObject().value("structuredContent").toObject().value("biome").toString(), biome);
    client.disconnectServer();
    if (!modern) { QTRY_VERIFY_WITH_TIMEOUT(closed, 4000); }
    else { QVERIFY(!closed); }
    QCOMPARE(errors.size(), 0);
    QCOMPARE(rejected, 0);
}

void McpChecks::nativeServer() {
    const auto paths = QCoreApplication::arguments();
    QVERIFY(paths.size() >= 2);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QDir root(directory.path());
    const auto project = root.filePath("Agent World.wpnative");
    const auto destination = root.filePath("Minecraft Save");
    wp::McpClient client;
    QSignalSpy tools(&client, &wp::McpClient::toolsChanged);
    QSignalSpy result(&client, &wp::McpClient::toolResult);
    QSignalSpy errors(&client, &wp::McpClient::error);
    client.connectLocal(paths.at(1), {"--mcp", "--project", project, "--export", destination});
    QTRY_VERIFY_WITH_TIMEOUT(tools.size() >= 2, 4000);
    QCOMPARE(tools.last().first().toJsonArray().size(), 19);
    client.callTool("terrain_sample", {{"x", 0}, {"z", 0}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 1, 4000);
    const auto getLast = [&] { return result.last().first().toJsonObject(); };
    const double height = getLast().value("structuredContent").toObject().value("height").toDouble();
    client.callTool("terrain_stamp", {{"x", 0}, {"z", 0}, {"tool", "raise"}, {"radius", 5}, {"strength", 100}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 2, 4000);
    const auto raised = getLast().value("structuredContent").toObject();
    QVERIFY(raised.value("changed").toBool());
    QCOMPARE(raised.value("height").toDouble(), height + 4);
    client.callTool("terrain_undo", {});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 3, 4000);
    client.callTool("terrain_redo", {});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 4, 4000);
    client.callTool("terrain_stamp", {{"x", 4}, {"z", 4}, {"tool", "layer"}, {"target", "Resources"},
                                      {"shape", "Constant square"}, {"radius", 3}, {"strength", 100}, {"pressure", 0.75}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 5, 4000);
    QVERIFY(getLast().value("structuredContent").toObject().value("changed").toBool());
    client.callTool("terrain_sample", {{"x", 4}, {"z", 4}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 6, 4000);
    QCOMPARE(getLast().value("structuredContent").toObject().value("layers").toObject().value("Resources").toInt(), 12);
    client.callTool("terrain_stamp", {{"x", 4}, {"z", 4}, {"tool", "select"}, {"shape", "Constant square"}, {"radius", 2}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 7, 4000);
    QVERIFY(getLast().value("structuredContent").toObject().value("changed").toBool());
    client.callTool("terrain_sample", {{"x", 4}, {"z", 4}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 8, 4000);
    QVERIFY(getLast().value("structuredContent").toObject().value("selected").toBool());
    client.callTool("terrain_stamp", {{"x", 0}, {"z", 0}, {"tool", "raise"}, {"selection", "inside"}, {"radius", 1}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 9, 4000);
    QVERIFY(!getLast().value("structuredContent").toObject().value("changed").toBool());
    client.callTool("project_save", {});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 10, 4000);
    QVERIFY(QFileInfo::exists(project));
    QCOMPARE(double(wp::readProject(project).at({0, 0}).height), height + 4);
    client.callTool("minecraft_export", {{"version", "26.1"}, {"worldPainterEncoding", true}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 11, 10000);
    QVERIFY(QFileInfo::exists(QDir(destination).filePath("level.dat")));
    QVERIFY(QFileInfo::exists(QDir(destination).filePath("data/minecraft/world_gen_settings.dat")));
    QFile changed(project);
    QVERIFY(changed.open(QIODevice::Append));
    QCOMPARE(changed.write("edit", 4), 4);
    changed.close();
    client.callTool("project_save", {});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 12, 4000);
    QVERIFY(getLast().value("isError").toBool());
    client.callTool("world_info", {});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 13, 4000);
    const auto selection = getLast().value("structuredContent").toObject().value("selection").toObject();
    QVERIFY(selection.value("width").toInt() > 0);
    const int dx = 4 - selection.value("x").toInt();
    const int dz = 4 - selection.value("z").toInt();
    const QJsonObject pastedColumn{{"x", 260 + dx}, {"z", 6 + dz}};
    client.callTool("selection_copy", {{"x", 260}, {"z", 6}, {"createNewTiles", true}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 14, 4000);
    QVERIFY(getLast().value("structuredContent").toObject().value("changed").toBool());
    client.callTool("terrain_sample", pastedColumn);
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 15, 4000);
    QCOMPARE(getLast().value("structuredContent").toObject().value("layers").toObject().value("Resources").toInt(), 12);
    client.callTool("terrain_undo", {});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 16, 4000);
    QVERIFY(getLast().value("structuredContent").toObject().value("changed").toBool());
    client.callTool("terrain_sample", pastedColumn);
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 17, 4000);
    QVERIFY(getLast().value("isError").toBool());
    // A Pencil line of single columns: both ends and the middle get the material, the column beside it does not.
    client.callTool("terrain_stamp", {{"x", 10}, {"z", 10}, {"toX", 30}, {"toZ", 20}, {"tool", "material"}, {"target", "Sand"},
                                      {"pencil", true}, {"radius", 0}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 18, 4000);
    QVERIFY(getLast().value("structuredContent").toObject().value("changed").toBool());
    const auto material = [&](int x, int z, int count) {
        client.callTool("terrain_sample", {{"x", x}, {"z", z}});
        [&] { QTRY_COMPARE_WITH_TIMEOUT(result.size(), count, 4000); }();
        return getLast().value("structuredContent").toObject().value("material").toString();
    };
    QCOMPARE(material(10, 10, 19), QStringLiteral("Sand"));
    QCOMPARE(material(30, 20, 20), QStringLiteral("Sand"));
    QCOMPARE(material(20, 15, 21), QStringLiteral("Sand"));
    QVERIFY(material(20, 18, 22) != QStringLiteral("Sand"));
    // The Biome Studio: an AI picks a preset, adapts it, saves it and paints it.
    client.callTool("studio_presets", {});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 23, 4000);
    auto biome = getLast().value("structuredContent").toObject().value("presets").toArray().first().toObject();
    QVERIFY(!biome.value("name").toString().isEmpty());
    biome["name"] = "Agent forest";
    client.callTool("studio_save", {{"biome", biome}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 24, 4000);
    const auto studioId = getLast().value("structuredContent").toObject().value("id").toString();
    QVERIFY(studioId.startsWith("studio-"));
    client.callTool("studio_list", {});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 25, 4000);
    const auto listed = getLast().value("structuredContent").toObject().value("biomes").toArray();
    QCOMPARE(listed.size(), 1);
    QCOMPARE(listed.first().toObject().value("biome").toObject().value("name").toString(), QStringLiteral("Agent forest"));
    client.callTool("terrain_stamp", {{"x", 50}, {"z", 50}, {"tool", "layer"}, {"layerId", studioId}, {"radius", 3}, {"strength", 100}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 26, 4000);
    QVERIFY(getLast().value("structuredContent").toObject().value("changed").toBool());
    client.callTool("studio_save", {{"biome", QJsonObject{{"name", "Broken"}, {"plants", QJsonObject{{"list", QJsonArray{"Not a plant"}}}}}}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 27, 4000);
    QVERIFY(getLast().value("isError").toBool());
    client.callTool("studio_remove", {{"id", studioId}});
    QTRY_COMPARE_WITH_TIMEOUT(result.size(), 28, 4000);
    QVERIFY(getLast().value("structuredContent").toObject().value("changed").toBool());
    QCOMPARE(errors.size(), 0);
    client.disconnectServer();
    QTest::qWait(100);
}

void McpChecks::placeObjectsAndGenerate() {
    using namespace wp;
    const auto paths = QCoreApplication::arguments();
    QVERIFY(paths.size() >= 2);
    const auto tower = QFINDTESTDATA("fixtures/objects/tower.schematic");
    QVERIFY(!tower.isEmpty());
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto project = directory.filePath("Generated.wpnative");
    writeWorkspace(Project{{{Overworld, generate("Seed", QRect(0, 0, 128, 128), 3, 62, Landscape::Flat)}}}, project);
    McpClient client;
    QSignalSpy tools(&client, &McpClient::toolsChanged);
    QSignalSpy results(&client, &McpClient::toolResult);
    client.connectLocal(paths.at(1), {"--mcp", "--project", project});
    QTRY_VERIFY_WITH_TIMEOUT(tools.size() >= 2, 4000);
    const auto content = [&] { return results.last().first().toJsonObject().value("structuredContent").toObject(); };
    const auto isError = [&] { return results.last().first().toJsonObject().value("isError").toBool(); };
    int calls = 0;
    const auto call = [&](const QString &name, const QJsonObject &arguments) {
        client.callTool(name, arguments);
        ++calls;
        return QTest::qWaitFor([&] { return results.size() == calls; }, 20000);
    };
    QVERIFY(call("generate_terrain", {{"description", "small islands with beaches and a jungle, seed 9"}, {"name", "Agent Isles"}}));
    QVERIFY(!isError());
    QCOMPARE(content().value("landscape").toString(), QString("archipelago"));
    QCOMPARE(content().value("width").toInt(), 256);
    QCOMPARE(content().value("biomes").toArray().size(), 2);
    QVERIFY(call("paint_biome_rules", {{"rules", QJsonArray{QJsonObject{{"biome", "Desert"}, {"minHeight", 64}}}}}));
    QVERIFY(!isError());
    QVERIFY(call("paint_biome_rules", {{"rules", QJsonArray{QJsonObject{{"biome", "Lava lake"}}}}}));
    QVERIFY(isError());
    QVERIFY(call("object_place", {{"file", tower}, {"x", 0}, {"z", 0}, {"rotation", 2}, {"heightOffset", 1}}));
    QVERIFY(!isError());
    QCOMPARE(content().value("index").toInt(), 0);
    QVERIFY(call("object_place", {{"file", tower}, {"x", 40}, {"z", 30}}));
    QVERIFY(call("object_list", {}));
    const auto listed = content().value("objects").toArray();
    QCOMPARE(listed.size(), 2);
    QCOMPARE(listed[0].toObject().value("rotation").toInt(), 2);
    QVERIFY(call("object_remove", {{"x", 30}, {"z", 20}, {"width", 30}, {"depth", 30}}));
    QCOMPARE(content().value("removed").toInt(), 1);
    QVERIFY(call("object_place", {{"file", directory.filePath("missing.bo2")}, {"x", 0}, {"z", 0}}));
    QVERIFY(isError());
    QVERIFY(call("project_save", {}));
    QVERIFY(!isError());
    const auto saved = readWorkspace(project).dimensions.value(Overworld);
    QCOMPARE(saved.name, QString("Agent Isles"));
    QCOMPARE(saved.stamps.size(), 1);
    QVERIFY(!studioBiomeIds(saved).isEmpty());
}

void McpChecks::nativeObjectLayers() {
    using namespace wp;
    const auto paths = QCoreApplication::arguments();
    QVERIFY(paths.size() >= 2);
    const auto fixturePath = QFINDTESTDATA("fixtures/objects-1.21.11.world");
    QVERIFY(!fixturePath.isEmpty());
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto project = directory.filePath("Objects.wpnative");
    const auto imported = readLegacyWorld(fixturePath);
    writeWorkspace(imported.project(), project);
    McpClient client;
    QSignalSpy tools(&client, &McpClient::toolsChanged);
    QSignalSpy results(&client, &McpClient::toolResult);
    client.connectLocal(paths.at(1), {"--mcp", "--project", project});
    QTRY_VERIFY_WITH_TIMEOUT(tools.size() >= 2, 4000);
    const auto content = [&] { return results.last().first().toJsonObject().value("structuredContent").toObject(); };
    client.callTool("world_info", {});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 4000);
    bool listed = false;
    for (const auto layer : content().value("customLayers").toArray()) {
        if (layer.toObject().value("id").toString() == "Reference objects forest") {
            listed = layer.toObject().value("type").toString() == "Custom Objects" && layer.toObject().value("objects").toArray().size() == 3;
        }
    }
    QVERIFY(listed);
    client.callTool("terrain_stamp", {{"x", 90}, {"z", 40}, {"tool", "layer"}, {"layerId", "Reference objects forest"},
                                      {"shape", "Constant square"}, {"radius", 1}, {"strength", 100}});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 2, 4000);
    QVERIFY(content().value("changed").toBool());
    client.callTool("project_save", {});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 3, 4000);
    QCOMPARE(readWorkspace(project).dimensions.constFind(Overworld)->nibbleIntensity("Reference objects forest", {90, 40}), quint8(15));
}

void McpChecks::nativeCustomLayers() {
    using namespace wp;
    const auto paths = QCoreApplication::arguments();
    QVERIFY(paths.size() >= 2);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto project = directory.filePath("Custom layers.wpnative");
    auto world = generate("Ore field", {-32, -32, 64, 64}, 9, 62, Landscape::Flat);
    const CustomTerrain gravel{.name = "Gravel mix", .rows = {{legacyTerrainMaterial(13, 0), 3}}};
    world.customTerrain.insert(Terrain::CustomFirst, gravel);
    world.groundCover.insert("test-cover", GroundCoverLayer{.settings = {.name = "Coating", .material = gravel}});
    world.undergroundPockets.insert("test-deposit", UndergroundPockets{.name = "Coating", .terrain = Terrain::Gravel});
    writeProject(world, project);

    McpClient client;
    QSignalSpy tools(&client, &McpClient::toolsChanged);
    QSignalSpy results(&client, &McpClient::toolResult);
    QSignalSpy errors(&client, &McpClient::error);
    client.connectLocal(paths.at(1), {"--mcp", "--project", project});
    QTRY_VERIFY_WITH_TIMEOUT(tools.size() >= 2, 4000);
    const auto last = [&] { return results.last().first().toJsonObject(); };
    const auto content = [&] { return last().value("structuredContent").toObject(); };
    client.callTool("world_info", {});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 4000);
    const auto layers = content().value("customLayers").toArray();
    QCOMPARE(layers.size(), 2);
    QCOMPARE(layers.at(0).toObject().value("id").toString(), QStringLiteral("test-cover"));
    QCOMPARE(layers.at(1).toObject().value("id").toString(), QStringLiteral("test-deposit"));
    QCOMPARE(content().value("customMaterials").toArray().at(0).toObject().value("name").toString(), QStringLiteral("Gravel mix"));

    QJsonObject brush{{"x", -12}, {"z", 4}, {"tool", "layer"}, {"shape", "Constant square"}, {"radius", 1}, {"strength", 100}};
    brush["target"] = "Coating";
    client.callTool("terrain_stamp", brush);
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 2, 4000);
    QVERIFY(last().value("isError").toBool());
    brush.remove("target");
    brush["layerId"] = "test-cover";
    client.callTool("terrain_stamp", brush);
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 3, 4000);
    QVERIFY(content().value("changed").toBool());
    brush["layerId"] = "test-deposit";
    brush["pressure"] = 0.75;
    client.callTool("terrain_stamp", brush);
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 4, 4000);
    QVERIFY(content().value("changed").toBool());
    client.callTool("terrain_sample", {{"x", -12}, {"z", 4}});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 5, 4000);
    const auto sample = content().value("customLayers").toArray();
    QCOMPARE(sample.size(), 2);
    QVERIFY(sample.at(0).toObject().value("value").toBool());
    QCOMPARE(sample.at(1).toObject().value("value").toInt(), 12);
    QJsonObject filtered{{"x", -12}, {"z", 4}, {"tool", "raise"}, {"shape", "Constant square"}, {"radius", 3}, {"strength", 100},
                         {"onlyOnLayerId", "test-cover"}, {"exceptOnLayerId", "test-deposit"}};
    client.callTool("terrain_stamp", filtered);
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 6, 4000);
    QVERIFY(!content().value("changed").toBool());
    filtered.remove("exceptOnLayerId");
    client.callTool("terrain_stamp", filtered);
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 7, 4000);
    QVERIFY(content().value("changed").toBool());
    client.callTool("project_save", {});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 8, 4000);
    const auto reopened = readProject(project);
    QVERIFY(reopened.hasGroundCover(reopened.groundCover.value("test-cover"), {-12, 4}));
    QCOMPARE(reopened.pocketIntensity(reopened.undergroundPockets.value("test-deposit"), {-12, 4}), 12);
    QCOMPARE(reopened.at({-12, 4}).height, world.at({-12, 4}).height + 4);
    QCOMPARE(reopened.at({-9, 4}).height, world.at({-9, 4}).height);
    QCOMPARE(errors.size(), 0);
    client.disconnectServer();
    QTest::qWait(100);
}

} // namespace

void McpChecks::editCombinedLayerInJavaProject() {
    using namespace wp;
    const auto fixturePath = QFINDTESTDATA("fixtures/combined-layers.world");
    const auto paths = QCoreApplication::arguments();
    QVERIFY(!fixturePath.isEmpty() && paths.size() >= 2);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto project = directory.filePath("Combined layers.world");
    QVERIFY(QFile::copy(fixturePath, project));
    QFile::setPermissions(project, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    McpClient client;
    QSignalSpy tools(&client, &McpClient::toolsChanged);
    QSignalSpy results(&client, &McpClient::toolResult);
    client.connectLocal(paths.at(1), {"--mcp", "--project", project});
    QTRY_VERIFY_WITH_TIMEOUT(tools.size() >= 2, 4000);
    const auto response = [&] { return results.last().first().toJsonObject(); };
    const QString id = "Reference combined outer";
    client.callTool("terrain_stamp", {{"x", 14}, {"z", 18}, {"tool", "layer"}, {"layerId", id},
                                      {"shape", "Constant square"}, {"radius", 2}, {"strength", 50}});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 4000);
    QVERIFY(response()["structuredContent"].toObject()["changed"].toBool());
    client.callTool("terrain_stamp", {{"x", 14}, {"z", 18}, {"tool", "layer"}, {"layerId", id}, {"exceptOnLayerId", id},
                                      {"shape", "Constant square"}, {"radius", 1}, {"strength", 100}, {"invert", true}});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 2, 4000);
    QVERIFY(!response()["structuredContent"].toObject()["changed"].toBool());
    client.callTool("project_save", {});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 3, 4000);
    QVERIFY(!response()["isError"].toBool());
    const auto world = readLegacyWorld(project).world;
    QCOMPARE(world.combinedLayers.value(id).intensityAt({14, 18}), 8);
    client.callTool("combined_layer_apply", {{"layerId", id}});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 4, 4000);
    QVERIFY(response()["structuredContent"].toObject()["changed"].toBool());
    client.callTool("terrain_undo", {});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 5, 4000);
    QVERIFY(response()["structuredContent"].toObject()["changed"].toBool());
}

void McpChecks::paintPlantsInJavaProject() {
    using namespace wp;
    const auto fixturePath = QFINDTESTDATA("fixtures/plants-1.21.11.world");
    const auto paths = QCoreApplication::arguments();
    QVERIFY(!fixturePath.isEmpty() && paths.size() >= 2);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto project = directory.filePath("Plants.world");
    QVERIFY(QFile::copy(fixturePath, project));
    QFile::setPermissions(project, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    McpClient client;
    QSignalSpy tools(&client, &McpClient::toolsChanged);
    QSignalSpy results(&client, &McpClient::toolResult);
    client.connectLocal(paths.at(1), {"--mcp", "--project", project});
    QTRY_VERIFY_WITH_TIMEOUT(tools.size() >= 2, 4000);
    const auto response = [&] { return results.last().first().toJsonObject(); };
    const QString id = "Reference plants shore";
    client.callTool("world_info", {});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 4000);
    const auto layers = response()["structuredContent"].toObject()["customLayers"].toArray();
    QVERIFY(std::any_of(layers.cbegin(), layers.cend(), [&](const QJsonValue &layer) {
        return layer["id"].toString() == id && layer["type"].toString() == "Plants" && !layer["plants"].toArray().isEmpty();
    }));
    client.callTool("terrain_stamp", {{"x", 100}, {"z", 100}, {"tool", "layer"}, {"layerId", id},
                                      {"shape", "Constant square"}, {"radius", 2}, {"strength", 100}});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 2, 4000);
    QVERIFY(response()["structuredContent"].toObject()["changed"].toBool());
    client.callTool("project_save", {});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 3, 4000);
    QVERIFY(!response()["isError"].toBool());
    QVERIFY(readLegacyWorld(project).world.hasBitLayer(id, {100, 100}));
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc > 1 && QByteArrayView(argv[1]) == "--fixture") { return fixture(); }
    McpChecks test;
    return QTest::qExec(&test, argc > 1 ? 1 : argc, argv);
}

#include "mcp_checks.moc"
