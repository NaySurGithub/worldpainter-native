#include "generation.h"
#include "biome_studio.h"
#include "custom_objects.h"
#include <QProcess>
#include "biome_studio.h"
#include "combined_layers.h"
#include <QJsonArray>
#include <QJsonDocument>
#include "anvil.h"
#include "plants.h"
#include "custom_terrain.h"
#include "java_project.h"
#include "java_serialization.h"
#include "legacy_world.h"
#include "nbt.h"
#include "upstream_terrain.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char *description) {
    if (!condition) { throw std::runtime_error(description); }
}

wp::Project flatJavaProject() {
    using namespace wp;
    World world{.name = "Created in C++ 🌍", .seed = 123, .seaLevel = 62, .bounds = {0, 0, 128, 128}, .spawn = {64, 64}};
    world.cells.fill(Cell{.height = 58, .water = 62, .terrain = Terrain::Stone}, 128 * 128);
    world.surfaceSettings = SurfaceSettings{.terrainSeed = 123, .coverSteepTerrain = true, .subsurface = Terrain::Stone};
    world.flatFactoryHeight = 58;
    world.showOverlays = false;
    return Project{{{Overworld, world}}};
}

wp::Project complexJavaProject() {
    using namespace wp;
    auto project = flatJavaProject();
    auto &surface = project.dimensions[Overworld];
    surface.name = "Painted Java project 🌲";
    surface.bounds = QRect(-128, 0, 256, 128);
    surface.cells.fill(Cell{.height = 65, .water = 62, .terrain = Terrain::Stone}, 256 * 128);
    surface.spawn = {-64, 64};
    surface.showOverlays = true;
    surface.overlays = {{"reference-map.png", {-94, 18}, 0.75f, 0.25f, true}};
    surface.edges = {DimensionEdges::Border::Water, 3, 60, DimensionEdges::Boundary::Bedrock, DimensionEdges::Boundary::Barrier};
    surface.surfaceSettings->subsurface = Terrain::Deepslate;
    surface.surfaceSettings->undergroundBiome = Biome::LushCaves;
    surface.surfaceSettings->resourceMinimum = 2;
    surface.surfaceSettings->deposits = {{"minecraft:iron_ore", -61, 93, 7, -489L}};
    surface.cavernSettings = CaveLayerSettings{.minimumY = -48, .maximumY = 44, .minimumIntensity = 3,
        .mushrooms = CaveLayerSettings::ElevationRange{-24, -16}, .lichen = CaveLayerSettings::ElevationRange{}};
    surface.frostSettings = FrostSettings{.mode = FrostSettings::Mode::SmoothEverywhere, .everywhere = false, .underTrees = true};
    auto &changed = surface.at({-68, 51});
    changed = Cell{.height = 58.25, .water = 70, .terrain = Terrain::Terracotta, .biome = Biome::Badlands,
        .layers = quint8(quint16(Layer::Lava) | quint16(Layer::Frost)), .resourceLevel = 13,
        .cavernLevel = 5, .chasmLevel = 7, .caveLevel = 9, .biomeExplicit = true, .selected = true, .forest = {15, 3, 0, 7}};
    for (int z = 32; z < 48; ++z) {
        for (int x = 48; x < 64; ++x) { surface.at({x, z}).readOnly = true; }
    }
    for (int z = 112; z < 128; ++z) {
        for (int x = 112; x < 128; ++x) {
            surface.at({x, z}).present = false;
            surface.at({x, z}).hasHiddenHeightSample = true;
        }
    }
    surface.at({-118, 9}).present = false;
    surface.at({-118, 9}).hasHiddenHeightSample = true;
    auto nether = generate(surface.name, QRect(0, 0, 128, 128), 703, 32, Landscape::Flat);
    nether.surfaceSettings = defaultSurfaceSettings(nether.seed, Nether);
    nether.flatFactoryHeight = 38;
    nether.cells.fill(Cell{.height = 38, .water = 32, .terrain = Terrain::Netherrack, .biome = Biome::NetherWastes}, 128 * 128);
    project.dimensions.insert(Nether, std::move(nether));
    auto ceiling = project.dimensions.value(Overworld);
    ceiling.bounds = QRect(-128, 0, 128, 128);
    ceiling.spawn = {-64, 64};
    ceiling.cells.fill(Cell{.height = -48, .terrain = Terrain::Stone}, 128 * 128);
    ceiling.ceilingHeight = 257;
    ceiling.overlays.clear();
    project.dimensions.insert(DimensionKey{.inverted = true}, std::move(ceiling));
    return project;
}

void checkComplexJavaProject(const QString &path) {
    using namespace wp;
    const auto project = complexJavaProject();
    writeJavaProject(project, path, 1700000000000LL);
    const auto reopened = readLegacyWorld(path).project();
    const auto &initial = project.dimensions.value(Overworld);
    const auto &surface = reopened.dimensions.value(Overworld);
    require(reopened.dimensions.size() == 3 && surface.name == initial.name && surface.bounds == initial.bounds &&
        surface.spawn == initial.spawn && surface.overlays == initial.overlays,
        "New Java project retains name, bounds, spawn, overlays and dimensions");
    require(surface.at({-68, 51}) == initial.at({-68, 51}) && surface.at({48, 32}).readOnly &&
        !surface.contains({-118, 9}) && !surface.contains({112, 112}) && surface.contains({-117, 9}),
        "New Java project retains edited terrain, biome, layer and sparse-column data");
    require(surface.surfaceSettings == initial.surfaceSettings && surface.frostSettings == initial.frostSettings &&
        surface.cavernSettings == initial.cavernSettings && surface.edges == initial.edges,
        "New Java project retains dimension export and cave settings");
    require(reopened.dimensions.value(Nether).at({55, 60}).terrain == Terrain::Netherrack &&
        reopened.dimensions.value(DimensionKey{.inverted = true}).ceilingHeight == 257,
        "New Java project retains Nether materials and inverted dimension settings");
}

void addJavaProjectLayers(const QString &source, const QString &path) {
    using namespace wp;
    const auto imported = readLegacyWorld(source);
    auto world = imported.world;
    world.at({22, 38}).layers |= quint8(Layer::Frost);
    world.at({9, 61}).layers |= quint8(Layer::Lava);
    // Like Java's automatic biome, a lava-flooded column is not ocean.
    if (!world.at({9, 61}).biomeExplicit) { world.at({9, 61}).biome = Biome::Plains; }
    world.at({119, 87}).resourceLevel = 11;
    world.at({19, 52}).forest[0] = 15;
    world.at({20, 52}).forest = {4, 9, 0, 0};
    world.at({21, 53}).forest = {0, 0, 12, 0};
    world.at({22, 54}).forest = {0, 0, 0, 6};
    world.at({64, 64}).biome = Biome::Badlands;
    world.at({64, 64}).biomeExplicit = true;
    writeLegacyCopy(imported.sourceBytes, world, path);
    const auto reopened = readLegacyWorld(path);
    require(reopened.world.cells == world.cells, "Edited Java project gained bit, nibble and biome layer buffers");
}

void checkJavaTileEdit(const QString &source, const QString &path, const QString &edit) {
    using namespace wp;
    const auto imported = readLegacyWorld(source);
    Document document;
    document.replace(imported.project());
    if (edit == "expand" || edit == "expand-noise") {
        document.resizeWorld({-128, 0, 256, 128});
    } else if (edit == "extend-west") {
        const auto bounds = document.world().bounds;
        document.resizeWorld(QRect(QPoint((bounds.left() >> 7) * 128 - 128, (bounds.top() >> 7) * 128),
                                   QPoint(bounds.right(), ((bounds.bottom() >> 7) + 1) * 128 - 1)));
    } else if (edit == "replace") {
        document.resizeWorld({-128, 0, 128, 128});
        document.setSpawn({-64, 64});
    } else if (edit == "crop") {
        document.resizeWorld({19, 3, 104, 100});
    } else if (edit == "reopen") {
        auto project = document.project();
        project.dimensions[Overworld].at({5, 5}) = Cell{.height = 74.25f, .water = 62, .terrain = Terrain::Sand};
        document.replace(std::move(project));
    } else if (edit == "nether") {
        document.addDimension(Nether, complexJavaProject().dimensions.value(Nether));
    } else {
        throw std::runtime_error("Unknown Java tile edit.");
    }
    const auto project = document.project();
    const auto &surface = *project.dimensions.constFind(Overworld);
    writeLegacyCopy(imported.sourceBytes, project, path);
    const auto edited = readLegacyWorld(path);
    require(edited.world.spawn == surface.spawn, "Structural edits retain spawn");
    if (edit == "extend-west") {
        require(edited.world.bounds == surface.bounds, "The extended Java project keeps its bounds");
    } else if (edit == "expand-noise") {
        for (qsizetype i = 0; i < std::min(edited.world.cells.size(), surface.cells.size()); ++i) {
            const auto &a = edited.world.cells[i], &b = surface.cells[i];
            if (a == b) { continue; }
            qWarning("first differing column %lld: height %g/%g terrain %d/%d biome %d/%d explicit %d/%d layers %d/%d forest %d/%d present %d/%d absent %d/%d",
                     qlonglong(i), a.height, b.height, int(a.terrain), int(b.terrain), int(a.biome), int(b.biome), a.biomeExplicit, b.biomeExplicit,
                     a.layers, b.layers, a.forest[0] + a.forest[1] * 16 + a.forest[2] * 256 + a.forest[3] * 4096,
                     b.forest[0] + b.forest[1] * 16 + b.forest[2] * 256 + b.forest[3] * 4096, a.present, b.present, a.storedAbsent, b.storedAbsent);
            break;
        }
        require(edited.world.bounds == surface.bounds && edited.world.cells == surface.cells &&
                edited.world.at({-1, 0}).rawHeight() != edited.world.at({-128, 127}).rawHeight(),
                "The saved noise extension retains the generated terrain");
    } else if (edit == "expand" || edit == "replace") {
        require(edited.world.bounds == surface.bounds && edited.world.at({-1, 0}).height == 58 &&
                edited.world.at({-128, 127}).terrain == Terrain::Stone && edited.world.at({-64, 64}).water == 62,
                "Added Java tiles use the original flat factory");
    } else if (edit == "crop") {
        require(edited.world.contains({19, 3}) && edited.world.contains({122, 102}) &&
                !edited.world.contains({18, 3}) && !edited.world.contains({123, 102}) &&
                !edited.world.contains({5, 5}) && !edited.world.contains({100, 103}) &&
                edited.world.at({18, 3}).hasHiddenHeightSample && edited.world.at({19, 3}).terrain == Terrain::Stone,
                "Partial crops retain surviving columns and mask whole and partial chunks");
    } else if (edit == "reopen") {
        const auto &cell = edited.world.at({5, 5});
        require(cell.present && cell.height == 74.25f && cell.water == 62 && cell.terrain == Terrain::Sand &&
                !hasLayer(cell, Layer::Void) && !edited.world.contains({5, 6}) && !edited.world.contains({0, 0}),
                "Reopened Java columns clear chunk and block masks and keep neighbouring columns absent");
    } else {
        require(edited.otherDimensions.contains(Nether) &&
                edited.otherDimensions.value(Nether).at({55, 60}).terrain == Terrain::Netherrack &&
                edited.world.cells == imported.world.cells, "New Java dimension retains the existing Overworld");
    }
}

void checkAuthoredTileFactory(const QString &kind, const QString &javaPath, const QString &resizedJavaPath) {
    using namespace wp;
    const bool flat = kind == "flat";
    require(flat || kind == "noise", "Unknown authored factory type");
    const qint64 seed = flat ? 99746213LL : -193476233LL;
    const auto settings = flat ?
        TileFactorySettings{.shape = TileFactorySettings::Shape::Flat, .baseHeight = 267, .waterLevel = 36,
                            .beaches = false, .topTerrain = Terrain::Sand} :
        TileFactorySettings{.baseHeight = 54, .waterLevel = 62, .range = 18.75f, .scale = 0.825, .floodWithLava = true};
    auto world = generateUpstreamTerrain("Authored " + kind + " factory", QRect(0, 0, 1, 1), seed, settings);
    world.spawn = {64, 64};
    world.showOverlays = false;
    world.surfaceSettings = SurfaceSettings{.terrainSeed = seed, .coverSteepTerrain = true, .subsurface = Terrain::Stone};

    QTemporaryDir directory;
    require(directory.isValid(), "Could not create an authored project test directory");
    const auto nativePath = QDir(directory.path()).filePath("authored.wpnative");
    writeProject(world, nativePath);
    auto reopened = readProject(nativePath);
    require(reopened.tileFactory == settings, "The native project preserves the authored tile factory settings");
    Document native;
    native.replace(std::move(reopened));
    native.resizeWorld({-128, 0, 256, 128});

    writeJavaProject(Project{{{Overworld, world}}}, javaPath, 1700000000000LL);
    const auto imported = readLegacyWorld(javaPath);
    Document java;
    java.replace(imported.project());
    java.resizeWorld({-128, 0, 256, 128});
    writeLegacyCopy(imported.sourceBytes, java.project(), resizedJavaPath);
    const auto edited = readLegacyWorld(resizedJavaPath).world;
    require(edited.bounds == native.world().bounds && edited.spawn == native.world().spawn,
            "The native and Java projects extend to the same bounds");
    for (int z = 0; z < 128; ++z) {
        for (int x = -128; x < 128; ++x) {
            const auto &actual = edited.at({x, z});
            const auto &expected = native.world().at({x, z});
            require(actual.rawHeight() == expected.rawHeight() && actual.water == expected.water &&
                    actual.terrain == expected.terrain && actual.layers == expected.layers,
                    "The authored factory generates the same terrain after either project format is reopened");
        }
    }
}

void exportCustomTerrain(const QString &source, const QString &destination, wp::ExportSettings::Edition edition) {
    using namespace wp;
    const auto imported = readLegacyWorld(source);
    const auto &world = imported.world;
    require(world.customTerrain.size() >= 4 && world.terrainName(world.at({0, 0}).terrain) == "Cross grain" &&
            world.at({48, 23}).terrain == Terrain(int(Terrain::CustomFirst) + 1) &&
            world.surfaceSettings && world.surfaceSettings->topLayersFollowTerrain &&
            world.surfaceSettings->subsurfaceLayersFollowTerrain &&
            world.surfaceSettings->subsurface == Terrain(int(Terrain::CustomFirst) + 3),
            "Imported custom terrain retains materials, columns, and anchors");
    QTemporaryDir directory;
    require(directory.isValid(), "Could not create a custom terrain test directory");
    const auto path = QDir(directory.path()).filePath("custom.wpnative");
    writeWorkspace(imported.project(), path);
    auto reopened = readWorkspace(path);
    const auto &saved = *reopened.dimensions.constFind(Overworld);
    require(saved.customTerrain == world.customTerrain && saved.surfaceSettings == world.surfaceSettings &&
            saved.cells == world.cells, "Native workspace retained custom terrain");
    const auto copy = QDir(directory.path()).filePath("painted.world");
    auto painted = reopened;
    painted.dimensions[Overworld].at({120, 120}).terrain = Terrain::CustomFirst;
    writeLegacyCopy(painted.legacySource, painted, copy);
    const auto changed = readLegacyWorld(copy).world;
    require(changed.customTerrain == world.customTerrain && changed.at({120, 120}).terrain == Terrain::CustomFirst,
            "Java copy preserves the configured custom terrain and the painted material slot");
    exportAnvil(reopened, destination, {.mode = ExportSettings::Mode::Survival, .allowCommands = false,
        .edition = edition, .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
        .starterChest = true, .clockMillis = 1700000000000LL});
}

void exportGroundCover(const QString &source, const QString &destination, wp::ExportSettings::Edition edition, const QString &copy = {}) {
    using namespace wp;
    const auto imported = readLegacyWorld(source);
    const auto &world = imported.world;
    const auto layer = std::find_if(world.groundCover.cbegin(), world.groundCover.cend(), [](const auto &candidate) {
        return candidate.settings.name == "Buried bands";
    });
    require(layer != world.groundCover.cend(), "Imported project is missing the buried Ground Cover layer");
    const bool isEdited = world.hasGroundCover(*layer, {-112, 40});
    require(world.groundCover.size() == 4 && layer->settings.thickness == -8 &&
            layer->settings.color == qRgb(255, 200, 0) && layer->settings.exportIndex == 2 &&
            layer->settings.edge == GroundCoverSettings::Edge::Linear && layer->settings.anchor == GroundCoverSettings::Anchor::Terrain &&
            world.hasGroundCover(*layer, {12, 12}) != isEdited, "Imported Ground Cover retains its settings and placement");
    QTemporaryDir directory;
    require(directory.isValid(), "Could not create a Ground Cover test directory");
    const auto workspace = QDir(directory.path()).filePath("ground-cover.wpnative");
    writeWorkspace(imported.project(), workspace);
    const auto saved = readWorkspace(workspace);
    require(saved.dimensions.constFind(Overworld)->groundCover == world.groundCover, "Native workspace retained Ground Cover");
    if (!copy.isEmpty()) {
        Document document;
        document.replace(saved);
        const Brush brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100,
                          .layer = Layer::ReadOnly, .groundCover = layer.key()};
        const auto covered = [&](QPoint point) {
            return document.world().hasGroundCover(*document.world().groundCover.constFind(layer.key()), point);
        };
        document.applyBrush(brush, {-112, 40});
        document.applyBrush(brush, {12, 12}, true);
        require(covered({-112, 40}) && !covered({12, 12}), "Ground Cover brush paints and erases");
        document.history().undo();
        document.history().undo();
        require(!covered({-112, 40}) && covered({12, 12}), "Ground Cover brush undo restores both masks");
        document.history().redo();
        document.history().redo();
        const auto edited = document.project();
        writeLegacyCopy(edited.legacySource, edited, copy);
        require(readLegacyWorld(copy).world.groundCover == document.world().groundCover, "Java project copy retained both Ground Cover edits");
    }
    exportAnvil(saved, destination, {.mode = ExportSettings::Mode::Survival, .allowCommands = false,
        .edition = edition, .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
        .starterChest = true, .clockMillis = 1700000000000LL});
}

void exportUndergroundPockets(const QString &source, const QString &destination, wp::ExportSettings::Edition edition, const QString &copy = {}) {
    using namespace wp;
    const auto imported = readLegacyWorld(source);
    const auto &world = imported.world;
    const auto layer = std::find_if(world.undergroundPockets.cbegin(), world.undergroundPockets.cend(), [](const auto &candidate) {
        return candidate.name == "Banded ore";
    });
    require(world.undergroundPockets.size() == 3 && layer != world.undergroundPockets.cend() && layer->frequency == 183 &&
            layer->scale == 175 && world.pocketIntensity(*layer, {-4, 17}) == 14 && !imported.convertedLayers,
            "Imported Underground Pockets retain material settings and negative-coordinate paint");
    QTemporaryDir directory;
    require(directory.isValid(), "Could not create an Underground Pockets test directory");
    const auto path = directory.filePath("pockets.wpnative");
    writeWorkspace(imported.project(), path);
    const auto saved = readWorkspace(path);
    require(saved.dimensions.constFind(Overworld)->undergroundPockets == world.undergroundPockets,
            "Native workspace retained Underground Pockets");
    if (!copy.isEmpty()) {
        const auto gravel = std::find_if(world.undergroundPockets.cbegin(), world.undergroundPockets.cend(), [](const auto &candidate) {
            return candidate.name == "Gravel deposit";
        });
        require(gravel != world.undergroundPockets.cend(), "Missing gravel deposit layer");
        Document document;
        document.replace(saved);
        const Brush brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100, .undergroundPockets = gravel.key()};
        const auto intensity = [&](QPoint point) { return document.world().pocketIntensity(*document.world().undergroundPockets.constFind(gravel.key()), point); };
        document.applyBrush(brush, {-112, 40});
        document.applyBrush(brush, {34, 48}, true);
        require(intensity({-112, 40}) == 15 && intensity({34, 48}) == 0, "Underground Pockets painting and erasing");
        document.history().undo();
        document.history().undo();
        require(intensity({-112, 40}) == 0 && intensity({34, 48}) == 15, "Underground Pockets paint undo");
        document.history().redo();
        document.history().redo();
        const auto edited = document.project();
        writeLegacyCopy(edited.legacySource, edited, copy);
        require(readLegacyWorld(copy).world.undergroundPockets == document.world().undergroundPockets,
                "Java copy retained both Underground Pockets edits");
    }
    exportAnvil(saved, destination, {.mode = ExportSettings::Mode::Survival, .allowCommands = false,
        .edition = edition, .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
        .starterChest = true, .includeResources = true, .clockMillis = 1700000000000LL});
}

void exportAnnotations(const QString &source, const QString &destination, wp::ExportSettings::Edition edition, const QString &copy = {}) {
    using namespace wp;
    const auto imported = readLegacyWorld(source);
    require(imported.world.at({11, 12}).annotation == 9 && imported.world.annotationSettings &&
            imported.world.annotationSettings->exportAnnotations && !imported.convertedLayers, "Imported project retained its annotations");
    QTemporaryDir directory;
    require(directory.isValid(), "Could not create an annotation test directory");
    const auto path = directory.filePath("annotated.wpnative");
    writeWorkspace(imported.project(), path);
    const auto saved = readWorkspace(path);
    const auto &world = *saved.dimensions.constFind(Overworld);
    require(world.annotationSettings == imported.world.annotationSettings && world.cells == imported.world.cells,
            "Native workspace retained annotation colours and settings");
    if (!copy.isEmpty()) {
        Document document;
        document.replace(saved);
        const Brush brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100,
                          .layer = Layer::Annotations, .annotation = 14};
        document.applyBrush(brush, {91, 55});
        document.applyBrush(brush, {11, 12}, true);
        require(document.world().at({91, 55}).annotation == 14 && document.world().at({11, 12}).annotation == 0,
                "Annotation brush paints and erases colour");
        document.history().undo();
        require(document.world().at({11, 12}).annotation == 9, "Annotation undo restored the original colour");
        document.history().redo();
        document.setAnnotationSettings({true, "Serif", 24});
        const auto project = document.project();
        writeLegacyCopy(project.legacySource, project, copy);
        const auto changed = readLegacyWorld(copy).world;
        require(changed.annotationSettings == document.world().annotationSettings && changed.cells == document.world().cells,
                "Java copy retained annotation edits and settings");
    }
    exportAnvil(saved, destination, {.mode = ExportSettings::Mode::Survival, .allowCommands = false,
        .edition = edition, .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
        .starterChest = true, .clockMillis = 1700000000000LL});
}

