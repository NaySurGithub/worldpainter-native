#include "custom_terrain_dialog.h"
#include "custom_terrain.h"

#include <QCheckBox>
#include <QComboBox>
#include "block_picker.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTableWidget>
#include <algorithm>
#include <cmath>

namespace wp {
namespace {

QString propertyText(const TerrainMaterial &material) {
    QStringList fields;
    for (auto it = material.properties.cbegin(); it != material.properties.cend(); ++it) {
        fields.append(it.key() + "=" + it.value());
    }
    return fields.join(", ");
}

std::optional<TerrainMaterial> materialFromText(QString id, QString properties) {
    static const QRegularExpression legacy(R"(^([0-9]{1,4}):([0-9]{1,2})$)");
    static const QRegularExpression named(R"(^[a-z0-9_.-]+:[a-z0-9_./-]+$)");
    static const QRegularExpression assignment(R"(^([a-z0-9_]+)\s*=\s*([a-z0-9_.-]+)$)");
    id = id.trimmed().toLower();
    properties = properties.trimmed();
    if (const auto match = legacy.match(id); match.hasMatch()) {
        const int block = match.captured(1).toInt(), data = match.captured(2).toInt();
        if (block <= 4095 && data <= 15 && properties.isEmpty()) { return legacyTerrainMaterial(block, data); }
        return std::nullopt;
    }
    if (!id.contains(':')) { id.prepend("minecraft:"); }
    if (!named.match(id).hasMatch()) { return std::nullopt; }
    QMap<QString, QString> states;
    if (!properties.isEmpty()) {
        for (const auto &field : properties.split(',')) {
            const auto part = assignment.match(field.trimmed());
            if (!part.hasMatch() || states.contains(part.captured(1))) { return std::nullopt; }
            states.insert(part.captured(1), part.captured(2));
        }
    }
    return resolveTerrainMaterial(std::move(id), std::move(states));
}

} // namespace

std::optional<CustomTerrain> editCustomTerrain(QWidget *parent, CustomTerrain terrain) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Custom terrain");
    dialog.setObjectName("CustomTerrainDialog");
    dialog.setMinimumWidth(660);
    auto *layout = new QFormLayout(&dialog);
    layout->setContentsMargins(23, 23, 23, 23);
    layout->setVerticalSpacing(9);
    auto *name = new QLineEdit(terrain.name, &dialog);
    name->setObjectName("CustomTerrainName");
    name->setMaxLength(4096);
    layout->addRow("Name", name);
    auto *mode = new QComboBox(&dialog);
    mode->setObjectName("CustomTerrainMode");
    mode->addItems({"Single block", "Random noise", "Blobs", "Layers"});
    mode->setCurrentIndex(int(terrain.mode));
    layout->addRow("Pattern", mode);
    auto *biome = new QComboBox(&dialog);
    biome->addItem("Automatic");
    for (int i = 0; i < int(Biome::Count); ++i) { biome->addItem(QString::fromLatin1(wp::name(Biome(i)))); }
    if (terrain.javaBiomeId) { biome->addItem(QStringLiteral("Java biome ID %1").arg(*terrain.javaBiomeId)); }
    biome->setCurrentIndex(terrain.biome ? int(*terrain.biome) + 1 : terrain.javaBiomeId ? biome->count() - 1 : 0);
    layout->addRow("Default biome", biome);
    auto *color = new QLineEdit(&dialog);
    color->setMaxLength(9);
    color->setPlaceholderText("Automatic");
    if (terrain.color) { color->setText(QStringLiteral("#%1").arg(*terrain.color, *terrain.color > 0xffffff ? 8 : 6, 16, QChar('0'))); }
    layout->addRow("Map colour", color);

