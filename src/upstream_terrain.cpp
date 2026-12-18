#include <map>
// Native implementation of WorldPainter's flat and noise tile factories and default terrain theme.
#include "upstream_terrain.h"
#include "height_map.h"
#include "perlin_noise.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace wp {
namespace {
constexpr int TileSize = 128;
constexpr float LargeBlobs = 65.537f;
constexpr float SmallBlobs = 16.411f;
constexpr float TinyBlobs = 4.099f;


Terrain chooseTerrain(int localX, int localZ, int height, const TileFactorySettings &settings, const PerlinNoise &noise) {
    if (settings.beaches && height >= settings.waterLevel - 2 && height <= settings.waterLevel + 1) { return Terrain::Beach; }
    if (settings.shape == TileFactorySettings::Shape::Noise) {
        // Java compounds each adjustment into an int, discarding the fractional part between samples.
        height = int(height + noise.sample(localX / SmallBlobs, localZ / SmallBlobs, height / SmallBlobs) * 5);
        height = int(height + noise.sample(localX / TinyBlobs, localZ / TinyBlobs, height / TinyBlobs) * 5);
        height = std::clamp(height, MinY, MaxY);
    }
    if (height > settings.waterLevel + 200) { return Terrain::Snow; }
    if (height > settings.waterLevel + 120) { return Terrain::StoneMix; }
    if (height > settings.waterLevel + 80) { return Terrain::CoarseDirt; }
    return settings.topTerrain;
}

bool frost(int height, int water, JavaRandom &random) {
    const int start = water + 158;
    const int fullStart = water + 162;
    if (height < start) { return false; }
    if (height >= fullStart) { return true; }
    return random.nextInt(15) < 15 - (fullStart - height) * 15 / 5;
}

} // namespace

SurfaceSettings defaultSurfaceSettings(qint64 seed, DimensionKey key) {
    JavaRandom random(seed);
    if (key == Nether) {
        return {.terrainSeed = seed, .minimumTopDepth = 3, .topDepthVariation = 4, .coverSteepTerrain = true,
            .resourceMinimum = 8, .deposits = {{"minecraft:nether_quartz_ore", 0, 255, 7, random.nextLong()},
                {"minecraft:gold_ore", 0, 255, 3, random.nextLong()}, {"minecraft:ancient_debris", 0, 255, 1, random.nextLong()}},
            .subsurface = Terrain::Netherrack};
    }
    if (key == End) { return {.terrainSeed = seed, .subsurface = Terrain::EndStone}; }
    return {.terrainSeed = seed, .minimumTopDepth = 3, .topDepthVariation = 4, .coverSteepTerrain = true,
        .resourceMinimum = 8, .deposits = {
            {"minecraft:dirt", 0, MaxY, 57, random.nextLong()}, {"minecraft:gravel", MinY, MaxY, 28, random.nextLong()},
            {"minecraft:gold_ore", MinY, 31, 1, random.nextLong()}, {"minecraft:iron_ore", MinY, MaxY, 6, random.nextLong()},
            {"minecraft:coal_ore", 0, MaxY, 10, random.nextLong()}, {"minecraft:lapis_ore", MinY, 31, 1, random.nextLong()},
            {"minecraft:diamond_ore", MinY, 15, 1, random.nextLong()}, {"minecraft:redstone_ore", MinY, 15, 8, random.nextLong()},
            {"minecraft:water", MinY, MaxY, 1, random.nextLong()}, {"minecraft:lava", MinY, 15, 2, random.nextLong()},
            {"minecraft:emerald_ore", 64, MaxY, 1, random.nextLong()}, {"minecraft:copper_ore", 0, 88, 6, random.nextLong()}
        }, .subsurface = Terrain::StoneMix};
}

bool isValidTileFactory(const TileFactorySettings &settings) {
    return settings.shape <= TileFactorySettings::Shape::Noise && settings.topTerrain < Terrain::Count &&
           settings.waterLevel >= MinY && settings.waterLevel <= MaxY &&
           std::isfinite(settings.range) && settings.range >= 0 &&
           std::isfinite(settings.scale) && settings.scale >= 0.001;
}

