#include "biome_studio_dialog.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

#include "custom_objects.h"
#include "custom_terrain.h"
#include "java_project.h"
#include "legacy_world.h"
#include "plants.h"

namespace wp {
namespace {

const QStringList ObjectSuffixes{"schematic", "schem", "nbt", "bo2", "bo3"};

QIcon swatch(QRgb color) {
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QColor(0, 0, 0, 80));
    painter.setBrush(QColor::fromRgba(color));
    painter.drawRoundedRect(QRectF(1, 1, 14, 14), 3, 3);
    return pixmap;
}

QSlider *percentSlider(const QString &name, QWidget *parent) {
    auto *slider = new QSlider(Qt::Horizontal, parent);
    slider->setObjectName(name);
    slider->setRange(0, 100);
    return slider;
}

QWidget *section(const QString &title, const QString &hint, QLayout *content, QWidget *parent) {
    auto *box = new QWidget(parent);
    box->setObjectName("StudioSection");
    auto *layout = new QVBoxLayout(box);
    auto *heading = new QLabel(QStringLiteral("<b>%1</b>").arg(title), box);
    heading->setStyleSheet("font-size: 15px;");
    layout->addWidget(heading);
    if (!hint.isEmpty()) {
        auto *note = new QLabel(hint, box);
        note->setWordWrap(true);
        note->setStyleSheet("color: palette(placeholder-text);");
        layout->addWidget(note);
    }
    layout->addLayout(content);
    return box;
}

// A searchable list of every block, with its map colour.
QString pickBlock(QWidget *parent) {
    QDialog dialog(parent);
    dialog.setObjectName("BlockPicker");
    dialog.setWindowTitle("Choose a block");
    auto *layout = new QVBoxLayout(&dialog);
    auto *search = new QLineEdit(&dialog);
    search->setObjectName("BlockSearch");
    search->setPlaceholderText("Search blocks, for example moss or terracotta");
    search->setClearButtonEnabled(true);
    auto *list = new QListWidget(&dialog);
    list->setObjectName("BlockList");
    for (const auto &id : knownBlockIds()) {
        auto *item = new QListWidgetItem(swatch(terrainMaterialInfo(studioMaterial(id)).color), QString(id).remove("minecraft:").replace('_', ' '), list);
        item->setData(Qt::UserRole, id);
    }
    QObject::connect(search, &QLineEdit::textChanged, list, [list](const QString &text) {
        const auto words = text.simplified().split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < list->count(); ++i) {
            auto *item = list->item(i);
            const auto haystack = item->data(Qt::UserRole).toString();
            item->setHidden(!std::all_of(words.cbegin(), words.cend(), [&](const QString &word) {
                return haystack.contains(QString(word).replace(' ', '_'), Qt::CaseInsensitive);
            }));
        }
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    layout->addWidget(search);
    layout->addWidget(list, 1);
    layout->addWidget(buttons);
    dialog.resize(380, 520);
    if (dialog.exec() != QDialog::Accepted || !list->currentItem() || list->currentItem()->isHidden()) { return {}; }
    return list->currentItem()->data(Qt::UserRole).toString();
}

} // namespace

ObjectPreview::ObjectPreview(QWidget *parent) : QWidget(parent) {
    setObjectName("ObjectPreview");
    setMinimumSize(200, 170);
    setCursor(Qt::OpenHandCursor);
    setToolTip("Drag to turn the object, scroll to zoom");
}

void ObjectPreview::setObject(const CustomObject *object) {
    object_ = object;
    update();
}

void ObjectPreview::setMirrored(bool mirrored) {
    mirrored_ = mirrored;
    update();
}

void ObjectPreview::mousePressEvent(QMouseEvent *event) { last_ = event->position().toPoint(); }

void ObjectPreview::mouseMoveEvent(QMouseEvent *event) {
    const auto delta = event->position().toPoint() - last_;
    last_ = event->position().toPoint();
    yaw_ += delta.x() * 0.012;
    pitch_ = std::clamp(pitch_ + delta.y() * 0.008, 0.1, 1.4);
    update();
}

void ObjectPreview::wheelEvent(QWheelEvent *event) {
    zoom_ = std::clamp(zoom_ * (event->angleDelta().y() > 0 ? 1.1 : 1 / 1.1), 0.3, 6.0);
    update();
}

void ObjectPreview::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(rect(), palette().base());
    if (!object_ || object_->blocks.isEmpty()) {
        painter.setPen(palette().placeholderText().color());
        painter.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, "Drop a .schematic, .schem, .nbt, .bo2 or .bo3 file here");
        return;
    }
    const auto &size = object_->size;
    const int step = std::max(1, int(std::ceil(std::cbrt(double(size.x) * size.y * size.z / 60000.0))));
    struct Face { double depth; QPolygonF shape; QColor colour; };
    std::vector<Face> faces;
    const double cy = std::cos(yaw_), sy = std::sin(yaw_), cp = std::cos(pitch_), sp = std::sin(pitch_);
    const double extent = std::max({size.x, size.y, size.z, 1});
    const double scale = zoom_ * std::min(width(), height()) / (extent * 1.9);
    const QPointF centre(width() / 2.0, height() / 2.0 + extent * scale * 0.15);
    const auto project = [&](double x, double y, double z) {
        x -= size.x / 2.0;
        y -= size.y / 2.0;
        if (mirrored_) { x = -x; }
        const double rx = x * cy - y * sy, ry = x * sy + y * cy;
        return std::pair{QPointF(centre.x() + rx * scale, centre.y() + (ry * sp - z * cp) * scale), ry * cp + z * sp};
    };
    const auto blockAt = [&](int x, int y, int z) -> qint32 {
        if (x < 0 || y < 0 || z < 0 || x >= size.x || y >= size.y || z >= size.z) { return -1; }
        return object_->blocks[(qsizetype(x) * size.y + y) * size.z + z];
    };
    for (int x = 0; x < size.x; x += step) {
        for (int y = 0; y < size.y; y += step) {
            for (int z = 0; z < size.z; z += step) {
                const auto value = blockAt(x, y, z);
                if (value < 0) { continue; }
                const auto &material = object_->palette.value(value >= CustomObject::RandomBlock ? 0 : value);
                if (material.id == "minecraft:air" || material.id.isEmpty()) { continue; }
                const QColor colour = QColor::fromRgba(terrainMaterialInfo(material).color);
                const double s = step;
                // The top face, and the two side faces that turn towards the viewer.
                if (blockAt(x, y, z + step) < 0) {
                    auto [a, d] = project(x, y, z + s);
                    faces.push_back({d, QPolygonF{a, project(x + s, y, z + s).first, project(x + s, y + s, z + s).first, project(x, y + s, z + s).first},
                                     colour.lighter(115)});
                }
                const double sideX = (mirrored_ ? -1 : 1) * cy > 0 ? 0 : s;
                {
                    auto [a, d] = project(x + sideX, y, z);
                    faces.push_back({d - 0.5, QPolygonF{a, project(x + sideX, y + s, z).first, project(x + sideX, y + s, z + s).first,
                                                         project(x + sideX, y, z + s).first}, colour.darker(125)});
                }
                const double sideY = sy > 0 ? s : 0;
                {
                    auto [a, d] = project(x, y + sideY, z);
                    faces.push_back({d - 0.5, QPolygonF{a, project(x + s, y + sideY, z).first, project(x + s, y + sideY, z + s).first,
                                                         project(x, y + sideY, z + s).first}, colour.darker(108)});
                }
            }
        }
    }
    std::sort(faces.begin(), faces.end(), [](const Face &a, const Face &b) { return a.depth < b.depth; });
    painter.setPen(Qt::NoPen);
    for (const auto &face : faces) {
        painter.setBrush(face.colour);
        painter.drawPolygon(face.shape);
    }
    painter.setPen(palette().placeholderText().color());
    painter.drawText(rect().adjusted(8, 6, -8, -6), Qt::AlignLeft | Qt::AlignTop,
                     QStringLiteral("%1 × %2 × %3").arg(size.x).arg(size.y).arg(size.z));
}

