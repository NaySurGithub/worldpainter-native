#include "builtin_terrain.h"
#include <QRandomGenerator>
#include <QDateTime>
#include "terrain.h"
#include "combined_layers.h"
#include "custom_objects.h"
#include "custom_terrain.h"
#include "java_project.h"
#include "legacy_world.h"
#include "nbt.h"
#include "perlin_noise.h"
#include "upstream_terrain.h"

#include <QBitArray>
#include <QDataStream>
#include <QFile>
#include <QImageReader>
#include <QImageWriter>
#include <QSaveFile>
#include <QVarLengthArray>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <deque>
#include <optional>
#include <limits>
#include <numbers>
#include <utility>
#include <stdexcept>

namespace wp {
namespace {

template <typename Enum, std::size_t Size>
const char *label(Enum value, const char *const (&labels)[Size]) {
    return labels[static_cast<std::size_t>(value)];
}

void require(bool condition, QString message) {
    if (!condition) {
        throw std::runtime_error(message.toStdString());
    }
}

void validateBounds(QRect bounds) {
    const auto validCoordinate = [](int coordinate) { return coordinate >= -30000000 && coordinate < 30000000; };
    require(validCoordinate(bounds.left()) && validCoordinate(bounds.right()) && validCoordinate(bounds.top()) &&
            validCoordinate(bounds.bottom()) && bounds.width() >= MinExtent && bounds.height() >= MinExtent &&
            bounds.width() <= MaxExtent && bounds.height() <= MaxExtent,
            "World bounds must be 16 to 4096 blocks per side and inside Minecraft's world border.");
}

float noise(double x, double z, quint64 seed) {
    const int ix = std::floor(x);
    const int iz = std::floor(z);
    auto fade = [](float t) { return t * t * (3 - 2 * t); };
    auto value = [seed](int px, int pz) { return locationHash(px, pz, seed) / 2147483648.0f - 1; };
    const float fx = fade(x - ix);
    const float fz = fade(z - iz);
    return std::lerp(std::lerp(value(ix, iz), value(ix + 1, iz), fx),
                     std::lerp(value(ix, iz + 1), value(ix + 1, iz + 1), fx), fz);
}

Terrain themedTerrain(float height, int sea, double slope = 0) {
    if (height >= sea + 123) { return Terrain::Snow; }
    if (height >= sea + 64 || slope > 3.5) { return Terrain::Stone; }
    if (height <= sea + 2 && height >= sea - 6) { return Terrain::Sand; }
    if (height < sea - 6) { return Terrain::Gravel; }
    return Terrain::Grass;
}

float quantizedHeight(float height, int lowest = MinY, int highest = MaxY) {
    return int((std::clamp(height, float(lowest), float(highest)) - MinY) * 256) / 256.0f + MinY;
}

int blockHeight(const Cell &cell) { return int(std::floor(double(cell.height) + 0.5)); }

bool matches(const World &world, const Cell &cell, QPoint point, const BrushTarget &target) {
    if (const auto *material = std::get_if<Terrain>(&target)) { return cell.terrain == *material; }
    if (const auto *biome = std::get_if<Biome>(&target)) { return cell.biome == *biome; }
    if (const auto *layer = std::get_if<Layer>(&target)) { return hasLayer(cell, *layer); }
    if (const auto *layer = std::get_if<CustomLayerTarget>(&target)) {
        if (layer->type == CustomLayerTarget::Type::GroundCover || layer->type == CustomLayerTarget::Type::Plants ||
            layer->type == CustomLayerTarget::Type::Tunnel) {
            return world.hasBitLayer(layer->id, point);
        }
        if (layer->type == CustomLayerTarget::Type::Combined) {
            const auto combined = world.combinedLayers.constFind(layer->id);
            return combined != world.combinedLayers.cend() && combined->intensityAt(point) > 0;
        }
        return world.nibbleIntensity(layer->id, point) > 0;
    }
    return false;
}

float radialStrength(BrushShape shape, int dx, int dz, int radius) {
    dx = std::abs(dx);
    dz = std::abs(dz);
    if (std::max(dx, dz) > radius) { return 0; }
    const float distance = float(std::sqrt(double(dx * dx + dz * dz)));
    float fraction = distance / radius;
    if (isSquareBrush(shape)) {
        if (dx != 0 && dz != 0) {
            const int diagonal = std::min(dx, dz) * radius / std::max(dx, dz);
            fraction /= float(std::sqrt(double(radius * radius + diagonal * diagonal))) / radius;
        }
    } else if (distance > radius) { return 0; }
    switch (shape) {
        case BrushShape::Hard:
        case BrushShape::Square: return 1;
        case BrushShape::LinearCircle:
        case BrushShape::LinearSquare: return 1 - fraction;
        case BrushShape::Soft:
        case BrushShape::SineSquare: return float(std::cos(fraction * std::numbers::pi)) / 2 + 0.5f;
        case BrushShape::PlateauCircle:
        case BrushShape::PlateauSquare:
            return fraction <= 0.5f ? 1 : float(std::cos((fraction - 0.5f) * float(2 * std::numbers::pi))) / 2 + 0.5f;
        case BrushShape::SpikeCircle:
        case BrushShape::SpikeSquare: return (1 - fraction) * (1 - fraction);
        case BrushShape::DomeCircle:
        case BrushShape::DomeSquare: return float(std::sqrt(double(1 - fraction * fraction)));
        case BrushShape::Count: return 0;
    }
    Q_UNREACHABLE();
}

} // namespace

int brushReach(const Brush &brush) {
    const int degrees = ((brush.rotation % 360) + 360) % 360;
    if (degrees % 90 == 0) { return brush.radius; }
    const double angle = degrees * std::numbers::pi / 180;
    return int(std::ceil((brush.radius + 0.5) * (std::abs(std::cos(angle)) + std::abs(std::sin(angle)))));
}

float brushStrength(const Brush &brush, int dx, int dz) {
    const int degrees = ((brush.rotation % 360) + 360) % 360;
    const int radius = brush.radius;
    switch (degrees) {
        case 0: return radialStrength(brush.shape, dx, dz, radius);
        case 90: return radialStrength(brush.shape, dz, -dx, radius);
        case 180: return radialStrength(brush.shape, -dx, -dz, radius);
        case 270: return radialStrength(brush.shape, -dz, dx, radius);
        default: break;
    }
    // Map the column back into the unrotated brush and resample it bicubically (Catmull-Rom, like TYPE_BICUBIC).
    const double angle = degrees * std::numbers::pi / 180;
    const double sx = dx * std::cos(angle) + dz * std::sin(angle);
    const double sz = -dx * std::sin(angle) + dz * std::cos(angle);
    const int ix = int(std::floor(sx)), iz = int(std::floor(sz));
    const double fx = sx - ix, fz = sz - iz;
    const auto weight = [](double t) {
        t = std::abs(t);
        return t <= 1 ? (1.5 * t - 2.5) * t * t + 1 : t < 2 ? ((-0.5 * t + 2.5) * t - 4) * t + 2 : 0.0;
    };
    double value = 0;
    for (int j = -1; j <= 2; ++j) {
        for (int i = -1; i <= 2; ++i) {
            const float sample = std::floor(radialStrength(brush.shape, ix + i, iz + j, radius) * 255) / 255;
            value += sample * weight(i - fx) * weight(j - fz);
        }
    }
    return float(std::clamp(std::round(value * 255) / 255, 0.0, 1.0));
}

namespace {

class HeightSamples {
public:
    HeightSamples(const World &world, QRect area) : area_(area), width_(area.width() + 1),
        sums_(width_ * (area.height() + 1)), counts_(sums_.size()) {
        for (int z = 1; z <= area_.height(); ++z) {
            for (int x = 1; x <= area_.width(); ++x) {
                const auto &cell = world.at(area_.topLeft() + QPoint(x - 1, z - 1));
                const int offset = z * width_ + x;
                const auto raw = cell.present ? qint64(cell.height * 256) : 0;
                sums_[offset] = raw + sums_[offset - 1] + sums_[offset - width_] - sums_[offset - width_ - 1];
                counts_[offset] = int(cell.present) + counts_[offset - 1] + counts_[offset - width_] -
                    counts_[offset - width_ - 1];
            }
        }
    }

    float average(QPoint center, float fallback) const {
        const auto bounds = QRect(center - QPoint(5, 5), QSize(11, 11)).intersected(area_).translated(-area_.topLeft());
        const int from = bounds.top() * width_ + bounds.left();
        const int to = (bounds.bottom() + 1) * width_ + bounds.right() + 1;
        const int leftBottom = to - bounds.width();
        const int rightTop = from + bounds.width();
        const auto count = counts_[to] + counts_[from] - counts_[leftBottom] - counts_[rightTop];
        const auto sum = sums_[to] + sums_[from] - sums_[leftBottom] - sums_[rightTop];
        return count == 0 ? fallback : (float(sum) / 256.0f) / count;
    }
private:
    QRect area_;
    int width_;
    QVector<qint64> sums_;
    QVector<int> counts_;
};

constexpr char Magic[] = "WPNATIVE";
constexpr char WorkspaceMagic[] = "WPWORLDS";
constexpr auto FirstCellBytes = 10;
constexpr auto SecondCellBytes = 14;
constexpr auto ResourceCellBytes = 15;
constexpr auto CellBytes = 16;
constexpr auto AnnotatedCellBytes = 17;
constexpr auto ForestCellBytes = 19;
constexpr auto StreamVersion = QDataStream::Qt_6_5;
constexpr int WorldTileSize = 128;

// Native project versions before 26 knew fewer terrains and biomes and used the next value as "none".
quint8 terrainLimit(int version) { return version >= 26 ? quint8(Terrain::Count) : version >= 18 ? quint8(Terrain::CustomEnd) : quint8(Terrain::CustomFirst); }
quint8 noTerrainMarker(int version) { return version >= 26 ? 255 : terrainLimit(version); }
quint8 biomeLimit(int version) { return version >= 32 ? quint8(BiomeSlots) : version >= 31 ? quint8(Biome::Count) : version >= 26 ? quint8(Biome::LegacyCount) : quint8(Biome::MushroomFields); }
quint8 noBiomeMarker(int version) { return version >= 26 ? 255 : biomeLimit(version); }

// The intensity of a built-in nibble layer in a column.
struct IntensityField {
    quint8 Cell::*member = nullptr;
    int forest = -1;
    explicit operator bool() const { return member || forest >= 0; }
    quint8 &operator()(Cell &cell) const { return member ? cell.*member : cell.forest[forest]; }
    quint8 operator()(const Cell &cell) const { return member ? cell.*member : cell.forest[forest]; }
};

IntensityField intensityField(Layer layer) {
    switch (layer) {
        case Layer::Resources: return {&Cell::resourceLevel};
        case Layer::Caverns: return {&Cell::cavernLevel};
        case Layer::Chasms: return {&Cell::chasmLevel};
        case Layer::Caves: return {&Cell::caveLevel};
        default: return {nullptr, treeLayerIndex(layer)};
    }
}

} // namespace

bool usesTimedBrush(Tool tool) {
    return tool == Tool::Raise || tool == Tool::Lower || tool == Tool::Smooth || tool == Tool::Flatten ||
        tool == Tool::Drain || tool == Tool::Erode || tool == Tool::Ridge || tool == Tool::Pyramid ||
        tool == Tool::RotatedPyramid || tool == Tool::Select || tool == Tool::River;
}

bool isSquareBrush(BrushShape shape) {
    return shape == BrushShape::Square || shape == BrushShape::LinearSquare || shape == BrushShape::SineSquare ||
           shape == BrushShape::PlateauSquare || shape == BrushShape::SpikeSquare || shape == BrushShape::DomeSquare;
}

const char *name(BrushShape shape) {
    static constexpr const char *labels[]{"Sine circle", "Constant circle", "Constant square", "Linear circle", "Linear square",
        "Sine square", "Plateau circle", "Plateau square", "Spike circle", "Spike square", "Dome circle", "Dome square"};
    return label(shape, labels);
}

const char *name(Tool tool) {
    static constexpr const char *labels[]{"Raise", "Lower", "Smooth", "Flatten", "Mountain", "Erode", "Material",
        "Biome", "Layer", "Flood", "Drain", "Sample", "Set spawn", "Pan", "Pyramid", "Rotated pyramid", "Selection", "River"};
    return label(tool, labels);
}
const char *name(Terrain terrain) {
    if (!isCustomTerrain(terrain)) { return builtinTerrainSpec(terrain).label; }
    static const auto custom = [] {
        std::array<QByteArray, CustomTerrainCount> result;
        for (int i = 0; i < CustomTerrainCount; ++i) { result[i] = "Custom " + QByteArray::number(i + 1); }
        return result;
    }();
    return custom[int(terrain) - int(Terrain::CustomFirst)].constData();
}
const BiomeInfo &biomeInfo(Biome biome) {
    if (!isCustomBiome(biome)) { return BiomeTable[int(biome) < int(Biome::Count) ? int(biome) : 0]; }
    static const auto custom = [] {
        static std::array<QByteArray, CustomBiomeIds.size()> labels;
        std::array<BiomeInfo, CustomBiomeIds.size()> result{};
        for (std::size_t i = 0; i < CustomBiomeIds.size(); ++i) {
            labels[i] = QByteArray("Biome ") + QByteArray::number(CustomBiomeIds[i]);
            result[i] = {CustomBiomeIds[i], nullptr, labels[i].constData(), customBiomeColour(CustomBiomeIds[i])};
        }
        return result;
    }();
    return custom[int(biome) - int(Biome::Count)];
}
QString World::customBiomeName(Biome biome) const {
    const int id = javaBiomeId(biome);
    for (const auto &entry : customBiomes) { if (entry.id == id) { return entry.name; } }
    return {};
}
const char *name(Biome biome) { return biomeInfo(biome).label; }
const char *name(Layer layer) {
    switch (layer) {
        case Layer::Trees: return "Trees";
        case Layer::Snow: return "Snow cover";
        case Layer::Frost: return "Frost";
        case Layer::Sand: return "Sand cover";
        case Layer::Void: return "Void";
        case Layer::Lava: return "Lava";
        case Layer::Resources: return "Resources";
        case Layer::Caverns: return "Caverns";
        case Layer::Chasms: return "Chasms";
        case Layer::Caves: return "Caves";
        case Layer::ReadOnly: return "Read-only";
        case Layer::Populate: return "Populate";
        case Layer::Annotations: return "Annotations";
        case Layer::Deciduous: return "Deciduous";
        case Layer::Pine: return "Pine";
        case Layer::Swamp: return "Swamp";
        case Layer::Jungle: return "Jungle";
    }
    Q_UNREACHABLE();
}
QColor color(Terrain terrain) { return QColor::fromRgb(builtinTerrainColor(terrain)); }
QColor color(Biome biome) { return QColor::fromRgb(biomeInfo(biome).colour); }
QColor color(Layer layer) {
    switch (layer) {
        case Layer::Trees: return QColor(45, 99, 66);
        case Layer::Snow: return QColor(234, 242, 240);
        case Layer::Frost: return QColor(155, 214, 235);
        case Layer::Sand: return QColor(218, 196, 128);
        case Layer::Void: return QColor(21, 28, 35);
        case Layer::Lava: return QColor(240, 104, 55);
        case Layer::Resources: return QColor(203, 140, 80);
        case Layer::Caverns: return QColor(191, 131, 213);
        case Layer::Chasms: return QColor(143, 126, 218);
        case Layer::Caves: return QColor(116, 144, 209);
        case Layer::ReadOnly: return QColor(217, 171, 100);
        case Layer::Populate: return QColor(0, 160, 0);
        case Layer::Annotations: return annotationColor(14);
        case Layer::Deciduous: return QColor(45, 99, 66);
        case Layer::Pine: return QColor(28, 74, 58);
        case Layer::Swamp: return QColor(84, 96, 48);
        case Layer::Jungle: return QColor(52, 132, 40);
    }
    Q_UNREACHABLE();
}
QColor annotationColor(int value) {
    static const auto wool = [] {
        std::array<QColor, 16> colors;
        for (int i = 0; i < 16; ++i) { colors[i] = QColor::fromRgb(terrainMaterialInfo(legacyTerrainMaterial(35, i)).color); }
        return colors;
    }();
    return value > 0 && value <= 15 ? wool[annotationWoolData(value)] : QColor(Qt::transparent);
}
const char *annotationColorName(int value) {
    static constexpr const char *names[]{"None", "White", "Orange", "Magenta", "Light blue", "Yellow", "Lime", "Pink",
        "Light grey", "Cyan", "Purple", "Blue", "Brown", "Green", "Red", "Black"};
    return names[std::clamp(value, 0, 15)];
}
TreeLayerSettings defaultTreeLayerSettings(Layer layer) {
    // TreeLayer's defaults; the mushroom chances are PerlinNoise.getLevelForPromillage(10) and (200).
    TreeLayerSettings settings{.mushroomChance = std::bit_cast<float>(0x3e95e728u)};
    if (layer == Layer::Jungle) {
        settings.treeChance = 640;
        settings.layerStrengthCap = 9;
    } else if (layer == Layer::Swamp) {
        settings.maxWaterDepth = 1;
        settings.treeChance = 7680;
        settings.mushroomIncidence = 10;
        settings.mushroomChance = std::bit_cast<float>(0x3df894e0u);
    }
    return settings;
}

bool hasLayer(const Cell &cell, Layer layer) {
    if (layer == Layer::ReadOnly) { return cell.readOnly; }
    if (layer == Layer::Populate) { return cell.populate; }
    if (layer == Layer::Annotations) { return cell.annotation != 0; }
    if (const auto intensity = intensityField(layer)) { return intensity(cell) != 0; }
    return cell.layers & static_cast<quint8>(layer);
}

quint32 locationHash(int x, int z, quint64 seed) {
    quint64 bits = seed ^ (quint64(quint32(x)) << 32 | quint32(z));
    bits = (bits ^ (bits >> 30)) * 0xbf58476d1ce4e5b9ULL;
    bits = (bits ^ (bits >> 27)) * 0x94d049bb133111ebULL;
    return quint32((bits ^ (bits >> 31)) >> 32);
}

qint32 Cell::rawHeight() const {
    return rawHeightOverride == NoRawOverride ? qint32((height - MinY) * 256) : rawHeightOverride;
}

void Cell::setRawHeight(qint32 raw, int lowest, int highest) {
    // WorldPainter erosion can write raw values past the tile's build height at an absent neighbor.
    // Keep that serialized value while bounding the elevation used by the renderer and export.
    const qint32 minRaw = (lowest - MinY) * 256, maxRaw = (highest - MinY) * 256;
    rawHeightOverride = raw < minRaw || raw > maxRaw ? raw : NoRawOverride;
    height = std::clamp(raw, minRaw, maxRaw) / 256.0f + MinY;
}

int lowestY(const World &world) { return world.maxHeight ? world.heightMapBase : MinY; }
int highestY(const World &world) { return world.maxHeight ? world.maxHeight - 1 : MaxY; }

qsizetype World::index(QPoint point) const {
    return qsizetype(point.y() - bounds.top()) * bounds.width() + point.x() - bounds.left();
}
const Cell &World::at(QPoint point) const { return cells[index(point)]; }
Cell &World::at(QPoint point) { return cells[index(point)]; }
bool World::contains(QPoint point) const { return bounds.contains(point) && at(point).present; }

QString World::terrainName(Terrain terrain) const {
    const auto custom = customTerrain.constFind(terrain);
    return custom != customTerrain.cend() && !custom->name.isEmpty() ? custom->name : QString::fromLatin1(wp::name(terrain));
}

QColor World::terrainColor(Terrain terrain) const {
    const auto custom = customTerrain.constFind(terrain);
    if (custom == customTerrain.cend()) { return color(terrain); }
    if (custom->color) { return QColor::fromRgb(*custom->color); }
    return custom->rows.isEmpty() ? color(terrain) : QColor::fromRgb(terrainMaterialInfo(custom->rows.front().material).color);
}

bool World::hasGroundCover(const GroundCoverLayer &layer, QPoint point) const {
    return !layer.painted.isEmpty() && bounds.contains(point) && layer.painted.testBit(index(point));
}

bool validTunnelLayer(const TunnelLayer &layer) {
    const auto noise = [](const std::optional<TunnelLayer::Noise> &value) {
        return !value || (value->range >= 0 && value->range <= 4096 && value->roughness >= 0 && value->roughness <= 9 &&
                          std::isfinite(value->scale) && value->scale > 0);
    };
    const auto material = [](const std::optional<CustomTerrain> &value) { return !value || validCustomTerrain(*value); };
    return !layer.name.trimmed().isEmpty() && layer.name.size() <= 4096 && std::isfinite(layer.opacity) &&
           layer.floorWallDepth >= 0 && layer.floorWallDepth <= 64 && layer.roofWallDepth >= 0 && layer.roofWallDepth <= 64 &&
           layer.fillLightLevel >= 0 && layer.fillLightLevel <= 15 && noise(layer.floorNoise) && noise(layer.roofNoise) &&
           noise(layer.wallNoise) && material(layer.floorMaterial) && material(layer.wallMaterial) && material(layer.roofMaterial) &&
           material(layer.fillMaterial) && (layer.fill != TunnelLayer::Fill::MixedMaterial || layer.fillMaterial);
}

bool validPlantLayer(const PlantLayer &layer) {
    if (layer.name.trimmed().isEmpty() || layer.name.size() > 4096 || !std::isfinite(layer.opacity) || layer.opacity < 0 ||
        layer.opacity > 1 || layer.plants.size() > 1024) { return false; }
    qint64 total = 0;
    for (const auto &plant : layer.plants) {
        if (!plant) { continue; }
        if (plant->occurrence < 0 || plant->occurrence > 32767 || plant->growthFrom < 1 || plant->growthTo < plant->growthFrom) { return false; }
        total += plant->occurrence;
    }
    return total <= std::numeric_limits<int>::max();
}

QBitArray *World::bitLayerPaint(const QString &id) {
    if (auto cover = groundCover.find(id); cover != groundCover.end()) { return &cover->painted; }
    if (auto plants = plantLayers.find(id); plants != plantLayers.end()) { return &plants->painted; }
    if (auto tunnel = tunnelLayers.find(id); tunnel != tunnelLayers.end()) { return &tunnel->painted; }
    return nullptr;
}

const QBitArray *World::bitLayerPaint(const QString &id) const {
    // constFind: a non-const lookup would detach the shared maps and invalidate callers' iterators.
    if (const auto cover = groundCover.constFind(id); cover != groundCover.cend()) { return &cover->painted; }
    if (const auto plants = plantLayers.constFind(id); plants != plantLayers.cend()) { return &plants->painted; }
    if (const auto tunnel = tunnelLayers.constFind(id); tunnel != tunnelLayers.cend()) { return &tunnel->painted; }
    return nullptr;
}

bool World::hasBitLayer(const QString &id, QPoint point) const {
    const auto *paint = bitLayerPaint(id);
    return paint && !paint->isEmpty() && bounds.contains(point) && paint->testBit(index(point));
}

bool World::hasCustomLayer(const QString &id) const {
    return groundCover.contains(id) || undergroundPockets.contains(id) || combinedLayers.contains(id) || plantLayers.contains(id) ||
           objectLayers.contains(id) || tunnelLayers.contains(id);
}

quint8 World::pocketIntensity(const UndergroundPockets &pockets, QPoint point) const {
    if (pockets.painted.isEmpty() || !bounds.contains(point)) { return 0; }
    const auto offset = index(point);
    return (quint8(pockets.painted[offset / 2]) >> (offset % 2 * 4)) & 15;
}

void World::setPocketIntensity(UndergroundPockets &pockets, QPoint point, quint8 value) const {
    if (!bounds.contains(point) || (pockets.painted.isEmpty() && value == 0)) { return; }
    if (pockets.painted.isEmpty()) { pockets.painted = QByteArray((cells.size() + 1) / 2, 0); }
    const auto offset = index(point);
    const int shift = offset % 2 * 4;
    auto &byte = pockets.painted.data()[offset / 2];
    byte = char((quint8(byte) & ~(15 << shift)) | ((value & 15) << shift));
}

quint8 World::objectIntensity(const CustomObjectLayer &layer, QPoint point) const {
    if (layer.painted.isEmpty() || !bounds.contains(point)) { return 0; }
    const auto offset = index(point);
    return (quint8(layer.painted[offset / 2]) >> (offset % 2 * 4)) & 15;
}

void World::setObjectIntensity(CustomObjectLayer &layer, QPoint point, quint8 value) const {
    if (!bounds.contains(point) || (layer.painted.isEmpty() && value == 0)) { return; }
    if (layer.painted.isEmpty()) { layer.painted = QByteArray((cells.size() + 1) / 2, 0); }
    const auto offset = index(point);
    const int shift = offset % 2 * 4;
    auto &byte = layer.painted.data()[offset / 2];
    byte = char((quint8(byte) & ~(15 << shift)) | ((value & 15) << shift));
}

QByteArray *World::nibbleLayerPaint(const QString &id) {
    if (auto pockets = undergroundPockets.find(id); pockets != undergroundPockets.end()) { return &pockets->painted; }
    if (auto objects = objectLayers.find(id); objects != objectLayers.end()) { return &objects->painted; }
    return nullptr;
}

const QByteArray *World::nibbleLayerPaint(const QString &id) const {
    if (const auto pockets = undergroundPockets.constFind(id); pockets != undergroundPockets.cend()) { return &pockets->painted; }
    if (const auto objects = objectLayers.constFind(id); objects != objectLayers.cend()) { return &objects->painted; }
    return nullptr;
}

quint8 World::nibbleIntensity(const QString &id, QPoint point) const {
    const auto *paint = nibbleLayerPaint(id);
    if (!paint || paint->isEmpty() || !bounds.contains(point)) { return 0; }
    const auto offset = index(point);
    return (quint8((*paint)[offset / 2]) >> (offset % 2 * 4)) & 15;
}

void World::setNibbleIntensity(const QString &id, QPoint point, quint8 value) {
    auto *paint = nibbleLayerPaint(id);
    if (!paint || !bounds.contains(point) || (paint->isEmpty() && value == 0)) { return; }
    if (paint->isEmpty()) { *paint = QByteArray((cells.size() + 1) / 2, 0); }
    const auto offset = index(point);
    const int shift = offset % 2 * 4;
    auto &byte = paint->data()[offset / 2];
    byte = char((quint8(byte) & ~(15 << shift)) | ((value & 15) << shift));
}

bool groundCoverOrder(const GroundCoverSettings &a, const GroundCoverSettings &b) {
    if (a.exportIndex || b.exportIndex) {
        return a.exportIndex && (!b.exportIndex || *a.exportIndex < *b.exportIndex);
    }
    if (a.priority != b.priority) { return a.priority < b.priority; }
    if (std::abs(a.thickness) != std::abs(b.thickness)) { return std::abs(a.thickness) > std::abs(b.thickness); }
    if (a.palette.isNull() != b.palette.isNull()) { return !a.palette.isNull(); }
    if (a.palette != b.palette) { return a.palette < b.palette; }
    return a.name < b.name;
}

QString groundCoverDescription(const GroundCoverSettings &settings) {
    return settings.description.isNull()
        ? QStringLiteral("a %1 block layer of %2 on top of the terrain").arg(settings.thickness).arg(settings.name)
        : settings.description;
}

QString undergroundPocketsDescription(const UndergroundPockets &settings) {
    return settings.description.isNull() ? "underground pockets of " + settings.name : settings.description;
}

World generate(QString name, QRect bounds, qint64 seed, int seaLevel, Landscape landscape) {
    validateBounds(bounds);
    require(seaLevel >= MinY && seaLevel <= MaxY, "Water level is outside the build height limits.");
    World world{std::move(name), seed, seaLevel, bounds, bounds.center(), {}};
    world.cells.resize(qsizetype(bounds.width()) * bounds.height());
    world.surfaceSettings = defaultSurfaceSettings(seed);
    const double scale = std::min(bounds.width(), bounds.height()) / 512.0;
    const double centerX = bounds.center().x();
    const double centerZ = bounds.center().y();
    for (int z = bounds.top(); z <= bounds.bottom(); ++z) {
        for (int x = bounds.left(); x <= bounds.right(); ++x) {
            auto &cell = world.at({x, z});
            const double dx = (x - centerX) / scale;
            const double dz = (z - centerZ) / scale;
            const double sx = dx + noise(dx / 97.0, dz / 97.0, seed + quint64(9)) * 70;
            const double sz = dz + noise(dx / 101.0, dz / 101.0, seed + quint64(11)) * 70;
            const float broad = noise(sx / 112.0, sz / 112.0, seed);
            const float middle = noise(sx / 54.0, sz / 54.0, seed + quint64(3));
            const float detail = noise(dx / 21.0, dz / 21.0, seed + quint64(7));
            const float texture = noise(dx / 7.0, dz / 7.0, seed + quint64(13));
            const double radius = std::hypot(sx, sz * 1.15);
            float offset = 4;
            switch (landscape) {
                case Landscape::Archipelago:
                    offset = 57 - radius * 0.41 + 49 * broad + 23 * middle + detail * 9 + texture * 3;
                    break;
                case Landscape::Mountains:
                    offset = 35 + 132 * std::pow(1 - std::abs(broad), 3) + middle * 35 + detail * 13 + texture * 4;
                    break;
                case Landscape::Hills: offset = 23 + broad * 25 + middle * 12 + detail * 5 + texture * 2; break;
                case Landscape::Flat: break;
            }
            cell.height = quantizedHeight(seaLevel + offset);
            cell.water = seaLevel;
            cell.terrain = themedTerrain(cell.height, seaLevel);
            if (cell.height < seaLevel) {
                cell.biome = Biome::Ocean;
            } else if (cell.terrain == Terrain::Snow) {
                cell.biome = Biome::SnowyPlains;
            } else if (cell.terrain == Terrain::Grass && middle + detail * 0.4f > 0.10f &&
                       landscape != Landscape::Flat) {
                cell.biome = Biome::Forest;
                cell.forest[0] = LegacyTreesLevel;
            }
        }
    }
    int nearestLand = std::numeric_limits<int>::max();
    for (int z = bounds.top(); z <= bounds.bottom(); ++z) {
        for (int x = bounds.left(); x <= bounds.right(); ++x) {
            const auto &cell = world.at({x, z});
            const int distance = std::abs(x - bounds.center().x()) + std::abs(z - bounds.center().y());
            if (distance < nearestLand && cell.height > cell.water) {
                nearestLand = distance;
                world.spawn = {x, z};
            }
        }
    }
    return world;
}

QString dimensionName(DimensionKey key) {
    QString name;
    switch (key.id) {
        case Overworld.id: name = "Overworld"; break;
        case Nether.id: name = "Nether"; break;
        case End.id: name = "End"; break;
        default: name = QStringLiteral("Dimension %1").arg(key.id); break;
    }
    switch (key.role) {
        case DimensionKey::Role::Detail: break;
        case DimensionKey::Role::Master: name += " · Master"; break;
        case DimensionKey::Role::CaveFloor: name += QStringLiteral(" · Cave floor %1").arg(key.layer); break;
        case DimensionKey::Role::FloatingFloor: name += QStringLiteral(" · Floating floor %1").arg(key.layer); break;
    }
    if (key.inverted) { name += " · Ceiling"; }
    return name;
}

class StrokeCommand : public QUndoCommand {
public:
    StrokeCommand(Document &document, QRect bounds, std::unordered_map<qsizetype, Cell> original, QString label,
                  QMap<QString, QBitArray> groundCover, QMap<QString, QByteArray> undergroundPockets,
                  QMap<QString, QHash<QPoint, QByteArray>> combinedLayers)
        : QUndoCommand(label), document_(document), bounds_(bounds), alternate_(std::move(original)),
          groundCover_(std::move(groundCover)), undergroundPockets_(std::move(undergroundPockets)),
          combinedLayers_(std::move(combinedLayers)), dimension_(document.active_) {}
    void undo() override { swap(); }
    void redo() override {
        if (std::exchange(first_, false)) { return; }
        swap();
    }
private:
    void swap() {
        auto &world = document_.worldFor(dimension_);
        if (!alternate_.empty()) {
            auto *cells = world.cells.data();
            for (auto &[index, cell] : alternate_) { std::swap(cell, cells[index]); }
        }
        for (auto it = groundCover_.begin(); it != groundCover_.end(); ++it) {
            if (auto *paint = world.bitLayerPaint(it.key())) { it.value().swap(*paint); }
        }
        for (auto it = undergroundPockets_.begin(); it != undergroundPockets_.end(); ++it) {
            if (auto *paint = world.nibbleLayerPaint(it.key())) { it.value().swap(*paint); }
        }
        for (auto it = combinedLayers_.begin(); it != combinedLayers_.end(); ++it) {
            it.value().swap(world.combinedLayers[it.key()].tiles);
        }
        if (document_.active_ == dimension_) { emit document_.changed(bounds_); }
    }
    Document &document_;
    QRect bounds_;
    std::unordered_map<qsizetype, Cell> alternate_;
    QMap<QString, QBitArray> groundCover_;
    QMap<QString, QByteArray> undergroundPockets_;
    QMap<QString, QHash<QPoint, QByteArray>> combinedLayers_;
    DimensionKey dimension_;
    bool first_ = true;
};

class SpawnCommand : public QUndoCommand {
public:
    SpawnCommand(Document &document, QPoint point)
        : QUndoCommand("Move spawn"), document_(document), alternate_(point) {}
    void undo() override { swap(); }
    void redo() override { swap(); }
private:
    void swap() {
        std::swap(document_.worldFor(Overworld).spawn, alternate_);
        if (document_.active_ == Overworld) { emit document_.spawnChanged(); }
    }
    Document &document_;
    QPoint alternate_;
};

class ResizeCommand : public QUndoCommand {
public:
    ResizeCommand(Document &document, World world, QString label = "Resize world", std::optional<DimensionKey> key = {})
        : QUndoCommand(label), document_(document), alternate_(std::move(world)), dimension_(key.value_or(document.active_)) {}
    void undo() override { swap(); }
    void redo() override { swap(); }
private:
    void swap() {
        std::swap(document_.worldFor(dimension_), alternate_);
        if (document_.active_ == dimension_) { emit document_.reset(); }
    }
    Document &document_;
    World alternate_;
    DimensionKey dimension_;
};

class AddDimensionCommand : public QUndoCommand {
public:
    AddDimensionCommand(Document &document, DimensionKey key, World world)
        : QUndoCommand("Add dimension"), document_(document), key_(key), world_(std::move(world)) {}
    void undo() override {
        if (document_.active_ == key_) { document_.setActiveDimension(Overworld); }
        world_ = document_.inactive_.take(key_);
        emit document_.dimensionsChanged();
    }
    void redo() override {
        document_.inactive_.insert(key_, std::move(world_));
        emit document_.dimensionsChanged();
        document_.setActiveDimension(key_);
    }
private:
    Document &document_;
    DimensionKey key_;
    World world_;
};

class OverlayCommand : public QUndoCommand {
public:
    OverlayCommand(Document &document, QVector<MapOverlay> overlays, bool visible)
        : QUndoCommand("Edit reference images"), document_(document), dimension_(document.active_),
          alternate_(std::move(overlays)), visible_(visible) {}
    void undo() override { swap(); }
    void redo() override { swap(); }

private:
    void swap() {
        auto &world = document_.worldFor(dimension_);
        std::swap(world.overlays, alternate_);
        std::swap(world.showOverlays, visible_);
        if (document_.active_ == dimension_) { emit document_.overlaysChanged(); }
    }

