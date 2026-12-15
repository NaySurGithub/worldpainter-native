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
        const auto path = QDir(directory.path()).filePath("Controlled Flat");
        const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false,
            .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Stone,
            .starterChest = true, .clockMillis = 1700000000000LL};
        exportAnvil(world, path, options);
        struct Fixture { const char *path; const char *sha256; };
        const Fixture fixtures[]{
            {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
            {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
            {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"},
        };
        int failures = 0;
        for (const auto &fixture : fixtures) {
            QFile native(QDir(path).filePath(QString::fromLatin1(fixture.path)));
            if (!native.open(QIODevice::ReadOnly)) { throw std::runtime_error(native.errorString().toStdString()); }
            const auto bytes = native.readAll();
            const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
            if (hash != fixture.sha256) {
                ++failures;
                std::cerr << fixture.path << " expected " << fixture.sha256 << ", got " << hash.constData() << '\n';
            }
            if (argc > 1) {
                QFile reference(QDir(QString::fromLocal8Bit(argv[1])).filePath(QString::fromLatin1(fixture.path)));
                if (!reference.open(QIODevice::ReadOnly)) { throw std::runtime_error(reference.errorString().toStdString()); }
                if (reference.readAll() != bytes) { ++failures; std::cerr << fixture.path << " differs from Java output\n"; }
            }
        }
        if (!failures) { std::cout << "All three files in the controlled Minecraft export equal the Java output.\n"; }
        return failures ? 1 : 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