BiomeStudioDialog::BiomeStudioDialog(Document &document, QWidget *parent) : QDialog(parent), document_(document) {
    setObjectName("BiomeStudio");
    setWindowTitle("Biome Studio");
    setAcceptDrops(true);
    resize(1180, 760);
    previewTimer_ = new QTimer(this);
    previewTimer_->setSingleShot(true);
    previewTimer_->setInterval(120);
    connect(previewTimer_, &QTimer::timeout, this, &BiomeStudioDialog::updatePreview);
    buildUi();
    refreshList();
    const auto ids = studioBiomeIds(document_.world());
    if (!ids.isEmpty()) { selectBiome(ids.first()); }
    else { pages_->setCurrentIndex(0); }
}

QTableWidget *BiomeStudioDialog::blockTable(const QString &name) {
    auto *table = new QTableWidget(0, 3, this);
    table->setObjectName(name);
    table->setHorizontalHeaderLabels({"Block", "Share", ""});
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(40);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setMinimumHeight(120);
    return table;
}

void BiomeStudioDialog::addBlockRow(QTableWidget *table, const QString &block, int weight) {
    const int row = table->rowCount();
    table->insertRow(row);
    auto *item = new QTableWidgetItem(swatch(terrainMaterialInfo(studioMaterial(block)).color), QString(block).remove("minecraft:").replace('_', ' '));
    item->setData(Qt::UserRole, block);
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    table->setItem(row, 0, item);
    auto *share = new QSpinBox(table);
    share->setRange(1, 1000);
    share->setValue(weight);
    connect(share, &QSpinBox::valueChanged, this, &BiomeStudioDialog::schedulePreview);
    table->setCellWidget(row, 1, share);
    auto *remove = new QToolButton(table);
    remove->setText("✕");
    remove->setToolTip("Remove this block");
    connect(remove, &QToolButton::clicked, this, [this, table, item] {
        table->removeRow(table->row(item));
        schedulePreview();
    });
    table->setCellWidget(row, 2, remove);
    schedulePreview();
}

