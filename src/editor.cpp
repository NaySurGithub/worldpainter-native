#include "biome_studio_dialog.h"
#include <QHBoxLayout>
#include <QGroupBox>
#include "editor.h"
#include "custom_objects.h"
#include "session.h"
#include "custom_objects_dialog.h"
#include "tunnel_dialog.h"
#include "combined_layers.h"
#include "custom_terrain.h"
#include "custom_terrain_dialog.h"
#include "anvil.h"
#include "height_map.h"
#include "java_project.h"
#include "legacy_world.h"
#include "mcp_window.h"
#include "plants.h"
#include "relief_view.h"
#include "upstream_terrain.h"

#include <QVBoxLayout>
#include <QUuid>
#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFontMetricsF>
#include <QFormLayout>
#include <QFrame>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QDockWidget>
#include <QUndoView>
#include <QHeaderView>
#include <QInputDialog>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QtConcurrentRun>
#include <array>
#include <cmath>
#include <memory>
#include <atomic>

namespace wp {
namespace {

QLabel *label(const QString &text, const char *role = nullptr) {
    auto *result = new QLabel(text);
    result->setTextFormat(Qt::PlainText);
    if (role) { result->setObjectName(QString::fromLatin1(role)); }
    return result;
}

// A crisp line icon drawn at twice the resolution, for the header's undo and redo buttons.
QIcon arrowIcon(bool redo) {
    QPixmap icon(40, 40);
    icon.fill(Qt::transparent);
    QPainter painter(&icon);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(2, 2);
    if (redo) { painter.translate(20, 0); painter.scale(-1, 1); }
    painter.setPen(QPen(QColor("#eef0ea"), 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPainterPath curve(QPointF(5, 8));
    curve.lineTo(12, 8);
    curve.cubicTo(17, 8, 17, 16, 12, 16);
    curve.lineTo(8, 16);
    painter.drawPath(curve);
    painter.drawPolyline(QPolygonF({{8.5, 4.5}, {5, 8}, {8.5, 11.5}}));
    icon.setDevicePixelRatio(2);
    QIcon result(icon);
    QPixmap faded(icon.size());
    faded.setDevicePixelRatio(2);
    faded.fill(Qt::transparent);
    QPainter fade(&faded);
    fade.setOpacity(0.35);
    fade.drawPixmap(0, 0, icon);
    fade.end();
    result.addPixmap(faded, QIcon::Disabled);
    return result;
}

QIcon toolIcon(Tool tool) {
    QPixmap icon(44, 44);
    icon.fill(Qt::transparent);
    QPainter painter(&icon);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(2, 2);
    painter.setPen(QPen(QColor("#e9dfc7"), 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    auto path = [&](std::initializer_list<QPointF> points) { painter.drawPolyline(QPolygonF(points)); };
    switch (tool) {
        case Tool::Raise: path({{3, 17}, {9, 8}, {12, 12}, {15, 7}, {19, 17}, {3, 17}}); break;
        case Tool::Lower: path({{3, 6}, {8, 14}, {12, 9}, {16, 16}, {19, 6}}); break;
        case Tool::Smooth: {
            QPainterPath curve(QPointF(3, 15));
            curve.cubicTo(7, 15, 6, 6, 11, 6);
            curve.cubicTo(16, 6, 15, 15, 19, 15);
            painter.drawPath(curve);
            break;
        }
        case Tool::Flatten: path({{3, 18}, {7, 9}, {15, 9}, {19, 18}}); path({{5, 5}, {17, 5}}); break;
        case Tool::Ridge:
        case Tool::Pyramid:
        case Tool::RotatedPyramid: path({{3, 18}, {11, 4}, {19, 18}}); path({{11, 4}, {11, 14}, {15, 18}}); break;
        case Tool::Erode: path({{3, 7}, {7, 7}, {7, 11}, {11, 11}, {11, 15}, {18, 15}}); break;
        case Tool::Paint: path({{5, 14}, {13, 5}, {17, 9}, {9, 18}, {4, 18}, {5, 14}}); path({{11, 8}, {15, 12}}); break;
        case Tool::Biome: painter.drawEllipse(QRectF(4, 4, 14, 14)); path({{6, 15}, {11, 8}, {16, 15}}); break;
        case Tool::Layer: path({{3, 8}, {11, 4}, {19, 8}, {11, 12}, {3, 8}});
            path({{3, 12}, {11, 16}, {19, 12}}); path({{3, 16}, {11, 20}, {19, 16}}); break;
        case Tool::Flood: path({{3, 15}, {7, 13}, {11, 15}, {15, 13}, {19, 15}});
            path({{3, 19}, {7, 17}, {11, 19}, {15, 17}, {19, 19}}); path({{11, 4}, {11, 10}}); break;
        case Tool::River: path({{5, 3}, {13, 7}, {11, 12}, {18, 19}}); path({{12, 3}, {18, 7}, {16, 11}, {20, 15}}); break;
        case Tool::Drain: path({{5, 5}, {17, 5}, {13, 11}, {13, 16}, {9, 18}, {9, 11}, {5, 5}}); break;
        case Tool::Pick: path({{6, 13}, {13, 6}, {16, 9}, {9, 16}, {5, 17}, {6, 13}});
            path({{11, 5}, {17, 11}}); painter.drawPoint(QPointF(4, 19)); break;
        case Tool::Spawn: path({{5, 19}, {5, 4}, {17, 4}, {14, 8}, {17, 12}, {6, 12}}); break;
        case Tool::Select:
            path({{4, 9}, {4, 4}, {9, 4}}); path({{13, 4}, {18, 4}, {18, 9}});
            path({{18, 13}, {18, 18}, {13, 18}}); path({{9, 18}, {4, 18}, {4, 13}});
            break;
        case Tool::Pan: path({{11, 3}, {11, 19}}); path({{3, 11}, {19, 11}});
            path({{8, 6}, {11, 3}, {14, 6}}); path({{8, 16}, {11, 19}, {14, 16}});
            path({{6, 8}, {3, 11}, {6, 14}}); path({{16, 8}, {19, 11}, {16, 14}}); break;
    }
    icon.setDevicePixelRatio(2);
    return QIcon(icon);
}

QIcon swatch(QColor color) {
    QPixmap icon(20, 20);
    icon.fill(Qt::transparent);
    QPainter painter(&icon);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(color);
    painter.setPen(QColor(255, 255, 255, 45));
    painter.drawRoundedRect(QRectF(1, 1, 18, 18), 4, 4);
    return QIcon(icon);
}

QSpinBox *integer(int minimum, int maximum, int value, QWidget *parent) {
    auto *box = new QSpinBox(parent);
    box->setRange(minimum, maximum);
    box->setValue(value);
    return box;
}

QFormLayout *form(QDialog &dialog, const QString &title) {
    dialog.setWindowTitle(title);
    dialog.setMinimumWidth(390);
    auto *layout = new QFormLayout(&dialog);
    layout->setContentsMargins(23, 23, 23, 23);
    layout->setHorizontalSpacing(18);
    layout->setVerticalSpacing(12);
    layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    return layout;
}

bool accept(QDialog &dialog, QFormLayout *layout, const QString &action) {
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(action);
    buttons->button(QDialogButtonBox::Ok)->setObjectName("Primary");
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addRow(buttons);
    return dialog.exec() == QDialog::Accepted;
}

QString safeFolderName(QString name) {
    for (auto &character : name) {
        if (QStringLiteral("/\\:*?\"<>|").contains(character) || character.unicode() < 32) { character = '_'; }
    }
    name = name.trimmed();
    return name.isEmpty() || name == "." || name == ".." ? QStringLiteral("Painted World") : name;
}

QString droppedProject(const QMimeData &data) {
    const auto urls = data.urls();
    if (urls.size() != 1 || !urls.front().isLocalFile()) { return {}; }
    const auto path = urls.front().toLocalFile();
    const QFileInfo file(path);
    if (!file.isFile()) { return {}; }
    const auto suffix = file.suffix().toLower();
    return suffix == "world" || suffix == "wpnative" ? path : QString{};
}

QStringList droppedPresets(const QMimeData &data, const QString &suffix) {
    QStringList paths;
    for (const auto &url : data.urls()) {
        const QFileInfo file(url.toLocalFile());
        if (!url.isLocalFile() || !file.isFile() || file.suffix().compare(suffix, Qt::CaseInsensitive) != 0) { return {}; }
        paths.append(file.filePath());
    }
    return paths;
}

QImage textImage(const QString &text, const QFont &font, QColor color) {
    auto lines = text.split('\n');
    while (!lines.isEmpty() && lines.last().isEmpty()) { lines.removeLast(); }
    const QFontMetricsF metrics(font);
    const int lineHeight = int(std::ceil(metrics.lineSpacing()));
    if (lineHeight <= 0) { return {}; }
    const int rows = std::min<qsizetype>(lines.size(), MaxExtent / lineHeight + 1);
    QVector<int> widths;
    for (int i = 0; i < rows; ++i) { widths.append(int(std::min(std::ceil(metrics.horizontalAdvance(lines[i])), double(MaxExtent)))); }
    const int width = widths.isEmpty() ? 0 : *std::max_element(widths.cbegin(), widths.cend());
    if (width <= 0) { return {}; }
    QImage image(width, std::min(MaxExtent, lineHeight * rows), QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::TextAntialiasing, false);
    painter.setFont(font);
    painter.setPen(color);
    const int ascent = int(metrics.ascent());
    for (int i = 0; i < rows; ++i) {
        painter.setClipRect(0, i * lineHeight, widths[i], lineHeight);
        painter.drawText(0, i * lineHeight + ascent, lines[i]);
    }
    painter.end();
    return image;
}

} // namespace

Editor::Result::Result(World world, QString title, bool notice)
    : Result(Project{{{Overworld, std::move(world)}}}, std::move(title), notice) {}

Editor::Result::Result(Project workspace, QString title, bool notice)
    : project(std::move(workspace)), message(std::move(title)), explain(notice) {}

Editor::Result::Result(std::nullopt_t, QString title, bool notice) : message(std::move(title)), explain(notice) {}

Editor::Editor(QWidget *parent) : QMainWindow(parent), document_(this), canvas_(new Canvas(document_)) {
    setAcceptDrops(true);
    setObjectName("Editor");
    setMinimumSize(1010, 620);
    resize(1390, 875);
    buildWorkspace();
    buildMenus();
    connect(&document_.history(), &QUndoStack::cleanChanged, this, &Editor::updateDocumentLabels);
    connect(&document_, &Document::reset, this, &Editor::updateDocumentLabels);
    connect(&document_, &Document::customTerrainChanged, this, &Editor::updateDocumentLabels);
    connect(&document_, &Document::customLayersChanged, this, &Editor::updateDocumentLabels);
    connect(&document_, &Document::dimensionsChanged, this, &Editor::updateDimensionChoices);
    adopt(generate("Alder Coast", QRect(-256, -256, 512, 512), 4242, 62, Landscape::Archipelago));
    selectTool(Tool::Raise);
    // Unsaved work is copied aside every 90 seconds so a crash loses little.
    autosave_ = new QTimer(this);
    autosave_->setInterval(90 * 1000);
    connect(autosave_, &QTimer::timeout, this, &Editor::autosaveNow);
    autosave_->start();
    auto *cheatsheet = new QShortcut(QKeySequence(QStringLiteral("?")), this);
    connect(cheatsheet, &QShortcut::activated, this, &Editor::showShortcuts);
}

void Editor::buildWorkspace() {
    auto *root = new QWidget;
    auto *outer = new QVBoxLayout(root);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    outer->addWidget(buildHeader());
    auto *body = new QWidget;
    auto *row = new QHBoxLayout(body);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    row->addWidget(buildTools());
    row->addWidget(canvas_, 1);
    row->addWidget(buildInspector());
    outer->addWidget(body, 1);
    outer->addWidget(buildFooter());
    setCentralWidget(root);

    connect(canvas_, &Canvas::cursorMoved, this, [this](QPoint point) {
        const auto &cell = document_.world().at(point);
        position_->setText(QStringLiteral("X %1     Y %2     Z %3    ·    %4    ·    %5")
            .arg(point.x()).arg(std::lround(cell.height)).arg(point.y()).arg(document_.world().terrainName(cell.terrain), name(cell.biome)));
    });
    connect(canvas_, &Canvas::cursorLeft, this, [this] { position_->setText("Move over the map to inspect a column"); });
    connect(canvas_, &Canvas::zoomChanged, this, [this](double value) { zoom_->setText(QString::number(qRound(value * 100)) + '%'); });
    connect(canvas_, &Canvas::sampled, this, [this](const Cell &cell) {
        materials_->setCurrentIndex(materials_->findData(int(cell.terrain)));
        selectTool(Tool::Paint);
    });
    connect(canvas_, &Canvas::selectionCopyFinished, this, [this] { selectTool(canvas_->brush().tool); });
    connect(canvas_, &Canvas::textPlacementFinished, this, [this] { selectTool(canvas_->brush().tool); });
    connect(canvas_, &Canvas::placementError, this, &Editor::showError);
    connect(canvas_, &Canvas::objectPlacementChanged, this, [this](const QString &status) {
        toolLabel_->setText("Place object");
        toolHint_->setText(status);
    });
    connect(canvas_, &Canvas::objectPlacementFinished, this, [this] { selectTool(canvas_->brush().tool); });
}

QWidget *Editor::buildHeader() {
    auto *bar = new QFrame;
    bar->setObjectName("Header");
    bar->setFixedHeight(72);
    auto *layout = new QHBoxLayout(bar);
    layout->setContentsMargins(18, 8, 23, 8);
    layout->setSpacing(11);
    auto *mark = label({}, "BrandMark");
    mark->setPixmap(toolIcon(Tool::Ridge).pixmap(24, 24));
    mark->setFixedSize(38, 38);
    mark->setAlignment(Qt::AlignCenter);
    layout->addWidget(mark);
    auto *brand = new QVBoxLayout;
    brand->setSpacing(1);
    brand->addWidget(label("WorldPainter", "Brand"));
    brand->addWidget(label("NATIVE EDITOR", "Eyebrow"));
    layout->addLayout(brand);
    layout->addSpacing(25);
    auto *file = new QVBoxLayout;
    file->setSpacing(2);
    worldName_ = label({}, "WorldName");
    worldSize_ = label({}, "Muted");
    file->addWidget(worldName_);
    file->addWidget(worldSize_);
    layout->addLayout(file);
    layout->addSpacing(14);
    dimensions_ = new QComboBox;
    dimensions_->setMinimumWidth(118);
    dimensions_->setToolTip("Switch the dimension shown in the editor");
    layout->addWidget(dimensions_);
    connect(dimensions_, &QComboBox::activated, this, [this](int index) {
        if (index >= 0 && index < dimensionKeys_.size()) { document_.setActiveDimension(dimensionKeys_[index]); }
    });
    layout->addStretch();
    auto *undo = new QPushButton;
    undo->setObjectName("IconButton");
    undo->setIcon(arrowIcon(false));
    undo->setIconSize(QSize(20, 20));
    undo->setFixedSize(40, 36);
    undo->setToolTip("Undo");
    undo->setEnabled(false);
    connect(undo, &QPushButton::clicked, &document_.history(), &QUndoStack::undo);
    connect(&document_.history(), &QUndoStack::canUndoChanged, undo, &QPushButton::setEnabled);
    layout->addWidget(undo);
    auto *redo = new QPushButton;
    redo->setObjectName("IconButton");
    redo->setIcon(arrowIcon(true));
    redo->setIconSize(QSize(20, 20));
    redo->setFixedSize(40, 36);
    redo->setToolTip("Redo");
    redo->setEnabled(false);
    connect(redo, &QPushButton::clicked, &document_.history(), &QUndoStack::redo);
    connect(&document_.history(), &QUndoStack::canRedoChanged, redo, &QPushButton::setEnabled);
    layout->addWidget(redo);
    layout->addSpacing(4);
    auto *relief = new QPushButton("3D");
    relief->setFixedHeight(36);
    relief->setToolTip("Open the 3D terrain preview");
    connect(relief, &QPushButton::clicked, this, &Editor::openRelief);
    layout->addWidget(relief);
    auto *mcp = new QPushButton("MCP");
    mcp->setFixedHeight(36);
    mcp->setToolTip("Connect a Model Context Protocol server");
    connect(mcp, &QPushButton::clicked, this, &Editor::openMcp);
    layout->addWidget(mcp);
    auto *exportButton = new QPushButton("Export to Minecraft  ↗");
    exportButton->setObjectName("Primary");
    exportButton->setFixedHeight(36);
    connect(exportButton, &QPushButton::clicked, this, &Editor::exportMinecraft);
    layout->addWidget(exportButton);
    return bar;
}

QWidget *Editor::buildTools() {
    auto *panel = new QFrame;
    panel->setObjectName("Tools");
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(12, 16, 12, 16);
    layout->setSpacing(2);
    tools_ = new QButtonGroup(panel);
    tools_->setExclusive(true);
    const auto add = [&](Tool tool, const QString &key) {
        auto *button = new QToolButton;
        button->setText(QString::fromLatin1(name(tool)));
        button->setIcon(toolIcon(tool));
        button->setObjectName("ToolRow");
        button->setIconSize(QSize(20, 20));
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setFixedHeight(34);
        button->setCheckable(true);
        button->setToolTip(key.isEmpty() ? button->text() : QStringLiteral("%1 (%2)").arg(button->text(), key));
        tools_->addButton(button, int(tool));
        layout->addWidget(button);
        if (!key.isEmpty()) {
            auto *shortcut = new QShortcut(QKeySequence(key), canvas_);
            shortcut->setContext(Qt::WidgetShortcut);
            connect(shortcut, &QShortcut::activated, this, [this, tool] { selectTool(tool); });
        }
    };
    layout->addWidget(label("SCULPT", "SidebarHeading"));
    add(Tool::Raise, "1");
    add(Tool::Lower, "2");
    add(Tool::Smooth, "3");
    add(Tool::Flatten, "4");
    add(Tool::Ridge, "5");
    add(Tool::Erode, "6");
    add(Tool::Pyramid, "P");
    add(Tool::RotatedPyramid, "Shift+P");
    layout->addSpacing(12);
    layout->addWidget(label("PAINT", "SidebarHeading"));
    add(Tool::Paint, "B");
    add(Tool::Biome, "");
    add(Tool::Layer, "L");
    add(Tool::Flood, "W");
    add(Tool::River, "R");
    add(Tool::Drain, "D");
    layout->addSpacing(12);
    layout->addWidget(label("MAP", "SidebarHeading"));
    add(Tool::Select, "M");
    add(Tool::Pick, "I");
    add(Tool::Spawn, "");
    add(Tool::Pan, "H");
    layout->addStretch();
    connect(tools_, &QButtonGroup::idClicked, this, [this](int id) { selectTool(Tool(id)); });
    auto *scroll = new QScrollArea;
    scroll->setObjectName("ToolScroll");
    scroll->setFixedWidth(200);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidgetResizable(true);
    scroll->setWidget(panel);
    return scroll;
}

QWidget *Editor::buildInspector() {
    // The panel scrolls when the window is short, so every control always keeps its natural height.
    auto *panel = new QWidget;
    panel->setObjectName("Inspector");
    auto *outer = new QVBoxLayout(panel);
    outer->setContentsMargins(16, 16, 16, 16);
    outer->setSpacing(12);
    QVBoxLayout *layout = outer;
    const auto card = [&](const QString &title) {
        auto *frame = new QFrame;
        frame->setObjectName("Card");
        auto *inner = new QVBoxLayout(frame);
        inner->setContentsMargins(12, 12, 12, 12);
        inner->setSpacing(8);
        if (!title.isEmpty()) { inner->addWidget(label(title, "Eyebrow")); }
        outer->addWidget(frame);
        layout = inner;
    };
    auto *heading = new QVBoxLayout;
    heading->setSpacing(4);
    heading->addWidget(label("BRUSH", "Eyebrow"));
    toolLabel_ = label({}, "SectionTitle");
    heading->addWidget(toolLabel_);
    toolHint_ = label({}, "Muted");
    toolHint_->setWordWrap(true);
    heading->addWidget(toolHint_);
    outer->addLayout(heading);
    card({});

    auto *shape = new QComboBox;
    for (int i = 0; i < int(BrushShape::Count); ++i) { shape->addItem(QString::fromLatin1(name(BrushShape(i)))); }
    connect(shape, &QComboBox::currentIndexChanged, this, [this](int index) {
        canvas_->brush().shape = BrushShape(index);
        canvas_->update();
    });
    shape->setObjectName("BrushShape");
    layout->addWidget(shape);
    auto slider = [&](const QString &title, int initial, int minimum, int maximum, int Brush::*field, const QString &unit) {
        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 4, 0, 0);
        row->addWidget(label(title));
        row->addStretch();
        auto *readout = label(QString::number(initial) + unit, "Value");
        row->addWidget(readout);
        layout->addLayout(row);
        auto *control = new QSlider(Qt::Horizontal);
        control->setRange(minimum, maximum);
        control->setValue(initial);
        connect(control, &QSlider::valueChanged, this, [this, readout, field, unit](int value) {
            canvas_->brush().*field = value;
            readout->setText(QString::number(value) + unit);
            canvas_->update();
        });
        layout->addWidget(control);
    };
    // Radius 0 paints single columns with the Pencil; the other brushes use at least 1.
    slider("Radius", 24, 0, 256, &Brush::radius, " blocks");
    slider("Strength", 55, 1, 100, &Brush::strength, "%");
    slider("Rotation", 0, -180, 180, &Brush::rotation, "°");
    card("TOOL OPTIONS");
    paintPages_ = new QStackedWidget;
    materials_ = new QComboBox;
    connect(materials_, &QComboBox::activated, this, [this](int) { selectTool(Tool::Paint); });
    connect(materials_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 0) { canvas_->brush().terrain = Terrain(materials_->itemData(i).toInt()); }
    });
    auto *materialPanel = new QWidget;
    auto *materialLayout = new QVBoxLayout(materialPanel);
    materialLayout->setContentsMargins(0, 0, 0, 0);
    materialLayout->addWidget(materials_);
    auto *customMaterials = new QPushButton("Custom terrain…", materialPanel);
    connect(customMaterials, &QPushButton::clicked, this, &Editor::manageCustomTerrain);
    materialLayout->addWidget(customMaterials);
    paintPages_->addWidget(materialPanel);
    auto *biome = new QComboBox;
    for (int i = 0; i < int(Biome::Count); ++i) { biome->addItem(swatch(color(Biome(i))), QString::fromLatin1(name(Biome(i)))); }
    connect(biome, &QComboBox::currentIndexChanged, this, [this](int i) { canvas_->brush().biome = Biome(i); });
    paintPages_->addWidget(biome);
    layers_ = new QComboBox;
    layers_->setObjectName("PaintLayers");
    connect(layers_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i < 0) { return; }
        const auto item = layers_->itemData(i);
        auto &brush = canvas_->brush();
        brush.groundCover.clear();
        brush.undergroundPockets.clear();
        brush.combinedLayer.clear();
        if (item.metaType().id() == QMetaType::QString) {
            switch (CustomLayerTarget::Type(layers_->itemData(i, Qt::UserRole + 1).toInt())) {
                case CustomLayerTarget::Type::GroundCover:
                case CustomLayerTarget::Type::Plants:
                case CustomLayerTarget::Type::Tunnel: brush.groundCover = item.toString(); break;
                case CustomLayerTarget::Type::UndergroundPockets:
                case CustomLayerTarget::Type::Objects: brush.undergroundPockets = item.toString(); break;
                case CustomLayerTarget::Type::Combined: brush.combinedLayer = item.toString(); break;
            }
        } else {
            brush.layer = Layer(item.toInt());
        }
        annotationColors_->setVisible(item.metaType().id() != QMetaType::QString && brush.layer == Layer::Annotations);
    });
    auto *layerPanel = new QWidget;
    auto *layerLayout = new QVBoxLayout(layerPanel);
    layerLayout->setContentsMargins(0, 0, 0, 0);
    layerLayout->addWidget(layers_);
    annotationColors_ = new QComboBox(layerPanel);
    annotationColors_->setObjectName("AnnotationColors");
    for (int i = 1; i <= 15; ++i) { annotationColors_->addItem(swatch(annotationColor(i)), QString::fromLatin1(annotationColorName(i)), i); }
    annotationColors_->setCurrentIndex(annotationColors_->findData(canvas_->brush().annotation));
    annotationColors_->hide();
    connect(annotationColors_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 0) { canvas_->brush().annotation = annotationColors_->itemData(i).toInt(); }
    });
    layerLayout->addWidget(annotationColors_);
    // The Biome Studio leads; the individual layer editors sit in a compact two-column grid below it.
    auto *studio = new QPushButton("Biome Studio…", layerPanel);
    studio->setObjectName("BiomeStudioButton");
    studio->setToolTip("Make your own biome from blocks, plants, trees and builds");
    connect(studio, &QPushButton::clicked, this, &Editor::openBiomeStudio);
    layerLayout->addWidget(studio);
    auto *editors = new QGridLayout;
    editors->setSpacing(8);
    int slot = 0;
    const auto editorButton = [&](const QString &text, const QString &name, const QString &tip, void (Editor::*open)()) {
        auto *button = new QPushButton(text, layerPanel);
        if (!name.isEmpty()) { button->setObjectName(name); }
        button->setToolTip(tip);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(button, &QPushButton::clicked, this, open);
        editors->addWidget(button, slot / 2, slot % 2);
        ++slot;
    };
    editorButton("Ground Cover", {}, "Create and edit Ground Cover layers", &Editor::manageGroundCover);
    editorButton("Plants", "PlantsButton", "Create and edit Plants layers", &Editor::managePlants);
    editorButton("Trees", "TreeLayersButton", "Settings for the four forest layers", &Editor::manageTreeLayers);
    editorButton("Objects", "CustomObjectsButton", "Create and edit Custom Objects layers", &Editor::manageObjectLayers);
    editorButton("Caves", "TunnelLayersButton", "Create and edit Custom Caves and Tunnels", &Editor::manageTunnelLayers);
    editorButton("Pockets", {}, "Create and edit Underground Pockets", &Editor::manageUndergroundPockets);
    editorButton("Combined", {}, "Create and edit Combined Layers", &Editor::manageCombinedLayers);
    layerLayout->addLayout(editors);
    paintPages_->addWidget(layerPanel);
    auto *fluid = new QComboBox;
    fluid->addItems({"Water", "Lava"});
    connect(fluid, &QComboBox::currentIndexChanged, this, [this](int i) { canvas_->brush().floodWithLava = i == 1; });
    paintPages_->addWidget(fluid);
    auto *flatten = new QComboBox;
    flatten->addItems({"Flatten in both directions", "Raise only", "Lower only"});
    connect(flatten, &QComboBox::currentIndexChanged, this, [this](int i) { canvas_->brush().flattenMode = FlattenMode(i); });
    paintPages_->addWidget(flatten);
    layout->addWidget(paintPages_);
    paintMode_ = new QComboBox;
    paintMode_->setObjectName("PaintMode");
    paintMode_->addItems({"Brush stroke", "Fill connected area", "Raise connected area", "Raise and paint area", "Raise and apply theme"});
    connect(paintMode_, &QComboBox::currentIndexChanged, this, [this](int index) {
        canvas_->brush().fillMode = FillMode(index);
        canvas_->update();
    });
    layout->addWidget(paintMode_);

    card("FILTER");
    auto *elevations = new QHBoxLayout;
    auto *low = integer(MinY, MaxY, MinY, panel);
    auto *high = integer(MinY, MaxY, MaxY, panel);
    low->setToolTip("Minimum elevation");
    high->setToolTip("Maximum elevation");
    elevations->setSpacing(8);
    low->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    high->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    elevations->addWidget(low, 1);
    elevations->addWidget(label("to", "Muted"));
    elevations->addWidget(high, 1);
    layout->addLayout(elevations);
    connect(low, &QSpinBox::valueChanged, this, [this, high](int value) {
        canvas_->brush().minHeight = value;
        high->setMinimum(value);
    });
    connect(high, &QSpinBox::valueChanged, this, [this, low](int value) {
        canvas_->brush().maxHeight = value;
        low->setMaximum(value);
    });
    auto *pencil = new QCheckBox("Pencil (no dithering, lines)");
    pencil->setObjectName("PencilMode");
    pencil->setToolTip("Paint like WorldPainter's Pencil: solid edges, radius 0 paints single columns and dragging draws straight lines");
    connect(pencil, &QCheckBox::toggled, this, [this](bool on) { canvas_->brush().pencil = on; });
    layout->addWidget(pencil);
    auto *dry = new QCheckBox("Dry terrain only");
    connect(dry, &QCheckBox::toggled, this, [this](bool on) { canvas_->brush().onlyLand = on; });
    layout->addWidget(dry);
    auto *filters = new QPushButton("Brush filters…", panel);
    filters->setObjectName("BrushFiltersButton");
    connect(filters, &QPushButton::clicked, this, &Editor::manageBrushFilters);
    layout->addWidget(filters);

    card("DISPLAY");
    auto *display = new QComboBox;
    display->addItems({"Shaded relief", "Elevation", "Biomes"});
    connect(display, &QComboBox::currentIndexChanged, this, [this](int index) { canvas_->setView(Canvas::View(index)); });
    layout->addWidget(display);
    auto checkbox = [&](const QString &title, bool checked, void (Canvas::*slot)(bool)) {
        auto *box = new QCheckBox(title);
        box->setChecked(checked);
        connect(box, &QCheckBox::toggled, canvas_, slot);
        layout->addWidget(box);
    };
    checkbox("Contour lines", true, &Canvas::setContours);
    checkbox("Chunk and tile grid", false, &Canvas::setGrid);
    checkbox("Layer colors", true, &Canvas::setLayersVisible);
    checkbox("View distance", false, &Canvas::setViewDistance);
    auto *distance = new QSpinBox;
    distance->setRange(2, 64);
    distance->setValue(12);
    distance->setPrefix("Render distance ");
    distance->setSuffix(" chunks");
    connect(distance, &QSpinBox::valueChanged, canvas_, &Canvas::setViewDistanceChunks);
    layout->addWidget(distance);
    checkbox("Walking distance", false, &Canvas::setWalkingDistance);
    outer->addStretch();
    // Long names must not widen the panel past its column; combo boxes elide them instead.
    for (auto *combo : panel->findChildren<QComboBox *>()) {
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(8);
        combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    // The tool options take the height of the page shown, not of the tallest page.
    const auto fitPage = [this](int index) {
        for (int i = 0; i < paintPages_->count(); ++i) {
            paintPages_->widget(i)->setSizePolicy(QSizePolicy::Preferred, i == index ? QSizePolicy::Preferred : QSizePolicy::Ignored);
        }
        paintPages_->adjustSize();
    };
    connect(paintPages_, &QStackedWidget::currentChanged, this, fitPage);
    fitPage(paintPages_->currentIndex());
    auto *scroll = new QScrollArea;
    scroll->setObjectName("InspectorScroll");
    scroll->setFixedWidth(304);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidgetResizable(true);
    scroll->setWidget(panel);
    return scroll;
}

