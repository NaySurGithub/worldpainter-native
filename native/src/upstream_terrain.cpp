// Native implementation of WorldPainter's flat and noise tile factories and default terrain theme.
#include "upstream_terrain.h"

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

class JavaRandom {
public:
    explicit JavaRandom(qint64 seed) : state_(quint64(seed) ^ Multiplier) {}
    int nextInt(int bound) {
        if ((bound & (bound - 1)) == 0) { return int(quint64(bound) * next31() >> 31); }
        quint32 bits, value;
        do {
            bits = next31();
            value = bits % quint32(bound);
        } while (bits - value + quint32(bound - 1) >= (1U << 31));
        return int(value);
    }
private:
    quint32 next31() {
        state_ = (state_ * Multiplier + 11) & ((1ULL << 48) - 1);
        return quint32(state_ >> 17);
    }
    static constexpr quint64 Multiplier = 25214903917ULL;
    quint64 state_;
};

class PerlinNoise {
public:
    explicit PerlinNoise(qint64 seed) {
        JavaRandom random(seed);
        std::iota(permutation_.begin(), permutation_.end(), 0);
        for (int i = 255; i >= 0; --i) { std::swap(permutation_[i], permutation_[random.nextInt(i + 1)]); }
    }

    float sample(double x, double y) const {
        const double floorX = std::floor(x), floorY = std::floor(y);
        const int ix = int(floorX), iy = int(floorY);
        const float fx = float(x - floorX), fy = float(y - floorY);
        auto alongY = [&](int cx, float dx) {
            const int column = perm(cx) + iy;
            const auto &a = Gradients[perm(perm(column)) & 15];
            const auto &b = Gradients[perm(perm(column + 1)) & 15];
            return interpolate(fade(fy), std::fma(dx, a[0], fy * a[1]), std::fma(dx, b[0], (fy - 1) * b[1]));
        };
        return float(interpolate(fade(fx), alongY(ix, fx), alongY(ix + 1, fx - 1)) * 0.5);
    }

    float sample(double x, double y, double z) const {
        const double floorX = std::floor(x), floorY = std::floor(y), floorZ = std::floor(z);
        const int ix = int(floorX), iy = int(floorY), iz = int(floorZ);
        const float fx = float(x - floorX), fy = float(y - floorY), fz = float(z - floorZ);
        auto alongZ = [&](int cx, int cy, float dx, float dy) {
            const int column = perm(perm(cx) + cy) + iz;
            const auto &a = Gradients[perm(column) & 15];
            const auto &b = Gradients[perm(column + 1) & 15];
            return interpolate(fade(fz), std::fma(dx, a[0], std::fma(dy, a[1], fz * a[2])),
                               std::fma(dx, b[0], std::fma(dy, b[1], (fz - 1) * b[2])));
        };
        const auto low = interpolate(fade(fy), alongZ(ix, iy, fx, fy), alongZ(ix, iy + 1, fx, fy - 1));
        const auto high = interpolate(fade(fy), alongZ(ix + 1, iy, fx - 1, fy), alongZ(ix + 1, iy + 1, fx - 1, fy - 1));
        return float(interpolate(fade(fx), low, high) * 0.4824607142760952);
    }
private:
    static float fade(float t) { return (t * t * t) * std::fma(t, std::fma(t, 6.0f, -15.0f), 10.0f); }
    static float interpolate(float t, float a, float b) { return std::fma(b - a, t, a); }
    int perm(int index) const { return permutation_[index & 255]; }
    static constexpr float Gradients[16][3]{
        {1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0}, {1, 0, 1}, {-1, 0, 1}, {1, 0, -1}, {-1, 0, -1},
        {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}, {1, 1, 0}, {0, -1, 1}, {-1, 1, 0}, {0, -1, -1}
    };
    std::array<int, 256> permutation_;
};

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

} // namespace wp
