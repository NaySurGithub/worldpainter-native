#include "editor.h"
#include "session.h"
#include "block_picker.h"
#include "biome_studio_dialog.h"
#include <QListWidget>
#include <QLabel>
#include <QSlider>
#include "mcp_window.h"
#include "relief_view.h"
#include "theme.h"
#include "custom_terrain.h"
#include "java_project.h"
#include "legacy_world.h"

#include <QApplication>
#include <QStandardPaths>
#include <QAction>
#include <QCheckBox>
#include <QSpinBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTest>
#include <QTemporaryDir>
#include <QTimer>
#include <QTableWidget>
#include <QToolButton>
#include <QDockWidget>
#include <QWheelEvent>
#include <cmath>
#include <QUndoView>

namespace {
class DesktopChecks : public QObject {
    Q_OBJECT
private slots:
    void paintUndoAndOpenMcp();
    void referenceImage();
    void dropProject();
    void authorCustomTerrain();
    void dropTerrainPresets();
    void paintGroundCover();
    void paintUndergroundPockets();
    void paintCombinedLayer();
    void authorCombinedLayer();
    void dropMixedLayerPresets();
    void paintAnnotations();
    void placeText();
    void paintConnectedFill();
    void editCavePatches();
    void biomeStudio();
    void blockPicker();
    void historyPanel();
    void placeObjectByMouse();
    void autosaveAndRecover();
    void recentProjectsAndShortcuts();
};

void DesktopChecks::paintUndoAndOpenMcp() {
    wp::Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *canvas = editor.findChild<wp::Canvas *>();
    auto *document = editor.findChild<wp::Document *>();
    QVERIFY(canvas);
    QVERIFY(document);
    canvas->fitWorld();
    const QPoint center = canvas->rect().center();
    const auto original = document->world().cells;
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, center);
    QTest::qWait(210);
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, center);
    QCOMPARE(document->history().count(), 1);
    QVERIFY(original != document->world().cells);
    document->history().undo();
    QVERIFY(original == document->world().cells);
    QTest::keyClick(canvas, Qt::Key_4);
    QCOMPARE(canvas->brush().tool, wp::Tool::Flatten);
    QTest::keyClick(canvas, Qt::Key_1);
    const auto imagePath = qEnvironmentVariable("WP_NATIVE_TEST_SCREENSHOT");
    if (!imagePath.isEmpty()) { QVERIFY(editor.grab().save(imagePath)); }
    auto click = [&](const QString &text) {
        for (auto *button : editor.findChildren<QPushButton *>()) {
            if (button->text() == text) { QTest::mouseClick(button, Qt::LeftButton); return true; }
        }
        return false;
    };
    QVERIFY(click("3D"));
    auto *relief = editor.findChild<wp::ReliefView *>();
    QVERIFY(relief && relief->isVisible());
    const auto firstView = relief->grab().toImage();
    QTest::mousePress(relief, Qt::LeftButton, Qt::NoModifier, QPoint(240, 180));
    QTest::mouseMove(relief, QPoint(320, 220));
    QTest::mouseRelease(relief, Qt::LeftButton, Qt::NoModifier, QPoint(320, 220));
    QVERIFY(relief->grab().toImage() != firstView);
    relief->window()->close();
    QVERIFY(click("MCP"));
    auto *connection = editor.findChild<wp::McpWindow *>();
    QVERIFY(connection && connection->isVisible());
}

void DesktopChecks::paintConnectedFill() {
    using namespace wp;
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *canvas = editor.findChild<Canvas *>();
    auto *document = editor.findChild<Document *>();
    auto *paintMode = editor.findChild<QComboBox *>("PaintMode");
    QVERIFY(canvas && document && paintMode);
    QVERIFY(!paintMode->isVisible());
    auto world = generate("Fill area", QRect(0, 0, 80, 80), 123, 62, Landscape::Flat);
    for (auto &cell : world.cells) { cell.terrain = Terrain::Stone; }
    for (int z = 29; z <= 49; ++z) {
        for (int x = 29; x <= 49; ++x) { world.at({x, z}).terrain = Terrain::Grass; }
    }
    const auto original = world.cells;
    document->replace(std::move(world));
    canvas->fitWorld();
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_B);
    QCOMPARE(canvas->brush().tool, Tool::Paint);
    QVERIFY(paintMode->isVisible());
    paintMode->setCurrentIndex(paintMode->findText("Fill connected area"));
    canvas->brush().terrain = Terrain::Sandstone;
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, canvas->rect().center());
    QCOMPARE(document->world().at({29, 29}).terrain, Terrain::Sandstone);
    QCOMPARE(document->world().at({49, 49}).terrain, Terrain::Sandstone);
    QCOMPARE(document->world().at({28, 29}).terrain, Terrain::Stone);
    QCOMPARE(document->history().count(), 1);
    document->history().undo();
    QVERIFY(document->world().cells == original);
}

