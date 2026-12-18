// Checks that the editor's side panels never squeeze or overlap their controls, for every tool and window size.
// Set WP_LAYOUT_SHOTS to a folder to save screenshots of the main window and the main dialogs.
#include "editor.h"
#include "theme.h"

#include <QAbstractButton>
#include <QApplication>
#include <QStandardPaths>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QTest>
#include <QTimer>
#include <QToolButton>

namespace {

bool isControl(const QWidget *widget) {
    return qobject_cast<const QAbstractButton *>(widget) || qobject_cast<const QComboBox *>(widget) ||
           qobject_cast<const QAbstractSpinBox *>(widget) || qobject_cast<const QSlider *>(widget) ||
           qobject_cast<const QLabel *>(widget);
}

// Every visible control inside `root` must be at least as tall as its minimum size hint, and no two visible
// controls may overlap on screen.
QStringList layoutProblems(QWidget *root) {
    QStringList problems;
    QList<QWidget *> controls;
    for (auto *widget : root->findChildren<QWidget *>()) {
        if (!widget->isVisibleTo(root) || !isControl(widget)) { continue; }
        // Controls inside a combo box popup or a spin box are internal.
        if (widget->parentWidget() && (qobject_cast<QComboBox *>(widget->parentWidget()) ||
                                       qobject_cast<QAbstractSpinBox *>(widget->parentWidget()))) { continue; }
        const auto hint = widget->minimumSizeHint();
        if (hint.isValid() && widget->height() + 1 < hint.height()) {
            problems << QStringLiteral("%1 \"%2\" is %3 px tall, needs %4")
                .arg(widget->metaObject()->className(), widget->objectName().isEmpty() ? widget->property("text").toString() : widget->objectName())
                .arg(widget->height()).arg(hint.height());
        }
        controls << widget;
    }
    for (int i = 0; i < controls.size(); ++i) {
        const QRect a(controls[i]->mapTo(root, QPoint()), controls[i]->size());
        for (int j = i + 1; j < controls.size(); ++j) {
            if (controls[i]->isAncestorOf(controls[j]) || controls[j]->isAncestorOf(controls[i])) { continue; }
            const QRect b(controls[j]->mapTo(root, QPoint()), controls[j]->size());
            const auto overlap = a.intersected(b);
            if (overlap.width() > 2 && overlap.height() > 2) {
                const auto describe = [](QWidget *w) {
                    const auto text = w->property("text").toString();
                    return QStringLiteral("%1 \"%2\"").arg(w->metaObject()->className(), text.isEmpty() ? w->objectName() : text);
                };
                problems << QStringLiteral("%1 overlaps %2").arg(describe(controls[i]), describe(controls[j]));
            }
        }
    }
    return problems;
}

class LayoutChecks : public QObject {
    Q_OBJECT
private slots:
    void panelsKeepTheirSpace_data() {
        QTest::addColumn<QSize>("size");
        QTest::newRow("compact") << QSize(1010, 620);
        QTest::newRow("laptop") << QSize(1280, 760);
        QTest::newRow("desktop") << QSize(1600, 1000);
    }
    void panelsKeepTheirSpace() {
        QFETCH(QSize, size);
        wp::Editor editor;
        editor.resize(size);
        editor.show();
        QVERIFY(QTest::qWaitForWindowExposed(&editor));
        const auto shots = qEnvironmentVariable("WP_LAYOUT_SHOTS");
        auto *inspector = editor.findChild<QWidget *>("Inspector");
        auto *tools = editor.findChild<QWidget *>("Tools");
        QVERIFY(inspector);
        QVERIFY(tools);
        const auto buttons = tools->findChildren<QToolButton *>();
        QVERIFY(buttons.size() > 10);
        for (auto *button : buttons) {
            if (!button->isVisible() || !button->isCheckable()) { continue; }
            button->click();
            QTest::qWait(20);
            QApplication::processEvents();
            for (auto *panel : {inspector, tools}) {
                const auto problems = layoutProblems(panel);
                if (!problems.isEmpty()) {
                    QFAIL(qPrintable(QStringLiteral("%1, tool %2, %3:\n  %4").arg(QTest::currentDataTag(), button->text(),
                                                                                     panel->objectName(), problems.join("\n  "))));
                }
            }
            if (!shots.isEmpty() && (button->text() == "Raise" || button->text() == "Layer" || button->text() == "Material" ||
                                     button->text() == "Flood")) {
                QDir().mkpath(shots);
                editor.grab().save(QStringLiteral("%1/editor-%2-%3.png").arg(shots, QTest::currentDataTag(), button->text().toLower()));
            }
        }
        // The tool rows share one height and one left edge for their icons and labels.
        int height = -1, left = -1;
        for (auto *button : buttons) {
            if (!button->isVisible()) { continue; }
            if (height < 0) { height = button->height(); left = button->x(); }
            QCOMPARE(button->height(), height);
            QCOMPARE(button->x(), left);
        }
    }
};

} // namespace

int main(int argc, char **argv) {
    // Recent projects and recovery copies go to throwaway test locations, never the user's own.
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    wp::installTheme(app);
    LayoutChecks checks;
    return QTest::qExec(&checks, argc, argv);
}

#include "layout_checks.moc"