void authorAnnotations(const QString &destination) {
    using namespace wp;
    Document document;
    document.replace(flatJavaProject());
    document.setAnnotationSettings({true, "SansSerif", 18});
    document.applyBrush({.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100,
                        .layer = Layer::Annotations, .annotation = 14}, {12, 14});
    writeJavaProject(document.project(), destination, 1700000000000LL);
    const auto reopened = readLegacyWorld(destination).world;
    require(reopened.annotationSettings == document.world().annotationSettings &&
            std::equal(reopened.cells.cbegin(), reopened.cells.cend(), document.world().cells.cbegin(), document.world().cells.cend(),
                       [](const auto &a, const auto &b) { return a.annotation == b.annotation; }),
            "Java project retained newly authored annotations");
}

void copySelectionToNewTiles(const QString &source, const QString &destination) {
    using namespace wp;
    const auto imported = readLegacyWorld(source);
    Document document;
    document.replace(imported.project());
    document.copySelection({260, 30}, {.annotations = true, .createNewTiles = true});
    require(document.world().bounds == QRect(0, 0, 384, 128) && !document.world().contains({128, 24}),
            "Selection copy added the destination tile and retained the ungenerated gap");
    const auto painted = document.world().at({260, 30});
    require(painted.annotation == 14 && painted.terrain == Terrain::Sandstone && painted.water == 74 && painted.biome == Biome::Badlands &&
            painted.height == imported.world.at({10, 12}).height,
            "The destination tile received the selected height, terrain, water, annotations, and biome");
    require(document.world().at({280, 50}).height == 58 && !document.world().at({280, 50}).annotation,
            "Unpainted columns in the destination tile used the project tile factory");
    require(document.history().count() == 1, "Selection copy created one undo command");
    document.history().undo();
    require(document.world().bounds == imported.world.bounds && document.world().cells == imported.world.cells,
            "Selection copy undo removed the new tile and restored the source");
    document.history().redo();
    const auto written = document.project();
    writeLegacyCopy(written.legacySource, written, destination);
    const auto reopened = readLegacyWorld(destination).world;
    require(reopened.bounds == document.world().bounds && reopened.at({260, 30}) == painted && !reopened.contains({128, 24}),
            "Java copy retained the pasted tile, its annotations, and the gap");
}

void checkDripstoneProjects(const QString &source, const QString &authored, const QString &edited, const QString &cleared) {
    using namespace wp;
    const CaveLayerSettings::Patch original{{-38, 35}, {650, 0, 2.25f, 11}};
    const CaveLayerSettings::Patch replacement{{-30, 25}, {750, 2, 1.75f, 23}};
    Document document;
    document.replace(flatJavaProject());
    document.setCavePatch(Layer::Chasms, CavePatchKind::Dripstone, replacement);
    writeJavaProject(document.project(), authored, 1700000000000LL);
    const auto fresh = readLegacyWorld(authored).world;
    require(fresh.chasmSettings && fresh.chasmSettings->dripstone == replacement,
            "The Java authoring path retained the dripstone settings");
    require(fresh.chasmSettings->mushrooms && fresh.chasmSettings->lichen,
            "Adding a dripstone patch retained the other default cave decorations");

    const auto imported = readLegacyWorld(source);
    require(imported.world.cavernSettings && imported.world.cavernSettings->dripstone == original,
            "The Java source contained the expected dripstone settings");
    auto expected = *imported.world.cavernSettings;
    expected.dripstone = replacement;
    document.replace(imported.project());
    document.setCavePatch(Layer::Caverns, CavePatchKind::Dripstone, replacement);
    document.history().undo();
    require(document.world().cavernSettings == imported.world.cavernSettings, "Undo restored the original patch settings");
    document.history().redo();
    auto updated = document.project();
    writeLegacyCopy(updated.legacySource, updated, edited);
    const auto readable = readLegacyWorld(edited);
    require(readable.world.cavernSettings == expected && readable.world.cells == imported.world.cells,
            "Editing a Java patch retained the other cave and terrain data");

    document.replace(readable.project());
    document.setCavePatch(Layer::Caverns, CavePatchKind::Dripstone, std::nullopt);
    expected.dripstone.reset();
    updated = document.project();
    writeLegacyCopy(updated.legacySource, updated, cleared);
    require(readLegacyWorld(cleared).world.cavernSettings == expected, "The Java project retained the cave settings after removing the patch");
}

void checkLushCaveProjects(const QString &source, const QString &authored, const QString &edited) {
    using namespace wp;
    const CaveLayerSettings::Patch original{{12, 39}, {625, 1, 2.0f, 13}};
    const CaveLayerSettings::Patch replacement{{-21, 31}, {725, 3, 1.5f, 26}};
    Document document;
    document.replace(flatJavaProject());
    document.setCavePatch(Layer::Chasms, CavePatchKind::Lush, replacement);
    writeJavaProject(document.project(), authored, 1700000000000LL);
    const auto fresh = readLegacyWorld(authored).world;
    require(fresh.chasmSettings && fresh.chasmSettings->lush == replacement && !fresh.chasmSettings->dripstone,
            "The Java authoring path retained the lush cave settings");

    const auto imported = readLegacyWorld(source);
    require(imported.world.cavernSettings && imported.world.cavernSettings->lush == original &&
            imported.world.cavernSettings->dripstone.has_value(), "The source project contained both cave patches");
    auto expected = *imported.world.cavernSettings;
    expected.lush = replacement;
    document.replace(imported.project());
    document.setCavePatch(Layer::Caverns, CavePatchKind::Lush, replacement);
    document.history().undo();
    require(document.world().cavernSettings == imported.world.cavernSettings, "Undo restored both cave patch settings");
    document.history().redo();
    const auto updated = document.project();
    writeLegacyCopy(updated.legacySource, updated, edited);
    const auto readable = readLegacyWorld(edited).world;
    require(readable.cavernSettings == expected && readable.cells == imported.world.cells,
            "Editing a lush cave patch retained the other Java cave and terrain data");
}

void blendSelection(const QString &source, const QString &destination) {
    using namespace wp;
    const auto imported = readLegacyWorld(source);
    Document document;
    document.replace(imported.project());
    document.copySelection({108, 27}, {.annotations = true, .blendEdges = true});
    const auto &blended = document.world();
    const QPoint edge(108, 27);
    const auto edgeHeight = blended.at(edge).rawHeight();
    require(edgeHeight != imported.world.at(edge).rawHeight() && edgeHeight != imported.world.at({98, 18}).rawHeight(),
            "The edge elevation was blended with the destination");
    const QPoint interior(132, 53);
    const auto &center = blended.at(interior);
    require(center.rawHeight() == imported.world.at(interior - QPoint(10, 9)).rawHeight(),
            "The center kept the source elevation");
    const auto updated = blended.cells;
    require(document.history().count() == 1, "Blending a selection produced one undo command");
    document.history().undo();
    require(document.world().cells == imported.world.cells, "Undo restored the original selection destination");
    document.history().redo();
    require(document.world().cells == updated, "Redo restored the blended cells");
    const auto written = document.project();
    writeLegacyCopy(written.legacySource, written, destination);
}

void checkCustomMaterialAuthoring(const QString &original, const QString &edited) {
    using namespace wp;
    const auto slot = [](int offset) { return Terrain(int(Terrain::CustomFirst) + offset); };
    const auto identity = [](int offset) { return QUuid(0x456789ab, 0xcd12, 0x4000, 0x81, 0, 0, 0, 0, 0, 0, offset); };
    const auto stone = legacyTerrainMaterial(1, 0);
    const auto gravel = legacyTerrainMaterial(13, 0);
    Document document;
    document.replace(flatJavaProject());
    document.setCustomTerrain(slot(0), CustomTerrain{.name = "Oak rail", .rows = {{legacyTerrainMaterial(17, 4), 3, 1}},
        .biome = Biome::Desert, .color = 0x997755, .identity = identity(0)});
    document.setCustomTerrain(slot(1), CustomTerrain{.name = "Silt layers", .mode = CustomTerrain::Mode::Layered,
        .rows = {{stone, 4, 1}, {legacyTerrainMaterial(159, 1), 2, 1}}, .repeat = true, .xSlope = 0.125, .zSlope = -0.0625,
        .variation = CustomTerrain::Variation{3, 2, 0.875f, 27}, .identity = identity(1)});
    document.setCustomTerrain(slot(2), CustomTerrain{.name = "Stony veins", .mode = CustomTerrain::Mode::Blobs,
        .rows = {{stone, 8, 1}, {gravel, 2, 0.75f}}, .scale = 1.25f, .identity = identity(2)});
    document.setCustomTerrain(slot(3), CustomTerrain{.name = "Loose fill", .mode = CustomTerrain::Mode::Noise,
        .rows = {{legacyTerrainMaterial(3, 0), 7, 1}, {gravel, 3, 1}}, .identity = identity(3)});
    document.setTerrainLayers(slot(1), true, true);
    auto native = document.project();
    native.dimensions[Overworld].at({12, 14}).terrain = slot(0);
    writeJavaProject(native, original, 1700000000000LL);
    const auto read = readLegacyWorld(original);
    require(read.world.customTerrain == native.dimensions.constFind(Overworld)->customTerrain, "Authored Java mixes round trip");
    const auto presets = readLegacyTerrainPresets(original);
    require(presets == read.world.customTerrain, "Java mixes can be read independently of terrain columns");
    QTemporaryDir library;
    require(library.isValid(), "Could not create a terrain preset test directory");
    const std::array digests{
        "e095c39af52d77e05ecd2f1abcfc4a6cab17afd4c5e92e4cb440ceee59beec46",
        "79f9712b13904f3b798177602fec86d63c37ec89b736637e913b9918ec5bf21b",
        "4be395d375bf3244fbe7672f356bb1e6cc5ae18df69e5c90b653cb5e65f2c98c",
        "7dbfc43e41b53297ea45f0abaf9adc8a1c1916cb3107338e2dd3a041a4e38ed2"
    };
    for (auto it = presets.cbegin(); it != presets.cend(); ++it) {
        const auto path = QDir(library.path()).filePath(QString::number(int(it.key())) + ".terrain");
        writeJavaTerrainPreset(it.value(), path);
        require(readJavaTerrainPreset(path) == it.value(), "A standalone preset retains its entire material definition");
        QFile file(path);
        require(file.open(QIODevice::ReadOnly) &&
                QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex() ==
                    digests.at(int(it.key()) - int(Terrain::CustomFirst)),
                "The standalone preset matches the complete Java reference file");
    }
    const auto biomePreset = QDir(library.path()).filePath("biome-id.terrain");
    auto javaBiome = CustomTerrain{.name = "Highland grass", .rows = {{legacyTerrainMaterial(2, 0), 3, 1}},
                                  .identity = identity(16), .javaBiomeId = 200};
    writeJavaTerrainPreset(javaBiome, biomePreset);
    require(readJavaTerrainPreset(biomePreset) == javaBiome, "A preset preserves Java biome IDs outside the native palette");
    QFile biomeReference(biomePreset);
    require(biomeReference.open(QIODevice::ReadOnly) &&
            QCryptographicHash::hash(biomeReference.readAll(), QCryptographicHash::Sha256).toHex() ==
                "6dd5b68c2d63ad47d90bc174dbdd0e80ffcd14d3765e39d1c11ad1ba145049d7",
            "The preset with an additional Java biome matches the complete Java reference file");

    Document target;
    target.replace(flatJavaProject());
    target.setCustomTerrain(slot(1), presets.value(slot(1)));
    const auto identities = target.importCustomTerrains({presets.value(slot(0)), presets.value(slot(0))}, true);
    require(identities == QList{slot(0), slot(2)} &&
            target.world().customTerrain.value(slot(0)).identity != target.world().customTerrain.value(slot(2)).identity &&
            target.world().customTerrain.value(slot(0)).identity != presets.value(slot(0)).identity,
            "Preset import fills available slots with independent copies");
    const auto imported = target.importCustomTerrains({presets.value(slot(1))}, false);
    require(imported == QList{slot(3)} && target.world().customTerrain.value(slot(3)) == target.world().customTerrain.value(slot(1)),
            "Project import shares the identity of an existing mix");
    target.history().undo();
    target.history().undo();
    require(target.world().customTerrain.keys() == QList{slot(1)}, "Batch preset import is one undo operation");
    target.importCustomTerrains({javaBiome}, false);
    const auto workspace = QDir(library.path()).filePath("terrain-library.wpnative");
    writeWorkspace(target.project(), workspace);
    require(readProject(workspace).customTerrain.value(slot(0)) == javaBiome,
            "A native workspace preserves the Java biome ID from an imported preset");
    require(read.world.surfaceSettings->subsurface == slot(1) && read.world.surfaceSettings->topLayersFollowTerrain &&
            read.world.surfaceSettings->subsurfaceLayersFollowTerrain && read.world.at({12, 14}).terrain == slot(0),
            "Authored Java material assignments round trip");
    document.replace(read.project());
    document.setCustomTerrain(slot(5), CustomTerrain{.name = "Pressed sand", .rows = {{legacyTerrainMaterial(24, 0), 3, 1}},
        .identity = identity(5)});
    document.setCustomTerrain(slot(3), std::nullopt);
    auto renamed = document.world().customTerrain.value(slot(0));
    renamed.name = "Weathered oak";
    document.setCustomTerrain(slot(0), renamed);
    document.setTerrainLayers(slot(5), false, true);
    native = document.project();
    native.dimensions[Overworld].at({13, 14}).terrain = slot(5);
    writeLegacyCopy(read.sourceBytes, native, edited);
    const auto restored = readLegacyWorld(edited).world;
    require(restored.customTerrain == document.world().customTerrain && restored.surfaceSettings == document.world().surfaceSettings &&
            restored.at({13, 14}).terrain == slot(5), "Edited Java material identities, assignments, and mixes round trip");
}

void authorGroundCover(const QString &original, const QString &edited) {
    using namespace wp;
    const auto identity = [](int offset) { return QUuid(0x456789ab, 0xcd12, 0x4000, 0x81, 0, 0, 0, 0, 0, 0, offset); };
    const QString riverId = "river-gravel.1", snowId = "snow-trim.2", clayId = "clay-bed.3";
    Document document;
    document.replace(flatJavaProject());
    auto river = GroundCoverSettings{.name = "River gravel", .palette = "Rivers",
        .material = {.name = "Gravel mix", .rows = {{legacyTerrainMaterial(13, 0), 3}}, .identity = identity(17)},
        .exportIndex = 31, .color = qRgb(128, 72, 59), .opacity = 0.625f, .thickness = 5, .edgeWidth = 6,
        .edge = GroundCoverSettings::Edge::Linear, .variation = CustomTerrain::Variation{3, 2, 0.875f, 27}};
    document.setGroundCover(riverId, river);
    document.setGroundCover(snowId, GroundCoverSettings{.name = "Snow trim",
        .material = {.name = "Snow", .rows = {{legacyTerrainMaterial(78, 7), 3}}, .identity = identity(18)},
        .color = qRgb(255, 255, 255), .thickness = 2});
    auto brush = Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100, .groundCover = riverId};
    document.applyBrush(brush, {12, 14});
    auto project = document.project();
    auto &authored = project.dimensions[Overworld];
    auto &snow = authored.groundCover[snowId].painted;
    snow.resize(authored.cells.size());
    snow.setBit(authored.index({52, 33}));
    writeJavaProject(project, original, 1700000000000LL);
    const auto opened = readLegacyWorld(original);
    require(opened.world.groundCover == authored.groundCover, "New Java project retained authored Ground Cover");

    document.replace(opened.project());
    river.name = "Shallow gravel";
    river.thickness = -3;
    river.color = qRgb(76, 113, 95);
    document.setGroundCover(riverId, river);
    document.setGroundCover(snowId, std::nullopt);
    document.history().undo();
    require(document.world().hasGroundCover(*document.world().groundCover.constFind(snowId), {52, 33}),
            "Undo restored the removed Ground Cover and its paint");
    document.history().redo();
    document.setGroundCover(clayId, GroundCoverSettings{.name = "Clay bed",
        .material = {.name = "Clay mix", .rows = {{legacyTerrainMaterial(82, 0), 3}}, .identity = identity(19)},
        .color = qRgb(208, 166, 117), .thickness = -5});
    brush.groundCover = clayId;
    document.applyBrush(brush, {72, 74});
    project = document.project();
    writeLegacyCopy(project.legacySource, project, edited);
    require(readLegacyWorld(edited).world.groundCover == project.dimensions.constFind(Overworld)->groundCover,
            "Edited Java project retained the added and edited Ground Cover layers");
}

void authorUndergroundPockets(const QString &original, const QString &edited) {
    using namespace wp;
    const QString gravelId = "gravel-deposit.1", ironId = "iron-seams.2", clayId = "clay-bed.3";
    Document document;
    document.replace(flatJavaProject());
    auto iron = UndergroundPockets{.name = "Iron seams", .palette = "Custom Layers",
        .material = CustomTerrain{.name = "Iron ore", .rows = {{legacyTerrainMaterial(15, 0), 3}},
                                   .identity = QUuid("{456789ab-cd12-4000-8100-000000000015}")},
        .color = qRgb(128, 72, 59), .frequency = 220, .minimum = -36, .maximum = 40, .scale = 90};
    document.setUndergroundPockets(ironId, iron);
    document.setUndergroundPockets(gravelId, UndergroundPockets{.name = "Gravel deposit", .palette = "Custom Layers", .terrain = Terrain::Gravel,
        .color = qRgb(127, 127, 127), .frequency = 1000, .minimum = -40, .maximum = 20});
    auto brush = Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100, .undergroundPockets = ironId};
    document.applyBrush(brush, {12, 14});
    auto project = document.project();
    auto &authored = project.dimensions[Overworld];
    authored.setPocketIntensity(authored.undergroundPockets[gravelId], {34, 52}, 4);
    writeJavaProject(project, original, 1700000000000LL);
    const auto opened = readLegacyWorld(original);
    require(opened.world.undergroundPockets == authored.undergroundPockets, "New Java project retained authored Underground Pockets");
    document.replace(opened.project());
    iron.name = "Deep iron seams";
    iron.frequency = 280;
    iron.minimum = -60;
    iron.color = qRgb(76, 113, 95);
    document.setUndergroundPockets(ironId, iron);
    document.setUndergroundPockets(gravelId, std::nullopt);
    document.history().undo();
    require(document.world().pocketIntensity(*document.world().undergroundPockets.constFind(gravelId), {34, 52}) == 4,
            "Undo restored the removed Underground Pockets layer");
    document.history().redo();
    document.setUndergroundPockets(clayId, UndergroundPockets{.name = "Clay bed", .palette = "Custom Layers", .terrain = Terrain::Sandstone,
        .color = qRgb(208, 166, 117), .frequency = 1000, .minimum = -45, .maximum = 50});
    brush.undergroundPockets = clayId;
    document.applyBrush(brush, {72, 74});
    project = document.project();
    writeLegacyCopy(project.legacySource, project, edited);
    require(readLegacyWorld(edited).world.undergroundPockets == project.dimensions.constFind(Overworld)->undergroundPockets,
            "Edited Java project retained newly authored Underground Pockets");
}
}

static void paintCombinedLayers(const QString &source, const QString &workspace, const QString &legacy, const QString &save = {}) {
    using namespace wp;
    const auto imported = readLegacyWorld(source);
    Document document;
    document.replace(imported.project());
    const QString outer = "Reference combined outer", inner = "Reference combined inner", disabled = "Reference combined disabled";
    const auto painted = [&](const QString &id, QPoint column) { return document.world().combinedLayers.constFind(id)->intensityAt(column); };
    const auto unchanged = document.world().combinedLayers;
    Brush brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 2, .strength = 50, .combinedLayer = outer};
    document.applyBrush(brush, {14, 18});
    require(painted(outer, {14, 18}) == 8, "Painting a Combined Layer applies the graded brush");
    const auto firstStroke = document.world().combinedLayers;
    document.history().undo();
    require(document.world().combinedLayers == unchanged, "Undo restores all tile paint");
    document.history().redo();
    require(document.world().combinedLayers == firstStroke, "Redo restores the exact brush result");
    document.applyBrush(brush, {18, 25}, true, 0.8f);
    require(painted(outer, {18, 25}) == 3, "The Combined Layer brush erases by strength");
    brush.strength = 37;
    document.applyBrush(brush, {127, 52});
    require(painted(outer, {129, 52}) == 6, "A Combined Layer brush spans Java tile boundaries");
    const Brush soft{.tool = Tool::Layer, .shape = BrushShape::Soft, .radius = 5, .strength = 60, .combinedLayer = outer};
    document.applyBrush(soft, {63, 76});
    require(painted(outer, {65, 76}) == 6, "The Combined Layer brush uses the graded falloff");
    brush.combinedLayer = disabled;
    brush.strength = 80;
    require(!document.world().combinedLayers.constFind(disabled)->tiles.contains({128, 0}), "The second tile has no initial disabled layer buffer");
    document.applyBrush(brush, {156, 81});
    require(painted(disabled, {156, 81}) == 12, "Painting creates a distinct custom tile buffer");
    document.applyBrush(Brush{.tool = Tool::Select, .shape = BrushShape::Square, .radius = 1}, {95, 92});
    const SelectionCopy copy{.height = false, .material = false, .fluids = false, .layers = true, .biomes = false, .replaceLayers = false};
    require(document.copySelection({142, 95}, copy) && painted(inner, {143, 96}) == 12, "Copying the selection pastes Combined Layer intensity");
    document.history().undo();
    require(painted(inner, {143, 96}) == 0, "Undo removes pasted Combined Layer intensity");
    document.history().redo();
    require(painted(inner, {143, 96}) == 12, "Redo restores pasted Combined Layer intensity");
    const auto project = document.project();
    writeWorkspace(project, workspace);
    writeLegacyCopy(imported.sourceBytes, project, legacy);
    require(readWorkspace(workspace).dimensions.constFind(Overworld)->combinedLayers == document.world().combinedLayers,
            "The native workspace retains edited Combined Layer paint");
    const auto reopened = readLegacyWorld(legacy);
    require(reopened.world.combinedLayers == document.world().combinedLayers, "The Java project retains edited Combined Layer paint and settings");
    require(reopened.world.cells == document.world().cells, "The Java project retains the adjacent terrain and selection");
    if (!save.isEmpty()) {
        exportAnvil(reopened.project(), save, {.mode = ExportSettings::Mode::Survival, .allowCommands = false,
            .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Stone,
            .starterChest = true, .includeResources = true, .clockMillis = 1700000000000LL});
    }
}

