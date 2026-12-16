#include "custom_objects_dialog.h"

#include "custom_objects.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace wp {

namespace {

QString objectSummary(const CustomObject &object) {
    static const char *kinds[]{"bo2", "bo3", "schematic", "schem", "structure"};
    return QStringLiteral("%1  (%2, %3×%4×%5, frequency %6)").arg(object.name, kinds[int(object.kind)])
        .arg(object.size.x).arg(object.size.y).arg(object.size.z).arg(object.attributes.frequency);
}

// Per-object attributes (WorldPainter's Edit Object Attributes dialog).
bool editAttributes(QWidget *parent, CustomObject &object) {
    QDialog dialog(parent);
    dialog.setObjectName("CustomObjectAttributes");
    dialog.setWindowTitle(QStringLiteral("Object %1").arg(object.name));
    auto *form = new QFormLayout(&dialog);
    auto &a = object.attributes;
    auto *name = new QLineEdit(object.name, &dialog);
    form->addRow("Name", name);
    auto *frequency = new QSpinBox(&dialog);
    frequency->setRange(0, 10000);
    frequency->setValue(a.frequency);
    form->addRow("Frequency", frequency);
    const auto offset = object.offset();
    auto *offsetX = new QSpinBox(&dialog), *offsetY = new QSpinBox(&dialog), *offsetZ = new QSpinBox(&dialog);
    auto *offsetRow = new QHBoxLayout;
    for (auto [box, value] : {std::pair{offsetX, offset.x}, {offsetY, offset.y}, {offsetZ, offset.z}}) {
        box->setRange(-4096, 4096);
        box->setValue(value);
        offsetRow->addWidget(box);
    }
    form->addRow("Offset (x, y, height)", offsetRow);
    auto *placement = new QComboBox(&dialog);
    placement->addItems({"On the terrain", "At a fixed height"});
    placement->setCurrentIndex(a.heightMode == CustomObjectAttributes::HeightFixed ? 1 : 0);
    form->addRow("Height", placement);
    auto *verticalOffset = new QSpinBox(&dialog);
    verticalOffset->setRange(-4096, 4096);
    verticalOffset->setValue(a.verticalOffset);
    form->addRow("Vertical offset", verticalOffset);
    auto *variation = new QSpinBox(&dialog);
    variation->setRange(0, 255);
    variation->setValue(a.yVariation);
    form->addRow("Random height variation", variation);
    auto *rotation = new QComboBox(&dialog);
    rotation->addItems({"None", "Random rotation and mirroring", "Random rotation only", "Random mirroring only"});
    rotation->setCurrentIndex(a.randomRotation ? 1 : a.randomRotationOnly ? 2 : a.randomMirroringOnly ? 3 : 0);
    form->addRow("Orientation", rotation);
    const auto collisions = QStringList{"Any block except air", "Solid blocks", "Nothing"};
    auto *collision = new QComboBox(&dialog);
    collision->addItems(collisions);
    collision->setCurrentIndex(std::clamp(a.collisionMode - 1, 0, 2));
    form->addRow("Collides with", collision);
    auto *underground = new QComboBox(&dialog);
    underground->addItems({"Replace all blocks", "Replace with solid blocks only", "Keep existing blocks"});
    underground->setCurrentIndex(std::clamp(a.undergroundMode - 1, 0, 2));
    form->addRow("Below the surface", underground);
    auto *leaves = new QComboBox(&dialog);
    leaves->addItems({"Leave unchanged", "Decay", "Persistent"});
    leaves->setCurrentIndex(std::clamp(a.leafDecay - 1, 0, 2));
    form->addRow("Leaves", leaves);
    const auto flag = [&](const QString &label, bool value) {
        auto *box = new QCheckBox(label, &dialog);
        box->setChecked(value);
        form->addRow(box);
        return box;
    };
    auto *onLand = flag("Spawn on land", a.spawnOnLand);
    auto *foundation = flag("Needs a foundation", a.needsFoundation);
    auto *inWater = flag("Spawn under water", a.spawnInWater);
    auto *onWater = flag("Float on water", a.spawnOnWater);
    auto *inLava = flag("Spawn under lava", a.spawnInLava);
    auto *onLava = flag("Float on lava", a.spawnOnLava);
    auto *noCollide = flag("Floating objects ignore the floor", a.spawnOnWaterNoCollide);
    auto *extend = flag("Extend the foundation down to the ground", a.extendFoundation);
    auto *connect = flag("Connect fences, panes and bars", a.connectBlocks);
    auto *waterlogged = flag("Manage waterlogging", a.manageWaterlogged);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) { return false; }
    object.name = name->text().trimmed().isEmpty() ? object.name : name->text().trimmed();
    a.frequency = frequency->value();
    const ObjectVector chosen{offsetX->value(), offsetY->value(), offsetZ->value()};
    if (chosen.x || chosen.y || chosen.z) { a.offset = chosen; } else { a.offset.reset(); }
    a.heightMode = placement->currentIndex() == 1 ? CustomObjectAttributes::HeightFixed : CustomObjectAttributes::HeightTerrain;
    a.verticalOffset = verticalOffset->value();
    a.yVariation = variation->value();
    a.randomRotation = rotation->currentIndex() == 1;
    a.randomRotationOnly = rotation->currentIndex() == 2;
    a.randomMirroringOnly = rotation->currentIndex() == 3;
    a.collisionMode = collision->currentIndex() + 1;
    a.undergroundMode = underground->currentIndex() + 1;
    a.leafDecay = leaves->currentIndex() + 1;
    a.spawnOnLand = onLand->isChecked();
    a.needsFoundation = foundation->isChecked();
    a.spawnInWater = inWater->isChecked();
    a.spawnOnWater = onWater->isChecked();
    a.spawnInLava = inLava->isChecked();
    a.spawnOnLava = onLava->isChecked();
    a.spawnOnWaterNoCollide = noCollide->isChecked();
    a.extendFoundation = extend->isChecked();
    a.connectBlocks = connect->isChecked();
    a.manageWaterlogged = waterlogged->isChecked();
    return true;
}

} // namespace