void BiomeStudioDialog::addPlantRow(const QString &plant, int weight) {
    const int row = plants_->rowCount();
    plants_->insertRow(row);
    auto *choice = new QComboBox(plants_);
    choice->setEditable(true);
    for (const auto &spec : plantCatalog()) { choice->addItem(QString::fromUtf8(spec.name)); }
    choice->completer()->setFilterMode(Qt::MatchContains);
    choice->completer()->setCompletionMode(QCompleter::PopupCompletion);
    choice->setCurrentText(plant);
    connect(choice, &QComboBox::currentTextChanged, this, &BiomeStudioDialog::schedulePreview);
    plants_->setCellWidget(row, 0, choice);
    auto *share = new QSpinBox(plants_);
    share->setRange(1, 1000);
    share->setValue(weight);
    connect(share, &QSpinBox::valueChanged, this, &BiomeStudioDialog::schedulePreview);
    plants_->setCellWidget(row, 1, share);
    auto *remove = new QToolButton(plants_);
    remove->setText("✕");
    remove->setToolTip("Remove this plant");
    connect(remove, &QToolButton::clicked, this, [this, choice] {
        for (int r = 0; r < plants_->rowCount(); ++r) {
            if (plants_->cellWidget(r, 0) == choice) { plants_->removeRow(r); break; }
        }
        schedulePreview();
    });
    plants_->setCellWidget(row, 2, remove);
    schedulePreview();
}