void DesktopChecks::referenceImage() {
    using namespace wp;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto imagePath = directory.filePath("reference.png");
    QImage overlay(64, 64, QImage::Format_RGB32);
    const QColor magenta(210, 30, 190);
    overlay.fill(magenta);
    QVERIFY(overlay.save(imagePath));
    Document document;
    Canvas canvas(document);
    canvas.resize(500, 450);
    canvas.show();
    document.replace(generate("Reference", {0, 0, 64, 64}, 123, 62, Landscape::Flat));
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));
    const auto cells = document.world().cells;
    const auto sample = [&] {
        const auto image = canvas.grab();
        return image.toImage().pixelColor((canvas.rect().center() - QPoint(47, 47)) * image.devicePixelRatio());
    };
    const auto without = sample();
    document.setOverlays({{imagePath, {0, 0}, 1, 1}}, true);
    QCOMPARE(sample(), magenta);
    QCOMPARE(document.world().cells, cells);
    const auto projectPath = directory.filePath("reference.wpnative");
    writeWorkspace(document.project(), projectPath);
    QCOMPARE(readProject(projectPath).overlays, document.world().overlays);
    document.setOverlays(document.world().overlays, false);
    QCOMPARE(sample(), without);
    document.history().undo();
    QCOMPARE(sample(), magenta);
}

void DesktopChecks::dropProject() {
    using namespace wp;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("Dropped map.wpnative");
    writeProject(generate("Dropped map", {0, 0, 64, 64}, 9, 62, Landscape::Flat), path);
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    QDragEnterEvent enter(QPoint(300, 240), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&editor, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(QPointF(300, 240), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&editor, &drop);
    QVERIFY(drop.isAccepted());
    QCOMPARE(editor.findChild<Document *>()->world().name, QStringLiteral("Dropped map"));
}

void DesktopChecks::authorCustomTerrain() {
    using namespace wp;
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *action = editor.findChild<QAction *>("CustomTerrainAction");
    auto *document = editor.findChild<Document *>();
    auto *canvas = editor.findChild<Canvas *>();
    QVERIFY(action && document && canvas);

    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &editor, [] {
        while (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) { dialog->reject(); }
    });
    watchdog.start(3000);
    QTimer::singleShot(0, &editor, [&] {
        auto *picker = editor.findChild<QDialog *>("CustomTerrainPicker");
        QVERIFY(picker);
        picker->accept();
        QTimer::singleShot(0, &editor, [&] {
            auto *dialog = editor.findChild<QDialog *>("CustomTerrainDialog");
            QVERIFY(dialog);
            dialog->findChild<QLineEdit *>("CustomTerrainName")->setText("Timber");
            auto *rows = dialog->findChild<QTableWidget *>("CustomTerrainRows");
            rows->item(0, 0)->setText("minecraft:oak_log");
            rows->item(0, 1)->setText("axis=x");
            dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
        });
    });
    action->trigger();
    const auto slot = Terrain::CustomFirst;
    QCOMPARE(document->world().terrainName(slot), QStringLiteral("Timber"));
    QCOMPARE(document->world().customTerrain.value(slot).rows.front().material.properties.value("axis"), QStringLiteral("x"));
    QCOMPARE(canvas->brush().tool, Tool::Paint);
    QCOMPARE(canvas->brush().terrain, slot);
    const auto point = document->world().spawn;
    auto brush = canvas->brush();
    brush.shape = BrushShape::Square;
    brush.radius = 1;
    brush.strength = 100;
    document->applyBrush(brush, point);
    QCOMPARE(document->world().at(point).terrain, slot);
    QVERIFY(document->usesTerrain(slot));
    document->history().undo();
    document->history().undo();
    QVERIFY(!document->world().customTerrain.contains(slot));
    document->history().redo();
    QCOMPARE(document->world().terrainName(slot), QStringLiteral("Timber"));
}