    Document &document_;
    DimensionKey dimension_;
    QVector<MapOverlay> alternate_;
    bool visible_;
};

class DimensionEdgesCommand : public QUndoCommand {
public:
    DimensionEdgesCommand(Document &document, DimensionEdges edges)
        : QUndoCommand("Edit dimension border"), document_(document), dimension_(document.active_), alternate_(edges) {}
    void undo() override { std::swap(document_.worldFor(dimension_).edges, alternate_); }
    void redo() override { undo(); }

private:
    Document &document_;
    DimensionKey dimension_;
    DimensionEdges alternate_;
};

class SelectionCommand : public QUndoCommand {
public:
    SelectionCommand(Document &document, bool selected, QBitArray changed)
        : QUndoCommand(selected ? "Select all" : "Clear selection"), document_(document), dimension_(document.active_),
          changed_(std::move(changed)) {}
    void undo() override { toggle(); }
    void redo() override { toggle(); }

private:
    void toggle() {
        auto &world = document_.worldFor(dimension_);
        auto *cells = world.cells.data();
        for (qsizetype i = 0; i < changed_.size(); ++i) {
            if (changed_.testBit(i)) { cells[i].selected = !cells[i].selected; }
        }
        if (document_.active_ == dimension_) { emit document_.changed(world.bounds); }
    }

    Document &document_;
    DimensionKey dimension_;
    QBitArray changed_;
};

class SurfaceSettingsCommand : public QUndoCommand {
public:
    SurfaceSettingsCommand(Document &document, SurfaceSettings settings, QString text)
        : QUndoCommand(std::move(text)), document_(document), dimension_(document.active_), alternate_(std::move(settings)) {}
    void undo() override { std::swap(document_.worldFor(dimension_).surfaceSettings, alternate_); }
    void redo() override { undo(); }

private:
    Document &document_;
    DimensionKey dimension_;
    std::optional<SurfaceSettings> alternate_;
};

class CaveSettingsCommand : public QUndoCommand {
public:
    using Field = std::optional<CaveLayerSettings> World::*;
    CaveSettingsCommand(Document &document, Field field, CaveLayerSettings settings)
        : QUndoCommand("Edit cave patches"), document_(document), dimension_(document.active_), field_(field), alternate_(std::move(settings)) {}
    void undo() override { std::swap(document_.worldFor(dimension_).*field_, alternate_); }
    void redo() override { undo(); }

private:
    Document &document_;
    DimensionKey dimension_;
    Field field_;
    std::optional<CaveLayerSettings> alternate_;
};

class CustomTerrainCommand : public QUndoCommand {
public:
    CustomTerrainCommand(Document &document, QMap<Terrain, CustomTerrain> definitions, QString text)
        : QUndoCommand(std::move(text)), document_(document), alternate_(std::move(definitions)) {}
    void undo() override { swap(); }
    void redo() override { swap(); }

private:
    void swap() {
        std::swap(document_.world_.customTerrain, alternate_);
        for (auto &world : document_.inactive_) { world.customTerrain = document_.world_.customTerrain; }
        emit document_.customTerrainChanged();
        emit document_.changed(document_.world_.bounds);
    }