QWidget *Editor::buildFooter() {
    auto *footer = new QFrame;
    footer->setObjectName("Footer");
    footer->setFixedHeight(41);
    auto *row = new QHBoxLayout(footer);
    row->setContentsMargins(14, 4, 14, 4);
    row->setSpacing(9);
    position_ = label("Move over the map to inspect a column", "Coordinates");
    row->addWidget(position_);
    row->addStretch();
    row->addWidget(label("Space + drag to pan    ·    Scroll to zoom", "Muted"));
    row->addSpacing(18);
    auto *minus = new QPushButton("−");
    minus->setFixedWidth(31);
    auto *plus = new QPushButton("+");
    plus->setFixedWidth(31);
    auto *fit = new QPushButton("Fit");
    zoom_ = label("100%", "Coordinates");
    zoom_->setAlignment(Qt::AlignCenter);
    zoom_->setFixedWidth(49);
    row->addWidget(minus);
    row->addWidget(zoom_);
    row->addWidget(plus);
    row->addWidget(fit);
    connect(minus, &QPushButton::clicked, this, [this] { canvas_->zoomBy(1.0 / 1.25); });
    connect(plus, &QPushButton::clicked, this, [this] { canvas_->zoomBy(1.25); });
    connect(fit, &QPushButton::clicked, canvas_, &Canvas::fitWorld);
    return footer;
}

void Editor::buildMenus() {
    auto *file = menuBar()->addMenu("&File");
    file->addAction("New world…", QKeySequence::New, this, &Editor::newWorld);
    file->addAction("Open project…", QKeySequence::Open, this, &Editor::chooseOpen);
    file->addAction("Save", QKeySequence::Save, this, [this] { save(); });
    file->addAction("Save as…", QKeySequence::SaveAs, this, [this] { save(true); });
    legacySave_ = file->addAction("Save as Java WorldPainter project…", this, &Editor::saveLegacy);
    file->addSeparator();
    file->addAction("Import height map…", this, &Editor::importHeight);
    file->addAction("Import terrain presets…", this, [this] { importTerrainPresets(); });
    file->addAction("Import layer presets…", this, [this] { importLayerPresets(); });
    file->addAction("Import Minecraft world…", this, &Editor::importMinecraft);
    file->addAction("Export to Minecraft…", QKeySequence(QStringLiteral("Ctrl+E")), this, &Editor::exportMinecraft);
    file->addAction("Export Overworld tiles…", this, &Editor::exportOverworldTiles);
    file->addAction("Merge terrain into a Minecraft copy…", this, &Editor::mergeMinecraft);
    file->addAction("Export height map…", this, &Editor::exportHeight);
    file->addSeparator();
    file->addAction("Close", QKeySequence::Close, this, &QWidget::close);
    auto *edit = menuBar()->addMenu("&Edit");
    auto *undo = document_.history().createUndoAction(this);
    auto *redo = document_.history().createRedoAction(this);
    undo->setShortcut(QKeySequence::Undo);
    redo->setShortcut(QKeySequence::Redo);
    edit->addAction(undo);
    edit->addAction(redo);
    edit->addSeparator();
    edit->addAction("Resize dimension…", this, &Editor::resizeWorld);
    edit->addAction("Dimension border…", this, &Editor::editDimensionEdges);
    auto *customTerrain = edit->addAction("Custom terrain…", this, &Editor::manageCustomTerrain);
    customTerrain->setObjectName("CustomTerrainAction");
    edit->addAction("Terrain layers…", this, &Editor::editTerrainLayers);
    edit->addAction("Ground Cover…", this, &Editor::manageGroundCover)->setObjectName("GroundCoverAction");
    edit->addAction("Plants…", this, &Editor::managePlants)->setObjectName("PlantsAction");
    edit->addAction("Custom Caves and Tunnels…", this, &Editor::manageTunnelLayers)->setObjectName("TunnelLayersAction");
    edit->addAction("Custom Objects…", this, &Editor::manageObjectLayers)->setObjectName("CustomObjectsAction");
    edit->addAction("Underground Pockets…", this, &Editor::manageUndergroundPockets)->setObjectName("UndergroundPocketsAction");
    edit->addAction("Combined Layers…", this, &Editor::manageCombinedLayers)->setObjectName("CombinedLayersAction");
    edit->addSeparator();
    auto *place = edit->addAction("Place object…", QKeySequence(QStringLiteral("O")), this, [this] { placeObject(); });
    place->setObjectName("PlaceObjectAction");
    place->setToolTip("Stamp a .schematic, .schem, .nbt, .bo2 or .bo3 file onto the map by hand");
    edit->addAction("Biome Studio…", this, &Editor::openBiomeStudio)->setObjectName("BiomeStudioAction");
    edit->addAction("Tree layers…", this, &Editor::manageTreeLayers)->setObjectName("TreeLayersAction");
    edit->addAction("Dimension export settings…", this, &Editor::editDimensionExportSettings)->setObjectName("DimensionExportSettingsAction");
    edit->addAction("Custom annotations…", this, &Editor::manageAnnotationLayers)->setObjectName("CustomAnnotationsAction");
    edit->addAction("Rotate dimension…", this, [this] { transformDimension(true); })->setObjectName("RotateDimensionAction");
    edit->addAction("Shift dimension…", this, [this] { transformDimension(false); })->setObjectName("ShiftDimensionAction");
    edit->addAction("Scale dimension…", this, [this] {
        bool ok = false;
        const int percent = QInputDialog::getInt(this, "Scale dimension",
            "Scale percentage. Elevation and layers are interpolated smoothly; terrain, biomes and annotations take the nearest column.",
            200, 1, 10000, 10, &ok);
        if (!ok || percent == 100) { return; }
        try { document_.scaleWorld(percent); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
    })->setObjectName("ScaleDimensionAction");
    edit->addAction("Change height…", this, [this] {
        // ChangeHeightDialog: the target platform, its build limits, and a height transform.
        struct PlatformChoice { const char *id; const char *name; std::vector<int> minimums; std::vector<int> maximums; int standardMin; int standardMax; };
        static const std::vector<PlatformChoice> platforms{
            {"org.pepsoft.mcregion", "Minecraft 1.1 (MCRegion)", {0}, {32, 64, 128, 256, 512, 1024, 2048}, 0, 128},
            {"org.pepsoft.anvil", "Minecraft 1.2 - 1.12", {0}, {256}, 0, 256},
            {"org.pepsoft.anvil.1.13", "Minecraft 1.15 - 1.16", {0}, {256}, 0, 256},
            {"org.pepsoft.anvil.1.17", "Minecraft 1.17", {0}, {256, 320, 512, 1024, 1536, 2032}, 0, 256},
            {"org.pepsoft.anvil.1.18", "Minecraft 1.18", {0, -64, -128, -256, -512, -1024, -2032}, {256, 320, 512, 1024, 1536, 2032}, -64, 320},
            {"org.pepsoft.anvil.1.19", "Minecraft 1.19 - 1.20.4", {0, -64, -128, -256, -512, -1024, -2032}, {256, 320, 512, 1024, 1536, 2032}, -64, 320},
            {"org.pepsoft.anvil.1.20.5", "Minecraft 1.20.5 - 1.21.10", {0, -64, -128, -256, -512, -1024, -2032}, {256, 320, 512, 1024, 1536, 2032}, -64, 320},
            {"org.pepsoft.anvil.1.21.11", "Minecraft 1.21.11", {0, -64, -128, -256, -512, -1024, -2032}, {256, 320, 512, 1024, 1536, 2032}, -64, 320},
            {"org.pepsoft.anvil.26.1", "Minecraft 26.1 or later", {0, -64, -128, -256, -512, -1024, -2032}, {256, 320, 512, 1024, 1536, 2032}, -64, 320}};
        const auto &world = document_.world();
        const int currentMin = world.heightMapBase;
        const int currentMax = world.maxHeight ? world.maxHeight : world.heightMapBase < 0 ? MaxY + 1 : 256;
        QDialog dialog(this);
        dialog.setWindowTitle("Change height");
        auto *form = new QFormLayout(&dialog);
        auto *platform = new QComboBox(&dialog);
        platform->setObjectName("ChangeHeightPlatform");
        for (const auto &choice : platforms) { platform->addItem(choice.name, QString::fromLatin1(choice.id)); }
        const auto current = document_.options().platform.isEmpty() ? QStringLiteral("org.pepsoft.anvil.1.21.11") : document_.options().platform;
        platform->setCurrentIndex(std::max(0, platform->findData(current)));
        auto *minimum = new QComboBox(&dialog);
        minimum->setObjectName("ChangeHeightMinimum");
        auto *maximum = new QComboBox(&dialog);
        maximum->setObjectName("ChangeHeightMaximum");
        const auto fillLimits = [&] {
            const auto &choice = platforms[std::size_t(std::max(0, platform->currentIndex()))];
            minimum->clear();
            maximum->clear();
            for (const int value : choice.minimums) { minimum->addItem(QString::number(value), value); }
            for (const int value : choice.maximums) { maximum->addItem(QString::number(value), value); }
            // Like ChangeHeightDialog.setPlatform: the highest minimum at or below the desired one, the lowest maximum at
            // or above the desired one.
            const int desiredMin = std::min(choice.standardMin, currentMin);
            int minIndex = 0;
            for (int i = 0; i < int(choice.minimums.size()); ++i) { if (choice.minimums[std::size_t(i)] <= desiredMin) { minIndex = i; break; } }
            minimum->setCurrentIndex(minIndex);
            const int desiredMax = std::max(choice.standardMax, currentMax);
            int maxIndex = int(choice.maximums.size()) - 1;
            for (int i = 0; i < int(choice.maximums.size()); ++i) { if (choice.maximums[std::size_t(i)] >= desiredMax) { maxIndex = i; break; } }
            maximum->setCurrentIndex(maxIndex);
            minimum->setEnabled(choice.minimums.size() > 1);
            maximum->setEnabled(choice.maximums.size() > 1);
        };
        fillLimits();
        connect(platform, &QComboBox::currentIndexChanged, &dialog, fillLimits);
        form->addRow("Map format", platform);
        form->addRow(QStringLiteral("Lowest build level (now %1)").arg(currentMin), minimum);
        form->addRow(QStringLiteral("Build height (now %1)").arg(currentMax), maximum);
        auto *scale = new QSpinBox(&dialog);
        scale->setRange(1, 1000);
        scale->setValue(100);
        scale->setSuffix(" %");
        auto *shift = new QSpinBox(&dialog);
        shift->setRange(-4096, 4096);
        shift->setSuffix(" blocks");
        form->addRow("Scale heights", scale);
        form->addRow("Then shift by", shift);
        auto *adjust = new QCheckBox("Adjust layer heights and Superflat settings", &dialog);
        adjust->setChecked(true);
        form->addRow(adjust);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        form->addRow(buttons);
        if (dialog.exec() != QDialog::Accepted) { return; }
        const int newMin = minimum->currentData().toInt(), newMax = maximum->currentData().toInt();
        std::optional<std::pair<int, int>> limits;
        if (newMin != currentMin || newMax != currentMax) { limits = std::pair(newMin, newMax); }
        try { document_.changeHeight(scale->value(), shift->value(), adjust->isChecked(), limits, platform->currentData().toString()); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
    })->setObjectName("ChangeHeightAction");
    edit->addAction("Place text…", QKeySequence(QStringLiteral("X")), this, &Editor::placeText)->setObjectName("PlaceTextAction");
    auto *exportAnnotations = edit->addAction("Export annotations as wool");
    exportAnnotations->setCheckable(true);
    connect(edit, &QMenu::aboutToShow, this, [this, exportAnnotations] {
        const QSignalBlocker blocker(exportAnnotations);
        exportAnnotations->setChecked(document_.world().annotationSettings.value_or(AnnotationSettings{}).exportAnnotations);
    });
    connect(exportAnnotations, &QAction::toggled, this, [this](bool exportWool) {
        auto settings = document_.world().annotationSettings.value_or(AnnotationSettings{});
        settings.exportAnnotations = exportWool;
        document_.setAnnotationSettings(std::move(settings));
    });
    edit->addAction("Underground biome…", this, &Editor::editUndergroundBiome);
    edit->addAction("Cave patches…", this, &Editor::editCavePatches)->setObjectName("CavePatchesAction");
    edit->addAction("Add dimension…", this, &Editor::newDimension);
    auto *selection = menuBar()->addMenu("&Selection");
    selection->addAction("Select all", QKeySequence::SelectAll, this, [this] { document_.setSelection(true); });
    selection->addAction("Clear selection", this, [this] { document_.setSelection(false); });
    selection->addAction("Copy selection…", this, &Editor::copySelection);
    auto *view = menuBar()->addMenu("&View");
    view->addAction("3D terrain preview", this, &Editor::openRelief);
    view->addAction("Reference images…", this, &Editor::manageOverlays);
    view->addAction("Fit world", QKeySequence(QStringLiteral("Ctrl+0")), canvas_, &Canvas::fitWorld);
    view->addAction("Zoom in", QKeySequence::ZoomIn, this, [this] { canvas_->zoomBy(1.25); });
    view->addAction("Zoom out", QKeySequence::ZoomOut, this, [this] { canvas_->zoomBy(1.0 / 1.25); });
    view->addSeparator();
    // Every edit, newest last; clicking one steps the project back or forward to that point.
    history_ = new QDockWidget("History", this);
    history_->setObjectName("HistoryDock");
    auto *historyView = new QUndoView(&document_.history(), history_);
    historyView->setObjectName("HistoryView");
    historyView->setEmptyLabel("Opened project");
    history_->setWidget(historyView);
    history_->setMinimumWidth(220);
    addDockWidget(Qt::RightDockWidgetArea, history_);
    history_->hide();
    auto *showHistory = history_->toggleViewAction();
    showHistory->setText("History panel");
    showHistory->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+H")));
    view->addAction(showHistory);
    menuBar()->addMenu("&Tools")->addAction("MCP connections…", this, &Editor::openMcp);
}

void Editor::selectTool(Tool tool) {
    static constexpr const char *hints[]{
        "Lift terrain. Secondary click lowers it.", "Lower terrain. Secondary click lifts it.",
        "Soften slopes and remove sharp edges.", "Level terrain to the elevation where you start.",
        "Raise a mountain. Secondary click digs a crater.", "Wear down exposed peaks and edges.",
        "Paint surface materials. Secondary click reapplies the terrain theme.",
        "Paint biome regions. Secondary click restores the automatic biome.", "Add a layer. Secondary click erases it.",
        "Fill connected terrain. Secondary click lowers the fluid level.",
        "Dry up water and lava. Secondary click restores the default water level.",
        "Pick a material from the map.", "Choose where players enter the world.", "Drag the map to move around.",
        "Grow a four-sided sandstone pyramid.", "Grow a sandstone pyramid rotated 45 degrees.",
        "Paint the selection. Secondary click removes columns from it.",
        "Start in water or lava and drag to carve a channel at that depth."};
    canvas_->endSelectionCopy();
    canvas_->endTextPlacement();
    canvas_->setTool(tool);
    tools_->button(int(tool))->setChecked(true);
    toolLabel_->setText(QString::fromLatin1(name(tool)));
    toolHint_->setText(QString::fromLatin1(hints[int(tool)]));
    int page = 0;
    switch (tool) {
        case Tool::Biome: page = 1; break;
        case Tool::Layer: page = 2; break;
        case Tool::Flood: page = 3; break;
        case Tool::Flatten: page = 4; break;
        default: break;
    }
    paintPages_->setCurrentIndex(page);
    paintMode_->setVisible(tool == Tool::Paint || tool == Tool::Biome || tool == Tool::Layer);
}

void Editor::adopt(World world, QString path) {
    adopt(Project{{{Overworld, std::move(world)}}}, std::move(path));
}

void Editor::adopt(Project project, QString path) {
    if (!path.isEmpty() && !path.startsWith(QFileInfo(autosaveFile()).absolutePath())) { rememberProject(path); }
    projectPath_ = std::move(path);
    document_.replace(std::move(project));
    legacySave_->setText(document_.hasLegacySource() ? "Save Java WorldPainter copy…" : "Save as Java WorldPainter project…");
    canvas_->setFocus();
}

void Editor::updateDimensionChoices() {
    const QSignalBlocker blocker(dimensions_);
    dimensionKeys_ = document_.dimensions();
    dimensions_->clear();
    for (const auto key : dimensionKeys_) { dimensions_->addItem(dimensionName(key)); }
    dimensions_->setCurrentIndex(int(dimensionKeys_.indexOf(document_.activeDimension())));
}

Editor::~Editor() {
    // The document outlives the widgets: clearing its undo stack on destruction must not update widgets already gone.
    disconnect(&document_.history(), nullptr, this, nullptr);
    disconnect(&document_, nullptr, this, nullptr);
}

void Editor::updateDocumentLabels() {
    const auto &world = document_.world();
    const auto mark = document_.history().isClean() ? QString{} : QStringLiteral("  •");
    worldName_->setText(world.name + mark);
    worldSize_->setText(QStringLiteral("%1 × %2 blocks").arg(world.bounds.width()).arg(world.bounds.height()));
    setWindowTitle(world.name + mark + QStringLiteral(" — WorldPainter Native"));
    {
        const QSignalBlocker blocker(dimensions_);
        dimensions_->setCurrentIndex(int(dimensionKeys_.indexOf(document_.activeDimension())));
    }
    {
        const QSignalBlocker blocker(materials_);
        materials_->clear();
        for (int i = 0; i < int(Terrain::Count); ++i) {
            const auto terrain = Terrain(i);
            if (!isCustomTerrain(terrain) || world.customTerrain.contains(terrain)) {
                materials_->addItem(swatch(world.terrainColor(terrain)), world.terrainName(terrain), i);
            }
        }
        materials_->setCurrentIndex(std::max(0, materials_->findData(int(canvas_->brush().terrain))));
        canvas_->brush().terrain = Terrain(materials_->currentData().toInt());
    }
    {
        const QSignalBlocker blocker(layers_);
        auto &brush = canvas_->brush();
        layers_->clear();
        for (auto layer : {Layer::Deciduous, Layer::Pine, Layer::Swamp, Layer::Jungle, Layer::Snow, Layer::Frost, Layer::Sand, Layer::Void, Layer::Lava, Layer::Resources,
                           Layer::Caverns, Layer::Chasms, Layer::Caves, Layer::ReadOnly, Layer::Populate, Layer::Annotations}) {
            layers_->addItem(swatch(color(layer)), QString::fromLatin1(name(layer)), int(layer));
        }
        for (auto it = world.groundCover.cbegin(); it != world.groundCover.cend(); ++it) {
            layers_->addItem(swatch(QColor::fromRgb(it->settings.color)), it->settings.name, it.key());
        }
        for (auto it = world.plantLayers.cbegin(); it != world.plantLayers.cend(); ++it) {
            layers_->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key());
            layers_->setItemData(layers_->count() - 1, int(CustomLayerTarget::Type::Plants), Qt::UserRole + 1);
        }
        for (auto it = world.tunnelLayers.cbegin(); it != world.tunnelLayers.cend(); ++it) {
            layers_->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key());
            layers_->setItemData(layers_->count() - 1, int(CustomLayerTarget::Type::Tunnel), Qt::UserRole + 1);
        }
        for (auto it = world.undergroundPockets.cbegin(); it != world.undergroundPockets.cend(); ++it) {
            layers_->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key());
            layers_->setItemData(layers_->count() - 1, int(CustomLayerTarget::Type::UndergroundPockets), Qt::UserRole + 1);
        }
        for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
            layers_->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key());
            layers_->setItemData(layers_->count() - 1, int(CustomLayerTarget::Type::Combined), Qt::UserRole + 1);
        }
        for (auto it = world.objectLayers.cbegin(); it != world.objectLayers.cend(); ++it) {
            layers_->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key());
            layers_->setItemData(layers_->count() - 1, int(CustomLayerTarget::Type::Objects), Qt::UserRole + 1);
        }
        const auto findCustom = [&](const QString &id, CustomLayerTarget::Type type) {
            if (id.isEmpty()) { return -1; }
            for (int i = 0; i < layers_->count(); ++i) {
                const auto data = layers_->itemData(i);
                if (data.metaType().id() == QMetaType::QString && data.toString() == id &&
                    layers_->itemData(i, Qt::UserRole + 1).toInt() == int(type)) { return i; }
            }
            return -1;
        };
        const int custom = std::max({findCustom(brush.groundCover, CustomLayerTarget::Type::GroundCover),
            findCustom(brush.groundCover, CustomLayerTarget::Type::Plants),
            findCustom(brush.groundCover, CustomLayerTarget::Type::Tunnel),
            findCustom(brush.undergroundPockets, CustomLayerTarget::Type::UndergroundPockets),
            findCustom(brush.undergroundPockets, CustomLayerTarget::Type::Objects),
            findCustom(brush.combinedLayer, CustomLayerTarget::Type::Combined)});
        if (custom < 0) { brush.groundCover.clear(); brush.undergroundPockets.clear(); brush.combinedLayer.clear(); }
        layers_->setCurrentIndex(custom >= 0 ? custom : layers_->findData(int(brush.layer)));
        annotationColors_->setVisible(custom < 0 && brush.layer == Layer::Annotations);
    }
    const bool spawnEditable = document_.activeDimension() == Overworld;
    tools_->button(int(Tool::Spawn))->setEnabled(spawnEditable);
    if (!spawnEditable && canvas_->brush().tool == Tool::Spawn) { selectTool(Tool::Pan); }
}

