#pragma once

#include "terrain.h"
#include <functional>
#include <optional>

namespace wp {

struct MergeFixupSink;

struct ExportSettings {
    enum class Mode { Survival, Creative, Adventure };
    enum class Edition { Java12111, Java261, Java1205, Java119, Java118, Java117, Java115, Java112, McRegion };
    enum class Layout { ModernAnvil, WorldPainter };
    enum class Subsurface { Project, StoneAndDeepslate, Stone };
    Mode mode = Mode::Creative;
    // Hardcore: survival with the hardcore flag, hard and locked difficulty and no commands, like WorldPainter.
    bool hardcore = false;
    int difficulty = 2;
    WorldBorderSettings border;
    WorldOptions::Generator generator = WorldOptions::Generator::Default;
    // Flat: the Superflat preset; Custom: the generator name and settings tag (see WorldOptions).
    SuperflatSettings superflat;
    QString customGeneratorName;
    QByteArray customGeneratorSettings;
    QString customGeneratorSettingsName;
    QStringList dataPacks;
    bool structures = false;
    bool allowCommands = true;
    Edition edition = Edition::Java12111;
    Layout layout = Layout::ModernAnvil;
    Subsurface subsurface = Subsurface::StoneAndDeepslate;
    bool starterChest = false;
    bool includeResources = false;
    bool includeCaverns = false;
    bool includeCaveDecorations = true;
    bool includeLighting = false;
    // WorldPainter's leaf distance step (1.15 and later). Java's exports do this by default.
    bool calculateLeafDistances = false;
    bool scheduleFluids = false;
    std::optional<QRect> selectedOverworldTiles;
    std::optional<qint64> clockMillis;
    // Seed for the shared random generator that picks plant facings and variations; random when absent.
    std::optional<qint64> plantSeed;
    // Internal, for merging: write the chunks as WorldPainter's first and second passes leave them, without
    // post-processing, fluid updates, leaf distances, lighting or object fixups (JavaWorldMerger merges them first).
    bool firstPassesOnly = false;
    // Internal, for merging: receives the object fixups of a firstPassesOnly export instead of dropping them.
    MergeFixupSink *fixupSink = nullptr;
    // Seed for the shared generator bo3 RandomBlock lines draw from; it keeps its state between exports when absent,
    // like WorldPainter's.
    std::optional<qint64> objectSeed;
    // Seed for the UUIDs of entities placed from objects (java.util.Random filling UUID.randomUUID's bytes).
    std::optional<qint64> entityUuidSeed;
    // The exported dimension's JavaExportSettings. exportAnvil sets it from each dimension's own settings, falling back
    // to this value (WorldPainter's defaults) for dimensions without any.
    DimensionExportSettings dimension;
};

// The export settings a project asks for (WorldPainter's export dialog defaults).
ExportSettings exportSettingsFor(const WorldOptions &options);

// Return false from the progress callback to cancel before committing the destination.
using Progress = std::function<bool(int percent)>;
void exportAnvil(const World &world, const QString &destination, const ExportSettings &settings = {},
                 const Progress &progress = {});
void exportAnvil(const Project &project, const QString &destination, const ExportSettings &settings = {},
                 const Progress &progress = {});
struct MergeResult {
    int changedChunks = 0;
    int changedRegions = 0;
};
// The options of WorldPainter's Merge dialog (JavaWorldMerger).
struct MergeOptions {
    bool replaceChunks = false;
    bool mergeBlocksAboveGround = false;
    bool mergeBlocksUnderground = false;
    bool mergeBiomesAboveGround = false;
    bool mergeBiomesUnderground = false;
    bool clearTrees = false;
    bool clearResources = false;
    bool fillCaves = false;
    bool clearVegetation = false;
    bool clearManMadeAboveGround = false;
    bool clearManMadeBelowGround = false;
    // How many blocks of the existing surface layer the new terrain replaces.
    int surfaceMergeDepth = 1;
    // The dimensions to merge (by their id); all when absent.
    std::optional<QList<int>> dimensions;
};
// Merges into a copy of an existing Minecraft 1.18 or later save at destination. Without export settings the new
// terrain uses the save's version and WorldPainter's defaults.
MergeResult mergeAnvil(const Project &project, const QString &source, const QString &destination, const MergeOptions &options,
                       std::optional<ExportSettings> settings, const Progress &progress = {});
MergeResult mergeAnvil(const Project &project, const QString &source, const QString &destination,
                       const Progress &progress = {});
// JavaMapImporter: the options of WorldPainter's Minecraft import dialog.
struct MinecraftImportOptions {
    enum class ReadOnly : quint8 { None, ManMade, ManMadeAboveGround, All };
    ReadOnly readOnly = ReadOnly::ManMadeAboveGround;
    bool nether = true, end = true;
    // Chunks outside it are skipped, like the importer's chunks to skip.
    QRect selection;
};
struct MinecraftImport {
    Project project;
    QStringList warnings;
};
MinecraftImport importMinecraftMap(const QString &directory, const MinecraftImportOptions &options = {},
                                   const Progress &progress = {});
Project importAnvilProject(const QString &directory, QRect selection = {}, const Progress &progress = {});
World importAnvil(const QString &directory, QRect selection = {}, const Progress &progress = {});

} // namespace wp