void DesktopChecks::dropTerrainPresets() {
    using namespace wp;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto first = directory.filePath("timber.terrain");
    const auto second = directory.filePath("gravel.terrain");
    writeJavaTerrainPreset(CustomTerrain{.name = "Timber", .rows = {{legacyTerrainMaterial(17, 4)}}}, first);
    writeJavaTerrainPreset(CustomTerrain{.name = "Gravel", .rows = {{legacyTerrainMaterial(13, 0)}}}, second);
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *document = editor.findChild<Document *>();
    QVERIFY(document);
    const auto project = document->world().name;
    QVERIFY(editor.open(first));
    QCOMPARE(document->world().name, project);
    QCOMPARE(document->world().customTerrain.size(), 1);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(first), QUrl::fromLocalFile(second)});
    QDragEnterEvent enter(QPoint(300, 240), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&editor, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(QPointF(300, 240), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&editor, &drop);
    QVERIFY(drop.isAccepted());
    QCOMPARE(document->world().name, project);
    QCOMPARE(document->world().customTerrain.size(), 3);
    QCOMPARE(document->history().count(), 2);
    document->history().undo();
    QCOMPARE(document->world().customTerrain.size(), 1);
    QCOMPARE(document->world().terrainName(Terrain::CustomFirst), QStringLiteral("Timber"));
}
void DesktopChecks::paintGroundCover() {
    using namespace wp;
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *canvas = editor.findChild<Canvas *>();
    auto *document = editor.findChild<Document *>();
    auto *layers = editor.findChild<QComboBox *>("PaintLayers");
    auto *action = editor.findChild<QAction *>("GroundCoverAction");
    QVERIFY(canvas && document && layers && action);
    document->replace(generate("Ground Cover", {0, 0, 64, 64}, 9, 62, Landscape::Flat));
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &editor, [] {
        while (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) { dialog->reject(); }
    });
    watchdog.start(3000);
    QTimer::singleShot(0, &editor, [&] {
        auto *picker = editor.findChild<QDialog *>("GroundCoverPicker");
        QVERIFY(picker);
        picker->accept();
        QTimer::singleShot(0, &editor, [&] {
            auto *dialog = editor.findChild<QDialog *>("GroundCoverDialog");
            QVERIFY(dialog);
            dialog->findChild<QLineEdit *>("GroundCoverName")->setText("Gravel surface");
            dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
        });
    });
    action->trigger();
    QCOMPARE(document->world().groundCover.size(), 1);
    const auto id = document->world().groundCover.cbegin().key();
    const auto settings = document->world().groundCover.cbegin()->settings;
    canvas->fitWorld();
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_L);
    QCOMPARE(canvas->brush().tool, Tool::Layer);
    const int custom = layers->findText("Gravel surface");
    QVERIFY(custom >= 0);
    layers->setCurrentIndex(custom);
    QCOMPARE(canvas->brush().groundCover, id);
    canvas->brush().strength = 100;
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, canvas->rect().center());
    QVERIFY(document->world().groundCover.constFind(id)->painted.count(true) > 0);
    document->history().undo();
    QVERIFY(document->world().groundCover.constFind(id)->painted.isEmpty());
    document->history().undo();
    QVERIFY(document->world().groundCover.isEmpty());
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto preset = directory.filePath("gravel.layer");
    writeJavaGroundCoverPreset(id, settings, preset);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(preset)});
    QDragEnterEvent enter(QPoint(300, 240), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&editor, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(QPointF(300, 240), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&editor, &drop);
    QVERIFY(drop.isAccepted());
    QVERIFY(document->world().groundCover.contains(id));
    QCOMPARE(document->world().groundCover.constFind(id)->settings, settings);
}

void DesktopChecks::paintUndergroundPockets() {
    using namespace wp;
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *canvas = editor.findChild<Canvas *>();
    auto *document = editor.findChild<Document *>();
    auto *layers = editor.findChild<QComboBox *>("PaintLayers");
    auto *action = editor.findChild<QAction *>("UndergroundPocketsAction");
    QVERIFY(canvas && document && layers && action);
    document->replace(generate("Ore field", {0, 0, 64, 64}, 9, 62, Landscape::Flat));
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &editor, [] {
        while (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) { dialog->reject(); }
    });
    watchdog.start(3000);
    QTimer::singleShot(0, &editor, [&] {
        auto *picker = editor.findChild<QDialog *>("UndergroundPocketsPicker");
        QVERIFY(picker);
        picker->accept();
        QTimer::singleShot(0, &editor, [&] {
            auto *dialog = editor.findChild<QDialog *>("UndergroundPocketsDialog");
            QVERIFY(dialog);
            dialog->findChild<QLineEdit *>("UndergroundPocketsName")->setText("Ore deposit");
            dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
        });
    });
    action->trigger();
    QCOMPARE(document->world().undergroundPockets.size(), 1);
    const auto id = document->world().undergroundPockets.cbegin().key();
    canvas->fitWorld();
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_L);
    QCOMPARE(canvas->brush().tool, Tool::Layer);
    const int custom = layers->findText("Ore deposit");
    QVERIFY(custom >= 0);
    layers->setCurrentIndex(custom);
    QCOMPARE(canvas->brush().undergroundPockets, id);
    canvas->brush().strength = 100;
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, canvas->rect().center());
    QVERIFY(!document->world().undergroundPockets.constFind(id)->painted.isEmpty());
    document->history().undo();
    QVERIFY(document->world().undergroundPockets.constFind(id)->painted.isEmpty());
    document->history().undo();
    QVERIFY(document->world().undergroundPockets.isEmpty());
}