void Editor::manageCustomTerrain() {
    const auto &definitions = document_.world().customTerrain;
    int empty = int(Terrain::CustomFirst);
    while (empty < int(Terrain::CustomEnd) && definitions.contains(Terrain(empty))) { ++empty; }
    QDialog picker(this);
    picker.setObjectName("CustomTerrainPicker");
    auto *layout = form(picker, "Custom terrain");
    auto *choices = new QComboBox(&picker);
    choices->setObjectName("CustomTerrainSlots");
    if (empty < int(Terrain::CustomEnd)) { choices->addItem("New material", -1); }
    for (auto it = definitions.cbegin(); it != definitions.cend(); ++it) {
        choices->addItem(swatch(document_.world().terrainColor(it.key())), document_.world().terrainName(it.key()), int(it.key()));
    }
    if (isCustomTerrain(canvas_->brush().terrain)) {
        choices->setCurrentIndex(std::max(0, choices->findData(int(canvas_->brush().terrain))));
    }
    layout->addRow("Material", choices);
    enum { Duplicate = 2, Remove = 3, ImportPresets, ImportProject, ReplacePreset, ExportPreset };
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &picker);
    auto *edit = buttons->button(QDialogButtonBox::Ok);
    edit->setObjectName("Primary");
    auto *duplicate = buttons->addButton("Duplicate", QDialogButtonBox::ActionRole);
    auto *remove = buttons->addButton("Remove", QDialogButtonBox::ActionRole);
    auto *files = new QGridLayout;
    auto *importPresets = new QPushButton("Import presets…", &picker);
    auto *importProject = new QPushButton("Import from project…", &picker);
    auto *replace = new QPushButton("Replace from preset…", &picker);
    auto *exportPreset = new QPushButton("Export preset…", &picker);
    files->addWidget(importPresets, 0, 0);
    files->addWidget(importProject, 0, 1);
    files->addWidget(replace, 1, 0);
    files->addWidget(exportPreset, 1, 1);
    layout->addRow(files);
    const auto refresh = [&] {
        const int chosen = choices->currentData().toInt();
        const bool existing = chosen >= int(Terrain::CustomFirst);
        edit->setText(existing ? "Edit" : "Create");
        duplicate->setEnabled(existing && empty < int(Terrain::CustomEnd));
        remove->setEnabled(existing && !document_.usesTerrain(Terrain(chosen)));
        importPresets->setEnabled(empty < int(Terrain::CustomEnd));
        importProject->setEnabled(empty < int(Terrain::CustomEnd));
        replace->setEnabled(existing);
        exportPreset->setEnabled(existing);
    };
    connect(choices, &QComboBox::currentIndexChanged, &picker, refresh);
    connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
    connect(duplicate, &QPushButton::clicked, &picker, [&] { picker.done(Duplicate); });
    connect(remove, &QPushButton::clicked, &picker, [&] { picker.done(Remove); });
    connect(importPresets, &QPushButton::clicked, &picker, [&] { picker.done(ImportPresets); });
    connect(importProject, &QPushButton::clicked, &picker, [&] { picker.done(ImportProject); });
    connect(replace, &QPushButton::clicked, &picker, [&] { picker.done(ReplacePreset); });
    connect(exportPreset, &QPushButton::clicked, &picker, [&] { picker.done(ExportPreset); });
    layout->addRow(buttons);
    refresh();
    const int result = picker.exec(), chosen = choices->currentData().toInt();
    if (result == QDialog::Rejected) { return; }
    if (result == ImportPresets) { importTerrainPresets(); return; }
    if (result == ImportProject) { importTerrainFromProject(); return; }
    if (result == ReplacePreset) { importTerrainPresets({}, Terrain(chosen)); return; }
    if (result == ExportPreset) { exportTerrainPreset(Terrain(chosen)); return; }
    if (result == Remove) {
        try { document_.setCustomTerrain(Terrain(chosen), std::nullopt); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
        return;
    }
    const auto slot = Terrain(chosen < 0 || result == Duplicate ? empty : chosen);
    CustomTerrain material;
    if (chosen < 0) {
        material.rows.append({legacyTerrainMaterial(3, 0)});
    } else {
        material = definitions.value(Terrain(chosen));
        if (result == Duplicate) {
            material.name = "Copy of " + material.name;
            material.identity = QUuid::createUuid();
        }
    }
    if (const auto edited = editCustomTerrain(this, std::move(material))) {
        document_.setCustomTerrain(slot, edited);
        selectTerrainMaterial(slot);
    }
}

void Editor::selectTerrainMaterial(Terrain terrain) {
    materials_->setCurrentIndex(materials_->findData(int(terrain)));
    selectTool(Tool::Paint);
}

void Editor::manageGroundCover() {
    const auto &layers = document_.world().groundCover;
    QDialog picker(this);
    picker.setObjectName("GroundCoverPicker");
    auto *layout = form(picker, "Ground Cover");
    auto *choices = new QComboBox(&picker);
    choices->addItem("New Ground Cover", QString());
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
        choices->addItem(swatch(QColor::fromRgb(it->settings.color)), it->settings.name, it.key());
    }
    choices->setCurrentIndex(std::max(0, choices->findData(canvas_->brush().groundCover)));
    layout->addRow("Layer", choices);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &picker);
    auto *edit = buttons->button(QDialogButtonBox::Ok);
    auto *remove = buttons->addButton("Remove", QDialogButtonBox::ActionRole);
    auto *import = buttons->addButton("Import…", QDialogButtonBox::ActionRole);
    auto *exportPreset = buttons->addButton("Export…", QDialogButtonBox::ActionRole);
    enum { Remove = 2, Import, Export };
    const auto refresh = [&] {
        const bool existing = choices->currentIndex() > 0;
        edit->setText(existing ? "Edit" : "Create");
        remove->setEnabled(existing);
        exportPreset->setEnabled(existing);
    };
    connect(choices, &QComboBox::currentIndexChanged, &picker, refresh);
    connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
    connect(remove, &QPushButton::clicked, &picker, [&] { picker.done(Remove); });
    connect(import, &QPushButton::clicked, &picker, [&] { picker.done(Import); });
    connect(exportPreset, &QPushButton::clicked, &picker, [&] { picker.done(Export); });
    layout->addRow(buttons);
    refresh();
    const int result = picker.exec();
    if (result == QDialog::Rejected) { return; }
    auto id = choices->currentData().toString();
    if (result == Import) { importLayerPresets(); return; }
    if (result == Export) { exportLayerPreset(id, PresetKind::GroundCover); return; }
    if (result == Remove) {
        try { document_.setGroundCover(id, std::nullopt); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
        return;
    }
    auto settings = id.isEmpty() ? GroundCoverSettings{.material = {.name = "Gravel", .rows = {{legacyTerrainMaterial(13, 0)}}}}
                                 : layers.constFind(id)->settings;
    if (const auto edited = editGroundCover(this, std::move(settings))) {
        if (id.isEmpty()) { id = QUuid::createUuid().toString(QUuid::WithoutBraces); }
        try { document_.setGroundCover(id, edited); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); return; }
        layers_->setCurrentIndex(layers_->findData(id));
        selectTool(Tool::Layer);
    }
}

namespace {

// The Plants layer editor: name, colour, block rules and the occurrence and growth range of each plant.
std::optional<PlantLayer> editPlantLayer(QWidget *parent, PlantLayer layer) {
    QDialog dialog(parent);
    dialog.setObjectName("PlantLayerSettings");
    dialog.setWindowTitle("Plants layer");
    dialog.resize(560, 620);
    auto *layout = new QVBoxLayout(&dialog);
    auto *fields = new QFormLayout;
    auto *name = new QLineEdit(layer.name, &dialog);
    name->setObjectName("PlantLayerName");
    fields->addRow("Name", name);
    QColor color = QColor::fromRgb(layer.color);
    auto *colorButton = new QPushButton(&dialog);
    const auto showColor = [&] { colorButton->setIcon(swatch(color)); colorButton->setText(color.name()); };
    showColor();
    QObject::connect(colorButton, &QPushButton::clicked, &dialog, [&] {
        const auto chosen = QColorDialog::getColor(color, &dialog, "Layer colour");
        if (chosen.isValid()) { color = chosen; showColor(); }
    });
    fields->addRow("Colour", colorButton);
    auto *validOnly = new QCheckBox("Only place plants on blocks that can support them", &dialog);
    validOnly->setChecked(layer.onlyOnValidBlocks);
    fields->addRow(validOnly);
    auto *farmland = new QCheckBox("Turn the ground under crops into farmland", &dialog);
    farmland->setChecked(layer.generateFarmland);
    fields->addRow(farmland);
    layout->addLayout(fields);
    auto *filter = new QLineEdit(&dialog);
    filter->setPlaceholderText("Filter plants");
    layout->addWidget(filter);
    const auto &catalog = plantCatalog();
    auto *table = new QTableWidget(int(catalog.size()), 4, &dialog);
    table->setObjectName("PlantTable");
    table->setHorizontalHeaderLabels({"Plant", "Occurrence", "Growth from", "Growth to"});
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    layer.plants.resize(std::max<qsizetype>(layer.plants.size(), qsizetype(catalog.size())));
    for (int i = 0; i < int(catalog.size()); ++i) {
        const auto &spec = catalog[i];
        const auto setting = layer.plants[i].value_or(PlantSetting{0, spec.defaultGrowth, spec.defaultGrowth});
        auto *label = new QTableWidgetItem(QString::fromUtf8(spec.name));
        label->setFlags(label->flags() & ~Qt::ItemIsEditable);
        table->setItem(i, 0, label);
        auto *occurrence = new QSpinBox;
        occurrence->setRange(0, 32767);
        occurrence->setValue(setting.occurrence);
        table->setCellWidget(i, 1, occurrence);
        auto *from = new QSpinBox, *to = new QSpinBox;
        for (auto *growth : {from, to}) { growth->setRange(1, spec.maxGrowth); growth->setEnabled(spec.maxGrowth > 1); }
        from->setValue(std::clamp(setting.growthFrom, 1, spec.maxGrowth));
        to->setValue(std::clamp(setting.growthTo, 1, spec.maxGrowth));
        QObject::connect(from, &QSpinBox::valueChanged, to, [to](int value) { if (to->value() < value) { to->setValue(value); } });
        QObject::connect(to, &QSpinBox::valueChanged, from, [from](int value) { if (from->value() > value) { from->setValue(value); } });
        table->setCellWidget(i, 2, from);
        table->setCellWidget(i, 3, to);
    }
    QObject::connect(filter, &QLineEdit::textChanged, table, [table](const QString &text) {
        for (int i = 0; i < table->rowCount(); ++i) { table->setRowHidden(i, !table->item(i, 0)->text().contains(text, Qt::CaseInsensitive)); }
    });
    layout->addWidget(table, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) { return std::nullopt; }
    layer.name = name->text().trimmed();
    layer.color = color.rgba();
    layer.onlyOnValidBlocks = validOnly->isChecked();
    layer.generateFarmland = farmland->isChecked();
    for (int i = 0; i < int(catalog.size()); ++i) {
        const int occurrence = static_cast<QSpinBox *>(table->cellWidget(i, 1))->value();
        const int from = static_cast<QSpinBox *>(table->cellWidget(i, 2))->value();
        const int to = static_cast<QSpinBox *>(table->cellWidget(i, 3))->value();
        // Java keeps a settings entry for plants that were configured once; keep untouched ones as they were.
        if (occurrence == 0 && !layer.plants[i]) { continue; }
        layer.plants[i] = PlantSetting{occurrence, from, to};
    }
    return layer;
}

} // namespace