void BiomeStudioDialog::buildUi() {
    auto *root = new QVBoxLayout(this);
    auto *splitter = new QSplitter(this);
    root->addWidget(splitter, 1);

    // Left: the project's biomes and the preset library.
    auto *side = new QWidget(splitter);
    auto *sideLayout = new QVBoxLayout(side);
    sideLayout->addWidget(new QLabel("<b>Your biomes</b>", side));
    biomes_ = new QListWidget(side);
    biomes_->setObjectName("StudioBiomes");
    biomes_->setIconSize({40, 40});
    sideLayout->addWidget(biomes_, 1);
    auto *row = new QHBoxLayout;
    auto *create = new QPushButton("New", side);
    create->setObjectName("StudioNew");
    auto *duplicate = new QPushButton("Duplicate", side);
    duplicate->setObjectName("StudioDuplicate");
    auto *remove = new QPushButton("Delete", side);
    remove->setObjectName("StudioDelete");
    row->addWidget(create);
    row->addWidget(duplicate);
    row->addWidget(remove);
    sideLayout->addLayout(row);
    auto *files = new QHBoxLayout;
    auto *importButton = new QPushButton("Import .layer…", side);
    auto *exportButton = new QPushButton("Export .layer…", side);
    exportButton->setObjectName("StudioExport");
    files->addWidget(importButton);
    files->addWidget(exportButton);
    sideLayout->addLayout(files);
    sideLayout->addWidget(new QLabel("<b>Start from a preset</b>", side));
    presets_ = new QListWidget(side);
    presets_->setObjectName("StudioPresets");
    presets_->setViewMode(QListView::IconMode);
    presets_->setIconSize({72, 72});
    presets_->setResizeMode(QListView::Adjust);
    presets_->setMovement(QListView::Static);
    presets_->setSpacing(4);
    presets_->setWordWrap(true);
    for (const auto &preset : builtInStudioBiomes()) {
        auto *item = new QListWidgetItem(QPixmap::fromImage(renderStudioPreview(preset, 72)), preset.name, presets_);
        item->setToolTip(QStringLiteral("Start a new biome from %1").arg(preset.name));
    }
    sideLayout->addWidget(presets_, 1);
    splitter->addWidget(side);

    // Right: an empty state, or the editor.
    pages_ = new QStackedWidget(splitter);
    auto *empty = new QWidget(pages_);
    auto *emptyLayout = new QVBoxLayout(empty);
    auto *welcome = new QLabel("<h2>Make your own biome</h2>"
                               "<p>Pick a preset on the left to start from, or create a new biome.</p>"
                               "<p>A biome mixes ground blocks, plants, trees and your own builds, then you paint it on the map "
                               "like any layer.</p>", empty);
    welcome->setObjectName("StudioEmpty");
    welcome->setAlignment(Qt::AlignCenter);
    welcome->setWordWrap(true);
    emptyLayout->addStretch();
    emptyLayout->addWidget(welcome);
    emptyLayout->addStretch();
    pages_->addWidget(empty);

    auto *scroll = new QScrollArea(pages_);
    scroll->setWidgetResizable(true);
    auto *editor = new QWidget(scroll);
    auto *columns = new QHBoxLayout(editor);
    auto *left = new QVBoxLayout;
    auto *right = new QVBoxLayout;
    columns->addLayout(left, 3);
    columns->addLayout(right, 2);

    auto *identity = new QFormLayout;
    name_ = new QLineEdit(editor);
    name_->setObjectName("StudioName");
    name_->setPlaceholderText("Name your biome");
    connect(name_, &QLineEdit::textChanged, this, &BiomeStudioDialog::schedulePreview);
    color_ = new QPushButton(editor);
    color_->setObjectName("StudioColor");
    color_->setToolTip("The colour of the biome on the map");
    connect(color_, &QPushButton::clicked, this, [this] {
        const auto chosen = QColorDialog::getColor(QColor::fromRgba(colorValue_), this, "Map colour");
        if (chosen.isValid()) {
            colorValue_ = chosen.rgba();
            color_->setIcon(swatch(colorValue_));
        }
    });
    minecraftBiome_ = new QComboBox(editor);
    minecraftBiome_->setObjectName("StudioMinecraftBiome");
    minecraftBiome_->setEditable(true);
    minecraftBiome_->addItem("Keep the biome already there", -1);
    QSet<int> seen;
    for (const auto &info : BiomeTable) {
        if (seen.contains(info.javaId)) { continue; }
        seen.insert(info.javaId);
        minecraftBiome_->addItem(swatch(0xff000000 | info.colour), QString::fromLatin1(info.label), int(info.javaId));
    }
    minecraftBiome_->completer()->setFilterMode(Qt::MatchContains);
    minecraftBiome_->completer()->setCompletionMode(QCompleter::PopupCompletion);
    identity->addRow("Name", name_);
    identity->addRow("Map colour", color_);
    identity->addRow("Minecraft biome", minecraftBiome_);
    left->addWidget(section("Biome", {}, identity, editor));

    auto *groundLayout = new QVBoxLayout;
    ground_ = blockTable("StudioGround");
    groundLayout->addWidget(ground_);
    auto *addGround = new QPushButton("Add a block…", editor);
    addGround->setObjectName("StudioAddGround");
    connect(addGround, &QPushButton::clicked, this, [this] {
        if (const auto block = pickBlock(this); !block.isEmpty()) { addBlockRow(ground_, block, 1); }
    });
    groundLayout->addWidget(addGround, 0, Qt::AlignLeft);
    left->addWidget(section("Ground", "The blocks the surface is made of. Leave it empty to keep the terrain already painted.", groundLayout, editor));

    auto *coverLayout = new QVBoxLayout;
    cover_ = blockTable("StudioCover");
    cover_->setMinimumHeight(80);
    coverLayout->addWidget(cover_);
    auto *coverRow = new QHBoxLayout;
    auto *addCover = new QPushButton("Add a block…", editor);
    connect(addCover, &QPushButton::clicked, this, [this] {
        if (const auto block = pickBlock(this); !block.isEmpty()) { addBlockRow(cover_, block, 1); }
    });
    coverThickness_ = new QSpinBox(editor);
    coverThickness_->setRange(1, 16);
    coverThickness_->setSuffix(" blocks thick");
    coverDensity_ = percentSlider("StudioCoverDensity", editor);
    connect(coverDensity_, &QSlider::valueChanged, this, &BiomeStudioDialog::schedulePreview);
    coverRow->addWidget(addCover);
    coverRow->addWidget(coverThickness_);
    coverRow->addWidget(new QLabel("Coverage", editor));
    coverRow->addWidget(coverDensity_, 1);
    coverLayout->addLayout(coverRow);
    left->addWidget(section("Cover", "An optional layer on top of the ground, such as snow, moss or gravel.", coverLayout, editor));

    auto *plantLayout = new QVBoxLayout;
    auto *plantRow = new QHBoxLayout;
    plantRow->addWidget(new QLabel("How many plants", editor));
    plantDensity_ = percentSlider("StudioPlantDensity", editor);
    connect(plantDensity_, &QSlider::valueChanged, this, &BiomeStudioDialog::schedulePreview);
    plantRow->addWidget(plantDensity_, 1);
    plantLayout->addLayout(plantRow);
    plants_ = new QTableWidget(0, 3, editor);
    plants_->setObjectName("StudioPlants");
    plants_->setHorizontalHeaderLabels({"Plant", "Share", ""});
    plants_->verticalHeader()->hide();
    plants_->verticalHeader()->setDefaultSectionSize(40);
    plants_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    plants_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    plants_->setMinimumHeight(140);
    plantLayout->addWidget(plants_);
    auto *addPlant = new QPushButton("Add a plant", editor);
    addPlant->setObjectName("StudioAddPlant");
    connect(addPlant, &QPushButton::clicked, this, [this] { addPlantRow("Short Grass", 1); });
    plantLayout->addWidget(addPlant, 0, Qt::AlignLeft);
    left->addWidget(section("Plants", "Flowers, grass, bushes and crops. Shares set how often each one appears.", plantLayout, editor));

    auto *treeLayout = new QFormLayout;
    static constexpr const char *treeNames[]{"Oak and birch", "Pine and spruce", "Swamp oaks", "Jungle trees"};
    for (std::size_t i = 0; i < trees_.size(); ++i) {
        trees_[i] = percentSlider(QStringLiteral("StudioTrees%1").arg(i), editor);
        connect(trees_[i], &QSlider::valueChanged, this, &BiomeStudioDialog::schedulePreview);
        treeLayout->addRow(treeNames[i], trees_[i]);
    }
    left->addWidget(section("Trees", "WorldPainter's own forests. Slide right for denser woods.", treeLayout, editor));

    auto *objectLayout = new QVBoxLayout;
    objects_ = new QListWidget(editor);
    objects_->setObjectName("StudioObjects");
    objects_->setMinimumHeight(90);
    objectLayout->addWidget(objects_);
    auto *objectButtons = new QHBoxLayout;
    auto *addObject = new QPushButton("Add builds…", editor);
    connect(addObject, &QPushButton::clicked, this, [this] {
        addObjectFiles(QFileDialog::getOpenFileNames(this, "Add builds", {}, "Builds (*.schematic *.schem *.nbt *.bo2 *.bo3)"));
    });
    auto *removeObject = new QPushButton("Remove", editor);
    connect(removeObject, &QPushButton::clicked, this, [this] {
        const int row = objects_->currentRow();
        if (row < 0) { return; }
        objectList_.removeAt(row);
        refreshObjects();
    });
    objectButtons->addWidget(addObject);
    objectButtons->addWidget(removeObject);
    objectButtons->addStretch();
    objectLayout->addLayout(objectButtons);
    auto *objectSettings = new QFormLayout;
    objectDensity_ = percentSlider("StudioObjectDensity", editor);
    objectDensity_->setMinimum(0);
    connect(objectDensity_, &QSlider::valueChanged, this, &BiomeStudioDialog::schedulePreview);
    objectSpacing_ = new QSpinBox(editor);
    objectSpacing_->setRange(1, 256);
    objectSpacing_->setSuffix(" blocks apart");
    connect(objectSpacing_, &QSpinBox::valueChanged, this, &BiomeStudioDialog::schedulePreview);
    objectSettings->addRow("How many", objectDensity_);
    objectSettings->addRow("Spacing", objectSpacing_);
    objectLayout->addLayout(objectSettings);
    objectPreview_ = new ObjectPreview(editor);
    objectLayout->addWidget(objectPreview_);
    auto *perObject = new QFormLayout;
    objectFrequency_ = new QSpinBox(editor);
    objectFrequency_->setRange(1, 100);
    objectFrequency_->setSuffix(" %");
    objectPlacement_ = new QComboBox(editor);
    objectPlacement_->setObjectName("StudioObjectPlacement");
    objectPlacement_->addItems({"On land", "Under water", "On the water", "Anywhere"});
    objectRotation_ = new QCheckBox("Turn each copy randomly", editor);
    objectMirror_ = new QCheckBox("Mirror some copies", editor);
    perObject->addRow("Chance", objectFrequency_);
    perObject->addRow("Placement", objectPlacement_);
    perObject->addRow(objectRotation_);
    perObject->addRow(objectMirror_);
    objectLayout->addLayout(perObject);
    const auto editObject = [this] {
        const int row = objects_->currentRow();
        if (loading_ || row < 0 || row >= objectList_.size()) { return; }
        auto &attributes = objectList_[row].attributes;
        attributes.frequency = objectFrequency_->value();
        const int placement = objectPlacement_->currentIndex();
        attributes.spawnOnLand = placement == 0 || placement == 3;
        attributes.spawnInWater = placement == 1 || placement == 3;
        attributes.spawnOnWater = placement == 2 || placement == 3;
        attributes.randomRotation = objectRotation_->isChecked() || objectMirror_->isChecked();
        attributes.randomRotationOnly = objectRotation_->isChecked() && !objectMirror_->isChecked();
        attributes.randomMirroringOnly = objectMirror_->isChecked() && !objectRotation_->isChecked();
        objectPreview_->setMirrored(objectMirror_->isChecked());
        schedulePreview();
    };
    connect(objectFrequency_, &QSpinBox::valueChanged, this, editObject);
    connect(objectPlacement_, &QComboBox::currentIndexChanged, this, editObject);
    connect(objectRotation_, &QCheckBox::toggled, this, editObject);
    connect(objectMirror_, &QCheckBox::toggled, this, editObject);
    connect(objects_, &QListWidget::currentRowChanged, this, [this](int row) {
        const bool valid = row >= 0 && row < objectList_.size();
        objectPreview_->setObject(valid ? &objectList_[row] : nullptr);
        if (!valid) { return; }
        loading_ = true;
        const auto &attributes = objectList_[row].attributes;
        objectFrequency_->setValue(attributes.frequency);
        objectPlacement_->setCurrentIndex(attributes.spawnOnLand && (attributes.spawnInWater || attributes.spawnOnWater) ? 3
                                          : attributes.spawnInWater ? 1 : attributes.spawnOnWater ? 2 : 0);
        objectRotation_->setChecked(attributes.randomRotation && !attributes.randomMirroringOnly);
        objectMirror_->setChecked(attributes.randomRotation && !attributes.randomRotationOnly);
        objectPreview_->setMirrored(objectMirror_->isChecked());
        loading_ = false;
    });
    right->addWidget(section("Builds", "Drop .schematic, .schem, .nbt, .bo2 or .bo3 files anywhere in this window. Drag the preview to turn it.",
                             objectLayout, editor));

    auto *previewLayout = new QVBoxLayout;
    preview_ = new QLabel(editor);
    preview_->setObjectName("StudioPreview");
    preview_->setMinimumSize(240, 240);
    preview_->setAlignment(Qt::AlignCenter);
    previewLayout->addWidget(preview_);
    right->insertWidget(0, section("Preview", "How a patch of this biome looks from above.", previewLayout, editor));
    right->addStretch();
    left->addStretch();
    scroll->setWidget(editor);
    pages_->addWidget(scroll);
    splitter->addWidget(pages_);
    splitter->setStretchFactor(1, 3);

    // Bottom bar.
    status_ = new QLabel(this);
    status_->setObjectName("StudioStatus");
    auto *bar = new QDialogButtonBox(this);
    auto *saveButton = bar->addButton("Save biome", QDialogButtonBox::AcceptRole);
    saveButton->setObjectName("StudioSave");
    saveButton->setDefault(true);
    bar->addButton(QDialogButtonBox::Close);
    connect(saveButton, &QPushButton::clicked, this, [this] { save(); });
    connect(bar, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(status_, 1);
    bottom->addWidget(bar);
    root->addLayout(bottom);

    connect(biomes_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        if (!item) { return; }
        const auto id = item->data(Qt::UserRole).toString();
        if (id == currentId_) { return; }
        if (const auto biome = readStudioBiome(document_.world(), id)) { load(*biome, id); }
    });
    connect(presets_, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        startFrom(builtInStudioBiomes().value(presets_->row(item)));
    });
    connect(create, &QPushButton::clicked, this, [this] {
        StudioBiome biome;
        biome.name = "New biome";
        biome.ground.rows.append({studioMaterial("minecraft:grass_block"), 1});
        startFrom(biome);
    });
    connect(duplicate, &QPushButton::clicked, this, [this] {
        auto biome = current();
        biome.name += " copy";
        biome.ground.identity = {};
        biome.cover.identity = {};
        startFrom(biome);
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        if (currentId_.isEmpty()) { return; }
        if (QMessageBox::question(this, "Delete biome", QStringLiteral("Delete %1? Painted areas lose it.").arg(name_->text())) != QMessageBox::Yes) {
            return;
        }
        try { removeStudioBiome(document_, currentId_); }
        catch (const std::exception &error) { QMessageBox::warning(this, "Biome Studio", QString::fromUtf8(error.what())); return; }
        currentId_.clear();
        refreshList();
        pages_->setCurrentIndex(0);
    });
    connect(exportButton, &QPushButton::clicked, this, &BiomeStudioDialog::exportPreset);
    connect(importButton, &QPushButton::clicked, this, &BiomeStudioDialog::importPreset);
}