static void authorCombinedLayers(const QString &fixture, const QString &authored, const QString &edited, const QString &save = {}) {
    using namespace wp;
    const QString mix = "native-combined-mix", nested = "native-combined-nested", discard = "native-combined-discard";
    const QString extra = "native-combined-extra";
    const auto cover = QStringLiteral("Reference combined gravel");
    const auto pocket = QStringLiteral("Reference combined clay");
    auto world = readLegacyWorld(fixture).world;
    world.combinedLayers.clear();
    world.combinedTileOrder.clear();
    Document document;
    document.replace(std::move(world));
    document.setCustomTerrain(Terrain::CustomFirst, CustomTerrain{.name = "Clay cap", .rows = {{legacyTerrainMaterial(172, 0), 3}},
        .identity = QUuid("96470723-163b-44e1-a2a1-88f45f681a70")});
    const CombinedLayer child{.name = "Winter gravel", .description = "Nested components", .palette = "Custom Layers",
        .color = 0xff5a9fa2, .opacity = 0.6f, .components = {{"Frost", 0.7f}, {cover, 1.25f}}};
    document.setCombinedLayer(nested, child);
    CombinedLayer parent{.name = "Terracotta hills", .description = "Terrain and deposits", .palette = "Landscapes",
        .terrain = "CUSTOM_1", .biome = 37, .color = 0xffba7428, .components = {{nested, 0.75f}, {pocket, 0.4f}}};
    document.setCombinedLayer(mix, parent);
    document.setCombinedLayer(discard, CombinedLayer{.name = "Temporary coat", .terrain = "SANDSTONE", .biome = 2,
                                                     .exportLayer = false});
    for (const auto &id : {mix, discard}) {
        document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 3, .strength = 100, .combinedLayer = id}, {21, 22});
    }
    writeJavaProject(document.project(), authored, 1700000000000LL);
    const auto saved = readLegacyWorld(authored);
    require(saved.world.combinedLayers == document.world().combinedLayers && saved.world.customTerrain == document.world().customTerrain,
            "Fresh Java project retains nested Combined Layers, custom terrain and paint");
    document.replace(saved.project());
    bool cycleRejected = false;
    try {
        auto cyclic = child;
        cyclic.components.push_back({mix});
        document.setCombinedLayer(nested, cyclic);
    } catch (const std::runtime_error &) { cycleRejected = true; }
    require(cycleRejected, "The Combined Layer editor rejects a circular reference");
    document.setCombinedLayer(discard, std::nullopt);
    document.setCombinedLayer(extra, CombinedLayer{.name = "Cold slopes", .biome = 12, .components = {{"Frost", 1.4f}}});
    parent.name = "Clay ridges";
    parent.components = {{pocket, 0.65f}, {extra, 0.8f}, {nested, 0.5f}};
    document.setCombinedLayer(mix, parent);
    require(document.world().combinedLayers.constFind(mix)->intensityAt({21, 22}) == 15,
            "Editing Combined Layer definitions preserves paint");
    writeLegacyCopy(saved.sourceBytes, document.project(), edited);
    const auto reopened = readLegacyWorld(edited);
    require(reopened.world.combinedLayers == document.world().combinedLayers, "Java editing preserves new references and removes deleted layers");
    if (!save.isEmpty()) {
        exportAnvil(reopened.project(), save, {.mode = ExportSettings::Mode::Survival, .allowCommands = false,
            .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Stone,
            .starterChest = true, .includeResources = true, .clockMillis = 1700000000000LL});
    }
}

// Native project formats 30 to 33: formats 30 and 32 were each written by two branches (see readWorld), 31 adds every
// biome, the populate flag and optional export settings, 33 combines transforms with the format 32 custom biomes layout.
static void checkNativeFormatVersions() {
    using namespace wp;
    QTemporaryDir directory;
    require(directory.isValid(), "Could not create a native format test directory");
    const auto base = generate("Formats", QRect(0, 0, 128, 128), 4242, 62, Landscape::Hills);
    const auto path = [&](const QString &name) { return directory.filePath(name + ".wpnative"); };
    const auto bytes = [](const QString &file) {
        QFile in(file);
        require(in.open(QIODevice::ReadOnly), "Could not read a native project");
        return in.readAll();
    };
    const auto store = [](const QString &file, const QByteArray &data) {
        QFile out(file);
        require(out.open(QIODevice::WriteOnly) && out.write(data) == data.size(), "Could not write a native project");
    };
    const auto version = [](const QByteArray &data) { return (quint8(data[8]) << 8) | quint8(data[9]); };
    const auto sameCells = [](const World &a, const World &b) {
        if (a.cells.size() != b.cells.size()) { return false; }
        for (qsizetype i = 0; i < a.cells.size(); ++i) {
            const auto &x = a.cells[i], &y = b.cells[i];
            if (x.height != y.height || x.water != y.water || x.terrain != y.terrain || x.biome != y.biome || x.populate != y.populate ||
                x.annotation != y.annotation || x.forest != y.forest) { return false; }
        }
        return true;
    };
    // The terrain payload is qCompress output: the uncompressed size, big-endian, then a zlib stream.
    const auto payloadStart = [](const QByteArray &data, const World &world, int cellBytes) {
        QByteArray marker(4, Qt::Uninitialized);
        qToBigEndian(quint32(world.cells.size() * cellBytes), marker.data());
        marker.append(char(0x78));
        const auto at = data.lastIndexOf(marker);
        require(at > 10, "Could not find the terrain payload");
        return at;
    };

    auto transformed = base;
    transformed.factoryTransforms = {HeightMapTransform{.scaleX = 1.5f, .scaleY = 1.5f, .copyName = false},
                                     HeightMapTransform{.offsetX = -64, .offsetY = 32}};
    writeProject(transformed, path("v30"));
    const auto v30 = bytes(path("v30"));
    require(version(v30) == 30, "A project with only tile factory transforms uses format 30");
    auto read = readProject(path("v30"));
    require(read.factoryTransforms == transformed.factoryTransforms && !read.exportSettings && sameCells(read, transformed),
            "Format 30 keeps tile factory transforms");

    auto exported = base;
    exported.exportSettings = DimensionExportSettings{.sand = DimensionExportSettings::FloatMode::Drop, .skyLight = false,
                                                      .removeFloatingLeaves = true};
    writeProject(exported, path("v31"));
    const auto v31 = bytes(path("v31"));
    require(version(v31) == 31, "Export settings alone use format 31");
    read = readProject(path("v31"));
    require(read.exportSettings == exported.exportSettings && read.factoryTransforms.isEmpty() && sameCells(read, exported),
            "Format 31 keeps export settings");

    auto biomes = base;
    biomes.populate = true;
    biomes.cells[5].biome = Biome(int(Biome::LegacyCount) + 7);
    biomes.cells[9].populate = true;
    writeProject(biomes, path("v31b"));
    require(version(bytes(path("v31b"))) == 31, "Newer biomes use format 31");
    read = readProject(path("v31b"));
    require(read.populate && !read.exportSettings && sameCells(read, biomes), "Format 31 keeps biomes, Populate and the populate flag");

    auto everything = biomes;
    everything.factoryTransforms = transformed.factoryTransforms;
    everything.exportSettings = exported.exportSettings;
    writeProject(everything, path("v33"));
    const auto v33 = bytes(path("v33"));
    require(version(v33) == 33, "Transforms with format 31 data use format 33");
    read = readProject(path("v33"));
    require(read.factoryTransforms == everything.factoryTransforms && read.exportSettings == everything.exportSettings &&
            read.populate && sameCells(read, everything), "Format 33 keeps transforms, export settings, biomes and Populate");

    // The transforms branch wrote format 32 as format 33 without the custom biome count.
    auto transformed32 = v33;
    transformed32.remove(payloadStart(transformed32, everything, 19) - 9, 2);
    transformed32[8] = 0;
    transformed32[9] = 32;
    store(path("v32-transforms"), transformed32);
    read = readProject(path("v32-transforms"));
    require(read.factoryTransforms == everything.factoryTransforms && read.exportSettings == everything.exportSettings &&
            read.populate && read.customBiomes.isEmpty() && sameCells(read, everything), "Format 32 written with transforms still loads");

    // Custom biomes without transforms use the settings branch's format 32; with transforms, format 33.
    auto custom = exported;
    custom.customBiomes = {CustomBiomeEntry{.id = 200, .name = "Moon dust", .colour = 0xff806040u}};
    writeProject(custom, path("v32"));
    require(version(bytes(path("v32"))) == 32, "Custom biomes alone use format 32");
    read = readProject(path("v32"));
    require(read.customBiomes == custom.customBiomes && read.exportSettings == custom.exportSettings && read.factoryTransforms.isEmpty() &&
            sameCells(read, custom), "Format 32 keeps custom biomes and export settings");
    custom.factoryTransforms = transformed.factoryTransforms;
    writeProject(custom, path("v33b"));
    require(version(bytes(path("v33b"))) == 33, "Custom biomes with transforms use format 33");
    read = readProject(path("v33b"));
    require(read.customBiomes == custom.customBiomes && read.factoryTransforms == custom.factoryTransforms &&
            read.exportSettings == custom.exportSettings && sameCells(read, custom), "Format 33 keeps custom biomes and transforms");

    // The export settings branch wrote format 30 with the export settings and no flag bytes before them.
    auto legacy = v31;
    const auto settingsEnd = payloadStart(legacy, exported, 19);
    legacy.remove(settingsEnd - 9, 2);
    legacy[8] = 0;
    legacy[9] = 30;
    store(path("v30-settings"), legacy);
    read = readProject(path("v30-settings"));
    require(read.exportSettings == exported.exportSettings && read.factoryTransforms.isEmpty() && !read.populate && sameCells(read, exported),
            "Format 30 written with export settings still loads");

    // Early transform-only format 30 files stored cells without tree intensities, and without annotations.
    for (const int cellBytes : {17, 16}) {
        auto older = v30;
        const auto start = payloadStart(older, transformed, 19);
        const auto cells = qUncompress(older.mid(start));
        require(cells.size() == transformed.cells.size() * 19, "Could not unpack the terrain payload");
        QByteArray shorter;
        for (qsizetype i = 0; i < transformed.cells.size(); ++i) { shorter.append(cells.mid(i * 19, cellBytes)); }
        older.truncate(start);
        older.append(qCompress(shorter, 5));
        store(path(QStringLiteral("v30-%1").arg(cellBytes)), older);
        read = readProject(path(QStringLiteral("v30-%1").arg(cellBytes)));
        auto expected = transformed;
        for (auto &cell : expected.cells) {
            cell.forest = {};
            if (cellBytes == 16) { cell.annotation = 0; }
        }
        require(read.factoryTransforms == transformed.factoryTransforms && sameCells(read, expected),
                "Early format 30 transform files with shorter cells still load");
    }
}