void DesktopChecks::paintCombinedLayer() {
    using namespace wp;
    const auto fixture = QFINDTESTDATA("fixtures/combined-layers.world");
    QVERIFY(!fixture.isEmpty());
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *canvas = editor.findChild<Canvas *>();
    auto *document = editor.findChild<Document *>();
    auto *layers = editor.findChild<QComboBox *>("PaintLayers");
    QVERIFY(canvas && document && layers);
    document->replace(readLegacyWorld(fixture).project());
    canvas->fitWorld();
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_L);
    const int row = layers->findText("Badlands mix");
    QVERIFY(row >= 0);
    layers->setCurrentIndex(row);
    QCOMPARE(canvas->brush().combinedLayer, QStringLiteral("Reference combined outer"));
    QVERIFY(canvas->brush().groundCover.isEmpty() && canvas->brush().undergroundPockets.isEmpty());
    const auto original = document->world().combinedLayers;
    canvas->brush().strength = 100;
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, canvas->rect().center());
    QVERIFY(document->world().combinedLayers.value("Reference combined outer") != original.value("Reference combined outer"));
    document->history().undo();
    QCOMPARE(document->world().combinedLayers, original);
}

void DesktopChecks::authorCombinedLayer() {
    using namespace wp;
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *document = editor.findChild<Document *>();
    auto *action = editor.findChild<QAction *>("CombinedLayersAction");
    QVERIFY(document && action);
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &editor, [] {
        while (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) { dialog->reject(); }
    });
    watchdog.start(3000);
    QTimer::singleShot(0, &editor, [&] {
        auto *picker = editor.findChild<QDialog *>("CombinedLayerPicker");
        QVERIFY(picker);
        picker->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        QTimer::singleShot(0, &editor, [&] {
            auto *settings = editor.findChild<QDialog *>("CombinedLayerSettings");
            QVERIFY(settings);
            settings->findChild<QLineEdit *>("CombinedLayerName")->setText("Frosted caverns");
            auto *component = settings->findChild<QComboBox *>("CombinedComponentPicker");
            auto *add = settings->findChild<QPushButton *>("AddCombinedComponent");
            QVERIFY(component && add);
            component->setCurrentIndex(component->findData(QStringLiteral("Frost")));
            add->click();
            component->setCurrentIndex(component->findData(QStringLiteral("Caverns")));
            add->click();
            auto *table = settings->findChild<QTableWidget *>("CombinedLayerComponents");
            QVERIFY(table);
            auto *weight = qobject_cast<QDoubleSpinBox *>(table->cellWidget(1, 1));
            QVERIFY(weight);
            weight->setValue(84);
            settings->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
        });
    });
    action->trigger();
    QCOMPARE(document->world().combinedLayers.size(), 1);
    const auto &layer = document->world().combinedLayers.cbegin().value();
    QCOMPARE(layer.name, QStringLiteral("Frosted caverns"));
    QCOMPARE(layer.components.size(), 2);
    QCOMPARE(layer.components.at(0).id, QStringLiteral("Frost"));
    QCOMPARE(layer.components.at(1).factor, 0.84f);
    document->history().undo();
    QVERIFY(document->world().combinedLayers.isEmpty());
}

