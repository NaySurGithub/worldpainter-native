#include "combined_layers.h"
#include "java_project.h"

#include <bit>
#include <stdexcept>

namespace wp {
namespace {

constexpr int TileSize = 128;
constexpr int TilePaintBytes = TileSize * TileSize / 2;

quint32 javaSpread(quint32 value) {
    return value ^ (value >> 16);
}

quint32 javaHash(const QString &id) {
    quint32 hash = 0;
    for (const auto letter : id) { hash = hash * 31 + letter.unicode(); }
    return javaSpread(hash);
}

quint32 tileHash(QPoint origin) {
    const auto bits = std::bit_cast<quint64>(origin.x() / double(TileSize)) ^
                      (std::bit_cast<quint64>(origin.y() / double(TileSize)) * 31);
    return javaSpread(quint32(bits ^ (bits >> 32)));
}

quint32 tableMask(qsizetype count) {
    return std::bit_ceil(std::max<quint32>(16, quint32(count * 4 / 3 + 1))) - 1;
}

quint8 intensity(QByteArrayView paint, int x, int z) {
    const int index = z * TileSize + x;
    return (quint8(paint[index / 2]) >> ((index & 1) * 4)) & 15;
}

QPoint tileOrigin(QPoint point) {
    return {point.x() & ~(TileSize - 1), point.y() & ~(TileSize - 1)};
}

template<typename Action>
void eachColumn(Action apply) {
    for (int x = 0; x < TileSize; ++x) {
        for (int z = 0; z < TileSize; ++z) { apply(x, z); }
    }
}

void paintBiome(Cell &cell, int id, bool editing) {
    if (id == 255) { cell.biomeExplicit = false; return; }
    const auto known = biomeForJavaId(id);
    if (!known) {
        if (editing) { throw std::runtime_error(QStringLiteral("This Combined Layer writes unsupported biome %1.").arg(id).toStdString()); }
        return;
    }
    cell.biome = *known;
    cell.biomeExplicit = true;
}

std::optional<Terrain> mappedTerrain(const World &world, const QString &name) {
    for (int i = 0; i < int(Terrain::Count); ++i) {
        const auto terrain = Terrain(i);
        if (javaTerrainName(terrain) == name && (!isCustomTerrain(terrain) || world.customTerrain.contains(terrain))) {
            return terrain;
        }
    }
    return {};
}

class TileExpansion {
public:
    TileExpansion(World &world, QPoint origin, JavaRandom &random, const QByteArray &paint, bool editing)
        : world_(world), origin_(origin), random_(random), paint_(paint), editing_(editing) {}

    void applySurface(const CombinedLayer &layer) {
        if (!layer.applyTerrainAndBiome || (layer.terrain.isEmpty() && layer.biome == -1)) { return; }
        const auto terrain = mappedTerrain(world_, layer.terrain);
        eachColumn([&](int x, int z) {
            const float strength = intensity(paint_, x, z) / 15.f;
            if (strength == 0) { return; }
            const bool paintTerrain = !layer.terrain.isEmpty() && (strength >= 0.5f || random_.nextDouble() / 2 < strength);
            const bool paintExplicitBiome = layer.biome != -1 && (strength >= 0.5f || random_.nextDouble() / 2 < strength);
            const auto point = origin_ + QPoint(x, z);
            if (!world_.bounds.contains(point)) { return; }
            auto &cell = world_.at(point);
            if (paintTerrain) {
                if (terrain) { cell.terrain = *terrain; }
                else if (editing_) {
                    throw std::runtime_error(QStringLiteral("This Combined Layer writes unsupported terrain %1.").arg(layer.terrain).toStdString());
                }
            }
            if (paintExplicitBiome) { paintBiome(cell, layer.biome, editing_); }
        });
    }

