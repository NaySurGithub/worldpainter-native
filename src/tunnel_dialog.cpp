#include "tunnel_dialog.h"

#include "java_project.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

#include <limits>

namespace wp {

namespace {

constexpr int Unset = std::numeric_limits<int>::min();
constexpr int UnsetMax = std::numeric_limits<int>::max();

const char *modeName(TunnelLayer::Mode mode) {
    switch (mode) {
        case TunnelLayer::Mode::FixedHeight: return "Fixed height";
        case TunnelLayer::Mode::ConstantDepth: return "Constant depth below the surface";
        case TunnelLayer::Mode::InvertedDepth: return "Inverted depth (mirrors the surface)";
        case TunnelLayer::Mode::CustomDimension: return "Floor dimension";
        case TunnelLayer::Mode::FixedHeightAboveFloor: return "Fixed height above the floor";
    }
    return "";
}

QSpinBox *spin(QWidget *parent, int minimum, int maximum, int value, const QString &name) {
    auto *box = new QSpinBox(parent);
    box->setRange(minimum, maximum);
    box->setValue(std::clamp(value, minimum, maximum));
    box->setObjectName(name);
    return box;
}

// An optional bound: a check box enabling a spin box.
struct Bound {
    QCheckBox *enabled;
    QSpinBox *value;
    int get(int unset) const { return enabled->isChecked() ? value->value() : unset; }
};

Bound bound(QWidget *parent, QFormLayout *layout, const QString &label, int value, int unset, const QString &name) {
    auto *row = new QWidget(parent);
    auto *box = new QHBoxLayout(row);
    box->setContentsMargins(0, 0, 0, 0);
    Bound result{new QCheckBox(row), spin(row, MinY - 512, MaxY + 512, value == unset ? 0 : value, name)};
    result.enabled->setChecked(value != unset);
    result.value->setEnabled(value != unset);
    QObject::connect(result.enabled, &QCheckBox::toggled, result.value, &QWidget::setEnabled);
    box->addWidget(result.enabled);
    box->addWidget(result.value, 1);
    layout->addRow(label, row);
    return result;
}

// A material choice: none, the layer's current material, or one of the world's custom terrains.
struct MaterialChoice {
    QComboBox *box;
    std::optional<CustomTerrain> current;
    const World *world;
    std::optional<CustomTerrain> get() const {
        const auto data = box->currentData();
        if (!data.isValid()) { return std::nullopt; }
        if (data.toInt() < 0) { return current; }
        return world->customTerrain.value(Terrain(data.toInt()));
    }
};

MaterialChoice materialChoice(QWidget *parent, const World &world, const std::optional<CustomTerrain> &current, const QString &name) {
    MaterialChoice choice{new QComboBox(parent), current, &world};
    choice.box->setObjectName(name);
    choice.box->addItem("None (keep the original blocks)", QVariant());
    if (current) { choice.box->addItem(QStringLiteral("%1 (current)").arg(current->name), -1); }
    for (auto it = world.customTerrain.cbegin(); it != world.customTerrain.cend(); ++it) {
        choice.box->addItem(it->name, int(it.key()));
    }
    choice.box->setCurrentIndex(current ? 1 : 0);
    return choice;
}

struct NoiseChoice {
    QCheckBox *enabled;
    QSpinBox *range, *roughness;
    QDoubleSpinBox *scale;
    qint64 seed;
    std::optional<TunnelLayer::Noise> get() const {
        if (!enabled->isChecked()) { return std::nullopt; }
        return TunnelLayer::Noise{range->value(), roughness->value(), float(scale->value()), seed};
    }
};

NoiseChoice noiseChoice(QWidget *parent, QFormLayout *layout, const QString &label, const std::optional<TunnelLayer::Noise> &noise,
                        const QString &name) {
    auto *row = new QWidget(parent);
    auto *box = new QHBoxLayout(row);
    box->setContentsMargins(0, 0, 0, 0);
    NoiseChoice choice{new QCheckBox("Vary", row), spin(row, 0, 255, noise ? noise->range : 4, name + "Range"),
                       spin(row, 0, 9, noise ? noise->roughness : 1, name + "Roughness"), new QDoubleSpinBox(row),
                       noise ? noise->seed : 0};
    choice.enabled->setObjectName(name);
    choice.scale->setRange(0.01, 100);
    choice.scale->setDecimals(2);
    choice.scale->setValue(noise ? noise->scale : 1);
    choice.enabled->setChecked(noise.has_value());
    box->addWidget(choice.enabled);
    box->addWidget(new QLabel("range", row));
    box->addWidget(choice.range);
    box->addWidget(new QLabel("roughness", row));
    box->addWidget(choice.roughness);
    box->addWidget(new QLabel("scale", row));
    box->addWidget(choice.scale);
    const auto toggle = [choice](bool on) { choice.range->setEnabled(on); choice.roughness->setEnabled(on); choice.scale->setEnabled(on); };
    toggle(noise.has_value());
    QObject::connect(choice.enabled, &QCheckBox::toggled, row, toggle);
    layout->addRow(label, row);
    return choice;
}

} // namespace

std::optional<TunnelLayer> editTunnelLayer(QWidget *parent, TunnelLayer layer, const World &world) {
    if (layer.floating || layer.floorMode == TunnelLayer::Mode::CustomDimension) {
        // Floating dimensions and floor dimensions keep their Java definition; only the appearance can change here.
    }
    QDialog dialog(parent);
    dialog.setObjectName("TunnelLayerSettings");
    dialog.setWindowTitle("Custom Cave/Tunnel layer");
    dialog.resize(560, 720);
    auto *outer = new QVBoxLayout(&dialog);
    auto *scroll = new QScrollArea(&dialog);
    scroll->setWidgetResizable(true);
    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    scroll->setWidget(content);
    outer->addWidget(scroll);

    auto *general = new QGroupBox("Layer", content);
    auto *generalForm = new QFormLayout(general);
    auto *name = new QLineEdit(layer.name, general);
    name->setObjectName("TunnelLayerName");
    generalForm->addRow("Name", name);
    QColor color = QColor::fromRgb(layer.color);
    auto *colorButton = new QPushButton(general);
    const auto showColor = [&] {
        QPixmap swatch(16, 16);
        swatch.fill(color);
        colorButton->setIcon(swatch);
        colorButton->setText(color.name());
    };
    showColor();
    QObject::connect(colorButton, &QPushButton::clicked, &dialog, [&] {
        const auto chosen = QColorDialog::getColor(color, &dialog, "Layer colour");
        if (chosen.isValid()) { color = chosen; showColor(); }
    });
    generalForm->addRow("Colour", colorButton);
    layout->addWidget(general);

    const bool shapeEditable = !layer.floating && layer.floorMode != TunnelLayer::Mode::CustomDimension;
    const auto modes = [&](QWidget *parent, TunnelLayer::Mode current, bool roof, const QString &objectName) {
        auto *box = new QComboBox(parent);
        box->setObjectName(objectName);
        for (auto mode : {TunnelLayer::Mode::FixedHeight, TunnelLayer::Mode::ConstantDepth, TunnelLayer::Mode::InvertedDepth,
                          TunnelLayer::Mode::FixedHeightAboveFloor}) {
            if (!roof && mode == TunnelLayer::Mode::FixedHeightAboveFloor) { continue; }
            box->addItem(modeName(mode), int(mode));
        }
        box->setCurrentIndex(std::max(0, box->findData(int(current))));
        return box;
    };
    auto *floorGroup = new QGroupBox("Floor", content);
    auto *floorForm = new QFormLayout(floorGroup);
    auto *floorMode = modes(floorGroup, layer.floorMode, false, "TunnelFloorMode");
    floorForm->addRow("Shape", floorMode);
    auto *floorLevel = spin(floorGroup, MinY - 512, MaxY + 512, layer.floorLevel, "TunnelFloorLevel");
    floorForm->addRow("Level or depth", floorLevel);
    const auto floorMin = bound(floorGroup, floorForm, "Lowest floor", layer.floorMin, Unset, "TunnelFloorMin");
    const auto floorMax = bound(floorGroup, floorForm, "Highest floor", layer.floorMax, UnsetMax, "TunnelFloorMax");
    const auto floorNoise = noiseChoice(floorGroup, floorForm, "Variation", layer.floorNoise, "TunnelFloorNoise");
    auto *floorWall = spin(floorGroup, 0, 64, layer.floorWallDepth, "TunnelFloorWallDepth");
    floorForm->addRow("Edge width", floorWall);
    floorGroup->setEnabled(shapeEditable);
    layout->addWidget(floorGroup);

    auto *roofGroup = new QGroupBox("Roof", content);
    auto *roofForm = new QFormLayout(roofGroup);
    auto *roofMode = modes(roofGroup, layer.roofMode, true, "TunnelRoofMode");
    roofForm->addRow("Shape", roofMode);
    auto *roofLevel = spin(roofGroup, MinY - 512, MaxY + 512, layer.roofLevel, "TunnelRoofLevel");
    roofForm->addRow("Level, depth or height", roofLevel);
    const auto roofMin = bound(roofGroup, roofForm, "Lowest roof", layer.roofMin, Unset, "TunnelRoofMin");
    const auto roofMax = bound(roofGroup, roofForm, "Highest roof", layer.roofMax, UnsetMax, "TunnelRoofMax");
    const auto roofNoise = noiseChoice(roofGroup, roofForm, "Variation", layer.roofNoise, "TunnelRoofNoise");
    auto *roofWall = spin(roofGroup, 0, 64, layer.roofWallDepth, "TunnelRoofWallDepth");
    roofForm->addRow("Edge width", roofWall);
    roofGroup->setEnabled(shapeEditable);
    layout->addWidget(roofGroup);

    auto *materials = new QGroupBox("Materials", content);
    auto *materialForm = new QFormLayout(materials);
    const auto floorMaterial = materialChoice(materials, world, layer.floorMaterial, "TunnelFloorMaterial");
    materialForm->addRow("Floor", floorMaterial.box);
    const auto wallMaterial = materialChoice(materials, world, layer.wallMaterial, "TunnelWallMaterial");
    materialForm->addRow("Walls", wallMaterial.box);
    const auto roofMaterial = materialChoice(materials, world, layer.roofMaterial, "TunnelRoofMaterial");
    materialForm->addRow("Roof", roofMaterial.box);
    layout->addWidget(materials);

    auto *contents = new QGroupBox("Inside", content);
    auto *contentsForm = new QFormLayout(contents);
    auto *fill = new QComboBox(contents);
    fill->setObjectName("TunnelFill");
    fill->addItem("Cave air", int(TunnelLayer::Fill::CaveAir));
    fill->addItem("Air", int(TunnelLayer::Fill::Air));
    fill->addItem("Light blocks", int(TunnelLayer::Fill::Light));
    fill->addItem("Custom terrain", int(TunnelLayer::Fill::MixedMaterial));
    fill->setCurrentIndex(fill->findData(int(layer.fill)));
    contentsForm->addRow("Fill with", fill);
    const auto fillMaterial = materialChoice(contents, world, layer.fillMaterial, "TunnelFillMaterial");
    contentsForm->addRow("Fill terrain", fillMaterial.box);
    const auto flood = bound(contents, contentsForm, "Flood up to", layer.floodLevel, Unset, "TunnelFloodLevel");
    auto *lava = new QCheckBox("Flood with lava", contents);
    lava->setObjectName("TunnelFloodWithLava");
    lava->setChecked(layer.floodWithLava);
    contentsForm->addRow(QString(), lava);
    auto *removeWater = new QCheckBox("Remove water and lava above the cave", contents);
    removeWater->setObjectName("TunnelRemoveWater");
    removeWater->setChecked(layer.removeWater);
    contentsForm->addRow(QString(), removeWater);
    auto *biome = new QComboBox(contents);
    biome->setObjectName("TunnelBiome");
    biome->addItem("Keep the surface biome", -1);
    for (int i = 0; i < int(Biome::Count); ++i) { biome->addItem(QString::fromLatin1(wp::name(Biome(i))), int(JavaBiomeIds[i])); }
    if (layer.tunnelBiome && biome->findData(*layer.tunnelBiome) < 0) { biome->addItem(QStringLiteral("Biome %1").arg(*layer.tunnelBiome), *layer.tunnelBiome); }
    biome->setCurrentIndex(std::max(0, biome->findData(layer.tunnelBiome.value_or(-1))));
    contentsForm->addRow("Cave biome", biome);
    layout->addWidget(contents);
    if (!layer.floorLayers.isEmpty() || !layer.roofLayers.isEmpty()) {
        layout->addWidget(new QLabel(QStringLiteral("This layer also applies %1 floor and %2 roof layers from its Java definition.")
                                     .arg(layer.floorLayers.size()).arg(layer.roofLayers.size()), content));
    }
    layout->addStretch();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    outer->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) { return std::nullopt; }