void DesktopChecks::dropMixedLayerPresets() {
    using namespace wp;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto cover = directory.filePath("surface.layer");
    const auto pocket = directory.filePath("deposit.layer");
    const GroundCoverSettings groundCover{.name = "Gravel surface",
        .material = {.name = "Gravel", .rows = {{legacyTerrainMaterial(13, 0), 3}},
                     .identity = QUuid("{91310dd5-4e88-40d1-ae8a-45b8094420ee}")}};
    writeJavaGroundCoverPreset("surface-id", groundCover, cover);
    writeJavaUndergroundPocketsPreset("deposit-id", UndergroundPockets{.name = "Coal seam", .terrain = Terrain::Stone}, pocket);
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(cover), QUrl::fromLocalFile(pocket)});
    QDragEnterEvent enter(QPoint(300, 240), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&editor, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(QPointF(300, 240), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&editor, &drop);
    QVERIFY(drop.isAccepted());
    auto *document = editor.findChild<Document *>();
    QVERIFY(document);
    QVERIFY(document->world().groundCover.contains("surface-id"));
    QVERIFY(document->world().undergroundPockets.contains("deposit-id"));
    QCOMPARE(document->world().groundCover.constFind("surface-id")->settings, groundCover);
    QCOMPARE(document->world().undergroundPockets.constFind("deposit-id")->name, QStringLiteral("Coal seam"));
    QCOMPARE(document->history().count(), 1);
    auto *filters = editor.findChild<QPushButton *>("BrushFiltersButton");
    auto *canvas = editor.findChild<Canvas *>();
    QVERIFY(filters && canvas);
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &editor, [] {
        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) { dialog->reject(); }
    });
    watchdog.start(3000);
    QTimer::singleShot(0, &editor, [&] {
        auto *dialog = editor.findChild<QDialog *>("BrushFiltersDialog");
        QVERIFY(dialog);
        auto *only = dialog->findChild<QComboBox *>("BrushOnlyOn");
        auto *except = dialog->findChild<QComboBox *>("BrushExceptOn");
        QVERIFY(only && except);
        only->setCurrentIndex(only->findText("Ground Cover · Gravel surface"));
        except->setCurrentIndex(except->findText("Underground Pockets · Coal seam"));
        dialog->accept();
    });
    filters->click();
    QVERIFY(canvas->brush().onlyOn == BrushTarget(CustomLayerTarget{CustomLayerTarget::Type::GroundCover, "surface-id"}));
    QVERIFY(canvas->brush().exceptOn == BrushTarget(CustomLayerTarget{CustomLayerTarget::Type::UndergroundPockets, "deposit-id"}));
    document->history().undo();
    QVERIFY(document->world().groundCover.isEmpty());
    QVERIFY(document->world().undergroundPockets.isEmpty());
}

void DesktopChecks::paintAnnotations() {
    using namespace wp;
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *canvas = editor.findChild<Canvas *>();
    auto *document = editor.findChild<Document *>();
    auto *layers = editor.findChild<QComboBox *>("PaintLayers");
    auto *colors = editor.findChild<QComboBox *>("AnnotationColors");
    QVERIFY(canvas && document && layers && colors);
    document->replace(generate("Notes", {0, 0, 64, 64}, 9, 62, Landscape::Flat));
    canvas->fitWorld();
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_L);
    const int annotations = layers->findText("Annotations");
    QVERIFY(annotations >= 0);
    layers->setCurrentIndex(annotations);
    QVERIFY(colors->isVisible());
    colors->setCurrentIndex(colors->findText("Blue"));
    QCOMPARE(canvas->brush().annotation, 11);
    canvas->brush().strength = 100;
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, canvas->rect().center());
    QVERIFY(std::any_of(document->world().cells.cbegin(), document->world().cells.cend(), [](const auto &cell) { return cell.annotation == 11; }));
    document->history().undo();
    QVERIFY(std::none_of(document->world().cells.cbegin(), document->world().cells.cend(), [](const auto &cell) { return cell.annotation != 0; }));
}

void DesktopChecks::editCavePatches() {
    using namespace wp;
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *document = editor.findChild<Document *>();
    auto *action = editor.findChild<QAction *>("CavePatchesAction");
    QVERIFY(document && action);
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &editor, [] {
        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) { dialog->reject(); }
    });
    watchdog.start(3000);
    QTimer::singleShot(0, &editor, [&] {
        auto *dialog = editor.findChild<QDialog *>("CavePatchesDialog");
        QVERIFY(dialog);
        auto *enabled = dialog->findChild<QCheckBox *>("CavePatchEnabled");
        auto *layer = dialog->findChild<QComboBox *>("CavePatchLayer");
        auto *range = dialog->findChild<QSpinBox *>("CavePatchNoiseRange");
        auto *kind = dialog->findChild<QComboBox *>("CavePatchKind");
        QVERIFY(enabled && layer && range && kind);
        enabled->setChecked(true);
        range->setValue(720);
        layer->setCurrentIndex(1);
        kind->setCurrentIndex(1);
        enabled->setChecked(true);
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    });
    action->trigger();
    watchdog.stop();
    QVERIFY(document->world().cavernSettings && document->world().cavernSettings->dripstone);
    QVERIFY(document->world().chasmSettings && document->world().chasmSettings->lush);
    QCOMPARE(document->world().cavernSettings->dripstone->noise.range, 720);
    QCOMPARE(document->world().chasmSettings->lush->noise.range, 500);
    QCOMPARE(document->history().count(), 1);
    document->history().undo();
    QVERIFY(!document->world().cavernSettings && !document->world().chasmSettings);
}

