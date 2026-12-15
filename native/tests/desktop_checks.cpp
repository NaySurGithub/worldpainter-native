#include "editor.h"
#include "mcp_window.h"
#include "relief_view.h"
#include "theme.h"

#include <QApplication>
#include <QPushButton>
#include <QTest>
#include <QToolButton>

namespace {
class DesktopChecks : public QObject {
    Q_OBJECT
private slots:
    void paintUndoAndOpenMcp();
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
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    wp::installTheme(app);
    DesktopChecks test;
    return QTest::qExec(&test, argc, argv);
}

#include "desktop_checks.moc"
