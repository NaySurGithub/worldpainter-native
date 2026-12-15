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
                {"minecraft:gold_ore", 0, 255, 3, random.nextLong()}, {"minecraft:ancient_debris", 0, 255, 1, random.nextLong()}}};
    }
    if (key == End) { return {.terrainSeed = seed}; }
    return {.terrainSeed = seed, .minimumTopDepth = 3, .topDepthVariation = 4, .coverSteepTerrain = true,
        .resourceMinimum = 8, .deposits = {
            {"minecraft:dirt", 0, MaxY, 57, random.nextLong()}, {"minecraft:gravel", MinY, MaxY, 28, random.nextLong()},
            {"minecraft:gold_ore", MinY, 31, 1, random.nextLong()}, {"minecraft:iron_ore", MinY, MaxY, 6, random.nextLong()},
            {"minecraft:coal_ore", 0, MaxY, 10, random.nextLong()}, {"minecraft:lapis_ore", MinY, 31, 1, random.nextLong()},
            {"minecraft:diamond_ore", MinY, 15, 1, random.nextLong()}, {"minecraft:redstone_ore", MinY, 15, 8, random.nextLong()},
            {"minecraft:water", MinY, MaxY, 1, random.nextLong()}, {"minecraft:lava", MinY, 15, 2, random.nextLong()},
            {"minecraft:emerald_ore", 64, MaxY, 1, random.nextLong()}, {"minecraft:copper_ore", 0, 88, 6, random.nextLong()}
        }};
}

World generateUpstreamTerrain(QString name, QRect tiles, qint64 seed, const TileFactorySettings &settings) {
    if (tiles.width() < 1 || tiles.height() < 1 || tiles.width() > MaxExtent / TileSize ||
        tiles.height() > MaxExtent / TileSize || tiles.left() < -234375 || tiles.top() < -234375 ||
        tiles.right() >= 234375 || tiles.bottom() >= 234375 || settings.waterLevel < MinY ||
        settings.waterLevel > MaxY || !std::isfinite(settings.range) || settings.range < 0 ||
        !std::isfinite(settings.scale) || settings.scale < 0.001) {
        throw std::invalid_argument("Invalid WorldPainter tile factory bounds or settings.");
    }
    const QRect bounds(tiles.x() * TileSize, tiles.y() * TileSize, tiles.width() * TileSize, tiles.height() * TileSize);
    World world{std::move(name), seed, settings.waterLevel, bounds, bounds.center(), {}};
    world.cells.resize(qsizetype(bounds.width()) * bounds.height());
    world.surfaceSettings = defaultSurfaceSettings(seed);
    const PerlinNoise noise(seed);
    JavaRandom random(settings.themeRandomSeed);
    for (int tx = tiles.left(); tx <= tiles.right(); ++tx) {
        for (int tz = tiles.top(); tz <= tiles.bottom(); ++tz) {
            for (int x = 0; x < TileSize; ++x) {
                for (int z = 0; z < TileSize; ++z) {
                    const QPoint point(tx * TileSize + x, tz * TileSize + z);
                    double exact = settings.baseHeight;
                    if (settings.shape == TileFactorySettings::Shape::Noise) {
                        exact += (noise.sample(point.x() / double(LargeBlobs) / settings.scale,
                                               point.y() / double(LargeBlobs) / settings.scale) + 0.5) * settings.range;
                    }
                    const float limited = std::clamp(float(exact), float(MinY), float(MaxY));
                    const int raw = int((limited - MinY) * 256);
                    auto &cell = world.at(point);
                    cell.height = raw / 256.0f + MinY;
                    cell.water = settings.waterLevel;
                    const int rounded = int(std::floor(double(cell.height) + 0.5));
                    cell.terrain = chooseTerrain(x, z, rounded, settings, noise);
                    if (settings.floodWithLava) { cell.layers |= quint8(Layer::Lava); }
                    if (frost(rounded, settings.waterLevel, random)) { cell.layers |= quint8(Layer::Frost); }
                }
            }
        }
    }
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

} // namespace wp
