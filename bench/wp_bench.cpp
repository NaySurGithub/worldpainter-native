// Headless benchmark driver for the native port. See bench/README.md.
//   wp_bench export <project.world> <outDir> <full|fullparity|parity> [1.12]   load + export to Minecraft 1.21.11
//   wp_bench opensave <project.world> <out.world> <out.wpnative>   load, save a Java copy and a native workspace
//   wp_bench verify <project.world> <digests>   parity export, then check every file against "sha256  path" lines
//   wp_bench verify-full <project.world> <digests> [1.12]   the same with caves, resources, lighting and leaf distances
#include "anvil.h"
#include "legacy_world.h"
#include "terrain.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QTemporaryDir>
#include <QDir>
#include <QElapsedTimer>
#include <cstdio>
#include <exception>

using namespace wp;

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto arguments = app.arguments();
    try {
        QElapsedTimer timer;
        const auto edition = arguments.size() >= 5 && arguments.last() == "1.12" ? ExportSettings::Edition::Java112 : ExportSettings::Edition::Java12111;
        const auto parityExport = [edition](const LegacyImport &imported, const QString &destination, bool parity) {
            // Parity mode matches the Java harness: no caves, resources or lighting, fixed clock and plant seed.
            const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false,
                .edition = edition, .layout = ExportSettings::Layout::WorldPainter,
                .subsurface = ExportSettings::Subsurface::Project, .includeResources = !parity, .includeCaverns = !parity,
                .includeLighting = !parity, .calculateLeafDistances = !parity, .scheduleFluids = true, .clockMillis = 1700000000000LL, .plantSeed = imported.world.seed};
            exportAnvil(imported.project(), destination, options);
        };
        if ((arguments.size() == 4 || arguments.size() == 5) && (arguments[1] == "verify" || arguments[1] == "verify-full")) {
            const bool full = arguments[1] == "verify-full";
            QTemporaryDir directory;
            if (!directory.isValid()) { throw std::runtime_error("Could not create a verification directory."); }
            const auto output = directory.filePath("export");
            parityExport(readLegacyWorld(arguments[2]), output, !full);
            QFile list(arguments[3]);
            if (!list.open(QIODevice::ReadOnly)) { throw std::runtime_error("Could not read the digest list."); }
            int failures = 0, files = 0;
            for (const auto &line : QString::fromUtf8(list.readAll()).split('\n', Qt::SkipEmptyParts)) {
                const auto split = line.indexOf("  ");
                const auto expected = line.left(split), path = line.mid(split + 2);
                QFile file(QDir(output).filePath(path));
                const auto actual = file.open(QIODevice::ReadOnly)
                    ? QString::fromLatin1(QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex()) : QString("missing");
                ++files;
                if (actual != expected) { std::fprintf(stderr, "%s differs from Java: %s\n", qPrintable(path), qPrintable(actual)); ++failures; }
            }
            std::printf("%d of %d files match Java WorldPainter\n", files - failures, files);
            return failures == 0 && files > 0 ? 0 : 1;
        }
        if (arguments.size() == 4 && arguments[1] == "load") {
            // Repeated loads for profiling; prints the median.
            std::vector<double> times;
            for (int i = 0; i < arguments[3].toInt(); ++i) {
                timer.start();
                const auto imported = readLegacyWorld(arguments[2]);
                times.push_back(timer.nsecsElapsed() / 1e9);
            }
            std::sort(times.begin(), times.end());
            std::printf("load median %.3f min %.3f\n", times[times.size() / 2], times.front());
            return 0;
        }
        if ((arguments.size() == 5 || arguments.size() == 6) && arguments[1] == "export") {
            const bool parity = arguments[4] == "parity";
            timer.start();
            const auto imported = readLegacyWorld(arguments[2]);
            const double load = timer.nsecsElapsed() / 1e9;
            QDir(arguments[3]).removeRecursively();
            timer.restart();
            parityExport(imported, arguments[3], parity);
            std::printf("load %.3f export %.3f\n", load, timer.nsecsElapsed() / 1e9);
            return 0;
        }
        if (arguments.size() == 5 && arguments[1] == "opensave") {
            timer.start();
            const auto imported = readLegacyWorld(arguments[2]);
            const double load = timer.nsecsElapsed() / 1e9;
            const auto project = imported.project();
            timer.restart();
            writeLegacyCopy(imported.sourceBytes, project, arguments[3]);
            const double saveJava = timer.nsecsElapsed() / 1e9;
            timer.restart();
            writeWorkspace(project, arguments[4]);
            std::printf("load %.3f save %.3f wpnative %.3f\n", load, saveJava, timer.nsecsElapsed() / 1e9);
            return 0;
        }
        std::fprintf(stderr, "usage: wp_bench export <world> <outDir> <full|fullparity|parity> [1.12] | opensave <world> <out.world> <out.wpnative>\n");
        return 2;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