void BiomeStudioDialog::refreshList() {
    const QSignalBlocker blocker(biomes_);
    biomes_->clear();
    for (const auto &id : studioBiomeIds(document_.world())) {
        const auto biome = readStudioBiome(document_.world(), id);
        auto *item = new QListWidgetItem(QPixmap::fromImage(renderStudioPreview(*biome, 40)), biome->name, biomes_);
        item->setData(Qt::UserRole, id);
        if (id == currentId_) { biomes_->setCurrentItem(item); }
    }
    if (biomes_->count() == 0) {
        auto *hint = new QListWidgetItem("No biomes yet", biomes_);
        hint->setFlags(Qt::NoItemFlags);
    }
}

void BiomeStudioDialog::selectBiome(const QString &id) {
    if (const auto biome = readStudioBiome(document_.world(), id)) {
        load(*biome, id);
        refreshList();
    }
}

void BiomeStudioDialog::startFrom(const StudioBiome &preset) {
    load(preset, {});
    biomes_->clearSelection();
    status_->setText("Not saved yet: press Save biome to add it to your project.");
}

void BiomeStudioDialog::load(const StudioBiome &biome, const QString &id) {
    loading_ = true;
    currentId_ = id;
    name_->setText(biome.name);
    colorValue_ = biome.color;
    color_->setIcon(swatch(colorValue_));
    color_->setText(QColor::fromRgba(colorValue_).name());
    const int biomeIndex = minecraftBiome_->findData(biome.biome);
    minecraftBiome_->setCurrentIndex(std::max(0, biomeIndex));
    ground_->setRowCount(0);
    for (const auto &row : biome.ground.rows) { addBlockRow(ground_, row.material.id, row.occurrence); }
    cover_->setRowCount(0);
    for (const auto &row : biome.cover.rows) { addBlockRow(cover_, row.material.id, row.occurrence); }
    coverThickness_->setValue(biome.coverThickness);
    coverDensity_->setValue(biome.cover.rows.isEmpty() ? 100 : biome.coverDensity);
    plants_->setRowCount(0);
    for (const auto &plant : biome.plants) { addPlantRow(plant.plant, plant.weight); }
    plantDensity_->setValue(biome.plantDensity);
    for (std::size_t i = 0; i < trees_.size(); ++i) { trees_[i]->setValue(biome.trees[i]); }
    objectList_ = biome.objects;
    objectDensity_->setValue(biome.objectDensity);
    objectSpacing_->setValue(biome.objectSpacing);
    refreshObjects();
    loading_ = false;
    pages_->setCurrentIndex(1);
    status_->setText(id.isEmpty() ? QString() : QStringLiteral("Paint it with the Layer brush: it is listed as %1.").arg(biome.name));
    updatePreview();
}