TerrainTheme upstreamTheme(const World &world) {
    if (!world.tileFactory) { return {}; }
    const auto settings = *world.tileFactory;
    const auto seed = world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed;
    return [settings, noise = PerlinNoise(seed), random = JavaRandom(settings.themeRandomSeed)](QPoint point, Cell &cell) mutable {
        const int height = int(std::floor(double(cell.height) + 0.5));
        cell.terrain = chooseTerrain(point.x() & (TileSize - 1), point.y() & (TileSize - 1), height, settings, noise);
        if (frost(height, settings.waterLevel, random)) { cell.layers |= quint8(Layer::Frost); }
        else { cell.layers &= ~quint8(Layer::Frost); }
    };
}

void fillUpstreamTileFactory(World &world, QRect retained) {
    const auto &settings = world.tileFactory.value();
    const PerlinNoise noise(world.surfaceSettings ? world.surfaceSettings->terrainSeed : world.seed);
    JavaRandom random(settings.themeRandomSeed);
    for (int tx = world.bounds.left() >> 7; tx <= world.bounds.right() >> 7; ++tx) {
        for (int tz = world.bounds.top() >> 7; tz <= world.bounds.bottom() >> 7; ++tz) {
            const QPoint origin(tx * TileSize, tz * TileSize);
            if (retained.contains(QRect(origin, QSize(TileSize, TileSize)))) { continue; }
            for (int x = 0; x < TileSize; ++x) {
                for (int z = 0; z < TileSize; ++z) {
                    const QPoint point = origin + QPoint(x, z);
                    double exact = settings.baseHeight;
                    if (settings.shape == TileFactorySettings::Shape::Noise) {
                        // TransformingHeightMaps around Sum(Constant, Noise): outermost first; integer coordinates stay
                        // integers through translations, anything else continues in float.
                        double sx = point.x(), sy = point.y();
                        bool isFloat = false;
                        int ix = point.x(), iy = point.y();
                        float fx = 0, fy = 0;
                        for (auto it = world.factoryTransforms.crbegin(); it != world.factoryTransforms.crend(); ++it) {
                            if (it->translateOnly()) {
                                if (isFloat) { fx -= float(it->offsetX); fy -= float(it->offsetY); }
                                else { ix -= it->offsetX; iy -= it->offsetY; }
                                continue;
                            }
                            if (!isFloat) { fx = float(ix); fy = float(iy); isFloat = true; }
                            const auto m = it->matrix();
                            const double px = fx, py = fy;
                            fx = float(px * m[0] + py * m[2] + m[4]);
                            fy = float(px * m[1] + py * m[3] + m[5]);
                        }
                        sx = isFloat ? double(fx) : double(ix);
                        sy = isFloat ? double(fy) : double(iy);
                        exact += (noise.sample(sx / double(LargeBlobs) / settings.scale,
                                               sy / double(LargeBlobs) / settings.scale) + 0.5) * settings.range;
                    }
                    // Java stores tile heights from the dimension's lowest level: 0 for a Nether or End imported from a save.
                    const int base = world.heightMapBase;
                    const float limited = std::clamp(float(exact), float(base), float(world.maxHeight ? world.maxHeight - 1 : base < 0 ? MaxY : 255));
                    const int raw = int((limited - base) * 256);
                    Cell cell;
                    cell.height = raw / 256.0f + base;
                    cell.water = settings.waterLevel;
                    const int rounded = int(std::floor(double(cell.height) + 0.5));
                    cell.terrain = chooseTerrain(x, z, rounded, settings, noise);
                    if (settings.floodWithLava) { cell.layers |= quint8(Layer::Lava); }
                    if (frost(rounded, settings.waterLevel, random)) { cell.layers |= quint8(Layer::Frost); }
                    if (world.bounds.contains(point) && !retained.contains(point)) { world.at(point) = cell; }
                }
            }
        }
    }
}