    bool applyComponent(const CombinedLayer::Component &component) {
        const auto &id = component.id;
        for (const auto &[name, mask] : BitLayers) {
            if (id != name) { continue; }
            return paintBit(component.factor, [&](QPoint point) { world_.at(point).layers |= quint8(mask); });
        }
        if (id == "Read Only") {
            QBitArray chunks(64);
            const bool applied = paintBit(component.factor, [&](QPoint point) {
                const auto local = point - origin_;
                chunks.setBit((local.y() / 16) * 8 + local.x() / 16);
            });
            eachColumn([&](int x, int z) {
                const auto point = origin_ + QPoint(x, z);
                if (chunks.testBit((z / 16) * 8 + x / 16) && world_.bounds.contains(point)) { world_.at(point).readOnly = true; }
            });
            return applied;
        }
        if (auto *paint = world_.bitLayerPaint(id)) {
            return paintBit(component.factor, [&](QPoint point) {
                if (paint->isEmpty()) { paint->resize(world_.cells.size()); }
                paint->setBit(world_.index(point));
            });
        }
        for (const auto &[name, member] : NibbleLayers) {
            if (id != name) { continue; }
            return paintNumber(component.factor, 15, [&](int x, int z, int value) {
                world_.at(origin_ + QPoint(x, z)).*member = value;
            });
        }
        for (std::size_t tree = 0; tree < TreeLayers.size(); ++tree) {
            if (id != TreeComponentIds[tree]) { continue; }
            return paintNumber(component.factor, 15, [&](int x, int z, int value) {
                world_.at(origin_ + QPoint(x, z)).forest[tree] = quint8(value);
            });
        }
        if (id == "Biome") {
            return paintNumber(component.factor, 255, [&](int x, int z, int value) {
                paintBiome(world_.at(origin_ + QPoint(x, z)), value, editing_);
            });
        }
        const auto pockets = world_.undergroundPockets.find(id);
        if (pockets != world_.undergroundPockets.end()) {
            return paintNumber(component.factor, 15, [&](int x, int z, int value) {
                world_.setPocketIntensity(pockets.value(), origin_ + QPoint(x, z), value);
            });
        }
        if (world_.objectLayers.contains(id)) {
            return paintNumber(component.factor, 15, [&](int x, int z, int value) {
                world_.setNibbleIntensity(id, origin_ + QPoint(x, z), value);
            });
        }
        const auto combined = world_.combinedLayers.find(id);
        if (combined != world_.combinedLayers.end()) {
            return paintNumber(component.factor, 15, [&](int x, int z, int value) {
                combined->setIntensityAt(origin_ + QPoint(x, z), value);
            });
        }
        using Size = CombinedLayer::Component::Size;
        const auto unsupported = [&] {
            throw std::runtime_error(QStringLiteral("This Combined Layer writes unsupported component %1.").arg(id).toStdString());
        };
        if (component.size == Size::Bit || component.size == Size::ChunkBit) {
            paintBit(component.factor, [&](QPoint) { if (editing_) { unsupported(); } });
        } else if (editing_) {
            paintNumber(component.factor, component.size == Size::Byte ? 255 : 15, [&](int, int, int) { unsupported(); });
        }
        return false;
    }

private:
    template<typename Action>
    bool paintBit(float factor, Action set) {
        bool applied = false;
        eachColumn([&](int x, int z) {
            const float strength = std::min(intensity(paint_, x, z) / 15.f * factor, 1.f);
            const bool painted = strength > 0.95f || random_.nextDouble() < strength;
            const auto point = origin_ + QPoint(x, z);
            if (painted && world_.bounds.contains(point)) { set(point); applied = true; }
        });
        return applied;
    }

    template<typename Action>
    bool paintNumber(float factor, int maximum, Action set) {
        bool applied = false;
        eachColumn([&](int x, int z) {
            const float scaled = intensity(paint_, x, z) * factor;
            const int value = int(std::floor(std::clamp(double(scaled), 0.0, double(maximum)) + 0.5));
            if (value && world_.bounds.contains(origin_ + QPoint(x, z))) { set(x, z, value); applied = true; }
        });
        return applied;
    }

    static constexpr std::pair<QLatin1String, Layer> BitLayers[]{
        {QLatin1String("Frost"), Layer::Frost}, {QLatin1String("Void"), Layer::Void}, {QLatin1String("Lava"), Layer::Lava}
    };
    static constexpr std::pair<QLatin1String, quint8 Cell::*> NibbleLayers[]{
        {QLatin1String("Resources"), &Cell::resourceLevel}, {QLatin1String("Caverns"), &Cell::cavernLevel},
        {QLatin1String("Chasms"), &Cell::chasmLevel}, {QLatin1String("Caves"), &Cell::caveLevel},
        {QLatin1String("org.pepsoft.Annotations"), &Cell::annotation}
    };

