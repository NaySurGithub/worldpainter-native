#include "theme.h"

#include <QApplication>
#include <QFontDatabase>
#include <QPalette>
#include <QStyleFactory>

namespace wp {
namespace {
const auto Styles = R"(
QWidget { background: #22292c; color: #e7e9e3; }
QMainWindow, QDialog { background: #22292c; }
QWidget#Header { background: #202729; border-bottom: 1px solid #3b4645; }
QWidget#Tools, QScrollArea#ToolScroll { background: #1d2426; }
QWidget#Inspector { background: #222a2c; border-left: 1px solid #3b4645; }
QWidget#Footer { background: #1d2426; border-top: 1px solid #3b4645; }
QFrame#Divider { background: #404b4a; }
QLabel { background: transparent; }
QLabel#BrandMark { background: #3a473b; border: 1px solid #5b654e; border-radius: 9px; }
QLabel#Brand { font-size: 19px; font-weight: 700; color: #faf3e4; }
QLabel#Eyebrow { font-size: 10px; font-weight: 700; color: #a3ad9c; padding: 1px 3px; }
QLabel#WorldName { font-size: 15px; font-weight: 650; color: #f0eee3; }
QLabel#SectionTitle { font-size: 23px; font-weight: 680; color: #faf3e4; }
QLabel#Muted { color: #d2d9d6; font-size: 12px; }
QLabel#Value { color: #e6ca95; font-weight: 600; }
QLabel#Coordinates { color: #c3cdc4; font-family: Menlo, monospace; font-size: 11px; }
QPushButton, QComboBox, QLineEdit, QSpinBox { background: #2b3537; color: #e9eee7; border: 1px solid #465253;
    border-radius: 6px; min-height: 23px; padding: 4px 10px; selection-background-color: #637858; }
QPushButton:hover, QComboBox:hover { background: #344243; border-color: #677672; }
QPushButton:pressed { background: #415051; }
QPushButton:disabled { color: #83908d; background: #252e31; border-color: #364244; }
QPushButton#Primary { background: #e6c585; color: #262b26; border-color: #e6c585; font-weight: 700; }
QPushButton#Primary:hover { background: #f1d59f; border-color: #f1d59f; }
QPushButton#Primary:disabled { background: #766b53; border-color: #766b53; color: #252a25; }
QToolButton { background: transparent; color: #d3dbd3; border: 1px solid transparent; border-radius: 6px;
    padding: 4px 8px; min-height: 23px; text-align: left; }
QToolButton:hover { background: #2c3735; }
QToolButton:checked { background: #394639; border-color: #52654e; color: #f2dcc2; }
QComboBox::drop-down { width: 23px; border: 0; }
QComboBox QAbstractItemView, QListWidget, QPlainTextEdit { background: #1b2225; color: #e1e9e1;
    selection-background-color: #495c47; border: 1px solid #425051; border-radius: 5px; }
QPlainTextEdit { padding: 7px; font-family: Menlo, monospace; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QPlainTextEdit:focus { border-color: #a8ad82; }
QCheckBox { spacing: 7px; padding: 2px; }
QSlider::groove:horizontal { height: 5px; border-radius: 2px; background: #445150; }
QSlider::sub-page:horizontal { background: #8a9b70; border-radius: 2px; }
QSlider::handle:horizontal { background: #ead09a; height: 13px; width: 13px; margin: -4px 0; border-radius: 6px; }
QMenu { background: #252e31; border: 1px solid #465253; padding: 4px; }
QMenu::item { color: #ecede4; padding: 6px 25px; border-radius: 4px; }
QMenu::item:selected { background: #465744; }
QMenu::item:disabled { color: #82908a; }
QToolTip { color: #eee5cf; background: #303936; border: 1px solid #56635c; padding: 4px; }
)";

} // namespace

void installTheme(QApplication &app) {
    app.setStyle(QStyleFactory::create("Fusion"));
    auto font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    font.setPointSize(10);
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
    app.setStyleSheet(QString::fromLatin1(Styles));
}

} // namespace wp