    Document &document_;
    QMap<Terrain, CustomTerrain> alternate_;
};

class AnnotationSettingsCommand : public QUndoCommand {
public:
    AnnotationSettingsCommand(Document &document, AnnotationSettings settings)
        : QUndoCommand("Edit annotation settings"), document_(document), dimension_(document.active_), alternate_(std::move(settings)) {}
    void undo() override { swap(); }
    void redo() override { swap(); }

private:
    void swap() { std::swap(document_.worldFor(dimension_).annotationSettings, alternate_); }
    Document &document_;
    DimensionKey dimension_;
    std::optional<AnnotationSettings> alternate_;
};

class StampsCommand : public QUndoCommand {
public:
    StampsCommand(Document &document, QVector<ObjectStamp> stamps, QRect area, QString text)
        : QUndoCommand(std::move(text)), document_(document), dimension_(document.active_), alternate_(std::move(stamps)), area_(area) {}
    void undo() override { swap(); }
    void redo() override { swap(); }
private:
    void swap() {
        document_.worldFor(dimension_).stamps.swap(alternate_);
        if (document_.active_ == dimension_) { emit document_.changed(area_); }
    }
    Document &document_;
    DimensionKey dimension_;
    QVector<ObjectStamp> alternate_;
    QRect area_;
};

template <typename Layer> class CustomLayerCommand : public QUndoCommand {
public:
    using Layers = QMap<QString, Layer>;
    CustomLayerCommand(Document &document, Layers World::* field, Layers layers, QString text)
        : QUndoCommand(std::move(text)), document_(document), field_(field), dimension_(document.active_), alternate_(std::move(layers)) {}
    void undo() override { swap(); }
    void redo() override { swap(); }

private:
    void swap() {
        (document_.worldFor(dimension_).*field_).swap(alternate_);
        if (document_.active_ == dimension_) {
            emit document_.customLayersChanged();
            emit document_.changed(document_.world_.bounds);
        }
    }

    Document &document_;
    Layers World::* field_;
    DimensionKey dimension_;
    Layers alternate_;
};

Document::Document(QObject *parent) : QObject(parent) { history_.setUndoLimit(80); }

void Document::replace(World world) {
    Project project;
    project.dimensions.insert(Overworld, std::move(world));
    replace(std::move(project));
}

void Document::replace(Project project) {
    require(project.dimensions.contains(Overworld), "A project must contain an Overworld detail dimension.");
    endStroke();
    history_.clear();
    world_ = project.dimensions.take(Overworld);
    active_ = Overworld;
    inactive_ = std::move(project.dimensions);
    legacySource_ = std::move(project.legacySource);
    options_ = project.options;
    erosionRandom_ = JavaRandom(world_.seed);
    emit dimensionsChanged();
    emit reset();
}

Project Document::project() const {
    Project project{inactive_, legacySource_, options_};
    project.dimensions.insert(active_, world_);
    return project;
}

QList<DimensionKey> Document::dimensions() const {
    auto keys = inactive_.keys();
    keys.push_back(active_);
    std::sort(keys.begin(), keys.end());
    return keys;
}

World &Document::worldFor(DimensionKey key) {
    return key == active_ ? world_ : inactive_.find(key).value();
}

void Document::setActiveDimension(DimensionKey key) {
    if (key == active_ || !inactive_.contains(key)) { return; }
    endStroke();
    auto next = inactive_.take(key);
    inactive_.insert(active_, std::move(world_));
    world_ = std::move(next);
    active_ = key;
    erosionRandom_ = JavaRandom(world_.seed);
    emit reset();
}

void Document::addDimension(DimensionKey key, World world) {
    endStroke();
    if (key != active_ && !inactive_.contains(key)) {
        if (world.customTerrain.isEmpty()) { world.customTerrain = worldFor(Overworld).customTerrain; }
        history_.push(new AddDimensionCommand(*this, key, std::move(world)));
    }
}

void Document::beginStroke(const Brush &brush, QPointF point, bool inverted, float pressure) {
    endStroke();
    const auto column = point.toPoint();
    if (!world_.contains(column)) { return; }
    if (brush.tool == Tool::Spawn) { setSpawn(column); return; }
    brush_ = brush;
    brush_.radius = std::clamp(brush.radius, brush.pencil ? 0 : 1, 256);
    brush_.strength = std::clamp(brush.strength, 1, 100);
    lastStamp_ = point;
    pressure_ = std::clamp(pressure, 0.0f, 1.0f);
    flattenHeight_ = world_.at(column).height;
    stroking_ = true;
    inverted_ = inverted;
    strokeBounds_ = {};
    if (brush_.tool == Tool::River) {
        const auto &source = std::as_const(world_).at(column);
        riverLevel_ = source.water;
        riverLava_ = hasLayer(source, Layer::Lava);
        const float strength = filterStrength(column, 1);
        riverDepth_ = strength > 0 ? (source.water - source.height) / strength : -1;
    }
    if (brush_.tool == Tool::Flood) {
        flood(column);
        endStroke();
    } else if (brush_.fillMode != FillMode::Brush &&
               (brush_.tool == Tool::Paint || brush_.tool == Tool::Biome || brush_.tool == Tool::Layer)) {
        fillArea(column);
        endStroke();
    } else if (brush_.pencil && discretePaint()) {
        pencilLast_ = column;
        paintPoint(column, 1);
    } else {
        applyStamp(point);
    }
}

void Document::moveStroke(QPointF point, float pressure) {
    if (!stroking_) { return; }
    pressure_ = std::clamp(pressure, 0.0f, 1.0f);
    if (brush_.pencil && discretePaint()) {
        // Pencil.tick: a neighbouring column is a point, anything further a straight line from the previous position.
        const auto column = point.toPoint();
        if (column == pencilLast_) { return; }
        if (std::abs(column.x() - pencilLast_.x()) <= 1 && std::abs(column.y() - pencilLast_.y()) <= 1) { paintPoint(column, 1); }
        else { paintLine(pencilLast_, column); }
        pencilLast_ = column;
        return;
    }
    if (usesTimedBrush(brush_.tool)) { lastStamp_ = point; return; }
    const QPointF delta = point - lastStamp_;
    const double length = std::hypot(delta.x(), delta.y());
    const double step = std::max(0.75, brush_.radius * 0.19);
    if (length < step) { return; }
    const QPointF increment = delta * (step / length);
    for (int i = 0, count = std::min(8192, int(length / step)); i < count; ++i) {
        lastStamp_ += increment;
        applyStamp(lastStamp_);
    }
}

void Document::tickStroke() {
    if (stroking_ && usesTimedBrush(brush_.tool)) { applyStamp(lastStamp_); }
}

void Document::endStroke() {
    if (!std::exchange(stroking_, false)) { return; }
    std::erase_if(original_, [this](const auto &entry) { return world_.cells[entry.first] == entry.second; });
    if (!original_.empty() || !originalGroundCover_.isEmpty() || !originalUndergroundPockets_.isEmpty() || !originalCombinedLayers_.isEmpty()) {
        history_.push(new StrokeCommand(*this, strokeBounds_, std::move(original_), name(brush_.tool),
                                       std::move(originalGroundCover_), std::move(originalUndergroundPockets_), std::move(originalCombinedLayers_)));
    }
    original_.clear();
    originalGroundCover_.clear();
    originalUndergroundPockets_.clear();
    originalCombinedLayers_.clear();
}

void Document::setSpawn(QPoint point) {
    if (active_ == Overworld && world_.contains(point) && point != world_.spawn) {
        history_.push(new SpawnCommand(*this, point));
    }
}

void Document::applyBrush(const Brush &brush, QPointF point, bool inverted, float pressure) {
    beginStroke(brush, point, inverted, pressure);
    endStroke();
}

void Document::resizeWorld(QRect bounds) {
    endStroke();
    if (bounds == world_.bounds) { return; }
    history_.push(new ResizeCommand(*this, resizedWorld(bounds)));
}

World Document::resizedWorld(QRect bounds, const QSet<QPoint> &newTiles) const {
    validateBounds(bounds);
    auto next = world_;
    next.bounds = bounds;
    next.cells.clear();
    next.spawn = bounds.center();
    const bool expands = !world_.bounds.contains(bounds);
    const bool sparse = !newTiles.isEmpty();
    const bool needsTerrain = expands || sparse;
    const auto retained = sparse ? QRect{} : world_.bounds;
    if (!needsTerrain || next.tileFactory || !legacySource_.isEmpty()) {
        next.cells.resize(qsizetype(bounds.width()) * bounds.height());
    }
    if (needsTerrain && next.tileFactory) {
        fillUpstreamTileFactory(next, retained);
    } else if (needsTerrain && (legacySource_.isEmpty() || !fillLegacyFactoryTerrain(legacySource_, active_, next, retained))) {
        next.cells.clear();
        auto generated = generate(world_.name, bounds, world_.seed, world_.seaLevel, Landscape::Hills);
        next.cells = std::move(generated.cells);
        next.spawn = generated.spawn;
    }
    const QRect overlap = bounds.intersected(world_.bounds);
    const auto restore = sparse ? bounds : overlap;
    for (int z = restore.top(); z <= restore.bottom(); ++z) {
        for (int x = restore.left(); x <= restore.right(); ++x) {
            const QPoint point(x, z);
            if (sparse && newTiles.contains({x >> 7, z >> 7})) { next.at(point).selected = false; }
            else { next.at(point) = overlap.contains(point) ? world_.at(point) : Cell{.present = false}; }
        }
    }
    // Columns the tile factory generated rather than ones restored from the current world.
    const auto generatedColumn = [&](QPoint point) {
        return needsTerrain && (sparse ? newTiles.contains({point.x() >> 7, point.y() >> 7}) : !overlap.contains(point));
    };
    for (auto it = next.groundCover.begin(); it != next.groundCover.end(); ++it) {
        // A factory theme can paint Ground Cover on new columns (WorldPainter's fancy theme paints Mountain Snow).
        const auto generated = it->painted;
        const auto original = world_.groundCover.constFind(it.key());
        it->painted.clear();
        const bool hasOriginal = original != world_.groundCover.cend() && !original->painted.isEmpty() && !overlap.isEmpty();
        if (!hasOriginal && generated.isEmpty()) { continue; }
        it->painted.resize(next.cells.size());
        if (!generated.isEmpty()) {
            for (int z = bounds.top(); z <= bounds.bottom(); ++z) {
                for (int x = bounds.left(); x <= bounds.right(); ++x) {
                    const auto index = next.index({x, z});
                    if (index < generated.size() && generated.testBit(index) && generatedColumn({x, z})) { it->painted.setBit(index); }
                }
            }
        }
        if (!hasOriginal) { continue; }
        for (int z = overlap.top(); z <= overlap.bottom(); ++z) {
            for (int x = overlap.left(); x <= overlap.right(); ++x) {
                if (generatedColumn({x, z})) { continue; }
                if (world_.hasGroundCover(original.value(), {x, z})) { it->painted.setBit(next.index({x, z})); }
            }
        }
    }
    for (auto it = next.tunnelLayers.begin(); it != next.tunnelLayers.end(); ++it) {
        it->painted.clear();
        if (overlap.isEmpty() || world_.tunnelLayers.constFind(it.key())->painted.isEmpty()) { continue; }
        it->painted.resize(next.cells.size());
        for (int z = overlap.top(); z <= overlap.bottom(); ++z) {
            for (int x = overlap.left(); x <= overlap.right(); ++x) {
                if (world_.hasBitLayer(it.key(), {x, z})) { it->painted.setBit(next.index({x, z})); }
            }
        }
    }
    for (auto it = next.plantLayers.begin(); it != next.plantLayers.end(); ++it) {
        it->painted.clear();
        if (overlap.isEmpty() || world_.plantLayers.constFind(it.key())->painted.isEmpty()) { continue; }
        it->painted.resize(next.cells.size());
        for (int z = overlap.top(); z <= overlap.bottom(); ++z) {
            for (int x = overlap.left(); x <= overlap.right(); ++x) {
                if (world_.hasBitLayer(it.key(), {x, z})) { it->painted.setBit(next.index({x, z})); }
            }
        }
    }
    for (auto it = next.undergroundPockets.begin(); it != next.undergroundPockets.end(); ++it) {
        const auto &original = *world_.undergroundPockets.constFind(it.key());
        it->painted.clear();
        if (original.painted.isEmpty()) { continue; }
        for (int z = overlap.top(); z <= overlap.bottom(); ++z) {
            for (int x = overlap.left(); x <= overlap.right(); ++x) {
                const QPoint point(x, z);
                next.setPocketIntensity(it.value(), point, world_.pocketIntensity(original, point));
            }
        }
    }
    for (auto it = next.objectLayers.begin(); it != next.objectLayers.end(); ++it) {
        const auto &original = *world_.objectLayers.constFind(it.key());
        it->painted.clear();
        if (original.painted.isEmpty()) { continue; }
        for (int z = overlap.top(); z <= overlap.bottom(); ++z) {
            for (int x = overlap.left(); x <= overlap.right(); ++x) {
                const QPoint point(x, z);
                next.setObjectIntensity(it.value(), point, world_.objectIntensity(original, point));
            }
        }
    }
    const auto outside = [&](QPoint origin) { return !bounds.intersects(QRect(origin, QSize(WorldTileSize, WorldTileSize))); };
    for (auto &layer : next.combinedLayers) {
        layer.tiles.removeIf([&](const std::pair<const QPoint &, QByteArray &> &entry) { return outside(entry.first); });
    }
    next.combinedTileOrder.removeIf(outside);
    if (next.contains(world_.spawn)) { next.spawn = world_.spawn; }
    return next;
}

void Document::setOverlays(QVector<MapOverlay> overlays, bool visible) {
    endStroke();
    if (world_.overlays != overlays || world_.showOverlays != visible) {
        history_.push(new OverlayCommand(*this, std::move(overlays), visible));
    }
}

void Document::setDimensionEdges(DimensionEdges edges) {
    endStroke();
    if (world_.edges != edges) { history_.push(new DimensionEdgesCommand(*this, edges)); }
}

void Document::setUndergroundBiome(std::optional<Biome> biome) {
    endStroke();
    auto settings = world_.surfaceSettings.value_or(defaultSurfaceSettings(world_.seed, DimensionKey{.id = active_.id}));
    if (settings.undergroundBiome == biome) { return; }
    settings.undergroundBiome = biome;
    history_.push(new SurfaceSettingsCommand(*this, std::move(settings), "Edit underground biome"));
}

CaveLayerSettings defaultCaveSettings(Layer layer) {
    return CaveLayerSettings{.surfaceBreaking = layer == Layer::Caves, .mushrooms = CaveLayerSettings::ElevationRange{},
                             .lichen = CaveLayerSettings::ElevationRange{}};
}

CaveLayerSettings::Patch defaultCavePatch(CavePatchKind kind) {
    CaveLayerSettings::Patch patch;
    if (kind == CavePatchKind::Lush) { patch.noise.seed = 0; }
    return patch;
}

void Document::setCavePatch(Layer layer, CavePatchKind kind, std::optional<CaveLayerSettings::Patch> patch) {
    endStroke();
    require(!patch || patch->valid(), "Invalid cave patch settings.");
    CaveSettingsCommand::Field field;
    switch (layer) {
        case Layer::Caverns: field = &World::cavernSettings; break;
        case Layer::Chasms: field = &World::chasmSettings; break;
        case Layer::Caves: field = &World::caveSettings; break;
        default: throw std::invalid_argument("Choose a cave carving layer.");
    }
    const auto &previous = world_.*field;
    auto settings = previous.value_or(defaultCaveSettings(layer));
    auto &current = kind == CavePatchKind::Dripstone ? settings.dripstone : settings.lush;
    if (patch == current) { return; }
    current = std::move(patch);
    history_.push(new CaveSettingsCommand(*this, field, std::move(settings)));
}

void Document::setTerrainLayers(std::optional<Terrain> subsurface, bool topFollowsTerrain, bool subsurfaceFollowsTerrain) {
    endStroke();
    require(!subsurface || (*subsurface < Terrain::Count &&
            (!isCustomTerrain(*subsurface) || world_.customTerrain.contains(*subsurface))), "Choose an available subsurface material.");
    auto settings = world_.surfaceSettings.value_or(defaultSurfaceSettings(world_.seed, DimensionKey{.id = active_.id}));
    settings.subsurface = subsurface;
    settings.topLayersFollowTerrain = topFollowsTerrain;
    settings.subsurfaceLayersFollowTerrain = subsurfaceFollowsTerrain;
    if (world_.surfaceSettings != settings) {
        history_.push(new SurfaceSettingsCommand(*this, std::move(settings), "Edit terrain layers"));
    }
}

bool Document::usesTerrain(Terrain terrain) const {
    const auto uses = [terrain, terrainName = javaTerrainName(terrain)](const World &world) {
        return (world.surfaceSettings && world.surfaceSettings->subsurface == terrain) ||
               (world.tileFactory && world.tileFactory->topTerrain == terrain) ||
               std::any_of(world.combinedLayers.cbegin(), world.combinedLayers.cend(), [&](const CombinedLayer &layer) { return layer.terrain == terrainName; }) ||
               std::any_of(world.undergroundPockets.cbegin(), world.undergroundPockets.cend(), [terrain](const UndergroundPockets &layer) { return layer.terrain == terrain; }) ||
               std::any_of(world.cells.cbegin(), world.cells.cend(), [terrain](const Cell &cell) { return cell.terrain == terrain; });
    };
    return uses(world_) || std::any_of(inactive_.cbegin(), inactive_.cend(), uses);
}

void Document::setCustomTerrain(Terrain slot, std::optional<CustomTerrain> definition) {
    endStroke();
    require(isCustomTerrain(slot), "Choose a custom terrain slot.");
    auto definitions = world_.customTerrain;
    const auto old = definitions.constFind(slot);
    if (definition) {
        require(validCustomTerrain(*definition), "The material mix has invalid settings.");
        if (definition->identity.isNull()) {
            definition->identity = old != definitions.cend() && !old->identity.isNull() ? old->identity : QUuid::createUuid();
        }
        const auto identity = definition->identity;
        for (auto &material : definitions) {
            if (material.identity == identity) { material = *definition; }
        }
        definitions.insert(slot, *definition);
    } else {
        require(!usesTerrain(slot), "This material is still used by terrain or dimension settings.");
        require(legacySource_.isEmpty() || !legacyTerrainDependency(legacySource_, slot, dimensions()),
                "This material is still used by a Java layer, tile factory, or unedited dimension.");
        definitions.remove(slot);
    }
    if (definitions != world_.customTerrain) {
        history_.push(new CustomTerrainCommand(*this, std::move(definitions),
            definition ? "Edit custom terrain" : "Remove custom terrain"));
    }
}

static bool usesCombinedComponent(const World &world, const QString &id) {
    return std::any_of(world.combinedLayers.cbegin(), world.combinedLayers.cend(), [&](const CombinedLayer &layer) {
        return std::any_of(layer.components.cbegin(), layer.components.cend(), [&](const auto &component) { return component.id == id; });
    });
}

void Document::setGroundCover(QString id, std::optional<GroundCoverSettings> settings) {
    endStroke();
    auto layers = world_.groundCover;
    require(!id.isEmpty() && id.size() <= 4096, "Choose a valid Ground Cover layer identity.");
    if (settings) {
        require(layers.contains(id) || layers.size() < 1024, "This dimension has reached the Ground Cover layer limit.");
        require(validGroundCover(*settings), "The Ground Cover layer has invalid settings.");
        auto &layer = layers[id];
        if (settings->material.identity.isNull()) {
            settings->material.identity = QUuid::createUuid();
        }
        layer.settings = std::move(*settings);
    } else {
        require(!usesCombinedComponent(world_, id), "This Ground Cover is used by a Combined Layer.");
        layers.remove(id);
    }
    if (layers != world_.groundCover) {
        history_.push(new CustomLayerCommand(*this, &World::groundCover, std::move(layers),
                                            settings ? "Edit Ground Cover" : "Remove Ground Cover"));
    }
}

void Document::setObjectLayer(QString id, std::optional<CustomObjectLayer> settings) {
    endStroke();
    auto layers = world_.objectLayers;
    require(!id.isEmpty() && id.size() <= 4096 && (layers.contains(id) || !world_.hasCustomLayer(id)), "Choose a valid Custom Objects layer identity.");
    if (settings) {
        require(layers.contains(id) || layers.size() < 1024, "This dimension has reached the Custom Objects layer limit.");
        settings->name = settings->name.trimmed();
        require(validCustomObjectLayer(*settings), "Enter a name and add at least one object.");
        const auto previous = layers.constFind(id);
        settings->painted = previous != layers.cend() ? previous->painted : QByteArray();
        // The Java form only stays valid while the definition is unchanged.
        if (previous != layers.cend()) {
            auto original = previous.value();
            auto edited = *settings;
            original.java.clear();
            edited.java.clear();
            settings->java = original == edited ? previous->java : QByteArray();
        }
        layers.insert(id, std::move(*settings));
    } else {
        require(!usesCombinedComponent(world_, id), "This Custom Objects layer is used by a Combined Layer.");
        layers.remove(id);
    }
    if (layers != world_.objectLayers) {
        history_.push(new CustomLayerCommand(*this, &World::objectLayers, std::move(layers),
                                            settings ? "Edit Custom Objects layer" : "Remove Custom Objects layer"));
    }
}

void Document::setTunnelLayer(QString id, std::optional<TunnelLayer> settings) {
    endStroke();
    auto layers = world_.tunnelLayers;
    require(!id.isEmpty() && id.size() <= 4096 && (layers.contains(id) || !world_.hasCustomLayer(id)), "Choose a valid Custom Cave/Tunnel layer identity.");
    if (settings) {
        require(layers.contains(id) || layers.size() < 1024, "This dimension has reached the Custom Cave/Tunnel layer limit.");
        settings->name = settings->name.trimmed();
        require(validTunnelLayer(*settings), "Enter a name and valid cave settings.");
        const auto previous = layers.constFind(id);
        settings->painted = previous != layers.cend() ? previous->painted : QBitArray();
        // The Java form only stays valid while the definition is unchanged.
        if (previous != layers.cend()) {
            auto original = previous.value();
            auto edited = *settings;
            original.java.clear();
            edited.java.clear();
            settings->java = original == edited ? previous->java : QByteArray();
        } else {
            settings->java.clear();
        }
        layers.insert(id, std::move(*settings));
    } else {
        require(!usesCombinedComponent(world_, id), "This Custom Cave/Tunnel layer is used by a Combined Layer.");
        layers.remove(id);
    }
    if (layers != world_.tunnelLayers) {
        history_.push(new CustomLayerCommand(*this, &World::tunnelLayers, std::move(layers),
                                            settings ? "Edit Custom Cave/Tunnel layer" : "Remove Custom Cave/Tunnel layer"));
    }
}

void Document::setPlantLayer(QString id, std::optional<PlantLayer> settings) {
    endStroke();
    auto layers = world_.plantLayers;
    require(!id.isEmpty() && id.size() <= 4096 && (layers.contains(id) || !world_.hasCustomLayer(id)), "Choose a valid Plants layer identity.");
    if (settings) {
        require(layers.contains(id) || layers.size() < 1024, "This dimension has reached the Plants layer limit.");
        settings->name = settings->name.trimmed();
        require(validPlantLayer(*settings), "Enter a name and valid plant settings.");
        if (settings->annotation) {
            settings->exportLayer = false;
            settings->plants.clear();
        }
        settings->painted = layers.value(id).painted;
        layers.insert(id, std::move(*settings));
    } else {
        require(!usesCombinedComponent(world_, id), "This Plants layer is used by a Combined Layer.");
        layers.remove(id);
    }
    if (layers != world_.plantLayers) {
        history_.push(new CustomLayerCommand(*this, &World::plantLayers, std::move(layers), settings ? "Edit Plants layer" : "Remove Plants layer"));
    }
}

void Document::setUndergroundPockets(QString id, std::optional<UndergroundPockets> settings) {
    endStroke();
    auto layers = world_.undergroundPockets;
    require(!id.isEmpty() && id.size() <= 4096, "Choose a valid Underground Pockets layer identity.");
    if (settings) {
        require(validUndergroundPockets(*settings), "The Underground Pockets layer has invalid settings.");
        require(layers.contains(id) || layers.size() < 1024, "This dimension has reached the Underground Pockets layer limit.");
        auto &layer = layers[id];
        if (settings->material && settings->material->identity.isNull()) { settings->material->identity = QUuid::createUuid(); }
        settings->painted = layer.painted;
        layer = std::move(*settings);
    } else {
        require(!usesCombinedComponent(world_, id), "These Underground Pockets are used by a Combined Layer.");
        layers.remove(id);
    }
    if (layers != world_.undergroundPockets) {
        history_.push(new CustomLayerCommand(*this, &World::undergroundPockets, std::move(layers),
                                            settings ? "Edit Underground Pockets" : "Remove Underground Pockets"));
    }
}

void Document::setCombinedLayer(QString id, std::optional<CombinedLayer> settings) {
    endStroke();
    require(!id.isEmpty() && id.size() <= 4096 && !world_.groundCover.contains(id) && !world_.undergroundPockets.contains(id),
            "Choose a unique Combined Layer identity.");
    auto layers = world_.combinedLayers;
    if (settings) {
        require(layers.contains(id) || layers.size() < 1024, "This dimension has reached the Combined Layer limit.");
        const auto previous = layers.constFind(id);
        settings->name = settings->name.trimmed();
        const int ingredients = settings->components.size() + int(!settings->terrain.isEmpty()) + int(settings->biome != -1);
        require(!settings->name.isEmpty() && settings->name.size() <= 4096 && ingredients >= 2 &&
                settings->opacity >= 0 && settings->opacity <= 1, "Enter a name and choose at least two terrain, biome, or layer components.");
        const auto available = combinedLayerComponents(world_);
        QSet<QString> componentIds;
        for (auto &component : settings->components) {
            require(!componentIds.contains(component.id) && component.id != id && std::isfinite(component.factor) && component.factor > 0,
                    "Choose distinct component layers with positive weights.");
            componentIds.insert(component.id);
            const auto supported = std::find_if(available.cbegin(), available.cend(), [&](const auto &candidate) {
                return candidate.second.id == component.id;
            });
            if (supported != available.cend()) { component.size = supported->second.size; }
            else {
                require(previous != layers.cend() &&
                        std::any_of(previous->components.cbegin(), previous->components.cend(), [&](const auto &existing) {
                            return existing.id == component.id && existing.size == component.size;
                        }), "The Combined Layer references an unavailable component.");
            }
        }
        QStringList pending = componentIds.values();
        QSet<QString> visited;
        while (!pending.isEmpty()) {
            const auto child = pending.takeLast();
            require(child != id, "Combined Layers cannot contain a circular reference.");
            if (visited.contains(child)) { continue; }
            visited.insert(child);
            const auto layer = layers.constFind(child);
            if (layer != layers.cend()) {
                for (const auto &component : layer->components) { pending.append(component.id); }
            }
        }
        if (previous != layers.cend()) { settings->tiles = previous->tiles; }
        else { settings->tiles.clear(); }
        layers.insert(id, std::move(*settings));
    } else {
        require(!usesCombinedComponent(world_, id), "This layer is used by another Combined Layer.");
        layers.remove(id);
    }
    if (layers != world_.combinedLayers) {
        history_.push(new CustomLayerCommand(*this, &World::combinedLayers, std::move(layers),
                                            settings ? "Edit Combined Layer" : "Remove Combined Layer"));
    }
}

QRect Document::applyCombinedLayer(const QString &id, std::optional<qint64> seed) {
    endStroke();
    require(world_.combinedLayers.contains(id), "Choose a Combined Layer from this dimension.");
    auto next = world_;
    JavaRandom random(seed ? *seed : QDateTime::currentMSecsSinceEpoch() ^ QRandomGenerator::global()->generate64());
    const auto area = wp::applyCombinedLayer(next, id, random);
    if (area.isEmpty()) { return area; }
    history_.push(new ResizeCommand(*this, std::move(next), "Apply Combined Layer"));
    return area;
}

// CoordinateTransform.ROTATE_CLOCKWISE_* and Translation for one column.
static QPoint transformColumn(QPoint point, int degrees, QPoint shift) {
    QPoint result = point;
    switch (degrees) {
        case 90: result = QPoint(-point.y() - 1, point.x()); break;
        case 180: result = QPoint(-point.x() - 1, -point.y() - 1); break;
        case 270: result = QPoint(point.y(), -point.x() - 1); break;
        default: break;
    }
    return result + shift;
}

World transformedWorld(const World &world, int degrees, QPoint shift) {
    require(degrees == 0 || degrees == 90 || degrees == 180 || degrees == 270, "Rotate by 90, 180 or 270 degrees.");
    QRect bounds;
    for (const auto corner : {world.bounds.topLeft(), world.bounds.bottomRight()}) { bounds |= QRect(transformColumn(corner, degrees, shift), QSize(1, 1)); }
    validateBounds(bounds);
    auto next = world;
    next.bounds = bounds;
    next.spawn = transformColumn(world.spawn, degrees, shift);
    // Dimension.transform also transforms the tile factory's height map (CoordinateTransform and Translation).
    if (degrees) {
        const float pi = float(M_PI);
        const float rotation = degrees == 90 ? float(M_PI / 2) : degrees == 180 ? pi : pi * 3 / 2;
        next.factoryTransforms.push_back(HeightMapTransform{.rotation = rotation});
    }
    if (!shift.isNull()) { next.factoryTransforms.push_back(HeightMapTransform{.offsetX = shift.x(), .offsetY = shift.y()}); }
    const auto count = world.cells.size();
    std::vector<qsizetype> target(count);
    for (int z = world.bounds.top(); z <= world.bounds.bottom(); ++z) {
        for (int x = world.bounds.left(); x <= world.bounds.right(); ++x) {
            target[world.index({x, z})] = next.index(transformColumn({x, z}, degrees, shift));
        }
    }
    for (qsizetype i = 0; i < count; ++i) { next.cells[target[i]] = world.cells[i]; }
    const auto bits = [&](const QBitArray &source) {
        if (source.isEmpty()) { return source; }
        QBitArray result(source.size());
        for (qsizetype i = 0; i < count; ++i) { if (source.testBit(i)) { result.setBit(target[i]); } }
        return result;
    };
    const auto nibbles = [&](const QByteArray &source) {
        if (source.isEmpty()) { return source; }
        QByteArray result(source.size(), '\0');
        for (qsizetype i = 0; i < count; ++i) {
            const quint8 value = (quint8(source[i / 2]) >> (i % 2 * 4)) & 15;
            if (value) { result[target[i] / 2] = char(quint8(result[target[i] / 2]) | (value << (target[i] % 2 * 4))); }
        }
        return result;
    };
    for (auto &layer : next.groundCover) { layer.painted = bits(layer.painted); }
    for (auto &layer : next.plantLayers) { layer.painted = bits(layer.painted); }
    for (auto &layer : next.undergroundPockets) { layer.painted = nibbles(layer.painted); }
    for (auto &layer : next.objectLayers) { layer.painted = nibbles(layer.painted); }
    for (auto &layer : next.combinedLayers) {
        QHash<QPoint, QByteArray> tiles;
        for (auto it = layer.tiles.cbegin(); it != layer.tiles.cend(); ++it) {
            for (int i = 0; i < 128 * 128; ++i) {
                const quint8 value = (quint8(it.value()[i / 2]) >> (i % 2 * 4)) & 15;
                if (!value) { continue; }
                const auto point = transformColumn(it.key() + QPoint(i % 128, i / 128), degrees, shift);
                const QPoint origin(point.x() & ~127, point.y() & ~127);
                auto &paint = tiles[origin];
                if (paint.isEmpty()) { paint = QByteArray(128 * 128 / 2, '\0'); }
                const int offset = (point.y() - origin.y()) * 128 + (point.x() - origin.x());
                paint[offset / 2] = char(quint8(paint[offset / 2]) | (value << (offset % 2 * 4)));
            }
        }
        layer.tiles = std::move(tiles);
    }
    // The tiles are added back in a new order.
    next.combinedTileOrder.clear();
    for (auto &overlay : next.overlays) { overlay.origin = transformColumn(overlay.origin, degrees, shift); }
    return next;
}

namespace {

// WorldPainter's BicubicHeightMap over a source sampled at whole columns (AbstractHeightMap rounds float coordinates).
template<typename Source>
double bicubicHeight(const Source &source, float x, float y) {
    const auto sample = [&](float sx, float sy) { return source(int(std::floor(sx + 0.5f)), int(std::floor(sy + 0.5f))); };
    const auto cubic = [](double y0, double y1, double y2, double y3, float mu) {
        return y1 + 0.5 * mu * (y2 - y0 + mu * (2.0 * y0 - 5.0 * y1 + 4.0 * y2 - y3 + mu * (3.0 * (y1 - y2) + y3 - y0)));
    };
    const auto signum = [](float v) { return v > 0 ? 1.0f : v < 0 ? -1.0f : v; };
    x -= signum(x) / 2;
    y -= signum(y) / 2;
    const int xf = int(std::floor(x)), yf = int(std::floor(y));
    const float dx = x - float(xf), dy = y - float(yf);
    const double ul = sample(float(xf), float(yf)), ur = sample(float(xf), float(yf + 1));
    const double ll = sample(float(xf + 1), float(yf)), lr = sample(float(xf + 1), float(yf + 1));
    const double lo = std::min(std::min(ul, ur), std::min(ll, lr)), hi = std::max(std::max(ul, ur), std::max(ll, lr));
    const auto at = [&](int ix, int iy) { return sample(float(ix), float(iy)); };
    const double v1 = cubic(at(xf - 1, yf - 1), at(xf - 1, yf), at(xf - 1, yf + 1), at(xf - 1, yf + 2), dy);
    const double v2 = cubic(at(xf, yf - 1), ul, ur, at(xf, yf + 2), dy);
    const double v3 = cubic(at(xf + 1, yf - 1), ll, lr, at(xf + 1, yf + 2), dy);
    const double v4 = cubic(at(xf + 2, yf - 1), at(xf + 2, yf), at(xf + 2, yf + 1), at(xf + 2, yf + 2), dy);
    return std::clamp(cubic(v1, v2, v3, v4, dx), lo, hi);
}

// height.smoothed().scaled(scale).clamped(lo, hi).getHeight(x, y), as ScalingHelper builds it.
template<typename Source>
double scaledSample(const Source &source, int x, int y, float scale, double lo, double hi) {
    const double inverse = double(1.0f / scale);
    const float sx = float(double(x) * inverse), sy = float(double(y) * inverse);
    return std::max(std::min(bicubicHeight(source, sx, sy), hi), lo);
}

} // namespace

World Document::factoryWorld(QRect bounds, std::optional<HeightMapTransform> extra) const {
    auto world = world_;
    if (extra) { world.factoryTransforms.push_back(*extra); }
    world.bounds = bounds;
    world.cells.assign(qsizetype(bounds.width()) * bounds.height(), Cell{});
    if (world.tileFactory) { fillUpstreamTileFactory(world, QRect{}); }
    else if (legacySource_.isEmpty() || !fillLegacyFactoryTerrain(legacySource_, active_, world, QRect{})) {
        world.cells = generate(world_.name, bounds, world_.seed, world_.seaLevel, Landscape::Hills).cells;
    }
    return world;
}

// Dimension.transform with a scaling transform, through WorldPainter's ScalingHelper: elevation and continuous layers use
// bicubic interpolation, terrain, water, biomes and annotations take the nearest column.
World Document::scaledWorld(int percent) const {
    require(percent >= 1 && percent <= 10000 && percent != 100, "Scale by 1% to 10000%, other than 100%.");
    const float scale = float(percent) / 100.0f;
    const auto &source = world_;
    QSet<QPoint> sourceTiles;
    for (int tz = source.bounds.top() >> 7; tz <= source.bounds.bottom() >> 7; ++tz) {
        for (int tx = source.bounds.left() >> 7; tx <= source.bounds.right() >> 7; ++tx) {
            const auto area = QRect(tx * 128, tz * 128, 128, 128).intersected(source.bounds);
            bool present = false;
            for (int z = area.top(); z <= area.bottom() && !present; ++z) {
                for (int x = area.left(); x <= area.right() && !present; ++x) { present = source.at({x, z}).present; }
            }
            if (present) { sourceTiles.insert({tx, tz}); }
        }
    }
    require(!sourceTiles.isEmpty(), "There is no terrain to scale.");
    QSet<QPoint> tiles;
    QRect tileRect;
    for (const auto tile : sourceTiles) {
        const int x1 = int(std::floor(float(tile.x() * 128) * scale + 0.5f)) >> 7, x2 = int(std::floor(float(tile.x() * 128 + 127) * scale + 0.5f)) >> 7;
        const int y1 = int(std::floor(float(tile.y() * 128) * scale + 0.5f)) >> 7, y2 = int(std::floor(float(tile.y() * 128 + 127) * scale + 0.5f)) >> 7;
        for (int x = x1; x <= x2; ++x) {
            for (int y = y1; y <= y2; ++y) { tiles.insert({x, y}); tileRect |= QRect(x, y, 1, 1); }
        }
    }
    const QRect bounds(tileRect.x() * 128, tileRect.y() * 128, tileRect.width() * 128, tileRect.height() * 128);
    validateBounds(bounds);
    const auto padding = factoryWorld(source.bounds.adjusted(-128, -128, 128, 128));
    const auto inSource = [&](int x, int z) {
        return sourceTiles.contains({x >> 7, z >> 7}) && source.bounds.contains(x, z);
    };
    const auto heightAt = [&](int x, int z) -> double {
        if (inSource(x, z)) { return source.at({x, z}).height; }
        const QPoint point(std::clamp(x, padding.bounds.left(), padding.bounds.right()), std::clamp(z, padding.bounds.top(), padding.bounds.bottom()));
        return padding.at(point).height;
    };
    // ScalingHelper creates the scaled tiles with heightMap.scaled(scale), and Dimension.transform keeps that factory.
    auto next = factoryWorld(bounds, HeightMapTransform{.scaleX = scale, .scaleY = scale, .copyName = false});
    next.spawn = QPoint(int(std::floor(float(source.spawn.x()) * scale + 0.5f)), int(std::floor(float(source.spawn.y()) * scale + 0.5f)));
    for (auto &layer : next.groundCover) { layer.painted = QBitArray(next.cells.size()); }
    for (auto &layer : next.plantLayers) { layer.painted = QBitArray(next.cells.size()); }
    for (auto &layer : next.undergroundPockets) { layer.painted.clear(); }
    for (auto &layer : next.objectLayers) { layer.painted.clear(); }
    for (auto &layer : next.combinedLayers) { layer.tiles.clear(); }
    next.combinedTileOrder.clear();

    // The continuous layers present anywhere in the source.
    using Value = std::function<double(QPoint)>;
    struct Continuous { Value value; double maximum; std::function<void(QPoint, int)> set; };
    std::vector<Continuous> continuous;
    const auto anyCell = [&](auto &&predicate) {
        return std::any_of(source.cells.cbegin(), source.cells.cend(), [&](const Cell &cell) { return cell.present && predicate(cell); });
    };
    for (const auto mask : {quint8(Layer::Trees), quint8(Layer::Snow), quint8(Layer::Frost), quint8(Layer::Sand), quint8(Layer::Void), quint8(Layer::Lava)}) {
        if (!anyCell([&](const Cell &cell) { return cell.layers & mask; })) { continue; }
        continuous.push_back({[&, mask](QPoint p) { return (source.at(p).layers & mask) ? 1.0 : 0.0; }, 1,
                              [&, mask](QPoint p, int) { next.at(p).layers |= mask; }});
    }
    for (const auto member : {&Cell::resourceLevel, &Cell::cavernLevel, &Cell::chasmLevel, &Cell::caveLevel}) {
        if (!anyCell([&](const Cell &cell) { return cell.*member != 0; })) { continue; }
        continuous.push_back({[&, member](QPoint p) { return double(source.at(p).*member); }, 15,
                              [&, member](QPoint p, int v) { next.at(p).*member = quint8(v); }});
    }
    for (int i = 0; i < 4; ++i) {
        if (!anyCell([&](const Cell &cell) { return cell.forest[i] != 0; })) { continue; }
        continuous.push_back({[&, i](QPoint p) { return double(source.at(p).forest[i]); }, 15,
                              [&, i](QPoint p, int v) { next.at(p).forest[i] = quint8(v); }});
    }
    if (anyCell([](const Cell &cell) { return cell.readOnly; })) {
        continuous.push_back({[&](QPoint p) { return source.at(p).readOnly ? 1.0 : 0.0; }, 1, [&](QPoint p, int) { next.at(p).readOnly = true; }});
    }
    for (auto it = source.groundCover.cbegin(); it != source.groundCover.cend(); ++it) {
        if (it->painted.isEmpty() || it->painted.count(true) == 0) { continue; }
        const auto id = it.key();
        continuous.push_back({[&, id](QPoint p) { return source.hasBitLayer(id, p) ? 1.0 : 0.0; }, 1,
                              [&, id](QPoint p, int) { next.bitLayerPaint(id)->setBit(next.index(p)); }});
    }
    for (auto it = source.plantLayers.cbegin(); it != source.plantLayers.cend(); ++it) {
        if (it->painted.isEmpty() || it->painted.count(true) == 0) { continue; }
        const auto id = it.key();
        continuous.push_back({[&, id](QPoint p) { return source.hasBitLayer(id, p) ? 1.0 : 0.0; }, 1,
                              [&, id](QPoint p, int) { next.bitLayerPaint(id)->setBit(next.index(p)); }});
    }
    for (const auto &id : source.undergroundPockets.keys() + source.objectLayers.keys()) {
        const auto *paint = source.nibbleLayerPaint(id);
        if (!paint || paint->count('\0') == paint->size()) { continue; }
        continuous.push_back({[&, id](QPoint p) { return double(source.nibbleIntensity(id, p)); }, 15,
                              [&, id](QPoint p, int v) { next.setNibbleIntensity(id, p, quint8(v)); }});
    }
    for (auto it = source.combinedLayers.cbegin(); it != source.combinedLayers.cend(); ++it) {
        if (it->tiles.isEmpty()) { continue; }
        const auto id = it.key();
        continuous.push_back({[&, id](QPoint p) { return double(source.combinedLayers.constFind(id)->intensityAt(p)); }, 15,
                              [&, id](QPoint p, int v) { next.combinedLayers[id].setIntensityAt(p, quint8(v)); }});
    }

    std::vector<int> missing;
    for (int tz = tileRect.top(); tz <= tileRect.bottom(); ++tz) {
        for (int tx = tileRect.left(); tx <= tileRect.right(); ++tx) {
            if (!tiles.contains({tx, tz})) {
                for (int z = 0; z < 128; ++z) {
                    for (int x = 0; x < 128; ++x) { next.at({tx * 128 + x, tz * 128 + z}).present = false; }
                }
                continue;
            }
            missing.assign(64, 0);
            for (int xi = 0; xi < 128; ++xi) {
                for (int zi = 0; zi < 128; ++zi) {
                    const int x = tx * 128 + xi, z = tz * 128 + zi;
                    const int sx = int(float(x) / scale), sz = int(float(z) / scale);
                    if (!inSource(sx, sz)) { ++missing[(xi >> 4) * 8 + (zi >> 4)]; continue; }
                    const QPoint point(x, z);
                    const auto &original = source.at({sx, sz});
                    auto &cell = next.at(point);
                    const float height = float(scaledSample(heightAt, x, z, scale, MinY, MaxY + 1));
                    cell = Cell{};
                    cell.setRawHeight(qint32((height - float(MinY)) * 256.0f));
                    cell.water = original.water;
                    cell.terrain = original.terrain;
                    cell.biome = original.biome;
                    cell.biomeExplicit = original.biomeExplicit;
                    cell.annotation = original.annotation;
                    for (const auto &layer : continuous) {
                        const auto value = [&](int vx, int vz) { return inSource(vx, vz) ? layer.value({vx, vz}) : 0.0; };
                        const int level = int(std::llround(scaledSample(value, x, z, scale, 0, layer.maximum)));
                        if (level) { layer.set(point, level); }
                    }
                }
            }
            for (int i = 0; i < 64; ++i) {
                if (missing[i] != 256) { continue; }
                const int cx = tx * 128 + (i >> 3) * 16, cz = tz * 128 + (i & 7) * 16;
                // Like Java, the chunk keeps the factory's terrain and is marked as not present.
                for (int z = 0; z < 16; ++z) {
                    for (int x = 0; x < 16; ++x) {
                        auto &cell = next.at({cx + x, cz + z});
                        cell.present = false;
                        cell.hasHiddenHeightSample = true;
                        cell.storedAbsent = true;
                    }
                }
            }
            // Read Only is a per-chunk layer: setting one column marks the whole chunk.
            for (int cz = 0; cz < 128; cz += 16) {
                for (int cx = 0; cx < 128; cx += 16) {
                    bool readOnly = false;
                    for (int z = 0; z < 16 && !readOnly; ++z) {
                        for (int x = 0; x < 16 && !readOnly; ++x) { readOnly = next.at({tx * 128 + cx + x, tz * 128 + cz + z}).readOnly; }
                    }
                    if (!readOnly) { continue; }
                    for (int z = 0; z < 16; ++z) {
                        for (int x = 0; x < 16; ++x) { next.at({tx * 128 + cx + x, tz * 128 + cz + z}).readOnly = true; }
                    }
                }
            }
        }
    }
    for (auto &overlay : next.overlays) {
        overlay.origin = QPoint(int(std::floor(float(overlay.origin.x()) * scale + 0.5f)), int(std::floor(float(overlay.origin.y()) * scale + 0.5f)));
        overlay.scale *= scale;
    }
    return next;
}

void Document::scaleWorld(int percent) {
    endStroke();
    history_.push(new ResizeCommand(*this, scaledWorld(percent), QStringLiteral("Scale dimension")));
}

// WorldUtils.resizeWorld with unchanged build limits: Tile.setMinMaxHeight applies the HeightTransform (scale, then
// translate) to every column's elevation and water level, clamped to the dimension's limits.
World heightTransformedWorld(const World &world, int percent, int translate) {
    auto next = world;
    const float factor = float(percent) / 100.0f;
    const int lowest = world.heightMapBase, highest = world.maxHeight ? world.maxHeight - 1 : world.heightMapBase < 0 ? MaxY : 255;
    for (auto &cell : next.cells) {
        if (!cell.present && !cell.hasHiddenHeightSample) { continue; }
        float height = cell.height * factor + float(translate);
        height = height < float(lowest) ? float(lowest) : height > float(highest) ? float(highest) : height;
        cell.rawHeightOverride = Cell::NoRawOverride;
        cell.setRawHeight(qint32((height - float(MinY)) * 256.0f), lowestY(next), highestY(next));
        const int water = int(std::floor(float(cell.water) * factor + float(translate) + 0.5f));
        cell.water = qint16(std::clamp(water, lowest, highest));
    }
    return next;
}

// WorldUtils.resizeDimension for a Superflat generator: a lower minimum adds (or thickens) deepslate above the bedrock,
// a higher one thins the layers from the bottom up, keeping each at least one block thick.
void superflatForNewMinimum(SuperflatSettings &settings, int oldMinHeight, int newMinHeight) {
    if (newMinHeight == oldMinHeight) { return; }
    auto &layers = settings.layers;
    const int raiseBy = oldMinHeight - newMinHeight;
    if (raiseBy > 0) {
        const QString deepslate = QStringLiteral("minecraft:deepslate");
        if (layers[0].first == u"minecraft:bedrock") {
            if (layers.size() > 1 && layers[1].first == deepslate) { layers[1].second += raiseBy; }
            else { layers.insert(1, {deepslate, raiseBy}); }
        } else if (layers[0].first == deepslate) {
            layers[0].second += raiseBy;
        } else {
            layers.insert(0, {deepslate, raiseBy});
        }
    } else {
        int lowerBy = -raiseBy;
        for (auto &[block, thickness] : layers) {
            const int amount = std::min(lowerBy, thickness - 1);
            if (amount > 0) {
                thickness -= amount;
                lowerBy -= amount;
                if (lowerBy == 0) { break; }
            }
        }
    }
}

namespace {
// The WorldPainter platforms before 1.13 use the legacy block names in Superflat presets.
bool legacyPlatform(const QString &platform) { return platform == u"org.pepsoft.mcregion" || platform == u"org.pepsoft.anvil"; }
// ATTRIBUTE_MC_VERSION of the default platforms as major * 10000 + minor * 100 + patch; unknown ids count as the newest.
int platformVersion(const QString &platform) {
    static const QHash<QString, int> versions{{"org.pepsoft.mcregion", 10100}, {"org.pepsoft.anvil", 10200},
        {"org.pepsoft.anvil.1.13", 11500}, {"org.pepsoft.anvil.1.17", 11700}, {"org.pepsoft.anvil.1.18", 11800},
        {"org.pepsoft.anvil.1.19", 11900}, {"org.pepsoft.anvil.1.20.5", 12005}, {"org.pepsoft.anvil.1.21.11", 12111},
        {"org.pepsoft.anvil.26.1", 260100}};
    return versions.value(platform, 999999);
}
// ResourcesExporter.VERSION_MAP: the first Minecraft version that has a resource.
int resourceVersion(const QString &material) {
    if (material == u"minecraft:emerald_ore") { return 10200; }
    if (material == u"minecraft:copper_ore") { return 11700; }
    if (material == u"minecraft:ancient_debris") { return 11500; }
    return 10100;
}
}

void Document::changeHeight(int percent, int translate, bool adjustLayers, std::optional<std::pair<int, int>> limits, const QString &platform) {
    endStroke();
    require(percent >= 1 && percent <= 1000 && std::abs(translate) <= 4096, "Scale heights by 1% to 1000% and shift by at most 4096 blocks.");
    if (limits) {
        require(limits->first >= -2032 && limits->first <= 0 && limits->first % 16 == 0 && limits->second >= 32 && limits->second <= 2048 &&
                limits->second % 16 == 0 && limits->second > limits->first, "Choose build limits that are multiples of 16 within -2032 and 2048.");
    }
    const QString oldPlatform = options_.platform;
    const bool retarget = !platform.isEmpty() && platform != oldPlatform;
    const bool identity = percent == 100 && translate == 0;
    // WorldUtils.resizeWorld changes every dimension of the world.
    std::vector<DimensionKey> keys{active_};
    for (auto it = inactive_.cbegin(); it != inactive_.cend(); ++it) { keys.push_back(it.key()); }
    std::vector<std::pair<DimensionKey, World>> changed;
    for (const auto key : keys) {
        const auto &world = worldFor(key);
        const int oldMin = world.heightMapBase;
        const int oldMax = world.maxHeight ? world.maxHeight : world.heightMapBase < 0 ? MaxY + 1 : 256;
        int newMin = oldMin, newMax = oldMax;
        if (limits) {
            const bool overworld = key.id == Overworld.id;
            newMin = overworld ? limits->first : std::max(limits->first, 0);
            newMax = overworld ? limits->second : std::min(limits->second, 256);
        }
        auto next = world;
        bool touched = false;
        if (retarget && adjustLayers && next.surfaceSettings) {
            // ResourcesExporterSettings.setPlatform: resources the new platform lacks no longer occur.
            for (auto &deposit : next.surfaceSettings->deposits) {
                if (platformVersion(platform) < resourceVersion(deposit.material) && deposit.chance) { deposit.chance = 0; touched = true; }
            }
        }
        if (newMin != oldMin || newMax != oldMax || !identity) {
            if (newMin != oldMin || newMax != oldMax) {
                next.heightMapBase = newMin;
                // The target platform's standard range stays implicit (as when a Java project is read), so that the
                // export follows the chosen Minecraft version.
                const auto target = retarget ? platform : oldPlatform;
                const int version = platformVersion(target);
                const bool standard = key.id != Overworld.id ? newMin == 0 && newMax == 256
                                    : version >= 11800 ? newMin == MinY && newMax == MaxY + 1
                                    : version >= 10200 ? newMin == 0 && newMax == 256 : newMin == 0 && newMax == 128;
                next.maxHeight = standard ? 0 : newMax;
            }
            next = heightTransformedWorld(next, percent, translate);
            if (key.inverted) {
                if (next.ceilingHeight) { next.ceilingHeight = *next.ceilingHeight - (newMin - oldMin); }
            } else if (next.ceilingHeight) {
                next.ceilingHeight = newMax;
            }
            if (adjustLayers && next.surfaceSettings) {
                // ResourcesExporterSettings.setMinMaxHeight: maximum levels at the top move to the new top, the others
                // move with the terrain.
                for (auto &deposit : next.surfaceSettings->deposits) {
                    if (deposit.maxY == oldMax - 1) {
                        deposit.maxY = newMax - 1;
                    } else if (deposit.maxY > 1) {
                        const int moved = int(std::floor(float(deposit.maxY) * (float(percent) / 100.0f) + float(translate) + 0.5f));
                        deposit.maxY = std::clamp(moved, newMin, newMax - 1);
                    }
                }
            }
            touched = true;
        }
        if (touched) { changed.emplace_back(key, std::move(next)); }
    }
    if (retarget) {
        // ChangeHeightDialog.changePlatform: Superflat presets switch between the legacy and the modern block names.
        auto options = options_;
        options.platform = platform;
        if (adjustLayers) {
            for (auto &[block, thickness] : options.superflat.layers) {
                if (legacyPlatform(oldPlatform) && !legacyPlatform(platform)) {
                    if (block == u"minecraft:grass") { block = QStringLiteral("minecraft:grass_block"); }
                    else if (block == u"minecraft:snow_layer") { block = QStringLiteral("minecraft:snow"); }
                } else if (!legacyPlatform(oldPlatform) && legacyPlatform(platform)) {
                    if (block == u"minecraft:grass_block") { block = QStringLiteral("minecraft:grass"); }
                    else if (block == u"minecraft:snow") { block = QStringLiteral("minecraft:snow_layer"); }
                }
            }
        }
        if (limits && adjustLayers && options.generator == WorldOptions::Generator::Flat && !options.superflat.layers.isEmpty()) {
            superflatForNewMinimum(options.superflat, worldFor(Overworld).heightMapBase, limits->first);
        }
        options_ = std::move(options);
    } else if (limits && adjustLayers && options_.generator == WorldOptions::Generator::Flat && !options_.superflat.layers.isEmpty()) {
        superflatForNewMinimum(options_.superflat, worldFor(Overworld).heightMapBase, limits->first);
    }
    if (changed.empty()) { return; }
    history_.beginMacro(QStringLiteral("Change height"));
    for (auto &[key, next] : changed) { history_.push(new ResizeCommand(*this, std::move(next), QStringLiteral("Change height"), key)); }
    history_.endMacro();
}

void Document::transformWorld(int degrees, QPoint shift) {
    endStroke();
    shift = QPoint(int(std::floor(shift.x() / 128.0)) * 128, int(std::floor(shift.y() / 128.0)) * 128);
    if (degrees == 0 && shift.isNull()) { return; }
    history_.push(new ResizeCommand(*this, transformedWorld(world_, degrees, shift),
                                    degrees ? QStringLiteral("Rotate dimension") : QStringLiteral("Shift dimension")));
}

void Document::setTreeLayerSettings(Layer layer, std::optional<TreeLayerSettings> settings) {
    endStroke();
    const int index = treeLayerIndex(layer);
    require(index >= 0, "Choose a tree layer.");
    if (settings) {
        require(settings->minimumLevel >= 0 && settings->minimumLevel <= 15 && settings->treeChance > 0 && settings->treeChance <= 1000000 &&
                settings->maxWaterDepth >= 0 && settings->maxWaterDepth <= 384 && settings->mushroomIncidence > 0 &&
                settings->mushroomIncidence <= 10000 && settings->layerStrengthCap >= 0 && std::isfinite(settings->mushroomChance),
                "The tree layer settings are invalid.");
    }
    if (world_.treeSettings[index] == settings) { return; }
    auto next = world_;
    next.treeSettings[index] = settings;
    history_.push(new ResizeCommand(*this, std::move(next), "Edit tree layer settings"));
}

void Document::setDimensionExportSettings(std::optional<DimensionExportSettings> settings) {
    endStroke();
    // JavaExportSettings: removing floating leaves needs leaf distances, and fluids cannot be supported.
    require(!settings || ((!settings->removeFloatingLeaves || settings->leafDistance) &&
                          settings->water != DimensionExportSettings::FloatMode::Support &&
                          settings->lava != DimensionExportSettings::FloatMode::Support), "The export settings are invalid.");
    if (world_.exportSettings == settings) { return; }
    auto next = world_;
    next.exportSettings = settings;
    history_.push(new ResizeCommand(*this, std::move(next), "Edit export settings"));
}

void Document::setDimensionPopulate(bool populate) {
    endStroke();
    if (world_.populate == populate) { return; }
    auto next = world_;
    next.populate = populate;
    history_.push(new ResizeCommand(*this, std::move(next), populate ? "Let Minecraft populate" : "Stop Minecraft populating"));
}

void Document::stampObject(CustomObject object, QPoint position, int rotation, int mirror, int heightOffset) {
    endStroke();
    require(world_.contains(position), "Place the object on existing terrain.");
    require(object.size.x > 0 && object.size.y > 0 && object.size.z > 0, "The object has no blocks.");
    require(world_.stamps.size() < 65536, "This dimension has too many placed objects.");
    ObjectStamp stamp{std::move(object), position, blockHeight(world_.at(position)) + 1 + heightOffset, ((rotation % 4) + 4) % 4,
                      std::clamp(mirror, 0, 2)};
    const auto area = stampFootprint(stamp);
    const auto label = QStringLiteral("Place %1").arg(stamp.object.name.isEmpty() ? QStringLiteral("object") : stamp.object.name);
    auto stamps = world_.stamps;
    stamps.append(std::move(stamp));
    history_.push(new StampsCommand(*this, std::move(stamps), area, label));
}

void Document::replaceWorld(World world, QString label) {
    endStroke();
    history_.push(new ResizeCommand(*this, std::move(world), std::move(label)));
}

void Document::removeStamps(QRect area) {
    endStroke();
    auto stamps = world_.stamps;
    const auto removed = stamps.removeIf([&](const ObjectStamp &stamp) { return stampFootprint(stamp).intersects(area); });
    if (removed) { history_.push(new StampsCommand(*this, std::move(stamps), area, "Remove placed objects")); }
}

void Document::setAnnotationSettings(AnnotationSettings settings) {
    endStroke();
    require(settings.font.size() <= 4096 && settings.size > 0, "The annotation settings are invalid.");
    if (world_.annotationSettings != settings) { history_.push(new AnnotationSettingsCommand(*this, std::move(settings))); }
}

void Document::importGroundCoverPresets(QMap<QString, GroundCoverSettings> presets) {
    QMap<QString, CustomLayerPreset> layers;
    for (auto it = presets.begin(); it != presets.end(); ++it) { layers.insert(it.key(), std::move(it.value())); }
    importLayerPresets(std::move(layers));
}

void Document::importLayerPresets(QMap<QString, CustomLayerPreset> presets) {
    endStroke();
    auto next = world_;
    const auto taken = [&](const QString &id) {
        return next.hasCustomLayer(id);
    };
    for (auto it = presets.begin(); it != presets.end(); ++it) {
        require(!it.key().isEmpty() && it.key().size() <= 4096, "A layer preset has an invalid identity.");
        require(!taken(it.key()), "A layer preset with this identity is already present.");
        if (auto *layer = std::get_if<GroundCoverSettings>(&it.value())) {
            require(validGroundCover(*layer) && next.groundCover.size() < 1024, "The Ground Cover preset is invalid or the layer limit has been reached.");
            if (layer->material.identity.isNull()) { layer->material.identity = QUuid::createUuid(); }
            next.groundCover.insert(it.key(), GroundCoverLayer{.settings = std::move(*layer)});
        } else if (auto *objects = std::get_if<CustomObjectLayer>(&it.value())) {
            require(validCustomObjectLayer(*objects) && next.objectLayers.size() < 1024,
                    "The Custom Objects preset is invalid or the layer limit has been reached.");
            objects->painted.clear();
            next.objectLayers.insert(it.key(), std::move(*objects));
        } else if (auto *tunnel = std::get_if<TunnelLayer>(&it.value())) {
            require(validTunnelLayer(*tunnel) && next.tunnelLayers.size() < 1024,
                    "The Custom Cave/Tunnel preset is invalid or the layer limit has been reached.");
            tunnel->painted.clear();
            next.tunnelLayers.insert(it.key(), std::move(*tunnel));
        } else if (auto *plants = std::get_if<PlantLayer>(&it.value())) {
            require(validPlantLayer(*plants) && next.plantLayers.size() < 1024, "The Plants preset is invalid or the layer limit has been reached.");
            plants->painted.clear();
            next.plantLayers.insert(it.key(), std::move(*plants));
        } else if (auto *deposit = std::get_if<UndergroundPockets>(&it.value())) {
            require(validUndergroundPockets(*deposit) && next.undergroundPockets.size() < 1024,
                    "The Underground Pockets preset is invalid or the layer limit has been reached.");
            if (deposit->material && deposit->material->identity.isNull()) { deposit->material->identity = QUuid::createUuid(); }
            deposit->painted.clear();
            next.undergroundPockets.insert(it.key(), std::move(*deposit));
        } else {
            auto &combined = std::get<CombinedLayerPreset>(it.value());
            // Like WorldPainter, reuse a slot holding the same material, otherwise take the first free slot.
            QMap<QString, QString> terrainNames;
            for (auto material = combined.customTerrain.cbegin(); material != combined.customTerrain.cend(); ++material) {
                std::optional<Terrain> slot;
                for (int i = int(Terrain::CustomFirst); i < int(Terrain::CustomEnd); ++i) {
                    const auto candidate = next.customTerrain.constFind(Terrain(i));
                    if (candidate != next.customTerrain.cend() && *candidate == *material) { slot = Terrain(i); break; }
                    if (!slot && candidate == next.customTerrain.cend()) { slot = Terrain(i); }
                }
                require(slot.has_value(), "There is no free custom terrain slot for this Combined Layer.");
                if (!next.customTerrain.contains(*slot)) { next.customTerrain.insert(*slot, *material); }
                terrainNames.insert(javaTerrainName(material.key()), javaTerrainName(*slot));
            }
            for (auto layer = combined.groundCover.begin(); layer != combined.groundCover.end(); ++layer) {
                if (taken(layer.key())) { continue; }
                layer->painted.clear();
                next.groundCover.insert(layer.key(), std::move(*layer));
            }
            for (auto layer = combined.plantLayers.begin(); layer != combined.plantLayers.end(); ++layer) {
                if (taken(layer.key())) { continue; }
                layer->painted.clear();
                next.plantLayers.insert(layer.key(), std::move(*layer));
            }
            for (auto layer = combined.objectLayers.begin(); layer != combined.objectLayers.end(); ++layer) {
                if (taken(layer.key())) { continue; }
                layer->painted.clear();
                next.objectLayers.insert(layer.key(), std::move(*layer));
            }
            for (auto layer = combined.undergroundPockets.begin(); layer != combined.undergroundPockets.end(); ++layer) {
                if (taken(layer.key())) { continue; }
                layer->painted.clear();
                next.undergroundPockets.insert(layer.key(), std::move(*layer));
            }
            for (auto layer = combined.combinedLayers.begin(); layer != combined.combinedLayers.end(); ++layer) {
                if (layer.key() != it.key() && taken(layer.key())) { continue; }
                layer->tiles.clear();
                if (terrainNames.contains(layer->terrain)) { layer->terrain = terrainNames.value(layer->terrain); }
                next.combinedLayers.insert(layer.key(), std::move(*layer));
            }
            require(next.combinedLayers.size() <= 1024, "This dimension has reached the Combined Layer limit.");
        }
    }
    if (next.groundCover == world_.groundCover && next.undergroundPockets == world_.undergroundPockets &&
        next.combinedLayers == world_.combinedLayers && next.plantLayers == world_.plantLayers && next.objectLayers == world_.objectLayers &&
        next.tunnelLayers == world_.tunnelLayers) { return; }
    history_.push(new ResizeCommand(*this, std::move(next), "Import layer presets"));
}

QList<Terrain> Document::importCustomTerrains(QVector<CustomTerrain> definitions, bool duplicateIdentities) {
    if (definitions.isEmpty()) { return {}; }
    endStroke();
    auto materials = world_.customTerrain;
    require(definitions.size() <= CustomTerrainCount - materials.size(),
            "There are not enough free custom terrain slots for this import.");
    QList<Terrain> added;
    int next = int(Terrain::CustomFirst);
    for (auto &definition : definitions) {
        require(validCustomTerrain(definition), "The import contains an invalid custom terrain definition.");
        if (duplicateIdentities || definition.identity.isNull()) {
            definition.identity = QUuid::createUuid();
        } else {
            const auto existing = std::find_if(materials.cbegin(), materials.cend(), [&](const auto &material) {
                return material.identity == definition.identity;
            });
            if (existing != materials.cend()) { definition = *existing; }
        }
        while (materials.contains(Terrain(next))) { ++next; }
        const auto slot = Terrain(next++);
        materials.insert(slot, std::move(definition));
        added.append(slot);
    }
    history_.push(new CustomTerrainCommand(*this, std::move(materials), "Import custom terrain"));
    return added;
}

void Document::setSelection(bool selected) {
    endStroke();
    QBitArray changed(world_.cells.size());
    bool hasChanges = false;
    for (qsizetype i = 0; i < world_.cells.size(); ++i) {
        const auto &cell = world_.cells.at(i);
        if (cell.selected != (cell.present && selected)) {
            changed.setBit(i);
            hasChanges = true;
        }
    }
    if (hasChanges) { history_.push(new SelectionCommand(*this, selected, std::move(changed))); }
}

QRect Document::selectionBounds() const {
    QRect bounds;
    for (int z = world_.bounds.top(); z <= world_.bounds.bottom(); ++z) {
        for (int x = world_.bounds.left(); x <= world_.bounds.right(); ++x) {
            const auto &cell = world_.at({x, z});
            if (cell.present && cell.selected) { bounds |= QRect(x, z, 1, 1); }
        }
    }
    return bounds;
}

QSet<QPoint> Document::missingSelectionTiles(QRect selection, QPoint offset) const {
    constexpr int TileSize = 128;
    QSet<QPoint> tiles;
    for (int z = selection.top(); z <= selection.bottom(); ++z) {
        for (int x = selection.left(); x <= selection.right(); ++x) {
            const QPoint from(x, z);
            if (!world_.contains(from) || !world_.at(from).selected) { continue; }
            const auto to = from + offset;
            tiles.insert({to.x() >> 7, to.y() >> 7});
        }
    }
    for (auto it = tiles.begin(); it != tiles.end();) {
        const auto tile = QRect(*it * TileSize, QSize(TileSize, TileSize)).intersected(world_.bounds);
        bool exists = false;
        for (int z = tile.top(); z <= tile.bottom() && !exists; ++z) {
            for (int x = tile.left(); x <= tile.right(); ++x) {
                const auto &cell = world_.at({x, z});
                if (cell.present || cell.hasHiddenHeightSample) { exists = true; break; }
            }
        }
        if (exists) { it = tiles.erase(it); }
        else { ++it; }
    }
    return tiles;
}

bool Document::copySelection(QPoint destination, const SelectionCopy &options) {
    endStroke();
    const auto bounds = selectionBounds();
    if (bounds.isEmpty() || bounds.topLeft() == destination) { return false; }
    const auto offset = destination - bounds.topLeft();
    if (options.createNewTiles) {
        const auto tiles = missingSelectionTiles(bounds, offset);
        if (!tiles.isEmpty()) {
            auto expanded = world_.bounds;
            for (const auto tile : tiles) { expanded |= QRect(tile * 128, QSize(128, 128)); }
            auto next = resizedWorld(expanded, tiles);
            auto paste = options;
            paste.createNewTiles = false;
            history_.beginMacro("Copy selection");
            history_.push(new ResizeCommand(*this, std::move(next)));
            copySelection(destination, paste);
            history_.endMacro();
            return true;
        }
    }
    const auto area = options.blendEdges ? bounds : bounds.intersected(world_.bounds.translated(-offset));
    if (area.isEmpty()) { return false; }
    const auto source = world_.cells;
    const auto sourceGroundCover = options.layers ? world_.groundCover : QMap<QString, GroundCoverLayer>{};
    const auto sourcePlants = options.layers ? world_.plantLayers : QMap<QString, PlantLayer>{};
    QMap<QString, UndergroundPockets> sourcePockets;
    if (options.layers) {
        sourcePockets = world_.undergroundPockets;
        for (auto it = world_.objectLayers.cbegin(); it != world_.objectLayers.cend(); ++it) {
            UndergroundPockets paint;
            paint.painted = it->painted;
            sourcePockets.insert(it.key(), std::move(paint));
        }
    }
    const auto sourceCombined = options.layers ? world_.combinedLayers : QMap<QString, CombinedLayer>{};
    const auto selected = [&](QPoint point) {
        if (!bounds.contains(point)) { return false; }
        const auto &cell = source.at(world_.index(point));
        return cell.present && cell.selected;
    };
    constexpr int featherWidth = 16;
    constexpr int tileShift = 7;
    const QPoint firstChunk(bounds.left() >> 4, bounds.top() >> 4);
    const QPoint lastChunk(bounds.right() >> 4, bounds.bottom() >> 4);
    const QRect selectionChunks(firstChunk, lastChunk);
    const auto chunkIndex = [&](QPoint chunk) {
        return qsizetype(chunk.y() - firstChunk.y()) * selectionChunks.width() + chunk.x() - firstChunk.x();
    };
    QBitArray wholeChunks(options.blendEdges ? qsizetype(selectionChunks.width()) * selectionChunks.height() : 0);
    if (options.blendEdges) {
        for (int z = firstChunk.y(); z <= lastChunk.y(); ++z) {
            for (int x = firstChunk.x(); x <= lastChunk.x(); ++x) {
                const QPoint origin(x * 16, z * 16);
                bool full = true;
                for (int dz = 0; dz < 16 && full; ++dz) {
                    for (int dx = 0; dx < 16; ++dx) {
                        if (!selected(origin + QPoint(dx, dz))) { full = false; break; }
                    }
                }
                wholeChunks.setBit(chunkIndex({x, z}), full);
            }
        }
    }
    const auto canBlend = [&](QPoint point) {
        const QPoint chunk(point.x() >> 4, point.y() >> 4);
        for (int z = -1; z <= 1; ++z) {
            for (int x = -1; x <= 1; ++x) {
                const auto neighbor = chunk + QPoint(x, z);
                if (!selectionChunks.contains(neighbor) || !wholeChunks.testBit(chunkIndex(neighbor))) { return true; }
            }
        }
        return false;
    };
    const auto blendFactor = [&](QPoint point) -> float {
        if (!options.blendEdges || !canBlend(point)) { return 1; }
        int nearest = featherWidth * featherWidth;
        for (int radius = 1; radius * radius < nearest; ++radius) {
            if (!selected(point + QPoint(radius, 0)) || !selected(point + QPoint(-radius, 0)) ||
                !selected(point + QPoint(0, radius)) || !selected(point + QPoint(0, -radius))) {
                nearest = radius * radius;
                break;
            }
            for (int side = 1; side <= radius; ++side) {
                const int squared = radius * radius + side * side;
                if (squared >= nearest) { break; }
                if (!selected(point + QPoint(-radius, -side)) || !selected(point + QPoint(side, -radius)) ||
                    !selected(point + QPoint(radius, side)) || !selected(point + QPoint(-side, radius)) ||
                    (side < radius && (!selected(point + QPoint(-radius, side)) || !selected(point + QPoint(-side, -radius)) ||
                                       !selected(point + QPoint(radius, -side)) || !selected(point + QPoint(side, radius))))) {
                    nearest = squared;
                    break;
                }
            }
        }
        if (nearest == featherWidth * featherWidth) { return 1; }
        const auto distance = float(std::sqrt(double(nearest)));
        return float(0.5 - std::cos(distance / (featherWidth / std::numbers::pi)) * 0.5);
    };
    const auto layerHash = [](QStringView id) {
        quint32 hash = 0;
        for (const auto letter : id) { hash = hash * 31 + letter.unicode(); }
        return hash ^ (hash >> 16);
    };
    // These are the IDs used by the Java HashMap for the supported discrete layers.
    static const std::array bitLayers{
        std::pair{Layer::Snow, u"Snow cover"},
        std::pair{Layer::Frost, u"Frost"}, std::pair{Layer::Sand, u"Sand cover"}, std::pair{Layer::Void, u"Void"},
        std::pair{Layer::ReadOnly, u"Read Only"}, std::pair{Layer::Populate, u"Populate"}
    };
    struct DiscreteLayer {
        quint32 hash;
        Layer builtin;
        QString cover;
    };
    JavaRandom random(world_.seed);
    QRect dirty;
    const auto pasteColumn = [&](QPoint location) {
        if (!selected(location)) { return; }
        const auto point = location + offset;
        const bool present = world_.contains(point);
        if (!present && !options.blendEdges) { return; }
        const auto &from = source.at(world_.index(location));
        auto next = present ? std::as_const(world_).at(point) : Cell{};
        const auto factor = blendFactor(location);
        const auto wins = [&] { return factor == 1 || random.nextFloat() <= factor; };
        const auto interpolate = [factor](int previous, int incoming) {
            if (factor == 1) { return incoming; }
            const float selectedPart = factor * incoming;
            const float destinationPart = (1.f - factor) * previous;
            const float weighted = selectedPart + destinationPart;
            return int(std::floor(double(weighted) + 0.5));
        };
        const auto setChunkBit = [&](bool Cell::*bit, bool value) {
            if (!present || next.*bit == value) { return; }
            next.*bit = value;
            const auto chunk = QRect(point.x() & ~15, point.y() & ~15, 16, 16).intersected(world_.bounds);
            for (int z = chunk.top(); z <= chunk.bottom(); ++z) {
                for (int x = chunk.left(); x <= chunk.right(); ++x) {
                    const QPoint neighbor(x, z);
                    if (neighbor == point || !world_.contains(neighbor)) { continue; }
                    auto cell = std::as_const(world_).at(neighbor);
                    cell.*bit = value;
                    changeCell(neighbor, cell, dirty);
                }
            }
        };
        constexpr quint8 lava = quint8(Layer::Lava);
        if (options.height) {
            if (factor == 1) {
                next.height = from.height;
                next.rawHeightOverride = from.rawHeightOverride;
            } else {
                const int base = (world_.heightMapBase - MinY) * 256;
                next.setRawHeight(interpolate(next.rawHeight() - base, from.rawHeight() - base) + base);
            }
        }
        if (options.material && wins()) { next.terrain = from.terrain; }
        if (options.fluids) {
            next.water = qint16(interpolate(next.water, from.water));
            if (wins()) { next.layers = (next.layers & ~lava) | (from.layers & lava); }
        }
        if (options.layers) {
            const bool replace = options.replaceLayers && wins();
            if (replace) {
                next.layers &= lava;
                setChunkBit(&Cell::readOnly, false);
                setChunkBit(&Cell::populate, false);
            }
            const auto intensity = [&](quint8 incoming, quint8 &target) {
                if (incoming || replace) { target = quint8(interpolate(replace ? 0 : target, incoming)); }
            };
            intensity(from.resourceLevel, next.resourceLevel);
            intensity(from.cavernLevel, next.cavernLevel);
            intensity(from.chasmLevel, next.chasmLevel);
            intensity(from.caveLevel, next.caveLevel);
            for (int i = 0; i < int(TreeLayers.size()); ++i) { intensity(from.forest[i], next.forest[i]); }
            int totalLayers = from.resourceLevel != 0;
            for (const auto level : from.forest) { totalLayers += level != 0; }
            totalLayers += (from.cavernLevel != 0) + (from.chasmLevel != 0) + (from.caveLevel != 0) +
                           (from.annotation != 0) + from.biomeExplicit + bool(from.layers & lava) + 1;
            for (auto it = sourcePockets.cbegin(); it != sourcePockets.cend(); ++it) {
                const auto value = world_.pocketIntensity(it.value(), location);
                totalLayers += value != 0;
                if (present && (replace || value)) {
                    const int previous = world_.nibbleIntensity(it.key(), point);
                    changeUndergroundPockets(it.key(), point, quint8(interpolate(replace ? 0 : previous, value)), dirty);
                }
            }
            for (auto it = sourceCombined.cbegin(); it != sourceCombined.cend(); ++it) {
                const auto value = it->intensityAt(location);
                totalLayers += value != 0;
                if (present && (replace || value)) {
                    const int previous = world_.combinedLayers.constFind(it.key())->intensityAt(point);
                    changeCombinedLayer(it.key(), point, quint8(interpolate(replace ? 0 : previous, value)), dirty);
                }
            }
            QVarLengthArray<DiscreteLayer, 8> discrete;
            for (const auto &[layer, id] : bitLayers) {
                const bool painted = layer == Layer::ReadOnly ? std::as_const(world_).at(location).readOnly
                                   : layer == Layer::Populate ? std::as_const(world_).at(location).populate : hasLayer(from, layer);
                if (painted) { discrete.append({layerHash(QStringView(id)), layer, {}}); }
            }
            for (auto it = sourceGroundCover.cbegin(); it != sourceGroundCover.cend(); ++it) {
                const bool painted = world_.hasGroundCover(it.value(), location);
                if (replace && present) { changeGroundCover(it.key(), point, false, dirty); }
                if (painted) { discrete.append({layerHash(it.key()), Layer{}, it.key()}); }
            }
            for (auto it = sourcePlants.cbegin(); it != sourcePlants.cend(); ++it) {
                const bool painted = !it->painted.isEmpty() && world_.bounds.contains(location) && it->painted.testBit(world_.index(location));
                if (replace && present) { changeGroundCover(it.key(), point, false, dirty); }
                if (painted) { discrete.append({layerHash(it.key()), Layer{}, it.key()}); }
            }
            if (factor != 1 && discrete.size() > 1) {
                // Java HashMap visits entries in bucket order.
                quint32 mask = 15;
                while (totalLayers + discrete.size() > (mask + 1) * 3 / 4) { mask = (mask << 1) | 1; }
                std::stable_sort(discrete.begin(), discrete.end(), [mask](const auto &a, const auto &b) {
                    return (a.hash & mask) < (b.hash & mask);
                });
            }
            for (const auto &layer : discrete) {
                if (!wins()) { continue; }
                if (!layer.cover.isEmpty()) {
                    if (present) { changeGroundCover(layer.cover, point, true, dirty); }
                } else if (layer.builtin == Layer::ReadOnly) {
                    setChunkBit(&Cell::readOnly, true);
                } else if (layer.builtin == Layer::Populate) {
                    setChunkBit(&Cell::populate, true);
                } else {
                    next.layers |= quint8(layer.builtin);
                }
            }
        }
        if (options.annotations && wins()) { next.annotation = from.annotation; }
        if (options.biomes && wins()) {
            next.biome = from.biome;
            next.biomeExplicit = from.biomeExplicit;
        }
        if (present) { changeCell(point, next, dirty); }
    };
    const auto visit = [](int from, int to, int step, auto callback) {
        for (int value = from; value != to + step; value += step) { callback(value); }
    };
    const int dx = offset.x() > 0 ? -1 : 1;
    const int dz = offset.y() > 0 ? -1 : 1;
    const int tileSize = 1 << tileShift;
    visit((dx < 0 ? area.right() : area.left()) >> tileShift,
          (dx < 0 ? area.left() : area.right()) >> tileShift, dx, [&](int tileX) {
        visit((dz < 0 ? area.bottom() : area.top()) >> tileShift,
              (dz < 0 ? area.top() : area.bottom()) >> tileShift, dz, [&](int tileZ) {
            const auto tile = QRect(tileX * tileSize, tileZ * tileSize, tileSize, tileSize).intersected(area);
            visit(dx < 0 ? tile.right() : tile.left(), dx < 0 ? tile.left() : tile.right(), dx, [&](int x) {
                visit(dz < 0 ? tile.bottom() : tile.top(), dz < 0 ? tile.top() : tile.bottom(), dz,
                      [&](int z) { pasteColumn({x, z}); });
            });
        });
    });
    if (!original_.empty() || !originalGroundCover_.isEmpty() || !originalUndergroundPockets_.isEmpty() || !originalCombinedLayers_.isEmpty()) {
        history_.push(new StrokeCommand(*this, dirty, std::move(original_), "Copy selection", std::move(originalGroundCover_),
                                       std::move(originalUndergroundPockets_), std::move(originalCombinedLayers_)));
        original_.clear();
        originalGroundCover_.clear();
        originalUndergroundPockets_.clear();
        originalCombinedLayers_.clear();
        emit changed(dirty);
        return true;
    }
    return false;
}

void Document::paintText(QPoint topLeft, const QImage &image, const Brush &paint, AnnotationSettings settings) {
    endStroke();
    require(settings.font.size() <= 4096 && settings.size > 0, "The annotation settings are invalid.");
    const auto area = QRect(topLeft, image.size()).intersected(world_.bounds);
    if (area.isEmpty()) { return; }
    QRect dirty;
    for (int z = area.top(); z <= area.bottom(); ++z) {
        for (int x = area.left(); x <= area.right(); ++x) {
            const QPoint point(x, z);
            if (!world_.contains(point) || !qAlpha(image.pixel(point - topLeft))) { continue; }
            auto next = std::as_const(world_).at(point);
            paintPixel(point, next, paint, false, dirty);
            changeCell(point, next, dirty);
        }
    }
    if (dirty.isEmpty()) { return; }
    history_.beginMacro("Place text");
    setAnnotationSettings(std::move(settings));
    history_.push(new StrokeCommand(*this, dirty, std::move(original_), "Paint text", std::move(originalGroundCover_),
                                   std::move(originalUndergroundPockets_), std::move(originalCombinedLayers_)));
    original_.clear();
    originalGroundCover_.clear();
    originalUndergroundPockets_.clear();
    originalCombinedLayers_.clear();
    history_.endMacro();
    emit changed(dirty);
}

void Document::paintPixel(QPoint point, Cell &cell, const Brush &paint, bool erase, QRect &dirty) {
    const auto level = [&](quint8 current) {
        const float amount = std::clamp(paint.strength, 1, 100) / 100.f;
        const int strength = 1 + int(std::floor(double(amount * 14) + 0.5));
        return erase ? 0 : std::max(int(current), strength);
    };
    if (paint.tool == Tool::Paint) {
        cell.terrain = paint.terrain;
    } else if (paint.tool == Tool::Biome) {
        cell.biome = erase ? Biome::Plains : paint.biome;
        cell.biomeExplicit = !erase;
    } else if (!paint.groundCover.isEmpty()) {
        changeGroundCover(paint.groundCover, point, !erase, dirty);
    } else if (!paint.undergroundPockets.isEmpty()) {
        if (world_.nibbleLayerPaint(paint.undergroundPockets)) {
            changeUndergroundPockets(paint.undergroundPockets, point, level(world_.nibbleIntensity(paint.undergroundPockets, point)), dirty);
        }
    } else if (!paint.combinedLayer.isEmpty()) {
        const auto layer = world_.combinedLayers.constFind(paint.combinedLayer);
        if (layer != world_.combinedLayers.cend()) {
            changeCombinedLayer(paint.combinedLayer, point, level(layer->intensityAt(point)), dirty);
        }
    } else if (const auto intensity = intensityField(paint.layer)) {
        intensity(cell) = level(intensity(cell));
    } else if (paint.layer == Layer::Annotations) {
        cell.annotation = erase ? 0 : std::clamp<quint8>(paint.annotation, 1, 15);
    } else if (paint.layer == Layer::ReadOnly || paint.layer == Layer::Populate) {
        bool Cell::*bit = paint.layer == Layer::ReadOnly ? &Cell::readOnly : &Cell::populate;
        if (cell.*bit == !erase) { return; }
        cell.*bit = !erase;
        const auto chunk = QRect(point.x() & ~15, point.y() & ~15, 16, 16).intersected(world_.bounds);
        for (int z = chunk.top(); z <= chunk.bottom(); ++z) {
            for (int x = chunk.left(); x <= chunk.right(); ++x) {
                const QPoint neighbor(x, z);
                if (neighbor == point || !world_.contains(neighbor)) { continue; }
                auto adjacent = std::as_const(world_).at(neighbor);
                adjacent.*bit = !erase;
                changeCell(neighbor, adjacent, dirty);
            }
        }
    } else {
        const auto mask = quint8(paint.layer);
        cell.layers = erase ? cell.layers & ~mask : cell.layers | mask;
    }
}

void Document::fillArea(QPoint point) {
    const auto mode = brush_.fillMode;
    const bool raise = mode != FillMode::Paint;
    const bool theme = mode == FillMode::RaiseAndTheme || (!raise && inverted_ && brush_.tool == Tool::Paint);
    const auto start = std::as_const(world_).at(point);
    const int targetHeight = blockHeight(start) + 1;
    if (raise && targetHeight > highestY(world_)) { return; }
    const auto intensity = intensityField(brush_.layer);
    const bool cover = world_.bitLayerPaint(brush_.groundCover) != nullptr;
    const bool pockets = world_.nibbleLayerPaint(brush_.undergroundPockets) != nullptr;
    const auto combined = world_.combinedLayers.constFind(brush_.combinedLayer);
    const auto mask = [&](QPoint column, const Cell &cell) {
        if (brush_.tool == Tool::Paint) { return int(cell.terrain); }
        if (brush_.tool == Tool::Biome) { return cell.biomeExplicit ? int(cell.biome) : -1; }
        if (cover) { return int(world_.hasBitLayer(brush_.groundCover, column)); }
        if (pockets) { return int(world_.nibbleIntensity(brush_.undergroundPockets, column)); }
        if (combined != world_.combinedLayers.cend()) { return int(combined->intensityAt(column)); }
        if (intensity) { return int(intensity(cell)); }
        if (brush_.layer == Layer::Annotations) { return int(cell.annotation); }
        return int(hasLayer(cell, brush_.layer));
    };
    const int from = mask(point, start);
    const bool builtIn = brush_.groundCover.isEmpty() && brush_.undergroundPockets.isEmpty() && brush_.combinedLayer.isEmpty();
    const bool discrete = brush_.tool == Tool::Paint || brush_.tool == Tool::Biome || (builtIn && brush_.layer == Layer::Annotations);
    const bool graded = brush_.tool == Tool::Layer && (pockets ||
                        combined != world_.combinedLayers.cend() || (intensity && builtIn));
    const auto target = [&] {
        if (brush_.tool == Tool::Paint) { return int(brush_.terrain); }
        if (brush_.tool == Tool::Biome) { return inverted_ ? -1 : int(brush_.biome); }
        if (inverted_) { return 0; }
        if (discrete) { return int(std::clamp<quint8>(brush_.annotation, 1, 15)); }
        if (graded) { return 1 + int(std::floor(double(brush_.strength / 100.f * 14) + 0.5)); }
        return 1;
    }();
    if (!raise && (from == target || (graded && !inverted_ && from > target))) { return; }
    const auto matchesArea = [&](QPoint column, const Cell &cell) {
        if (raise) { return blockHeight(cell) < targetHeight; }
        const int value = mask(column, cell);
        if (discrete) { return from == value; }
        return inverted_ ? value > 0 : value < target;
    };
    TerrainTheme applyTheme;
    if (theme) {
        if (!legacySource_.isEmpty()) { applyTheme = legacyFactoryTheme(legacySource_, active_, world_); }
        if (!applyTheme) { applyTheme = upstreamTheme(world_); }
    }

    QBitArray visited(world_.cells.size());
    std::deque<QPoint> pending;
    const auto enqueue = [&](QPoint column) {
        if (!world_.contains(column)) { return; }
        const auto index = world_.index(column);
        if (visited.testBit(index)) { return; }
        visited.setBit(index);
        if (matchesArea(column, std::as_const(world_).at(column))) { pending.push_back(column); }
    };
    // Mark the connected area before changing it, since some paints update whole chunks.
    QVector<QPoint> region;
    enqueue(point);
    while (!pending.empty()) {
        const auto current = pending.front();
        pending.pop_front();
        region.append(current);
        for (const auto delta : {QPoint(1, 0), QPoint(-1, 0), QPoint(0, 1), QPoint(0, -1)}) { enqueue(current + delta); }
    }
    QRect dirty;
    for (const auto column : region) {
        auto cell = std::as_const(world_).at(column);
        if (raise) { cell.setRawHeight((targetHeight - MinY) * 256, lowestY(world_), highestY(world_)); }
        if (theme) {
            const auto prior = cell.terrain;
            if (applyTheme) { applyTheme(column, cell); }
            else { cell.terrain = themedTerrain(cell.height, world_.seaLevel); }
            if (cell.terrain == Terrain::Count) { cell.terrain = prior; }
        } else if (!raise || mode == FillMode::RaiseAndPaint) {
            paintPixel(column, cell, brush_, !raise && inverted_, dirty);
        }
        changeCell(column, cell, dirty);
    }
    if (!dirty.isEmpty()) {
        strokeBounds_ |= dirty;
        emit changed(dirty);
    }
}

void Document::changeGroundCover(const QString &id, QPoint point, bool painted, QRect &dirty) {
    auto *paint = world_.bitLayerPaint(id);
    if (!paint || world_.hasBitLayer(id, point) == painted) { return; }
    if (!originalGroundCover_.contains(id)) { originalGroundCover_.insert(id, *paint); }
    if (paint->isEmpty()) { paint->resize(world_.cells.size()); }
    paint->setBit(world_.index(point), painted);
    dirty |= QRect(point, QSize(1, 1));
}

void Document::changeUndergroundPockets(const QString &id, QPoint point, quint8 value, QRect &dirty) {
    const auto *paint = world_.nibbleLayerPaint(id);
    if (!paint || world_.nibbleIntensity(id, point) == value) { return; }
    if (!originalUndergroundPockets_.contains(id)) { originalUndergroundPockets_.insert(id, *paint); }
    world_.setNibbleIntensity(id, point, value);
    dirty |= QRect(point, QSize(1, 1));
}

void Document::changeCombinedLayer(const QString &id, QPoint point, quint8 value, QRect &dirty) {
    auto layer = world_.combinedLayers.find(id);
    if (layer == world_.combinedLayers.end() || layer->intensityAt(point) == value) { return; }
    if (!originalCombinedLayers_.contains(id)) { originalCombinedLayers_.insert(id, layer->tiles); }
    layer->setIntensityAt(point, value);
    dirty |= QRect(point, QSize(1, 1));
}

void Document::changeCell(QPoint point, const Cell &next, QRect &dirty) {
    const auto index = world_.index(point);
    auto &current = world_.cells[index];
    if (next != current) {
        original_.try_emplace(index, current);
        current = next;
        dirty |= QRect(point, QSize(1, 1));
    }
}

void Document::flood(QPoint point) {
    const auto &source = world_.at(point);
    const int terrain = blockHeight(source);
    const bool wet = source.water > terrain;
    if (inverted_ && !wet) { return; }
    const bool swapType = wet && hasLayer(source, Layer::Lava) != brush_.floodWithLava;
    const int height = std::max(terrain, int(source.water));
    const int desired = height + (inverted_ ? -1 : 1);
    if (!swapType && (desired < lowestY(world_) || desired > highestY(world_))) { return; }
    QRect dirty;
    std::deque<QPoint> pending;
    const auto enqueue = [&](QPoint neighbor) {
        if (!world_.contains(neighbor)) { return; }
        auto next = world_.at(neighbor);
        const int surface = blockHeight(next);
        const bool flooded = next.water > surface;
        if (swapType) {
            if (!flooded || hasLayer(next, Layer::Lava) == brush_.floodWithLava) { return; }
        } else if (inverted_) {
            if (!flooded || next.water <= desired) { return; }
            next.water = desired;
        } else {
            if (surface >= desired || next.water >= desired) { return; }
            next.water = desired;
        }
        if (brush_.floodWithLava) { next.layers |= quint8(Layer::Lava); }
        else { next.layers &= ~quint8(Layer::Lava); }
        changeCell(neighbor, next, dirty);
        pending.push_back(neighbor);
    };
    enqueue(point);
    while (!pending.empty()) {
        const auto current = pending.front();
        pending.pop_front();
        for (auto delta : {QPoint(1, 0), QPoint(-1, 0), QPoint(0, 1), QPoint(0, -1)}) { enqueue(current + delta); }
    }
    if (!dirty.isEmpty()) {
        strokeBounds_ |= dirty;
        emit changed(dirty);
    }
}

void Document::paintRiver(QPoint center) {
    if (riverDepth_ < 0) { return; }
    const int reach = brushReach(brush_);
    const auto area = QRect(center - QPoint(reach, reach), QSize(reach * 2 + 1, reach * 2 + 1))
        .intersected(world_.bounds);
    const auto strengthAt = [&](QPoint column) {
        const auto delta = column - center;
        return filterStrength(column, brushStrength(brush_, delta.x(), delta.y()));
    };
    constexpr float floodThreshold = 0.25f;
    constexpr std::array neighbors{QPoint(-1, 0), QPoint(0, -1), QPoint(1, 0), QPoint(0, 1)};
    for (int x = area.left(); x <= area.right(); ++x) {
        for (int z = area.top(); z <= area.bottom(); ++z) {
            const QPoint point(x, z);
            if (!world_.contains(point) || strengthAt(point) > floodThreshold) { continue; }
            const auto &cell = std::as_const(world_).at(point);
            const int height = blockHeight(cell);
            if (cell.water < height && height < riverLevel_ &&
                std::any_of(neighbors.cbegin(), neighbors.cend(), [&](QPoint delta) {
                    return strengthAt(point + delta) > floodThreshold;
                })) {
                riverLevel_ = qint16(height);
            }
        }
    }

    QRect dirty;
    for (int x = area.left(); x <= area.right(); ++x) {
        for (int z = area.top(); z <= area.bottom(); ++z) {
            const QPoint point(x, z);
            const float strength = strengthAt(point);
            if (!(strength > 0)) { continue; }
            auto cell = std::as_const(world_).at(point);
            const bool flooded = strength > floodThreshold;
            constexpr double twoPi = 2 * std::numbers::pi;
            constexpr double halfPi = std::numbers::pi / 2;
            const float maximumHeight = flooded ? riverLevel_ - strength / 0.75f * riverDepth_
                : riverLevel_ + float(std::tan(-strength * twoPi + halfPi) / twoPi);
            if (cell.height > maximumHeight) {
                const int minimum = world_.heightMapBase;
                const int raw = int((std::max(float(minimum), maximumHeight) - minimum) * 256);
                cell.setRawHeight(raw + (minimum - MinY) * 256);
            }
            if (flooded) {
                cell.water = riverLevel_;
                if (riverLava_) { cell.layers |= quint8(Layer::Lava); }
                else { cell.layers &= ~quint8(Layer::Lava); }
            }
            if (!riverLava_ && (flooded || (maximumHeight - riverLevel_) < 2)) { cell.terrain = Terrain::Beach; }
            changeCell(point, cell, dirty);
        }
    }
    if (!dirty.isEmpty()) {
        strokeBounds_ |= dirty;
        emit changed(dirty);
    }
}

void Document::erode(QPoint center) {
    const int radius = brush_.radius;
    const float level = brush_.strength / 100.0f;
    constexpr float Diagonal = 1.4142135623730950488f;
    const auto raw = [this](QPoint point) {
        return world_.contains(point) ? world_.at(point).rawHeight() : std::numeric_limits<qint32>::min();
    };
    QRect dirty;
    const int reach = brushReach(brush_);
    for (int x = center.x() - reach; x <= center.x() + reach; ++x) {
        for (int z = center.y() - reach; z <= center.y() + reach; ++z) {
            const QPoint point(x, z);
            const auto occupied = world_.contains(point);
            float strength = brushStrength(brush_, x - center.x(), z - center.y()) * level;
            if (occupied) { strength = filterStrength(point, strength); }
            if (strength != 1 && erosionRandom_.nextFloat() >= strength) { continue; }
            const int dx = erosionRandom_.nextBoolean() ? -1 : 1;
            const int dz = erosionRandom_.nextBoolean() ? -1 : 1;
            qint32 lowest = std::numeric_limits<qint32>::max();
            QPoint direction;
            for (int ix = -dx; ix != 2 * dx; ix += dx) {
                for (int iz = -dz; iz != 2 * dz; iz += dz) {
                    const auto candidate = raw(point + QPoint(ix, iz));
                    if (candidate < lowest) { lowest = candidate; direction = {ix, iz}; }
                }
            }
            if (direction.isNull()) { continue; }
            const auto current = raw(point);
            const qint32 difference = qint32(quint32(current) - quint32(lowest));
            const int amount = std::min(int((difference / 2) / ((direction.x() && direction.y()) ? Diagonal : 1)), 64);
            const float scaled = amount / 64.0f;
            const qint32 moved = qint32(std::min(double((scaled * scaled) * 64), double(std::numeric_limits<qint32>::max())));
            if (moved <= 0) { continue; }
            if (occupied) {
                auto lowered = world_.at(point);
                lowered.setRawHeight(qint32(quint32(current) - quint32(moved)));
                changeCell(point, lowered, dirty);
            }
            if (world_.contains(point + direction)) {
                auto raised = world_.at(point + direction);
                raised.setRawHeight(qint32(quint32(lowest) + quint32(moved)));
                changeCell(point + direction, raised, dirty);
            }
        }
    }
    if (!dirty.isEmpty()) {
        strokeBounds_ |= dirty;
        emit changed(dirty);
    }
}

void Document::raisePyramid(QPoint center, bool rotated) {
    if (!world_.contains(center)) { return; }
    auto summit = world_.at(center);
    float height = summit.height;
    if (height < highestY(world_) - 0.5f) { summit.setRawHeight(summit.rawHeight() + 256, lowestY(world_), highestY(world_)); }
    summit.terrain = Terrain::Sandstone;
    QRect dirty;
    changeCell(center, summit, dirty);
    const auto raise = [&](QPoint location) {
        // Missing columns are lower than a ring in the original algorithm and do not get written.
        if (!world_.contains(location)) { return true; }
        auto cell = world_.at(location);
        if (cell.height >= height) { return false; }
        cell.setRawHeight(qint32((height - MinY) * 256), lowestY(world_), highestY(world_));
        cell.terrain = Terrain::Sandstone;
        changeCell(location, cell, dirty);
        return true;
    };
    for (int ring = 1; ring < highestY(world_) - lowestY(world_) + 1; ++ring, --height) {
        bool raised = false;
        if (rotated) {
            for (int i = 0; i < ring; ++i) {
                raised |= raise(center + QPoint(-ring + i, -i));
                raised |= raise(center + QPoint(i, -ring + i));
                raised |= raise(center + QPoint(ring - i, i));
                raised |= raise(center + QPoint(-i, ring - i));
            }
        } else {
            for (int i = -ring; i <= ring; ++i) {
                raised |= raise(center + QPoint(i, -ring));
                raised |= raise(center + QPoint(i, ring));
            }
            for (int i = -ring + 1; i < ring; ++i) {
                raised |= raise(center + QPoint(-ring, i));
                raised |= raise(center + QPoint(ring, i));
            }
        }
        if (!raised) { break; }
    }
    if (!dirty.isEmpty()) {
        strokeBounds_ |= dirty;
        emit changed(dirty);
    }
}

bool Document::discretePaint() const {
    if (brush_.tool == Tool::Paint || brush_.tool == Tool::Biome) { return true; }
    if (brush_.tool != Tool::Layer || !brush_.undergroundPockets.isEmpty() || !brush_.combinedLayer.isEmpty()) { return false; }
    if (!brush_.groundCover.isEmpty()) { return true; }
    return !intensityField(brush_.layer) && brush_.layer != Layer::ReadOnly && brush_.layer != Layer::Populate;
}

void Document::paintPoint(QPoint center, float dynamicLevel) {
    QRect dirty;
    // TerrainPaint.removePixel applies the dimension's theme, like a themed fill.
    TerrainTheme theme;
    bool themeReady = false;
    const auto paintColumn = [&](QPoint column) {
        if (!world_.contains(column)) { return; }
        auto next = world_.at(column);
        if (brush_.tool == Tool::Paint && inverted_) {
            if (!std::exchange(themeReady, true)) {
                if (!legacySource_.isEmpty()) { theme = legacyFactoryTheme(legacySource_, active_, world_); }
                if (!theme) { theme = upstreamTheme(world_); }
            }
            const auto prior = next.terrain;
            if (theme) { theme(column, next); }
            else { next.terrain = themedTerrain(next.height, world_.seaLevel); }
            if (next.terrain == Terrain::Count) { next.terrain = prior; }
        } else if (brush_.tool == Tool::Biome && inverted_) {
            next.biome = Biome::Plains;
            next.biomeExplicit = false;
        } else if (!brush_.groundCover.isEmpty()) {
            changeGroundCover(brush_.groundCover, column, !inverted_, dirty);
            return;
        } else if (brush_.tool == Tool::Layer && brush_.layer != Layer::Annotations) {
            const auto mask = static_cast<quint8>(brush_.layer);
            next.layers = inverted_ ? next.layers & ~mask : next.layers | mask;
        } else {
            paintPixel(column, next, brush_, inverted_, dirty);
        }
        changeCell(column, next, dirty);
    };
    const int radius = brush_.radius;
    if (radius == 0) {
        paintColumn(center);
    } else {
        const float level = brush_.strength / 100.0f;
        const bool dither = !brush_.pencil;
        const int reach = brushReach(brush_);
        for (int y = center.y() - reach; y <= center.y() + reach; ++y) {
            for (int x = center.x() - reach; x <= center.x() + reach; ++x) {
                const QPoint column(x, y);
                const float full = brushStrength(brush_, x - center.x(), y - center.y());
                bool paint;
                if (!dither) {
                    paint = dynamicLevel * filterStrength(column, full) > 0.75f;
                } else {
                    // Applying dithers with the brush level, removing with the full strength.
                    const float strength = dynamicLevel * (inverted_ ? filterStrength(column, full) : filterStrength(column, full * level));
                    paint = strength > 0.95f || paintRandom_.nextDouble() < strength;
                }
                if (paint) { paintColumn(column); }
            }
        }
    }
    if (!dirty.isEmpty()) {
        strokeBounds_ |= dirty;
        emit changed(dirty);
    }
}

void Document::paintLine(QPoint from, QPoint to) {
    int x1 = from.x(), y1 = from.y(), x2 = to.x(), y2 = to.y();
    const int dx = std::abs(x2 - x1), dy = std::abs(y2 - y1);
    // Math.round(float).
    const auto round = [](float value) { return int(std::floor(value + 0.5f)); };
    if (dx < dy) {
        if (y2 < y1) { std::swap(x1, x2); std::swap(y1, y2); }
        float x = x1 - 0.5f;
        const float step = float(x2 - x1) / dy;
        for (int y = y1; y <= y2; ++y) {
            paintPoint({round(x), y}, 1);
            x += step;
        }
    } else {
        if (x2 < x1) { std::swap(x1, x2); std::swap(y1, y2); }
        float y = y1 - 0.5f;
        const float step = float(y2 - y1) / dx;
        for (int x = x1; x <= x2; ++x) {
            paintPoint({x, round(y)}, 1);
            y += step;
        }
    }
}

void Document::applyStamp(QPointF point) {
    if (discretePaint()) { paintPoint(point.toPoint(), pressure_); return; }
    if (brush_.tool == Tool::River) { paintRiver(point.toPoint()); return; }
    if (brush_.tool == Tool::Erode) { erode(point.toPoint()); return; }
    if (brush_.tool == Tool::Pyramid || brush_.tool == Tool::RotatedPyramid) {
        raisePyramid(point.toPoint(), brush_.tool == Tool::RotatedPyramid);
        return;
    }
    const int radius = brush_.radius;
    const bool timed = usesTimedBrush(brush_.tool);
    const bool pockets = brush_.tool == Tool::Layer && !brush_.undergroundPockets.isEmpty();
    const bool combined = brush_.tool == Tool::Layer && !brush_.combinedLayer.isEmpty();
    const auto combinedLayer = combined ? world_.combinedLayers.find(brush_.combinedLayer) : QMap<QString, CombinedLayer>::iterator{};
    if ((pockets && !world_.nibbleLayerPaint(brush_.undergroundPockets)) || (combined && combinedLayer == world_.combinedLayers.end())) { return; }
    const bool builtInLayer = brush_.tool == Tool::Layer && brush_.groundCover.isEmpty() && !pockets && !combined;
    const auto intensity = builtInLayer ? intensityField(brush_.layer) : IntensityField{};
    const bool chunkLayer = builtInLayer && (brush_.layer == Layer::ReadOnly || brush_.layer == Layer::Populate);
    if (timed || intensity || pockets || combined || chunkLayer) { point = point.toPoint(); }
    const int reach = brushReach(brush_);
    const QRect area = QRect(point.toPoint() - QPoint(reach, reach), QSize(reach * 2 + 1, reach * 2 + 1))
        .intersected(world_.bounds);
    if (area.isEmpty()) { return; }
    const QRect sample = area.adjusted(-5, -5, 5, 5).intersected(world_.bounds);
    const auto samples = brush_.tool == Tool::Smooth
        ? std::optional<HeightSamples>(std::in_place, world_, sample) : std::nullopt;
    const float level = brush_.strength / 100.0f;
    const float dynamicLevel = pressure_ * level * 2;
    const float heightAdjustment = float(double(dynamicLevel) * dynamicLevel);
    const auto center = point.toPoint();
    const bool oneTile = ((center.x() - reach) >> 7) == ((center.x() + reach) >> 7) &&
                         ((center.y() - reach) >> 7) == ((center.y() + reach) >> 7);
    // The dimension's build limits; a brush range left at the native default range covers them.
    const int bottom = lowestY(world_), top = highestY(world_);
    const int brushMin = brush_.minHeight == MinY ? bottom : brush_.minHeight, brushMax = brush_.maxHeight == MaxY ? top : brush_.maxHeight;
    const float peak = world_.contains(center) ? world_.at(center).height - bottom : 0;
    const float peakHeight = std::clamp(peak + (inverted_ ? -heightAdjustment : heightAdjustment), 0.0f, float(top - bottom));
    const auto minimum = float(brush_.outsideElevation ? brushMax : brushMin);
    const auto maximum = float(brush_.outsideElevation ? brushMin : brushMax);
    static const PerlinNoise mountainNoise(67);
    constexpr float MountainBlobSize = 32.771f;
    QRect dirty;
    for (int x = area.left(); x <= area.right(); ++x) {
        for (int z = area.top(); z <= area.bottom(); ++z) {
            const double dx = std::abs(x - point.x());
            const double dz = std::abs(z - point.y());
            const double distance = (isSquareBrush(brush_.shape) ? std::max(dx, dz) : std::hypot(dx, dz)) / radius;
            if (!timed && distance > 1 && brush_.rotation % 90 == 0) { continue; }
            const auto &current = world_.at({x, z});
            if (!current.present) { continue; }
            auto next = current;
            if (brush_.tool == Tool::Select) {
                const double size = radius + 0.5;
                const QPoint offset = QPoint(x, z) - center;
                const double dx = offset.x() - 0.5, dz = offset.y() - 0.5;
                if (isSquareBrush(brush_.shape) || dx * dx + dz * dz < size * size) {
                    next.selected = !inverted_;
                    changeCell({x, z}, next, dirty);
                }
                continue;
            }
            const float strength = !timed && !intensity && !pockets && !combined && !chunkLayer && brush_.shape == BrushShape::Soft &&
                    brush_.rotation % 360 == 0 ? 1 - distance * distance
                : brushStrength(brush_, x - center.x(), z - center.y());
            const float weight = filterStrength({x, z}, strength);
            if (!(weight > 0)) { continue; }
            const float amount = pressure_ * (weight * level);
            switch (brush_.tool) {
                case Tool::Raise:
                case Tool::Lower: {
                    const bool lower = (brush_.tool == Tool::Lower) != inverted_;
                    const float target = lower ? std::max(current.height - heightAdjustment, minimum)
                                               : std::min(current.height + heightAdjustment, maximum);
                    const float height = weight * target + (1 - weight) * current.height;
                    if (lower ? height < current.height : height > current.height) { next.height = height; }
                    break;
                }
                case Tool::Ridge: {
                    const float allowed = (0.5f - std::abs(weight - 0.5f)) / 5;
                    const float noise = mountainNoise.sample(x / MountainBlobSize, z / MountainBlobSize);
                    const float noisyWeight = std::clamp(weight + noise * allowed * weight, 0.0f, 1.0f);
                    const float MaxRange = float(top - bottom);
                    const float height = (inverted_ ? std::max(MaxRange - (MaxRange - peakHeight) * noisyWeight, 0.0f)
                                                     : std::min(peakHeight * noisyWeight, MaxRange)) + float(bottom);
                    if (inverted_ ? height < current.height : height > current.height) { next.height = height; }
                    break;
                }
                case Tool::Flatten: {
                    const float height = amount * flattenHeight_ + (1 - amount) * current.height;
                    if (brush_.flattenMode == FlattenMode::Both ||
                        (brush_.flattenMode == FlattenMode::RaiseOnly && height > current.height) ||
                        (brush_.flattenMode == FlattenMode::LowerOnly && height < current.height)) { next.height = height; }
                    break;
                }
                case Tool::Smooth: {
                    const float target = samples->average({x, z}, current.height);
                    next.height = amount * target + (1 - amount) * current.height;
                    break;
                }
                case Tool::Paint:
                case Tool::Biome:
                case Tool::Layer: {
                    if (brush_.tool == Tool::Layer && !brush_.groundCover.isEmpty()) {
                        if (amount >= 0.99f || locationHash(x, z, world_.seed) / 4294967296.0 < amount * 1.55f) {
                            changeGroundCover(brush_.groundCover, {x, z}, !inverted_, dirty);
                        }
                        break;
                    }
                    if (intensity || pockets || combined) {
                        const QPoint column(x, z);
                        quint8 value;
                        if (pockets) { value = world_.nibbleIntensity(brush_.undergroundPockets, column); }
                        else if (combined) { value = combinedLayer->intensityAt(column); }
                        else { value = intensity(current); }
                        int changed = value;
                        if (inverted_ && pressure_ > 0) {
                            const float scaled = (pressure_ * weight) * 14;
                            const int removal = oneTile ? int(std::floor(double(scaled) + 0.5)) : int(scaled);
                            changed = std::min(int(value), 14 - removal);
                        } else if (amount > 0) {
                            const int target = 1 + int(std::floor(double(amount * 14) + 0.5));
                            changed = std::max(int(value), target);
                        }
                        if (pockets) { changeUndergroundPockets(brush_.undergroundPockets, column, changed, dirty); }
                        else if (combined) { changeCombinedLayer(brush_.combinedLayer, column, changed, dirty); }
                        else { intensity(next) = changed; }
                        break;
                    }
                    if (chunkLayer) {
                        bool Cell::*bit = brush_.layer == Layer::Populate ? &Cell::populate : &Cell::readOnly;
                        if (pressure_ * weight > 0.75f && world_.at({x, z}).*bit == inverted_) {
                            const auto chunk = QRect(x & ~15, z & ~15, 16, 16).intersected(world_.bounds);
                            for (int mz = chunk.top(); mz <= chunk.bottom(); ++mz) {
                                for (int mx = chunk.left(); mx <= chunk.right(); ++mx) {
                                    auto cell = world_.at({mx, mz});
                                    cell.*bit = !inverted_;
                                    changeCell({mx, mz}, cell, dirty);
                                }
                            }
                        }
                        continue;
                    }
                    if (amount < 0.99f && (locationHash(x, z, world_.seed) / 4294967296.0 >= amount * 1.55f)) { break; }
                    if (brush_.tool == Tool::Paint) {
                        next.terrain = inverted_ ? themedTerrain(next.height, world_.seaLevel) : brush_.terrain;
                    } else if (brush_.tool == Tool::Biome) {
                        next.biome = inverted_ ? Biome::Plains : brush_.biome;
                        next.biomeExplicit = !inverted_;
                    } else if (brush_.layer == Layer::Annotations) {
                        next.annotation = inverted_ ? 0 : std::clamp<quint8>(brush_.annotation, 1, 15);
                    } else {
                        const auto mask = static_cast<quint8>(brush_.layer);
                        next.layers = inverted_ ? next.layers & ~mask : next.layers | mask;
                    }
                    break;
                }
                case Tool::Drain:
                    if (inverted_) {
                        if (world_.seaLevel != -1) {
                            next.water = world_.seaLevel;
                            next.layers &= ~quint8(Layer::Lava);
                        }
                    } else { next.water = MinY; }
                    break;
                case Tool::Select:
                case Tool::River:
                case Tool::Erode:
                case Tool::Flood:
                case Tool::Pick:
                case Tool::Spawn:
                case Tool::Pan:
                case Tool::Pyramid:
                case Tool::RotatedPyramid: break;
            }
            if (next.height != current.height) {
                next.height = quantizedHeight(next.height, bottom, top);
                next.rawHeightOverride = Cell::NoRawOverride;
            }
            changeCell({x, z}, next, dirty);
        }
    }
    if (!dirty.isEmpty()) {
        strokeBounds_ |= dirty;
        emit changed(dirty);
    }
}

float Document::filterStrength(QPoint point, float strength) const {
    if (!(strength > 0) || !world_.contains(point)) { return 0; }
    const auto &cell = world_.at(point);
    if (brush_.selection != SelectionFilter::Anywhere &&
        cell.selected != (brush_.selection == SelectionFilter::Inside)) { return 0; }
    const int height = blockHeight(cell);
    if ((brush_.onlyLand && height < cell.water) || matches(world_, cell, point, brush_.exceptOn) ||
        (!std::holds_alternative<std::monostate>(brush_.onlyOn) && !matches(world_, cell, point, brush_.onlyOn))) { return 0; }
    int distance = 0;
    if (brush_.outsideElevation) {
        if (height > brush_.minHeight && height < brush_.maxHeight) { distance = std::min(height - brush_.minHeight, brush_.maxHeight - height); }
    } else {
        distance = std::max({0, brush_.minHeight - height, height - brush_.maxHeight});
    }
    if (distance > 0) { return brush_.featherElevation ? std::max((1 - distance / 4.0f) * strength, 0.0f) : 0.0f; }
    if (brush_.slopeDegrees >= 0) {
        const auto elevation = [&](QPoint offset) {
            const auto location = point + offset;
            return world_.contains(location) ? world_.at(location).height : -std::numeric_limits<float>::max();
        };
        const auto incline = [&](QPoint offset, float length) { return std::abs(elevation(offset) - elevation(-offset)) / length; };
        constexpr float diagonal = 2.82842712474619f;
        const auto slope = std::max({incline({1, 0}, 2), incline({0, 1}, 2), incline({1, 1}, diagonal), incline({1, -1}, diagonal)});
        const auto threshold = float(std::tan(brush_.slopeDegrees / (180 / std::numbers::pi)));
        if (brush_.slopeAbove ? slope < threshold : slope > threshold) { return 0; }
    }
    return strength;
}

World readHeightMap(const QString &path, QString name, int minY, int maxY, int seaLevel) {
    QImageReader reader(path);
    const QSize size = reader.size();
    require(size.width() >= MinExtent && size.width() <= MaxExtent && size.height() >= MinExtent &&
            size.height() <= MaxExtent, "Height maps must be readable images with 16 to 4096 pixels per side.");
    require(minY >= MinY && maxY <= MaxY && minY < maxY && seaLevel >= MinY && seaLevel <= MaxY,
            "Invalid height-map elevation range.");
    auto image = reader.read();
    require(!image.isNull(), reader.errorString());
    image = image.convertToFormat(QImage::Format_Grayscale16);
    const QRect bounds(0, 0, image.width(), image.height());
    World world{std::move(name), 0, seaLevel, bounds, bounds.center(), {}};
    world.cells.resize(qsizetype(bounds.width()) * bounds.height());
    int nearestLand = std::numeric_limits<int>::max();
    for (int z = 0; z < image.height(); ++z) {
        const auto *pixels = reinterpret_cast<const quint16 *>(image.constScanLine(z));
        for (int x = 0; x < image.width(); ++x) {
            auto &cell = world.at({x, z});
            cell.height = quantizedHeight(std::lerp(float(minY), float(maxY), pixels[x] / 65535.0f));
            cell.water = seaLevel;
            cell.terrain = themedTerrain(cell.height, seaLevel);
            cell.biome = cell.height < seaLevel ? Biome::Ocean : Biome::Plains;
            const int distance = (QPoint(x, z) - bounds.center()).manhattanLength();
            if (distance < nearestLand && cell.height > cell.water) {
                nearestLand = distance;
                world.spawn = {x, z};
            }
        }
    }
    return world;
}

void writeHeightMap(const World &world, const QString &path) {
    QImage image(world.bounds.size(), QImage::Format_Grayscale16);
    require(!image.isNull(), "Could not allocate the height-map image.");
    for (int z = 0; z < image.height(); ++z) {
        auto *pixels = reinterpret_cast<quint16 *>(image.scanLine(z));
        for (int x = 0; x < image.width(); ++x) {
            const auto &cell = world.at(world.bounds.topLeft() + QPoint(x, z));
            pixels[x] = std::lround((cell.present ? cell.height - MinY : 0) * (65535.0 / (MaxY - MinY)));
        }
    }
    QSaveFile file(path);
    require(file.open(QIODevice::WriteOnly), file.errorString());
    QImageWriter writer(&file, "png");
    require(writer.write(image), writer.errorString());
    require(file.commit(), file.errorString());
}

bool CaveLayerSettings::Patch::valid() const {
    return elevations.bottom <= elevations.top && noise.range >= 0 && noise.range <= std::numeric_limits<int>::max() / 2 &&
           noise.roughness >= 0 && noise.roughness <= 9 && std::isfinite(noise.scale) && noise.scale / 5.f > 0;
}

static void writeCombinedLayers(const World &world, QDataStream &stream) {
    const auto writeText = [&](const QString &value) {
        const auto bytes = value.toUtf8();
        require(bytes.size() <= 32768, "Combined Layer text exceeds the supported size.");
        stream << quint16(bytes.size());
        require(stream.writeRawData(bytes.constData(), bytes.size()) == bytes.size(), "Could not write Combined Layer text.");
    };
    require(world.combinedLayers.size() <= 4096 && world.combinedTileOrder.size() <= 1089, "Too many Combined Layers or tiles.");
    stream << quint16(world.combinedLayers.size()) << quint16(world.combinedTileOrder.size());
    for (const auto origin : world.combinedTileOrder) { stream << origin; }
    for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
        const auto &layer = it.value();
        writeText(it.key());
        writeText(layer.name);
        writeText(layer.description);
        writeText(layer.palette);
        writeText(layer.terrain);
        const quint8 flags = quint8(layer.exportLayer) | (quint8(layer.applyTerrainAndBiome) << 1) | (quint8(layer.hidden) << 2);
        require(layer.components.size() <= 4096 && layer.tiles.size() <= 1089, "A Combined Layer contains too many components or tiles.");
        stream << qint32(layer.biome) << quint32(layer.color) << double(layer.opacity) << flags
               << quint16(layer.components.size()) << quint16(layer.tiles.size());
        for (const auto &component : layer.components) {
            writeText(component.id);
            stream << double(component.factor) << quint8(component.size);
        }
        auto origins = layer.tiles.keys();
        std::sort(origins.begin(), origins.end(), [](QPoint a, QPoint b) { return std::pair(a.y(), a.x()) < std::pair(b.y(), b.x()); });
        for (const auto origin : origins) {
            const auto &paint = *layer.tiles.constFind(origin);
            require(paint.size() == WorldTileSize * WorldTileSize / 2, "A Combined Layer has an invalid paint buffer.");
            stream << origin;
            require(stream.writeRawData(paint.constData(), paint.size()) == paint.size(), "Could not write Combined Layer paint.");
        }
    }
}