void Editor::manageObjectLayers() {
    const auto &layers = document_.world().objectLayers;
    QDialog picker(this);
    picker.setObjectName("CustomObjectsPicker");
    auto *layout = form(picker, "Custom Objects");
    auto *choices = new QComboBox(&picker);
    choices->addItem("New Custom Objects layer", QString());
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
        choices->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key());
    }
    choices->setCurrentIndex(std::max(0, choices->findData(canvas_->brush().undergroundPockets)));
    layout->addRow("Layer", choices);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &picker);
    auto *edit = buttons->button(QDialogButtonBox::Ok);
    auto *remove = buttons->addButton("Remove", QDialogButtonBox::ActionRole);
    auto *import = buttons->addButton("Import…", QDialogButtonBox::ActionRole);
    auto *exportPreset = buttons->addButton("Export…", QDialogButtonBox::ActionRole);
    enum { Remove = 2, Import, Export };
    const auto refresh = [&] {
        const bool existing = choices->currentIndex() > 0;
        edit->setText(existing ? "Edit" : "Create");
        remove->setEnabled(existing);
        exportPreset->setEnabled(existing);
    };
    connect(choices, &QComboBox::currentIndexChanged, &picker, refresh);
    connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
    connect(remove, &QPushButton::clicked, &picker, [&] { picker.done(Remove); });
    connect(import, &QPushButton::clicked, &picker, [&] { picker.done(Import); });
    connect(exportPreset, &QPushButton::clicked, &picker, [&] { picker.done(Export); });
    layout->addRow(buttons);
    refresh();
    const int result = picker.exec();
    if (result == QDialog::Rejected) { return; }
    auto id = choices->currentData().toString();
    if (result == Import) { importLayerPresets(); return; }
    if (result == Export) { exportLayerPreset(id, PresetKind::Objects); return; }
    if (result == Remove) {
        try { document_.setObjectLayer(id, std::nullopt); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
        return;
    }
    CustomObjectLayer settings;
    if (id.isEmpty()) {
        settings.name = "Custom objects";
        settings.description = "Custom objects";
    } else {
        settings = layers.value(id);
    }
    if (auto edited = editCustomObjectLayer(this, std::move(settings))) {
        if (id.isEmpty()) { id = edited->name + "." + QUuid::createUuid().toString(QUuid::Id128).left(16); }
        try { document_.setObjectLayer(id, std::move(edited)); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); return; }
        layers_->setCurrentIndex(layers_->findData(id));
        selectTool(Tool::Layer);
    }
}

void Editor::manageAnnotationLayers() {
    if (busy_) { return; }
    const auto &layers = document_.world().plantLayers;
    QDialog dialog(this);
    dialog.setObjectName("CustomAnnotationLayers");
    auto *layout = form(dialog, "Custom annotations");
    auto *choices = new QComboBox(&dialog);
    choices->setObjectName("AnnotationLayer");
    choices->addItem("New annotation layer", QString());
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
        if (it->annotation) { choices->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key()); }
    }
    choices->setCurrentIndex(std::max(0, choices->findData(canvas_->brush().groundCover)));
    layout->addRow("Layer", choices);
    auto *name = new QLineEdit(&dialog);
    name->setObjectName("AnnotationName");
    auto *description = new QLineEdit(&dialog);
    auto *colorButton = new QPushButton(&dialog);
    QRgb color = 0xffffff00;
    const auto showColor = [&] { colorButton->setIcon(swatch(QColor::fromRgb(color))); colorButton->setText(QColor::fromRgb(color).name()); };
    connect(colorButton, &QPushButton::clicked, &dialog, [&] {
        const auto chosen = QColorDialog::getColor(QColor::fromRgb(color), &dialog, "Annotation colour");
        if (chosen.isValid()) { color = chosen.rgb(); showColor(); }
    });
    layout->addRow("Name", name);
    layout->addRow("Description", description);
    layout->addRow("Colour", colorButton);
    const auto show = [&] {
        const auto id = choices->currentData().toString();
        const auto layer = layers.value(id, PlantLayer{.name = "My Custom Annotation", .description = "A custom annotations layer",
                                                       .color = 0xffffff00, .exportLayer = false, .annotation = true});
        name->setText(layer.name);
        description->setText(layer.description);
        color = layer.color;
        showColor();
    };
    connect(choices, &QComboBox::currentIndexChanged, &dialog, show);
    show();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto *remove = buttons->addButton("Remove", QDialogButtonBox::DestructiveRole);
    constexpr int Remove = 2;
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(remove, &QPushButton::clicked, &dialog, [&] { dialog.done(Remove); });
    const auto refresh = [&] { remove->setEnabled(choices->currentIndex() > 0); };
    connect(choices, &QComboBox::currentIndexChanged, &dialog, refresh);
    refresh();
    layout->addRow(buttons);
    const int result = dialog.exec();
    if (result == QDialog::Rejected) { return; }
    auto id = choices->currentData().toString();
    try {
        if (result == Remove) {
            document_.setPlantLayer(id, std::nullopt);
            return;
        }
        auto layer = layers.value(id, PlantLayer{.exportLayer = false, .annotation = true});
        layer.name = name->text();
        layer.description = description->text();
        layer.color = color;
        if (id.isEmpty()) { id = QUuid::createUuid().toString(QUuid::WithoutBraces); }
        document_.setPlantLayer(id, layer);
        auto &brush = canvas_->brush();
        brush.groundCover = id;
        brush.undergroundPockets.clear();
        brush.combinedLayer.clear();
        selectTool(Tool::Layer);
    } catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
}

void Editor::managePlants() {
    const auto &layers = document_.world().plantLayers;
    QDialog picker(this);
    picker.setObjectName("PlantsPicker");
    auto *layout = form(picker, "Plants");
    auto *choices = new QComboBox(&picker);
    choices->addItem("New Plants layer", QString());
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
        if (it->annotation) { continue; }
        choices->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key());
    }
    choices->setCurrentIndex(std::max(0, choices->findData(canvas_->brush().groundCover)));
    layout->addRow("Layer", choices);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &picker);
    auto *edit = buttons->button(QDialogButtonBox::Ok);
    auto *remove = buttons->addButton("Remove", QDialogButtonBox::ActionRole);
    auto *import = buttons->addButton("Import…", QDialogButtonBox::ActionRole);
    auto *exportPreset = buttons->addButton("Export…", QDialogButtonBox::ActionRole);
    enum { Remove = 2, Import, Export };
    const auto refresh = [&] {
        const bool existing = choices->currentIndex() > 0;
        edit->setText(existing ? "Edit" : "Create");
        remove->setEnabled(existing);
        exportPreset->setEnabled(existing);
    };
    connect(choices, &QComboBox::currentIndexChanged, &picker, refresh);
    connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
    connect(remove, &QPushButton::clicked, &picker, [&] { picker.done(Remove); });
    connect(import, &QPushButton::clicked, &picker, [&] { picker.done(Import); });
    connect(exportPreset, &QPushButton::clicked, &picker, [&] { picker.done(Export); });
    layout->addRow(buttons);
    refresh();
    const int result = picker.exec();
    if (result == QDialog::Rejected) { return; }
    auto id = choices->currentData().toString();
    if (result == Import) { importLayerPresets(); return; }
    if (result == Export) { exportLayerPreset(id, PresetKind::Plants); return; }
    if (result == Remove) {
        try { document_.setPlantLayer(id, std::nullopt); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
        return;
    }
    PlantLayer settings;
    if (id.isEmpty()) {
        settings.name = "Plants";
        settings.description = "A custom collection of plants";
        settings.plants.resize(qsizetype(plantCatalog().size()));
        settings.plants[0] = PlantSetting{1, 1, 1};
    } else {
        settings = layers.value(id);
    }
    if (auto edited = editPlantLayer(this, std::move(settings))) {
        if (id.isEmpty()) { id = edited->name + "." + QUuid::createUuid().toString(QUuid::Id128).left(16); }
        try { document_.setPlantLayer(id, std::move(edited)); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); return; }
        layers_->setCurrentIndex(layers_->findData(id));
        selectTool(Tool::Layer);
    }
}

void Editor::manageTunnelLayers() {
    const auto &layers = document_.world().tunnelLayers;
    QDialog picker(this);
    picker.setObjectName("TunnelLayersPicker");
    auto *layout = form(picker, "Caves and Tunnels");
    auto *choices = new QComboBox(&picker);
    choices->addItem("New Custom Cave/Tunnel layer", QString());
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
        choices->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key());
    }
    choices->setCurrentIndex(std::max(0, choices->findData(canvas_->brush().groundCover)));
    layout->addRow("Layer", choices);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &picker);
    auto *edit = buttons->button(QDialogButtonBox::Ok);
    auto *remove = buttons->addButton("Remove", QDialogButtonBox::ActionRole);
    auto *import = buttons->addButton("Import…", QDialogButtonBox::ActionRole);
    auto *exportPreset = buttons->addButton("Export…", QDialogButtonBox::ActionRole);
    enum { Remove = 2, Import, Export };
    const auto refresh = [&] {
        const bool existing = choices->currentIndex() > 0;
        edit->setText(existing ? "Edit" : "Create");
        remove->setEnabled(existing);
        exportPreset->setEnabled(existing);
    };
    connect(choices, &QComboBox::currentIndexChanged, &picker, refresh);
    connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
    connect(remove, &QPushButton::clicked, &picker, [&] { picker.done(Remove); });
    connect(import, &QPushButton::clicked, &picker, [&] { picker.done(Import); });
    connect(exportPreset, &QPushButton::clicked, &picker, [&] { picker.done(Export); });
    layout->addRow(buttons);
    refresh();
    const int result = picker.exec();
    if (result == QDialog::Rejected) { return; }
    auto id = choices->currentData().toString();
    if (result == Import) { importLayerPresets(); return; }
    if (result == Export) { exportLayerPreset(id, PresetKind::Tunnel); return; }
    if (result == Remove) {
        try { document_.setTunnelLayer(id, std::nullopt); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
        return;
    }
    TunnelLayer settings;
    if (id.isEmpty()) {
        settings.name = "Cave";
        settings.floorLevel = 32;
        settings.roofLevel = 16;
    } else {
        settings = layers.value(id);
    }
    if (auto edited = editTunnelLayer(this, std::move(settings), document_.world())) {
        if (id.isEmpty()) { id = edited->name + "." + QUuid::createUuid().toString(QUuid::Id128).left(16); }
        try { document_.setTunnelLayer(id, std::move(edited)); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); return; }
        layers_->setCurrentIndex(layers_->findData(id));
        selectTool(Tool::Layer);
    }
}

void Editor::manageUndergroundPockets() {
    const auto &world = document_.world();
    const auto &layers = world.undergroundPockets;
    QDialog picker(this);
    picker.setObjectName("UndergroundPocketsPicker");
    auto *layout = form(picker, "Underground Pockets");
    auto *choices = new QComboBox(&picker);
    choices->addItem("New Underground Pockets", QString());
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) { choices->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key()); }
    choices->setCurrentIndex(std::max(0, choices->findData(canvas_->brush().undergroundPockets)));
    layout->addRow("Layer", choices);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &picker);
    auto *edit = buttons->button(QDialogButtonBox::Ok);
    auto *remove = buttons->addButton("Remove", QDialogButtonBox::ActionRole);
    auto *import = buttons->addButton("Import…", QDialogButtonBox::ActionRole);
    auto *exportPreset = buttons->addButton("Export…", QDialogButtonBox::ActionRole);
    enum { Remove = 2, Import, Export };
    const auto refresh = [&] {
        const bool existing = choices->currentIndex() > 0;
        edit->setText(existing ? "Edit" : "Create");
        remove->setEnabled(existing);
        exportPreset->setEnabled(existing);
    };
    connect(choices, &QComboBox::currentIndexChanged, &picker, refresh);
    connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
    connect(remove, &QPushButton::clicked, &picker, [&] { picker.done(Remove); });
    connect(import, &QPushButton::clicked, &picker, [&] { picker.done(Import); });
    connect(exportPreset, &QPushButton::clicked, &picker, [&] { picker.done(Export); });
    layout->addRow(buttons);
    refresh();
    const int result = picker.exec();
    if (result == QDialog::Rejected) { return; }
    auto id = choices->currentData().toString();
    if (result == Import) { importLayerPresets(); return; }
    if (result == Export) { exportLayerPreset(id, PresetKind::UndergroundPockets); return; }
    if (result == Remove) {
        try { document_.setUndergroundPockets(id, std::nullopt); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
        return;
    }
    if (const auto edited = editUndergroundPockets(this, id.isEmpty()
            ? UndergroundPockets{.palette = "Custom Layers", .minimum = world.heightMapBase + 1, .maximum = 48} : *layers.constFind(id), world)) {
        if (id.isEmpty()) { id = QUuid::createUuid().toString(QUuid::WithoutBraces); }
        try { document_.setUndergroundPockets(id, edited); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); return; }
        for (int i = 0; i < layers_->count(); ++i) {
            if (layers_->itemData(i, Qt::UserRole + 1).toInt() == int(CustomLayerTarget::Type::UndergroundPockets) &&
                layers_->itemData(i).toString() == id) {
                layers_->setCurrentIndex(i);
                break;
            }
        }
        selectTool(Tool::Layer);
    }
}

void Editor::transformDimension(bool rotate) {
    if (busy_) { return; }
    QDialog dialog(this);
    dialog.setObjectName(rotate ? "RotateDimension" : "ShiftDimension");
    dialog.setWindowTitle(rotate ? "Rotate dimension" : "Shift dimension");
    auto *form = new QFormLayout(&dialog);
    auto *angle = new QComboBox;
    angle->addItem("90° clockwise", 90);
    angle->addItem("180°", 180);
    angle->addItem("90° anticlockwise", 270);
    const auto spin = [] {
        auto *box = new QSpinBox;
        box->setRange(-30000000, 30000000);
        box->setSingleStep(128);
        box->setSuffix(" blocks");
        return box;
    };
    auto *east = spin(), *south = spin();
    if (rotate) {
        form->addRow("Rotation", angle);
        form->addRow(new QLabel("The dimension turns around the origin. Overlay images keep their orientation."));
    } else {
        form->addRow("East", east);
        form->addRow("South", south);
        form->addRow(new QLabel("Like WorldPainter, the dimension moves in whole tiles of 128 blocks."));
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) { return; }
    try {
        document_.transformWorld(rotate ? angle->currentData().toInt() : 0, rotate ? QPoint() : QPoint(east->value(), south->value()));
    } catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
}

void Editor::manageTreeLayers() {
    if (busy_) { return; }
    QDialog dialog(this);
    dialog.setObjectName("TreeLayerSettings");
    dialog.setWindowTitle("Tree layers");
    auto *form = new QFormLayout(&dialog);
    auto *layer = new QComboBox;
    layer->setObjectName("TreeLayer");
    for (const auto tree : TreeLayers) { layer->addItem(swatch(color(tree)), QString::fromLatin1(name(tree)), int(tree)); }
    if (treeLayerIndex(canvas_->brush().layer) >= 0) { layer->setCurrentIndex(treeLayerIndex(canvas_->brush().layer)); }
    form->addRow("Layer", layer);
    const auto spin = [](int minimum, int maximum) {
        auto *box = new QSpinBox;
        box->setRange(minimum, maximum);
        return box;
    };
    auto *minimum = spin(0, 15);
    minimum->setToolTip("Grow trees everywhere at this intensity, even where the layer is not painted");
    auto *chance = spin(1, 1000000);
    chance->setToolTip("A column with intensity n grows a tree with a chance of n squared in this many");
    auto *water = spin(0, 384);
    water->setToolTip("The deepest water a tree may stand in");
    auto *cap = spin(0, 15);
    cap->setToolTip("The highest intensity used for the tree density");
    auto *incidence = spin(1, 10000);
    incidence->setToolTip("One in this many blocks around a tree may grow a mushroom");
    auto *mushrooms = new QDoubleSpinBox;
    mushrooms->setDecimals(6);
    mushrooms->setRange(0, 1);
    mushrooms->setSingleStep(0.01);
    mushrooms->setToolTip("The noise level above which mushrooms grow around trees; higher means fewer mushrooms");
    form->addRow("Minimum intensity", minimum);
    form->addRow("Tree chance (1 in)", chance);
    form->addRow("Maximum water depth", water);
    form->addRow("Intensity cap", cap);
    form->addRow("Mushroom incidence (1 in)", incidence);
    form->addRow("Mushroom threshold", mushrooms);
    const auto show = [&] {
        const auto tree = Layer(layer->currentData().toInt());
        const auto settings = document_.world().treeSettings[treeLayerIndex(tree)].value_or(defaultTreeLayerSettings(tree));
        minimum->setValue(settings.minimumLevel);
        chance->setValue(settings.treeChance);
        water->setValue(settings.maxWaterDepth);
        cap->setValue(std::min(settings.layerStrengthCap, 15));
        incidence->setValue(settings.mushroomIncidence);
        mushrooms->setValue(settings.mushroomChance);
    };
    connect(layer, &QComboBox::currentIndexChanged, &dialog, show);
    show();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    constexpr int Defaults = 2;
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, &dialog, [&] { dialog.done(Defaults); });
    form->addRow(buttons);
    const int result = dialog.exec();
    if (result == QDialog::Rejected) { return; }
    const auto tree = Layer(layer->currentData().toInt());
    std::optional<TreeLayerSettings> settings;
    if (result != Defaults) {
        auto edited = document_.world().treeSettings[treeLayerIndex(tree)].value_or(defaultTreeLayerSettings(tree));
        edited.minimumLevel = minimum->value();
        edited.treeChance = chance->value();
        edited.maxWaterDepth = water->value();
        // An uncapped layer keeps Java's "no cap" value unless the cap was lowered.
        if (cap->value() < 15 || edited.layerStrengthCap < 15) { edited.layerStrengthCap = cap->value(); }
        edited.mushroomIncidence = incidence->value();
        if (std::abs(double(edited.mushroomChance) - mushrooms->value()) > 5e-7) { edited.mushroomChance = float(mushrooms->value()); }
        const bool unchangedDefaults = !document_.world().treeSettings[treeLayerIndex(tree)] && edited == defaultTreeLayerSettings(tree);
        if (!unchangedDefaults) { settings = edited; }
    }
    try { document_.setTreeLayerSettings(tree, settings); }
    catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
}

void Editor::openBiomeStudio() {
    if (busy_) { return; }
    BiomeStudioDialog studio(document_, this);
    studio.exec();
    updateDocumentLabels();
}