World generateUpstreamTerrain(QString name, QRect tiles, qint64 seed, const TileFactorySettings &settings) {
    if (tiles.width() < 1 || tiles.height() < 1 || tiles.width() > MaxExtent / TileSize ||
        tiles.height() > MaxExtent / TileSize || tiles.left() < -234375 || tiles.top() < -234375 ||
        tiles.right() >= 234375 || tiles.bottom() >= 234375 || !isValidTileFactory(settings)) {
        throw std::invalid_argument("Invalid WorldPainter tile factory bounds or settings.");
    }
    const QRect bounds(tiles.x() * TileSize, tiles.y() * TileSize, tiles.width() * TileSize, tiles.height() * TileSize);
    World world{std::move(name), seed, settings.waterLevel, bounds, bounds.center(), {}};
    world.cells.resize(qsizetype(bounds.width()) * bounds.height());
    world.surfaceSettings = defaultSurfaceSettings(seed);
    world.tileFactory = settings;
    if (settings.shape == TileFactorySettings::Shape::Flat) { world.flatFactoryHeight = float(std::clamp(settings.baseHeight, MinY, MaxY)); }
    fillUpstreamTileFactory(world);
    return world;
}

World generateFromHeightSamples(QString name, QSize imageSize, std::span<const double> samples,
                                const HeightMapImportSettings &settings) {
    if (imageSize.isEmpty() || imageSize.width() > MaxExtent || imageSize.height() > MaxExtent ||
        samples.size() != std::size_t(imageSize.width()) * imageSize.height() ||
        !std::isfinite(settings.imageLow) || !std::isfinite(settings.imageHigh) || settings.imageLow >= settings.imageHigh ||
        settings.worldLow < MinY || settings.worldHigh > MaxY || settings.worldLow >= settings.worldHigh ||
        settings.waterLevel < MinY || settings.waterLevel > MaxY ||
        std::abs(qint64(settings.origin.x())) > 29995904 || std::abs(qint64(settings.origin.y())) > 29995904) {
        throw std::invalid_argument("Invalid WorldPainter height-map extent or elevation range.");
    }
    const QRect image(settings.origin, imageSize);
    const QRect tiles(QPoint(image.left() >> 7, image.top() >> 7), QPoint(image.right() >> 7, image.bottom() >> 7));
    const TileFactorySettings theme{.shape = TileFactorySettings::Shape::Noise, .baseHeight = settings.waterLevel - 4,
        .waterLevel = settings.waterLevel, .beaches = settings.naturalTerrain};
    auto world = generateUpstreamTerrain(std::move(name), tiles, settings.seed, theme);
    if (settings.imageHigh < MaxY + 1) { world.frostSettings = FrostSettings{.mode = FrostSettings::Mode::Flat}; }
    world.spawn = image.topLeft() + QPoint(image.width() / 2, image.height() / 2);
    const PerlinNoise noise(settings.seed);
    JavaRandom frostRandom(0);
    const int floor = std::max(settings.waterLevel - 20, MinY);
    const int variation = std::min(15, (settings.waterLevel - floor) / 2);
    const bool oneToOne = settings.imageLow == settings.worldLow && settings.imageHigh == settings.worldHigh;
    const auto scale = double(settings.worldHigh - settings.worldLow) / (settings.imageHigh - settings.imageLow);
    constexpr float MediumBlobs = 32.771f;
    for (int tx = tiles.left(); tx <= tiles.right(); ++tx) {
        for (int tz = tiles.top(); tz <= tiles.bottom(); ++tz) {
            for (int x = 0; x < TileSize; ++x) {
                for (int z = 0; z < TileSize; ++z) {
                    const QPoint point(tx * TileSize + x, tz * TileSize + z);
                    auto &cell = world.at(point);
                    if (image.contains(point)) {
                        const auto pixel = point - image.topLeft();
                        const double input = samples[std::size_t(pixel.y()) * image.width() + pixel.x()];
                        if (!std::isfinite(input)) { throw std::runtime_error("The height map contains a non-finite pixel."); }
                        const float height = float(oneToOne ? input - 0.4375 : (input - settings.imageLow) * scale + settings.worldLow);
                        cell.setRawHeight(int((std::clamp(height, float(MinY), float(MaxY)) - MinY) * 256));
                        if (settings.voidAtOrBelow && input <= *settings.voidAtOrBelow) { cell.layers |= quint8(Layer::Void); }
                        const int rounded = int(std::floor(double(cell.height) + 0.5));
                        cell.terrain = settings.naturalTerrain ? chooseTerrain(x, z, rounded, theme, noise) : Terrain::Grass;
                        cell.layers &= ~quint8(Layer::Frost);
                        if (settings.naturalTerrain && frost(rounded, settings.waterLevel, frostRandom)) { cell.layers |= quint8(Layer::Frost); }
                    } else {
                        const float depth = floor + (noise.sample(point.x() / MediumBlobs, point.y() / MediumBlobs) + 0.5f) * variation;
                        cell.setRawHeight(int((depth - MinY) * 256));
                        cell.terrain = Terrain::Beach;
                        cell.layers &= ~quint8(Layer::Frost);
                        if (settings.voidAtOrBelow) { cell.layers |= quint8(Layer::Void); }
                    }
                }
            }
        }
    }
    return world;
}

