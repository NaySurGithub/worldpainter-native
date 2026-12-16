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
        enum class Pass { Terrain, Resources, Caverns, Chasms, Lighting, LitCaverns, Caves, Ceiling, Frost, FrozenLake, Selection };
        struct Case { const char *directory; ExportSettings::Edition edition; std::initializer_list<Fixture> files; Pass pass = Pass::Terrain; };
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
                {"region/r.0.0.mca", "4be4ae189f83bb7bae120a21fb8e547053accdde0b398a53bb3d609db7eedc34"}}, Pass::Resources},
            {"1.21.11-caverns", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "9610172c68fd4832cd2be5a226785db3cca0895ddc02221a5a988007a7ee71a6"}}, Pass::Caverns},
            {"1.21.11-chasms", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "b2e7e49839f4aa4b3e22794cef9155ae64eb087cd37640a5b444ffffbb9694db"}}, Pass::Chasms},
            {"1.20.5", ExportSettings::Edition::Java1205, {
                {"level.dat", "fa8c19c4552d546f86a434b1a30d171261314e5238d379cbd0ebfeec9af08fca"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"}}},
            {"1.19", ExportSettings::Edition::Java119, {
                {"level.dat", "a0200c5976cca855ecd0559e8039a7d8095b073fb9c4a76546475e12c323e911"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"}}},
            {"1.18", ExportSettings::Edition::Java118, {
                {"level.dat", "eaeeaf1dbd8e5be5200b9915870d17942d4e2caa9564063b968356891385ceef"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"}}},
            {"1.17", ExportSettings::Edition::Java117, {
                {"level.dat", "ddc24eca50512c7cfb463d218dd0cd80dbdb979efe4d682002a2eb4811cd9ab6"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "a62337f64aee35efc0e138d3a7b1f59d47986a207d804876df8a849044ae6c14"}}},
            {"1.15", ExportSettings::Edition::Java115, {
                {"level.dat", "ffcf99182bcc0a829eaef5347394035af8389deccb1e20f5d62e44a90f535e39"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "a62337f64aee35efc0e138d3a7b1f59d47986a207d804876df8a849044ae6c14"}}},
            {"1.12", ExportSettings::Edition::Java112, {
                {"level.dat", "343ee9de0e1fed0932476dc1893ee53b73eac278456f438b600282208c831f70"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "54652cecda7d1fa40228b2aa931de54d83a340558e50f86c8607897ce19637d8"}}},
            {"McRegion", ExportSettings::Edition::McRegion, {
                {"level.dat", "689b2f90c0ee77982183a05b40b3aa6fbcab1bbc7e90f83392bde6dc24da8054"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mcr", "0c84071a25e596cc22ee535a05159400fec7c319bc20eb8d0cc53ff81f10bc99"}}},
            {"1.21.11-skylight", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "52ed223d507376544a1d48496fed7d43ca2a56ef784e1fce1e975215ce4dfa9b"}}, Pass::Lighting},
            {"1.21.11-lava-light", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "e43fe7f85218b83f9b2445e45af6e862a2e23a7671c2d3f746eb36f7238fc68f"}}, Pass::LitCaverns},
            {"1.21.11-caves", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "54b36aeafbfbd8b60217ce8582115e14dc92dcd95e579567cfc4cc9a39c29d39"}}, Pass::Caves},
            {"1.21.11-ceiling", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "9b6c938d195955c377bc9cccfaa6f78a0f7f2db91afe2d9f9786e41959fc70c8"}}, Pass::Ceiling},
            {"1.21.11-frost", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "186d6c790774ad2d45202e4f986ff26ed27398b10c23fe5494640f45b946ae8b"}}, Pass::Frost},
            {"1.21.11-frozen-lake", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "ffc0fd11549f05251ba897bf329648e0e5e4591e7afec3d2acfe07f308d0dac1"}}, Pass::FrozenLake},
            {"1.21.11-selected-tile", ExportSettings::Edition::Java12111, {
                {"level.dat", "93b2751fd6547d07db2709faba828f643f899a7498650ba78e27ff78db88cf0f"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "f628dc50c1e63d37765e7375258c458b8d19cbfea6405fabbc977661c7b2711a"}}, Pass::Selection},
        };
        int failures = 0;
        int argument = 1;
        for (const auto &test : cases) {
            const auto path = QDir(directory.path()).filePath(QString::fromLatin1(test.directory));
            const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false,
                .edition = test.edition, .layout = ExportSettings::Layout::WorldPainter,
                .subsurface = ExportSettings::Subsurface::Stone, .starterChest = true,
                .includeResources = test.pass == Pass::Resources,
                .includeCaverns = test.pass == Pass::Caverns || test.pass == Pass::Chasms || test.pass == Pass::LitCaverns || test.pass == Pass::Caves,
                .includeLighting = test.pass == Pass::Lighting || test.pass == Pass::LitCaverns,
                .scheduleFluids = test.pass == Pass::LitCaverns,
                .selectedOverworldTiles = test.pass == Pass::Selection ? std::optional<QRect>(QRect(1, 0, 1, 1)) : std::nullopt,
                .clockMillis = 1700000000000LL};
            auto input = world;
            if (test.pass == Pass::Selection) {
                input.bounds = QRect(0, 0, 256, 128);
                input.cells.fill(Cell{.height = 58, .terrain = Terrain::Stone}, 256 * 128);
            }
            if (test.pass == Pass::Resources) {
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
            if (options.includeCaverns) {
                input.surfaceSettings = SurfaceSettings{.terrainSeed = 123, .minimumTopDepth = 3, .coverSteepTerrain = true};
                const bool chasms = test.pass == Pass::Chasms;
                const bool caves = test.pass == Pass::Caves;
                auto &caveSettings = chasms ? input.chasmSettings : caves ? input.caveSettings : input.cavernSettings;
                caveSettings = CaveLayerSettings{.minimumY = -58, .maximumY = 49, .minimumIntensity = quint8(caves ? 2 : 6)};
                if (test.pass == Pass::LitCaverns) {
                    caveSettings->waterLevel = -30;
                    caveSettings->floodWithLava = true;
                    caveSettings->surfaceBreaking = true;
                }
                for (int z = 29; z < 44; ++z) {
                    for (int x = 26; x < 42; ++x) {
                        auto &cell = input.at({x, z});
                        (chasms ? cell.chasmLevel : caves ? cell.caveLevel : cell.cavernLevel) = 15;
                    }
                }
            }
            if (test.pass == Pass::Frost) {
                for (int z = 22; z < 104; ++z) {
                    for (int x = 20; x < 97; ++x) {
                        auto &cell = input.at({x, z});
                        cell.height = 58 + ((x * 7 + z * 3) % 8) * 0.125f;
                        if ((x + z) % 11 != 0) { cell.layers |= quint8(Layer::Frost); }
                    }
                }
            }
            if (test.pass == Pass::FrozenLake) {
                for (int z = 22; z < 79; ++z) {
                    for (int x = 14; x < 56; ++x) {
                        auto &cell = input.at({x, z});
                        if (x < 16 || x >= 54 || z < 24 || z >= 77) { cell.height = 67; }
                        else {
                            cell.height = x < 33 ? 58 : 61;
                            cell.water = 64;
                            if (z < 63) { cell.layers |= quint8(Layer::Frost); }
                        }
                    }
                }
            }
            if (test.pass == Pass::Ceiling) {
                auto roof = input;
                roof.cells.fill(Cell{.height = -47, .terrain = Terrain::Stone}, 128 * 128);
                roof.ceilingHeight = 281;
                exportAnvil(Project{{{Overworld, input}, {DimensionKey{.inverted = true}, roof}}}, path, options);
            } else { exportAnvil(input, path, options); }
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
        if (!failures) { std::cout << "All nineteen controlled Minecraft exports match the Java reference.\n"; }
        else { directory.setAutoRemove(false); std::cerr << directory.path().toStdString() << '\n'; }
        return failures ? 1 : 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
