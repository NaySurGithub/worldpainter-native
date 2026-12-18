#include "theme.h"

#include <QApplication>
#include <QFontDatabase>
#include <QPalette>
#include <QStandardPaths>
#include <QPainter>
#include <QDir>
#include <QStyleFactory>

namespace wp {
namespace {
const auto Styles = R"(
QWidget { background: #22292c; color: #eef0ea; }
QMainWindow, QDialog { background: #22292c; }
QWidget#Header { background: #1f2628; border-bottom: 1px solid #364142; }
QWidget#Tools, QScrollArea#ToolScroll { background: #1c2325; }
QScrollArea#ToolScroll { border-right: 1px solid #364142; }
QWidget#Inspector, QScrollArea#InspectorScroll { background: #20272a; }
QScrollArea#InspectorScroll { border-left: 1px solid #364142; }
QWidget#Footer { background: #1c2325; border-top: 1px solid #364142; }
QFrame#Divider { background: #3d4848; }
QFrame#Card { background: #283133; border: 1px solid #364244; border-radius: 10px; }
QFrame#Card QLabel, QFrame#Card QCheckBox { background: transparent; }
QLabel { background: transparent; }
QLabel#BrandMark { background: #3a473b; border: 1px solid #5b654e; border-radius: 10px; }
QLabel#Brand { font-size: 19px; font-weight: 700; color: #faf3e4; }
QLabel#Eyebrow { font-size: 11px; font-weight: 700; color: #b9c3b2; letter-spacing: 1px; }
QLabel#SidebarHeading { font-size: 11px; font-weight: 700; color: #9fab9a; letter-spacing: 1px; padding: 8px 8px 4px 8px; }
QLabel#WorldName { font-size: 15px; font-weight: 650; color: #f3f1e8; }
QLabel#SectionTitle { font-size: 22px; font-weight: 700; color: #faf3e4; }
QLabel#Muted { color: #d2d9d6; font-size: 12px; }
QLabel#Value { color: #ecd39f; font-weight: 600; }
QLabel#Coordinates { color: #d0d9d1; font-family: Menlo, monospace; font-size: 12px; }
QPushButton, QComboBox, QLineEdit, QSpinBox, QDoubleSpinBox { background: #2d3739; color: #eef2ec; border: 1px solid #4a5657;
    border-radius: 8px; min-height: 24px; padding: 4px 10px; selection-background-color: #637858; }
QPushButton:hover, QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover, QLineEdit:hover { background: #354345; border-color: #6c7b77; }
QPushButton:pressed { background: #415051; }
QPushButton:focus { border-color: #a8ad82; }
QPushButton:disabled, QComboBox:disabled, QSpinBox:disabled { color: #8f9a97; background: #262f32; border-color: #364244; }
QPushButton#IconButton { padding: 0; }
QPushButton#Primary { background: #e6c585; color: #262b26; border-color: #e6c585; font-weight: 700; padding: 4px 16px; }
QPushButton#Primary:hover { background: #f1d59f; border-color: #f1d59f; }
QPushButton#Primary:disabled { background: #766b53; border-color: #766b53; color: #252a25; }
QToolButton { background: transparent; color: #dde4dc; border: 1px solid transparent; border-radius: 8px; padding: 4px 8px; }
QToolButton#ToolRow { padding: 0 8px; text-align: left; font-size: 13px; }
QToolButton:hover { background: #2a3537; color: #f3f5ef; }
QToolButton:checked { background: #394a3a; border-color: #58704f; color: #fbe6c6; }
QToolButton:focus { border-color: #6f7f6a; }
QComboBox::drop-down { width: 24px; border: 0; }
QComboBox QAbstractItemView, QListWidget, QPlainTextEdit, QTableWidget, QTreeWidget, QListView, QUndoView { background: #1b2225; color: #e8eee6;
    selection-background-color: #495c47; selection-color: #fbf6ea; border: 1px solid #425051; border-radius: 8px; }
QListWidget::item { padding: 6px 8px; border-radius: 6px; }
QTableWidget::item { padding: 2px 8px; }
QHeaderView::section { background: #283133; color: #e3e9e1; border: 0; border-bottom: 1px solid #3d4848; padding: 4px 8px; }
QPlainTextEdit { padding: 8px; font-family: Menlo, monospace; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus, QPlainTextEdit:focus { border-color: #a8ad82; }
QCheckBox, QRadioButton { spacing: 8px; padding: 3px 0; min-height: 20px; color: #eef0ea; }
QSlider { min-height: 20px; }
QSlider::groove:horizontal { height: 4px; border-radius: 2px; background: #465352; }
QSlider::sub-page:horizontal { background: #93a777; border-radius: 2px; }
QSlider::handle:horizontal { background: #ecd39f; height: 14px; width: 14px; margin: -5px 0; border-radius: 7px; }
QSlider::handle:horizontal:hover { background: #f6e2b7; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #48555396; border-radius: 3px; min-height: 32px; }
QScrollBar::handle:vertical:hover { background: #64726f; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: #485553; border-radius: 3px; min-width: 32px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QMenu { background: #252e31; border: 1px solid #465253; padding: 4px; }
QMenu::item { color: #ecede4; padding: 6px 24px; border-radius: 6px; }
QMenu::item:selected { background: #465744; }
QMenu::item:disabled { color: #8f9a97; }
QMenuBar { background: #1f2628; color: #eef0ea; }
QMenuBar::item:selected { background: #354345; }
QToolTip { color: #f3ecda; background: #303936; border: 1px solid #56635c; padding: 4px; }
QDockWidget { color: #eef0ea; }
QDockWidget::title { background: #283133; padding: 6px 8px; }
)";

} // namespace

void installTheme(QApplication &app) {
    app.setStyle(QStyleFactory::create("Fusion"));
    auto font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    font.setPointSize(11);
    app.setFont(font);
    auto palette = app.palette();
    palette.setColor(QPalette::Window, QColor("#22292c"));
    palette.setColor(QPalette::WindowText, QColor("#e7e9e3"));
    palette.setColor(QPalette::Base, QColor("#1b2225"));
    palette.setColor(QPalette::Text, QColor("#e7e9e3"));
    palette.setColor(QPalette::Button, QColor("#2b3537"));
    palette.setColor(QPalette::ButtonText, QColor("#e7e9e3"));
    palette.setColor(QPalette::Highlight, QColor("#556d50"));
    palette.setColor(QPalette::HighlightedText, QColor("#f3eddf"));
    palette.setColor(QPalette::PlaceholderText, QColor("#d2d9d6"));
    palette.setColor(QPalette::ToolTipBase, QColor("#2b3537"));
    palette.setColor(QPalette::ToolTipText, QColor("#f3f5f1"));
    palette.setColor(QPalette::Disabled, QPalette::WindowText, QColor("#8f9a97"));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor("#8f9a97"));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#8f9a97"));
    app.setPalette(palette);
    // Style sheets can only draw a check mark from an image, so draw one once into the cache folder.
    QString indicators;
    const QDir cache(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
    if (QDir().mkpath(cache.path())) {
        QPixmap check(36, 36);
        check.fill(Qt::transparent);
        QPainter painter(&check);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor("#1f2620"), 4.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF({{8, 19}, {15, 26}, {28, 10}}));
        painter.end();
        const auto path = cache.filePath("wp-check.png");
        if (check.save(path)) {
            indicators = QStringLiteral(R"(
QCheckBox::indicator { width: 16px; height: 16px; border: 1px solid #7d8b86; border-radius: 4px; background: #1f2729; }
QCheckBox::indicator:hover { border-color: #b8c2a6; }
QCheckBox::indicator:checked { background: #ecd39f; border-color: #ecd39f; image: url(%1); }
QCheckBox::indicator:disabled { border-color: #4c5856; background: #262f32; }
)").arg(QDir::fromNativeSeparators(path));
        }
    }
    app.setStyleSheet(QString::fromLatin1(Styles) + indicators);
}

} // namespace wp