    layer.name = name->text().trimmed();
    layer.color = color.rgba();
    if (shapeEditable) {
        layer.floorMode = TunnelLayer::Mode(floorMode->currentData().toInt());
        layer.floorLevel = floorLevel->value();
        layer.floorMin = floorMin.get(Unset);
        layer.floorMax = floorMax.get(UnsetMax);
        layer.floorNoise = floorNoise.get();
        layer.floorWallDepth = floorWall->value();
        layer.roofMode = TunnelLayer::Mode(roofMode->currentData().toInt());
        layer.roofLevel = roofLevel->value();
        layer.roofMin = roofMin.get(Unset);
        layer.roofMax = roofMax.get(UnsetMax);
        layer.roofNoise = roofNoise.get();
        layer.roofWallDepth = roofWall->value();
    }
    layer.floorMaterial = floorMaterial.get();
    layer.wallMaterial = wallMaterial.get();
    layer.roofMaterial = roofMaterial.get();
    layer.fill = TunnelLayer::Fill(fill->currentData().toInt());
    layer.fillMaterial = fillMaterial.get();
    layer.floodLevel = flood.get(Unset);
    layer.floodWithLava = lava->isChecked();
    layer.removeWater = removeWater->isChecked();
    const int chosenBiome = biome->currentData().toInt();
    layer.tunnelBiome = chosenBiome < 0 ? std::nullopt : std::optional(chosenBiome);
    return layer;
}

} // namespace wp