void DesktopChecks::placeText() {
    using namespace wp;
    Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *canvas = editor.findChild<Canvas *>();
    auto *document = editor.findChild<Document *>();
    auto *action = editor.findChild<QAction *>("PlaceTextAction");
    QVERIFY(canvas && document && action);
    document->replace(generate("Text notes", {0, 0, 128, 128}, 9, 62, Landscape::Flat));
    canvas->fitWorld();
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &editor, [] {
        while (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) { dialog->reject(); }
    });
    const auto prepare = [&](int rotation) {
        watchdog.start(3000);
        QTimer::singleShot(0, &editor, [&, rotation] {
            auto *dialog = editor.findChild<QDialog *>("PlaceTextDialog");
            QVERIFY(dialog);
            dialog->findChild<QPlainTextEdit *>("MapText")->setPlainText("Bay\n3");
            dialog->findChild<QComboBox *>("TextRotation")->setCurrentIndex(rotation);
            dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        });
        action->trigger();
        watchdog.stop();
    };
    const auto mask = [&](bool rotate) {
        QSet<QPoint> points;
        QRect bounds;
        const auto &world = document->world();
        for (int z = world.bounds.top(); z <= world.bounds.bottom(); ++z) {
            for (int x = world.bounds.left(); x <= world.bounds.right(); ++x) {
                if (!world.at({x, z}).annotation) { continue; }
                const QPoint point = rotate ? QPoint(z, -x) : QPoint(x, z);
                points.insert(point);
                bounds |= QRect(point, QSize(1, 1));
            }
        }
        QSet<QPoint> normalized;
        for (const auto point : points) { normalized.insert(point - bounds.topLeft()); }
        return normalized;
    };
    const auto point = canvas->rect().center();
    prepare(0);
    QTest::keyClick(canvas, Qt::Key_Escape);
    QVERIFY(mask(false).isEmpty());
    QCOMPARE(document->history().count(), 0);
    prepare(0);
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, point);
    QCOMPARE(document->history().count(), 1);
    const auto expected = mask(true);
    QVERIFY(!expected.isEmpty());
    document->history().undo();
    QVERIFY(mask(false).isEmpty());
    QVERIFY(!document->world().annotationSettings);
    prepare(1);
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, point);
    QCOMPARE(mask(false), expected);

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("text.world");
    writeJavaProject(document->project(), path, 1700000000000LL);
    const auto reopened = readLegacyWorld(path).world;
    QCOMPARE(reopened.annotationSettings, document->world().annotationSettings);
    QVERIFY(std::equal(reopened.cells.cbegin(), reopened.cells.cend(), document->world().cells.cbegin(), document->world().cells.cend(),
                       [](const auto &a, const auto &b) { return a.annotation == b.annotation; }));
}
} // namespace

void DesktopChecks::blockPicker() {
    // The search matches every word against ids and readable names.
    const auto moss = wp::searchBlocks("moss");
    QVERIFY(!moss.isEmpty());
    for (const auto &choice : moss) { QVERIFY(choice.id.contains("moss")); }
    const auto oakLog = wp::searchBlocks("oak log");
    QVERIFY(std::any_of(oakLog.cbegin(), oakLog.cend(), [](const auto &choice) { return choice.id == "minecraft:oak_log"; }));
    QVERIFY(wp::searchBlocks("no such block anywhere").isEmpty());
    QVERIFY(wp::blockChoices().size() > 500);
    // Typing filters the list and Enter picks the first match.
    QTimer::singleShot(0, [] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        auto *search = dialog->findChild<QLineEdit *>("BlockSearch");
        QVERIFY(search);
        QTest::keyClicks(search, "polished deepslate");
        QTest::keyClick(search, Qt::Key_Return);
    });
    QCOMPARE(wp::pickBlock(nullptr).left(30), QString("minecraft:polished_deepslate").left(30));
}