namespace {

double interpolateCubic(double a, double b, double c, double d, float fraction) {
    return b + 0.5 * fraction * (c - a + fraction * (2 * a - 5 * b + 4 * c - d + fraction * (3 * (b - c) + d - a)));
}

template <class Sample> double bicubic(float x, float z, Sample sample) {
    x -= x == 0 ? 0 : std::copysign(0.5f, x);
    z -= z == 0 ? 0 : std::copysign(0.5f, z);
    const int baseX = int(std::floor(x)), baseZ = int(std::floor(z));
    const float dx = x - baseX, dz = z - baseZ;
    std::array<double, 4> padded{};
    std::array<double, 4> corners{};
    for (int col = 0; col < 4; ++col) {
        std::array<double, 4> values;
        for (int row = 0; row < 4; ++row) { values[row] = sample(QPoint(baseX + col - 1, baseZ + row - 1)); }
        padded[col] = interpolateCubic(values[0], values[1], values[2], values[3], dz);
        if (col == 1 || col == 2) { corners[(col - 1) * 2] = values[1]; corners[(col - 1) * 2 + 1] = values[2]; }
    }
    const auto [low, high] = std::minmax_element(corners.begin(), corners.end());
    return std::clamp(interpolateCubic(padded[0], padded[1], padded[2], padded[3], dx), *low, *high);
}

class MasterTerrain {
public:
    explicit MasterTerrain(const World &world) : world_(world) {
        for (const auto &cell : world_.cells) {
            if (!cell.present && !cell.hasHiddenHeightSample) { continue; }
            layers_ |= cell.layers;
            for (std::size_t i = 0; i < fields_.size(); ++i) { usedFields_[i] |= (cell.*fields_[i] != 0); }
        }
    }

    Cell sample(QPoint point) const {
        constexpr float scale = 16;
        const float x = point.x() / scale, z = point.y() / scale;
        const QPoint truncated{int(x), int(z)};
        const auto *base = cellAt(truncated);
        if (!base) {
            // ScalingHelper.createScaledTile truncates toward zero, so the columns just west or north of zero read the
            // Master tile on the other side of zero. When that tile does not exist, the column keeps what the scaled tile
            // factory made of it (the chunk is still present because its other columns are).
            const auto *floored = cellAt({int(std::floor(x)), int(std::floor(z))});
            if (!floored) { return Cell{.present = false}; }
            if (!world_.bounds.contains(truncated)) {
                if (const auto factory = factoryCell(point)) { return *factory; }
            }
            base = floored;
        }
        auto cell = *base;
        const auto height = [&](QPoint column) {
            if (const auto *value = cellAt(column)) { return value->height; }
            if (world_.flatFactoryHeight) { return *world_.flatFactoryHeight; }
            const auto corner = QPoint(std::clamp(column.x(), world_.bounds.left(), world_.bounds.right()),
                                       std::clamp(column.y(), world_.bounds.top(), world_.bounds.bottom()));
            const auto *edge = cellAt(corner);
            return edge ? edge->height : float(std::clamp(world_.seaLevel - 4, MinY, MaxY));
        };
        const float elevation = std::clamp(float(bicubic(x, z, height)), float(MinY), float(MaxY));
        cell.setRawHeight(int((elevation - MinY) * 256));
        cell.layers = 0;
        const auto *discrete = cellAt({int(std::floor(x + 0.5f)), int(std::floor(z + 0.5f))});
        cell.annotation = discrete ? discrete->annotation : 0;
        for (quint8 mask = 1; mask <= quint8(Layer::Lava); mask <<= 1) {
            if (!(layers_ & mask)) { continue; }
            const auto value = [&](QPoint column) { const auto *candidate = cellAt(column); return candidate && (candidate->layers & mask) ? 1 : 0; };
            if (bicubic(x, z, value) >= 0.5) { cell.layers |= mask; }
        }
        for (std::size_t i = 0; i < fields_.size(); ++i) {
            if (!usedFields_[i]) { continue; }
            const auto field = fields_[i];
            const auto value = [&](QPoint column) { const auto *candidate = cellAt(column); return candidate ? candidate->*field : 0; };
            cell.*field = int(std::floor(bicubic(x, z, value) + 0.5));
        }
        return cell;
    }