static void writePlantLayers(const World &world, QDataStream &stream) {
    const auto writeBytes = [&](const QByteArray &bytes) {
        require(bytes.size() <= 16 * 1024 * 1024, "Plant layer data exceeds the supported size.");
        stream << quint32(bytes.size());
        require(stream.writeRawData(bytes.constData(), bytes.size()) == bytes.size(), "Could not write a Plants layer.");
    };
    require(world.plantLayers.size() <= 1024, "Too many Plants layers.");
    stream << quint16(world.plantLayers.size());
    for (auto it = world.plantLayers.cbegin(); it != world.plantLayers.cend(); ++it) {
        const auto &layer = it.value();
        for (const auto *text : {&it.key(), &layer.name, &layer.description, &layer.palette}) { writeBytes(text->toUtf8()); }
        const quint8 flags = quint8(layer.hidden) | (quint8(layer.exportLayer) << 1) | (quint8(layer.discrete) << 2) |
            (quint8(layer.generateFarmland) << 3) | (quint8(layer.onlyOnValidBlocks) << 4) | (quint8(layer.palette.isNull()) << 5) |
            (quint8(layer.annotation) << 6);
        stream << qint32(layer.exportIndex.value_or(-1)) << qint32(layer.paletteIndex.value_or(-1)) << quint32(layer.color)
               << double(layer.opacity) << qint32(layer.biome) << flags << quint16(layer.plants.size());
        for (const auto &plant : layer.plants) {
            stream << quint8(plant.has_value());
            if (plant) { stream << qint32(plant->occurrence) << qint32(plant->growthFrom) << qint32(plant->growthTo); }
        }
        writeBytes(layer.icon);
        writeBytes(layer.pattern);
        QByteArray paint;
        if (!layer.painted.isEmpty()) { paint = QByteArray(layer.painted.bits(), (layer.painted.size() + 7) / 8); }
        writeBytes(paint);
    }
}