std::optional<CustomObjectLayer> editCustomObjectLayer(QWidget *parent, CustomObjectLayer layer) {
    QDialog dialog(parent);
    dialog.setObjectName("CustomObjectLayerSettings");
    dialog.setWindowTitle("Custom Objects layer");
    dialog.resize(560, 520);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *name = new QLineEdit(layer.name, &dialog);
    name->setObjectName("CustomObjectLayerName");
    form->addRow("Name", name);
    auto color = QColor::fromRgb(layer.color);
    auto *colorButton = new QPushButton(&dialog);
    const auto showColor = [&] { colorButton->setText(color.name()); colorButton->setStyleSheet(QStringLiteral("background:%1").arg(color.name())); };
    showColor();
    QObject::connect(colorButton, &QPushButton::clicked, &dialog, [&] {
        const auto chosen = QColorDialog::getColor(color, &dialog, "Layer colour");
        if (chosen.isValid()) { color = chosen; showColor(); }
    });
    form->addRow("Colour", colorButton);
    auto *density = new QSpinBox(&dialog);
    density->setObjectName("CustomObjectDensity");
    density->setRange(1, 100000);
    density->setValue(layer.density);
    density->setToolTip("Higher values place fewer objects: one in density × 64 painted columns at full intensity.");
    form->addRow("Spacing", density);
    auto *gridX = new QSpinBox(&dialog), *gridY = new QSpinBox(&dialog);
    gridX->setRange(1, 512);
    gridY->setRange(1, 512);
    gridX->setValue(layer.gridX);
    gridY->setValue(layer.gridY);
    auto *grid = new QHBoxLayout;
    grid->addWidget(gridX);
    grid->addWidget(gridY);
    form->addRow("Grid (x, y)", grid);
    auto *displacement = new QSpinBox(&dialog);
    displacement->setRange(0, 512);
    displacement->setValue(layer.randomDisplacement);
    form->addRow("Random displacement", displacement);
    auto *exportLayer = new QCheckBox("Export this layer", &dialog);
    exportLayer->setChecked(layer.exportLayer);
    form->addRow(exportLayer);

    auto *list = new QListWidget(&dialog);
    list->setObjectName("CustomObjectList");
    layout->addWidget(list);
    auto objects = layer.objects;
    const auto refresh = [&] {
        list->clear();
        for (const auto &object : objects) { list->addItem(objectSummary(object)); }
    };
    refresh();
    auto *row = new QHBoxLayout;
    auto *add = new QPushButton("Add objects…", &dialog);
    add->setObjectName("AddCustomObjects");
    auto *edit = new QPushButton("Attributes…", &dialog);
    auto *remove = new QPushButton("Remove", &dialog);
    for (auto *button : {add, edit, remove}) { row->addWidget(button); }
    layout->addLayout(row);
    QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
        QStringList patterns;
        for (const auto &suffix : customObjectFileSuffixes()) { patterns.append("*." + suffix); }
        const auto files = QFileDialog::getOpenFileNames(&dialog, "Add custom objects", {},
                                                         QStringLiteral("Custom objects (%1)").arg(patterns.join(' ')));
        QStringList errors;
        for (const auto &file : files) {
            try { objects.append(loadCustomObject(file)); }
            catch (const std::exception &error) { errors.append(QStringLiteral("%1: %2").arg(file, QString::fromUtf8(error.what()))); }
        }
        if (!errors.isEmpty()) { QMessageBox::warning(&dialog, "Custom objects", errors.join('\n')); }
        refresh();
    });
    QObject::connect(edit, &QPushButton::clicked, &dialog, [&] {
        const int index = list->currentRow();
        if (index >= 0 && editAttributes(&dialog, objects[index])) { refresh(); list->setCurrentRow(index); }
    });
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, [&] { edit->click(); });
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
        const int index = list->currentRow();
        if (index >= 0) { objects.removeAt(index); refresh(); }
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (name->text().trimmed().isEmpty() || objects.isEmpty()) {
            QMessageBox::warning(&dialog, "Custom Objects layer", "Enter a name and add at least one object.");
            return;
        }
        dialog.accept();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) { return std::nullopt; }
    layer.name = name->text().trimmed();
    layer.color = color.rgba();
    layer.density = density->value();
    layer.gridX = gridX->value();
    layer.gridY = gridY->value();
    layer.randomDisplacement = displacement->value();
    layer.exportLayer = exportLayer->isChecked();
    layer.objects = std::move(objects);
    if (layer.providerName.isEmpty()) { layer.providerName = layer.name; }
    return layer;
}

} // namespace wp