void BiomeStudioDialog::refreshObjects() {
    const int row = objects_->currentRow();
    objects_->clear();
    for (const auto &object : objectList_) {
        objects_->addItem(QStringLiteral("%1  ·  %2 × %3 × %4").arg(object.name).arg(object.size.x).arg(object.size.y).arg(object.size.z));
    }
    if (objectList_.isEmpty()) {
        auto *hint = new QListWidgetItem("No builds yet: drop files here", objects_);
        hint->setFlags(Qt::NoItemFlags);
        objectPreview_->setObject(nullptr);
    } else {
        objects_->setCurrentRow(std::clamp(row, 0, int(objectList_.size()) - 1));
    }
    schedulePreview();
}

bool BiomeStudioDialog::addObjectFiles(const QStringList &paths) {
    QStringList errors;
    int added = 0;
    for (const auto &path : paths) {
        if (!ObjectSuffixes.contains(QFileInfo(path).suffix().toLower())) { continue; }
        try {
            objectList_.append(loadCustomObject(path));
            ++added;
        } catch (const std::exception &error) {
            errors.append(QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), QString::fromUtf8(error.what())));
        }
    }
    if (added) {
        if (pages_->currentIndex() == 0) {
            StudioBiome biome;
            biome.name = "New biome";
            biome.ground.rows.append({studioMaterial("minecraft:grass_block"), 1});
            const auto keep = objectList_;
            load(biome, {});
            objectList_ = keep;
        }
        if (objectDensity_->value() == 0) { objectDensity_->setValue(20); }
        refreshObjects();
        objects_->setCurrentRow(int(objectList_.size()) - 1);
    }
    if (!errors.isEmpty()) { status_->setText(errors.join("  ")); }
    return added > 0;
}

