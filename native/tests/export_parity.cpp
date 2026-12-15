#include "anvil.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <iostream>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    using namespace wp;
    try {
        QTemporaryDir directory;
        if (!directory.isValid()) { throw std::runtime_error("Could not create an export test directory."); }
        const auto bounds = QRect(0, 0, 128, 128);
        World world{.name = "Controlled Flat", .seed = 123, .seaLevel = MinY, .bounds = bounds, .spawn = {64, 64}};
        world.cells.fill(Cell{.height = 58, .terrain = Terrain::Stone}, 128 * 128);
        struct Fixture { const char *path; const char *sha256; };
        struct Case { const char *directory; ExportSettings::Edition edition; std::initializer_list<Fixture> files; bool resources = false; };
        const Case cases[]{
            {"1.21.11", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"}}},
            {"26.1", ExportSettings::Edition::Java261, {
                {"level.dat", "6d1b69f6e9d026c87e88a625c41560941037e03b45714c638080b9ab3558abe1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"data/minecraft/world_gen_settings.dat", "614d064988443f3f54d4c311756c1044432dcf33207072e13c06350ad6e509f8"},
                {"dimensions/minecraft/overworld/region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"}}},
            {"1.21.11-resources", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "4be4ae189f83bb7bae120a21fb8e547053accdde0b398a53bb3d609db7eedc34"}}, true},
        };
        int failures = 0;
        int argument = 1;
        for (const auto &test : cases) {
            const auto path = QDir(directory.path()).filePath(QString::fromLatin1(test.directory));
            const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false,
                .edition = test.edition, .layout = ExportSettings::Layout::WorldPainter,
                .subsurface = ExportSettings::Subsurface::Stone, .starterChest = true, .includeResources = test.resources,
                .clockMillis = 1700000000000LL};
            auto input = world;
            if (test.resources) {
                input.surfaceSettings = SurfaceSettings{.terrainSeed = 123, .minimumTopDepth = 3, .coverSteepTerrain = true,
                    .resourceMinimum = 8, .deposits = {
                        {"minecraft:coal_ore", 0, 319, 18, 82421607},
                        {"minecraft:diamond_ore", -64, 15, 7, 1099270954},
                        {"minecraft:iron_ore", -64, 319, 34, 719547928},
                        {"minecraft:gravel", -64, 319, 65, -1138481804},
                    }};
                for (int z = 29; z < 44; ++z) {
                    for (int x = 26; x < 42; ++x) { input.at({x, z}).resourceLevel = 15; }
                }
            }
            exportAnvil(input, path, options);
            for (const auto &fixture : test.files) {
                QFile native(QDir(path).filePath(QString::fromLatin1(fixture.path)));
                if (!native.open(QIODevice::ReadOnly)) { throw std::runtime_error(native.errorString().toStdString()); }
                const auto bytes = native.readAll();
                const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
                if (hash != fixture.sha256) {
                    ++failures;
                    std::cerr << test.directory << '/' << fixture.path << " expected " << fixture.sha256 << ", got "
                              << hash.constData() << '\n';
                }
                if (argc > argument) {
                    QFile reference(QDir(QString::fromLocal8Bit(argv[argument])).filePath(QString::fromLatin1(fixture.path)));
                    if (!reference.open(QIODevice::ReadOnly)) { throw std::runtime_error(reference.errorString().toStdString()); }
                    if (reference.readAll() != bytes) {
                        ++failures;
                        std::cerr << test.directory << '/' << fixture.path << " differs from Java output\n";
                    }
                }
            }
            ++argument;
        }
        if (!failures) { std::cout << "All three controlled Minecraft exports match the Java reference.\n"; }
        return failures ? 1 : 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
