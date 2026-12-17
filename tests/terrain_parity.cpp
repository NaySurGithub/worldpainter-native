#include "upstream_terrain.h"
#include "legacy_world.h"
#include "java_project.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <iostream>

namespace {
using namespace wp;
using Shape = TileFactorySettings::Shape;

quint8 terrainOrdinal(Terrain terrain) {
    switch (terrain) {
        case Terrain::Grass: return 0;
        case Terrain::Sandstone: return 3;
        case Terrain::Stone: return 4;
        case Terrain::Snow: return 9;
        case Terrain::Beach: return 21;
        case Terrain::CoarseDirt: return 49;
        case Terrain::StoneMix: return 75;
        default: return quint8(javaTerrainId(terrain));
    }
}

QByteArray snapshot(QPoint tile, qint64 seed, TileFactorySettings settings) {
    const auto world = generateUpstreamTerrain("Parity", QRect(tile, QSize(1, 1)), seed, settings);
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (const auto &cell : world.cells) {
        out << qint32((cell.height - MinY) * 256) << cell.water << terrainOrdinal(cell.terrain)
            << quint8(hasLayer(cell, Layer::Lava)) << quint8(hasLayer(cell, Layer::Frost));
    }
    return bytes;
}

QByteArray masterSnapshot(const QString &source) {
    constexpr DimensionKey masterKey{.role = DimensionKey::Role::Master};
    Project input;
    if (!source.isEmpty()) { input = readLegacyWorld(source).project(); }
    else {
        auto detail = generateUpstreamTerrain("Master Fixture", QRect(-16, 1, 1, 1), -567,
            {.shape = Shape::Flat, .baseHeight = 88, .beaches = false});
        detail.spawn = {-1984, 192};
        auto master = generateUpstreamTerrain("Master Fixture", QRect(-1, 0, 1, 1), -567,
            {.shape = Shape::Flat, .baseHeight = 63, .waterLevel = 60, .beaches = false});
        for (int z = 0; z < 128; ++z) {
            for (int x = 0; x < 128; ++x) {
                auto &cell = master.at({x - 128, z});
                cell.height = 63 + (x * 7 % 33 - z * 11 % 31) * 0.375f;
                cell.terrain = (x + z) % 4 == 0 ? Terrain::Beach : Terrain::Grass;
                cell.water = 60 + (x + z) % 3;
                cell.resourceLevel = (x * z + z) % 16;
                if (x < 16 && z < 16) { detail.at({x - 2048, z + 128}).present = false; }
            }
        }
        input.dimensions.insert(Overworld, std::move(detail));
        input.dimensions.insert(masterKey, std::move(master));
    }
    QTemporaryDir directory;
    if (!directory.isValid()) { throw std::runtime_error("Could not create a workspace for the Master fixture."); }
    const auto path = QDir(directory.path()).filePath("master.wpnative");
    writeWorkspace(input, path);
    const auto project = readWorkspace(path);
    const auto detail = project.dimensions.constFind(Overworld), master = project.dimensions.constFind(masterKey);
    if (master == project.dimensions.cend() || master->flatFactoryHeight != 63) {
        throw std::runtime_error("The Master tile factory height did not survive the workspace round trip.");
    }
    if (!source.isEmpty()) {
        const auto imagePath = QFileInfo(source).dir().filePath("master-reference.png");
        if (!master->showOverlays || master->overlays != QVector<MapOverlay>{{imagePath, {-112, 28}, 1.25f, 0.375f}}) {
            throw std::runtime_error("The reference image lost its placement while importing the Java project.");
        }
    }
    const auto combined = flattenMasterTerrain(detail.value(), master.value());
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (int z = 128; z < 256; ++z) {
        for (int x = -2048; x < -1792; ++x) {
            const auto &cell = combined.at({x, z});
            out << cell.rawHeight() << cell.water << terrainOrdinal(cell.terrain) << cell.resourceLevel;
        }
    }
    return bytes;
}

QByteArray heightBrushSnapshot(int stages = 1) {
    Document document;
    document.replace(generateUpstreamTerrain("Parity", QRect(-1, 0, 1, 1), -567,
        {.shape = Shape::Flat, .baseHeight = 68, .beaches = false}));
    Brush brush;
    brush.radius = 17;
    brush.strength = 55;
    document.beginStroke(brush, {-68, 51}, false);
    document.moveStroke({-64, 55}, 0.6f);
    document.tickStroke();
    document.moveStroke({-60, 53});
    document.tickStroke();
    document.endStroke();
    brush.shape = BrushShape::Hard;
    brush.radius = 11;
    brush.strength = 73;
    document.applyBrush(brush, {-66, 59}, true);
    brush.shape = BrushShape::Square;
    brush.radius = 23;
    brush.strength = 95;
    document.applyBrush(brush, {-120, 4}, true, 0.54f);
    if (stages >= 2) {
        brush.tool = Tool::Smooth;
        brush.shape = BrushShape::Soft;
        brush.radius = 21;
        brush.strength = 82;
        document.beginStroke(brush, {-111, 7}, false, 0.87f);
        document.moveStroke({-67, 55});
        document.tickStroke();
        document.endStroke();
        brush.tool = Tool::Flatten;
        brush.radius = 14;
        brush.strength = 73;
        document.beginStroke(brush, {-62, 54}, false);
        document.moveStroke({-59, 57}, 0.62f);
        document.tickStroke();
        document.endStroke();
    }
    if (stages >= 3) {
        brush.tool = Tool::Erode;
        brush.radius = 16;
        brush.strength = 82;
        document.beginStroke(brush, {-64, 53}, false);
        document.moveStroke({-120, 10}, 0.6f);
        document.tickStroke();
        document.endStroke();
    }
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (const auto &cell : document.world().cells) { out << cell.rawHeight(); }
    return bytes;
}

QByteArray fluidBrushesSnapshot() {
    Document document;
    auto world = generateUpstreamTerrain("Parity", QRect(-1, 0, 1, 1), -567,
        {.shape = Shape::Flat, .baseHeight = 68, .beaches = false});
    for (int x = -103; x < -88; ++x) {
        for (int z = 75; z < 90; ++z) { world.at({x, z}).height = 60; }
    }
    document.replace(std::move(world));
    Brush brush;
    brush.tool = Tool::Flood;
    document.applyBrush(brush, {-97, 81});
    document.applyBrush(brush, {-97, 81});
    brush.floodWithLava = true;
    document.applyBrush(brush, {-96, 81});
    document.applyBrush(brush, {-96, 81}, true);
    brush.tool = Tool::Drain;
    brush.radius = 9;
    brush.strength = 54;
    document.applyBrush(brush, {-97, 82});
    document.applyBrush(brush, {-92, 82}, true);
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (const auto &cell : document.world().cells) { out << cell.water << quint8(hasLayer(cell, Layer::Lava)); }
    return bytes;
}

QByteArray paintedLayerSnapshot() {
    Document document;
    document.replace(generateUpstreamTerrain("Parity", QRect(-1, 0, 2, 1), -567,
        {.shape = Shape::Flat, .baseHeight = 68, .beaches = false}));
    constexpr Layer painted[]{Layer::Resources, Layer::Caverns, Layer::Chasms};
    for (int i = 0; i < 3; ++i) {
        Brush brush{.tool = Tool::Layer, .shape = BrushShape(2 * i), .radius = 25, .strength = 72 + 7 * i, .layer = painted[i]};
        document.applyBrush(brush, {-36, 45}, false, 0.81f);
        document.applyBrush(brush, {-5, 58});
        brush.strength = 35;
        document.applyBrush(brush, {-7, 59}, false, 0.71f);
        brush.radius = 12;
        document.applyBrush(brush, {-32, 46}, true, 0.72f);
        document.applyBrush(brush, {2, 57}, true, 0.96f);
    }
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (const auto &cell : document.world().cells) { out << cell.resourceLevel << cell.cavernLevel << cell.chasmLevel; }
    return bytes;
}

QByteArray filteredBrushSnapshot() {
    auto world = generateUpstreamTerrain("Parity", QRect(-1, 0, 1, 1), -567,
        {.shape = Shape::Flat, .baseHeight = 68, .beaches = false});
    for (int z = 0; z < 128; ++z) {
        for (int x = 0; x < 128; ++x) {
            auto &cell = world.at({x - 128, z});
            cell.height = 67 + (x * 7 % 25 - z * 11 % 21) * 0.5f;
            cell.terrain = (x / 7 + z / 5) % 3 == 0 ? Terrain::Sand : Terrain::Grass;
            if ((x + z) % 11 == 0) { cell.layers |= quint8(Layer::Frost); }
        }
    }
    Document document;
    document.replace(std::move(world));
    const Brush raise{.radius = 22, .strength = 82, .minHeight = 63, .maxHeight = 72,
        .featherElevation = true, .slopeDegrees = 28, .onlyOn = Terrain::Grass, .exceptOn = Layer::Frost};
    document.applyBrush(raise, {-63, 56}, false, 0.89f);
    const Brush lower{.shape = BrushShape::Square, .radius = 17, .strength = 41, .minHeight = 65, .maxHeight = 70,
        .outsideElevation = true, .slopeDegrees = 38, .slopeAbove = false};
    document.applyBrush(lower, {-64, 46}, true);
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (const auto &cell : document.world().cells) { out << cell.rawHeight(); }
    return bytes;
}

QByteArray customFilteredBrushSnapshot() {
    auto world = generateUpstreamTerrain("Parity", QRect(-1, 0, 1, 1), -567,
        {.shape = Shape::Flat, .baseHeight = 68, .beaches = false});
    auto &cover = world.groundCover["filter-cover"];
    cover.painted.resize(world.cells.size());
    auto &pockets = world.undergroundPockets["filter-pockets"];
    pockets.terrain = Terrain::Stone;
    for (int z = 0; z < 128; ++z) {
        for (int x = 0; x < 128; ++x) {
            const QPoint point(x - 128, z);
            auto &cell = world.at(point);
            cell.height = 68 + (x % 9 - z % 11) * 0.125f;
            cover.painted.setBit(world.index(point), (x ^ z) % 3 != 0);
            world.setPocketIntensity(pockets, point, (x + 2 * z) % 7 == 0 ? 1 + x % 15 : 0);
            cell.annotation = (x * 3 + z) % 11 == 0 ? 14 : 0;
        }
    }
    Document document;
    document.replace(std::move(world));
    const CustomLayerTarget coverFilter{CustomLayerTarget::Type::GroundCover, "filter-cover"};
    const CustomLayerTarget pocketFilter{CustomLayerTarget::Type::UndergroundPockets, "filter-pockets"};
    document.applyBrush({.shape = BrushShape::Square, .radius = 16, .strength = 82, .onlyOn = coverFilter, .exceptOn = pocketFilter},
                        {-68, 51}, false, 0.89f);
    document.applyBrush({.shape = BrushShape::Square, .radius = 16, .strength = 61, .onlyOn = pocketFilter, .exceptOn = Layer::Annotations},
                        {-62, 55}, true, 0.73f);
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (const auto &cell : document.world().cells) { out << cell.rawHeight(); }
    return bytes;
}

QByteArray riverSnapshot() {
    Document document;
    auto world = generateUpstreamTerrain("Parity", QRect(-1, 0, 1, 1), -567,
        {.shape = Shape::Flat, .baseHeight = 68, .beaches = false});
    for (int z = 0; z < 128; ++z) {
        for (int x = 0; x < 128; ++x) {
            auto &cell = world.at({x - 128, z});
            cell.height = 73 + (x % 13 - z % 11) * 0.125f;
        }
    }
    world.at({-97, 40}).height = 56;
    world.at({-97, 40}).water = 68;
    world.at({-44, 85}).height = 49;
    world.at({-44, 85}).water = 70;
    world.at({-44, 85}).layers |= quint8(Layer::Lava);
    world.at({-70, 48}).height = 65;
    document.replace(world);
    Brush brush{.tool = Tool::River, .radius = 14};
    document.beginStroke(brush, {-97, 40}, false);
    document.moveStroke({-89, 44}, 0.63f);
    document.tickStroke();
    document.moveStroke({-80, 48});
    document.tickStroke();
    document.endStroke();
    if (document.world().at({-80, 48}).water != 65) { throw std::runtime_error("A low bank did not lower the river."); }
    document.history().undo();
    if (document.world().cells != world.cells) { throw std::runtime_error("Undo did not restore the terrain under the river."); }
    document.history().redo();
    brush.shape = BrushShape::LinearSquare;
    brush.radius = 11;
    document.beginStroke(brush, {-44, 85}, false);
    document.moveStroke({-38, 84});
    document.tickStroke();
    document.endStroke();
    document.applyBrush(brush, {-114, 111});
    if (document.history().count() != 2) { throw std::runtime_error("A river started on dry terrain."); }
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (const auto &cell : document.world().cells) {
        out << cell.rawHeight() << cell.water << terrainOrdinal(cell.terrain) << quint8(hasLayer(cell, Layer::Lava));
    }
    return bytes;
}

QByteArray paintFillSnapshot() {
    Document document;
    auto world = generateUpstreamTerrain("Parity", QRect(-1, 0, 1, 1), -567,
        {.shape = Shape::Flat, .baseHeight = 68, .beaches = false});
    for (int z = 0; z < 128; ++z) {
        for (int x = 0; x < 128; ++x) {
            auto &cell = world.at({x - 128, z});
            cell.height = 74;
            cell.terrain = Terrain::Stone;
            cell.resourceLevel = 15;
            if (z >= 18 && z < 36 && x >= 12 && x < 31 && (x != 20 || z != 24)) { cell.terrain = Terrain::Grass; }
            if (z >= 45 && z < 53 && x >= 45 && x < 57) {
                cell.biome = Biome::Badlands;
                cell.biomeExplicit = true;
            }
            if (z >= 31 && z < 39 && x >= 70 && x < 83) { cell.resourceLevel = (x + z) % 12; }
            if (z >= 62 && z < 69 && x >= 50 && x < 71) { cell.annotation = 4; }
            if (z >= 80 && z < 90 && x >= 30 && x < 43) { cell.height = (x + z) % 4 == 0 ? 57 : 58; }
        }
    }
    world.at({-93, 83}).height = 59;
    document.replace(world);
    Brush brush{.tool = Tool::Paint, .strength = 60, .terrain = Terrain::Sandstone, .fillMode = FillMode::Paint};
    document.applyBrush(brush, {-104, 27});
    brush.tool = Tool::Biome;
    brush.biome = Biome::Desert;
    document.applyBrush(brush, {-78, 48});
    brush.tool = Tool::Layer;
    brush.layer = Layer::Resources;
    document.applyBrush(brush, {-55, 35});
    brush.layer = Layer::Annotations;
    document.applyBrush(brush, {-68, 64});
    const auto prior = document.world().cells;
    brush.fillMode = FillMode::RaiseAndTheme;
    document.applyBrush(brush, {-96, 83});
    if (document.history().count() != 5) { throw std::runtime_error("Each fill should create one undo operation."); }
    document.history().undo();
    if (document.world().cells != prior) { throw std::runtime_error("Undo did not restore the raised area and its theme."); }
    document.history().redo();
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (const auto &cell : document.world().cells) {
        out << cell.rawHeight() << terrainOrdinal(cell.terrain)
            << quint8(cell.biomeExplicit ? JavaBiomeIds[int(cell.biome)] : 255) << cell.resourceLevel << cell.annotation;
    }
    return bytes;
}

// The Pencil and Spray Paint, matching the end of reference/BrushReference.java (Math.random seeded with 4711).
QByteArray pencilSpraySnapshot() {
    auto world = generateUpstreamTerrain("Parity", QRect(-1, 0, 1, 1), -567,
        {.shape = Shape::Flat, .baseHeight = 68, .beaches = false});
    for (auto &cell : world.cells) {
        cell.height = 66;
        cell.terrain = Terrain::Grass;
        cell.biomeExplicit = false;
        cell.annotation = 0;
        cell.layers = 0;
    }
    Document document;
    document.replace(std::move(world));
    document.setPaintSeed(4711);
    const auto line = [&](const Brush &brush, QPoint from, QPoint to) {
        document.beginStroke(brush, from, false);
        document.moveStroke(to);
        document.endStroke();
    };
    Brush sand{.tool = Tool::Paint, .shape = BrushShape::Soft, .radius = 6, .strength = 70, .terrain = Terrain::Sandstone, .pencil = true};
    line(sand, {-100, 20}, {-80, 34});
    line(Brush{.tool = Tool::Layer, .shape = BrushShape::LinearSquare, .radius = 3, .strength = 100, .layer = Layer::Frost, .pencil = true},
         {-110, 50}, {-70, 57});
    line(Brush{.tool = Tool::Biome, .shape = BrushShape::Hard, .radius = 0, .strength = 100, .biome = Biome::Desert, .pencil = true},
         {-20, 5}, {-10, 30});
    document.applyBrush(sand, {-90, 27}, true);
    const Brush gravel{.tool = Tool::Paint, .shape = BrushShape::LinearCircle, .radius = 10, .strength = 60, .terrain = Terrain::Gravel};
    document.applyBrush(gravel, {-60, 90}, false, 0.8f);
    document.applyBrush(gravel, {-55, 94}, false, 1.0f);
    const Brush frost{.tool = Tool::Layer, .shape = BrushShape::Soft, .radius = 9, .strength = 50, .layer = Layer::Frost};
    document.applyBrush(frost, {-30, 100}, false, 1.0f);
    document.applyBrush(frost, {-26, 104}, false, 0.9f);
    document.applyBrush(frost, {-30, 100}, true, 0.7f);
    document.applyBrush(Brush{.tool = Tool::Biome, .shape = BrushShape::LinearCircle, .radius = 10, .strength = 60, .biome = Biome::Swamp},
                        {-50, 110});
    document.applyBrush(Brush{.tool = Tool::Layer, .shape = BrushShape::Soft, .radius = 9, .strength = 50, .layer = Layer::Annotations,
                              .annotation = 9}, {-100, 110});
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (const auto &cell : document.world().cells) {
        out << terrainOrdinal(cell.terrain) << quint8(cell.biomeExplicit ? JavaBiomeIds[int(cell.biome)] : 255) << cell.annotation
            << quint8(hasLayer(cell, Layer::Frost));
    }
    return bytes;
}

QByteArray sculptSnapshot(bool mountains) {
    auto world = generateUpstreamTerrain("Parity", QRect(-1, 0, 1, 1), -567,
        {.shape = Shape::Flat, .baseHeight = 68, .beaches = false});
    for (int z = 0; z < 128; ++z) {
        for (int x = 0; x < 128; ++x) { world.at({x - 128, z}).height = 68 + (x % 9 - z % 11) * 0.125f; }
    }
    Document document;
    document.replace(std::move(world));
    Brush brush;
    for (int i = 0; i < int(BrushShape::Count); ++i) {
        brush.shape = BrushShape(i);
        brush.radius = 14 + i % 4;
        brush.strength = 40 + 4 * i;
        document.applyBrush(brush, {-112.0 + (i % 4) * 24, 22.0 + (i / 4) * 33}, i % 2 == 1, 0.83f);
    }
    if (mountains) {
        brush.tool = Tool::Ridge;
        brush.shape = BrushShape::PlateauCircle;
        brush.radius = 31;
        brush.strength = 94;
        document.applyBrush(brush, {-72, 58});
        document.applyBrush(brush, {-73, 60});
        document.applyBrush(brush, {-85, 59}, true, 0.64f);
        brush.tool = Tool::Pyramid;
        for (int i = 0; i < 7; ++i) { document.applyBrush(brush, {-71, 57}); }
        brush.tool = Tool::RotatedPyramid;
        for (int i = 0; i < 12; ++i) { document.applyBrush(brush, {-82, 61}); }
    }
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (const auto &cell : document.world().cells) {
        out << cell.rawHeight();
        if (mountains) { out << terrainOrdinal(cell.terrain); }
    }
    return bytes;
}

QByteArray selectionSnapshot(const QString &source, bool copy = false) {
    Document document;
    document.replace(generateUpstreamTerrain("Selection", QRect(-1, 0, 2, 1), -567,
        {.shape = Shape::Flat, .baseHeight = 68, .beaches = false}));
    Brush brush{.tool = Tool::Select, .shape = BrushShape::Square, .radius = 22};
    document.applyBrush(brush, {-64, 50});
    brush.shape = BrushShape::Hard;
    brush.radius = 8;
    document.applyBrush(brush, {-58, 51}, true);
    if (!source.isEmpty()) {
        const auto java = readLegacyWorld(source).world;
        if (java.bounds != document.world().bounds ||
            !std::equal(java.cells.cbegin(), java.cells.cend(), document.world().cells.cbegin(),
                        [](const Cell &left, const Cell &right) { return left.selected == right.selected; })) {
            throw std::runtime_error("Java selection layers imported with different coordinates from the native brush.");
        }
    }
    const auto maskedOut = QPoint(-58, 51);
    if (document.world().at(maskedOut).selected) { throw std::runtime_error("The selection brush did not remove the center."); }
    document.history().undo();
    if (!document.world().at(maskedOut).selected) { throw std::runtime_error("Undo did not restore the selection."); }
    document.history().redo();
    document.setSelection(true);
    if (!document.world().at(maskedOut).selected) { throw std::runtime_error("Select all left unselected columns."); }
    document.history().undo();
    document.setSelection(false);
    if (document.world().at({-80, 50}).selected) { throw std::runtime_error("Clear selection left selected columns."); }
    document.history().undo();
    QTemporaryDir directory;
    if (!directory.isValid()) { throw std::runtime_error("Could not create a workspace for the selection fixture."); }
    const auto path = directory.filePath("selection.wpnative");
    writeWorkspace(document.project(), path);
    document.replace(readWorkspace(path));
    brush = Brush{.tool = Tool::Raise, .shape = BrushShape::Square, .radius = 24, .strength = 70,
                  .selection = SelectionFilter::Inside};
    document.applyBrush(brush, {-65, 50});
    brush.selection = SelectionFilter::Outside;
    document.applyBrush(brush, {-65, 50}, true);
    if (copy) {
        auto world = document.world();
        for (int z = 0; z < 128; ++z) {
            for (int x = 0; x < 128; ++x) {
                auto &cell = world.at({x - 128, z});
                cell.terrain = (x + z) % 4 == 0 ? Terrain::Sandstone : Terrain::Grass;
                cell.water = 63 + (x * 3 + z) % 9;
                cell.layers = quint8((x + z * 3) % 13 == 0 ? Layer::Lava : Layer{}) |
                              quint8((x + z) % 11 == 0 ? Layer::Frost : Layer{});
                cell.resourceLevel = (x * 7 + z * 5) % 16;
                cell.biomeExplicit = (x + z) % 8 == 0;
                cell.biome = cell.biomeExplicit ? Biome::Forest : Biome::Plains;
            }
        }
        document.replace(world);
        document.copySelection({-77, 35});
        document.history().undo();
        if (document.world().cells != world.cells) { throw std::runtime_error("Copy selection was not undone as one operation."); }
        document.history().redo();
    }
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    for (int z = 0; z < 128; ++z) {
        for (int x = -128; x < 0; ++x) {
            const auto &cell = document.world().at({x, z});
            if (copy) {
                out << cell.rawHeight() << terrainOrdinal(cell.terrain) << cell.water
                    << quint8(hasLayer(cell, Layer::Lava)) << quint8(hasLayer(cell, Layer::Frost))
                    << cell.resourceLevel << quint8(cell.biomeExplicit ? 4 : 255);
            } else {
                out << quint8(cell.selected) << cell.rawHeight();
            }
        }
    }
    return bytes;
}

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    struct Test {
        const char *name;
        QPoint tile;
        qint64 seed;
        TileFactorySettings settings;
        const char *sha256;
    };
    const Test tests[]{
        {"flat.bin", {0, 0}, 123, {.shape = Shape::Flat},
            "a59689a1a62e0ab98158c0a375bb238e2ddeff43d4b2a3ee2a39f6115920b4e6"},
        {"beach.bin", {-1, 0}, -453, {.shape = Shape::Flat, .baseHeight = 61, .floodWithLava = true},
            "90c53d0f86f121e2ec3997431d00b8d83c30ffbddf0a99a7193434889ce32c76"},
        {"noise.bin", {-3, 5}, 82763, {},
            "43dfe54fe0d119a469a3b6df4ce25e3e3722464579a0810f352cd19318acca02"},
        {"noise-scaled.bin", {2, -2}, -193476234, {.baseHeight = 51, .waterLevel = 60, .range = 46.25f, .scale = 0.875},
            "fa196c24dd2b1f08f477089723391ee184d95a438e1f0b0ce11c1422dbf5200e"},
        {"alpine.bin", {3, 0}, 12598, {.baseHeight = 206, .range = 32, .scale = 0.75, .beaches = false,
                                       .themeRandomSeed = 156},
            "65cec71c50c8746833820819d04bcb914292a73148f28a26eaf4b3b875572815"},
        {"slopes.bin", {-1, -3}, -654560, {.baseHeight = 129, .range = 45, .scale = 0.9, .beaches = false},
            "571a9b415aeda44fb90ccfd33adb847c7aecc2de348b9e9b262af40cf082682e"},
    };
    int failures = 0;
    const auto check = [&](const char *name, const char *sha256, const QByteArray &actual, int bytesPerColumn) {
        const auto hash = QCryptographicHash::hash(actual, QCryptographicHash::Sha256).toHex();
        if (hash != sha256) {
            ++failures;
            std::cerr << name << " expected " << sha256 << ", got " << hash.constData() << '\n';
        }
        if (argc > 1) {
            QFile reference(QDir(QString::fromLocal8Bit(argv[1])).filePath(QString::fromLatin1(name)));
            if (!reference.open(QIODevice::ReadOnly)) {
                ++failures;
                std::cerr << "Could not open " << reference.fileName().toStdString() << '\n';
            } else if (const auto expected = reference.readAll(); expected != actual) {
                ++failures;
                const auto mismatch = std::mismatch(expected.cbegin(), expected.cend(), actual.cbegin(), actual.cend());
                const auto offset = mismatch.first - expected.cbegin();
                std::cerr << name << " first differing column " << offset / bytesPerColumn << ", byte " << offset % bytesPerColumn << '\n';
                std::cerr << "Java " << expected.sliced(offset / bytesPerColumn * bytesPerColumn, bytesPerColumn).toHex().constData()
                          << ", C++ " << actual.sliced(offset / bytesPerColumn * bytesPerColumn, bytesPerColumn).toHex().constData() << '\n';
            }
        }
    };
    for (const auto &test : tests) { check(test.name, test.sha256, snapshot(test.tile, test.seed, test.settings), 9); }
    check("master-terrain.bin", "f0dd01bab69d89a0135a10f6c203a338d2bd5ada14e57a26d71bef398bebea4e",
          masterSnapshot(argc > 1 ? QDir(QString::fromLocal8Bit(argv[1])).filePath("master-terrain.world") : QString()), 8);
    check("height-brush.bin", "0d7719d411aa2f508ae37c91a7a2cc76281209b24b5ffd12e2c400d94e7db136",
          heightBrushSnapshot(), 4);
    check("smooth-flatten.bin", "c1546a131f6bc98ceefa67e6148acb95b19f59d71435ea13fae2f9ce9b7c50db",
          heightBrushSnapshot(2), 4);
    check("erosion.bin", "82eb242496d27dd022ce580a90279e6ac2cfd67915ad5e50dd81110f92079f72",
          heightBrushSnapshot(3), 4);
    check("fluid-brushes.bin", "5c7ab646e8d5eed75fc058ecd0bf59f5e2fe7d63586198796e8b64ec18e570f0",
          fluidBrushesSnapshot(), 3);
    check("river-brush.bin", "f50f85fd4230aeb4ce03b55066fd0704739858ccf256000f2db4cea0a0ea2adf",
          riverSnapshot(), 8);
    check("paint-fill.bin", "978d453ba85a68e31b001e1f358f8d35113756ed3221adb9d6bcf29b5236263c",
          paintFillSnapshot(), 8);
    check("pencil-spray.bin", "7283ddff80c0fc6271009b723013b15f6324c3d07abfe6f90300a7145d11cd1a", pencilSpraySnapshot(), 4);
    check("brush-shapes.bin", "9419b45bd94ebc2e4a9e6e65a04cbdb7f78b78009fd6bc40177065f16b144ca0",
          sculptSnapshot(false), 4);
    check("mountain-pyramids.bin", "b295c3faf2aaaba8e8199a5a9874f5d05cb78ed88387de0aa0fd072a5e240a96",
          sculptSnapshot(true), 5);
    check("painted-layers.bin", "3221d1642ae31ae5906c895ccafa460b62609fb4ccb9a4a4b047c1a209b749d9",
          paintedLayerSnapshot(), 3);
    check("filtered-height.bin", "18c2c69da25329deedae3260c52c4cb31e834558b72386983f926790db2b2a2e",
          filteredBrushSnapshot(), 4);
    check("custom-filtered-height.bin", "d1e75df71978102693fcd0530726cbc672cfeef09313e4658be6688df9cf79c6",
          customFilteredBrushSnapshot(), 4);
    check("selected-terrain.bin", "41be802bd3f2df370cd4f6c1fd504465e41bac8ba205c5d3266c539d2a05e119",
          selectionSnapshot(argc > 1 ? QDir(QString::fromLocal8Bit(argv[1])).filePath("selected-terrain.world") : QString()), 5);
    check("copied-selection.bin", "ba140588f850faf36bc055b3cfbee927d6fe1d2cd879760874be5e7c38b66a4f", selectionSnapshot({}, true), 11);
    if (!failures) { std::cout << "Seven terrain fixtures and thirteen brush and selection fixtures match Java byte for byte.\n"; }
    return failures ? 1 : 0;
}