void DesktopChecks::historyPanel() {
    wp::Editor editor;
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *dock = editor.findChild<QDockWidget *>("HistoryDock");
    auto *view = editor.findChild<QUndoView *>("HistoryView");
    auto *document = editor.findChild<wp::Document *>();
    QVERIFY(dock && view && document);
    QVERIFY(!dock->isVisible());
    QAction *toggle = nullptr;
    for (auto *action : editor.findChildren<QAction *>()) { if (action->text() == "History panel") { toggle = action; } }
    QVERIFY(toggle);
    toggle->trigger();
    QVERIFY(dock->isVisible());
    auto *canvas = editor.findChild<wp::Canvas *>();
    canvas->fitWorld();
    const auto original = document->world().cells;
    for (const QPoint offset : {QPoint(-40, 0), QPoint(40, 0)}) {
        const QPoint at = canvas->rect().center() + offset;
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, at);
        QTest::qWait(120);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, at);
    }
    QCOMPARE(document->history().count(), 2);
    QCOMPARE(view->model()->rowCount(), 3);
    // Row 0 is the opened project: clicking it undoes everything; clicking the last row redoes it all.
    view->setCurrentIndex(view->model()->index(0, 0));
    QCOMPARE(document->history().index(), 0);
    QVERIFY(document->world().cells == original);
    view->setCurrentIndex(view->model()->index(2, 0));
    QCOMPARE(document->history().index(), 2);
    QVERIFY(document->world().cells != original);
}

void DesktopChecks::placeObjectByMouse() {
    wp::Editor editor;
    editor.resize(1280, 800);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *canvas = editor.findChild<wp::Canvas *>();
    auto *document = editor.findChild<wp::Document *>();
    canvas->fitWorld();
    QVERIFY(editor.placeObject(QStringLiteral(WP_FIXTURES_DIR "/objects/tower.schematic")));
    QVERIFY(canvas->placingObject());
    const QPoint center = canvas->rect().center();
    QTest::mouseMove(canvas, center);
    QTest::keyClick(canvas, Qt::Key_R);
    QTest::keyClick(canvas, Qt::Key_M);
    QWheelEvent up(QPointF(center), canvas->mapToGlobal(QPointF(center)), {}, QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(canvas, &up);
    QApplication::sendEvent(canvas, &up);
    const auto shot = qEnvironmentVariable("WP_PLACE_SCREENSHOT");
    if (!shot.isEmpty()) { QVERIFY(editor.grab().save(shot)); }
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, center);
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, center + QPoint(60, 0));
    QCOMPARE(document->world().stamps.size(), 2);
    const auto &stamp = document->world().stamps.first();
    QCOMPARE(stamp.rotation, 1);
    QCOMPARE(stamp.mirror, 1);
    QCOMPARE(stamp.z, int(std::floor(document->world().at(stamp.position).height + 0.5)) + 3);
    QCOMPARE(document->history().count(), 2);
    QTest::keyClick(canvas, Qt::Key_Escape);
    QVERIFY(!canvas->placingObject());
    document->history().undo();
    QCOMPARE(document->world().stamps.size(), 1);
}

void DesktopChecks::autosaveAndRecover() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("WP_AUTOSAVE_DIR", directory.filePath("autosave").toUtf8());
    wp::clearAutosave();
    std::optional<QVector<wp::Cell>> edited;
    {
        wp::Editor editor;
        editor.show();
        QVERIFY(QTest::qWaitForWindowExposed(&editor));
        QVERIFY(!editor.autosaveNow());  // nothing to save yet
        auto *canvas = editor.findChild<wp::Canvas *>();
        auto *document = editor.findChild<wp::Document *>();
        canvas->fitWorld();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, canvas->rect().center());
        QTest::qWait(150);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, canvas->rect().center());
        QVERIFY(editor.autosaveNow());
        QVERIFY(wp::pendingAutosave().has_value());
        edited = document->world().cells;
        // A crash: the editor goes away without a clean close, leaving the copy behind.
    }
    QVERIFY(wp::pendingAutosave().has_value());
    wp::Editor recovered;
    QVERIFY(recovered.offerRecovery(false));
    auto *document = recovered.findChild<wp::Document *>();
    QVERIFY(document->world().cells == *edited);
    QVERIFY(!document->history().isClean());
    const auto saved = directory.filePath("recovered.wpnative");
    wp::writeWorkspace(document->project(), saved);
    document->history().setClean();
    wp::clearAutosave();
    QVERIFY(!wp::pendingAutosave().has_value());
    qunsetenv("WP_AUTOSAVE_DIR");
}

