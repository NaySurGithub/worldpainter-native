#include "height_map.h"
#include "legacy_world.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

namespace {

QByteArray readFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { throw std::runtime_error(file.errorString().toStdString()); }
    return file.readAll();
}

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    using namespace wp;
    try {
        QTemporaryDir directory;
        if (!directory.isValid()) { throw std::runtime_error(directory.errorString().toStdString()); }
        const QDir output(directory.path());
        const QDir reference(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString());
        World world{.bounds = {-128, 256, 384, 128}, .spawn = {-64, 320}};
        world.cells.fill(Cell{.present = false}, 384 * 128);
        for (const int tileX : {-1, 1}) {
            for (int z = 0; z < 128; ++z) {
                for (int x = 0; x < 128; ++x) {
                    auto &cell = world.at({tileX * 128 + x, 256 + z});
                    cell.setRawHeight((x * 341 + z * 201 + (x * z % 127) * 47 + (tileX + 1) * 233) % 62593);
                    cell.present = true;
                }
            }
        }
        using enum HeightMapSamples;
        struct Fixture { const char *path; HeightMapSamples samples; const char *sha256; bool high = false; };
        const Fixture fixtures[]{
            {"integer-low-8.png", WholeBlocks, "6b4388be14577f680383ad728e00b6b9bc9c22c68139e73c101e176ef818aa1a"},
            {"integer-low-8.tiff", WholeBlocks, "8fa28606ea353e5c2983f0a90cc3901d7e815f7bfe3f79b0bc2742d33c0ec7dd"},
            {"integer-high-16.png", FixedPoint, "7431f4a160506cc28fc18b20eb68de70a480ed049d189c164c028d6f2811b6ac"},
            {"integer-high-16.tiff", FixedPoint, "26404672ea6105917f7b5a67851c86f2b39bd0f45aacc9ef9b5ed31d9d22b35c"},
            {"integer-low-16.png", WholeBlocks, "080743f64e0dd411ced607876df6e37a42694e6ab17e528168d37a6513509a08", true},
            {"integer-low-16.tiff", WholeBlocks, "f9a4a72f4027fd745ac3dbb4cbfd228cf08a4b73cc3780f1d44ad4c34916048e", true},
            {"integer-high-32.tiff", FixedPoint, "6ce83534403389a33121dc79cd2c896df00dac790b4ce501573f8674ddf4c26b", true},
        };
        int failures = 0;
        for (const auto fixture : fixtures) {
            if (fixture.high) { world.at({-128, 256}).setRawHeight((301 + 64) * 256 + 255); }
            const auto path = output.filePath(QString::fromLatin1(fixture.path));
            writeWorldPainterHeightMap(world, path, fixture.samples);
            const auto data = readFile(path);
            const auto digest = QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
            if (digest != fixture.sha256 || (argc > 1 && data != readFile(reference.filePath(fixture.path)))) {
                ++failures;
                std::cerr << fixture.path << " returned " << digest.constData() << ", expected " << fixture.sha256 << '\n';
            }
        }
        World oldWorld{.bounds = {-128, -256, 128, 128}, .spawn = {-64, -192}, .heightMapBase = 0};
        oldWorld.cells.fill(Cell{.height = 58}, 128 * 128);
        for (int z = -256; z < -240; ++z) {
            for (int x = -128; x < -112; ++x) {
                auto &cell = oldWorld.at({x, z});
                cell.present = false;
                cell.hasHiddenHeightSample = true;
            }
        }
        oldWorld.at({-128, -256}).setRawHeight(42428 - MinY * 256);
        if (argc > 1) { oldWorld = readLegacyWorld(reference.filePath("legacy-heightmap.world")).world; }
        const auto project = output.filePath("legacy.wpnative");
        writeProject(oldWorld, project);
        oldWorld = readProject(project);
        const auto oldPng = output.filePath("legacy-heightmap.png");
        writeWorldPainterHeightMap(oldWorld, oldPng, FixedPoint);
        const auto legacy = readFile(oldPng);
        const auto legacyHash = QCryptographicHash::hash(legacy, QCryptographicHash::Sha256).toHex();
        if (legacyHash != "19c57aa8e8da6c06308d2aa6db1f3c31b72dd4ba5889811cba1f9fc81bb65f82" ||
            (argc > 1 && legacy != readFile(reference.filePath("legacy-heightmap.png")))) {
            ++failures;
            std::cerr << "Hidden elevation samples or a legacy dimension baseline changed the output: " << legacyHash.constData() << '\n';
        }
        if (!failures) { std::cout << "All eight WorldPainter PNG and TIFF fixtures match the Java output.\n"; }
        return failures ? 1 : 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