void BiomeStudioDialog::dragEnterEvent(QDragEnterEvent *event) {
    for (const auto &url : event->mimeData()->urls()) {
        if (ObjectSuffixes.contains(QFileInfo(url.toLocalFile()).suffix().toLower()) || url.toLocalFile().endsWith(".layer")) {
            event->acceptProposedAction();
            return;
        }
    }
}

void BiomeStudioDialog::dropEvent(QDropEvent *event) {
    QStringList paths;
    for (const auto &url : event->mimeData()->urls()) { paths.append(url.toLocalFile()); }
    addObjectFiles(paths);
    event->acceptProposedAction();
}

StudioBiome BiomeStudioDialog::current() const {
    StudioBiome biome;
    biome.name = name_->text().trimmed();
    biome.color = colorValue_;
    biome.biome = minecraftBiome_->currentData().isValid() ? minecraftBiome_->currentData().toInt() : -1;
    const auto rows = [](QTableWidget *table, CustomTerrain &terrain) {
        for (int r = 0; r < table->rowCount(); ++r) {
            const auto id = table->item(r, 0)->data(Qt::UserRole).toString();
            terrain.rows.append({studioMaterial(id), static_cast<QSpinBox *>(table->cellWidget(r, 1))->value()});
        }
    };
    if (const auto existing = readStudioBiome(document_.world(), currentId_)) {
        biome.description = existing->description;
        biome.ground.identity = existing->ground.identity;
        biome.cover.identity = existing->cover.identity;
    }
    rows(ground_, biome.ground);
    rows(cover_, biome.cover);
    if (biome.ground.rows.isEmpty()) { biome.ground.identity = {}; }
    biome.coverThickness = coverThickness_->value();
    biome.coverDensity = coverDensity_->value();
    for (int r = 0; r < plants_->rowCount(); ++r) {
        biome.plants.append({static_cast<QComboBox *>(plants_->cellWidget(r, 0))->currentText(),
                             static_cast<QSpinBox *>(plants_->cellWidget(r, 1))->value()});
    }
    biome.plantDensity = plantDensity_->value();
    for (std::size_t i = 0; i < trees_.size(); ++i) { biome.trees[i] = trees_[i]->value(); }
    biome.objects = objectList_;
    biome.objectDensity = objectDensity_->value();
    biome.objectSpacing = objectSpacing_->value();
    return biome;
}