static void readPlantLayers(World &world, QDataStream &stream, QIODevice &file, qint64 end) {
    const auto readBytes = [&] {
        quint32 length;
        stream >> length;
        require(stream.status() == QDataStream::Ok && length <= 16 * 1024 * 1024 && length < end - file.pos(), "Invalid Plants layer data.");
        const auto bytes = file.read(length);
        require(bytes.size() == qsizetype(length), "Incomplete Plants layer data.");
        return bytes;
    };
    quint16 count;
    stream >> count;
    require(stream.status() == QDataStream::Ok && count <= 1024, "Invalid Plants layer count.");
    for (int i = 0; i < count; ++i) {
        const auto id = QString::fromUtf8(readBytes());
        require(!id.isEmpty() && !world.hasCustomLayer(id), "Invalid Plants layer identity.");
        PlantLayer layer;
        layer.name = QString::fromUtf8(readBytes());
        layer.description = QString::fromUtf8(readBytes());
        layer.palette = QString::fromUtf8(readBytes());
        qint32 exportIndex, paletteIndex, biome;
        quint32 color;
        double opacity;
        quint8 flags;
        quint16 plants;
        stream >> exportIndex >> paletteIndex >> color >> opacity >> biome >> flags >> plants;
        require(stream.status() == QDataStream::Ok && plants <= 1024 && std::isfinite(opacity), "Invalid Plants layer settings.");
        if (exportIndex >= 0) { layer.exportIndex = exportIndex; }
        if (paletteIndex >= 0) { layer.paletteIndex = paletteIndex; }
        if (flags & 32) { layer.palette = QString(); }
        layer.color = color;
        layer.opacity = float(opacity);
        layer.biome = biome;
        layer.hidden = flags & 1;
        layer.exportLayer = flags & 2;
        layer.discrete = flags & 4;
        layer.generateFarmland = flags & 8;
        layer.onlyOnValidBlocks = flags & 16;
        layer.annotation = flags & 64;
        if (layer.annotation) { layer.exportLayer = false; }
        for (int j = 0; j < plants; ++j) {
            quint8 present;
            stream >> present;
            if (!present) { layer.plants.push_back(std::nullopt); continue; }
            qint32 occurrence, from, to;
            stream >> occurrence >> from >> to;
            layer.plants.push_back(PlantSetting{occurrence, from, to});
        }
        require(stream.status() == QDataStream::Ok, "Invalid Plants layer settings.");
        layer.icon = readBytes();
        layer.pattern = readBytes();
        const auto paint = readBytes();
        const auto cells = qsizetype(world.bounds.width()) * world.bounds.height();
        if (!paint.isEmpty()) {
            require(paint.size() == (cells + 7) / 8, "Invalid Plants layer paint.");
            layer.painted = QBitArray::fromBits(paint.constData(), cells);
        }
        world.plantLayers.insert(id, std::move(layer));
    }
}