    bool groundCover(const GroundCoverLayer &layer, QPoint point) const {
        constexpr float scale = 16;
        const float x = point.x() / scale, z = point.y() / scale;
        if (layer.settings.discrete) {
            return world_.hasGroundCover(layer, {int(std::floor(x + 0.5f)), int(std::floor(z + 0.5f))});
        }
        const auto covered = [&](QPoint column) { return world_.hasGroundCover(layer, column) ? 1 : 0; };
        return bicubic(x, z, covered) >= 0.5;
    }

    quint8 pockets(const UndergroundPockets &layer, QPoint point) const {
        constexpr float scale = 16;
        const float x = point.x() / scale, z = point.y() / scale;
        const auto intensity = [&](QPoint column) { return world_.pocketIntensity(layer, column); };
        if (layer.discrete) { return intensity({int(std::floor(x + 0.5f)), int(std::floor(z + 0.5f))}); }
        return int(std::floor(bicubic(x, z, intensity) + 0.5));
    }

private:
    // A column of the flat tile factory, which scales to itself.
    std::optional<Cell> factoryCell(QPoint point) const {
        if (!world_.flatFactoryHeight && !(world_.tileFactory && world_.tileFactory->shape == TileFactorySettings::Shape::Flat)) {
            return std::nullopt;
        }
        const QPoint tile(point.x() >> 7, point.y() >> 7);
        auto found = factoryTiles_.find({tile.x(), tile.y()});
        if (found == factoryTiles_.end()) {
            TileFactorySettings settings;
            if (world_.tileFactory) { settings = *world_.tileFactory; }
            else {
                settings.shape = TileFactorySettings::Shape::Flat;
                settings.baseHeight = int(std::lround(*world_.flatFactoryHeight));
                settings.waterLevel = world_.seaLevel;
                settings.beaches = false;
            }
            found = factoryTiles_.emplace(std::pair{tile.x(), tile.y()},
                                          generateUpstreamTerrain(world_.name, QRect(tile, QSize(1, 1)), world_.seed, settings)).first;
        }
        return found->second.at(point);
    }

    mutable std::map<std::pair<int, int>, World> factoryTiles_;

    const Cell *cellAt(QPoint point) const {
        if (!world_.bounds.contains(point)) { return nullptr; }
        const auto &cell = world_.at(point);
        return cell.present || cell.hasHiddenHeightSample ? &cell : nullptr;
    }

    const World &world_;
    quint8 layers_ = 0;
    static constexpr std::array fields_{&Cell::resourceLevel, &Cell::cavernLevel, &Cell::chasmLevel, &Cell::caveLevel};
    std::array<bool, fields_.size()> usedFields_{};
};

} // namespace