void Editor::manageCombinedLayers() {
    if (busy_) { return; }
    const auto &world = document_.world();
    QDialog picker(this);
    picker.setObjectName("CombinedLayerPicker");
    auto *pickerLayout = form(picker, "Combined Layers");
    auto *choices = new QComboBox(&picker);
    choices->addItem("New Combined Layer", QString{});
    for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
        choices->addItem(swatch(QColor::fromRgb(it->color)), it->name, it.key());
    }
    choices->setCurrentIndex(std::max(0, choices->findData(canvas_->brush().combinedLayer)));
    pickerLayout->addRow("Layer", choices);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &picker);
    auto *removeLayer = buttons->addButton("Remove", QDialogButtonBox::DestructiveRole);
    constexpr int Remove = 2;
    auto *applyLayer = buttons->addButton("Apply", QDialogButtonBox::ActionRole);
    applyLayer->setObjectName("ApplyCombinedLayer");
    applyLayer->setToolTip("Replace this layer's paint with its terrain, biome and component layers");
    constexpr int Apply = 3;
    auto *exportLayer = buttons->addButton("Export…", QDialogButtonBox::ActionRole);
    exportLayer->setObjectName("ExportCombinedLayer");
    auto *importLayer = buttons->addButton("Import…", QDialogButtonBox::ActionRole);
    importLayer->setObjectName("ImportCombinedLayer");
    constexpr int Export = 4, Import = 5;
    const auto refresh = [&] {
        const bool existing = choices->currentIndex() > 0;
        buttons->button(QDialogButtonBox::Ok)->setText(existing ? "Edit" : "Create");
        removeLayer->setEnabled(existing);
        applyLayer->setEnabled(existing);
        exportLayer->setEnabled(existing);
    };
    connect(choices, &QComboBox::currentIndexChanged, &picker, refresh);
    connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
    connect(removeLayer, &QPushButton::clicked, &picker, [&] { picker.done(Remove); });
    connect(applyLayer, &QPushButton::clicked, &picker, [&] { picker.done(Apply); });
    connect(exportLayer, &QPushButton::clicked, &picker, [&] { picker.done(Export); });
    connect(importLayer, &QPushButton::clicked, &picker, [&] { picker.done(Import); });
    pickerLayout->addRow(buttons);
    refresh();
    const int result = picker.exec();
    if (result == QDialog::Rejected) { return; }
    auto id = choices->currentData().toString();
    if (result == Export) { exportLayerPreset(id, PresetKind::Combined); return; }
    if (result == Import) { importLayerPresets({}); return; }
    if (result == Apply) {
        try { document_.applyCombinedLayer(id); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
        return;
    }
    if (result == Remove) {
        try { document_.setCombinedLayer(id, std::nullopt); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
        return;
    }
    auto settings = id.isEmpty() ? CombinedLayer{.description = "A combined layer", .palette = "Custom Layers", .color = 0xffffa500}
                                 : world.combinedLayers.value(id);
    QDialog dialog(this);
    dialog.setObjectName("CombinedLayerSettings");
    auto *layout = form(dialog, id.isEmpty() ? "New Combined Layer" : "Edit Combined Layer");
    auto *name = new QLineEdit(settings.name, &dialog);
    name->setObjectName("CombinedLayerName");
    layout->addRow("Name", name);
    auto *terrain = new QComboBox(&dialog);
    terrain->addItem("None", QString{});
    for (int i = 0; i < int(Terrain::Count); ++i) {
        const auto material = Terrain(i);
        if (!isCustomTerrain(material) || world.customTerrain.contains(material)) {
            terrain->addItem(swatch(world.terrainColor(material)), world.terrainName(material), javaTerrainName(material));
        }
    }
    if (terrain->findData(settings.terrain) < 0) { terrain->addItem(settings.terrain, settings.terrain); }
    terrain->setCurrentIndex(terrain->findData(settings.terrain));
    layout->addRow("Terrain", terrain);
    auto *biome = new QComboBox(&dialog);
    biome->addItem("None", -1);
    for (int i = 0; i < int(Biome::Count); ++i) { biome->addItem(swatch(color(Biome(i))), QString::fromLatin1(wp::name(Biome(i))), int(JavaBiomeIds[i])); }
    if (biome->findData(settings.biome) < 0) { biome->addItem(QString::number(settings.biome), settings.biome); }
    biome->setCurrentIndex(biome->findData(settings.biome));
    layout->addRow("Biome", biome);
    auto *surface = new QCheckBox("Apply terrain and biome on export", &dialog);
    auto *enabled = new QCheckBox("Include in Minecraft export", &dialog);
    auto *hidden = new QCheckBox("Hide paint on the map", &dialog);
    surface->setChecked(settings.applyTerrainAndBiome);
    enabled->setChecked(settings.exportLayer);
    hidden->setChecked(settings.hidden);
    layout->addRow(surface);
    layout->addRow(enabled);
    auto *appearance = new QHBoxLayout;
    auto *paint = new QPushButton("Paint colour…", &dialog);
    paint->setIcon(swatch(QColor::fromRgb(settings.color)));
    connect(paint, &QPushButton::clicked, &dialog, [&] {
        const auto selected = QColorDialog::getColor(QColor::fromRgb(settings.color), &dialog);
        if (selected.isValid()) { settings.color = selected.rgb(); paint->setIcon(swatch(selected)); }
    });
    auto *opacity = new QDoubleSpinBox(&dialog);
    opacity->setRange(0, 100);
    opacity->setDecimals(2);
    opacity->setSuffix("%");
    opacity->setValue(settings.opacity * 100.0);
    const double originalOpacity = opacity->value();
    appearance->addWidget(paint);
    appearance->addWidget(new QLabel("Opacity", &dialog));
    appearance->addWidget(opacity);
    appearance->addWidget(hidden);
    layout->addRow(appearance);
    auto *table = new QTableWidget(0, 2, &dialog);
    table->setObjectName("CombinedLayerComponents");
    table->setHorizontalHeaderLabels({"Layer", "Weight"});
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setMinimumSize(420, 160);
    layout->addRow(table);
    const auto available = combinedLayerComponents(world);
    using Components = QVector<CombinedLayer::Component>;
    const auto readRows = [&] {
        Components rows = settings.components;
        for (int row = 0; row < table->rowCount(); ++row) {
            const auto *weight = qobject_cast<QDoubleSpinBox *>(table->cellWidget(row, 1));
            if (weight->value() != weight->property("initialPercent").toDouble()) { rows[row].factor = float(weight->value() / 100.0); }
        }
        return rows;
    };
    const auto displayRows = [&] {
        table->setRowCount(0);
        for (const auto &component : settings.components) {
            const auto item = std::find_if(available.cbegin(), available.cend(), [&](const auto &candidate) { return candidate.second.id == component.id; });
            const int row = table->rowCount();
            table->insertRow(row);
            table->setItem(row, 0, new QTableWidgetItem(item == available.cend() ? component.id : item->first));
            auto *weight = new QDoubleSpinBox(table);
            weight->setDecimals(5);
            weight->setSuffix("%");
            const double percent = component.factor * 100.0;
            weight->setRange(std::min(1.0, percent), std::max(1500.0, percent));
            weight->setValue(percent);
            weight->setProperty("initialPercent", weight->value());
            table->setCellWidget(row, 1, weight);
        }
    };
    auto *controls = new QHBoxLayout;
    auto *componentPicker = new QComboBox(&dialog);
    componentPicker->setObjectName("CombinedComponentPicker");
    for (const auto &[label, component] : available) {
        if (component.id != id) { componentPicker->addItem(label, component.id); }
    }
    controls->addWidget(componentPicker, 1);
    auto *add = new QPushButton("Add", &dialog);
    add->setObjectName("AddCombinedComponent");
    auto *remove = new QPushButton("Remove", &dialog);
    auto *up = new QPushButton("Move up", &dialog);
    auto *down = new QPushButton("Move down", &dialog);
    for (auto *button : {add, remove, up, down}) { controls->addWidget(button); }
    layout->addRow(controls);
    const auto updateControls = [&] {
        const int row = table->currentRow();
        const auto selected = componentPicker->currentData().toString();
        add->setEnabled(!selected.isEmpty() && std::none_of(settings.components.cbegin(), settings.components.cend(),
                                                           [&](const auto &component) { return component.id == selected; }));
        remove->setEnabled(row >= 0);
        up->setEnabled(row > 0);
        down->setEnabled(row >= 0 && row + 1 < table->rowCount());
    };
    const auto changeRows = [&](int offset) {
        const int row = table->currentRow();
        settings.components = readRows();
        if (offset) { settings.components.swapItemsAt(row, row + offset); }
        else { settings.components.removeAt(row); }
        displayRows();
        if (!settings.components.isEmpty()) { table->selectRow(std::min(row + offset, int(settings.components.size()) - 1)); }
        updateControls();
    };
    connect(add, &QPushButton::clicked, &dialog, [&] {
        const auto selected = componentPicker->currentData().toString();
        const auto item = std::find_if(available.cbegin(), available.cend(), [&](const auto &candidate) { return candidate.second.id == selected; });
        if (item == available.cend()) { return; }
        settings.components = readRows();
        settings.components.push_back(item->second);
        displayRows();
        table->selectRow(table->rowCount() - 1);
        updateControls();
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] { changeRows(0); });
    connect(up, &QPushButton::clicked, &dialog, [&] { changeRows(-1); });
    connect(down, &QPushButton::clicked, &dialog, [&] { changeRows(1); });
    connect(table, &QTableWidget::itemSelectionChanged, &dialog, updateControls);
    connect(componentPicker, &QComboBox::currentIndexChanged, &dialog, updateControls);
    displayRows();
    updateControls();
    if (id.isEmpty()) { id = QUuid::createUuid().toString(QUuid::WithoutBraces); }
    auto *saveButtons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    connect(saveButtons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(saveButtons, &QDialogButtonBox::accepted, &dialog, [&] {
        settings.name = name->text();
        settings.terrain = terrain->currentData().toString();
        settings.biome = biome->currentData().toInt();
        settings.applyTerrainAndBiome = surface->isChecked();
        settings.exportLayer = enabled->isChecked();
        settings.hidden = hidden->isChecked();
        if (opacity->value() != originalOpacity) { settings.opacity = float(opacity->value() / 100.0); }
        settings.components = readRows();
        try { document_.setCombinedLayer(id, settings); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); return; }
        dialog.accept();
    });
    layout->addRow(saveButtons);
    if (dialog.exec() == QDialog::Accepted) {
        layers_->setCurrentIndex(layers_->findData(id));
        selectTool(Tool::Layer);
    }
}

bool Editor::placeObject(QString path) {
    if (path.isEmpty()) {
        QStringList patterns;
        for (const auto &suffix : customObjectFileSuffixes()) { patterns.append("*." + suffix); }
        path = QFileDialog::getOpenFileName(this, "Place an object", layerPresetDirectory_,
                                            QStringLiteral("Objects (%1)").arg(patterns.join(' ')));
        if (path.isEmpty()) { return false; }
    }
    try { canvas_->beginObjectPlacement(loadCustomObject(path)); }
    catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); return false; }
    return true;
}

void Editor::placeText() {
    if (busy_) { return; }
    auto paint = canvas_->brush();
    if (paint.tool != Tool::Paint && paint.tool != Tool::Biome && paint.tool != Tool::Layer) {
        paint.tool = Tool::Layer;
        paint.layer = Layer::Annotations;
        paint.groundCover.clear();
        paint.undergroundPockets.clear();
        paint.combinedLayer.clear();
    }
    const auto &world = document_.world();
    auto settings = world.annotationSettings.value_or(AnnotationSettings{});
    QDialog dialog(this);
    dialog.setObjectName("PlaceTextDialog");
    auto *layout = form(dialog, "Place text");
    auto *text = new QPlainTextEdit(&dialog);
    text->setObjectName("MapText");
    text->setMinimumSize(320, 105);
    layout->addRow("Text", text);
    auto *family = new QFontComboBox(&dialog);
    family->setCurrentFont(QFont(settings.font == u"SansSerif" || settings.font.isEmpty() ? QStringLiteral("Sans Serif") : settings.font));
    layout->addRow("Font", family);
    auto *size = new QSpinBox(&dialog);
    size->setRange(1, MaxExtent / 2);
    size->setValue(settings.size);
    size->setSuffix(" blocks");
    layout->addRow("Font size", size);
    auto *style = new QHBoxLayout;
    auto *bold = new QCheckBox("Bold", &dialog);
    auto *italic = new QCheckBox("Italic", &dialog);
    style->addWidget(bold);
    style->addWidget(italic);
    style->addStretch();
    layout->addRow(style);
    auto *rotation = new QComboBox(&dialog);
    rotation->setObjectName("TextRotation");
    rotation->addItems({"East", "North", "West", "South"});
    layout->addRow("Text direction", rotation);
    auto *annotation = new QComboBox(&dialog);
    const bool notes = paint.tool == Tool::Layer && paint.layer == Layer::Annotations && paint.groundCover.isEmpty() &&
                       paint.undergroundPockets.isEmpty() && paint.combinedLayer.isEmpty();
    if (notes) {
        for (int i = 1; i <= 15; ++i) { annotation->addItem(swatch(annotationColor(i)), QString::fromLatin1(annotationColorName(i)), i); }
        annotation->setCurrentIndex(annotation->findData(paint.annotation));
        layout->addRow("Colour", annotation);
    } else {
        QString target;
        if (paint.tool == Tool::Paint) { target = world.terrainName(paint.terrain); }
        else if (paint.tool == Tool::Biome) { target = QString::fromLatin1(wp::name(paint.biome)); }
        else if (!paint.groundCover.isEmpty()) { target = world.groundCover.value(paint.groundCover).settings.name; }
        else if (!paint.undergroundPockets.isEmpty()) { target = world.undergroundPockets.value(paint.undergroundPockets).name; }
        else if (!paint.combinedLayer.isEmpty()) { target = world.combinedLayers.value(paint.combinedLayer).name; }
        else { target = QString::fromLatin1(wp::name(paint.layer)); }
        layout->addRow("Paint", new QLabel(target, &dialog));
    }
    text->setFocus();
    if (!accept(dialog, layout, "Place on map") || text->toPlainText().trimmed().isEmpty()) { return; }
    auto font = family->currentFont();
    font.setPixelSize(size->value());
    font.setBold(bold->isChecked());
    font.setItalic(italic->isChecked());
    font.setStyleStrategy(QFont::NoAntialias);
    settings.font = font.family();
    settings.size = size->value();
    QColor preview;
    if (notes) {
        paint.annotation = annotation->currentData().toInt();
        preview = annotationColor(paint.annotation);
    } else if (paint.tool == Tool::Paint) { preview = world.terrainColor(paint.terrain); }
    else if (paint.tool == Tool::Biome) { preview = color(paint.biome); }
    else if (!paint.groundCover.isEmpty()) { preview = QColor::fromRgb(world.groundCover.value(paint.groundCover).settings.color); }
    else if (!paint.undergroundPockets.isEmpty()) { preview = QColor::fromRgb(world.undergroundPockets.value(paint.undergroundPockets).color); }
    else if (!paint.combinedLayer.isEmpty()) { preview = QColor::fromRgb(world.combinedLayers.value(paint.combinedLayer).color); }
    else { preview = color(paint.layer); }
    auto image = textImage(text->toPlainText(), font, preview);
    if (image.isNull()) { return; }
    const int angle = rotation->currentIndex();
    const std::array<QPoint, 4> anchors{QPoint{}, QPoint(0, image.width() - 1), QPoint(image.width() - 1, image.height() - 1),
                                       QPoint(image.height() - 1, 0)};
    if (angle) { image = image.transformed(QTransform().rotate(-90 * angle), Qt::FastTransformation); }
    canvas_->beginTextPlacement(std::move(image), anchors[angle], paint, std::move(settings));
    toolLabel_->setText("Place text");
    toolHint_->setText("Click the map to place the text. Press Escape to cancel.");
}

bool Editor::importLayerPresets(QStringList paths) {
    if (busy_) { return false; }
    if (paths.isEmpty()) {
        const auto initial = layerPresetDirectory_.isEmpty()
            ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) : layerPresetDirectory_;
        paths = QFileDialog::getOpenFileNames(this, "Import layer presets", initial, "WorldPainter layer presets (*.layer)");
    }
    if (paths.isEmpty()) { return false; }
    QMap<QString, CustomLayerPreset> presets;
    QStringList errors;
    for (const auto &path : paths) {
        try {
            auto [id, settings] = readJavaLayerPreset(path);
            if (document_.world().hasCustomLayer(id) || presets.contains(id)) {
                throw std::runtime_error("A layer with this identity is already present.");
            }
            presets.insert(id, std::move(settings));
        } catch (const std::exception &error) {
            errors.append(QStringLiteral("Could not read %1. %2").arg(QFileInfo(path).fileName(), QString::fromUtf8(error.what())));
        }
    }
    const int count = presets.size();
    if (count > 0) {
        const auto first = presets.firstKey();
        try { document_.importLayerPresets(std::move(presets)); }
        catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); return false; }
        if (count == 1) {
            layers_->setCurrentIndex(layers_->findData(first));
            selectTool(Tool::Layer);
        }
        layerPresetDirectory_ = QFileInfo(paths.constLast()).absolutePath();
    }
    if (!errors.isEmpty()) { showError(errors.join("\n")); }
    return count > 0;
}

void Editor::exportLayerPreset(const QString &id, PresetKind kind) {
    const auto &world = document_.world();
    const bool pockets = kind == PresetKind::UndergroundPockets;
    const bool exists = kind == PresetKind::Tunnel ? world.tunnelLayers.contains(id)
                      : kind == PresetKind::Objects ? world.objectLayers.contains(id) : kind == PresetKind::Plants ? world.plantLayers.contains(id)
                      : kind == PresetKind::Combined ? world.combinedLayers.contains(id)
                      : pockets ? world.undergroundPockets.contains(id) : world.groundCover.contains(id);
    if (!exists) { return; }
    const auto layerName = kind == PresetKind::Tunnel ? world.tunnelLayers.value(id).name
                         : kind == PresetKind::Objects ? world.objectLayers.value(id).name : kind == PresetKind::Plants ? world.plantLayers.value(id).name
                         : kind == PresetKind::Combined ? world.combinedLayers.value(id).name
                         : pockets ? world.undergroundPockets.value(id).name : world.groundCover.value(id).settings.name;
    const auto folder = layerPresetDirectory_.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) : layerPresetDirectory_;
    QFileDialog dialog(this, "Export layer preset", folder, "WorldPainter layer presets (*.layer)");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix("layer");
    dialog.selectFile(safeFolderName(layerName) + ".layer");
    if (dialog.exec() != QDialog::Accepted) { return; }
    auto path = dialog.selectedFiles().first();
    if (!path.endsWith(".layer", Qt::CaseInsensitive)) {
        path += ".layer";
        if (QFileInfo::exists(path) && QMessageBox::question(this, "Replace layer preset",
                QStringLiteral("Replace %1?").arg(QFileInfo(path).fileName())) != QMessageBox::Yes) { return; }
    }
    const auto sharedMaterial = [&](CustomTerrain material) {
        for (const auto &terrain : world.customTerrain) {
            if (!material.identity.isNull() && material.identity == terrain.identity) { return terrain; }
        }
        return material;
    };
    try {
        if (kind == PresetKind::Tunnel) {
            writeJavaTunnelLayerPreset(id, world.tunnelLayers.value(id), path);
        } else if (kind == PresetKind::Objects) {
            writeJavaObjectLayerPreset(world.objectLayers.value(id), path);
        } else if (kind == PresetKind::Plants) {
            writeJavaPlantLayerPreset(id, world.plantLayers.value(id), path);
        } else if (kind == PresetKind::Combined) {
            writeJavaCombinedLayerPreset(id, world, path);
        } else if (pockets) {
            auto settings = world.undergroundPockets.value(id);
            if (settings.material) { settings.material = sharedMaterial(*settings.material); }
            writeJavaUndergroundPocketsPreset(id, settings, path);
        } else {
            auto settings = world.groundCover.value(id).settings;
            settings.material = sharedMaterial(std::move(settings.material));
            writeJavaGroundCoverPreset(id, settings, path);
        }
    }
    catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); return; }
    layerPresetDirectory_ = QFileInfo(path).absolutePath();
}

bool Editor::importTerrainPresets(QStringList paths, std::optional<Terrain> replace) {
    if (busy_) { return false; }
    if (!replace && document_.world().customTerrain.size() == CustomTerrainCount) {
        showError("All custom terrain slots are in use.");
        return false;
    }
    if (paths.isEmpty()) {
        const auto folder = terrainPresetDirectory_.isEmpty() ?
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) : terrainPresetDirectory_;
        const QString filter = "WorldPainter terrain presets (*.terrain)";
        if (replace) {
            const auto path = QFileDialog::getOpenFileName(this, "Replace custom terrain", folder, filter);
            if (!path.isEmpty()) { paths.append(path); }
        } else {
            paths = QFileDialog::getOpenFileNames(this, "Import terrain presets", folder, filter);
        }
    }
    if (paths.isEmpty()) { return false; }
    QVector<CustomTerrain> presets;
    QStringList errors;
    for (const auto &path : paths) {
        try { presets.append(readJavaTerrainPreset(path)); }
        catch (const std::exception &error) {
            errors.append(QStringLiteral("Could not read %1. %2").arg(QFileInfo(path).fileName(), QString::fromUtf8(error.what())));
        }
    }
    if (!replace && presets.size() > CustomTerrainCount - document_.world().customTerrain.size()) {
        errors.prepend("There are not enough free custom terrain slots for these presets.");
        showError(errors.join("\n"));
        return false;
    }
    if (presets.isEmpty()) { showError(errors.join("\n")); return false; }
    if (replace) {
        auto material = std::move(presets.front());
        material.identity = QUuid::createUuid();
        document_.setCustomTerrain(*replace, std::move(material));
        selectTerrainMaterial(*replace);
    } else {
        const auto added = document_.importCustomTerrains(std::move(presets), true);
        if (added.size() == 1) { selectTerrainMaterial(added.front()); }
    }
    terrainPresetDirectory_ = QFileInfo(paths.constLast()).absolutePath();
    if (!errors.isEmpty()) { showError(errors.join("\n")); }
    return true;
}

void Editor::importTerrainFromProject() {
    if (busy_) { return; }
    if (document_.world().customTerrain.size() == CustomTerrainCount) { showError("All custom terrain slots are in use."); return; }
    const auto folder = projectPath_.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) :
                                                QFileInfo(projectPath_).absolutePath();
    const auto path = QFileDialog::getOpenFileName(this, "Import terrain from a project", folder,
                                                  "WorldPainter projects (*.world *.wpnative)");
    if (path.isEmpty()) { return; }
    const auto definitions = std::make_shared<QMap<Terrain, CustomTerrain>>();
    runTask("Reading custom terrain", [path, definitions](const Progress &) {
        *definitions = path.endsWith(".wpnative", Qt::CaseInsensitive) ? readProject(path).customTerrain : readLegacyTerrainPresets(path);
        return Result{};
    }, false, [this, definitions] { chooseProjectTerrain(*definitions); });
}

void Editor::chooseProjectTerrain(const QMap<Terrain, CustomTerrain> &definitions) {
    if (definitions.isEmpty()) { showError("This project has no importable custom terrain."); return; }
    const int available = CustomTerrainCount - int(document_.world().customTerrain.size());
    QDialog picker(this);
    auto *layout = form(picker, "Import custom terrain");
    auto *list = new QListWidget(&picker);
    list->setMinimumHeight(190);
    for (auto it = definitions.cbegin(); it != definitions.cend(); ++it) {
        const auto &material = it.value();
        auto *item = new QListWidgetItem(material.name.isEmpty() ? QString::fromLatin1(name(it.key())) : material.name, list);
        item->setData(Qt::UserRole, int(it.key()));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(definitions.size() <= available ? Qt::Checked : Qt::Unchecked);
    }
    layout->addRow(list);
    auto *status = new QLabel(&picker);
    layout->addRow(status);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &picker);
    auto *importButton = buttons->button(QDialogButtonBox::Ok);
    importButton->setText("Import");
    importButton->setObjectName("Primary");
    layout->addRow(buttons);
    const auto selected = [&] {
        QList<Terrain> result;
        for (int i = 0; i < list->count(); ++i) {
            const auto *item = list->item(i);
            if (item->checkState() == Qt::Checked) { result.append(Terrain(item->data(Qt::UserRole).toInt())); }
        }
        return result;
    };
    const auto refresh = [&] {
        const auto total = selected().size();
        status->setText(QStringLiteral("%1 selected · %2 available slots").arg(total).arg(available));
        importButton->setEnabled(total > 0 && total <= available);
    };
    connect(list, &QListWidget::itemChanged, &picker, refresh);
    connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
    refresh();
    if (picker.exec() == QDialog::Accepted) {
        QVector<CustomTerrain> materials;
        for (const auto slot : selected()) { materials.append(definitions.value(slot)); }
        const auto added = document_.importCustomTerrains(std::move(materials), false);
        if (added.size() == 1) { selectTerrainMaterial(added.front()); }
    }
}

void Editor::exportTerrainPreset(Terrain slot) {
    if (busy_) { return; }
    const auto &world = document_.world();
    const auto material = world.customTerrain.constFind(slot);
    if (material == world.customTerrain.cend()) { return; }
    QFileDialog dialog(this, "Export terrain preset");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setNameFilter("WorldPainter terrain presets (*.terrain)");
    dialog.setDefaultSuffix("terrain");
    dialog.setDirectory(terrainPresetDirectory_.isEmpty() ?
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) : terrainPresetDirectory_);
    dialog.selectFile(safeFolderName(world.terrainName(slot)) + ".terrain");
    if (dialog.exec() != QDialog::Accepted) { return; }
    auto path = dialog.selectedFiles().first();
    if (!path.endsWith(".terrain", Qt::CaseInsensitive)) {
        path += ".terrain";
        if (QFileInfo::exists(path) && QMessageBox::question(this, "Replace terrain preset",
                QStringLiteral("Replace %1?").arg(QFileInfo(path).fileName())) != QMessageBox::Yes) { return; }
    }
    try {
        writeJavaTerrainPreset(*material, path);
        terrainPresetDirectory_ = QFileInfo(path).absolutePath();
    } catch (const std::exception &error) {
        showError(QString::fromUtf8(error.what()));
    }
}