    auto *rows = new QTableWidget(0, 4, &dialog);
    rows->setObjectName("CustomTerrainRows");
    rows->setHorizontalHeaderLabels({"Block", "Block states", "Weight", "Blob scale"});
    rows->verticalHeader()->hide();
    rows->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    rows->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    rows->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    rows->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    rows->horizontalHeaderItem(1)->setToolTip("Comma-separated block states such as axis=x or facing=north,waterlogged=false");
    rows->setSelectionBehavior(QAbstractItemView::SelectRows);
    rows->setSelectionMode(QAbstractItemView::SingleSelection);
    rows->setMinimumHeight(155);
    layout->addRow(rows);
    const auto append = [&](const CustomTerrain::Row &row, int original = -1) {
        const int i = rows->rowCount();
        rows->insertRow(i);
        const QString values[]{row.material.id, propertyText(row.material), QString::number(row.occurrence), QString::number(row.scale, 'g', 9)};
        for (int column = 0; column < rows->columnCount(); ++column) {
            rows->setItem(i, column, new QTableWidgetItem(values[column]));
        }
        rows->item(i, 0)->setData(Qt::UserRole, original);
    };
    const CustomTerrain::Row empty{legacyTerrainMaterial(3, 0), 1, 1};
    for (int i = 0; i < terrain.rows.size(); ++i) { append(terrain.rows[i], i); }
    if (rows->rowCount() == 0) { append(empty); }
    auto *rowButtons = new QHBoxLayout;
    auto *add = new QPushButton("Add block", &dialog);
    auto *remove = new QPushButton("Remove block", &dialog);
    auto *up = new QPushButton("Move up", &dialog);
    auto *down = new QPushButton("Move down", &dialog);
    for (auto *button : {add, remove, up, down}) { rowButtons->addWidget(button); }
    rowButtons->addStretch();
    layout->addRow(rowButtons);
    // Blocks come from the searchable picker; the id stays editable for custom or modded blocks.
    QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
        if (rows->rowCount() >= 1024) { return; }
        const auto block = pickBlock(&dialog);
        if (block.isEmpty()) { return; }
        auto row = empty;
        row.material = TerrainMaterial{.id = block};
        if (const auto known = materialFromText(block, {})) { row.material = *known; }
        append(row);
        rows->selectRow(rows->rowCount() - 1);
    });
    QObject::connect(rows, &QTableWidget::cellDoubleClicked, &dialog, [&](int row, int column) {
        if (column != 0) { return; }
        const auto block = pickBlock(&dialog, rows->item(row, 0)->text());
        if (!block.isEmpty()) { rows->item(row, 0)->setText(block); }
    });
    rows->horizontalHeaderItem(0)->setToolTip("Double-click a block to choose it from the list of every Minecraft block");
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (rows->rowCount() > 1 && rows->currentRow() >= 0) { rows->removeRow(rows->currentRow()); }
    });
    const auto move = [&](int direction) {
        const int source = rows->currentRow(), target = source + direction;
        if (source < 0 || target < 0 || target >= rows->rowCount()) { return; }
        for (int column = 0; column < rows->columnCount(); ++column) {
            auto *item = rows->takeItem(source, column);
            rows->setItem(source, column, rows->takeItem(target, column));
            rows->setItem(target, column, item);
        }
        rows->selectRow(target);
    };
    QObject::connect(up, &QPushButton::clicked, &dialog, [&, move] { move(-1); });
    QObject::connect(down, &QPushButton::clicked, &dialog, [&, move] { move(1); });

    const auto decimal = [&](double value, double minimum, double maximum) {
        auto *box = new QDoubleSpinBox(&dialog);
        box->setDecimals(10);
        box->setRange(minimum, maximum);
        box->setValue(value);
        return box;
    };
    auto *scale = decimal(terrain.scale, 0.000001, 1000000);
    layout->addRow("Blob scale", scale);
    auto *repeat = new QCheckBox("Repeat layers vertically", &dialog);
    repeat->setChecked(terrain.repeat);
    layout->addRow(repeat);
    auto *x = decimal(terrain.xSlope, -1000000, 1000000);
    auto *z = decimal(terrain.zSlope, -1000000, 1000000);
    layout->addRow("X slope", x);
    layout->addRow("Z slope", z);
    auto *vary = new QCheckBox("Vary layer height", &dialog);
    vary->setChecked(terrain.variation.has_value());
    layout->addRow(vary);
    const auto settings = terrain.variation.value_or(CustomTerrain::Variation{});
    auto *range = new QSpinBox(&dialog);
    range->setRange(0, 1000000);
    range->setValue(settings.range);
    layout->addRow("Variation range", range);
    auto *roughness = new QSpinBox(&dialog);
    roughness->setRange(0, 9);
    roughness->setValue(settings.roughness);
    layout->addRow("Variation roughness", roughness);
    auto *variationScale = decimal(settings.scale, 0.000001, 1000000);
    layout->addRow("Variation scale", variationScale);
    const auto sync = [&] {
        const bool layers = mode->currentIndex() == int(CustomTerrain::Mode::Layered);
        const bool blobs = mode->currentIndex() == int(CustomTerrain::Mode::Blobs);
        const bool single = mode->currentIndex() == int(CustomTerrain::Mode::Simple);
        rows->setColumnHidden(2, single);
        rows->setColumnHidden(3, !blobs);
        rows->horizontalHeaderItem(2)->setText(layers ? "Thickness" : "Weight");
        layout->setRowVisible(scale, blobs);
        layout->setRowVisible(repeat, layers);
        layout->setRowVisible(x, layers && repeat->isChecked());
        layout->setRowVisible(z, layers && repeat->isChecked());
        layout->setRowVisible(vary, layers);
        layout->setRowVisible(range, layers && vary->isChecked());
        layout->setRowVisible(roughness, layers && vary->isChecked());
        layout->setRowVisible(variationScale, layers && vary->isChecked());
    };
    QObject::connect(mode, &QComboBox::currentIndexChanged, &dialog, sync);
    QObject::connect(repeat, &QCheckBox::toggled, &dialog, sync);
    QObject::connect(vary, &QCheckBox::toggled, &dialog, sync);
    sync();

    auto *error = new QLabel(&dialog);
    error->setWordWrap(true);
    layout->addRow(error);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Save)->setObjectName("Primary");
    layout->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        CustomTerrain edited = terrain;
        edited.name = name->text().trimmed();
        if (edited.name.isEmpty()) { error->setText("Enter a name for this material."); return; }
        edited.mode = CustomTerrain::Mode(mode->currentIndex());
        const bool simple = edited.mode == CustomTerrain::Mode::Simple, layers = edited.mode == CustomTerrain::Mode::Layered;
        const bool blobs = edited.mode == CustomTerrain::Mode::Blobs;
        if ((simple && rows->rowCount() != 1) || (!simple && rows->rowCount() < 2)) {
            error->setText(simple ? "Single-block terrain requires one block." : "This pattern requires at least two blocks.");
            return;
        }
        const int chosenBiome = biome->currentIndex() - 1;
        edited.biome = chosenBiome >= 0 && chosenBiome < int(Biome::Count) ? std::optional(Biome(chosenBiome)) : std::nullopt;
        edited.javaBiomeId = chosenBiome == int(Biome::Count) ? terrain.javaBiomeId : std::nullopt;
        edited.color.reset();
        auto hex = color->text().trimmed();
        if (!hex.isEmpty()) {
            if (hex.startsWith('#')) { hex.remove(0, 1); }
            bool valid = false;
            const auto rgb = hex.toUInt(&valid, 16);
            if (!valid || (hex.size() != 6 && hex.size() != 8)) { error->setText("Use a six- or eight-digit hexadecimal colour."); return; }
            edited.color = rgb;
        }
        edited.scale = blobs ? float(scale->value()) : edited.mode == terrain.mode ? terrain.scale : 1;
        edited.repeat = layers && repeat->isChecked();
        edited.xSlope = edited.repeat ? x->value() : 0;
        edited.zSlope = edited.repeat ? z->value() : 0;
        edited.variation = layers && vary->isChecked() ?
            std::optional(CustomTerrain::Variation{range->value(), roughness->value(), float(variationScale->value()), settings.seed}) : std::nullopt;
        edited.rows.clear();
        for (int i = 0; i < rows->rowCount(); ++i) {
            const auto id = rows->item(i, 0)->text().trimmed();
            const auto states = rows->item(i, 1)->text().trimmed();
            const int original = rows->item(i, 0)->data(Qt::UserRole).toInt();
            const auto *old = original >= 0 ? &terrain.rows.at(original).material : nullptr;
            auto material = old && old->id == id && propertyText(*old) == states ? std::optional(*old) : materialFromText(id, states);
            bool weightValid = true, scaleValid = true;
            const auto weight = rows->item(i, 2)->text().toInt(&weightValid);
            const auto rowScale = rows->item(i, 3)->text().toFloat(&scaleValid);
            if (!material || (!simple && (!weightValid || weight < 1)) ||
                (blobs && (!scaleValid || !std::isfinite(rowScale) || rowScale <= 0))) {
                error->setText(QStringLiteral("Check the block, states, and numeric settings on row %1.").arg(i + 1));
                rows->selectRow(i);
                return;
            }
            edited.rows.append({std::move(*material), simple ? (weightValid && weight >= 0 ? weight : 1) : weight,
                                scaleValid && std::isfinite(rowScale) && rowScale > 0 ? rowScale : 1.0f});
        }
        if (!validCustomTerrain(edited)) { error->setText("The mix settings exceed the supported range."); return; }
        terrain = std::move(edited);
        dialog.accept();
    });
    name->selectAll();
    return dialog.exec() == QDialog::Accepted ? std::optional(std::move(terrain)) : std::nullopt;
}