void BiomeStudioDialog::schedulePreview() {
    if (!loading_) { previewTimer_->start(); }
}

void BiomeStudioDialog::updatePreview() {
    const int side = std::max(200, std::min(preview_->width(), 320));
    auto image = renderStudioPreview(current(), side);
    QPixmap pixmap = QPixmap::fromImage(image);
    preview_->setPixmap(pixmap);
}

bool BiomeStudioDialog::save() {
    try {
        currentId_ = applyStudioBiome(document_, current(), currentId_);
    } catch (const std::exception &error) {
        status_->setText(QString::fromUtf8(error.what()));
        return false;
    }
    refreshList();
    status_->setText(QStringLiteral("Saved. Paint it with the Layer brush: it is listed as %1.").arg(name_->text()));
    return true;
}

void BiomeStudioDialog::exportPreset() {
    if (currentId_.isEmpty() && !save()) { return; }
    const auto path = QFileDialog::getSaveFileName(this, "Export biome", name_->text() + ".layer", "WorldPainter layers (*.layer)");
    if (path.isEmpty()) { return; }
    try {
        writeJavaCombinedLayerPreset(currentId_, document_.world(), path.endsWith(".layer") ? path : path + ".layer");
        status_->setText("Exported. WorldPainter can import this file with Import custom layer.");
    } catch (const std::exception &error) {
        status_->setText(QString::fromUtf8(error.what()));
    }
}

void BiomeStudioDialog::importPreset() {
    const auto path = QFileDialog::getOpenFileName(this, "Import biome", {}, "WorldPainter layers (*.layer)");
    if (path.isEmpty()) { return; }
    try {
        auto [id, preset] = readJavaLayerPreset(path);
        if (!std::holds_alternative<CombinedLayerPreset>(preset)) { throw std::runtime_error("This file holds a single layer, not a biome."); }
        if (document_.world().hasCustomLayer(id)) { throw std::runtime_error("This biome is already in the project."); }
        document_.importLayerPresets({{id, std::move(preset)}});
        if (readStudioBiome(document_.world(), id)) {
            selectBiome(id);
        } else {
            refreshList();
            status_->setText("Imported as a Combined Layer. It was not made in the Biome Studio, so edit it from Combined Layers.");
        }
    } catch (const std::exception &error) {
        status_->setText(QString::fromUtf8(error.what()));
    }
}

} // namespace wp