void DesktopChecks::recentProjectsAndShortcuts() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QStringList files;
    for (const auto *name : {"first.wpnative", "second.wpnative"}) {
        files.append(directory.filePath(QString::fromLatin1(name)));
        wp::writeWorkspace(wp::Project{{{wp::Overworld, wp::generate("Recent", QRect(0, 0, 128, 128), 1, 62, wp::Landscape::Flat)}}}, files.last());
    }
    wp::Editor editor;
    QVERIFY(editor.open(files[0]));
    QVERIFY(editor.open(files[1]));
    QCOMPARE(wp::recentProjects().mid(0, 2), (QStringList{QFileInfo(files[1]).absoluteFilePath(), QFileInfo(files[0]).absoluteFilePath()}));
    QVERIFY(editor.open(files[0]));
    QCOMPARE(wp::recentProjects().first(), QFileInfo(files[0]).absoluteFilePath());
    QCOMPARE(wp::recentProjects().count(QFileInfo(files[0]).absoluteFilePath()), 1);
    // The welcome screen lists them; activating one opens it.
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog && dialog->objectName() == "Welcome");
        auto *list = dialog->findChild<QListWidget *>("RecentProjects");
        QVERIFY(list && list->count() >= 2);
        QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QFileInfo(files[0]).absoluteFilePath());
        if (const auto shot = qEnvironmentVariable("WP_WELCOME_SCREENSHOT"); !shot.isEmpty()) { dialog->grab().save(shot); }
        emit list->itemActivated(list->item(1));
    });
    editor.showWelcome();
    QCOMPARE(editor.findChild<wp::Document *>()->world().name, QString("Recent"));
    // The cheatsheet lists tool keys and menu shortcuts.
    QTimer::singleShot(0, [] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog && dialog->objectName() == "Shortcuts");
        auto *table = dialog->findChild<QTableWidget *>("ShortcutTable");
        QVERIFY(table && table->rowCount() > 20);
        QStringList actions;
        for (int row = 0; row < table->rowCount(); ++row) { actions.append(table->item(row, 0)->text()); }
        QVERIFY(actions.contains("Raise tool"));
        QVERIFY(actions.contains("History panel"));
        QVERIFY(actions.contains("Place object"));
        if (const auto shot = qEnvironmentVariable("WP_SHORTCUTS_SCREENSHOT"); !shot.isEmpty()) { dialog->grab().save(shot); }
        dialog->reject();
    });
    editor.showShortcuts();
    for (const auto &file : files) { wp::forgetProject(file); }
}

int main(int argc, char **argv) {
    // Recent projects and recovery copies go to throwaway test locations, never the user's own.
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    wp::installTheme(app);
    DesktopChecks test;
    return QTest::qExec(&test, argc, argv);
}

#include "desktop_checks.moc"

void DesktopChecks::biomeStudio() {
    using namespace wp;
    Editor editor;
    editor.resize(1400, 900);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *action = editor.findChild<QAction *>("BiomeStudioAction");
    auto *document = editor.findChild<Document *>();
    QVERIFY(action && document);
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &editor, [] {
        while (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) { dialog->reject(); }
    });
    watchdog.start(8000);
    QString savedId;
    QTimer::singleShot(0, &editor, [&] {
        auto *studio = editor.findChild<BiomeStudioDialog *>("BiomeStudio");
        QVERIFY(studio);
        QVERIFY(studio->findChild<QLabel *>("StudioEmpty")->isVisible());
        auto *presets = studio->findChild<QListWidget *>("StudioPresets");
        QVERIFY(presets->count() >= 8);
        emit presets->itemClicked(presets->item(0));
        studio->findChild<QLineEdit *>("StudioName")->setText("My forest");
        studio->findChild<QSlider *>("StudioTrees1")->setValue(30);
        QVERIFY(studio->addObjectFiles({QStringLiteral(WP_FIXTURES_DIR "/objects/cedar.bo2")}));
        QVERIFY(studio->save());
        savedId = studio->currentId();
        QTest::qWait(250);
        const auto shot = qEnvironmentVariable("WP_STUDIO_SCREENSHOT");
        if (!shot.isEmpty()) { studio->grab().save(shot); }
        studio->reject();
    });
    action->trigger();
    const auto biome = readStudioBiome(document->world(), savedId);
    QVERIFY(biome.has_value());
    QCOMPARE(biome->name, QStringLiteral("My forest"));
    QCOMPARE(biome->trees[1], 30);
    QCOMPARE(biome->objects.size(), 1);
    QVERIFY(biome->plantDensity > 0 && !biome->ground.rows.isEmpty());
    // Saving is one undoable edit.
    document->history().undo();
    QVERIFY(!readStudioBiome(document->world(), savedId).has_value());
}