void Editor::editTerrainLayers() {
    const auto &world = document_.world();
    const auto settings = world.surfaceSettings.value_or(defaultSurfaceSettings(world.seed, document_.activeDimension()));
    QDialog dialog(this);
    auto *layout = form(dialog, "Terrain layers");
    auto *subsurface = new QComboBox(&dialog);
    for (int i = 0; i < materials_->count(); ++i) {
        subsurface->addItem(materials_->itemIcon(i), materials_->itemText(i), materials_->itemData(i));
    }
    subsurface->setCurrentIndex(std::max(0, subsurface->findData(int(settings.subsurface.value_or(Terrain::Stone)))));
    layout->addRow("Subsurface material", subsurface);
    auto *top = new QCheckBox("Anchor surface layers to terrain height", &dialog);
    top->setChecked(settings.topLayersFollowTerrain);
    layout->addRow(top);
    auto *below = new QCheckBox("Anchor subsurface layers to terrain height", &dialog);
    below->setChecked(settings.subsurfaceLayersFollowTerrain);
    layout->addRow(below);
    if (accept(dialog, layout, "Apply")) {
        document_.setTerrainLayers(Terrain(subsurface->currentData().toInt()), top->isChecked(), below->isChecked());
    }
}

void Editor::newDimension() {
    const auto existing = document_.dimensions();
    QList<DimensionKey> choices;
    for (auto key : {Nether, End, DimensionKey{.role = DimensionKey::Role::Master}, DimensionKey{.inverted = true}, DimensionKey{.id = Nether.id, .inverted = true},
                    DimensionKey{.id = End.id, .inverted = true}}) {
        if (!existing.contains(key) && (!key.inverted || existing.contains(DimensionKey{.id = key.id}))) { choices.push_back(key); }
    }
    if (choices.isEmpty()) { showError("All supported detail dimensions and ceilings already exist."); return; }
    QDialog dialog(this);
    auto *layout = form(dialog, "Add dimension");
    auto *select = new QComboBox(&dialog);
    for (const auto key : choices) { select->addItem(dimensionName(key)); }
    layout->addRow("Dimension", select);
    auto *roof = integer(MinY, MaxY, MaxY, &dialog);
    layout->addRow("Top roof block Y", roof);
    const auto updateRoof = [&] {
        const auto key = choices.at(select->currentIndex());
        layout->setRowVisible(roof, key.inverted);
        roof->setRange(key.id == Overworld.id ? MinY : 0, key.id == Overworld.id ? MaxY : 255);
        roof->setValue(roof->maximum());
    };
    connect(select, &QComboBox::currentIndexChanged, &dialog, updateRoof);
    updateRoof();
    if (!accept(dialog, layout, "Add dimension")) { return; }
    const auto key = choices.at(select->currentIndex());
    const auto &current = document_.world();
    try {
        if (key.role == DimensionKey::Role::Master) {
            const auto project = document_.project();
            const auto &detail = project.dimensions.constFind(Overworld).value();
            const auto center = detail.spawn;
            auto master = generateUpstreamTerrain(detail.name, QRect(center.x() >> 11, center.y() >> 11, 1, 1), detail.seed,
                {.shape = TileFactorySettings::Shape::Flat, .baseHeight = int(std::lround(detail.at(center).height)), .waterLevel = detail.seaLevel});
            document_.addDimension(key, std::move(master));
            return;
        }
        World world;
        if (key.id == Nether.id) {
            world = generate(current.name, current.bounds, current.seed, 31, Landscape::Hills);
            for (auto &cell : world.cells) {
                cell.terrain = Terrain::Netherrack;
                cell.biome = Biome::NetherWastes;
                if (cell.water > cell.height) { cell.layers = quint8(Layer::Lava); }
            }
        } else if (key.id == End.id) {
            world = generate(current.name, current.bounds, current.seed, 58, Landscape::Archipelago);
            for (auto &cell : world.cells) {
                cell.present = cell.height > 54;
                cell.terrain = Terrain::EndStone;
                cell.water = MinY;
                cell.layers = 0;
                cell.biome = Biome::TheEnd;
            }
        } else {
            world = generate(current.name, current.bounds, current.seed, 62, Landscape::Flat);
        }
        world.surfaceSettings = defaultSurfaceSettings(world.seed, DimensionKey{.id = key.id});
        if (key.inverted) {
            const int lower = key.id == Overworld.id ? MinY : 0;
            world.ceilingHeight = roof->value() + 1;
            world.heightMapBase = lower;
            world.seaLevel = lower;
            for (auto &cell : world.cells) {
                cell.height = lower + 16;
                cell.layers = 0;
                cell.water = lower;
                cell.present = true;
            }
        }
        document_.addDimension(key, std::move(world));
    } catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
}

bool Editor::confirmDiscard() {
    if (busy_) { return false; }
    document_.endStroke();
    if (document_.history().isClean()) { return true; }
    const auto answer = QMessageBox::question(this, "Save changes?", "Save your edits before leaving this world?",
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && save());
}

bool Editor::save(bool choosePath) {
    document_.endStroke();
    auto path = projectPath_;
    if (path.isEmpty() || choosePath) {
        const auto pathHint = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
            .filePath(safeFolderName(document_.world().name) + ".wpnative");
        path = QFileDialog::getSaveFileName(this, "Save WorldPainter project", pathHint, "Native project (*.wpnative)");
        if (path.isEmpty()) { return false; }
        if (!path.endsWith(".wpnative", Qt::CaseInsensitive)) { path += ".wpnative"; }
    }
    try {
        writeWorkspace(document_.project(), path);
        projectPath_ = path;
        document_.history().setClean();
        rememberProject(path);
        clearAutosave();
        return true;
    } catch (const std::exception &error) {
        showError(QString::fromUtf8(error.what()));
        return false;
    }
}

void Editor::saveLegacy() {
    if (busy_) { return; }
    document_.endStroke();
    const auto dimensions = document_.project().dimensions;
    const bool stamped = std::any_of(dimensions.cbegin(), dimensions.cend(), [](const World &world) { return !world.stamps.isEmpty(); });
    if (stamped && QMessageBox::question(this, "Placed objects",
            "Java WorldPainter has no hand-placed objects, so the .world file will not include them. They stay in your "
            ".wpnative project and in Minecraft exports. Save the Java copy anyway?") != QMessageBox::Yes) { return; }
    QFileDialog dialog(this, document_.hasLegacySource() ? "Save Java WorldPainter copy" : "Save as Java WorldPainter project");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setNameFilter("Java WorldPainter project (*.world)");
    dialog.setDefaultSuffix("world");
    dialog.selectFile(safeFolderName(document_.world().name) + ".world");
    if (dialog.exec() != QDialog::Accepted) { return; }
    const auto path = dialog.selectedFiles().first();
    const auto project = document_.project();
    runTask("Writing Java WorldPainter project", [project, path](const Progress &) {
        if (project.legacySource.isEmpty()) { writeJavaProject(project, path); }
        else { writeLegacyCopy(project.legacySource, project, path); }
        return Result{std::nullopt, QStringLiteral("Java WorldPainter project saved to\n%1").arg(path), true};
    }, false);
}

void Editor::chooseOpen() {
    const auto path = QFileDialog::getOpenFileName(this, "Open WorldPainter project", {},
        "WorldPainter projects (*.wpnative *.world);;All files (*)");
    if (!path.isEmpty()) { open(path); }
}

bool Editor::open(const QString &path) {
    if (path.endsWith(".terrain", Qt::CaseInsensitive)) { return importTerrainPresets({path}); }
    if (path.endsWith(".layer", Qt::CaseInsensitive)) { return importLayerPresets({path}); }
    if (busy_ || !confirmDiscard()) { return false; }
    if (path.endsWith(".world", Qt::CaseInsensitive)) {
        runTask("Importing WorldPainter project", [path](const Progress &) {
            auto result = readLegacyWorld(path);
            QString message;
            if (result.skippedDimensions || result.convertedLayers || result.convertedMaterials) {
                message = "Supported dimensions are editable. Some source materials or layers were converted or omitted.";
                if (result.skippedDimensions) {
                    message += QStringLiteral(" %1 dimension(s) could not be opened.").arg(result.skippedDimensions);
                }
            }
            return Result{result.project(), message, true};
        });
        return true;
    }
    try {
        adopt(readWorkspace(path), path);
        return true;
    } catch (const std::exception &error) {
        showError(QString::fromUtf8(error.what()));
        return false;
    }
}

void Editor::dragEnterEvent(QDragEnterEvent *event) {
    if (!busy_ && (!droppedProject(*event->mimeData()).isEmpty() || !droppedPresets(*event->mimeData(), "terrain").isEmpty() ||
        !droppedPresets(*event->mimeData(), "layer").isEmpty())) {
        event->acceptProposedAction();
    }
}

void Editor::dropEvent(QDropEvent *event) {
    const auto presets = droppedPresets(*event->mimeData(), "terrain");
    if (!presets.isEmpty()) {
        if (importTerrainPresets(presets)) { event->acceptProposedAction(); }
        return;
    }
    const auto layers = droppedPresets(*event->mimeData(), "layer");
    if (!layers.isEmpty()) {
        if (importLayerPresets(layers)) { event->acceptProposedAction(); }
        return;
    }
    const auto path = droppedProject(*event->mimeData());
    if (!path.isEmpty() && open(path)) { event->acceptProposedAction(); }
}

void Editor::newWorld() {
    if (!confirmDiscard()) { return; }
    QDialog dialog(this);
    auto *layout = form(dialog, "New world");
    auto *title = new QLineEdit("Untitled World", &dialog);
    auto *shape = new QComboBox(&dialog);
    shape->addItems({"WorldPainter noise", "WorldPainter flat", "Native archipelago", "Native mountains", "Native hills"});
    auto *width = integer(128, MaxExtent, 512, &dialog);
    auto *length = integer(128, MaxExtent, 512, &dialog);
    auto *water = integer(MinY, MaxY, 62, &dialog);
    auto *ground = integer(MinY, MaxY, 58, &dialog);
    auto *range = new QDoubleSpinBox(&dialog);
    range->setRange(0, 383);
    range->setValue(20);
    auto *scale = new QDoubleSpinBox(&dialog);
    scale->setDecimals(3);
    scale->setRange(0.001, 1024);
    scale->setValue(1);
    auto *beaches = new QCheckBox("Beach terrain at water level", &dialog);
    beaches->setChecked(true);
    auto *lava = new QCheckBox("Flood with lava", &dialog);
    const auto updateFields = [=](int index) {
        const bool compatible = index <= 1;
        width->setMinimum(compatible ? 128 : MinExtent);
        length->setMinimum(compatible ? 128 : MinExtent);
        width->setSingleStep(compatible ? 128 : 16);
        length->setSingleStep(compatible ? 128 : 16);
        ground->setEnabled(compatible);
        range->setEnabled(index == 0);
        scale->setEnabled(index == 0);
        beaches->setEnabled(compatible);
        lava->setEnabled(compatible);
    };
    connect(shape, &QComboBox::currentIndexChanged, &dialog, updateFields);
    updateFields(0);
    auto *seed = new QLineEdit(QString::number(qint64(QRandomGenerator::global()->generate64())), &dialog);
    layout->addRow("Name", title);
    layout->addRow("Landscape", shape);
    layout->addRow("Width (blocks)", width);
    layout->addRow("Length (blocks)", length);
    layout->addRow("Terrain level", ground);
    layout->addRow("Water level", water);
    layout->addRow("Noise range", range);
    layout->addRow("Noise scale", scale);
    layout->addRow("Seed", seed);
    layout->addRow(beaches);
    layout->addRow(lava);
    title->selectAll();
    if (!accept(dialog, layout, "Create world")) { return; }
    bool numeric;
    const auto value = seed->text().toLongLong(&numeric);
    if (!numeric) { showError("Enter a seed within the signed 64-bit integer range."); return; }
    const QString name = title->text().trimmed().isEmpty() ? "Untitled World" : title->text().trimmed();
    const int w = width->value(), h = length->value();
    const auto level = water->value();
    const int preset = shape->currentIndex();
    if (preset <= 1) {
        if (w % 128 || h % 128) {
            showError("WorldPainter tile factories require width and length in multiples of 128 blocks.");
            return;
        }
        const TileFactorySettings options{
            preset == 0 ? TileFactorySettings::Shape::Noise : TileFactorySettings::Shape::Flat,
            ground->value(), level, float(range->value()), scale->value(), beaches->isChecked(), lava->isChecked()};
        const QRect tiles(-w / 256, -h / 256, w / 128, h / 128);
        runTask("Generating WorldPainter tiles", [=](const Progress &) {
            return Result{generateUpstreamTerrain(name, tiles, value, options), {}};
        });
    } else {
        const QRect bounds(-w / 2, -h / 2, w, h);
        const auto landscape = Landscape(preset - 2);
        runTask("Generating terrain", [=](const Progress &) {
            return Result{generate(name, bounds, value, level, landscape), {}};
        });
    }
}

void Editor::importHeight() {
    if (!confirmDiscard()) { return; }
    const QString path = QFileDialog::getOpenFileName(this, "Import height map", {}, "Images (*.png *.tif *.tiff *.bmp *.jpg *.jpeg *.pgm)");
    if (path.isEmpty()) { return; }
    double white;
    try { white = heightMapWhiteSample(path); }
    catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); return; }
    QDialog dialog(this);
    auto *layout = form(dialog, "Height map elevations");
    const auto sample = [&](double value) {
        auto *input = new QDoubleSpinBox(&dialog);
        input->setDecimals(6);
        input->setRange(-4294967295.0, 4294967295.0);
        input->setValue(value);
        return input;
    };
    auto *imageLow = sample(0), *imageHigh = sample(white);
    auto *low = integer(MinY, MaxY - 1, white <= 255 ? 0 : MinY, &dialog);
    auto *high = integer(MinY + 1, MaxY, white >= 255 && white <= MaxY ? int(white) : MaxY, &dialog);
    auto *water = integer(MinY, MaxY, 62, &dialog);
    auto *x = integer(-29995904, 29995904, 0, &dialog), *z = integer(-29995904, 29995904, 0, &dialog);
    auto *natural = new QCheckBox("Apply terrain theme", &dialog);
    natural->setChecked(true);
    auto *useVoid = new QCheckBox("Make low samples void", &dialog);
    auto *threshold = sample(0);
    threshold->setEnabled(false);
    connect(useVoid, &QCheckBox::toggled, threshold, &QDoubleSpinBox::setEnabled);
    layout->addRow("Minimum image sample", imageLow);
    layout->addRow("Maximum image sample", imageHigh);
    layout->addRow("Minimum Minecraft Y", low);
    layout->addRow("Maximum Minecraft Y", high);
    layout->addRow("Water level", water);
    layout->addRow("Start X", x);
    layout->addRow("Start Z", z);
    layout->addRow(natural);
    layout->addRow(useVoid, threshold);
    if (!accept(dialog, layout, "Import")) { return; }
    const HeightMapImportSettings settings{.origin = {x->value(), z->value()}, .imageLow = imageLow->value(),
        .imageHigh = imageHigh->value(), .worldLow = low->value(), .worldHigh = high->value(), .waterLevel = water->value(),
        .voidAtOrBelow = useVoid->isChecked() ? std::optional<double>(threshold->value()) : std::nullopt,
        .naturalTerrain = natural->isChecked()};
    runTask("Importing height map", [path, settings](const Progress &) {
        return Result{readWorldPainterHeightMap(path, QFileInfo(path).completeBaseName(), settings), {}};
    });
}

void Editor::importMinecraft() {
    if (!confirmDiscard()) { return; }
    const QString path = QFileDialog::getExistingDirectory(this, "Choose a Minecraft save folder");
    if (path.isEmpty()) { return; }
    QDialog dialog(this);
    auto *layout = form(dialog, "Import Minecraft world");
    auto *crop = new QCheckBox("Import the same selected rectangle in each dimension", &dialog);
    auto *x = integer(-29995904, 29995904, -256, &dialog);
    auto *z = integer(-29995904, 29995904, -256, &dialog);
    auto *w = integer(MinExtent, MaxExtent, 512, &dialog);
    auto *h = integer(MinExtent, MaxExtent, 512, &dialog);
    for (auto *field : {x, z, w, h}) {
        field->setEnabled(false);
        connect(crop, &QCheckBox::toggled, field, &QWidget::setEnabled);
    }
    // WorldPainter's Minecraft import options: which dimensions, and which chunks to protect from later merges.
    auto *readOnly = new QComboBox(&dialog);
    readOnly->setObjectName("ImportReadOnly");
    readOnly->addItem("Nothing", int(MinecraftImportOptions::ReadOnly::None));
    readOnly->addItem("Chunks with man-made blocks", int(MinecraftImportOptions::ReadOnly::ManMade));
    readOnly->addItem("Chunks with man-made blocks above ground", int(MinecraftImportOptions::ReadOnly::ManMadeAboveGround));
    readOnly->addItem("Every chunk", int(MinecraftImportOptions::ReadOnly::All));
    readOnly->setCurrentIndex(2);
    auto *nether = new QCheckBox("Import the Nether", &dialog);
    auto *end = new QCheckBox("Import the End", &dialog);
    nether->setChecked(true);
    end->setChecked(true);
    layout->addRow("Mark read-only", readOnly);
    layout->addRow(nether);
    layout->addRow(end);
    layout->addRow(crop);
    layout->addRow("Start X", x);
    layout->addRow("Start Z", z);
    layout->addRow("Width", w);
    layout->addRow("Length", h);
    if (!accept(dialog, layout, "Import terrain")) { return; }
    const MinecraftImportOptions options{.readOnly = MinecraftImportOptions::ReadOnly(readOnly->currentData().toInt()),
        .nether = nether->isChecked(), .end = end->isChecked(),
        .selection = crop->isChecked() ? QRect(x->value(), z->value(), w->value(), h->value()) : QRect{}};
    runTask("Reading Minecraft regions", [=](const Progress &progress) {
        auto imported = importMinecraftMap(path, options, progress);
        const auto message = imported.warnings.isEmpty() ? QString()
            : QStringLiteral("The import generated warnings:\n") + imported.warnings.join('\n');
        return Result{std::move(imported.project), message, !message.isEmpty()};
    });
}

void Editor::exportMinecraft() {
    exportMinecraftArea(std::nullopt);
}

void Editor::exportOverworldTiles() {
    if (busy_) { return; }
    const auto project = document_.project();
    const auto bounds = project.dimensions.constFind(Overworld)->bounds;
    const int left = bounds.left() >> 7, right = bounds.right() >> 7, top = bounds.top() >> 7, bottom = bounds.bottom() >> 7;
    QDialog dialog(this);
    auto *layout = form(dialog, "Export Overworld tiles");
    auto *leftTile = integer(left, right, left, &dialog), *rightTile = integer(left, right, right, &dialog);
    auto *topTile = integer(top, bottom, top, &dialog), *bottomTile = integer(top, bottom, bottom, &dialog);
    layout->addRow("From tile X", leftTile);
    layout->addRow("Through tile X", rightTile);
    layout->addRow("From tile Z", topTile);
    layout->addRow("Through tile Z", bottomTile);
    layout->addRow(new QLabel("Each tile covers 128 × 128 blocks.", &dialog));
    if (!accept(dialog, layout, "Export settings")) { return; }
    const QRect selection(QPoint(leftTile->value(), topTile->value()), QPoint(rightTile->value(), bottomTile->value()));
    if (selection.isEmpty()) { showError("Choose a tile range with the start coordinates before or equal to the end coordinates."); return; }
    exportMinecraftArea(selection);
}