static void readCombinedLayers(World &world, QDataStream &stream, QIODevice &file, qint64 end) {
    const auto readText = [&] {
        quint16 length;
        stream >> length;
        require(stream.status() == QDataStream::Ok && length <= 32768 && length < end - file.pos(), "Invalid Combined Layer text.");
        const auto bytes = file.read(length);
        require(bytes.size() == length, "Incomplete Combined Layer text.");
        return QString::fromUtf8(bytes);
    };
    const auto readOrigin = [&] {
        QPoint origin;
        stream >> origin;
        require(stream.status() == QDataStream::Ok && origin.x() % WorldTileSize == 0 && origin.y() % WorldTileSize == 0 &&
                qint64(origin.x()) >= qint64(world.bounds.left()) - WorldTileSize + 1 && origin.x() <= world.bounds.right() &&
                qint64(origin.y()) >= qint64(world.bounds.top()) - WorldTileSize + 1 && origin.y() <= world.bounds.bottom(),
                "A Combined Layer tile is outside the dimension.");
        return origin;
    };
    quint16 layers, origins;
    stream >> layers >> origins;
    require(stream.status() == QDataStream::Ok && layers <= 4096 && origins <= 1089, "Invalid Combined Layer counts.");
    QSet<QPoint> used;
    for (int i = 0; i < origins; ++i) {
        const auto origin = readOrigin();
        require(!used.contains(origin), "Duplicate Combined Layer tile.");
        used.insert(origin);
        world.combinedTileOrder.push_back(origin);
    }
    for (int i = 0; i < layers; ++i) {
        const auto id = readText();
        require(!id.isEmpty() && !world.combinedLayers.contains(id), "Invalid Combined Layer identity.");
        CombinedLayer layer;
        layer.name = readText();
        layer.description = readText();
        layer.palette = readText();
        layer.terrain = readText();
        double opacity;
        quint8 flags;
        quint16 components, tiles;
        stream >> layer.biome >> layer.color >> opacity >> flags >> components >> tiles;
        require(stream.status() == QDataStream::Ok && opacity >= 0 && opacity <= 1 && flags <= 7 && components <= 4096 && tiles <= 1089,
                "Invalid Combined Layer metadata.");
        layer.opacity = float(opacity);
        layer.exportLayer = flags & 1;
        layer.applyTerrainAndBiome = flags & 2;
        layer.hidden = flags & 4;
        for (int component = 0; component < components; ++component) {
            const auto componentId = readText();
            double factor;
            quint8 size;
            stream >> factor >> size;
            require(stream.status() == QDataStream::Ok && !componentId.isEmpty() && std::isfinite(float(factor)) &&
                    size <= quint8(CombinedLayer::Component::Size::ChunkBit),
                    "Invalid Combined Layer component.");
            layer.components.push_back({componentId, float(factor), CombinedLayer::Component::Size(size)});
        }
        for (int tile = 0; tile < tiles; ++tile) {
            const auto origin = readOrigin();
            constexpr int length = WorldTileSize * WorldTileSize / 2;
            require(!layer.tiles.contains(origin) && length < end - file.pos(), "Invalid Combined Layer paint.");
            auto paint = file.read(length);
            require(paint.size() == length, "Incomplete Combined Layer paint.");
            layer.tiles.insert(origin, std::move(paint));
        }
        world.combinedLayers.insert(id, std::move(layer));
    }
}