std::optional<GroundCoverSettings> editGroundCover(QWidget *parent, GroundCoverSettings settings) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Ground Cover");
    dialog.setObjectName("GroundCoverDialog");
    dialog.setMinimumWidth(420);
    auto *layout = new QFormLayout(&dialog);
    layout->setContentsMargins(23, 23, 23, 23);
    auto *name = new QLineEdit(settings.name, &dialog);
    name->setObjectName("GroundCoverName");
    name->setMaxLength(4096);
    layout->addRow("Name", name);
    auto *material = new QPushButton(settings.material.name, &dialog);
    layout->addRow("Material", material);
    auto *thickness = new QSpinBox(&dialog);
    thickness->setRange(-4096, 4096);
    thickness->setValue(settings.thickness);
    thickness->setSuffix(" blocks");
    thickness->setToolTip("Use a negative thickness to replace blocks below the surface.");
    layout->addRow("Thickness", thickness);
    auto *edge = new QComboBox(&dialog);
    edge->addItems({"Sheer", "Linear", "Smooth", "Rounded"});
    edge->setCurrentIndex(int(settings.edge));
    layout->addRow("Edge", edge);
    auto *width = new QSpinBox(&dialog);
    width->setRange(1, 4096);
    width->setValue(settings.edgeWidth);
    width->setSuffix(" blocks");
    layout->addRow("Edge width", width);
    auto *anchor = new QComboBox(&dialog);
    anchor->addItems({"Y = 0", "Terrain", "Top of layer"});
    anchor->setCurrentIndex(int(settings.anchor));
    layout->addRow("Material anchor", anchor);
    auto *smooth = new QCheckBox("Use fractional blocks on the surface", &dialog);
    smooth->setChecked(settings.smooth);
    layout->addRow(smooth);

    const auto noise = settings.variation.value_or(CustomTerrain::Variation{3, 0, 1, 0});
    auto *range = new QSpinBox(&dialog);
    range->setRange(0, 4096);
    range->setSpecialValueText("Off");
    range->setValue(settings.variation ? noise.range : 0);
    layout->addRow("Thickness variation", range);
    auto *roughness = new QSpinBox(&dialog);
    roughness->setRange(0, 9);
    roughness->setValue(noise.roughness);
    layout->addRow("Variation roughness", roughness);
    auto *scale = new QDoubleSpinBox(&dialog);
    scale->setDecimals(6);
    scale->setRange(0.000001, 100000);
    scale->setValue(noise.scale);
    const double initialScale = scale->value();
    layout->addRow("Variation scale", scale);

    auto *color = new QLineEdit(QColor::fromRgb(settings.color).name(), &dialog);
    color->setMaxLength(7);
    layout->addRow("Map colour", color);
    auto *opacity = new QDoubleSpinBox(&dialog);
    opacity->setRange(0, 100);
    opacity->setValue(settings.opacity * 100);
    const double initialOpacity = opacity->value();
    opacity->setSuffix("%");
    layout->addRow("Map opacity", opacity);
    auto *exportLayer = new QCheckBox("Include in Minecraft exports", &dialog);
    exportLayer->setChecked(settings.exportLayer);
    layout->addRow(exportLayer);

    auto *error = new QLabel(&dialog);
    error->setWordWrap(true);
    layout->addRow(error);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    const auto refresh = [&] {
        width->setEnabled(edge->currentIndex() != int(GroundCoverSettings::Edge::Sheer));
        anchor->setEnabled(settings.material.mode == CustomTerrain::Mode::Layered);
        roughness->setEnabled(range->value() > 0);
        scale->setEnabled(range->value() > 0);
    };
    QObject::connect(edge, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(range, &QSpinBox::valueChanged, &dialog, refresh);
    QObject::connect(material, &QPushButton::clicked, &dialog, [&] {
        const auto edited = editCustomTerrain(&dialog, settings.material);
        if (!edited || *edited == settings.material) { return; }
        settings.material = *edited;
        settings.material.identity = {};
        material->setText(settings.material.name);
        refresh();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto title = name->text().trimmed();
        const QColor parsed(color->text());
        if (title.isEmpty() || !parsed.isValid() || thickness->value() == 0) {
            error->setText("Enter a name, a hexadecimal colour, and a nonzero thickness.");
            return;
        }
        if (settings.name != title || settings.thickness != thickness->value()) { settings.description = {}; }
        settings.name = title;
        settings.thickness = thickness->value();
        settings.edge = GroundCoverSettings::Edge(edge->currentIndex());
        settings.edgeWidth = width->value();
        settings.anchor = GroundCoverSettings::Anchor(anchor->currentIndex());
        settings.smooth = smooth->isChecked();
        if (settings.variation && range->value() == noise.range && roughness->value() == noise.roughness && scale->value() == initialScale) {
            settings.variation = noise;
        } else if (range->value() > 0) {
            settings.variation = CustomTerrain::Variation{range->value(), roughness->value(), float(scale->value()), noise.seed};
        } else {
            settings.variation.reset();
        }
        if (parsed.rgb() != settings.color) {
            settings.pattern.clear();
            settings.icon.clear();
            settings.color = parsed.rgb();
        }
        if (opacity->value() != initialOpacity) { settings.opacity = float(opacity->value() / 100); }
        settings.exportLayer = exportLayer->isChecked();
        dialog.accept();
    });
    refresh();
    name->selectAll();
    return dialog.exec() == QDialog::Accepted ? std::optional(std::move(settings)) : std::nullopt;
}