void Editor::exportMinecraftArea(std::optional<QRect> selectedTiles) {
    if (busy_) { return; }
    const auto folder = QFileDialog::getExistingDirectory(this, "Choose the parent folder for a new Minecraft save");
    if (folder.isEmpty()) { return; }
    QDialog dialog(this);
    auto *layout = form(dialog, "Export Minecraft Java Edition");
    auto *title = new QLineEdit(safeFolderName(document_.world().name), &dialog);
    auto *edition = new QComboBox(&dialog);
    edition->addItems({"Java Edition 1.21.11", "Java Edition 26.1", "Java Edition 1.20.5–1.21.10", "Java Edition 1.19–1.20.4",
                       "Java Edition 1.18", "Java Edition 1.17", "Java Edition 1.15–1.16",
                       "Java Edition 1.2–1.12", "McRegion (through Minecraft 1.1)"});
    const auto stored = document_.options();
    auto *mode = new QComboBox(&dialog);
    mode->addItems({"Survival", "Creative", "Adventure", "Hardcore"});
    mode->setCurrentIndex(int(stored.gameType));
    auto *difficulty = new QComboBox(&dialog);
    difficulty->addItems({"Peaceful", "Easy", "Normal", "Hard"});
    difficulty->setCurrentIndex(stored.difficulty);
    auto *commands = new QCheckBox("Enable commands", &dialog);
    auto *generator = new QComboBox(&dialog);
    generator->addItems({"Default", "Large Biomes", "Amplified"});
    // Generators the editor cannot configure stay available when the project already uses one.
    if (int(stored.generator) > int(WorldOptions::Generator::Amplified)) {
        static const char *names[]{"", "", "", "Superflat (from the project)", "Custom (from the project)", "Buffet (from the project)",
                                   "Customized (from the project)"};
        generator->addItem(QString::fromLatin1(names[int(stored.generator)]));
    }
    generator->setCurrentIndex(std::min(int(stored.generator), generator->count() - 1));
    generator->setToolTip("How Minecraft generates the land beyond the painted area");
    auto *structures = new QCheckBox("Generate structures beyond painted chunks", &dialog);
    structures->setChecked(stored.mapFeatures);
    auto *starter = new QCheckBox("Place a starter chest near spawn", &dialog);
    starter->setChecked(stored.starterChest);
    // The world border, like WorldPainter's export dialog.
    const auto spin = [&](int minimum, int maximum, int value, const QString &suffix = {}) {
        auto *box = new QSpinBox(&dialog);
        box->setRange(minimum, maximum);
        box->setValue(value);
        box->setSuffix(suffix);
        return box;
    };
    auto *borderX = spin(-30000000, 30000000, stored.border.centreX);
    auto *borderZ = spin(-30000000, 30000000, stored.border.centreZ);
    auto *borderSize = spin(1, 60000000, stored.border.size, " blocks");
    auto *safeZone = spin(0, 60000000, stored.border.safeZone, " blocks");
    auto *warningBlocks = spin(0, 60000000, stored.border.warningBlocks, " blocks");
    auto *warningTime = spin(0, 3600, stored.border.warningTime, " s");
    auto *lerpTarget = spin(1, 60000000, stored.border.sizeLerpTarget, " blocks");
    auto *lerpTime = spin(0, std::numeric_limits<int>::max(), stored.border.sizeLerpTime, " ms");
    auto *damage = new QDoubleSpinBox(&dialog);
    damage->setRange(0, 1000);
    damage->setDecimals(2);
    damage->setSingleStep(0.1);
    damage->setValue(stored.border.damagePerBlock);
    auto *borderBox = new QGroupBox("World border", &dialog);
    borderBox->setCheckable(true);
    borderBox->setChecked(stored.border != WorldBorderSettings{});
    auto *borderLayout = new QFormLayout(borderBox);
    auto *centre = new QHBoxLayout;
    centre->addWidget(borderX);
    centre->addWidget(borderZ);
    borderLayout->addRow("Centre X, Z", centre);
    borderLayout->addRow("Size", borderSize);
    borderLayout->addRow("Safe zone", safeZone);
    borderLayout->addRow("Warning distance", warningBlocks);
    borderLayout->addRow("Warning time", warningTime);
    borderLayout->addRow("Shrink to", lerpTarget);
    borderLayout->addRow("Shrink over", lerpTime);
    borderLayout->addRow("Damage per block", damage);
    const auto hardcoreRules = [=](int index) {
        const bool hardcore = index == 3;
        difficulty->setEnabled(!hardcore);
        commands->setEnabled(!hardcore);
    };
    connect(mode, &QComboBox::currentIndexChanged, &dialog, hardcoreRules);
    hardcoreRules(mode->currentIndex());
    auto *resources = new QCheckBox("Generate underground resources", &dialog);
    auto *caverns = new QCheckBox("Carve Caverns, Chasms and Caves", &dialog);
    caverns->setChecked(true);
    auto *decorations = new QCheckBox("Decorate caves", &dialog);
    decorations->setChecked(true);
    connect(caverns, &QCheckBox::toggled, decorations, &QCheckBox::setEnabled);
    auto *lighting = new QCheckBox("Calculate skylight and block light", &dialog);
    auto *fluids = new QCheckBox("Schedule water and lava flow", &dialog);
    auto *compatible = new QCheckBox("Use WorldPainter terrain-only encoding", &dialog);
    auto *subsurface = new QComboBox(&dialog);
    subsurface->addItems({"Project materials", "Stone and deepslate", "Stone"});
    connect(edition, &QComboBox::currentIndexChanged, &dialog, [=](int version) {
        compatible->setEnabled(version < int(ExportSettings::Edition::Java1205));
        fluids->setEnabled(version < int(ExportSettings::Edition::Java117));
    });
    commands->setChecked(stored.allowCheats);
    layout->addRow("New folder name", title);
    layout->addRow("Minecraft version", edition);
    layout->addRow("Game mode", mode);
    layout->addRow("Difficulty", difficulty);
    layout->addRow("Minecraft generator", generator);
    layout->addRow(commands);
    layout->addRow(structures);
    layout->addRow(starter);
    layout->addRow(resources);
    layout->addRow(caverns);
    layout->addRow(decorations);
    layout->addRow(lighting);
    layout->addRow(fluids);
    layout->addRow("Subsurface", subsurface);
    layout->addRow(compatible);
    layout->addRow(borderBox);
    if (!accept(dialog, layout, "Export world")) { return; }
    const auto path = QDir(folder).filePath(safeFolderName(title->text()));
    // Like WorldPainter, the project remembers the choices for its next export and saves them.
    // Start from the stored options so the data packs and generator settings are kept.
    WorldOptions chosen = stored;
    chosen.gameType = WorldOptions::GameType(mode->currentIndex());
    chosen.difficulty = difficulty->currentIndex();
    chosen.allowCheats = commands->isChecked();
    chosen.mapFeatures = structures->isChecked();
    chosen.starterChest = starter->isChecked();
    chosen.generator = generator->currentIndex() > int(WorldOptions::Generator::Amplified) ? stored.generator
                                                                                          : WorldOptions::Generator(generator->currentIndex());
    chosen.border = WorldBorderSettings{};
    if (borderBox->isChecked()) {
        chosen.border = {borderX->value(), borderZ->value(), borderSize->value(), safeZone->value(), warningBlocks->value(),
                         warningTime->value(), lerpTarget->value(), lerpTime->value(), float(damage->value())};
    }
    document_.setOptions(chosen);
    auto base = exportSettingsFor(chosen);
    const ExportSettings options{.mode = base.mode, .hardcore = base.hardcore, .difficulty = base.difficulty, .border = base.border,
                                 .generator = base.generator, .superflat = base.superflat,
                                 .customGeneratorName = base.customGeneratorName, .customGeneratorSettings = base.customGeneratorSettings,
                                 .customGeneratorSettingsName = base.customGeneratorSettingsName,
                                 .dataPacks = base.dataPacks,
                                 .structures = structures->isChecked(),
                                 .allowCommands = base.allowCommands, .edition = ExportSettings::Edition(edition->currentIndex()),
                                 .layout = (compatible->isEnabled() && compatible->isChecked()) ? ExportSettings::Layout::WorldPainter
                                                                   : ExportSettings::Layout::ModernAnvil,
                                 .subsurface = ExportSettings::Subsurface(subsurface->currentIndex()),
                                 .starterChest = starter->isChecked(), .includeResources = resources->isChecked(),
                                 .includeCaverns = caverns->isChecked(), .includeCaveDecorations = decorations->isChecked(),
                                 .includeLighting = lighting->isChecked(), .calculateLeafDistances = true,
                                 .scheduleFluids = fluids->isEnabled() && fluids->isChecked(), .selectedOverworldTiles = selectedTiles};
    const auto project = document_.project();
    runTask("Exporting Minecraft regions", [project, path, options](const Progress &progress) {
        exportAnvil(project, path, options, progress);
        return Result{std::nullopt, QStringLiteral("Minecraft save exported to\n%1").arg(path), true};
    });
}

// WorldPainter's per-dimension export settings (the Export tab of the dimension properties).
void Editor::editDimensionExportSettings() {
    if (busy_) { return; }
    using FloatMode = DimensionExportSettings::FloatMode;
    const auto current = document_.world().exportSettings.value_or(DimensionExportSettings{});
    QDialog dialog(this);
    auto *layout = form(dialog, "Dimension export settings");
    const auto floatChoice = [&](FloatMode value, bool support) {
        auto *box = new QComboBox(&dialog);
        box->addItem("Drop", int(FloatMode::Drop));
        if (support) { box->addItem("Support", int(FloatMode::Support)); }
        box->addItem("Leave floating", int(FloatMode::LeaveFloating));
        box->setCurrentIndex(std::max(0, box->findData(int(value))));
        return box;
    };
    auto *sand = floatChoice(current.sand, true), *gravel = floatChoice(current.gravel, true), *cement = floatChoice(current.cement, true);
    auto *water = floatChoice(current.water, false), *lava = floatChoice(current.lava, false);
    const auto check = [&](const char *label, bool value) {
        auto *box = new QCheckBox(label, &dialog);
        box->setChecked(value);
        return box;
    };
    auto *flowWater = check("Let water flow", current.flowWater), *flowLava = check("Let lava flow", current.flowLava);
    auto *sky = check("Calculate sky light", current.skyLight), *block = check("Calculate block light", current.blockLight);
    auto *leaves = check("Calculate leaf distances", current.leafDistance);
    auto *floating = check("Remove floating leaves", current.removeFloatingLeaves);
    auto *persistent = check("Make all leaves persistent", current.persistentLeaves);
    auto *plants = check("Remove plants on blocks that can't hold them", current.removePlants);
    auto *populate = check("Let Minecraft populate the whole dimension", document_.world().populate);
    populate->setObjectName("DimensionPopulate");
    populate->setToolTip("Minecraft adds its own trees, ores and structures to every chunk. Paint the Populate layer to choose chunks instead.");
    floating->setEnabled(leaves->isChecked());
    connect(leaves, &QCheckBox::toggled, floating, [floating](bool on) { floating->setEnabled(on); if (!on) { floating->setChecked(false); } });
    layout->addRow("Floating sand", sand);
    layout->addRow("Floating gravel", gravel);
    layout->addRow("Floating concrete powder", cement);
    layout->addRow("Floating water", water);
    layout->addRow("Floating lava", lava);
    for (auto *box : {flowWater, flowLava, sky, block, leaves, floating, persistent, plants, populate}) { layout->addRow(box); }
    if (!accept(dialog, layout, "Apply")) { return; }
    const auto mode = [](QComboBox *box) { return FloatMode(box->currentData().toInt()); };
    const DimensionExportSettings chosen{mode(water), mode(lava), mode(sand), mode(gravel), mode(cement), flowWater->isChecked(),
        flowLava->isChecked(), sky->isChecked(), block->isChecked(), leaves->isChecked(), floating->isChecked(), persistent->isChecked(),
        plants->isChecked()};
    try {
        document_.history().beginMacro("Edit export settings");
        document_.setDimensionExportSettings(chosen == DimensionExportSettings{} && !document_.world().exportSettings
                                                 ? std::nullopt : std::optional(chosen));
        document_.setDimensionPopulate(populate->isChecked());
        document_.history().endMacro();
    } catch (const std::exception &error) {
        document_.history().endMacro();
        showError(QString::fromUtf8(error.what()));
    }
}

void Editor::mergeMinecraft() {
    if (busy_) { return; }
    const auto source = QFileDialog::getExistingDirectory(this, "Choose the existing Minecraft save");
    if (source.isEmpty()) { return; }
    const auto parent = QFileDialog::getExistingDirectory(this, "Choose where to place the merged copy", QFileInfo(source).dir().path());
    if (parent.isEmpty()) { return; }
    QDialog dialog(this);
    auto *layout = form(dialog, "Merge terrain");
    auto *name = new QLineEdit(safeFolderName(QFileInfo(source).fileName() + " (Merged)"), &dialog);
    layout->addRow("New folder name", name);
    // The options of WorldPainter's Merge dialog.
    auto *mode = new QComboBox(&dialog);
    mode->addItems({"Merge with the existing map", "Replace whole chunks"});
    mode->setObjectName("MergeMode");
    layout->addRow("Mode", mode);
    const auto check = [&](const QString &label, bool checked) {
        auto *box = new QCheckBox(label, &dialog);
        box->setChecked(checked);
        layout->addRow(box);
        return box;
    };
    auto *aboveBlocks = check("Merge blocks above ground", true);
    auto *belowBlocks = check("Merge blocks underground", false);
    auto *aboveBiomes = check("Merge biomes above ground", true);
    auto *belowBiomes = check("Merge biomes underground", false);
    auto *trees = check("Remove trees", false);
    auto *vegetation = check("Remove vegetation", false);
    auto *manMadeAbove = check("Remove man-made blocks above ground", false);
    auto *manMadeBelow = check("Remove man-made blocks underground", false);
    auto *resources = check("Remove resources", false);
    auto *caves = check("Fill caves", false);
    auto *depth = new QSpinBox(&dialog);
    depth->setRange(1, 64);
    depth->setValue(1);
    layout->addRow("Surface layer thickness", depth);
    const QList<QWidget *> mergeOnly{aboveBlocks, belowBlocks, aboveBiomes, belowBiomes, trees, vegetation, manMadeAbove, manMadeBelow,
                                      resources, caves, depth};
    connect(mode, &QComboBox::currentIndexChanged, &dialog, [mergeOnly](int index) {
        for (auto *widget : mergeOnly) { widget->setEnabled(index == 0); }
    });
    if (!accept(dialog, layout, "Make merged copy")) { return; }
    MergeOptions options;
    if (mode->currentIndex() == 1) {
        options.replaceChunks = true;
    } else {
        options.mergeBlocksAboveGround = aboveBlocks->isChecked();
        options.mergeBlocksUnderground = belowBlocks->isChecked();
        options.mergeBiomesAboveGround = aboveBiomes->isChecked();
        options.mergeBiomesUnderground = belowBiomes->isChecked();
        options.clearTrees = trees->isChecked();
        options.clearVegetation = vegetation->isChecked();
        options.clearManMadeAboveGround = manMadeAbove->isChecked();
        options.clearManMadeBelowGround = manMadeBelow->isChecked();
        options.clearResources = resources->isChecked();
        options.fillCaves = caves->isChecked();
        options.surfaceMergeDepth = depth->value();
    }
    const auto target = QDir(parent).filePath(safeFolderName(name->text()));
    const auto project = document_.project();
    runTask("Merging edited terrain", [project, source, target, options](const Progress &progress) {
        const auto result = mergeAnvil(project, source, target, options, std::nullopt, progress);
        return Result{std::nullopt, QStringLiteral("Merged %1 chunk(s) across %2 region file(s).\n%3")
            .arg(result.changedChunks).arg(result.changedRegions).arg(target), true};
    });
}

void Editor::exportHeight() {
    if (busy_) { return; }
    QDialog dialog(this);
    auto *layout = form(dialog, "Export height map");
    auto *format = new QComboBox(&dialog);
    format->addItems({"WorldPainter whole blocks", "WorldPainter fixed-point (1/256 block)", "Scaled to 16-bit PNG"});
    layout->addRow("Elevation samples", format);
    if (!accept(dialog, layout, "Choose file")) { return; }
    const auto world = document_.world();
    const bool normalized = format->currentIndex() == 2;
    const auto samples = format->currentIndex() == 1 ? HeightMapSamples::FixedPoint : HeightMapSamples::WholeBlocks;
    const bool tiffOnly = !normalized && heightMapBitDepth(world, samples) == 32;
    const QString png = "PNG image (*.png)", tiff = "TIFF image (*.tiff *.tif)";
    QString selected;
    const auto defaultName = QFileInfo(document_.world().name).fileName() + " height map";
    auto path = QFileDialog::getSaveFileName(this, "Save height map", defaultName,
        normalized ? png : tiffOnly ? tiff : png + ";;" + tiff, &selected);
    if (path.isEmpty()) { return; }
    if (QFileInfo(path).suffix().isEmpty()) { path += selected == tiff ? ".tiff" : ".png"; }
    if (normalized && QFileInfo(path).suffix().compare("png", Qt::CaseInsensitive) != 0) {
        showError("The scaled height map uses a .png filename.");
        return;
    }
    runTask("Exporting height map", [world, path, normalized, samples](const Progress &) {
        if (normalized) { writeHeightMap(world, path); }
        else { writeWorldPainterHeightMap(world, path, samples); }
        return Result{std::nullopt, QStringLiteral("Height map exported to\n%1").arg(path), true};
    }, false);
}

void Editor::resizeWorld() {
    QDialog dialog(this);
    auto *layout = form(dialog, "Resize world");
    const auto &bounds = document_.world().bounds;
    auto *x = integer(-29995904, 29995904, bounds.x(), &dialog);
    auto *z = integer(-29995904, 29995904, bounds.y(), &dialog);
    auto *w = integer(MinExtent, MaxExtent, bounds.width(), &dialog);
    auto *h = integer(MinExtent, MaxExtent, bounds.height(), &dialog);
    layout->addRow("Start X", x);
    layout->addRow("Start Z", z);
    layout->addRow("Width", w);
    layout->addRow("Length", h);
    if (!accept(dialog, layout, "Resize")) { return; }
    try {
        document_.resizeWorld(QRect(x->value(), z->value(), w->value(), h->value()));
    } catch (const std::exception &error) { showError(QString::fromUtf8(error.what())); }
}

void Editor::editDimensionEdges() {
    if (busy_) { return; }
    QDialog dialog(this);
    auto *layout = form(dialog, "Dimension border");
    const auto &edges = document_.world().edges;
    using Border = DimensionEdges::Border;
    using Boundary = DimensionEdges::Boundary;
    auto *border = new QComboBox(&dialog);
    border->addItems({"None", "Void", "Water", "Lava", "Barrier",
                      "Endless void", "Endless water", "Endless lava", "Endless barrier"});
    border->setCurrentIndex(int(edges.border));
    auto *width = integer(0, std::max(MaxExtent / 128, edges.width), edges.width, &dialog);
    width->setSuffix(" tiles");
    auto *level = integer(MinY, MaxY, edges.level, &dialog);
    auto *wall = new QComboBox(&dialog);
    auto *roof = new QComboBox(&dialog);
    wall->addItems({"None", "Bedrock", "Barrier"});
    roof->addItems({"None", "Bedrock", "Barrier"});
    wall->setCurrentIndex(int(edges.wall));
    roof->setCurrentIndex(int(edges.roof));
    const auto borderType = [&] { return Border(border->currentIndex()); };
    const auto refresh = [&] {
        const auto type = borderType();
        width->setEnabled(type != Border::None && type < Border::EndlessVoid);
        level->setEnabled(type == Border::Water || type == Border::Lava || type == Border::EndlessWater || type == Border::EndlessLava);
        wall->setEnabled(type < Border::EndlessVoid);
    };
    connect(border, &QComboBox::currentIndexChanged, &dialog, refresh);
    refresh();
    layout->addRow("Border", border);
    layout->addRow("Width", width);
    layout->addRow("Fluid level", level);
    layout->addRow("Outer wall", wall);
    layout->addRow("Roof", roof);
    if (accept(dialog, layout, "Apply")) {
        document_.setDimensionEdges({borderType(), width->value(), level->value(),
                                      Boundary(wall->currentIndex()), Boundary(roof->currentIndex())});
    }
}

void Editor::editUndergroundBiome() {
    if (busy_) { return; }
    QDialog dialog(this);
    auto *layout = form(dialog, "Underground biome");
    auto *biome = new QComboBox(&dialog);
    biome->addItem("Use surface biomes");
    for (int i = 0; i < int(Biome::Count); ++i) { biome->addItem(QString::fromLatin1(name(Biome(i)))); }
    const auto &settings = document_.world().surfaceSettings;
    if (settings && settings->undergroundBiome) { biome->setCurrentIndex(int(*settings->undergroundBiome) + 1); }
    layout->addRow("Biome below the terrain", biome);
    if (accept(dialog, layout, "Apply")) {
        const int index = biome->currentIndex();
        document_.setUndergroundBiome(index > 0 ? std::optional<Biome>(Biome(index - 1)) : std::nullopt);
    }
}