static void writeWorld(const World &world, QIODevice &file) {
    validateBounds(world.bounds);
    const auto title = world.name.toUtf8();
    require(title.size() <= 4096, "Project name is too long.");
    const std::array caves{&world.cavernSettings, &world.chasmSettings, &world.caveSettings};
    const bool lushPatches = std::any_of(caves.cbegin(), caves.cend(), [](const auto *settings) {
        return *settings && settings->value().lush.has_value();
    });
    const bool cavePatches = lushPatches || std::any_of(caves.cbegin(), caves.cend(), [](const auto *settings) {
        return *settings && settings->value().dripstone.has_value();
    });
    // Version 26 adds the remaining WorldPainter terrains and the mushroom fields biome, with new "none" markers.
    const auto newTerrain = [](Terrain terrain) { return terrain >= Terrain::CustomEnd; };
    const bool extended = std::any_of(world.cells.cbegin(), world.cells.cend(), [&](const auto &cell) {
            return newTerrain(cell.terrain) || cell.biome == Biome::MushroomFields;
        }) || (world.surfaceSettings && ((world.surfaceSettings->subsurface && newTerrain(*world.surfaceSettings->subsurface)) ||
                                         world.surfaceSettings->undergroundBiome == Biome::MushroomFields)) ||
        (world.tileFactory && newTerrain(world.tileFactory->topTerrain)) ||
        std::any_of(world.undergroundPockets.cbegin(), world.undergroundPockets.cend(), [&](const auto &pockets) {
            return pockets.terrain && newTerrain(*pockets.terrain);
        }) ||
        std::any_of(world.customTerrain.cbegin(), world.customTerrain.cend(), [](const auto &material) {
            return material.biome == Biome::MushroomFields;
        });
    // Version 28 stores the intensities of the four tree layers and their settings.
    const bool treeData = std::any_of(world.treeSettings.cbegin(), world.treeSettings.cend(), [](const auto &settings) { return settings.has_value(); }) ||
        std::any_of(world.cells.cbegin(), world.cells.cend(), [](const auto &cell) {
            return std::any_of(cell.forest.cbegin(), cell.forest.cend(), [](quint8 level) { return level != 0; });
        });
    // Version 29 adds Custom Cave/Tunnel layers; from 28 on, cells carry the tree layer intensities.
    // Version 30 adds tile factory transforms (an earlier build also wrote export settings as 30).
    // Version 31 adds the dimension's export settings and the remaining WorldPainter biomes and makes the export settings optional.
    // It also stores the Populate layer (presence bit 32) and the dimension's populate flag.
    const auto newBiome = [](Biome biome) { return biome >= Biome::LegacyCount; };
    // Version 32 adds custom biomes: the Java ids WorldPainter has no biome for, and the dimension's names for them.
    const bool customBiomes = !world.customBiomes.isEmpty() ||
        std::any_of(world.cells.cbegin(), world.cells.cend(), [](const auto &cell) { return isCustomBiome(cell.biome); }) ||
        (world.surfaceSettings && world.surfaceSettings->undergroundBiome && isCustomBiome(*world.surfaceSettings->undergroundBiome));
    const bool allBiomes = customBiomes || world.populate ||
        std::any_of(world.cells.cbegin(), world.cells.cend(), [&](const auto &cell) { return newBiome(cell.biome) || cell.populate; }) ||
        (world.surfaceSettings && world.surfaceSettings->undergroundBiome && newBiome(*world.surfaceSettings->undergroundBiome)) ||
        std::any_of(world.customTerrain.cbegin(), world.customTerrain.cend(), [&](const auto &material) {
            return material.biome && newBiome(*material.biome);
        });
    const bool forests = treeData || !world.tunnelLayers.isEmpty() || world.exportSettings.has_value() || allBiomes ||
        !world.factoryTransforms.isEmpty() || world.maxHeight || !world.stamps.isEmpty();
    const bool annotations = forests || extended || !world.objectLayers.isEmpty() || !world.plantLayers.isEmpty() || !world.combinedLayers.isEmpty() || cavePatches || world.annotationSettings || std::any_of(world.cells.cbegin(), world.cells.cend(), [](const auto &cell) {
        return cell.annotation != 0;
    });
    QByteArray data;
    data.reserve(world.cells.size() * (forests ? ForestCellBytes : annotations ? AnnotatedCellBytes : CellBytes));
    QDataStream cells(&data, QIODevice::WriteOnly);
    cells.setVersion(StreamVersion);
    cells.setFloatingPointPrecision(QDataStream::SinglePrecision);
    for (const auto &cell : world.cells) {
        const quint8 presence = (cell.present ? 1 : cell.hasHiddenHeightSample ? 2 : 0) |
            (cell.biomeExplicit ? 4 : 0) | (cell.selected ? 8 : 0) | (cell.readOnly ? 16 : 0) | (cell.populate ? 32 : 0);
        cells << cell.height << cell.water << quint8(cell.terrain) << quint8(cell.biome) << cell.layers
              << presence << cell.rawHeightOverride << quint8(cell.resourceLevel | (cell.cavernLevel << 4))
              << quint8(cell.chasmLevel | (cell.caveLevel << 4));
        if (annotations) {
            require(cell.annotation <= 15, "An annotation has an invalid colour.");
            cells << cell.annotation;
        }
        if (forests) {
            require(std::all_of(cell.forest.cbegin(), cell.forest.cend(), [](quint8 level) { return level <= 15; }), "A tree layer has an invalid intensity.");
            cells << quint8(cell.forest[0] | (cell.forest[1] << 4)) << quint8(cell.forest[2] | (cell.forest[3] << 4));
        }
    }
    const auto payload = qCompress(data, 5);
    QDataStream stream(&file);
    stream.setVersion(StreamVersion);
    stream.writeRawData(Magic, 8);
    // Store bounded byte lengths so file input never allocates through QDataStream's container deserializers.
    const quint8 anchors = world.surfaceSettings ?
        quint8(world.surfaceSettings->topLayersFollowTerrain) | (quint8(world.surfaceSettings->subsurfaceLayersFollowTerrain) << 1) : 0;
    // Format 30 was written by two branches: tile factory transforms, or export settings; format 32 by two as well:
    // transforms with the format 31 block, or the format 31 block with custom biomes. readWorld tells them apart.
    // The writer uses 30 for transforms alone, 31 for the format 31 block, 32 (custom biomes layout) for custom biomes
    // without transforms, and 33 for transforms followed by the format 32 custom biomes layout.
    const bool needs31 = allBiomes || world.exportSettings.has_value();
    const bool transforms = !world.factoryTransforms.isEmpty();
    // Format 34 adds explicit build limits after the format 33 layout (a transform count that may be zero).
    const quint16 version = !world.stamps.isEmpty() ? 35 : world.maxHeight ? 34 : transforms && (needs31 || customBiomes) ? 33 : transforms ? 30 : customBiomes ? 32 : needs31 ? 31 : !world.tunnelLayers.isEmpty() ? 29 : forests ? 28 : !world.objectLayers.isEmpty() ? 27 : extended ? 26 : !world.plantLayers.isEmpty() ? 25 : !world.combinedLayers.isEmpty() ? 24 : lushPatches ? 23 : cavePatches ? 22 : annotations ? 21 : !world.undergroundPockets.isEmpty() ? 20 : !world.groundCover.isEmpty() ? 19
        : !world.customTerrain.isEmpty() || anchors ? 18 : world.tileFactory ? 17 : 16;
    stream << version << world.seed << qint16(world.seaLevel) << world.bounds << world.spawn << quint16(title.size());
    require(stream.writeRawData(title.constData(), title.size()) == title.size(), file.errorString());
    stream << quint8(world.surfaceSettings.has_value());
    if (world.surfaceSettings) {
        const auto &settings = *world.surfaceSettings;
        require(settings.deposits.size() <= 256, "The project contains too many resource deposits.");
        stream << settings.terrainSeed << qint32(settings.minimumTopDepth) << qint32(settings.topDepthVariation)
               << quint8(settings.coverSteepTerrain) << quint8(settings.bottomless) << settings.resourceMinimum
               << quint16(settings.deposits.size());
        for (const auto &deposit : settings.deposits) {
            const auto material = deposit.material.toUtf8();
            require(!material.isEmpty() && material.size() <= 256, "A resource deposit has an invalid material name.");
            stream << quint16(material.size());
            require(stream.writeRawData(material.constData(), material.size()) == material.size(), file.errorString());
            stream << qint32(deposit.minY) << qint32(deposit.maxY) << qint32(deposit.chance) << deposit.seedOffset;
        }
    }
    stream << qint32(world.heightMapBase);
    for (const auto *settings : {&world.cavernSettings, &world.chasmSettings, &world.caveSettings}) {
        stream << quint8(settings->has_value());
        if (!*settings) { continue; }
        const auto &caverns = settings->value();
        const quint8 flags = quint8(caverns.floodWithLava) | (quint8(caverns.surfaceBreaking) << 1)
                           | (quint8(caverns.leaveWater) << 2) | (quint8(caverns.glassCeiling) << 3);
        stream << qint32(caverns.minimumY) << qint32(caverns.maximumY) << qint32(caverns.waterLevel) << caverns.minimumIntensity << flags;
    }
    stream << qint32(world.ceilingHeight.value_or(std::numeric_limits<qint32>::min()));
    stream << quint8(world.flatFactoryHeight.has_value());
    if (world.flatFactoryHeight) { stream << double(*world.flatFactoryHeight); }
    stream << quint8(world.frostSettings.has_value());
    if (world.frostSettings) {
        stream << quint8(world.frostSettings->mode) << quint8(world.frostSettings->everywhere) << quint8(world.frostSettings->underTrees);
    }
    require(world.overlays.size() <= 256, "The dimension contains too many reference images.");
    stream << quint8(world.showOverlays) << quint16(world.overlays.size());
    for (const auto &overlay : world.overlays) {
        const auto path = overlay.path.toUtf8();
        require(!path.isEmpty() && path.size() <= 32768 && std::isfinite(overlay.scale) && overlay.scale > 0 &&
                std::isfinite(overlay.opacity) && overlay.opacity >= 0 && overlay.opacity <= 1, "Invalid reference image settings.");
        stream << quint16(path.size());
        require(stream.writeRawData(path.constData(), path.size()) == path.size(), file.errorString());
        stream << overlay.origin << double(overlay.scale) << double(overlay.opacity) << quint8(overlay.visible);
    }
    stream << quint8(world.edges.border) << qint32(world.edges.width) << qint32(world.edges.level)
           << quint8(world.edges.wall) << quint8(world.edges.roof);
    for (const auto *settings : {&world.cavernSettings, &world.chasmSettings, &world.caveSettings}) {
        if (!*settings) { continue; }
        for (const auto *decoration : {&settings->value().mushrooms, &settings->value().lichen}) {
            stream << quint8(decoration->has_value());
            if (*decoration) { stream << qint32(decoration->value().bottom) << qint32(decoration->value().top); }
        }
    }
    const quint8 noMaterial = noTerrainMarker(version), noBiome = noBiomeMarker(version);
    stream << (world.surfaceSettings && world.surfaceSettings->subsurface ? quint8(*world.surfaceSettings->subsurface) : noMaterial);
    stream << (world.surfaceSettings && world.surfaceSettings->undergroundBiome ? quint8(*world.surfaceSettings->undergroundBiome) : noBiome);
    if (version >= 18) { stream << quint8(world.tileFactory.has_value()); }
    if (world.tileFactory) {
        const auto &settings = *world.tileFactory;
        require(isValidTileFactory(settings), "Invalid WorldPainter tile factory settings.");
        const quint8 flags = quint8(settings.beaches) | (quint8(settings.floodWithLava) << 1);
        stream << quint8(settings.shape) << qint32(settings.baseHeight) << qint16(settings.waterLevel)
               << double(settings.range) << settings.scale << flags << quint8(settings.topTerrain) << settings.themeRandomSeed;
    }
    if (version >= 18) {
        const auto materials = encodeCustomTerrain(world.customTerrain);
        require(materials.size() <= 16 * 1024 * 1024, "The custom terrain definitions are too large.");
        stream << anchors << quint32(materials.size());
        require(stream.writeRawData(materials.constData(), materials.size()) == materials.size(), file.errorString());
    }
    if (version >= 19) {
        const auto layers = encodeGroundCover(world.groundCover, world.cells.size());
        require(layers.size() <= MaxLegacyProjectBytes, "The Ground Cover layers are too large.");
        stream << quint32(layers.size());
        require(stream.writeRawData(layers.constData(), layers.size()) == layers.size(), file.errorString());
    }
    if (version >= 20) {
        const auto pockets = encodeUndergroundPockets(world.undergroundPockets, world.cells.size());
        require(pockets.size() <= MaxLegacyProjectBytes, "Underground Pockets metadata exceeds the supported size.");
        stream << quint32(pockets.size());
        require(stream.writeRawData(pockets.constData(), pockets.size()) == pockets.size(), file.errorString());
    }
    if (version >= 21) {
        const auto &settings = world.annotationSettings;
        const quint8 flags = settings ? 1 | (settings->exportAnnotations ? 2 : 0) | (settings->font.isNull() ? 4 : 0) : 0;
        stream << flags;
        if (settings) {
            const auto font = settings->font.toUtf8();
            require(font.size() <= 16384 && settings->size > 0, "The annotation settings are invalid.");
            stream << qint32(settings->size) << quint16(font.size());
            require(stream.writeRawData(font.constData(), font.size()) == font.size(), file.errorString());
        }
    }
    if (version >= 22) {
        const auto writePatch = [&](const std::optional<CaveLayerSettings::Patch> &patch) {
            stream << quint8(patch.has_value());
            if (!patch) { return; }
            require(patch->valid(), "Invalid cave patch settings.");
            stream << qint32(patch->elevations.bottom) << qint32(patch->elevations.top) << patch->noise.seed
                   << qint32(patch->noise.range) << qint32(patch->noise.roughness) << double(patch->noise.scale);
        };
        for (const auto *settings : caves) {
            if (!*settings) { continue; }
            writePatch(settings->value().dripstone);
            if (version >= 23) { writePatch(settings->value().lush); }
        }
    }
    if (version >= 24) { writeCombinedLayers(world, stream); }
    if (version >= 25) { writePlantLayers(world, stream); }
    if (version >= 27) {
        const auto objects = encodeObjectLayers(world.objectLayers);
        stream << quint32(objects.size());
        require(stream.writeRawData(objects.constData(), objects.size()) == objects.size(), "Could not write the Custom Objects layers.");
    }
    if (version >= 28) {
        for (const auto &settings : world.treeSettings) {
            stream << quint8(settings.has_value());
            if (!settings) { continue; }
            require(settings->treeChance > 0 && settings->mushroomIncidence > 0 && settings->layerStrengthCap >= 0 &&
                    settings->minimumLevel >= 0 && settings->minimumLevel <= 15 && std::isfinite(settings->mushroomChance),
                    "Invalid tree layer settings.");
            stream << qint32(settings->minimumLevel) << qint32(settings->maxWaterDepth) << qint32(settings->treeChance)
                   << qint32(settings->mushroomIncidence) << std::bit_cast<quint32>(settings->mushroomChance) << qint32(settings->layerStrengthCap);
        }
    }
    if (version >= 29) {
        const auto tunnels = encodeTunnelLayers(world.tunnelLayers);
        stream << quint32(tunnels.size());
        require(stream.writeRawData(tunnels.constData(), tunnels.size()) == tunnels.size(), "Could not write the Custom Cave/Tunnel layers.");
    }
    if (version == 30 || version >= 33) {
        require(world.factoryTransforms.size() <= 4096, "The tile factory has too many transforms.");
        stream << quint32(world.factoryTransforms.size());
        for (const auto &transform : world.factoryTransforms) {
            stream << std::bit_cast<quint32>(transform.scaleX) << std::bit_cast<quint32>(transform.scaleY) << transform.offsetX
                   << transform.offsetY << std::bit_cast<quint32>(transform.rotation) << quint8(transform.copyName);
        }
    }
    if (version >= 31) { stream << quint8(world.exportSettings.has_value()) << quint8(world.populate); }
    if (version >= 32) {
        stream << quint16(world.customBiomes.size());
        for (const auto &entry : world.customBiomes) { stream << qint32(entry.id) << entry.name << quint32(entry.colour); }
    }
    if (version >= 31 && world.exportSettings) {
        const auto &e = *world.exportSettings;
        stream << quint8(e.water) << quint8(e.lava) << quint8(e.sand) << quint8(e.gravel) << quint8(e.cement)
               << quint16((e.flowWater ? 1 : 0) | (e.flowLava ? 2 : 0) | (e.skyLight ? 4 : 0) | (e.blockLight ? 8 : 0) |
                          (e.leafDistance ? 16 : 0) | (e.removeFloatingLeaves ? 32 : 0) | (e.persistentLeaves ? 64 : 0) |
                          (e.removePlants ? 128 : 0));
    }
    if (version >= 34) { stream << qint32(world.maxHeight); }
    if (version >= 35) {
        const auto stamps = encodeStamps(world.stamps);
        stream << quint32(stamps.size());
        require(stream.writeRawData(stamps.constData(), stamps.size()) == stamps.size(), "Could not write the placed objects.");
    }
    require(file.write(payload) == payload.size() && stream.status() == QDataStream::Ok, file.errorString());
}

