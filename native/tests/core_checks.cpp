#include "anvil.h"
#include "legacy_world.h"
#include "nbt.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char *description) {
    if (!condition) { throw std::runtime_error(description); }
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        using namespace wp;
        QTemporaryDir temporary;
        require(temporary.isValid(), "temporary directory");
        QDir dir(temporary.path());
        auto world = generate(QStringLiteral("Alder Coast 🌲"), QRect(-32, -32, 64, 64), 4242, 62, Landscape::Flat);
        Document document;
        document.replace(world);
        const QPoint point(-16, -12);
        const auto initial = document.world().at(point);
        Brush brush;
        brush.radius = 6;
        document.applyBrush(brush, point);
        const auto raised = document.world().at(point);
        require(raised.height > initial.height, "raise brush");
        document.history().undo();
        require(document.world().at(point) == initial, "undo height brush");
        document.history().redo();
        require(document.world().at(point) == raised, "redo height brush");
        document.setSpawn(point);
        require(document.world().spawn == point, "spawn setter");
        document.history().undo();
        require(document.world().spawn == world.spawn, "undo spawn");
        document.resizeWorld(QRect(-64, -64, 128, 128));
        require(document.world().at(point) == raised, "resize preserves terrain");
        document.history().undo();
        require(document.world().bounds == world.bounds, "undo resize");
        world = document.world();
        world.at({16, 16}).terrain = Terrain::Terracotta;
        world.at({16, 16}).biome = Biome::Badlands;
        world.at({-2, -2}).layers = quint8(Layer::Snow);
        world.at({-3, -3}).layers = quint8(Layer::Void);
        world.at({-4, -4}).water = 70;
        world.at({-4, -4}).layers = quint8(Layer::Frost);
        world.at({-5, -5}).water = 78;
        world.at({-5, -5}).layers = quint8(Layer::Lava);
        const auto project = dir.filePath("world.wpnative");
        writeProject(world, project);
        const auto reopened = readProject(project);
        require(reopened.cells == world.cells && reopened.name == world.name && reopened.bounds == world.bounds &&
                reopened.seed == world.seed, "native project round trip");
        const auto png = dir.filePath("terrain.png");
        writeHeightMap(world, png);
        const auto fromPng = readHeightMap(png, "Image", MinY, MaxY, 62);
        require(std::abs(fromPng.cells[0].height - world.cells[0].height) < 0.01f, "16-bit height map round trip");
        const auto minecraft = dir.filePath("export");
        exportAnvil(world, minecraft);
        const auto imported = importAnvil(minecraft);
        require(imported.name == world.name && imported.seed == world.seed && imported.bounds == world.bounds &&
                imported.spawn == world.spawn, "Minecraft metadata round trip");
        require(imported.at({16, 16}).terrain == Terrain::Terracotta, "Minecraft material round trip");
        require(imported.at({-2, -2}).layers & quint8(Layer::Snow), "Minecraft snow round trip");
        require(imported.at({-3, -3}).layers & quint8(Layer::Void), "Minecraft void round trip");
        require(imported.at({-4, -4}).water == 70 && (imported.at({-4, -4}).layers & quint8(Layer::Frost)),
                "Minecraft frost round trip");
        require(imported.at({-5, -5}).water == 78 && (imported.at({-5, -5}).layers & quint8(Layer::Lava)),
                "Minecraft lava round trip");
        require(importAnvil(minecraft, QRect(-16, 0, 32, 16)).bounds == QRect(-16, 0, 32, 16), "Minecraft crop");
        const auto newMinecraft = dir.filePath("java26");
        exportAnvil(world, newMinecraft, {.edition = ExportSettings::Edition::Java261});
        const auto imported26 = importAnvil(newMinecraft);
        require(imported26.name == world.name && imported26.seed == world.seed && imported26.bounds == world.bounds &&
                imported26.spawn == world.spawn && imported26.at({16, 16}).terrain == Terrain::Terracotta,
                "Java Edition 26.1 metadata and terrain round trip");
        bool cancelled = false;
        const auto cancelPath = dir.filePath("cancelled");
        try { exportAnvil(world, cancelPath, {}, [](int) { return false; }); }
        catch (const std::runtime_error &) { cancelled = true; }
        require(cancelled && !QFileInfo::exists(cancelPath), "cancelled export leaves no partial save");
        if (argc > 1) {
            for (const auto *fixture : {"WPGUI/src/test/resources/Generated World.world",
                                        "WPCore/src/test/resources/testset/test-v2.3.6-1.world"}) {
                const auto loaded = readLegacyWorld(QDir(QString::fromLocal8Bit(argv[1])).filePath(fixture));
                require(!loaded.world.cells.isEmpty() && loaded.world.bounds.width() >= 128,
                        "Java WorldPainter fixture import");
                const auto cleanPath = dir.filePath("unchanged.world");
                writeLegacyCopy(loaded.sourceBytes, loaded.world, cleanPath);
                QFile clean(cleanPath);
                require(clean.open(QIODevice::ReadOnly) && clean.readAll() == loaded.sourceBytes,
                        "unchanged Java copy byte identity");
                auto edited = loaded.world;
                const auto point = edited.spawn;
                auto &cell = edited.at(point);
                cell.height = std::max(cell.height - 1, 0.0f);
                cell.terrain = Terrain::Sand;
                const auto modifiedPath = dir.filePath("edited.world");
                writeLegacyCopy(loaded.sourceBytes, edited, modifiedPath);
                const auto modified = readLegacyWorld(modifiedPath);
                require(modified.world.at(point) == edited.at(point), "Java copy preserves edited columns");
                if (argc > 3 && QString::fromLatin1(fixture).endsWith("Generated World.world")) {
                    writeLegacyCopy(loaded.sourceBytes, edited, QString::fromLocal8Bit(argv[3]));
                }
            }
        }
        if (argc > 2) { exportAnvil(world, QString::fromLocal8Bit(argv[2])); }
        std::cout << "Terrain editing, file workflows, and Java project imports passed.\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