void Editor::editCavePatches() {
    if (busy_) { return; }
    using Patch = CaveLayerSettings::Patch;
    constexpr std::array layers{Layer::Caverns, Layer::Chasms, Layer::Caves};
    constexpr std::array fields{&World::cavernSettings, &World::chasmSettings, &World::caveSettings};
    constexpr std::array kinds{CavePatchKind::Dripstone, CavePatchKind::Lush};
    std::array<std::optional<Patch>, layers.size() * kinds.size()> original;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        const auto &settings = document_.world().*fields[i];
        if (settings) {
            original[i * kinds.size()] = settings->dripstone;
            original[i * kinds.size() + 1] = settings->lush;
        }
    }
    auto patches = original;
    QDialog dialog(this);
    dialog.setObjectName("CavePatchesDialog");
    auto *layout = form(dialog, "Cave patches");
    auto *layer = new QComboBox(&dialog);
    layer->setObjectName("CavePatchLayer");
    for (const auto option : layers) { layer->addItem(QString::fromLatin1(name(option))); }
    const auto brushLayer = std::find(layers.cbegin(), layers.cend(), canvas_->brush().layer);
    layer->setCurrentIndex(brushLayer == layers.cend() ? 0 : int(brushLayer - layers.cbegin()));
    auto *kind = new QComboBox(&dialog);
    kind->setObjectName("CavePatchKind");
    kind->addItems({"Dripstone", "Lush cave"});
    int current = layer->currentIndex() * int(kinds.size());
    auto *enabled = new QCheckBox("Generate patches", &dialog);
    enabled->setObjectName("CavePatchEnabled");
    auto *limit = new QCheckBox("Limit elevation", &dialog);
    auto *bottom = integer(std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), MinY, &dialog);
    auto *top = integer(std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), MaxY, &dialog);
    auto *range = integer(0, std::numeric_limits<int>::max() / 2, 500, &dialog);
    range->setObjectName("CavePatchNoiseRange");
    auto *roughness = integer(0, 9, 1, &dialog);
    auto *scale = new QLineEdit(&dialog);
    scale->setObjectName("CavePatchNoiseScale");
    const auto updateControls = [&] {
        limit->setEnabled(enabled->isChecked());
        bottom->setEnabled(enabled->isChecked() && limit->isChecked());
        top->setEnabled(enabled->isChecked() && limit->isChecked());
        range->setEnabled(enabled->isChecked());
        roughness->setEnabled(enabled->isChecked());
        scale->setEnabled(enabled->isChecked());
    };
    const auto loadPatch = [&] {
        const auto patch = patches[current].value_or(defaultCavePatch(kinds[current % int(kinds.size())]));
        enabled->setChecked(patches[current].has_value());
        const bool bounded = patch.elevations != CaveLayerSettings::ElevationRange{};
        limit->setChecked(bounded);
        bottom->setValue(bounded ? patch.elevations.bottom : MinY);
        top->setValue(bounded ? patch.elevations.top : MaxY);
        range->setValue(patch.noise.range);
        roughness->setValue(patch.noise.roughness);
        scale->setText(QString::number(patch.noise.scale, 'g', 9));
        updateControls();
    };
    const auto storePatch = [&] {
        if (!enabled->isChecked()) { patches[current].reset(); return; }
        auto patch = patches[current].value_or(defaultCavePatch(kinds[current % int(kinds.size())]));
        patch.elevations = limit->isChecked() ? CaveLayerSettings::ElevationRange{bottom->value(), top->value()}
                                              : CaveLayerSettings::ElevationRange{};
        patch.noise.range = range->value();
        patch.noise.roughness = roughness->value();
        patch.noise.scale = scale->text().toFloat();
        patches[current] = patch;
    };
    connect(enabled, &QCheckBox::toggled, &dialog, updateControls);
    connect(limit, &QCheckBox::toggled, &dialog, updateControls);
    const auto selectPatch = [&] {
        storePatch();
        current = layer->currentIndex() * int(kinds.size()) + kind->currentIndex();
        loadPatch();
    };
    connect(layer, &QComboBox::currentIndexChanged, &dialog, selectPatch);
    connect(kind, &QComboBox::currentIndexChanged, &dialog, selectPatch);
    layout->addRow("Cave layer", layer);
    layout->addRow("Patch type", kind);
    layout->addRow(enabled);
    layout->addRow(limit);
    layout->addRow("Minimum elevation", bottom);
    layout->addRow("Maximum elevation", top);
    layout->addRow("Noise range", range);
    layout->addRow("Noise roughness", roughness);
    layout->addRow("Noise scale", scale);
    loadPatch();
    if (!accept(dialog, layout, "Apply")) { return; }
    storePatch();
    if (patches == original) { return; }
    if (std::any_of(patches.cbegin(), patches.cend(), [](const auto &patch) { return patch && !patch->valid(); })) {
        showError("Enter a positive noise scale and an elevation range with the minimum at or below the maximum.");
        return;
    }
    document_.history().beginMacro("Edit cave patches");
    for (std::size_t i = 0; i < patches.size(); ++i) {
        document_.setCavePatch(layers[i / kinds.size()], kinds[i % kinds.size()], patches[i]);
    }
    document_.history().endMacro();
}

void Editor::openRelief() {
    if (!relief_) { relief_ = new ReliefWindow(document_, this); }
    relief_->show();
    relief_->raise();
    relief_->activateWindow();
}

void Editor::manageOverlays() {
    if (busy_) { return; }
    QDialog dialog(this);
    auto *layout = form(dialog, "Reference images");
    auto overlays = document_.world().overlays;
    auto *selected = new QComboBox(&dialog);
    selected->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    selected->setMinimumContentsLength(19);
    const auto addItem = [&](const MapOverlay &overlay) {
        selected->addItem(QFileInfo(overlay.path).fileName());
        selected->setItemData(selected->count() - 1, overlay.path, Qt::ToolTipRole);
    };
    for (const auto &overlay : overlays) { addItem(overlay); }
    auto *add = new QPushButton("Add image…", &dialog), *remove = new QPushButton("Remove", &dialog);
    auto *actions = new QHBoxLayout;
    actions->addWidget(selected, 1);
    actions->addWidget(add);
    actions->addWidget(remove);
    layout->addRow(actions);
    auto *enabled = new QCheckBox("Show reference images on the map", &dialog);
    enabled->setChecked(document_.world().showOverlays);
    layout->addRow(enabled);
    auto *x = integer(-30000000, 30000000, 0, &dialog), *z = integer(-30000000, 30000000, 0, &dialog);
    auto *scale = new QDoubleSpinBox(&dialog);
    scale->setRange(0.01, 100000);
    scale->setDecimals(2);
    scale->setSuffix("%");
    auto *opacity = integer(0, 100, 50, &dialog);
    opacity->setSuffix("%");
    auto *visible = new QCheckBox("Show selected image", &dialog);
    layout->addRow("Start X", x);
    layout->addRow("Start Z", z);
    layout->addRow("Scale", scale);
    layout->addRow("Opacity", opacity);
    layout->addRow(visible);
    const auto select = [&](int row) {
        const bool present = row >= 0 && row < overlays.size();
        for (auto *control : std::initializer_list<QWidget *>{remove, x, z, scale, opacity, visible}) { control->setEnabled(present); }
        if (!present) { return; }
        const auto &overlay = overlays[row];
        const QSignalBlocker blockX(x), blockZ(z), blockScale(scale), blockOpacity(opacity), blockVisible(visible);
        x->setValue(overlay.origin.x());
        z->setValue(overlay.origin.y());
        scale->setValue(overlay.scale * 100);
        opacity->setValue(std::lround(overlay.opacity * 100));
        visible->setChecked(overlay.visible);
    };
    connect(selected, &QComboBox::currentIndexChanged, &dialog, select);
    connect(x, &QSpinBox::valueChanged, &dialog, [&](int value) { overlays[selected->currentIndex()].origin.setX(value); });
    connect(z, &QSpinBox::valueChanged, &dialog, [&](int value) { overlays[selected->currentIndex()].origin.setY(value); });
    connect(scale, &QDoubleSpinBox::valueChanged, &dialog, [&](double value) { overlays[selected->currentIndex()].scale = value / 100; });
    connect(opacity, &QSpinBox::valueChanged, &dialog, [&](int value) { overlays[selected->currentIndex()].opacity = value / 100.0f; });
    connect(visible, &QCheckBox::toggled, &dialog, [&](bool value) { overlays[selected->currentIndex()].visible = value; });
    connect(add, &QPushButton::clicked, &dialog, [&] {
        const auto path = QFileDialog::getOpenFileName(&dialog, "Choose a reference image", {}, "Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp)");
        if (path.isEmpty()) { return; }
        QImageReader reader(path);
        if (!reader.canRead() || reader.size().isEmpty()) {
            QMessageBox::warning(&dialog, "Could not open reference image", reader.errorString());
            return;
        }
        if (overlays.size() >= 256) {
            QMessageBox::warning(&dialog, "Reference image limit", "Remove a reference image before adding another one to this dimension.");
            return;
        }
        overlays.push_back({path, document_.world().bounds.topLeft()});
        addItem(overlays.back());
        enabled->setChecked(true);
        selected->setCurrentIndex(selected->count() - 1);
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        const int row = selected->currentIndex();
        if (row < 0) { return; }
        overlays.removeAt(row);
        selected->removeItem(row);
        select(selected->currentIndex());
    });
    select(selected->currentIndex());
    if (accept(dialog, layout, "Apply")) { document_.setOverlays(std::move(overlays), enabled->isChecked()); }
}

void Editor::manageBrushFilters() {
    auto &brush = canvas_->brush();
    QDialog dialog(this);
    dialog.setObjectName("BrushFiltersDialog");
    auto *layout = form(dialog, "Brush filters");
    auto *selection = new QComboBox(&dialog);
    selection->addItems({"Ignore selection", "Inside selection", "Outside selection"});
    selection->setCurrentIndex(int(brush.selection));
    layout->addRow("Selection", selection);
    auto *outside = new QCheckBox("Apply outside the elevation range", &dialog);
    outside->setChecked(brush.outsideElevation);
    layout->addRow(outside);
    auto *feather = new QCheckBox("Fade across four blocks at the elevation limits", &dialog);
    feather->setChecked(brush.featherElevation);
    layout->addRow(feather);
    auto *slope = new QComboBox(&dialog);
    slope->addItems({"Any slope", "At least", "At most"});
    slope->setCurrentIndex(brush.slopeDegrees < 0 ? 0 : brush.slopeAbove ? 1 : 2);
    auto *degrees = integer(0, 89, brush.slopeDegrees >= 0 ? brush.slopeDegrees : 30, &dialog);
    degrees->setSuffix("°");
    degrees->setEnabled(slope->currentIndex() != 0);
    connect(slope, &QComboBox::currentIndexChanged, &dialog, [degrees](int value) { degrees->setEnabled(value != 0); });
    auto *slopeRow = new QHBoxLayout;
    slopeRow->addWidget(slope);
    slopeRow->addWidget(degrees);
    layout->addRow("Slope", slopeRow);
    QVector<BrushTarget> targets{std::monostate{}};
    QStringList names{"None"};
    for (int i = 0; i < materials_->count(); ++i) {
        targets.append(Terrain(materials_->itemData(i).toInt()));
        names.append(QStringLiteral("Material · %1").arg(materials_->itemText(i)));
    }
    for (int i = 0; i < int(Biome::Count); ++i) {
        targets.append(Biome(i));
        names.append(QStringLiteral("Biome · %1").arg(QString::fromLatin1(name(Biome(i)))));
    }
    for (const auto layer : {Layer::Deciduous, Layer::Pine, Layer::Swamp, Layer::Jungle, Layer::Snow, Layer::Frost, Layer::Sand, Layer::Void, Layer::Lava, Layer::Resources,
                            Layer::Caverns, Layer::Chasms, Layer::Caves, Layer::ReadOnly, Layer::Populate, Layer::Annotations}) {
        targets.append(layer);
        names.append(QStringLiteral("Layer · %1").arg(QString::fromLatin1(name(layer))));
    }
    const auto &world = document_.world();
    for (auto it = world.groundCover.cbegin(); it != world.groundCover.cend(); ++it) {
        targets.append(CustomLayerTarget{CustomLayerTarget::Type::GroundCover, it.key()});
        names.append(QStringLiteral("Ground Cover · %1").arg(it->settings.name));
    }
    for (auto it = world.undergroundPockets.cbegin(); it != world.undergroundPockets.cend(); ++it) {
        targets.append(CustomLayerTarget{CustomLayerTarget::Type::UndergroundPockets, it.key()});
        names.append(QStringLiteral("Underground Pockets · %1").arg(it->name));
    }
    for (auto it = world.tunnelLayers.cbegin(); it != world.tunnelLayers.cend(); ++it) {
        targets.append(CustomLayerTarget{CustomLayerTarget::Type::Tunnel, it.key()});
        names.append(QStringLiteral("Cave/Tunnel · %1").arg(it->name));
    }
    for (auto it = world.objectLayers.cbegin(); it != world.objectLayers.cend(); ++it) {
        targets.append(CustomLayerTarget{CustomLayerTarget::Type::Objects, it.key()});
        names.append(QStringLiteral("Custom Objects · %1").arg(it->name));
    }
    for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
        targets.append(CustomLayerTarget{CustomLayerTarget::Type::Combined, it.key()});
        names.append(QStringLiteral("Combined Layer · %1").arg(it->name));
    }
    const auto target = [&](const BrushTarget &value) {
        auto *choice = new QComboBox(&dialog);
        choice->addItems(names);
        choice->setCurrentIndex(std::max<qsizetype>(0, targets.indexOf(value)));
        return choice;
    };
    auto *include = target(brush.onlyOn), *exclude = target(brush.exceptOn);
    include->setObjectName("BrushOnlyOn");
    exclude->setObjectName("BrushExceptOn");
    layout->addRow("Only on", include);
    layout->addRow("Except on", exclude);
    if (!accept(dialog, layout, "Apply filters")) { return; }
    brush.selection = SelectionFilter(selection->currentIndex());
    brush.outsideElevation = outside->isChecked();
    brush.featherElevation = feather->isChecked();
    brush.slopeDegrees = slope->currentIndex() == 0 ? -1 : degrees->value();
    brush.slopeAbove = slope->currentIndex() == 1;
    brush.onlyOn = targets[include->currentIndex()];
    brush.exceptOn = targets[exclude->currentIndex()];
}

void Editor::copySelection() {
    if (busy_) { return; }
    const auto selection = document_.selectionBounds();
    if (selection.isEmpty()) {
        showError("Paint a selection before copying it.");
        return;
    }
    QDialog dialog(this);
    auto *layout = form(dialog, "Copy selection");
    const auto checkbox = [&](const char *name) {
        auto *box = new QCheckBox(QLatin1String(name), &dialog);
        box->setChecked(true);
        layout->addRow(box);
        return box;
    };
    auto *height = checkbox("Elevation");
    auto *material = checkbox("Surface materials");
    auto *fluids = checkbox("Water and lava");
    auto *layers = checkbox("Layers");
    auto *replace = checkbox("Replace existing layers");
    auto *biomes = checkbox("Biomes");
    auto *annotations = checkbox("Annotations");
    annotations->setChecked(false);
    auto *blend = checkbox("Blend edges");
    blend->setChecked(false);
    auto *create = checkbox("Create missing tiles");
    create->setChecked(false);
    connect(layers, &QCheckBox::toggled, replace, &QCheckBox::setEnabled);
    if (!accept(dialog, layout, "Choose destination")) { return; }
    canvas_->beginSelectionCopy(selection.size(), {height->isChecked(), material->isChecked(), fluids->isChecked(),
                                                   layers->isChecked(), biomes->isChecked(), replace->isChecked(),
                                                   annotations->isChecked(), create->isChecked(), blend->isChecked()});
    toolLabel_->setText("Copy selection");
    toolHint_->setText(create->isChecked()
        ? "Click to place the selection. Zoom out to reach new tiles. Press Escape to cancel."
        : "Click the upper-left corner of the destination. Press Escape to cancel.");
}

void Editor::openMcp() {
    if (!mcp_) { mcp_ = new McpWindow(this); }
    mcp_->show();
    mcp_->raise();
    mcp_->activateWindow();
}

void Editor::runTask(QString title, Task task, bool cancellable, std::function<void()> completed) {
    if (busy_) { return; }
    busy_ = true;
    auto *dialog = new QProgressDialog(std::move(title), cancellable ? QStringLiteral("Cancel") : QString{},
                                       0, cancellable ? 100 : 0, this);
    if (!cancellable) { dialog->setCancelButton(nullptr); }
    dialog->setMinimumDuration(350);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setAutoClose(false);
    dialog->setAutoReset(false);
    dialog->setValue(0);
    struct State { std::atomic_int percent{0}; std::atomic_bool cancelled{false}; };
    const auto state = std::make_shared<State>();
    connect(dialog, &QProgressDialog::canceled, this, [state] { state->cancelled = true; });
    auto *timer = new QTimer(dialog);
    connect(timer, &QTimer::timeout, dialog, [dialog, state, cancellable] {
        if (cancellable && !state->cancelled) { dialog->setValue(state->percent); }
    });
    timer->start(60);
    struct Job { Result result; QString error; };
    auto *watcher = new QFutureWatcher<Job>(dialog);
    connect(watcher, &QFutureWatcher<Job>::finished, this, [this, state, dialog, watcher, completed = std::move(completed)] {
        auto job = watcher->result();
        busy_ = false;
        const bool cancelled = state->cancelled;
        dialog->hide();
        dialog->deleteLater();
        if (cancelled) { return; }
        if (!job.error.isEmpty()) { showError(job.error); return; }
        if (job.result.project) { adopt(std::move(*job.result.project)); }
        if (job.result.explain && !job.result.message.isEmpty()) {
            QMessageBox::information(this, "WorldPainter Native", job.result.message);
        }
        if (completed) { completed(); }
    });
    watcher->setFuture(QtConcurrent::run([state, task = std::move(task)] {
        try {
            return Job{task([state](int percent) { state->percent = percent; return !state->cancelled; }), {}};
        } catch (const std::exception &error) {
            return Job{{}, QString::fromUtf8(error.what())};
        }
    }));
}

void Editor::showError(const QString &text) { QMessageBox::warning(this, "WorldPainter Native", text); }
void Editor::closeEvent(QCloseEvent *event) {
    if (!confirmDiscard()) { event->ignore(); return; }
    clearAutosave();
    event->accept();
}

bool Editor::autosaveNow() {
    if (busy_) { return false; }
    document_.endStroke();
    if (document_.history().isClean()) { return false; }
    try {
        writeWorkspace(document_.project(), autosaveFile());
        writeAutosaveInfo(projectPath_);
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

bool Editor::offerRecovery(bool ask) {
    const auto pending = pendingAutosave();
    if (!pending) { return false; }
    if (ask) {
        QMessageBox box(QMessageBox::Question, "Recover unsaved work?",
            QStringLiteral("WorldPainter closed before your last edits were saved (%1). Recover them?")
                .arg(QLocale().toString(pending->time.toLocalTime(), QLocale::ShortFormat)),
            QMessageBox::NoButton, this);
        auto *recover = box.addButton("Recover", QMessageBox::AcceptRole);
        box.addButton("Discard", QMessageBox::DestructiveRole);
        box.exec();
        if (box.clickedButton() != recover) { clearAutosave(); return false; }
    }
    try {
        auto project = readWorkspace(pending->path);
        adopt(std::move(project));
        projectPath_ = pending->source.endsWith(".wpnative", Qt::CaseInsensitive) ? pending->source : QString{};
        // Recovered work is unsaved until the user saves it.
        document_.history().resetClean();
        updateDocumentLabels();
        return true;
    } catch (const std::exception &error) {
        showError(QStringLiteral("The recovery copy could not be read: %1").arg(QString::fromUtf8(error.what())));
        clearAutosave();
        return false;
    }
}

void Editor::showWelcome() {
    QDialog dialog(this);
    dialog.setObjectName("Welcome");
    dialog.setWindowTitle("Welcome to WorldPainter");
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(24, 24, 24, 24);
    layout->setSpacing(12);
    layout->addWidget(label("WorldPainter", "Brand"));
    auto *intro = label("Paint terrain, then export a playable Minecraft world.", "Muted");
    layout->addWidget(intro);
    auto *actions = new QHBoxLayout;
    actions->setSpacing(8);
    auto *create = new QPushButton("New world…", &dialog);
    create->setObjectName("Primary");
    auto *openButton = new QPushButton("Open project…", &dialog);
    auto *sample = new QPushButton("Explore the sample island", &dialog);
    for (auto *button : {create, openButton, sample}) { actions->addWidget(button); }
    layout->addLayout(actions);
    layout->addSpacing(8);
    layout->addWidget(label("RECENT PROJECTS", "Eyebrow"));
    auto *recent = new QListWidget(&dialog);
    recent->setObjectName("RecentProjects");
    for (const auto &path : recentProjects()) {
        auto *item = new QListWidgetItem(QStringLiteral("%1\n%2").arg(QFileInfo(path).completeBaseName(), QDir::toNativeSeparators(path)), recent);
        item->setData(Qt::UserRole, path);
        item->setSizeHint(QSize(0, 48));
    }
    if (recent->count() == 0) {
        auto *empty = new QListWidgetItem("Projects you open or save appear here.", recent);
        empty->setFlags(Qt::NoItemFlags);
    }
    layout->addWidget(recent, 1);
    auto *tip = label("Press ? at any time for keyboard shortcuts.", "Muted");
    layout->addWidget(tip);
    QString chosen;
    enum { Sample, Create, Open, Recent } choice = Sample;
    connect(create, &QPushButton::clicked, &dialog, [&] { choice = Create; dialog.accept(); });
    connect(openButton, &QPushButton::clicked, &dialog, [&] { choice = Open; dialog.accept(); });
    connect(sample, &QPushButton::clicked, &dialog, &QDialog::accept);
    connect(recent, &QListWidget::itemActivated, &dialog, [&](QListWidgetItem *item) {
        chosen = item->data(Qt::UserRole).toString();
        if (!chosen.isEmpty()) { choice = Recent; dialog.accept(); }
    });
    dialog.resize(560, 460);
    if (dialog.exec() != QDialog::Accepted) { return; }
    if (choice == Create) { newWorld(); }
    else if (choice == Open) { chooseOpen(); }
    else if (choice == Recent) { open(chosen); }
}

void Editor::showShortcuts() {
    QDialog dialog(this);
    dialog.setObjectName("Shortcuts");
    dialog.setWindowTitle("Keyboard shortcuts");
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    auto *table = new QTableWidget(0, 2, &dialog);
    table->setObjectName("ShortcutTable");
    table->setHorizontalHeaderLabels({"Action", "Keys"});
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    const auto add = [&](const QString &action, const QString &keys) {
        const int row = table->rowCount();
        table->insertRow(row);
        table->setItem(row, 0, new QTableWidgetItem(action));
        table->setItem(row, 1, new QTableWidgetItem(keys));
    };
    for (auto *button : tools_->buttons()) {
        static const QRegularExpression key(R"(\((.+)\)$)");
        if (const auto match = key.match(button->toolTip()); match.hasMatch()) { add(button->text() + " tool", match.captured(1)); }
    }
    for (auto *menu : menuBar()->findChildren<QMenu *>()) {
        for (auto *action : menu->actions()) {
            if (action->shortcut().isEmpty()) { continue; }
            add(QString(action->text()).remove('&').remove(QStringLiteral("…")), action->shortcut().toString(QKeySequence::NativeText));
        }
    }
    add("Pan the map", "Space + drag, or middle drag");
    add("Zoom", "Scroll");
    add("Brush size", "Shift + scroll");
    add("Placing an object: turn, mirror, raise", "R, M, scroll");
    add("Cancel a placement or paste", "Esc");
    add("This list", "?");
    layout->addWidget(table);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(480, 560);
    dialog.exec();
}

} // namespace wp