std::optional<UndergroundPockets> editUndergroundPockets(QWidget *parent, UndergroundPockets settings, const World &world) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Underground Pockets");
    dialog.setObjectName("UndergroundPocketsDialog");
    dialog.setMinimumWidth(420);
    auto *layout = new QFormLayout(&dialog);
    layout->setContentsMargins(23, 23, 23, 23);
    auto *name = new QLineEdit(settings.name, &dialog);
    name->setObjectName("UndergroundPocketsName");
    name->setMaxLength(4096);
    layout->addRow("Name", name);
    auto *source = new QComboBox(&dialog);
    source->addItem("Material mix", -1);
    for (int i = 0; i < int(Terrain::Count); ++i) {
        if (i < int(Terrain::CustomFirst) || world.customTerrain.contains(Terrain(i))) {
            source->addItem(world.terrainName(Terrain(i)), i);
        }
    }
    if (!settings.material && settings.terrain) {
        if (source->findData(int(*settings.terrain)) < 0) { source->addItem(world.terrainName(*settings.terrain), int(*settings.terrain)); }
        source->setCurrentIndex(source->findData(int(*settings.terrain)));
    }
    layout->addRow("Fill", source);
    auto mix = settings.material.value_or(CustomTerrain{.name = "Iron ore", .rows = {{legacyTerrainMaterial(15, 0), 3}}});
    auto *material = new QPushButton(mix.name, &dialog);
    layout->addRow("Material mix", material);

    const auto number = [&](const QString &label, int low, int high, int value, const QString &suffix = {}) {
        auto *field = new QSpinBox(&dialog);
        field->setRange(low, high);
        field->setValue(value);
        field->setSuffix(suffix);
        layout->addRow(label, field);
        return field;
    };
    auto *minimum = number("Minimum Y", std::min(MinY, settings.minimum), std::max(MaxY, settings.minimum), settings.minimum);
    auto *maximum = number("Maximum Y", std::min(MinY, settings.maximum), std::max(MaxY, settings.maximum), settings.maximum);
    auto *frequency = number("Frequency", 1, 1000, settings.frequency, "‰");
    auto *scale = number("Pocket scale", 0, std::max(10000, settings.scale), settings.scale, "%");
    auto *color = new QLineEdit(QColor::fromRgb(settings.color).name(), &dialog);
    color->setMaxLength(7);
    layout->addRow("Map colour", color);
    auto *exportLayer = new QCheckBox("Include in Minecraft exports", &dialog);
    exportLayer->setChecked(settings.exportLayer);
    layout->addRow(exportLayer);
    auto *error = new QLabel(&dialog);
    error->setWordWrap(true);
    layout->addRow(error);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);

    const auto refresh = [&] { material->setEnabled(source->currentData().toInt() < 0); };
    QObject::connect(source, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(material, &QPushButton::clicked, &dialog, [&] {
        const auto edited = editCustomTerrain(&dialog, mix);
        if (!edited || *edited == mix) { return; }
        mix = *edited;
        mix.identity = {};
        material->setText(mix.name);
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto title = name->text().trimmed();
        const QColor parsed(color->text());
        if (title.isEmpty() || !parsed.isValid() || minimum->value() > maximum->value()) {
            error->setText("Enter a name, a hexadecimal colour, and a valid elevation range.");
            return;
        }
        if (settings.name != title) { settings.description = {}; }
        settings.name = title;
        if (source->currentData().toInt() < 0) {
            settings.material = mix;
            settings.terrain.reset();
        } else {
            settings.terrain = Terrain(source->currentData().toInt());
            settings.material.reset();
        }
        settings.minimum = minimum->value();
        settings.maximum = maximum->value();
        settings.frequency = frequency->value();
        settings.scale = scale->value();
        if (settings.color != parsed.rgb()) {
            settings.pattern.clear();
            settings.icon.clear();
            settings.color = parsed.rgb();
        }
        settings.exportLayer = exportLayer->isChecked();
        dialog.accept();
    });
    refresh();
    name->selectAll();
    return dialog.exec() == QDialog::Accepted ? std::optional(std::move(settings)) : std::nullopt;
}

} // namespace wp
