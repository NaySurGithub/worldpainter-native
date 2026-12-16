#include "editor.h"
#include "mcp_window.h"
#include "relief_view.h"
#include "theme.h"

#include <QApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QPushButton>
#include <QTest>
#include <QTemporaryDir>
#include <QToolButton>

namespace {
class DesktopChecks : public QObject {
    Q_OBJECT
private slots:
    void paintUndoAndOpenMcp();
    void referenceImage();
    void dropProject();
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
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    wp::installTheme(app);
    DesktopChecks test;
    return QTest::qExec(&test, argc, argv);
}

#include "desktop_checks.moc"