static World readWorld(QIODevice &file, qint64 length) {
    const auto end = file.pos() + length;
    require(file.read(8) == QByteArrayView(Magic, 8), "This file is not a WorldPainter Native project.");
    QDataStream stream(&file);
    stream.setVersion(StreamVersion);
    World world;
    quint16 version, titleSize;
    qint16 sea;
    stream >> version >> world.seed >> sea >> world.bounds >> world.spawn >> titleSize;
    require(stream.status() == QDataStream::Ok && version >= 1 && version <= 35, "Unsupported Native project format.");
    validateBounds(world.bounds);
    require(sea >= MinY && sea <= MaxY && titleSize <= 4096 && world.bounds.contains(world.spawn),
            "Invalid project metadata.");
    world.seaLevel = sea;
    const auto title = file.read(titleSize);
    require(title.size() == titleSize, "Incomplete project name.");
    world.name = QString::fromUtf8(title);
    if (version >= 3) {
        quint8 hasSurface;
        stream >> hasSurface;
        require(stream.status() == QDataStream::Ok && hasSurface <= 1, "Invalid surface settings flag.");
        if (hasSurface) {
            auto &settings = world.surfaceSettings.emplace();
            quint8 cover, bottomless;
            quint16 deposits;
            stream >> settings.terrainSeed >> settings.minimumTopDepth >> settings.topDepthVariation >> cover
                   >> bottomless >> settings.resourceMinimum >> deposits;
            require(stream.status() == QDataStream::Ok && cover <= 1 && bottomless <= 1 && deposits <= 256 &&
                    settings.resourceMinimum <= 15 && settings.minimumTopDepth >= 0 && settings.minimumTopDepth <= 2048 &&
                    settings.topDepthVariation >= 0 && settings.topDepthVariation <= 2048, "Invalid surface export settings.");
            settings.coverSteepTerrain = cover;
            settings.bottomless = bottomless;
            for (int i = 0; i < deposits; ++i) {
                quint16 nameSize;
                stream >> nameSize;
                require(stream.status() == QDataStream::Ok && nameSize > 0 && nameSize <= 256,
                        "Invalid resource deposit material name.");
                const auto name = file.read(nameSize);
                require(name.size() == nameSize, "Truncated resource deposit material name.");
                ResourceDeposit deposit{.material = QString::fromUtf8(name)};
                stream >> deposit.minY >> deposit.maxY >> deposit.chance >> deposit.seedOffset;
                require(stream.status() == QDataStream::Ok && deposit.chance >= 0 && deposit.chance <= 1000,
                        "Invalid resource deposit settings.");
                settings.deposits.push_back(std::move(deposit));
            }
        }
    }
    if (version >= 4) {
        stream >> world.heightMapBase;
        require(stream.status() == QDataStream::Ok, "Missing height-map base elevation.");
    }
    if (version >= 5) {
        for (auto *settings : {&world.cavernSettings, &world.chasmSettings, &world.caveSettings}) {
            if (version == 5 && settings == &world.caveSettings) { break; }
            quint8 hasSettings;
            stream >> hasSettings;
            require(stream.status() == QDataStream::Ok && hasSettings <= 1, "Invalid cave layer settings flag.");
            if (!hasSettings) { continue; }
            auto &caverns = settings->emplace();
            quint8 flags;
            stream >> caverns.minimumY >> caverns.maximumY >> caverns.waterLevel >> caverns.minimumIntensity >> flags;
            require(stream.status() == QDataStream::Ok && caverns.minimumIntensity <= 15 && flags <= 15,
                    "Invalid cavern export settings.");
            caverns.floodWithLava = flags & 1;
            caverns.surfaceBreaking = flags & 2;
            caverns.leaveWater = flags & 4;
            caverns.glassCeiling = flags & 8;
        }
    }
    if (version >= 7) {
        qint32 height;
        stream >> height;
        require(stream.status() == QDataStream::Ok, "Missing ceiling height.");
        if (height != std::numeric_limits<qint32>::min()) { world.ceilingHeight = height; }
    }
    if (version >= 8) {
        quint8 hasFactoryHeight;
        stream >> hasFactoryHeight;
        require(stream.status() == QDataStream::Ok && hasFactoryHeight <= 1, "Invalid tile factory height flag.");
        if (hasFactoryHeight) {
            double height;
            stream >> height;
            require(stream.status() == QDataStream::Ok && std::isfinite(height) && height >= MinY && height <= MaxY,
                    "Invalid tile factory height.");
            world.flatFactoryHeight = float(height);
        }
    }
    if (version >= 9) {
        quint8 hasSettings;
        stream >> hasSettings;
        require(stream.status() == QDataStream::Ok && hasSettings <= 1, "Invalid frost settings flag.");
        if (hasSettings) {
            quint8 mode, everywhere, underTrees;
            stream >> mode >> everywhere >> underTrees;
            require(stream.status() == QDataStream::Ok && mode <= quint8(FrostSettings::Mode::SmoothEverywhere) && everywhere <= 1 && underTrees <= 1,
                    "Invalid frost export settings.");
            world.frostSettings = FrostSettings{FrostSettings::Mode(mode), bool(everywhere), bool(underTrees)};
        }
    }
    if (version >= 10) {
        quint8 visible;
        quint16 overlays;
        stream >> visible >> overlays;
        require(stream.status() == QDataStream::Ok && visible <= 1 && overlays <= 256, "Invalid reference image list.");
        world.showOverlays = visible;
        for (int i = 0; i < overlays; ++i) {
            quint16 pathSize;
            stream >> pathSize;
            require(stream.status() == QDataStream::Ok && pathSize > 0 && pathSize <= 32768, "Invalid reference image path.");
            const auto path = file.read(pathSize);
            require(path.size() == pathSize, "Truncated reference image path.");
            MapOverlay overlay{.path = QString::fromUtf8(path)};
            double scale, opacity;
            quint8 enabled;
            stream >> overlay.origin >> scale >> opacity >> enabled;
            require(stream.status() == QDataStream::Ok && std::isfinite(scale) && scale > 0 && scale <= std::numeric_limits<float>::max() &&
                    std::isfinite(opacity) && opacity >= 0 && opacity <= 1 && enabled <= 1, "Invalid reference image settings.");
            overlay.scale = float(scale);
            overlay.opacity = float(opacity);
            overlay.visible = enabled;
            world.overlays.push_back(std::move(overlay));
        }
    }
    if (version >= 11) {
        quint8 border, wall, roof;
        stream >> border >> world.edges.width >> world.edges.level >> wall >> roof;
        require(stream.status() == QDataStream::Ok && border <= quint8(DimensionEdges::Border::EndlessBarrier) &&
                world.edges.width >= 0 && world.edges.level >= MinY && world.edges.level <= MaxY &&
                wall <= quint8(DimensionEdges::Boundary::Barrier) && roof <= quint8(DimensionEdges::Boundary::Barrier),
                "Invalid dimension border settings.");
        world.edges.border = DimensionEdges::Border(border);
        world.edges.wall = DimensionEdges::Boundary(wall);
        world.edges.roof = DimensionEdges::Boundary(roof);
    }
    if (version >= 12) {
        for (auto *settings : {&world.cavernSettings, &world.chasmSettings, &world.caveSettings}) {
            if (!*settings) { continue; }
            for (auto *decoration : {&settings->value().mushrooms, &settings->value().lichen}) {
                quint8 enabled;
                stream >> enabled;
                require(stream.status() == QDataStream::Ok && enabled <= 1, "Invalid cave decoration flag.");
                if (!enabled) { continue; }
                auto &range = decoration->emplace();
                stream >> range.bottom >> range.top;
                require(stream.status() == QDataStream::Ok && range.bottom <= range.top, "Invalid cave decoration elevations.");
            }
        }
    }
    if (version >= 14) {
        quint8 material;
        stream >> material;
        const quint8 noMaterial = noTerrainMarker(version);
        require(stream.status() == QDataStream::Ok && (material == noMaterial || material < terrainLimit(version)), "Invalid subsurface material.");
        if (world.surfaceSettings && material != noMaterial) { world.surfaceSettings->subsurface = Terrain(material); }
    }
    if (version >= 16) {
        quint8 biome;
        stream >> biome;
        const quint8 noBiome = noBiomeMarker(version);
        require(stream.status() == QDataStream::Ok && (biome == noBiome || biome < biomeLimit(version)), "Invalid underground biome.");
        if (world.surfaceSettings && biome != noBiome) { world.surfaceSettings->undergroundBiome = Biome(biome); }
    }
    quint8 hasFactory = version == 17;
    if (version >= 18) {
        stream >> hasFactory;
        require(stream.status() == QDataStream::Ok && hasFactory <= 1, "Invalid project tile factory flag.");
    }
    if (hasFactory) {
        quint8 shape, flags, terrain;
        qint32 height;
        qint16 water;
        double range, scale;
        qint64 randomSeed;
        stream >> shape >> height >> water >> range >> scale >> flags >> terrain >> randomSeed;
        require(stream.status() == QDataStream::Ok && range >= 0 && range <= std::numeric_limits<float>::max() && flags <= 3,
                "Invalid WorldPainter tile factory settings.");
        TileFactorySettings settings{TileFactorySettings::Shape(shape), height, water, float(range), scale,
                                     bool(flags & 1), bool(flags & 2), Terrain(terrain), randomSeed};
        require(isValidTileFactory(settings), "Invalid WorldPainter tile factory settings.");
        world.tileFactory = settings;
    }
    if (version >= 18) {
        quint8 anchors;
        quint32 length;
        stream >> anchors >> length;
        require(stream.status() == QDataStream::Ok && anchors <= 3 && length <= 16 * 1024 * 1024 &&
                length < end - file.pos(), "Invalid custom terrain metadata.");
        const auto materials = file.read(length);
        require(materials.size() == length, "Incomplete custom terrain metadata.");
        world.customTerrain = decodeCustomTerrain(materials);
        if (world.surfaceSettings) {
            world.surfaceSettings->topLayersFollowTerrain = anchors & 1;
            world.surfaceSettings->subsurfaceLayersFollowTerrain = anchors & 2;
        }
    }
    const auto count = qsizetype(world.bounds.width()) * world.bounds.height();
    if (version >= 19) {
        quint32 length;
        stream >> length;
        require(stream.status() == QDataStream::Ok && length <= MaxLegacyProjectBytes && length < end - file.pos(),
                "Invalid Ground Cover layer metadata.");
        const auto layers = file.read(length);
        require(layers.size() == length, "Incomplete Ground Cover layer metadata.");
        world.groundCover = decodeGroundCover(layers, count);
    }
    if (version >= 20) {
        quint32 length;
        stream >> length;
        require(stream.status() == QDataStream::Ok && length <= MaxLegacyProjectBytes && length < end - file.pos(),
                "Invalid Underground Pockets metadata.");
        const auto pockets = file.read(length);
        require(pockets.size() == length, "Incomplete Underground Pockets metadata.");
        world.undergroundPockets = decodeUndergroundPockets(pockets, count);
    }
    if (version >= 21) {
        quint8 flags;
        stream >> flags;
        require(stream.status() == QDataStream::Ok && (flags == 0 || ((flags & 1) && flags <= 7)), "Invalid annotation settings.");
        if (flags) {
            qint32 size;
            quint16 length;
            stream >> size >> length;
            require(stream.status() == QDataStream::Ok && size > 0 && length <= 16384 && length < end - file.pos(), "Invalid annotation settings.");
            const auto font = file.read(length);
            require(font.size() == length, "Incomplete annotation font.");
            world.annotationSettings = AnnotationSettings{bool(flags & 2), flags & 4 ? QString{} : QString::fromUtf8(font), size};
        }
    }
    if (version >= 22) {
        const auto readPatch = [&](std::optional<CaveLayerSettings::Patch> &setting) {
            quint8 enabled;
            stream >> enabled;
            require(stream.status() == QDataStream::Ok && enabled <= 1, "Invalid cave patch flag.");
            if (!enabled) { return; }
            auto &patch = setting.emplace();
            double scale;
            stream >> patch.elevations.bottom >> patch.elevations.top >> patch.noise.seed >> patch.noise.range >> patch.noise.roughness >> scale;
            patch.noise.scale = float(scale);
            require(stream.status() == QDataStream::Ok && patch.valid(), "Invalid cave patch settings.");
        };
        for (auto *settings : {&world.cavernSettings, &world.chasmSettings, &world.caveSettings}) {
            if (!*settings) { continue; }
            readPatch(settings->value().dripstone);
            if (version >= 23) { readPatch(settings->value().lush); }
        }
    }
    if (version >= 24) { readCombinedLayers(world, stream, file, end); }
    if (version >= 25) { readPlantLayers(world, stream, file, end); }
    if (version >= 27) {
        quint32 length;
        stream >> length;
        require(stream.status() == QDataStream::Ok && length < end - file.pos(), "Invalid Custom Objects layer data.");
        const auto objects = file.read(length);
        require(objects.size() == qsizetype(length), "Incomplete Custom Objects layer data.");
        world.objectLayers = decodeObjectLayers(objects, qsizetype(world.bounds.width()) * world.bounds.height());
    }
    if (version >= 28) {
        for (auto &settings : world.treeSettings) {
            quint8 present;
            stream >> present;
            require(stream.status() == QDataStream::Ok && present <= 1, "Invalid tree layer settings.");
            if (!present) { continue; }
            qint32 minimum, water, chance, incidence, cap;
            quint32 mushroom;
            stream >> minimum >> water >> chance >> incidence >> mushroom >> cap;
            const auto mushroomChance = std::bit_cast<float>(mushroom);
            require(stream.status() == QDataStream::Ok && chance > 0 && incidence > 0 && cap >= 0 && minimum >= 0 && minimum <= 15 &&
                    std::isfinite(mushroomChance), "Invalid tree layer settings.");
            settings = TreeLayerSettings{minimum, water, chance, incidence, mushroomChance, cap};
        }
    }
    if (version >= 29) {
        quint32 length;
        stream >> length;
        require(stream.status() == QDataStream::Ok && length < end - file.pos(), "Invalid Custom Cave/Tunnel layer data.");
        const auto tunnels = file.read(length);
        require(tunnels.size() == qsizetype(length), "Incomplete Custom Cave/Tunnel layer data.");
        world.tunnelLayers = decodeTunnelLayers(tunnels, qsizetype(world.bounds.width()) * world.bounds.height());
        for (auto it = world.tunnelLayers.cbegin(); it != world.tunnelLayers.cend(); ++it) {
            require(!world.groundCover.contains(it.key()) && !world.plantLayers.contains(it.key()) && !world.objectLayers.contains(it.key()) &&
                    !world.undergroundPockets.contains(it.key()) && !world.combinedLayers.contains(it.key()), "Invalid Custom Cave/Tunnel layer identity.");
        }
    }
    // A format 30 file holds either tile factory transforms (a count from 1 to 4096 followed by a finite, non-zero
    // scale) or, from an earlier export settings build, five float modes and a flag word. The fifth float mode is at
    // most 2, so read as the scale's high byte it gives a magnitude below 1e-30 that no transform can have.
    // Format 32 also has two layouts: transforms then the format 31 block, or the format 31 block then custom biomes. The
    // second starts with two flag bytes of at most 1 and a custom biome count, followed by biome ids below 256, which
    // read as a transform count and scale fail the same test.
    bool hasTransforms = version >= 33;
    bool legacySettings = false;
    if (version == 30 || version == 32) {
        const auto head = file.peek(8);
        require(head.size() == 8, "Incomplete version 30 or 32 project data.");
        const auto count = qFromBigEndian<quint32>(head.constData());
        const auto scale = std::bit_cast<float>(qFromBigEndian<quint32>(head.constData() + 4));
        hasTransforms = count >= 1 && count <= 4096 && std::isfinite(scale) && std::fabs(scale) >= 1e-6f;
        legacySettings = version == 30 && !hasTransforms;
    }
    const bool customLayout = version >= 33 || (version == 32 && !hasTransforms);
    if (hasTransforms) {
        quint32 count;
        stream >> count;
        require(stream.status() == QDataStream::Ok && count <= 4096, "Invalid tile factory transforms.");
        for (quint32 i = 0; i < count; ++i) {
            quint32 scaleX, scaleY, rotation;
            HeightMapTransform transform;
            quint8 copyName;
            stream >> scaleX >> scaleY >> transform.offsetX >> transform.offsetY >> rotation >> copyName;
            transform.scaleX = std::bit_cast<float>(scaleX);
            transform.scaleY = std::bit_cast<float>(scaleY);
            transform.rotation = std::bit_cast<float>(rotation);
            transform.copyName = copyName;
            require(stream.status() == QDataStream::Ok && std::isfinite(transform.scaleX) && std::isfinite(transform.scaleY) &&
                    transform.scaleX != 0 && transform.scaleY != 0 && std::isfinite(transform.rotation), "Invalid tile factory transform.");
            world.factoryTransforms.push_back(transform);
        }
    }
    quint8 hasExportSettings = legacySettings ? 1 : 0;
    quint8 populate = 0;
    if (version >= 31) { stream >> hasExportSettings >> populate; }
    world.populate = populate == 1;
    require(populate <= 1 && hasExportSettings <= 1, "Invalid populate flag.");
    if (customLayout) {
        quint16 count = 0;
        stream >> count;
        for (int i = 0; i < count; ++i) {
            qint32 id = 0;
            QString name;
            quint32 colour = 0;
            stream >> id >> name >> colour;
            require(stream.status() == QDataStream::Ok && id >= 0 && id < BiomeSlots && name.size() <= 4096, "Invalid custom biome.");
            world.customBiomes.push_back({id, std::move(name), colour});
        }
    }
    if (hasExportSettings) {
        quint8 water, lava, sand, gravel, cement;
        quint16 flags;
        stream >> water >> lava >> sand >> gravel >> cement >> flags;
        require(stream.status() == QDataStream::Ok && water <= 2 && lava <= 2 && sand <= 2 && gravel <= 2 && cement <= 2 && flags < 256,
                "Invalid export settings.");
        using FloatMode = DimensionExportSettings::FloatMode;
        world.exportSettings = DimensionExportSettings{FloatMode(water), FloatMode(lava), FloatMode(sand), FloatMode(gravel), FloatMode(cement),
            bool(flags & 1), bool(flags & 2), bool(flags & 4), bool(flags & 8), bool(flags & 16), bool(flags & 32), bool(flags & 64),
            bool(flags & 128)};
    }
    if (version >= 34) {
        qint32 maxHeight = 0;
        stream >> maxHeight;
        require(stream.status() == QDataStream::Ok && ((version >= 35 && maxHeight == 0) ||
                (maxHeight > world.heightMapBase && maxHeight <= 2032 && world.heightMapBase >= -2032)), "Invalid build limits.");
        world.maxHeight = maxHeight;
    }
    if (version >= 35) {
        quint32 size = 0;
        stream >> size;
        require(stream.status() == QDataStream::Ok && size <= 512u * 1024 * 1024, "Invalid placed objects.");
        QByteArray stamps(qsizetype(size), Qt::Uninitialized);
        require(stream.readRawData(stamps.data(), stamps.size()) == stamps.size(), "Invalid placed objects.");
        world.stamps = decodeStamps(stamps);
    }
    int cellBytes = version == 1 ? FirstCellBytes : version == 2 ? SecondCellBytes : version < 5 ? ResourceCellBytes
        : version >= 28 ? ForestCellBytes : version >= 21 ? AnnotatedCellBytes : CellBytes;
    const auto remaining = end - file.pos();
    // Early format 30 writers stored transform-only projects with the cell layout of the data they held, so the
    // declared size decides whether these cells carry annotations and tree intensities.
    if (hasTransforms && version == 30 && remaining > 4) {
        const auto declared = qFromBigEndian<quint32>(file.peek(4).constData());
        for (const int candidate : {ForestCellBytes, AnnotatedCellBytes, CellBytes}) {
            if (declared == quint32(count * candidate)) { cellBytes = candidate; break; }
        }
    }
    const bool cellAnnotations = cellBytes >= AnnotatedCellBytes;
    const bool cellForests = cellBytes == ForestCellBytes;
    require(remaining > 0 && remaining <= count * cellBytes + count / 500 + 1024,
            "Project payload exceeds its declared bounds.");
    const auto payload = file.read(remaining);
    require(payload.size() == remaining, "The project file ended before its terrain data.");
    require(payload.size() > 4 && qFromBigEndian<quint32>(payload.constData()) == count * cellBytes,
            "Project payload size is invalid.");
    const auto data = nbt::unzip(QByteArrayView(payload).sliced(4), count * cellBytes);
    require(data.size() == count * cellBytes, "Project payload is damaged or incomplete.");
    QDataStream cells(data);
    cells.setVersion(StreamVersion);
    cells.setFloatingPointPrecision(QDataStream::SinglePrecision);
    world.cells.resize(count);
    for (auto &cell : world.cells) {
        quint8 material, biome, present;
        cells >> cell.height >> cell.water >> material >> biome >> cell.layers >> present;
        if (version >= 2) { cells >> cell.rawHeightOverride; }
        if (version >= 3) {
            cells >> cell.resourceLevel;
            if (version >= 5) {
                cell.cavernLevel = cell.resourceLevel >> 4;
                cell.resourceLevel &= 15;
                cells >> cell.chasmLevel;
                if (version >= 6) {
                    cell.caveLevel = cell.chasmLevel >> 4;
                    cell.chasmLevel &= 15;
                }
            }
        }
        if (version >= 21 && cellAnnotations) { cells >> cell.annotation; }
        if (version >= 28 && cellForests) {
            quint8 first, second;
            cells >> first >> second;
            cell.forest = {quint8(first & 15), quint8(first >> 4), quint8(second & 15), quint8(second >> 4)};
        } else if (cell.layers & quint8(Layer::Trees)) {
            cell.forest[0] = LegacyTreesLevel;
        }
        cell.layers &= quint8(~quint8(Layer::Trees));
        require(std::isfinite(cell.height) && cell.height >= lowestY(world) && cell.height <= highestY(world) &&
                cell.water >= std::min(MinY, lowestY(world)) && cell.water <= highestY(world) && material < terrainLimit(version) &&
                biome < biomeLimit(version) && present <= (version >= 31 ? 62 : version >= 15 ? 30 : version >= 13 ? 14 : version >= 9 ? 6 : version >= 4 ? 2 : 1) &&
                (present & 3) <= 2 &&
                cell.resourceLevel <= 15 && cell.chasmLevel <= 15 && cell.annotation <= 15,
                "Project contains an invalid terrain column.");
        if (cell.rawHeightOverride != Cell::NoRawOverride) { cell.setRawHeight(cell.rawHeightOverride, lowestY(world), highestY(world)); }
        cell.terrain = Terrain(material);
        cell.biome = Biome(biome);
        cell.present = (present & 3) == 1;
        cell.hasHiddenHeightSample = (present & 3) == 2;
        cell.biomeExplicit = present & 4;
        cell.selected = present & 8;
        cell.readOnly = present & 16;
        cell.populate = present & 32;
    }
    return world;
}


World readProject(const QString &path) {
    return readWorkspace(path).dimensions.take(Overworld);
}

void writeProject(const World &world, const QString &path) {
    QSaveFile file(path);
    require(file.open(QIODevice::WriteOnly), file.errorString());
    writeWorld(world, file);
    require(file.commit(), file.errorString());
}

Project readWorkspace(const QString &path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), file.errorString());
    Project project;
    if (file.peek(8) != QByteArrayView(WorkspaceMagic, 8)) {
        project.dimensions.insert(Overworld, readWorld(file, file.size()));
        return project;
    }
    file.seek(8);
    QDataStream stream(&file);
    stream.setVersion(StreamVersion);
    quint16 version, count;
    stream >> version >> count;
    require(stream.status() == QDataStream::Ok && version >= 1 && version <= 5 && count > 0 && count <= 254,
            "Unsupported WorldPainter workspace format.");
    for (int i = 0; i < count; ++i) {
        qint32 dimension, layer;
        quint8 role, inverse;
        qint64 length;
        stream >> dimension >> role >> inverse >> layer >> length;
        require(stream.status() == QDataStream::Ok && length >= 8 && length <= file.size() - file.pos() &&
                role <= quint8(DimensionKey::Role::FloatingFloor) && inverse <= 1,
                "A workspace dimension has invalid metadata or length.");
        const DimensionKey key{dimension, DimensionKey::Role(role), bool(inverse), layer};
        require(!project.dimensions.contains(key), "The workspace contains a duplicate dimension.");
        project.dimensions.insert(key, readWorld(file, length));
    }
    bool hasJava = version == 2;
    if (version >= 3) {
        // Version 3 adds the World2 export options, version 4 the Superflat and custom generators.
        quint8 java, gameType, difficulty, flags, generator;
        auto &o = project.options;
        auto &b = o.border;
        qint32 border[8];
        float damage;
        stream >> java >> gameType >> difficulty >> flags;
        for (auto &value : border) { stream >> value; }
        stream >> damage >> generator;
        require(stream.status() == QDataStream::Ok && java <= 1 && gameType <= 3 && difficulty <= 3 && generator <= 6 && std::isfinite(damage),
                "The workspace has invalid export options.");
        hasJava = java;
        o.gameType = WorldOptions::GameType(gameType);
        o.difficulty = difficulty;
        o.allowCheats = flags & 1;
        o.mapFeatures = flags & 2;
        o.starterChest = flags & 4;
        b = {border[0], border[1], border[2], border[3], border[4], border[5], border[6], border[7], damage};
        o.generator = WorldOptions::Generator(generator);
        quint32 packs;
        stream >> packs;
        require(stream.status() == QDataStream::Ok && packs <= 4096, "The workspace has invalid data packs.");
        for (quint32 i = 0; i < packs; ++i) { QString pack; stream >> pack; o.dataPacks.append(pack); }
        if (version >= 4) {
            auto &flat = o.superflat;
            qint32 biome;
            quint32 layers, structures;
            quint8 flatFlags;
            stream >> biome >> flat.biomeName >> layers;
            require(stream.status() == QDataStream::Ok && layers <= 4096, "The workspace has an invalid Superflat preset.");
            flat.biome = biome;
            for (quint32 i = 0; i < layers; ++i) {
                QString block;
                qint32 thickness;
                stream >> block >> thickness;
                flat.layers.append({block, thickness});
            }
            stream >> structures;
            require(stream.status() == QDataStream::Ok && structures <= 256, "The workspace has an invalid Superflat preset.");
            for (quint32 i = 0; i < structures; ++i) {
                QString name;
                quint32 attributes;
                stream >> name >> attributes;
                require(stream.status() == QDataStream::Ok && attributes <= 256, "The workspace has an invalid Superflat preset.");
                QVector<std::pair<QString, QString>> values;
                for (quint32 k = 0; k < attributes; ++k) { QString key, value; stream >> key >> value; values.append({key, value}); }
                flat.structures.append({name, values});
            }
            stream >> flatFlags >> o.customName >> o.customSettings >> o.customSettingsName;
            flat.features = flatFlags & 1;
            flat.lakes = flatFlags & 2;
            if (version >= 5) { stream >> o.platform; }
            require(stream.status() == QDataStream::Ok && o.platform.size() <= 256, "The workspace has invalid generator settings.");
        }
    }
    if (hasJava) {
        qint64 length;
        stream >> length;
        require(stream.status() == QDataStream::Ok && length >= 2 && length <= MaxLegacyProjectBytes &&
                length == file.size() - file.pos(), "The workspace contains an invalid Java project length.");
        project.legacySource = file.read(length);
        require(project.legacySource.size() == length, "The original Java project is incomplete.");
    }
    require(file.atEnd() && project.dimensions.contains(Overworld), "The workspace has an invalid dimension list.");
    return project;
}

void writeWorkspace(const Project &project, const QString &path) {
    require(project.dimensions.contains(Overworld) && project.dimensions.size() <= 254,
            "A workspace needs an Overworld and supports up to 254 dimensions.");
    const bool preserveJava = !project.legacySource.isEmpty();
    require(!preserveJava || (project.legacySource.size() >= 2 && project.legacySource.size() <= MaxLegacyProjectBytes),
            "The original Java project has an invalid size.");
    const bool options = project.options != WorldOptions{};
    if (project.dimensions.size() == 1 && !preserveJava && !options) {
        writeProject(project.dimensions.constFind(Overworld).value(), path);
        return;
    }
    QSaveFile file(path);
    require(file.open(QIODevice::WriteOnly), file.errorString());
    QDataStream stream(&file);
    stream.setVersion(StreamVersion);
    stream.writeRawData(WorkspaceMagic, 8);
    stream << quint16(options ? (project.options.platform.isEmpty() ? 4 : 5) : preserveJava ? 2 : 1) << quint16(project.dimensions.size());
    for (auto it = project.dimensions.cbegin(); it != project.dimensions.cend(); ++it) {
        const auto key = it.key();
        stream << qint32(key.id) << quint8(key.role) << quint8(key.inverted) << qint32(key.layer);
        const auto offset = file.pos();
        stream << qint64(0);
        const auto began = file.pos();
        writeWorld(it.value(), file);
        const auto end = file.pos();
        require(file.seek(offset), file.errorString());
        stream << qint64(end - began);
        require(file.seek(end) && stream.status() == QDataStream::Ok, file.errorString());
    }
    if (options) {
        const auto &o = project.options;
        const auto &b = o.border;
        stream << quint8(preserveJava) << quint8(o.gameType) << quint8(o.difficulty)
               << quint8(int(o.allowCheats) | int(o.mapFeatures) << 1 | int(o.starterChest) << 2);
        for (const int value : {b.centreX, b.centreZ, b.size, b.safeZone, b.warningBlocks, b.warningTime, b.sizeLerpTarget, b.sizeLerpTime}) {
            stream << qint32(value);
        }
        stream << b.damagePerBlock << quint8(o.generator) << quint32(o.dataPacks.size());
        for (const auto &pack : o.dataPacks) { stream << pack; }
        const auto &flat = o.superflat;
        stream << qint32(flat.biome) << flat.biomeName << quint32(flat.layers.size());
        for (const auto &[block, thickness] : flat.layers) { stream << block << qint32(thickness); }
        stream << quint32(flat.structures.size());
        for (const auto &[name, values] : flat.structures) {
            stream << name << quint32(values.size());
            for (const auto &[key, value] : values) { stream << key << value; }
        }
        stream << quint8(int(flat.features) | int(flat.lakes) << 1) << o.customName << o.customSettings << o.customSettingsName;
        if (!o.platform.isEmpty()) { stream << o.platform; }
    }
    if (preserveJava) {
        stream << qint64(project.legacySource.size());
        require(stream.status() == QDataStream::Ok && file.write(project.legacySource) == project.legacySource.size(), file.errorString());
    }
    require(file.commit(), file.errorString());
}

} // namespace wp