// The block names in the palettes of one exported 1.18+ chunk.
static QSet<QString> chunkBlockNames(const QString &region, int chunkX, int chunkZ) {
    QFile file(region);
    if (!file.open(QIODevice::ReadOnly)) { return {}; }
    const auto bytes = file.readAll();
    const int index = (chunkX & 31) + (chunkZ & 31) * 32;
    const auto entry = qFromBigEndian<quint32>(bytes.constData() + index * 4);
    const qsizetype offset = qsizetype(entry >> 8) * 4096;
    if (!offset || offset + 5 > bytes.size()) { return {}; }
    const auto length = qFromBigEndian<quint32>(bytes.constData() + offset);
    const auto root = wp::nbt::read(wp::nbt::unzip(QByteArrayView(bytes).sliced(offset + 5, length - 1), 64 * 1024 * 1024));
    QSet<QString> names;
    for (const auto &section : root.get("sections").children) {
        for (const auto &state : section.get("block_states").get("palette").children) { names.insert(state.get("Name").text); }
    }
    return names;
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        using namespace wp;
        auto arguments = app.arguments();
        if (arguments.size() >= 5 && arguments[1] == "--author-combined-layers") {
            authorCombinedLayers(arguments[2], arguments[3], arguments[4], arguments.value(5));
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--check-combined-authoring") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a Combined Layer authoring directory");
            const auto save = directory.filePath("minecraft");
            authorCombinedLayers(arguments[2], directory.filePath("authored.world"), directory.filePath("edited.world"), save);
            for (const auto &[name, hash] : {
                std::pair{"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "f6d1e6ac8285672ee0d3b1703f69add72e5788852c64fbc5334e5c8dfa368000"}
            }) {
                QFile file(QDir(save).filePath(QString::fromLatin1(name)));
                require(file.open(QIODevice::ReadOnly) && QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex() == hash,
                        "Export from the edited Combined Layer project differs from Java");
            }
            return 0;
        }
        if (arguments.size() >= 5 && arguments[1] == "--paint-combined-layers") {
            paintCombinedLayers(arguments[2], arguments[3], arguments[4], arguments.value(5));
            return 0;
        }
        if ((arguments.size() == 5 || arguments.size() == 6) && arguments[1] == "--plants-preset") {
            // --plants-preset <project.world> <layer id> <output.layer> [Java preset]
            const auto imported = readLegacyWorld(arguments[2]);
            const auto &id = arguments[3];
            require(imported.world.plantLayers.contains(id), "The fixture has the Plants layer");
            writeJavaPlantLayerPreset(id, imported.world.plantLayers.value(id), arguments[4]);
            if (arguments.size() == 6) {
                QFile created(arguments[4]), expected(arguments[5]);
                require(created.open(QIODevice::ReadOnly) && expected.open(QIODevice::ReadOnly) && created.readAll() == expected.readAll(),
                        "Plants preset bytes differ from the Java reference");
            }
            auto [presetId, preset] = readJavaLayerPreset(arguments[4]);
            auto expectedLayer = imported.world.plantLayers.value(id);
            expectedLayer.painted.clear();
            require(presetId == id && std::get_if<PlantLayer>(&preset) && *std::get_if<PlantLayer>(&preset) == expectedLayer,
                    "The Plants preset reads back unchanged");
            Document document;
            document.replace(flatJavaProject());
            document.importLayerPresets({{presetId, preset}});
            require(document.world().plantLayers.value(id) == expectedLayer, "Importing the Plants preset adds the layer");
            document.history().undo();
            require(document.world().plantLayers.isEmpty(), "Undo removes the imported Plants preset");
            PlantLayer authored{.name = "Authored", .plants = QVector<std::optional<PlantSetting>>(qsizetype(plantCatalog().size()))};
            authored.plants[27] = PlantSetting{3, 2, 6};
            document.setPlantLayer("Authored.1", authored);
            document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100, .groundCover = "Authored.1"}, {10, 10});
            authored.generateFarmland = false;
            document.setPlantLayer("Authored.1", authored);
            require(!document.world().plantLayers.value("Authored.1").generateFarmland && document.world().hasBitLayer("Authored.1", {10, 10}),
                    "Editing a Plants layer keeps its paint");
            bool rejected = false;
            authored.plants[27]->growthTo = 1;
            try { document.setPlantLayer("Authored.1", authored); } catch (const std::runtime_error &) { rejected = true; }
            require(rejected, "Invalid growth ranges are rejected");
            document.setPlantLayer("Authored.1", std::nullopt);
            require(!document.world().plantLayers.contains("Authored.1"), "A Plants layer can be removed");
            document.history().undo();
            require(document.world().hasBitLayer("Authored.1", {10, 10}), "Undo restores the removed Plants layer with its paint");
            const auto workspace = QDir::temp().filePath("wp-plants-authored.wpnative");
            writeWorkspace(document.project(), workspace);
            require(readWorkspace(workspace).dimensions.constFind(Overworld)->plantLayers == document.world().plantLayers, "Authored Plants layers save natively");
            QFile::remove(workspace);
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--plants-edit") {
            // Paints a Plants layer, changes its settings and saves a Java copy for Java WorldPainter to check.
            const auto imported = readLegacyWorld(arguments[2]);
            Document document;
            document.replace(imported.project());
            const QString meadow = "Reference plants meadow";
            document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100, .groundCover = meadow}, {100, 20});
            PlantLayer authored{.name = "Authored crops", .description = "Made in the native editor", .color = 0xffaa5500,
                                .plants = QVector<std::optional<PlantSetting>>(qsizetype(plantCatalog().size()))};
            authored.plants[27] = PlantSetting{3, 2, 6};
            document.setPlantLayer("Authored crops.1", authored);
            document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100,
                                      .groundCover = "Authored crops.1"}, {20, 100});
            auto edited = document.project();
            edited.dimensions[Overworld].plantLayers[meadow].plants[2] = PlantSetting{7, 1, 1};
            writeLegacyCopy(imported.sourceBytes, edited, arguments[3]);
            return 0;
        }
        if ((arguments.size() == 4 || arguments.size() == 5) && arguments[1] == "--terrains-roundtrip") {
            // --terrains-roundtrip <project.world> <expected built-in terrain count> [Java project to write]
            const auto imported = readLegacyWorld(arguments[2]);
            require(!imported.convertedMaterials, "Every built-in Java terrain imports without conversion");
            QSet<Terrain> terrains;
            for (const auto &cell : imported.world.cells) {
                if (cell.present) { terrains.insert(cell.terrain); }
            }
            require(terrains.size() == arguments[3].toInt(), "The fixture paints the expected built-in terrains");
            require(imported.world.surfaceSettings && imported.world.surfaceSettings->subsurface == Terrain::Rock,
                    "The Rock subsurface material imports");
            for (const auto terrain : terrains) {
                require(QString::fromLatin1(name(terrain)).compare(imported.world.terrainName(terrain)) == 0 &&
                        javaTerrainName(terrain) == QLatin1String(JavaTerrainNames[builtinTerrainIndex(terrain)]),
                        "Every terrain keeps its palette and Java names");
            }
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a terrain round trip directory");
            const auto workspace = directory.filePath("terrains.wpnative");
            writeWorkspace(imported.project(), workspace);
            const auto reread = readWorkspace(workspace).dimensions.value(Overworld);
            require(reread.cells == imported.world.cells && reread.surfaceSettings->subsurface == Terrain::Rock,
                    "A native project keeps every built-in terrain");
            const auto java = arguments.size() == 5 ? arguments[4] : directory.filePath("terrains.world");
            auto project = imported.project();
            project.legacySource.clear();
            writeJavaProject(project, java, 1700000000000LL);
            const auto authored = readLegacyWorld(java);
            require(!authored.convertedMaterials, "A Java project written natively keeps every terrain");
            for (qsizetype i = 0; i < authored.world.cells.size(); ++i) {
                require(authored.world.cells[i].terrain == imported.world.cells[i].terrain, "A Java project written natively keeps every terrain");
            }
            return 0;
        }
        if (arguments.size() >= 6 && arguments.size() <= 8 && arguments[1] == "--merge") {
            // --merge <project.world> <existing save> <output> <default|replace|clear|underground> [SHA-256 digest of the region]
            // [Java's merged level.dat, uncompressed]
            const auto imported = readLegacyWorld(arguments[2]);
            MergeOptions options;
            const bool lit = arguments[5].endsWith("-lit");
            const QString variant = lit ? arguments[5].chopped(4) : arguments[5];
            if (variant == "default") {
                options.mergeBlocksAboveGround = options.mergeBlocksUnderground = options.mergeBiomesAboveGround = true;
            } else if (variant == "replace") {
                options.replaceChunks = true;
            } else if (variant == "blocks") {
                options.mergeBlocksAboveGround = options.mergeBlocksUnderground = true;
            } else if (variant == "clear") {
                options.mergeBlocksAboveGround = options.mergeBiomesAboveGround = options.mergeBiomesUnderground = true;
                options.clearTrees = options.clearVegetation = options.clearManMadeAboveGround = options.clearManMadeBelowGround = true;
                options.clearResources = options.fillCaves = true;
                options.surfaceMergeDepth = 3;
            } else if (variant == "underground") {
                options.mergeBlocksUnderground = options.mergeBiomesUnderground = true;
            } else {
                throw std::runtime_error("Unknown merge variant");
            }
            ExportSettings settings{.mode = ExportSettings::Mode::Survival, .allowCommands = false,
                .edition = ExportSettings::Edition::Java12111, .layout = ExportSettings::Layout::WorldPainter,
                .subsurface = ExportSettings::Subsurface::Project, .scheduleFluids = true, .clockMillis = 1700000000000LL,
                .plantSeed = imported.world.seed};
            settings.includeLighting = settings.calculateLeafDistances = lit;
            QDir(arguments[4]).removeRecursively();
            // Give the existing save another seed, so the merge must replace it with the project's.
            QTemporaryDir existingCopy;
            require(existingCopy.isValid(), "Could not copy the existing save");
            const std::function<void(const QString &, const QString &)> copyDirectory = [&](const QString &from, const QString &to) {
                QDir().mkpath(to);
                for (const auto &entry : QDir(from).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
                    const auto target = QDir(to).filePath(entry.fileName());
                    if (entry.isDir()) { copyDirectory(entry.filePath(), target); }
                    else { require(QFile::copy(entry.filePath(), target), "Could not copy the existing save"); }
                }
            };
            const auto existing = existingCopy.filePath("save");
            if (arguments[3].endsWith(".world")) {
                // The existing save is the export of a project (Java's export, which the native export matches here).
                const auto base = readLegacyWorld(arguments[3]);
                ExportSettings exportSettings = settings;
                // The Minecraft version of the project's platform, like WorldPainter's export.
                const auto &platform = base.options.platform;
                using Edition = ExportSettings::Edition;
                if (platform == u"org.pepsoft.anvil") { exportSettings.edition = Edition::Java112; }
                else if (platform == u"org.pepsoft.mcregion") { exportSettings.edition = Edition::McRegion; }
                else if (platform == u"org.pepsoft.anvil.1.13") { exportSettings.edition = Edition::Java115; }
                else if (platform == u"org.pepsoft.anvil.1.17") { exportSettings.edition = Edition::Java117; }
                exportSettings.includeLighting = exportSettings.calculateLeafDistances = false;
                exportSettings.plantSeed = base.world.seed;
                // Like Java's export, the project's own starter chest setting.
                exportSettings.starterChest = base.options.starterChest;
                exportAnvil(base.project(), existing, exportSettings);
            } else {
                copyDirectory(arguments[3], existing);
            }
            {
                QFile level(QDir(existing).filePath("level.dat"));
                require(level.open(QIODevice::ReadOnly), "The existing save has a level");
                auto root = nbt::read(nbt::unzip(level.readAll(), 32 * 1024 * 1024));
                level.close();
                auto &data = root.fields["Data"];
                if (data.fields.contains("WorldGenSettings")) { data.fields["WorldGenSettings"].fields["seed"] = nbt::longInt(imported.world.seed + 1); }
                else { data.fields["RandomSeed"] = nbt::longInt(imported.world.seed + 1); }
                // Merge with the edition of the existing save, like JavaWorldMerger with the project's platform.
                const auto version = data.fields.contains("DataVersion") ? int(data.get("DataVersion").number) : 0;
                using Edition = ExportSettings::Edition;
                if (version < 2860) {
                    settings.edition = version >= 2724 ? Edition::Java117 : version >= 2225 ? Edition::Java115
                        : data.fields.contains("version") && data.get("version").number == 19132 ? Edition::McRegion : Edition::Java112;
                }
                require(level.open(QIODevice::WriteOnly | QIODevice::Truncate) && level.write(nbt::zip(nbt::write(root), true)) > 0,
                        "Could not change the existing save's seed");
            }
            mergeAnvil(imported.project(), existing, arguments[4], options, settings);
            // The digest of the region files in name order (just the file for a single region).
            QCryptographicHash hash(QCryptographicHash::Sha256);
            const auto regionNames = QDir(QDir(arguments[4]).filePath("region")).entryList({"r.*.mca", "r.*.mcr"}, QDir::Files, QDir::Name);
            require(!regionNames.isEmpty(), "The merge wrote its region");
            for (const auto &name : regionNames) {
                QFile region(QDir(arguments[4]).filePath("region/" + name));
                require(region.open(QIODevice::ReadOnly), "The merge wrote its region");
                const auto bytes = region.readAll();
                if (!name.endsWith(".mcr")) {
                    hash.addData(bytes);
                    continue;
                }
                // MCRegionChunk stamps LastUpdate with the wall clock, so Beta regions are compared chunk by chunk with that
                // value zeroed: the slot number (big-endian) and the uncompressed NBT of each chunk in slot order.
                for (int slot = 0; slot < 1024; ++slot) {
                    const auto entry = qFromBigEndian<quint32>(bytes.constData() + slot * 4);
                    if (!entry) { continue; }
                    const qsizetype offset = qsizetype(entry >> 8) * 4096;
                    const auto length = qFromBigEndian<quint32>(bytes.constData() + offset);
                    auto nbtBytes = nbt::unzip(bytes.mid(offset + 5, length - 1), 64 * 1024 * 1024);
                    const QByteArray marker("\x04\x00\x0aLastUpdate", 13);
                    const auto at = nbtBytes.indexOf(marker);
                    if (at >= 0) { nbtBytes.replace(at + marker.size(), 8, QByteArray(8, '\0')); }
                    QByteArray number(4, Qt::Uninitialized);
                    qToBigEndian(quint32(slot), number.data());
                    hash.addData(number);
                    hash.addData(nbtBytes);
                }
            }
            const auto digest = hash.result().toHex();
            if (arguments.size() >= 7) { require(digest == arguments[6].toLatin1(), "The merged region differs from Java's merge"); }
            QFile level(QDir(arguments[4]).filePath("level.dat"));
            require(level.open(QIODevice::ReadOnly), "The merge wrote its level");
            const auto levelBytes = nbt::unzip(level.readAll(), 32 * 1024 * 1024);
            if (arguments.size() == 8) {
                QFile expected(arguments[7]);
                require(expected.open(QIODevice::ReadOnly) && expected.readAll() == levelBytes, "The merged level.dat differs from Java's merge");
            }
            const auto levelRoot = nbt::read(levelBytes);
            const auto &levelData = levelRoot.get("Data");
            require((levelData.fields.contains("WorldGenSettings") ? levelData.get("WorldGenSettings").get("seed") : levelData.get("RandomSeed")).number ==
                        imported.world.seed,
                    "Like JavaWorldMerger, the merge gives the level the project's Minecraft seed");
            std::cout << digest.constData() << '\n';
            return 0;
        }
        if (arguments.size() == 5 && arguments[1] == "--world-options") {
            // --world-options <project.world> <edited copy.world> <new project.world>: export options survive Java copies,
            // new Java projects and native workspaces. Prints the options so Java can confirm it reads the same.
            const auto print = [](const WorldOptions &o) {
                static const char *names[]{"SURVIVAL", "CREATIVE", "ADVENTURE", "HARDCORE"};
                const auto &b = o.border;
                std::cout << names[int(o.gameType)] << ' ' << o.difficulty << ' ' << (o.allowCheats ? "true" : "false") << ' '
                          << (o.mapFeatures ? "true" : "false") << ' ' << (o.starterChest ? "true" : "false") << ' ' << b.centreX << ' ' << b.centreZ
                          << ' ' << b.size << ' ' << b.safeZone << ' ' << b.warningBlocks << ' ' << b.warningTime << ' ' << b.sizeLerpTarget << ' '
                          << b.sizeLerpTime << ' ' << b.damagePerBlock << ' ' << (const char *[]){"DEFAULT", "LARGE_BIOMES", "AMPLIFIED"}[int(o.generator)] << '\n';
            };
            const auto imported = readLegacyWorld(arguments[2]);
            require(imported.options.gameType == WorldOptions::GameType::Adventure && imported.options.difficulty == 1 &&
                    imported.options.allowCheats && !imported.options.mapFeatures && imported.options.border.size == 2000 &&
                    imported.options.border.damagePerBlock == 0.5f, "The Java project's export options are read");
            auto project = imported.project();
            WorldOptions edited{.gameType = WorldOptions::GameType::Hardcore, .difficulty = 3, .allowCheats = false, .mapFeatures = true,
                                .starterChest = true, .border = {-300, 400, 1234, 3, 11, 25, 600, 9000, 1.25f},
                                .generator = WorldOptions::Generator::LargeBiomes};
            edited.platform = imported.options.platform;
            project.options = edited;
            writeLegacyCopy(imported.sourceBytes, project, arguments[3]);
            require(readLegacyWorld(arguments[3]).options == edited, "An edited Java copy keeps the export options");
            Document document;
            document.replace(flatJavaProject());
            WorldOptions fresh{.gameType = WorldOptions::GameType::Creative, .difficulty = 0, .allowCheats = true, .mapFeatures = false,
                               .starterChest = false, .border = {10, -20, 500, 6, 7, 8, 9, 10, 0.75f},
                               .generator = WorldOptions::Generator::Amplified};
            document.setOptions(fresh);
            writeJavaProject(document.project(), arguments[4], 1700000000000LL);
            // New Java projects target the bundled schema's platform.
            auto reread = readLegacyWorld(arguments[4]).options;
            require(!reread.platform.isEmpty(), "A new Java project records its platform");
            reread.platform.clear();
            require(reread == fresh, "A new Java project keeps the export options");
            QTemporaryDir directory;
            const auto workspace = directory.filePath("options.wpnative");
            writeWorkspace(document.project(), workspace);
            require(readWorkspace(workspace).options == fresh, "A native workspace keeps the export options");
            print(edited);
            print(fresh);
            return 0;
        }
        if (arguments.size() == 6 && arguments[1] == "--data-packs") {
            // --data-packs <project.world> <pack directory> <output directory> <Java-readable copy prefix>: World2.dataPacks are
            // read, copied into exported saves (missing ones skipped) and written to edited copies and new projects.
            const auto imported = readLegacyWorld(arguments[2]);
            require(imported.options.dataPacks == QStringList({"trail-pack.zip", "missing-pack.zip"}), "The Java project's data packs are read");
            auto project = imported.project();
            const auto pack = QDir(arguments[3]).absoluteFilePath("trail-pack.zip");
            project.options.dataPacks = {pack, QDir(arguments[3]).absoluteFilePath("missing-pack.zip")};
            auto options = exportSettingsFor(project.options);
            options.layout = ExportSettings::Layout::WorldPainter;
            options.clockMillis = 1700000000000LL;
            QDir().mkpath(arguments[4]);
            const auto save = QDir(arguments[4]).filePath("save");
            QDir(save).removeRecursively();
            exportAnvil(project, save, options);
            QFile copied(QDir(save).filePath("datapacks/trail-pack.zip")), source(pack);
            require(copied.open(QIODevice::ReadOnly) && source.open(QIODevice::ReadOnly) && copied.readAll() == source.readAll(),
                    "Export copies a data pack into datapacks/");
            require(QDir(QDir(save).filePath("datapacks")).entryList(QDir::Files).size() == 1, "Export skips a missing data pack");
            project.options.dataPacks = {"first.zip", "second.zip", "third.zip"};
            const auto edited = arguments[5] + "-edited.world";
            writeLegacyCopy(imported.sourceBytes, project, edited);
            require(readLegacyWorld(edited).options.dataPacks == project.options.dataPacks, "An edited Java copy keeps its data packs");
            project.options.dataPacks.clear();
            const auto cleared = arguments[5] + "-cleared.world";
            writeLegacyCopy(imported.sourceBytes, project, cleared);
            require(readLegacyWorld(cleared).options.dataPacks.isEmpty(), "Clearing the data packs stores none");
            Document document;
            document.replace(flatJavaProject());
            auto fresh = document.project().options;
            fresh.dataPacks = {"fresh.zip"};
            document.setOptions(fresh);
            const auto created = arguments[5] + "-new.world";
            writeJavaProject(document.project(), created, 1700000000000LL);
            require(readLegacyWorld(created).options.dataPacks == QStringList{"fresh.zip"}, "A new Java project keeps its data packs");
            QTemporaryDir directory;
            const auto workspace = directory.filePath("packs.wpnative");
            writeWorkspace(document.project(), workspace);
            require(readWorkspace(workspace).options.dataPacks == QStringList{"fresh.zip"}, "A native workspace keeps its data packs");
            std::cout << "data packs ok\n";
            return 0;
        }
        if (arguments.size() == 5 && arguments[1] == "--generator-options") {
            // --generator-options <Superflat project> <custom generator project> <output directory>: the generator settings
            // survive edited Java copies and native workspaces; Buffet and Customized worlds are refused at export.
            QDir().mkpath(arguments[4]);
            for (const auto &source : {arguments[2], arguments[3]}) {
                const auto imported = readLegacyWorld(source);
                require(imported.options.generator == WorldOptions::Generator::Flat ? imported.options.superflat.layers.size() == 3
                                                                                    : !imported.options.customSettings.isEmpty(),
                        "The Java project's generator settings are read");
                auto project = imported.project();
                project.options.difficulty = 3;
                const auto copy = QDir(arguments[4]).filePath(QFileInfo(source).fileName());
                writeLegacyCopy(imported.sourceBytes, project, copy);
                require(readLegacyWorld(copy).options == project.options, "An edited Java copy keeps its generator");
                const auto workspace = QDir(arguments[4]).filePath(QFileInfo(source).baseName() + ".wpnative");
                writeWorkspace(project, workspace);
                require(readWorkspace(workspace).options == project.options, "A native workspace keeps the generator settings");
                project.options.generator = WorldOptions::Generator::Buffet;
                bool refused = false;
                try { exportAnvil(project, QDir(arguments[4]).filePath("buffet"), exportSettingsFor(project.options)); }
                catch (const std::runtime_error &) { refused = true; }
                require(refused, "A Buffet world is refused like WorldPainter does");
            }
            std::cout << "generator options ok\n";
            return 0;
        }
        if (arguments.size() == 6 && arguments[1] == "--export-level") {
            // --export-level <project.world> <12111|117|115|112|region> <output> <Java level.dat>: the project's World2
            // export options (game type, difficulty, commands, structures, world border) give Java's level.dat.
            const auto imported = readLegacyWorld(arguments[2]);
            auto options = exportSettingsFor(imported.options);
            options.edition = arguments[3] == "112" ? ExportSettings::Edition::Java112 : arguments[3] == "115" ? ExportSettings::Edition::Java115
                            : arguments[3] == "117" ? ExportSettings::Edition::Java117 : arguments[3] == "region" ? ExportSettings::Edition::McRegion
                            : ExportSettings::Edition::Java12111;
            options.layout = ExportSettings::Layout::WorldPainter;
            options.subsurface = ExportSettings::Subsurface::Project;
            options.clockMillis = 1700000000000LL;
            QDir(arguments[4]).removeRecursively();
            exportAnvil(imported.project(), arguments[4], options);
            QFile level(QDir(arguments[4]).filePath("level.dat")), expected(arguments[5]);
            require(level.open(QIODevice::ReadOnly) && expected.open(QIODevice::ReadOnly), "Both saves have a level.dat");
            require(nbt::unzip(level.readAll(), 1 << 24) == nbt::unzip(expected.readAll(), 1 << 24), "level.dat differs from the Java reference");
            std::cout << "level.dat matches\n";
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--export-settings") {
            // --export-settings <export-settings-B fixture> <folder>: Dimension.exportSettings through native and Java saves.
            using FloatMode = DimensionExportSettings::FloatMode;
            const auto imported = readLegacyWorld(arguments[2]);
            const DimensionExportSettings expected{FloatMode::LeaveFloating, FloatMode::LeaveFloating, FloatMode::Drop, FloatMode::Drop,
                FloatMode::Drop, false, true, true, true, true, false, true, false};
            require(imported.world.exportSettings == expected, "The Java export settings import");
            const QDir folder(arguments[3]);
            require(folder.mkpath("."), "Could not create the export settings folder");
            auto project = imported.project();
            const auto workspace = folder.filePath("settings.wpnative");
            writeWorkspace(project, workspace);
            require(readWorkspace(workspace).dimensions.value(Overworld).exportSettings == expected, "Native projects keep the export settings");
            const DimensionExportSettings edited{FloatMode::Drop, FloatMode::LeaveFloating, FloatMode::Support, FloatMode::LeaveFloating,
                FloatMode::Support, true, false, false, true, false, false, false, true};
            project.dimensions[Overworld].exportSettings = edited;
            writeLegacyCopy(imported.sourceBytes, project, folder.filePath("edited.world"));
            require(readLegacyWorld(folder.filePath("edited.world")).world.exportSettings == edited, "Edited Java copies keep the export settings");
            writeJavaProject(project, folder.filePath("new.world"), 1700000000000LL);
            require(readLegacyWorld(folder.filePath("new.world")).world.exportSettings == edited, "New Java projects keep the export settings");
            project.dimensions[Overworld].exportSettings.reset();
            writeLegacyCopy(imported.sourceBytes, project, folder.filePath("cleared.world"));
            require(!readLegacyWorld(folder.filePath("cleared.world")).world.exportSettings, "Clearing the export settings writes null");
            return 0;
        }
        if (arguments.size() == 7 && arguments[1] == "--import-check") {
            // --import-check <project.world> <12111|117|115|112> <read-only mode> <holes 0|1> <digest>: exports the project,
            // optionally drops chunks (a missing tile and scattered chunks), and imports the save like JavaMapImporter.
            // It outlives this branch: the import below reads the save.
            static QTemporaryDir directory;
            require(directory.isValid(), "Could not create an import directory");
            const auto save = directory.filePath("save");
            const auto imported = readLegacyWorld(arguments[2]);
            const auto code = arguments[3];
            const auto edition = code == "112" ? ExportSettings::Edition::Java112 : code == "115" ? ExportSettings::Edition::Java115
                               : code == "117" ? ExportSettings::Edition::Java117 : ExportSettings::Edition::Java12111;
            exportAnvil(imported.project(), save, {.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = edition,
                .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
                .scheduleFluids = true, .clockMillis = 1700000000000LL, .plantSeed = imported.world.seed});
            if (arguments[5] == "1") {
                QFile region(QDir(save).filePath("region/r.0.0.mca"));
                require(region.open(QIODevice::ReadWrite), "The export wrote its region");
                auto header = region.read(4096);
                std::vector<std::pair<int, int>> holes{{0, 0}, {3, 5}, {7, 7}, {8, 0}, {15, 9}, {9, 12}};
                for (int x = 16; x < 24; ++x) { for (int z = 16; z < 24; ++z) { holes.emplace_back(x, z); } }
                for (const auto &[x, z] : holes) { std::fill_n(header.data() + 4 * (x + z * 32), 4, '\0'); }
                region.seek(0);
                region.write(header);
            }
            QStringList forwarded{arguments[0], "--import-map", save, arguments[4], directory.filePath("imported.world"), arguments[6]};
            arguments = forwarded;
        }
        if ((arguments.size() == 5 || arguments.size() == 6) && arguments[1] == "--import-map") {
            // --import-map <save> <NONE|MAN_MADE|MAN_MADE_ABOVE_GROUND|ALL> <project.world> [SHA-256 of the tile data]
            using ReadOnly = MinecraftImportOptions::ReadOnly;
            const auto modeName = arguments[3].section('+', 0, 0);
            const auto mode = modeName == "NONE" ? ReadOnly::None : modeName == "MAN_MADE" ? ReadOnly::ManMade
                            : modeName == "ALL" ? ReadOnly::All : ReadOnly::ManMadeAboveGround;
            // A mode suffix +dims also imports the Nether and End, like the Java import dialog's checkboxes.
            const bool dims = arguments[3].endsWith("+dims");
            const auto imported = importMinecraftMap(arguments[2], {.readOnly = mode, .nether = dims, .end = dims});
            for (const auto &warning : imported.warnings) { std::cout << "warning: " << warning.toStdString() << '\n'; }
            writeJavaProject(imported.project, arguments[4], 1700000000000LL);
            if (!imported.project.dimensions.value(Overworld).customBiomes.isEmpty()) {
                // Custom biomes survive a native workspace with their names and painted columns.
                const auto workspace = arguments[4] + ".wpnative";
                writeWorkspace(imported.project, workspace);
                const auto reloaded = readWorkspace(workspace).dimensions.value(Overworld);
                const auto &original = imported.project.dimensions.value(Overworld);
                require(reloaded.customBiomes == original.customBiomes, "The workspace keeps the custom biome names");
                for (qsizetype i = 0; i < original.cells.size(); ++i) {
                    require(reloaded.cells[i].biome == original.cells[i].biome &&
                            reloaded.cells[i].biomeExplicit == original.cells[i].biomeExplicit, "The workspace keeps custom biome columns");
                }
            }
            QCryptographicHash hash(QCryptographicHash::Sha256);
            for (const auto key : {Overworld, Nether, End}) {
            if (key != Overworld && !dims) { continue; }
            require(imported.project.dimensions.contains(key), "The import has every requested dimension");
            const auto &world = imported.project.dimensions.value(key);
            if (key != Overworld) { hash.addData(QByteArrayView(reinterpret_cast<const char *>(&world.heightMapBase), sizeof world.heightMapBase)); }
            // Custom biomes (Dimension.customBiomes) join the digest only when the import created some.
            for (const auto &entry : world.customBiomes) {
                hash.addData(QByteArray::number(entry.id) + '=' + entry.name.toUtf8() + ';');
            }
            for (const auto &cell : world.cells) {
                hash.addData(QByteArrayView(reinterpret_cast<const char *>(&cell.height), sizeof cell.height));
                const std::array<qint32, 8> fields{cell.water, int(cell.terrain), int(cell.biome), cell.layers, cell.present,
                                                    cell.biomeExplicit, cell.readOnly, cell.storedAbsent};
                hash.addData(QByteArrayView(reinterpret_cast<const char *>(fields.data()), sizeof fields));
            }
            }
            const auto digest = hash.result().toHex();
            std::cout << digest.constData() << '\n';
            if (arguments.size() == 6) { require(digest == arguments[5].toLatin1(), "The imported tiles differ from the checked import"); }
            return 0;
        }
        if (arguments.size() == 5 && arguments[1] == "--populate-round-trips") {
            // The Populate layer and the dimension's populate flag survive workspaces and new Java projects, and an export
            // imports back with the same unpopulated chunks (JavaMapImporter); Java's importer agrees column by column.
            using namespace wp;
            QDir().mkpath(arguments[4]);
            for (const auto &[fixture, edition, name] : {std::tuple{arguments[2], ExportSettings::Edition::Java112, QStringLiteral("112")},
                                                          std::tuple{arguments[3], ExportSettings::Edition::McRegion, QStringLiteral("region")}}) {
                const auto imported = readLegacyWorld(fixture);
                const auto &world = imported.world;
                const int painted = int(std::count_if(world.cells.cbegin(), world.cells.cend(), [](const Cell &cell) { return cell.populate; }));
                require(painted > 0 || world.populate, "The fixture uses the Populate layer");
                const auto workspace = QDir(arguments[4]).filePath(name + ".wpnative");
                writeWorkspace(imported.project(), workspace);
                const auto reread = readWorkspace(workspace).dimensions.constFind(Overworld).value();
                require(reread.cells == world.cells && reread.populate == world.populate, "The workspace keeps the Populate layer");
                const auto created = QDir(arguments[4]).filePath(name + "-new.world");
                writeJavaProject(imported.project(), created, 1700000000000LL);
                const auto java = readLegacyWorld(created).world;
                require(java.populate == world.populate, "A new Java project keeps the populate flag");
                for (qsizetype i = 0; i < java.cells.size(); ++i) {
                    require(java.cells[i].populate == world.cells[i].populate, "A new Java project keeps the Populate layer");
                }
                const auto save = QDir(arguments[4]).filePath(name + "-save");
                QDir(save).removeRecursively();
                exportAnvil(imported.project(), save, {.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = edition,
                    .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
                    .scheduleFluids = true, .clockMillis = 1700000000000LL});
                // The Populate brush marks whole chunks with undo, and edited Java copies keep the brush and the dimension flag.
                Document document;
                document.replace(imported.project());
                const QPoint target{70, 70};
                const bool before = document.world().at(target).populate;
                document.applyBrush({.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100, .layer = Layer::Populate}, target, before);
                for (int z = 64; z < 80; ++z) {
                    for (int x = 64; x < 80; ++x) {
                        require(document.world().at({x, z}).populate == !before, "The Populate brush marks the whole chunk");
                    }
                }
                require(document.world().at({63, 70}).populate == world.at({63, 70}).populate, "The Populate brush stays in its chunk");
                document.history().undo();
                require(document.world().cells == world.cells, "Undo restores the Populate layer");
                document.history().redo();
                document.setDimensionPopulate(!world.populate);
                const auto edited = QDir(arguments[4]).filePath(name + "-edited.world");
                writeLegacyCopy(imported.sourceBytes, document.project(), edited);
                const auto copy = readLegacyWorld(edited).world;
                require(copy.populate == !world.populate, "An edited Java copy keeps the changed populate flag");
                for (qsizetype i = 0; i < copy.cells.size(); ++i) {
                    require(copy.cells[i].populate == document.world().cells[i].populate, "An edited Java copy keeps the Populate brush");
                }
                document.history().undo();
                require(document.world().populate == world.populate, "Undo restores the populate flag");
                const auto back = importMinecraftMap(save, {.readOnly = MinecraftImportOptions::ReadOnly::None, .nether = false, .end = false});
                const auto &again = back.project.dimensions.value(Overworld);
                for (int z = 0; z < 128; z += 16) {
                    for (int x = 0; x < 128; x += 16) {
                        const bool expected = world.populate || world.at({x, z}).populate;
                        require(again.at({x, z}).populate == expected, "The import marks exactly the unpopulated chunks");
                    }
                }
            }
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--biome-saves") {
            // Every WorldPainter biome survives native workspaces (format 31) and edited Java copies, and paints like any other.
            using namespace wp;
            const auto imported = readLegacyWorld(arguments[2]);
            QDir().mkpath(arguments[3]);
            QSet<int> seen;
            for (const auto &cell : imported.world.cells) { if (cell.biomeExplicit) { seen.insert(int(cell.biome)); } }
            require(seen.size() >= 75, "The fixture paints most WorldPainter biomes");
            Document document;
            document.replace(imported.project());
            Brush brush{.tool = Tool::Biome, .shape = BrushShape::Square, .radius = 2, .strength = 100, .biome = Biome(Biome::Count) };
            brush.biome = Biome(int(Biome::Count) - 1);
            document.applyBrush(brush, {40, 40});
            require(document.world().at({40, 40}).biome == brush.biome && document.world().at({40, 40}).biomeExplicit, "The brush paints a new biome");
            const auto workspace = QDir(arguments[3]).filePath("biomes.wpnative");
            writeWorkspace(document.project(), workspace);
            const auto reread = readWorkspace(workspace).dimensions.constFind(Overworld).value();
            require(reread.cells == document.world().cells, "The native workspace keeps every biome");
            const auto copy = QDir(arguments[3]).filePath("biomes-copy.world");
            writeLegacyCopy(imported.sourceBytes, document.project(), copy);
            const auto copied = readLegacyWorld(copy).world;
            for (qsizetype i = 0; i < copied.cells.size(); ++i) {
                require(copied.cells[i].biome == document.world().cells[i].biome &&
                        copied.cells[i].biomeExplicit == document.world().cells[i].biomeExplicit, "The Java copy keeps every biome");
            }
            return 0;
        }
        if ((arguments.size() == 7 || arguments.size() == 8) && arguments[1] == "--limits-level") {
            // --limits-level <project.world> <output> <Java level.dat, uncompressed> <Java overworld.json> <Java pack.mcmeta> [117|region]:
            // an export at explicit build limits writes Java's level.dat and WorldPainter datapack (1.21.11 unless given). For
            // McRegion the last two files are Java's maxheight.txt and Height.txt, compared without their date line.
            const auto imported = readLegacyWorld(arguments[2]);
            const auto code = arguments.value(7, "12111");
            const auto edition = code == "region" ? ExportSettings::Edition::McRegion : code == "117" ? ExportSettings::Edition::Java117
                                                                                                  : ExportSettings::Edition::Java12111;
            const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = edition,
                .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
                .includeLighting = false, .scheduleFluids = true, .clockMillis = 1700000000000LL, .plantSeed = imported.world.seed};
            QDir(arguments[3]).removeRecursively();
            exportAnvil(imported.project(), arguments[3], options);
            const auto read = [](const QString &path) { QFile file(path); require(file.open(QIODevice::ReadOnly), "Could not read a level or datapack file"); return file.readAll(); };
            require(nbt::unzip(read(QDir(arguments[3]).filePath("level.dat")), 1 << 20) == read(arguments[4]), "level.dat differs from Java's");
            if (edition == ExportSettings::Edition::McRegion) {
                const auto undated = [](QByteArray text) {
                    auto lines = text.split('\n');
                    if (lines.size() > 1) { lines.removeAt(1); }
                    return lines.join('\n');
                };
                require(undated(read(QDir(arguments[3]).filePath("maxheight.txt"))) == undated(read(arguments[5])) &&
                        undated(read(QDir(arguments[3]).filePath("Height.txt"))) == undated(read(arguments[6])),
                        "The DynamicHeight and HeightMod files differ from Java's");
                return 0;
            }
            QTemporaryDir unpacked;
            require(QProcess::execute("unzip", {"-q", QDir(arguments[3]).filePath("datapacks/worldpainter.zip"), "-d", unpacked.path()}) == 0,
                    "The WorldPainter datapack is a valid zip archive");
            require(read(QDir(unpacked.path()).filePath("data/minecraft/dimension_type/overworld.json")) == read(arguments[5]) &&
                    read(QDir(unpacked.path()).filePath("pack.mcmeta")) == read(arguments[6]), "The datapack differs from Java's");
            return 0;
        }
        if ((arguments.size() == 5 || arguments.size() == 6) && arguments[1] == "--export-region") {
            // --export-region <project.world> <12111|117|115|112> <output> [Java region or SHA-256 digest]
            // An edition ending in L also calculates light, like a Java export that keeps the lighting step, and one ending
            // in V keeps the leaves step (leaf distances and the removal of floating leaves).
            const auto imported = readLegacyWorld(arguments[2]);
            auto code = arguments[3];
            const bool leaves = code.endsWith('V');
            if (leaves) { code.chop(1); }
            const bool lit = code.endsWith('L');
            if (lit) { code.chop(1); }
            const auto edition = code == "region" ? ExportSettings::Edition::McRegion : code == "112" ? ExportSettings::Edition::Java112 : code == "115" ? ExportSettings::Edition::Java115
                               : code == "117" ? ExportSettings::Edition::Java117 : ExportSettings::Edition::Java12111;
            const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = edition,
                .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
                .includeLighting = lit, .calculateLeafDistances = leaves, .scheduleFluids = true, .clockMillis = 1700000000000LL,
                .plantSeed = imported.world.seed};
            QDir(arguments[4]).removeRecursively();
            exportAnvil(imported.project(), arguments[4], options);
            QFile region(QDir(arguments[4]).filePath(code == "region" ? "region/r.0.0.mcr" : "region/r.0.0.mca"));
            require(region.open(QIODevice::ReadOnly), "The export wrote its region");
            const auto bytes = region.readAll();
            const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
            if (arguments.size() == 6) {
                QFile expected(arguments[5]);
                if (expected.exists()) {
                    require(expected.open(QIODevice::ReadOnly) && expected.readAll() == bytes, "The region differs from the Java reference");
                } else {
                    require(digest == arguments[5].toLatin1(), "The region digest differs from the Java reference");
                }
            }
            std::cout << digest.constData() << '\n';
            return 0;
        }
        if ((arguments.size() == 5 || arguments.size() == 6) && (arguments[1] == "--tunnels-export" || arguments[1] == "--tunnels-objects-export" ||
                                                                  arguments[1] == "--tunnels-floating-export")) {
            const bool floating = arguments[1] == "--tunnels-floating-export";
            const bool objectsOnly = arguments[1] == "--tunnels-objects-export";
            // --tunnels-export <project.world> <12111|112> <output> [Java region or SHA-256 digest]
            const auto imported = readLegacyWorld(arguments[2]);
            require(floating || imported.world.tunnelLayers.size() == 3, "The tunnel fixture has its Custom Cave/Tunnel layers");
            if (floating && imported.world.tunnelLayers.isEmpty()) {
                const auto project = imported.project();
                const auto roof = project.dimensions.constFind(DimensionKey{.inverted = true});
                require(roof != project.dimensions.cend() && ((roof->plantLayers.contains("Reference ceiling fungi") &&
                        roof->objectLayers.contains("Reference ceiling grove")) || roof->tunnelLayers.contains("Reference ceiling tunnel") ||
                        (roof->tunnelLayers.contains("Reference ceiling floored") &&
                         project.dimensions.contains(DimensionKey{.role = DimensionKey::Role::CaveFloor, .inverted = true, .layer = 0}) &&
                         project.dimensions.contains(DimensionKey{.role = DimensionKey::Role::FloatingFloor, .inverted = true, .layer = 1}))),
                        "The ceiling's layers import from Java");
            } else if (floating && imported.world.tunnelLayers.contains("Reference tunnel floored")) {
                const auto &layer = imported.world.tunnelLayers.value("Reference tunnel floored");
                require(layer.floorMode == TunnelLayer::Mode::CustomDimension && layer.floorDimensionId == 0 &&
                        imported.project().dimensions.contains(DimensionKey{.role = DimensionKey::Role::CaveFloor, .layer = 0}),
                        "The cave floor dimension imports from Java");
            } else if (floating) {
                const auto &layers = imported.world.tunnelLayers;
                require(layers.size() == 2 && layers.value("Reference floating islands").floating &&
                        layers.value("Reference floating islands").floorDimensionId == 0, "The Floating Dimension layers import from Java");
                const auto project = imported.project();
                require(project.dimensions.contains(DimensionKey{.role = DimensionKey::Role::FloatingFloor, .layer = 0}) &&
                        project.dimensions.contains(DimensionKey{.role = DimensionKey::Role::FloatingFloor, .layer = 1}),
                        "The floating dimensions import from Java");
            } else if (objectsOnly) {
                const auto &floor = imported.world.tunnelLayers.value("Reference tunnel cave").floorLayers;
                require(floor.size() == 2 && floor[1].objects && floor[1].objects->objects.size() == 2,
                        "The cave floor carries its Custom Objects layer");
                QTemporaryDir directory;
                require(directory.isValid(), "Could not create a tunnel test directory");
                Document document;
                document.replace(imported.project());
                const auto workspace = directory.filePath("objects.wpnative");
                writeWorkspace(document.project(), workspace);
                require(readWorkspace(workspace).dimensions.constFind(Overworld)->tunnelLayers == imported.world.tunnelLayers,
                        "Native projects keep Custom Objects cave floor layers");
            } else if (arguments[3] == "12111") {
                QTemporaryDir directory;
                require(directory.isValid(), "Could not create a tunnel test directory");
                const QString cave = "Reference tunnel cave";
                const auto &layers = imported.world.tunnelLayers;
                const auto &settings = layers.value(cave);
                require(settings.floorMode == TunnelLayer::Mode::FixedHeight && settings.floorLevel == 20 &&
                        settings.roofMode == TunnelLayer::Mode::FixedHeightAboveFloor && settings.roofLevel == 10 &&
                        settings.floodLevel == 18 && settings.tunnelBiome == 175 && settings.wallMaterial && settings.floorNoise,
                        "The Custom Cave/Tunnel settings import from Java");
                require(layers.value("Reference tunnel lava").fill == TunnelLayer::Fill::Light &&
                        layers.value("Reference tunnel inverted").fill == TunnelLayer::Fill::MixedMaterial, "The fill modes import from Java");
                Document document;
                document.replace(imported.project());
                const QPoint spot(100, 5);
                require(!document.world().hasBitLayer(cave, spot), "The test column starts without the cave");
                document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100, .groundCover = cave}, spot);
                require(document.world().hasBitLayer(cave, spot), "The layer brush paints a Custom Cave/Tunnel layer");
                const auto painted = document.world().tunnelLayers;
                document.history().undo();
                require(document.world().tunnelLayers == imported.world.tunnelLayers, "Undo restores the cave paint");
                document.history().redo();
                require(document.world().tunnelLayers == painted, "Redo repaints the cave");
                const auto workspace = directory.filePath("tunnels.wpnative");
                writeWorkspace(document.project(), workspace);
                require(readWorkspace(workspace).dimensions.constFind(Overworld)->tunnelLayers == painted, "Native projects keep Custom Cave/Tunnel layers");
                const auto unchanged = directory.filePath("unchanged.world");
                writeLegacyCopy(imported.sourceBytes, imported.project(), unchanged);
                QFile copy(unchanged);
                require(copy.open(QIODevice::ReadOnly) && copy.readAll() == imported.sourceBytes, "An unedited Java copy keeps its bytes");
                const auto saved = directory.filePath("painted.world");
                writeLegacyCopy(imported.sourceBytes, document.project(), saved);
                require(readLegacyWorld(saved).world.tunnelLayers == painted, "Java copies keep the cave paint");
                auto edited = document.project();
                edited.dimensions[Overworld].tunnelLayers[cave].floorLevel = 21;
                bool refused = false;
                try { writeLegacyCopy(imported.sourceBytes, edited, directory.filePath("edited.world")); } catch (const std::runtime_error &) { refused = true; }
                require(refused, "Java copies refuse a changed Custom Cave/Tunnel definition");
                document.setTunnelLayer(cave, edited.dimensions[Overworld].tunnelLayers[cave]);
                require(document.world().tunnelLayers.value(cave).floorLevel == 21 && document.world().tunnelLayers.value(cave).java.isEmpty() &&
                        document.world().hasBitLayer(cave, spot), "Editing a cave keeps its paint and drops the Java form");
                document.history().undo();
                require(document.world().tunnelLayers == painted, "Undo restores the cave definition");
                const auto preset = directory.filePath("cave.layer");
                writeJavaTunnelLayerPreset(cave, settings, preset);
                auto [presetId, presetLayer] = readJavaLayerPreset(preset);
                auto *read = std::get_if<TunnelLayer>(&presetLayer);
                auto expected = settings;
                expected.painted.clear();
                require(presetId == cave && read && *read == expected, "A cave preset reads back unchanged");
                if (arguments.size() == 6) {
                    QFile java(QFileInfo(arguments[2]).dir().filePath("tunnel-cave.layer")), written(preset);
                    require(java.open(QIODevice::ReadOnly) && written.open(QIODevice::ReadOnly) && java.readAll() == written.readAll(),
                            "The cave preset differs from Java's");
                }
                {
                    auto authored = settings;
                    authored.java.clear();
                    const auto native = directory.filePath("cave-native.layer");
                    writeJavaTunnelLayerPreset(cave, authored, native);
                    auto [nativeId, nativeLayer] = readJavaLayerPreset(native);
                    auto *nativeRead = std::get_if<TunnelLayer>(&nativeLayer);
                    require(nativeId == cave && nativeRead, "A natively written cave preset reads back");
                    nativeRead->java.clear();
                    nativeRead->painted.clear();
                    authored.painted.clear();
                    require(*nativeRead == authored, "A natively written cave preset keeps every setting");
                    if (arguments.size() == 6) {
                        QFile java(QFileInfo(arguments[2]).dir().filePath("tunnel-cave.layer")), written(native);
                        require(java.open(QIODevice::ReadOnly) && written.open(QIODevice::ReadOnly) && java.readAll() == written.readAll(),
                                "A natively written cave preset differs from Java's");
                    }
                }
                {
                    // A new Java project written natively keeps the layers and their paint.
                    auto project = imported.project();
                    for (auto &layer : project.dimensions[Overworld].tunnelLayers) { layer.java.clear(); }
                    project.legacySource.clear();
                    const auto authored = qEnvironmentVariableIsSet("WP_TUNNEL_WORLD") ? qEnvironmentVariable("WP_TUNNEL_WORLD")
                                                                                       : directory.filePath("authored.world");
                    writeJavaProject(project, authored, 1700000000000LL);
                    auto reread = readLegacyWorld(authored).world.tunnelLayers;
                    for (auto &layer : reread) { layer.java.clear(); }
                    require(reread == project.dimensions[Overworld].tunnelLayers, "A new Java project keeps its Custom Cave/Tunnel layers");
                }
                Document fresh;
                fresh.replace(imported.project());
                fresh.setTunnelLayer(cave, std::nullopt);
                fresh.importLayerPresets({{presetId, presetLayer}});
                require(fresh.world().tunnelLayers.value(cave).java == settings.java, "Importing a cave preset restores the layer");
            }
            const auto edition = arguments[3] == "112" ? ExportSettings::Edition::Java112 : ExportSettings::Edition::Java12111;
            const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = edition,
                .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
                .includeCaverns = true, .scheduleFluids = true, .clockMillis = 1700000000000LL, .plantSeed = imported.world.seed};
            QDir(arguments[4]).removeRecursively();
            exportAnvil(imported.project(), arguments[4], options);
            QFile region(QDir(arguments[4]).filePath("region/r.0.0.mca"));
            require(region.open(QIODevice::ReadOnly), "The tunnel export wrote its region");
            const auto bytes = region.readAll();
            const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
            if (arguments.size() == 6) {
                QFile expected(arguments[5]);
                if (expected.exists()) {
                    require(expected.open(QIODevice::ReadOnly) && expected.readAll() == bytes, "The tunnel region differs from the Java reference");
                } else {
                    require(digest == arguments[5].toLatin1(), "The tunnel region digest differs from the Java reference");
                }
            }
            std::cout << digest.constData() << '\n';
            return 0;
        }
        if ((arguments.size() == 5 || arguments.size() == 6) && arguments[1] == "--plants-export") {
            // --plants-export <project.world> <12111|112> <output> [Java region or SHA-256 digest]
            const auto imported = readLegacyWorld(arguments[2]);
            require(imported.world.plantLayers.size() >= 4, "The Plants fixture has its Plants layers");
            if (imported.world.plantLayers.size() == 4) {
                QTemporaryDir directory;
                require(directory.isValid(), "Could not create a Plants test directory");
                const QString meadow = "Reference plants meadow";
                const auto &layers = imported.world.plantLayers;
                require(layers.value(meadow).plants.value(0) == PlantSetting{40, 1, 1} && !layers.value("Reference plants anywhere").onlyOnValidBlocks &&
                        layers.value("Reference plants shore").exportIndex == 1, "The Plants settings import from Java");
                Document document;
                document.replace(imported.project());
                const QPoint spot(100, 20);
                require(!document.world().hasBitLayer(meadow, spot), "The test column starts without plants");
                document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100, .groundCover = meadow}, spot);
                require(document.world().hasBitLayer(meadow, spot), "The layer brush paints a Plants layer");
                const auto painted = document.world().plantLayers;
                document.history().undo();
                require(document.world().plantLayers == imported.world.plantLayers, "Undo restores the Plants paint");
                document.history().redo();
                require(document.world().plantLayers == painted, "Redo repaints the Plants layer");
                const auto workspace = directory.filePath("plants.wpnative");
                writeWorkspace(document.project(), workspace);
                require(readWorkspace(workspace).dimensions.constFind(Overworld)->plantLayers == painted, "Native projects keep Plants layers");
                const auto unchanged = directory.filePath("unchanged.world");
                writeLegacyCopy(imported.sourceBytes, imported.project(), unchanged);
                QFile copy(unchanged);
                require(copy.open(QIODevice::ReadOnly) && copy.readAll() == imported.sourceBytes, "An unedited Java copy keeps its bytes");
                auto edited = document.project();
                edited.dimensions[Overworld].plantLayers[meadow].plants[2] = PlantSetting{7, 1, 1};
                const auto saved = directory.filePath("edited.world");
                writeLegacyCopy(imported.sourceBytes, edited, saved);
                require(readLegacyWorld(saved).world.plantLayers == edited.dimensions[Overworld].plantLayers, "Java copies keep edited Plants layers");
            }
            const auto edition = arguments[3] == "112" ? ExportSettings::Edition::Java112 : ExportSettings::Edition::Java12111;
            const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = edition,
                .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
                .scheduleFluids = true, .clockMillis = 1700000000000LL, .plantSeed = imported.world.seed};
            QDir(arguments[4]).removeRecursively();
            exportAnvil(imported.project(), arguments[4], options);
            QFile region(QDir(arguments[4]).filePath("region/r.0.0.mca"));
            require(region.open(QIODevice::ReadOnly), "The Plants export wrote its region");
            const auto bytes = region.readAll();
            const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
            if (arguments.size() == 6) {
                QFile expected(arguments[5]);
                if (expected.exists()) {
                    require(expected.open(QIODevice::ReadOnly) && expected.readAll() == bytes, "The Plants region differs from the Java reference");
                } else {
                    require(digest == arguments[5].toLatin1(), "The Plants region digest differs from the Java reference");
                }
            }
            std::cout << digest.constData() << '\n';
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--custom-annotations") {
            // --custom-annotations <java fixture> <folder>: CustomAnnotationLayer import, painting, saving and export.
            using namespace wp;
            const QDir folder(arguments[3]);
            require(folder.mkpath("."), "Could not create the custom annotations folder");
            const auto imported = readLegacyWorld(arguments[2]);
            const QString id = "Reference notes";
            const auto &notes = imported.world.plantLayers.value(id);
            require(notes.annotation && !notes.exportLayer && notes.name == "Survey notes" && notes.description == "Where to build" &&
                    notes.color == 0xff33aa77 && notes.painted.count(true) == 150, "The CustomAnnotationLayer imports from Java");
            const auto unchanged = folder.filePath("unchanged.world");
            writeLegacyCopy(imported.sourceBytes, imported.project(), unchanged);
            QFile copy(unchanged);
            require(copy.open(QIODevice::ReadOnly) && copy.readAll() == imported.sourceBytes, "An unedited Java copy keeps its bytes");
            Document document;
            document.replace(imported.project());
            document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 2, .strength = 100, .groundCover = id}, {100, 100});
            require(document.world().hasBitLayer(id, {100, 100}), "The layer brush paints a custom annotation layer");
            auto renamed = document.world().plantLayers.value(id);
            renamed.name = "Building plots";
            renamed.color = 0xffcc4411;
            document.setPlantLayer(id, renamed);
            document.setPlantLayer("Native notes", PlantLayer{.name = "Native notes", .color = 0xff2255ee, .exportLayer = false, .annotation = true});
            document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100, .groundCover = "Native notes"}, {5, 5});
            const auto edited = document.world();
            const auto workspace = folder.filePath("notes.wpnative");
            writeWorkspace(document.project(), workspace);
            require(readWorkspace(workspace).dimensions.value(Overworld).plantLayers == edited.plantLayers, "Native projects keep custom annotation layers");
            const auto changedCopy = folder.filePath("edited.world");
            writeLegacyCopy(imported.sourceBytes, document.project(), changedCopy);
            require(readLegacyWorld(changedCopy).world.plantLayers == edited.plantLayers, "Java copies keep edited custom annotation layers");
            const auto created = folder.filePath("created.world");
            writeJavaProject(document.project(), created, 1700000000000LL);
            require(readLegacyWorld(created).world.plantLayers == edited.plantLayers, "New Java projects keep custom annotation layers");
            // Custom annotations never export: the region is the same without them.
            const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = ExportSettings::Edition::Java12111,
                .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project, .clockMillis = 1700000000000LL};
            auto without = document.project();
            without.dimensions[Overworld].plantLayers.clear();
            QDir(folder.filePath("with")).removeRecursively();
            QDir(folder.filePath("without")).removeRecursively();
            exportAnvil(document.project(), folder.filePath("with"), options);
            exportAnvil(without, folder.filePath("without"), options);
            QFile with(folder.filePath("with/region/r.0.0.mca")), plain(folder.filePath("without/region/r.0.0.mca"));
            require(with.open(QIODevice::ReadOnly) && plain.open(QIODevice::ReadOnly) && with.readAll() == plain.readAll(),
                    "Custom annotation layers do not change the export");
            return 0;
        }
        if (arguments.size() >= 9 && arguments.size() <= 11 && arguments[1] == "--change-limits") {
            // --change-limits <project.world> <out.world> <min> <max> <percent> <shift> <adjust 0|1> [platform id or -]
            // [Java-resized project]: Change height to new build limits, compare with Java's resizeWorld, then save a new
            // Java project.
            using namespace wp;
            const auto imported = readLegacyWorld(arguments[2]);
            Document document;
            document.replace(imported.project());
            const auto before = document.world();
            const std::pair limits(arguments[4].toInt(), arguments[5].toInt());
            const auto platform = arguments.value(9) == u"-" ? QString() : arguments.value(9);
            document.changeHeight(arguments[6].toInt(), arguments[7].toInt(), arguments[8] == "1", limits, platform);
            const auto after = document.world();
            if (arguments.size() == 11) {
                const auto expected = readLegacyWorld(arguments[10]);
                require(expected.world.bounds == after.bounds && expected.world.heightMapBase == after.heightMapBase &&
                        expected.world.maxHeight == after.maxHeight, "The build limits match Java's resizeWorld");
                for (qsizetype i = 0; i < after.cells.size(); ++i) {
                    const auto &a = after.cells[i], &b = expected.world.cells[i];
                    require(a.present == b.present && (!a.present || (a.rawHeight() == b.rawHeight() && a.water == b.water && a.terrain == b.terrain)),
                            "Every column matches Java's resizeWorld");
                }
                require(expected.options.platform == document.options().platform, "The platform matches Java's changePlatform");
                if (expected.world.surfaceSettings && after.surfaceSettings) {
                    const auto &a = after.surfaceSettings->deposits, &b = expected.world.surfaceSettings->deposits;
                    require(a.size() == b.size(), "The resource settings match Java's");
                    for (qsizetype i = 0; i < a.size(); ++i) {
                        if (a[i].material != b[i].material || a[i].maxY != b[i].maxY || a[i].minY != b[i].minY || a[i].chance != b[i].chance) {
                            std::cerr << a[i].material.toStdString() << ' ' << a[i].minY << ' ' << a[i].maxY << ' ' << a[i].chance << " / "
                                      << b[i].material.toStdString() << ' ' << b[i].minY << ' ' << b[i].maxY << ' ' << b[i].chance << '\n';
                            throw std::runtime_error("Resource levels and chances match Java's setMinMaxHeight and setPlatform");
                        }
                    }
                }
            }
            require(after.heightMapBase == limits.first && (after.maxHeight == 0 || (lowestY(after) == limits.first && highestY(after) == limits.second - 1)),
                    "Change height sets the build limits");
            document.history().undo();
            require(document.world().cells == before.cells && document.world().maxHeight == before.maxHeight, "Undo restores the build limits");
            document.history().redo();
            require(document.world().cells == after.cells && document.world().maxHeight == after.maxHeight, "Redo applies them again");
            if (highestY(after) > MaxY) {
                // Brushes reach the new build height.
                Document painter;
                painter.replace(document.project());
                const Brush brush{.tool = Tool::Raise, .shape = BrushShape::Square, .radius = 2, .strength = 100};
                for (int i = 0; i < 2000 && painter.world().at({20, 20}).height <= MaxY; ++i) { painter.applyBrush(brush, {20, 20}); }
                require(painter.world().at({20, 20}).height > MaxY, "The Raise brush reaches above the standard build height");
            }
            bool refused = false;
            try { writeLegacyCopy(imported.sourceBytes, document.project(), arguments[3]); } catch (const std::runtime_error &) { refused = true; }
            require(refused, "An edited Java copy refuses changed build limits");
            auto project = document.project();
            project.legacySource.clear();
            writeJavaProject(project, arguments[3], 1700000000000LL);
            QTemporaryDir directory;
            const auto workspace = directory.filePath("limits.wpnative");
            writeWorkspace(project, workspace);
            const auto reread = readWorkspace(workspace);
            require(reread.dimensions.value(Overworld).maxHeight == after.maxHeight && reread.dimensions.value(Overworld).cells == after.cells &&
                    reread.options.platform == project.options.platform, "A native workspace keeps the build limits and the platform");
            const auto java = readLegacyWorld(arguments[3]);
            require(java.world.heightMapBase == after.heightMapBase && java.world.maxHeight == after.maxHeight,
                    "A new Java project keeps the build limits");
            return 0;
        }
        if (arguments.size() == 6 && arguments[1] == "--change-height") {
            // --change-height <project.world> <out.world> <percent> <translate>
            using namespace wp;
            const auto imported = readLegacyWorld(arguments[2]);
            Document document;
            document.replace(imported.project());
            const auto before = document.world();
            document.changeHeight(arguments[4].toInt(), arguments[5].toInt());
            const auto after = document.world();
            document.history().undo();
            require(document.world().cells == before.cells, "Undo restores the heights");
            document.history().redo();
            require(document.world().cells == after.cells, "Redo changes the heights again");
            writeLegacyCopy(imported.sourceBytes, document.project(), arguments[3]);
            {
                // Every dimension changes together, resource maximum levels move along, and one undo restores both.
                auto project = imported.project();
                auto nether = project.dimensions.value(Overworld);
                nether.surfaceSettings = defaultSurfaceSettings(nether.seed);
                const int top = nether.heightMapBase < 0 ? MaxY : 255;
                nether.surfaceSettings->deposits = {{.material = "minecraft:iron_ore", .minY = 0, .maxY = 100, .chance = 10},
                                                    {.material = "minecraft:coal_ore", .minY = 0, .maxY = top, .chance = 10}};
                project.dimensions.insert(Nether, nether);
                Document multi;
                multi.replace(project);
                multi.changeHeight(50, 10, true);
                const auto changed = multi.project().dimensions.value(Nether);
                require(changed.cells != nether.cells, "Change height changes the other dimensions");
                require(changed.surfaceSettings->deposits[0].maxY == 60 && changed.surfaceSettings->deposits[1].maxY == top,
                        "Change height moves resource maximum levels below the build limit");
                multi.history().undo();
                require(multi.project().dimensions.value(Nether).cells == nether.cells &&
                        multi.project().dimensions.value(Nether).surfaceSettings == nether.surfaceSettings, "One undo restores every dimension");
            }
            return 0;
        }
        if (arguments.size() == 5 && arguments[1] == "--scale") {
            // --scale <project.world> <out.world> <percent>: scale the surface, then save a Java copy.
            using namespace wp;
            const auto imported = readLegacyWorld(arguments[2]);
            Document document;
            document.replace(imported.project());
            const auto before = document.world();
            if (qEnvironmentVariableIsSet("WP_DEBUG_FACTORY")) {
                const auto f = document.factoryWorld(QRect(0, 128, 128, 128));
                std::cout << "factory " << f.at({0, 130}).height << ' ' << f.at({50, 200}).height << ' ' << int(f.at({0, 130}).terrain) << '\n';
            }
            document.scaleWorld(arguments[4].toInt());
            const auto after = document.world();
            document.history().undo();
            require(document.world().cells == before.cells && document.world().bounds == before.bounds, "Undo restores the unscaled dimension");
            document.history().redo();
            require(document.world().cells == after.cells, "Redo scales the dimension again");
            writeLegacyCopy(imported.sourceBytes, document.project(), arguments[3]);
            std::cout << "spawn " << after.spawn.x() << ',' << after.spawn.y() << '\n';
            return 0;
        }
        if (arguments.size() == 7 && arguments[1] == "--transform") {
            // --transform <project.world> <out.world> <degrees> <dx> <dy>: rotate and shift, then save a Java copy.
            using namespace wp;
            const auto imported = readLegacyWorld(arguments[2]);
            Document document;
            document.replace(imported.project());
            const auto before = document.world();
            document.transformWorld(arguments[4].toInt(), QPoint(arguments[5].toInt(), arguments[6].toInt()));
            const auto after = document.world();
            document.history().undo();
            require(document.world().cells == before.cells && document.world().bounds == before.bounds, "Undo restores the untransformed dimension");
            document.history().redo();
            require(document.world().cells == after.cells, "Redo transforms the dimension again");
            writeLegacyCopy(imported.sourceBytes, document.project(), arguments[3]);
            std::cout << "spawn " << after.spawn.x() << ',' << after.spawn.y() << '\n';
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--tree-settings") {
            // --tree-settings <folder>: tree layer paint and settings through native, new Java and edited Java projects.
            using namespace wp;
            const QDir folder(arguments[2]);
            require(folder.mkpath("."), "Could not create the tree settings folder");
            Document document;
            document.replace(flatJavaProject());
            document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 2, .strength = 60, .layer = Layer::Pine}, {30, 30});
            document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .strength = 100, .layer = Layer::Jungle}, {90, 90});
            require(document.world().at({30, 30}).forest[1] > 0 && document.world().at({90, 90}).forest[3] == 15, "The layer brush paints tree layers");
            auto pine = defaultTreeLayerSettings(Layer::Pine);
            pine.treeChance = 400;
            pine.mushroomIncidence = 6;
            document.setTreeLayerSettings(Layer::Pine, pine);
            auto swamp = defaultTreeLayerSettings(Layer::Swamp);
            swamp.minimumLevel = 3;
            swamp.maxWaterDepth = 2;
            document.setTreeLayerSettings(Layer::Swamp, swamp);
            const auto edited = document.world();
            document.history().undo();
            require(!document.world().treeSettings[2], "Undo removes tree settings");
            document.history().redo();
            require(document.world().treeSettings == edited.treeSettings, "Redo restores tree settings");
            const auto workspace = folder.filePath("trees.wpnative");
            writeWorkspace(document.project(), workspace);
            const auto native = readWorkspace(workspace).dimensions.value(Overworld);
            require(native.treeSettings == edited.treeSettings && native.cells == edited.cells, "Native projects keep tree layers and settings");
            const auto created = folder.filePath("trees-new.world");
            writeJavaProject(document.project(), created, 1700000000000LL);
            const auto imported = readLegacyWorld(created);
            require(imported.world.treeSettings == edited.treeSettings, "New Java projects keep tree settings");
            for (int i = 0; i < int(edited.cells.size()); ++i) {
                require(imported.world.cells[i].forest == edited.cells[i].forest, "New Java projects keep tree layer paint");
            }
            auto changed = imported.world;
            changed.treeSettings[1]->treeChance = 900;
            changed.treeSettings[2].reset();
            changed.treeSettings[3] = defaultTreeLayerSettings(Layer::Jungle);
            changed.treeSettings[3]->layerStrengthCap = 5;
            changed.at({10, 10}).forest = {0, 0, 7, 0};
            const auto copy = folder.filePath("trees-edited.world");
            writeLegacyCopy(imported.sourceBytes, changed, copy);
            const auto reopened = readLegacyWorld(copy).world;
            require(reopened.treeSettings == changed.treeSettings && reopened.cells == changed.cells, "Edited Java copies keep tree settings and paint");
            return 0;
        }
        if (arguments.size() == 2 && arguments[1] == "--native-format-versions") {
            checkNativeFormatVersions();
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--studio-checks") {
            using namespace wp;
            const QDir out(arguments[2]);
            require(QDir().mkpath(out.path()), "Could not create the studio output folder");
            const auto presets = builtInStudioBiomes();
            require(presets.size() >= 8, "The studio ships its preset library");
            Document document;
            document.replace(flatJavaProject());
            QStringList ids;
            for (const auto &preset : presets) {
                const auto id = applyStudioBiome(document, preset);
                const auto read = readStudioBiome(document.world(), id);
                require(read.has_value(), "A studio biome reads back");
                const auto expected = studioBiomeToJson(preset), actual = studioBiomeToJson(*read);
                require(expected.value("plants") == actual.value("plants") && expected.value("trees") == actual.value("trees") &&
                        expected.value("minecraftBiome") == actual.value("minecraftBiome") && expected.value("cover") == actual.value("cover"),
                        "A studio biome keeps its plants, trees, cover and biome");
                require(actual.value("ground").toArray().size() == expected.value("ground").toArray().size(), "A studio biome keeps its ground blocks");
                ids.append(id);
            }
            require(studioBiomeIds(document.world()).size() == presets.size(), "Every saved studio biome is listed");
            // Editing keeps the id and undo restores the previous biome in one step.
            auto forest = *readStudioBiome(document.world(), ids[0]);
            const auto before = document.world().combinedLayers;
            forest.trees[0] = 40;
            forest.plants.removeLast();
            applyStudioBiome(document, forest, ids[0]);
            require(readStudioBiome(document.world(), ids[0])->trees[0] == 40, "Editing a studio biome updates it");
            document.history().undo();
            require(document.world().combinedLayers == before, "Undo restores the biome in one step");
            document.history().redo();
            // Objects come from files.
            auto grove = studioBiomeFromJson(QJsonDocument::fromJson(R"({"name":"Cedar grove","ground":["grass_block"],
                "objects":{"density":30,"spacing":12,"list":[{"file":"cedar.bo2","frequency":80},{"file":"holly.bo2"}]},"minecraftBiome":"taiga"})").object(),
                arguments[3]);
            require(grove.objects.size() == 2 && grove.objects[0].attributes.frequency == 80, "Studio objects load from files");
            const auto groveId = applyStudioBiome(document, grove);
            require(readStudioBiome(document.world(), groveId)->objects.size() == 2, "A studio biome keeps its objects");
            // Paint and apply: the parts land on the map.
            Brush brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 6, .strength = 100, .combinedLayer = ids[0]};
            document.applyBrush(brush, {40, 40});
            require(document.world().combinedLayers.value(ids[0]).intensityAt({40, 40}) == 15, "A studio biome paints like any layer");
            document.applyCombinedLayer(ids[0], 7);
            const auto &cell = document.world().at({40, 40});
            require(isCustomTerrain(cell.terrain) && cell.forest[0] > 0, "Applying a studio biome lays its ground and trees");
            document.history().undo();
            // Java project and preset.
            writeJavaProject(document.project(), out.filePath("studio.world"), 0);
            const auto reopened = readLegacyWorld(out.filePath("studio.world"));
            for (const auto &id : ids) {
                const auto a = readStudioBiome(document.world(), id), b = readStudioBiome(reopened.world, id);
                require(b.has_value() && studioBiomeToJson(*a) == studioBiomeToJson(*b), "A Java project keeps every studio biome");
            }
            writeJavaCombinedLayerPreset(ids[0], document.world(), out.filePath("forest.layer"));
            writeJavaCombinedLayerPreset(groveId, document.world(), out.filePath("grove.layer"));
            for (const auto &[file, id] : {std::pair{QString("forest.layer"), ids[0]}, std::pair{QString("grove.layer"), groveId}}) {
                auto [presetId, preset] = readJavaLayerPreset(out.filePath(file));
                Document fresh;
                fresh.replace(flatJavaProject());
                fresh.importLayerPresets({{presetId, preset}});
                const auto a = readStudioBiome(document.world(), id), b = readStudioBiome(fresh.world(), presetId);
                require(presetId == id && b.has_value() && studioBiomeToJson(*a) == studioBiomeToJson(*b), "A studio preset round trips");
            }
            removeStudioBiome(document, groveId);
            require(!document.world().combinedLayers.contains(groveId) && !document.world().objectLayers.contains(groveId + ".objects"),
                    "Removing a studio biome removes its parts");
            const auto preview = renderStudioPreview(presets[0], 96);
            require(preview.size() == QSize(96, 96) && preview.pixelColor(10, 10).alpha() == 255, "The studio renders a preview");
            return 0;
        }
        if (arguments.size() == 2 && arguments[1] == "--generate-terrain") {
            using namespace wp;
            auto request = generationFromDescription("A small snowy mountain range named Frostpeak with pine forests and beaches, seed 42");
            require(request.landscape == Landscape::Mountains && request.width == 256 && request.seed == 42 && request.name == "Frostpeak",
                    "The description sets the landscape, size, seed and name");
            QStringList biomes;
            for (const auto &rule : request.rules) { biomes.append(rule.biome); }
            require(biomes.contains("Snowy mountain") && biomes.contains("Pine taiga") && biomes.contains("Beach") && !biomes.contains("Desert"),
                    "The description picks the biomes it names");
            require(generationFromDescription("tropical islands").landscape == Landscape::Archipelago, "Islands make an archipelago");
            Document document;
            const auto result = generateTerrain(document, request);
            require(document.world().bounds.width() == 256 && document.world().name == "Frostpeak", "The new map has the requested size");
            require(result.biomeIds.size() == 3, "Each named biome is added once");
            int painted = 0;
            for (const auto &id : result.biomeIds) {
                require(readStudioBiome(document.world(), id).has_value(), "Painted biomes are studio biomes");
                painted += result.paintedColumns.value(id);
            }
            require(painted > 0 && painted <= 256 * 256, "Rules paint the terrain");
            // A snowy rule only paints high ground.
            const auto snowy = result.biomeIds.first();
            const auto &world = document.world();
            for (int z = world.bounds.top(); z <= world.bounds.bottom(); z += 7) {
                for (int x = world.bounds.left(); x <= world.bounds.right(); x += 7) {
                    if (world.combinedLayers.value(snowy).intensityAt({x, z})) {
                        require(std::floor(world.at({x, z}).height + 0.5) >= request.seaLevel + 40, "Snow sits above its elevation");
                    }
                }
            }
            require(document.history().count() == 1 + result.biomeIds.size(), "Each biome and the painting are undoable edits");
            document.history().undo();
            for (const auto &id : result.biomeIds) {
                require(document.world().combinedLayers.value(id).tiles.isEmpty(), "Undo removes the painted biomes");
            }
            bool rejected = false;
            try { paintBiomeRules(document, {{"Volcano"}}); } catch (const std::invalid_argument &) { rejected = true; }
            require(rejected, "Unknown biomes are rejected");
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--stamp-objects") {
            using namespace wp;
            const auto tower = loadCustomObject(QDir(arguments[2]).filePath("objects/tower.schematic"));
            Document document;
            document.replace(Project{{{Overworld, generate("Stamps", QRect(0, 0, 1024, 512), 77, 62, Landscape::Flat)}}});
            QSet<QString> objectBlocks;
            for (const auto &material : tower.palette) { objectBlocks.insert(material.id); }
            objectBlocks.remove("minecraft:air");
            require(!objectBlocks.isEmpty(), "The test object has blocks");
            // One object inside the first region, one across the border between the two regions.
            document.stampObject(tower, {100, 100}, 1, 2, 3);
            // Centre the second object on the border at x 512.
            const auto towerFootprint = stampFootprint(ObjectStamp{tower, {0, 0}, 0, 0, 0});
            document.stampObject(tower, {512 - towerFootprint.x() - towerFootprint.width() / 2, 300}, 0, 0, 0);
            require(towerFootprint.width() >= 2, "The test object is at least two blocks wide");
            require(document.world().stamps.size() == 2 && document.history().count() == 2, "Each placement is one edit");
            const auto &first = document.world().stamps.first();
            require(first.rotation == 1 && first.mirror == 2 && first.z == int(std::floor(document.world().at({100, 100}).height + 0.5)) + 4,
                    "A placement keeps its turn, mirror and height");
            document.history().undo();
            require(document.world().stamps.size() == 1, "Undo removes the last placement");
            document.history().redo();
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a placement test directory");
            const auto workspace = directory.filePath("stamps.wpnative");
            writeWorkspace(document.project(), workspace);
            require(readWorkspace(workspace).dimensions.value(Overworld).stamps == document.world().stamps, "Native projects keep placed objects");
            ExportSettings settings;
            settings.edition = ExportSettings::Edition::Java12111;
            exportAnvil(document.project(), directory.filePath("save"), settings);
            const auto region = [&](int x) { return directory.filePath(QStringLiteral("save/region/r.%1.0.mca").arg(x)); };
            const auto has = [&](const QSet<QString> &names) { return std::any_of(objectBlocks.cbegin(), objectBlocks.cend(), [&](const QString &id) { return names.contains(id); }); };
            require(has(chunkBlockNames(region(0), 100 / 16, 100 / 16)), "The first object is in its chunk");
            const int borderRow = (300 + towerFootprint.y() + towerFootprint.height() / 2) / 16;
            require(has(chunkBlockNames(region(0), 31, borderRow)) && has(chunkBlockNames(region(1), 0, borderRow)),
                    "An object across a region border is written on both sides");
            require(!has(chunkBlockNames(region(1), 20, 20)), "Other chunks are untouched");
            document.removeStamps(QRect(0, 0, 200, 200));
            require(document.world().stamps.size() == 1, "Removing an area removes the objects in it");
            return 0;
        }
        if (arguments.size() == 6 && arguments[1] == "--apply-combined-layer") {
            using namespace wp;
            const auto imported = readLegacyWorld(arguments[2]);
            Document document;
            document.replace(imported.project());
            const auto before = document.world();
            require(!document.applyCombinedLayer(arguments[4], arguments[5].toLongLong()).isEmpty(), "Apply changes the painted tiles");
            require(!document.world().combinedLayers.value(arguments[4]).tiles.size(), "Apply clears the Combined Layer paint");
            const auto applied = document.world();
            document.history().undo();
            require(document.world().combinedLayers == before.combinedLayers && document.world().cells == before.cells, "Undo restores the painted layer");
            document.history().redo();
            require(document.world().cells == applied.cells, "Redo restores the applied layers");
            writeLegacyCopy(imported.sourceBytes, document.project(), arguments[3]);
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--check-combined-paint") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a Combined Layer project directory");
            paintCombinedLayers(arguments[2], directory.filePath("edited.wpnative"), directory.filePath("edited.world"));
            return 0;
        }
        if (arguments.size() >= 4 && arguments[1] == "--roundtrip-terrain-preset") {
            const auto material = readJavaTerrainPreset(arguments[2]);
            writeJavaTerrainPreset(material, arguments[3]);
            require(readJavaTerrainPreset(arguments[3]) == material, "A standalone preset retains its complete material after saving");
            if (arguments.size() == 5) {
                QFile created(arguments[3]), expected(arguments[4]);
                require(created.open(QIODevice::ReadOnly) && expected.open(QIODevice::ReadOnly) &&
                        created.readAll() == expected.readAll(), "Standalone terrain preset bytes differ from Java");
            }
            return 0;
        }
        if (arguments.size() >= 4 && arguments[1] == "--author-custom-terrain") {
            checkCustomMaterialAuthoring(arguments[2], arguments[3]);
            if (arguments.size() == 6) {
                for (int i = 2; i < 4; ++i) {
                    QFile created(arguments[i]), expected(arguments[i + 2]);
                    require(created.open(QIODevice::ReadOnly) && expected.open(QIODevice::ReadOnly) &&
                            created.readAll() == expected.readAll(), "Authored custom terrain differs from the Java reference");
                }
            }
            return 0;
        }
        if (arguments.size() == 5 && arguments[1] == "--export-custom-terrain") {
            exportCustomTerrain(arguments[2], arguments[3],
                arguments[4] == "1.12" ? ExportSettings::Edition::Java112 : ExportSettings::Edition::Java12111);
            return 0;
        }
        if (arguments.size() >= 5 && arguments[1] == "--export-ground-cover") {
            exportGroundCover(arguments[2], arguments[3],
                arguments[4] == "1.12" ? ExportSettings::Edition::Java112 : ExportSettings::Edition::Java12111, arguments.value(5));
            return 0;
        }
        if (arguments.size() >= 5 && arguments[1] == "--export-underground-pockets") {
            exportUndergroundPockets(arguments[2], arguments[3],
                arguments[4] == "1.12" ? ExportSettings::Edition::Java112 : ExportSettings::Edition::Java12111, arguments.value(5));
            return 0;
        }
        if (arguments.size() >= 5 && arguments[1] == "--export-annotations") {
            exportAnnotations(arguments[2], arguments[3],
                arguments[4] == "1.12" ? ExportSettings::Edition::Java112 : ExportSettings::Edition::Java12111, arguments.value(5));
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--author-annotations") {
            authorAnnotations(arguments[2]);
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--copy-selection-new-tiles") {
            copySelectionToNewTiles(arguments[2], arguments[3]);
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--blend-selection") {
            blendSelection(arguments[2], arguments[3]);
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--check-blend-selection") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a selection blending directory");
            const auto output = directory.filePath("blended.world");
            blendSelection(arguments[2], output);
            QFile created(output);
            require(created.open(QIODevice::ReadOnly) &&
                    QCryptographicHash::hash(created.readAll(), QCryptographicHash::Sha256).toHex() ==
                    "fc5fdb6f691241a07459def0d9eff4975b68af738deb826f69bcc7ec773623f2",
                    "Selection blending differs from the Java project");
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--check-selection-new-tiles") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a selection paste directory");
            const auto output = directory.filePath("new-tile.world");
            copySelectionToNewTiles(arguments[2], output);
            QFile created(output);
            require(created.open(QIODevice::ReadOnly) &&
                    QCryptographicHash::hash(created.readAll(), QCryptographicHash::Sha256).toHex() ==
                    "524e14b19744749238347d991094c606ea4b8b0fce281c112660fa85ce80fc72",
                    "Selection copied into a new tile differs from the Java project");
            return 0;
        }
        if (arguments.size() == 5 && arguments[1] == "--edit-lush-cave-projects") {
            checkLushCaveProjects(arguments[2], arguments[3], arguments[4]);
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--check-lush-cave-projects") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a lush cave project directory");
            checkLushCaveProjects(arguments[2], directory.filePath("authored.world"), directory.filePath("edited.world"));
            return 0;
        }
        if (arguments.size() == 6 && arguments[1] == "--edit-dripstone-projects") {
            checkDripstoneProjects(arguments[2], arguments[3], arguments[4], arguments[5]);
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--check-dripstone-projects") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a dripstone project directory");
            checkDripstoneProjects(arguments[2], directory.filePath("authored.world"), directory.filePath("edited.world"),
                                   directory.filePath("cleared.world"));
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--check-annotations") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create an annotation parity directory");
            const auto modern = directory.filePath("modern");
            const auto legacy = directory.filePath("legacy");
            const auto edited = directory.filePath("annotated.world");
            const auto authored = directory.filePath("authored.world");
            exportAnnotations(arguments[2], modern, ExportSettings::Edition::Java12111, edited);
            exportAnnotations(arguments[3], legacy, ExportSettings::Edition::Java112);
            authorAnnotations(authored);
            const auto matches = [](const QString &path, QByteArrayView digest) {
                QFile created(path);
                return created.open(QIODevice::ReadOnly) && QCryptographicHash::hash(created.readAll(), QCryptographicHash::Sha256).toHex() == digest;
            };
            require(matches(edited, "e982cf01dcc016c670bf6fde54e9f72576f8d869eb6cf673c422957741f2152e"),
                    "Annotation project edit differs from the Java reference");
            require(matches(authored, "32886ce593120c2476e7f1667a5cd96f5b2cda2b4d217667b640892e34df93c5"),
                    "Newly authored annotation project differs from the Java reference");
            for (const auto &[file, modernHash, legacyHash] : {
                    std::tuple{"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1",
                               "343ee9de0e1fed0932476dc1893ee53b73eac278456f438b600282208c831f70"},
                    {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f",
                                     "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                    {"region/r.0.0.mca", "9f13f6b72524dcb189a8466ce316df6d11f6d138cd010b56574ccb0abfe89980",
                                         "7f025b92eb50d5cdbd09b3226d09215e0d50f12dfbd1b816ba56eeec6db84b9a"}}) {
                require(matches(QDir(modern).filePath(file), modernHash) && matches(QDir(legacy).filePath(file), legacyHash),
                        "Exported wool annotations differ from the Java reference");
            }
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--author-underground-pockets") {
            authorUndergroundPockets(arguments[2], arguments[3]);
            return 0;
        }
        if (arguments.size() == 2 && arguments[1] == "--check-underground-pockets-authoring") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create an Underground Pockets authoring directory");
            const auto original = directory.filePath("authored.world");
            const auto edited = directory.filePath("edited.world");
            authorUndergroundPockets(original, edited);
            for (const auto &[path, digest] : {std::pair{original, "d57b5b8f19270e0526bbe04becc53acb41a53e3166662b1864e6b9c05fc2c748"},
                                              {edited, "d522d0d3ae138eac8898638f72fb147f33fd56705c6680a785d7514418090af4"}}) {
                QFile created(path);
                require(created.open(QIODevice::ReadOnly) &&
                    QCryptographicHash::hash(created.readAll(), QCryptographicHash::Sha256).toHex() == digest,
                    "Authored Underground Pockets project differs from the Java reference");
            }
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--check-underground-pockets") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create an Underground Pockets parity directory");
            const auto modern = directory.filePath("modern");
            const auto legacy = directory.filePath("legacy");
            const auto edited = directory.filePath("painted.world");
            exportUndergroundPockets(arguments[2], modern, ExportSettings::Edition::Java12111, edited);
            exportUndergroundPockets(arguments[3], legacy, ExportSettings::Edition::Java112);
            const auto matches = [](const QString &path, QByteArrayView digest) {
                QFile created(path);
                return created.open(QIODevice::ReadOnly) && QCryptographicHash::hash(created.readAll(), QCryptographicHash::Sha256).toHex() == digest;
            };
            require(matches(edited, "ff974b45cedfef335185b3ec99dcc4d3db0a5c919fd2985d8a6b62e65a307531"),
                    "Underground Pockets project edit differs from the Java reference");
            for (const auto &[file, modernHash, legacyHash] : {
                    std::tuple{"level.dat", "2394caa5327f336816e6e5b155bd8ff3be56230a85de4782c957382bbef88cce",
                               "8a31643b022a4eab63795a352064234816d37f180b15808c4fcca18c3f533123"},
                    {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f",
                                     "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                    {"region/r.-1.0.mca", "f217a22ac4e83acd052e2cc28da76ae0564caae2015a3fa4eb2b004b1a7883ed",
                                          "d62f853204b8ea40d7018ae52feb258dfef6c4dfbfcedea01be6b29c958c9fbf"},
                    {"region/r.0.0.mca", "29080a73d5a6aaa1cd888623426884d3759ee7b7b6dd0cc7d974d917621ed1cb",
                                         "a972942f3e1eeab0f5f05bf2bf42eb42ac4ea23291674572a2283aebccc2e9fb"}}) {
                require(matches(QDir(modern).filePath(file), modernHash) && matches(QDir(legacy).filePath(file), legacyHash),
                        "Underground Pockets Minecraft export differs from the Java reference");
            }
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--check-custom-layer-order") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a custom layer export-order directory");
            const auto output = directory.filePath("minecraft");
            exportUndergroundPockets(arguments[2], output, ExportSettings::Edition::Java12111);
            for (const auto &[file, digest] : {std::pair{"level.dat", "2394caa5327f336816e6e5b155bd8ff3be56230a85de4782c957382bbef88cce"},
                    {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                    {"region/r.-1.0.mca", "e1dc4a826b37b7af09822e7ebc5a04071446792da0fe6957c5c76faa6a642915"},
                    {"region/r.0.0.mca", "93e75f277caa42d4733babec841271626227b5af75cf7a293af95d85311e304a"}}) {
                QFile created(QDir(output).filePath(file));
                require(created.open(QIODevice::ReadOnly) &&
                        QCryptographicHash::hash(created.readAll(), QCryptographicHash::Sha256).toHex() == digest,
                        "Custom layer export order differs from the Java reference");
            }
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--author-ground-cover") {
            authorGroundCover(arguments[2], arguments[3]);
            return 0;
        }
        if ((arguments.size() == 5 || arguments.size() == 6) && arguments[1] == "--combined-layer-preset") {
            const auto imported = readLegacyWorld(arguments[2]);
            const auto &id = arguments[3];
            writeJavaCombinedLayerPreset(id, imported.world, arguments[4]);
            if (arguments.size() == 6) {
                QFile created(arguments[4]), expected(arguments[5]);
                require(created.open(QIODevice::ReadOnly) && expected.open(QIODevice::ReadOnly) && created.readAll() == expected.readAll(),
                        "Combined Layer preset bytes differ from the Java reference");
            }
            auto [presetId, preset] = readJavaLayerPreset(arguments[4]);
            const auto *combined = std::get_if<CombinedLayerPreset>(&preset);
            require(presetId == id && combined, "The preset reads back as a Combined Layer");
            Document document;
            document.replace(flatJavaProject());
            document.importLayerPresets({{presetId, preset}});
            const auto &world = document.world();
            for (auto it = combined->combinedLayers.cbegin(); it != combined->combinedLayers.cend(); ++it) {
                auto expected = imported.world.combinedLayers.value(it.key());
                expected.tiles.clear();
                auto actual = world.combinedLayers.value(it.key());
                require(actual.name == expected.name && actual.components == expected.components && actual.biome == expected.biome,
                        "Importing the preset restores every nested Combined Layer");
            }
            require(world.combinedLayers.size() == combined->combinedLayers.size() &&
                    world.groundCover.size() == combined->groundCover.size() &&
                    world.undergroundPockets.size() == combined->undergroundPockets.size(), "Importing the preset adds its component layers");
            document.history().undo();
            require(document.world().combinedLayers.isEmpty(), "Undo removes the imported preset");
            bool rejected = false;
            document.history().redo();
            try { document.importLayerPresets({{presetId, preset}}); } catch (const std::runtime_error &) { rejected = true; }
            require(rejected, "A preset cannot be imported twice");
            return 0;
        }
        if ((arguments.size() == 3 || arguments.size() == 4) && arguments[1] == "--roundtrip-ground-cover-preset") {
            const auto [id, settings] = readJavaGroundCoverPreset(arguments[2]);
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a Ground Cover preset test directory");
            const auto output = arguments.size() == 4 ? arguments[3] : directory.filePath("ground-cover.layer");
            writeJavaGroundCoverPreset(id, settings, output);
            require(readJavaGroundCoverPreset(output) == std::pair(id, settings), "Ground Cover preset settings changed");
            if (arguments.size() == 3) {
                QFile created(output), expected(arguments[2]);
                require(created.open(QIODevice::ReadOnly) && expected.open(QIODevice::ReadOnly) && created.readAll() == expected.readAll(),
                        "Ground Cover preset bytes differ from the Java reference");
            }
            Document document;
            document.replace(flatJavaProject());
            document.importGroundCoverPresets({{id, settings}});
            const auto path = directory.filePath("ground-cover.wpnative");
            writeWorkspace(document.project(), path);
            require(readWorkspace(path).dimensions.constFind(Overworld)->groundCover == document.world().groundCover,
                    "Ground Cover preset settings changed in the native project");
            document.history().undo();
            require(document.world().groundCover.isEmpty(), "Ground Cover preset import did not undo");
            return 0;
        }
        if ((arguments.size() == 3 || arguments.size() == 4) && arguments[1] == "--roundtrip-underground-pockets-preset") {
            const auto [id, settings] = readJavaLayerPreset(arguments[2]);
            const auto *deposit = std::get_if<UndergroundPockets>(&settings);
            require(deposit, "The fixture is missing its Underground Pockets definition");
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create an Underground Pockets preset directory");
            const auto output = arguments.size() == 4 ? arguments[3] : directory.filePath("deposit.layer");
            writeJavaUndergroundPocketsPreset(id, *deposit, output);
            require(readJavaLayerPreset(output) == std::pair(id, settings), "Underground Pockets preset settings changed");
            if (arguments.size() == 3) {
                QFile created(output), expected(arguments[2]);
                require(created.open(QIODevice::ReadOnly) && expected.open(QIODevice::ReadOnly) && created.readAll() == expected.readAll(),
                        "Underground Pockets preset bytes differ from the Java reference");
            }
            Document document;
            document.replace(flatJavaProject());
            document.importLayerPresets({{id, settings}});
            const auto path = directory.filePath("deposit.wpnative");
            writeWorkspace(document.project(), path);
            require(readWorkspace(path).dimensions.constFind(Overworld)->undergroundPockets == document.world().undergroundPockets,
                    "Underground Pockets preset settings changed in the native project");
            document.history().undo();
            require(document.world().undergroundPockets.isEmpty(), "Underground Pockets preset import did not undo");
            return 0;
        }
        if (arguments.size() == 2 && arguments[1] == "--check-ground-cover-authoring") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a Ground Cover authoring directory");
            const auto original = directory.filePath("authored.world");
            const auto edited = directory.filePath("edited.world");
            authorGroundCover(original, edited);
            for (const auto &[path, digest] : {std::pair{original, "b45638afb7a4773d075d0f843022fec31354059cfb24ecd8bdef02afefd2b510"},
                                              {edited, "33f4e92d9ab89b03ea4181ab6fdc0b75494255c41cb386df1e9100b724c83409"}}) {
                QFile created(path);
                require(created.open(QIODevice::ReadOnly) &&
                    QCryptographicHash::hash(created.readAll(), QCryptographicHash::Sha256).toHex() == digest,
                    "Authored Ground Cover project differs from the Java reference");
            }
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--check-ground-cover") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a Ground Cover parity directory");
            const auto modern = directory.filePath("modern");
            const auto legacy = directory.filePath("legacy");
            const auto edited = directory.filePath("edited.world");
            exportGroundCover(arguments[2], modern, ExportSettings::Edition::Java12111, edited);
            exportGroundCover(arguments[3], legacy, ExportSettings::Edition::Java112);
            const auto matches = [](const QString &path, QByteArrayView digest) {
                QFile created(path);
                return created.open(QIODevice::ReadOnly) && QCryptographicHash::hash(created.readAll(), QCryptographicHash::Sha256).toHex() == digest;
            };
            require(matches(edited, "6b797a7be7b087ede9d0a28b48c9c5d51e6ba579b62ef568fb2f7e01f0e2b6c9"),
                    "Ground Cover project edit differs from the Java reference");
            for (const auto &[file, modernHash, legacyHash] : {
                    std::tuple{"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1",
                               "343ee9de0e1fed0932476dc1893ee53b73eac278456f438b600282208c831f70"},
                    {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f",
                                     "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                    {"region/r.-1.0.mca", "39622dc1f4e1e6dc630e7135511434bf8e587d22bdff42ab93377d78b8e54c6b",
                                          "97c27e41e22fb4d47a05788de3f7194253b932ed122e6fa41528b87dbefdbd09"},
                    {"region/r.0.0.mca", "c9219a812d31b21ac28de9794e8f4b9bc9eed929f55ab9da627d9b2a5b1457e6",
                                         "61dc282c2a6ab83c974d63cb0b58e3d8182baa69b8fd0333def37ae1563c80d0"}}) {
                require(matches(QDir(modern).filePath(file), modernHash) && matches(QDir(legacy).filePath(file), legacyHash),
                        "Ground Cover Minecraft export differs from the Java reference");
            }
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--check-custom-terrain") {
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a custom terrain test directory");
            const QDir output(QDir(directory.path()).filePath("minecraft"));
            exportCustomTerrain(arguments[2], output.path(), ExportSettings::Edition::Java12111);
            for (const auto &[file, digest] : {std::pair{"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                                            {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                                            {"region/r.0.0.mca", "bb2d81111b11106de6d5ab9afeb3fa5b04ff3e5572f0bf5ccb8b2aaecfccbe47"}}) {
                QFile created(output.filePath(QString::fromLatin1(file)));
                require(created.open(QIODevice::ReadOnly) &&
                        QCryptographicHash::hash(created.readAll(), QCryptographicHash::Sha256).toHex() == digest,
                        "Custom terrain export differs from the WorldPainter 2.27.1 reference");
            }
            return 0;
        }
        if (arguments.size() >= 5 && arguments[1] == "--authored-java-factory") {
            checkAuthoredTileFactory(arguments[2], arguments[3], arguments[4]);
            if (arguments.size() == 7) {
                for (int i = 3; i <= 4; ++i) {
                    QFile created(arguments[i]), reference(arguments[i + 2]);
                    require(created.open(QIODevice::ReadOnly) && reference.open(QIODevice::ReadOnly) &&
                            created.readAll() == reference.readAll(), "Authored Java factory bytes differ from the reference");
                }
            }
            return 0;
        }
        if ((arguments.size() == 4 && arguments[1] == "--factory-resize-parity") ||
            (arguments.size() >= 6 && arguments[1] == "--factory-transform-parity")) {
            // Extend a Java project with its own tile factory (after scaling or rotating it with
            // --factory-transform-parity <source> <java> scale <percent> | transform <degrees> <dx> <dy>), and compare
            // every column and Ground Cover bit with the project Java WorldPainter edited the same way.
            QTemporaryDir directory;
            require(directory.isValid(), "Could not create a factory resize directory");
            const auto output = directory.filePath("resized.world");
            if (arguments[1] == "--factory-resize-parity") {
                checkJavaTileEdit(arguments[2], output, "expand-noise");
            } else {
                const auto imported = readLegacyWorld(arguments[2]);
                Document document;
                document.replace(imported.project());
                if (arguments[4] == "scale") { document.scaleWorld(arguments[5].toInt()); }
                else { document.transformWorld(arguments[5].toInt(), QPoint(arguments.value(6).toInt(), arguments.value(7).toInt())); }
                const auto transformed = directory.filePath("transformed.world");
                writeLegacyCopy(imported.sourceBytes, document.project(), transformed);
                checkJavaTileEdit(transformed, output, "extend-west");
            }
            const auto actual = readLegacyWorld(output).world, expected = readLegacyWorld(arguments[3]).world;
            require(actual.bounds == expected.bounds, "The resized bounds match Java");
            int differing = 0;
            for (int z = expected.bounds.top(); z <= expected.bounds.bottom(); ++z) {
                for (int x = expected.bounds.left(); x <= expected.bounds.right(); ++x) {
                    const auto &a = actual.at({x, z}), &b = expected.at({x, z});
                    if (a.present != b.present || a.rawHeight() != b.rawHeight() || a.water != b.water || a.terrain != b.terrain ||
                        a.layers != b.layers || a.forest != b.forest || a.biomeExplicit != b.biomeExplicit || a.resourceLevel != b.resourceLevel) {
                        ++differing;
                    }
                }
            }
            require(differing == 0, QStringLiteral("%1 columns differ from Java's resize").arg(differing).toStdString().c_str());
            for (auto it = expected.groundCover.cbegin(); it != expected.groundCover.cend(); ++it) {
                const auto found = actual.groundCover.constFind(it.key());
                require(found != actual.groundCover.cend() && found->settings == it->settings, "Generated Ground Cover keeps Java's layer");
                for (int z = expected.bounds.top(); z <= expected.bounds.bottom(); ++z) {
                    for (int x = expected.bounds.left(); x <= expected.bounds.right(); ++x) {
                        require(actual.hasGroundCover(*found, {x, z}) == expected.hasGroundCover(*it, {x, z}), "Ground Cover paint matches Java");
                    }
                }
            }
            return 0;
        }
        if (arguments.size() >= 5 && arguments[1] == "--edit-java-tiles") {
            checkJavaTileEdit(arguments[2], arguments[3], arguments[4]);
            if (arguments.size() == 6) {
                QFile created(arguments[3]), reference(arguments[5]);
                require(created.open(QIODevice::ReadOnly) && reference.open(QIODevice::ReadOnly) &&
                        created.readAll() == reference.readAll(), "Java tile edit bytes differ from the reference");
            }
            return 0;
        }
        if (arguments.size() >= 4 && arguments[1] == "--add-java-layers") {
            addJavaProjectLayers(arguments[2], arguments[3]);
            if (arguments.size() == 5) {
                QFile created(arguments[3]), reference(arguments[4]);
                require(created.open(QIODevice::ReadOnly) && reference.open(QIODevice::ReadOnly),
                        "Could not read the edited and Java reference projects");
                require(created.readAll() == reference.readAll(), "Java layer edit bytes differ from the reference");
            }
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--create-complex-world") {
            checkComplexJavaProject(arguments[2]);
            return 0;
        }
        if (arguments.size() >= 3 && arguments[1] == "--create-reference-world") {
            writeJavaProject(flatJavaProject(), arguments[2], 1700000000000LL);
            if (arguments.size() == 4) {
                QFile created(arguments[2]), reference(arguments[3]);
                require(created.open(QIODevice::ReadOnly) && reference.open(QIODevice::ReadOnly),
                        "Could not read the generated and Java reference projects");
                require(created.readAll() == reference.readAll(), "Native Java project bytes differ from the reference");
            }
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--export-reference-ceiling") {
            const auto imported = readLegacyWorld(arguments[2]).project();
            const DimensionKey roof{.inverted = true};
            const auto ceiling = imported.dimensions.constFind(roof);
            require(ceiling != imported.dimensions.cend() && ceiling->ceilingHeight == 281 && ceiling->at({28, 30}).height == -47,
                    "WorldPainter ceiling import");
            QTemporaryDir directory;
            const auto nativePath = QDir(directory.path()).filePath("ceiling.wpnative");
            writeWorkspace(imported, nativePath);
            const auto project = readWorkspace(nativePath);
            require(project.dimensions.constFind(roof)->ceilingHeight == ceiling->ceilingHeight, "Native ceiling height round trip");
            exportAnvil(project, arguments[3], {.mode = ExportSettings::Mode::Survival, .allowCommands = false,
                .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Stone,
                .starterChest = true, .clockMillis = 1700000000000LL});
            return 0;
        }
        if (arguments.size() == 4 && (arguments[1] == "--export-reference-ores" || arguments[1] == "--export-reference-caverns" ||
                                      arguments[1] == "--export-reference-chasms" || arguments[1] == "--export-reference-caves")) {
            const auto imported = readLegacyWorld(arguments[2]);
            const bool caverns = arguments[1] == "--export-reference-caverns";
            const bool chasms = arguments[1] == "--export-reference-chasms";
            const bool caves = arguments[1] == "--export-reference-caves";
            if (caverns) {
                require(imported.world.cavernSettings && imported.world.cavernSettings->minimumIntensity == 6 &&
                        imported.world.at({28, 30}).cavernLevel == 15, "WorldPainter cavern settings and layer import");
            } else if (chasms) {
                require(imported.world.chasmSettings && imported.world.chasmSettings->minimumIntensity == 6 &&
                        imported.world.at({28, 30}).chasmLevel == 15, "WorldPainter chasm settings and layer import");
            } else if (caves) {
                require(imported.world.caveSettings && imported.world.caveSettings->minimumIntensity == 2 &&
                        imported.world.at({28, 30}).caveLevel == 15, "WorldPainter cave settings and layer import");
            } else {
                require(imported.world.surfaceSettings && imported.world.surfaceSettings->deposits.size() >= 4 &&
                        imported.world.at({28, 30}).resourceLevel == 15, "WorldPainter ore settings and layer import");
            }
            QTemporaryDir directory;
            const auto nativePath = QDir(directory.path()).filePath("ores.wpnative");
            writeWorkspace(imported.project(), nativePath);
            const auto world = readProject(nativePath);
            require(world.surfaceSettings == imported.world.surfaceSettings && world.cavernSettings == imported.world.cavernSettings &&
                    world.chasmSettings == imported.world.chasmSettings && world.caveSettings == imported.world.caveSettings &&
                    world.cells == imported.world.cells,
                    "Native generation settings and layer round trip");
            exportAnvil(world, arguments[3], {.mode = ExportSettings::Mode::Survival, .allowCommands = false,
                .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Stone,
                .starterChest = true, .includeResources = !caverns && !chasms && !caves, .includeCaverns = caverns || chasms || caves,
                .clockMillis = 1700000000000LL});
            return 0;
        }
        if (arguments.size() >= 3 && arguments[1] == "--check-reference-imports") {
            for (const auto &path : arguments.mid(2)) {
                if (path.endsWith(".world")) {
                    const auto file = readLegacyWorld(path);
                    require(file.otherDimensions.contains(Nether) &&
                            file.otherDimensions.constFind(Nether)->at({-64, 64}).terrain == Terrain::Netherrack,
                            "upstream Nether world import");
                } else {
                    const auto imported = importAnvil(path);
                    require(imported.name == "Controlled Flat" && imported.seed == 123 && imported.spawn == QPoint(64, 64) &&
                            imported.at({12, 12}).height == 57.5625f && imported.at({12, 12}).terrain == Terrain::Stone,
                            "upstream legacy Minecraft export import");
                }
                std::cout << "Read reference " << path.toStdString() << '\n';
            }
            return 0;
        }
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
        // Like JavaMapImporter, the import covers whole 128-block tiles; columns the save lacks are not present.
        require(imported.name == world.name && imported.seed == world.seed && imported.bounds == QRect(-128, -128, 256, 256) &&
                imported.spawn == world.spawn && imported.at({-32, -32}).present && !imported.at({-33, -33}).present &&
                !imported.at({32, 32}).present, "Minecraft metadata round trip");
        require(imported.at({16, 16}).terrain == Terrain::Terracotta, "Minecraft material round trip");
        require(imported.at({-2, -2}).layers & quint8(Layer::Frost), "Minecraft snow round trip");
        require(imported.at({-3, -3}).layers & quint8(Layer::Void), "Minecraft void round trip");
        require(imported.at({-4, -4}).water == 70 && (imported.at({-4, -4}).layers & quint8(Layer::Frost)),
                "Minecraft frost round trip");
        require(imported.at({-5, -5}).water == 78 && (imported.at({-5, -5}).layers & quint8(Layer::Lava)),
                "Minecraft lava round trip");
        const auto croppedImport = importAnvil(minecraft, QRect(-16, 0, 32, 16));
        require(croppedImport.at({-16, 0}).present && croppedImport.at({15, 15}).present && !croppedImport.at({-17, 0}).present &&
                !croppedImport.at({0, 16}).present, "Minecraft crop");
        const auto newMinecraft = dir.filePath("java26");
        exportAnvil(world, newMinecraft, {.edition = ExportSettings::Edition::Java261});
        const auto imported26 = importAnvil(newMinecraft);
        require(imported26.name == world.name && imported26.seed == world.seed && imported26.bounds == imported.bounds &&
                imported26.spawn == world.spawn && imported26.at({16, 16}).terrain == Terrain::Terracotta,
                "Java Edition 26.1 metadata and terrain round trip");
        Document dimensional;
        dimensional.replace(world);
        auto nether = generate(world.name, QRect(-16, -16, 32, 32), world.seed, 31, Landscape::Flat);
        for (auto &cell : nether.cells) { cell.terrain = Terrain::Netherrack; cell.biome = Biome::NetherWastes; }
        dimensional.addDimension(Nether, nether);
        require(dimensional.activeDimension() == Nether, "new dimension is selected");
        dimensional.applyBrush(brush, {0, 0});
        const auto raisedNether = dimensional.world().at({0, 0});
        dimensional.setActiveDimension(Overworld);
        dimensional.history().undo();
        require(dimensional.project().dimensions.value(Nether).at({0, 0}) == nether.at({0, 0}),
                "undo edits in a background dimension");
        dimensional.history().redo();
        require(dimensional.project().dimensions.value(Nether).at({0, 0}) == raisedNether,
                "redo edits in a background dimension");
        const auto workspace = dir.filePath("dimensions.wpnative");
        writeWorkspace(dimensional.project(), workspace);
        const auto loadedWorkspace = readWorkspace(workspace);
        require(loadedWorkspace.dimensions.size() == 2 && loadedWorkspace.dimensions.value(Nether).at({0, 0}) == raisedNether,
                "native workspace dimension round trip");
        const auto multidimensional = dir.filePath("minecraft-dimensions");
        exportAnvil(loadedWorkspace, multidimensional, {.edition = ExportSettings::Edition::Java261});
        const auto minecraftDimensions = importAnvilProject(multidimensional);
        require(minecraftDimensions.dimensions.size() == 2 &&
                minecraftDimensions.dimensions.value(Nether).at({0, 0}).terrain == Terrain::Netherrack &&
                minecraftDimensions.dimensions.value(Nether).at({0, 0}).biome == Biome::NetherWastes,
                "Minecraft Nether terrain and biome round trip");
        auto master = generate(world.name, QRect(0, 0, 16, 16), world.seed, 62, Landscape::Flat);
        master.flatFactoryHeight = 77;
        for (auto &cell : master.cells) { cell.height = 77; cell.terrain = Terrain::Stone; }
        const auto masterExport = dir.filePath("minecraft-master");
        exportAnvil(Project{{{Overworld, world}, {DimensionKey{.role = DimensionKey::Role::Master}, master}}}, masterExport,
            {.layout = ExportSettings::Layout::WorldPainter});
        const auto fromMaster = importAnvil(masterExport);
        // JavaMapImporter keeps a block's height as y - 0.4375.
        require(fromMaster.at({64, 64}).height == 76.5625f && fromMaster.at({64, 64}).terrain == Terrain::Stone &&
                fromMaster.at({16, 16}).terrain == world.at({16, 16}).terrain,
                "Minecraft export combines Master coverage with detail terrain");
        auto mergedTerrain = importAnvilProject(minecraft);
        auto &changedCell = mergedTerrain.dimensions[Overworld].at({18, 20});
        changedCell.height = 72;
        changedCell.terrain = Terrain::Sand;
        const auto mergeTarget = dir.filePath("merged");
        // JavaWorldMerger re-serializes every chunk of a region with new terrain.
        const auto edits = mergeAnvil(mergedTerrain, minecraft, mergeTarget);
        require(edits.changedChunks > 0 && edits.changedRegions > 0, "merge reports the merged chunks");
        const auto afterMerge = importAnvil(mergeTarget);
        require(std::round(afterMerge.at({18, 20}).height) == 72 && afterMerge.at({18, 20}).terrain == Terrain::Sand,
                "merged terrain round trip");
        const auto before = importAnvil(minecraft);
        require(before.at({18, 20}).height != 72, "merge preserves source world");
        require(afterMerge.at({-20, -20}).height == before.at({-20, -20}).height, "merge keeps unchanged terrain heights");
        Document protectedTerrain;
        protectedTerrain.replace(mergedTerrain);
        protectedTerrain.applyBrush({.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 1, .layer = Layer::ReadOnly}, {20, 20});
        const auto readOnlyTarget = dir.filePath("read-only-merge");
        mergeAnvil(protectedTerrain.project(), minecraft, readOnlyTarget);
        require(importAnvil(readOnlyTarget).at({18, 20}).height != 72, "merge preserves read-only chunks");
        bool cancelled = false;
        const auto cancelPath = dir.filePath("cancelled");
        try { exportAnvil(world, cancelPath, {}, [](int) { return false; }); }
        catch (const std::runtime_error &) { cancelled = true; }
        require(cancelled && !QFileInfo::exists(cancelPath), "cancelled export leaves no partial save");
        if (argc > 1) {
            const auto olderPreset = QDir(QString::fromLocal8Bit(argv[1])).filePath("Dirt_Grass_Sand_Gravel.terrain");
            QFile normalized(dir.filePath("legacy.terrain"));
            const auto legacy = readJavaTerrainPreset(olderPreset);
            require(legacy.mode == CustomTerrain::Mode::Blobs && legacy.rows.size() == 4, "An older Java terrain preset imports");
            writeJavaTerrainPreset(legacy, normalized.fileName());
            require(normalized.open(QIODevice::ReadOnly) &&
                    QCryptographicHash::hash(normalized.readAll(), QCryptographicHash::Sha256).toHex() ==
                        "83f7db12b7c17c909f18374ca6e4de08c0ba050b594acb46981cb08546721bec",
                    "The older preset matches the file rewritten by WorldPainter 2.27.1");
            for (const auto *fixture : {"Generated World.world",
                                        "test-v2.3.6-1.world"}) {
                const auto loaded = readLegacyWorld(QDir(QString::fromLocal8Bit(argv[1])).filePath(fixture));
                require(!loaded.world.cells.isEmpty() && loaded.world.bounds.width() >= 128,
                        "Java WorldPainter fixture import");
                const auto encoded = nbt::unzip(loaded.sourceBytes, 512 * 1024 * 1024);
                const auto rewritten = java::write(java::read(encoded));
                if (rewritten != encoded) {
                    const auto difference = std::mismatch(encoded.cbegin(), encoded.cend(), rewritten.cbegin(), rewritten.cend());
                    const auto position = difference.first - encoded.cbegin();
                    std::cerr << fixture << " differs at byte " << position << " (" << encoded.size() << " versus "
                              << rewritten.size() << " bytes)\n";
                    std::cerr << "Java " << encoded.mid(std::max<qsizetype>(0, position - 48), 96).toHex(' ').constData()
                              << "\nC++ " << rewritten.mid(std::max<qsizetype>(0, position - 48), 96).toHex(' ').constData() << '\n';
                    throw std::runtime_error("Java object stream round trip");
                }
                Document imported;
                imported.replace(loaded.project());
                const auto nativePath = dir.filePath("imported.wpnative");
                writeWorkspace(imported.project(), nativePath);
                const auto reopened = readWorkspace(nativePath);
                imported.replace(reopened);
                require(imported.hasLegacySource() && imported.project().legacySource == loaded.sourceBytes,
                        "native workspace preserves the original Java project bytes");
                const auto cleanPath = dir.filePath("unchanged.world");
                writeLegacyCopy(reopened.legacySource, reopened, cleanPath);
                QFile clean(cleanPath);
                require(clean.open(QIODevice::ReadOnly) && clean.readAll() == loaded.sourceBytes,
                        "unchanged Java copy byte identity");
                auto edited = reopened;
                auto &surface = edited.dimensions[Overworld];
                const auto point = surface.spawn;
                auto &cell = surface.at(point);
                cell.height = std::max(cell.height - 1, 0.0f);
                cell.terrain = Terrain::Sand;
                const auto modifiedPath = dir.filePath("edited.world");
                writeLegacyCopy(reopened.legacySource, edited, modifiedPath);
                const auto modified = readLegacyWorld(modifiedPath);
                require(modified.world.at(point) == surface.at(point), "Java copy preserves edited columns");
                if (argc > 3 && QString::fromLatin1(fixture).endsWith("Generated World.world")) {
                    writeLegacyCopy(reopened.legacySource, edited, QString::fromLocal8Bit(argv[3]));
                }
            }
        }
        checkComplexJavaProject(dir.filePath("new-project.world"));
        const auto newMaterials = dir.filePath("new-custom-terrain.world");
        const auto updatedMaterials = dir.filePath("updated-custom-terrain.world");
        checkCustomMaterialAuthoring(newMaterials, updatedMaterials);
        for (const auto &[path, digest] : {
                 std::pair{newMaterials, "1cea4fb0f432b4f1aede5d849613f42643db7da28d910f930c47b47893328c82"},
                 {updatedMaterials, "3643934146e9e741db78666834ed0b00da724d19b4139b376242aedbc92cbbc3"}}) {
            QFile file(path);
            require(file.open(QIODevice::ReadOnly) &&
                    QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex() == digest,
                    "Created or edited custom materials differ from the complete Java reference project");
        }
        QFile exactProject(dir.filePath("flat-reference.world"));
        writeJavaProject(flatJavaProject(), exactProject.fileName(), 1700000000000LL);
        require(exactProject.open(QIODevice::ReadOnly) &&
                QCryptographicHash::hash(exactProject.readAll(), QCryptographicHash::Sha256).toHex() ==
                    "daabca86048a96ededc70fab371292295c468cd7bc20f1ef7bb37f3502481a18",
                "New flat Java project matches the complete Java reference file");
        QFile paintedProject(dir.filePath("with-new-layers.world"));
        addJavaProjectLayers(exactProject.fileName(), paintedProject.fileName());
        for (const auto &[edit, digest] : {std::pair{"expand", "245b0fb9209dd61b4633b8720e6ec3fe571811d6480a7576aaba9bfbad006c66"},
                                         {"replace", "b6fe6e77648fd8fd2492e25e6bd4c9b775bb6a1cc686609f51ea7b29a9ce5119"}}) {
            QFile structural(dir.filePath(QString::fromLatin1(edit) + ".world"));
            checkJavaTileEdit(exactProject.fileName(), structural.fileName(), QString::fromLatin1(edit));
            require(structural.open(QIODevice::ReadOnly) &&
                    QCryptographicHash::hash(structural.readAll(), QCryptographicHash::Sha256).toHex() == digest,
                    "Java structural edit matches the WorldPainter 2.27.1 reference");
        }
        const auto cropped = dir.filePath("cropped.world");
        checkJavaTileEdit(exactProject.fileName(), cropped, "crop");
        checkJavaTileEdit(cropped, dir.filePath("reopened.world"), "reopen");
        checkJavaTileEdit(exactProject.fileName(), dir.filePath("added-nether.world"), "nether");

        const auto noiseSource = dir.filePath("noise-source.world");
        const auto noiseResized = dir.filePath("noise-resized.world");
        const auto initialNoise = generateUpstreamTerrain("Noise factory", QRect(0, 0, 1, 1), 123, {});
        writeJavaProject(Project{{{Overworld, initialNoise}}}, noiseSource, 1700000000000LL);
        checkJavaTileEdit(noiseSource, noiseResized, "expand-noise");
        const auto actualNoise = readLegacyWorld(noiseResized).world;
        const auto expectedNoise = generateUpstreamTerrain("Noise factory", QRect(-1, 0, 1, 1), 123, {});
        for (int z = 0; z < 128; ++z) {
            for (int x = -128; x < 0; ++x) {
                const auto &actual = actualNoise.at({x, z});
                const auto &expected = expectedNoise.at({x, z});
                require(actual.rawHeight() == expected.rawHeight() && actual.water == expected.water &&
                        actual.terrain == expected.terrain && actual.layers == expected.layers,
                        "The imported factory recreates every column of the newly generated tile");
            }
        }
        struct AuthoredReference { QString kind; const char *createdHash; const char *resizedHash; };
        for (const auto &[kind, createdHash, resizedHash] : {
                 AuthoredReference{"flat", "a1f2dc2fb63032d76bfc8de0b5a0ade271491926d6e2f6d32cd9b3b8217bbd53",
                                   "9d628907496c0d412c127a468c4fc0380a08c31fe1e2d878545e209bb5bb92c6"},
                 AuthoredReference{"noise", "0d7edbe649d4e494f2fbd96667678809ba970e609e377c3ad153054fed99a376",
                                   "10b8524adf805c62870feb53992d90040fd4465da2cfc1a64509352bde99d136"}}) {
            const auto createdPath = dir.filePath("authored-" + kind + ".world");
            const auto resizedPath = dir.filePath("authored-" + kind + "-resized.world");
            checkAuthoredTileFactory(kind, createdPath, resizedPath);
            for (const auto &[path, digest] : {std::pair{createdPath, createdHash}, {resizedPath, resizedHash}}) {
                QFile file(path);
                require(file.open(QIODevice::ReadOnly) &&
                        QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex() == digest,
                        "Authored Java factory project matches the WorldPainter 2.27.1 reference");
            }
        }
        require(paintedProject.open(QIODevice::ReadOnly) &&
                QCryptographicHash::hash(paintedProject.readAll(), QCryptographicHash::Sha256).toHex() ==
                    "a4db8f444b3f535ea577461aa3431e0cdb3c13b270d83590e25553d15859c146",
                "Java project with added layers matches the complete Java reference file");
        if (argc > 2) { exportAnvil(world, QString::fromLocal8Bit(argv[2])); }
        std::cout << "Terrain editing, file workflows, and Java project imports passed.\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