World flattenMasterTerrain(const World &detail, const World &master) {
    constexpr int scale = 16;
    constexpr int MinecraftLimit = 29995904;
    if (master.bounds.isEmpty() || master.bounds.width() > MaxExtent / scale || master.bounds.height() > MaxExtent / scale ||
        qint64(master.bounds.left()) * scale < -MinecraftLimit || qint64(master.bounds.top()) * scale < -MinecraftLimit ||
        (qint64(master.bounds.right()) + 1) * scale > MinecraftLimit || (qint64(master.bounds.bottom()) + 1) * scale > MinecraftLimit) {
        throw std::invalid_argument("The Master dimension exceeds the native export extent after scaling.");
    }
    const QRect masterArea(master.bounds.x() * scale, master.bounds.y() * scale,
                           master.bounds.width() * scale, master.bounds.height() * scale);
    auto flattened = detail;
    flattened.bounds = detail.bounds.united(masterArea);
    if (flattened.bounds.width() > MaxExtent || flattened.bounds.height() > MaxExtent) {
        throw std::invalid_argument("The combined Master and detail dimensions exceed the 4096-block native export extent.");
    }
    flattened.cells = QVector<Cell>(qsizetype(flattened.bounds.width()) * flattened.bounds.height(), Cell{.present = false});
    const MasterTerrain sampler(master);
    for (int z = flattened.bounds.top(); z <= flattened.bounds.bottom(); ++z) {
        for (int x = flattened.bounds.left(); x <= flattened.bounds.right(); ++x) {
            const QPoint point(x, z);
            if (detail.contains(point)) { flattened.at(point) = detail.at(point); }
            else if (masterArea.contains(point)) { flattened.at(point) = sampler.sample(point); }
        }
    }
    for (auto it = master.groundCover.cbegin(); it != master.groundCover.cend(); ++it) {
        if (!flattened.groundCover.contains(it.key())) {
            flattened.groundCover.insert(it.key(), GroundCoverLayer{.settings = it->settings});
        }
    }
    for (auto it = flattened.groundCover.begin(); it != flattened.groundCover.end(); ++it) {
        const auto detailLayer = detail.groundCover.constFind(it.key());
        const auto masterLayer = master.groundCover.constFind(it.key());
        it->painted.clear();
        if ((detailLayer == detail.groundCover.cend() || detailLayer->painted.isEmpty()) &&
            (masterLayer == master.groundCover.cend() || masterLayer->painted.isEmpty())) { continue; }
        for (int z = flattened.bounds.top(); z <= flattened.bounds.bottom(); ++z) {
            for (int x = flattened.bounds.left(); x <= flattened.bounds.right(); ++x) {
                const QPoint point(x, z);
                const bool painted = detail.contains(point)
                    ? detailLayer != detail.groundCover.cend() && detail.hasGroundCover(*detailLayer, point)
                    : masterLayer != master.groundCover.cend() && masterArea.contains(point) && sampler.groundCover(*masterLayer, point);
                if (!painted) { continue; }
                if (it->painted.isEmpty()) { it->painted.resize(flattened.cells.size()); }
                it->painted.setBit(flattened.index(point));
            }
        }
    }
    for (auto it = master.undergroundPockets.cbegin(); it != master.undergroundPockets.cend(); ++it) {
        if (!flattened.undergroundPockets.contains(it.key())) { flattened.undergroundPockets.insert(it.key(), it.value()); }
    }
    for (auto it = flattened.undergroundPockets.begin(); it != flattened.undergroundPockets.end(); ++it) {
        const auto detailLayer = detail.undergroundPockets.constFind(it.key());
        const auto masterLayer = master.undergroundPockets.constFind(it.key());
        it->painted.clear();
        if ((detailLayer == detail.undergroundPockets.cend() || detailLayer->painted.isEmpty()) &&
            (masterLayer == master.undergroundPockets.cend() || masterLayer->painted.isEmpty())) { continue; }
        for (int z = flattened.bounds.top(); z <= flattened.bounds.bottom(); ++z) {
            for (int x = flattened.bounds.left(); x <= flattened.bounds.right(); ++x) {
                const QPoint point(x, z);
                quint8 value = 0;
                if (detail.contains(point)) {
                    if (detailLayer != detail.undergroundPockets.cend()) { value = detail.pocketIntensity(*detailLayer, point); }
                } else if (masterLayer != master.undergroundPockets.cend() && masterArea.contains(point)) {
                    value = sampler.pockets(*masterLayer, point);
                }
                flattened.setPocketIntensity(it.value(), point, value);
            }
        }
    }
    return flattened;
}

} // namespace wp