    World &world_;
    QPoint origin_;
    JavaRandom &random_;
    QByteArrayView paint_;
    bool editing_;
};

QVector<QPoint> expansionTileOrder(const QVector<QPoint> &known, QSet<QPoint> painted, bool selected) {
    QVector<QPoint> result;
    for (const auto origin : known) {
        if (!selected || painted.contains(origin)) { result.push_back(origin); }
        painted.remove(origin);
    }
    if (selected || !painted.isEmpty()) {
        auto added = painted.values();
        std::sort(added.begin(), added.end(), [](QPoint a, QPoint b) { return std::pair(a.y(), a.x()) < std::pair(b.y(), b.x()); });
        result.append(added);
        const auto mask = tableMask(result.size());
        std::stable_sort(result.begin(), result.end(), [mask](QPoint a, QPoint b) {
            return (tileHash(a) & mask) < (tileHash(b) & mask);
        });
    }
    return result;
}

QRect expandLayer(World &world, CombinedLayer &layer, const QVector<QPoint> &tiles, JavaRandom &random, QSet<QString> *nested) {
    QRect applied;
    for (const auto origin : tiles) {
        const auto paint = layer.tiles.take(origin);
        if (paint.isEmpty()) { continue; }
        TileExpansion expansion(world, origin, random, paint, !nested);
        expansion.applySurface(layer);
        for (const auto &component : layer.components) {
            if (expansion.applyComponent(component) && nested && world.combinedLayers.contains(component.id)) {
                nested->insert(component.id);
            }
        }
        applied |= QRect(origin, QSize(TileSize, TileSize)).intersected(world.bounds);
    }
    return applied;
}

void verifyAcyclic(const QMap<QString, CombinedLayer> &layers, const QString &id, QSet<QString> &path, QSet<QString> &verified) {
    if (verified.contains(id)) { return; }
    const auto current = layers.constFind(id);
    if (current == layers.cend() || !current->exportLayer) { return; }
    if (path.contains(id)) { throw std::runtime_error("Combined Layers contain a circular reference."); }
    path.insert(id);
    for (const auto &component : current->components) { verifyAcyclic(layers, component.id, path, verified); }
    path.remove(id);
    verified.insert(id);
}

} // namespace

quint8 CombinedLayer::intensityAt(QPoint point) const {
    const auto origin = tileOrigin(point);
    const auto paint = tiles.constFind(origin);
    if (paint == tiles.cend()) { return 0; }
    return intensity(*paint, point.x() - origin.x(), point.y() - origin.y());
}

QList<std::pair<QString, CombinedLayer::Component>> combinedLayerComponents(const World &world) {
    using Size = CombinedLayer::Component::Size;
    QList<std::pair<QString, CombinedLayer::Component>> result{
        {"Frost", {"Frost", 1, Size::Bit}}, {"Void", {"Void", 1, Size::Bit}}, {"Lava", {"Lava", 1, Size::Bit}},
        {"Resources", {"Resources"}}, {"Caverns", {"Caverns"}}, {"Chasms", {"Chasms"}}, {"Caves", {"Caves"}},
        {"Read Only", {"Read Only", 1, Size::ChunkBit}}, {"Annotations", {"org.pepsoft.Annotations"}},
        {"Biome", {"Biome", 1, Size::Byte}},
        {"Deciduous forest", {"Deciduous"}}, {"Pine forest", {"Pine"}}, {"Swamp", {"Swamp"}}, {"Jungle", {"Jungle"}}
    };
    for (auto it = world.groundCover.cbegin(); it != world.groundCover.cend(); ++it) {
        result.append({it->settings.name, {it.key(), 1, Size::Bit}});
    }
    for (auto it = world.plantLayers.cbegin(); it != world.plantLayers.cend(); ++it) {
        result.append({it->name, {it.key(), 1, Size::Bit}});
    }
    for (auto it = world.undergroundPockets.cbegin(); it != world.undergroundPockets.cend(); ++it) {
        result.append({it->name, {it.key()}});
    }
    for (auto it = world.objectLayers.cbegin(); it != world.objectLayers.cend(); ++it) {
        result.append({it->name, {it.key()}});
    }
    for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
        result.append({it->name, {it.key()}});
    }
    return result;
}

void CombinedLayer::setIntensityAt(QPoint point, quint8 value) {
    const auto origin = tileOrigin(point);
    auto tile = tiles.find(origin);
    if (tile == tiles.end()) {
        if (!value) { return; }
        tile = tiles.insert(origin, QByteArray(TilePaintBytes, 0));
    }
    const auto local = point - origin;
    const int index = local.y() * TileSize + local.x();
    const int shift = (index & 1) * 4;
    auto &byte = tile->data()[index / 2];
    byte = char((quint8(byte) & ~(15 << shift)) | ((value & 15) << shift));
}

void expandCombinedLayers(World &world, JavaRandom &random, std::optional<QRect> selection) {
    if (world.combinedLayers.isEmpty()) { return; }
    const auto selected = [&](QPoint origin) { return !selection || selection->intersects(QRect(origin, QSize(TileSize, TileSize))); };
    QSet<QPoint> painted;
    QSet<QString> active;
    for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
        for (auto tile = it->tiles.cbegin(); tile != it->tiles.cend(); ++tile) {
            if (!selected(tile.key())) { continue; }
            active.insert(it.key());
            painted.insert(tile.key());
        }
    }
    auto known = world.combinedTileOrder;
    if (selection) { known.removeIf([&](QPoint origin) { return !selected(origin); }); }
    const auto tiles = expansionTileOrder(known, std::move(painted), selection.has_value());
    QSet<QString> path, verified;
    for (const auto &id : active) { verifyAcyclic(world.combinedLayers, id, path, verified); }
    while (!active.isEmpty()) {
        auto wave = active.values();
        const auto mask = tableMask(wave.size());
        std::sort(wave.begin(), wave.end(), [mask](const QString &a, const QString &b) {
            return std::pair(javaHash(a) & mask, a) < std::pair(javaHash(b) & mask, b);
        });
        for (const auto &id : wave) {
            active.remove(id);
            auto &layer = world.combinedLayers[id];
            if (!layer.exportLayer) { continue; }
            expandLayer(world, layer, tiles, random, &active);
        }
    }
}

QRect applyCombinedLayer(World &world, const QString &id, JavaRandom &random) {
    const auto layer = world.combinedLayers.find(id);
    if (layer == world.combinedLayers.end()) { throw std::runtime_error("Choose a Combined Layer from this dimension."); }
    const auto origins = layer->tiles.keys();
    const auto tiles = expansionTileOrder(world.combinedTileOrder, QSet<QPoint>(origins.cbegin(), origins.cend()), false);
    return expandLayer(world, layer.value(), tiles, random, nullptr);
}

} // namespace wp
