#pragma once

#include "java_random.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace wp {

class PerlinNoise {
public:
    explicit PerlinNoise(qint64 seed) {
        JavaRandom random(seed);
        std::iota(permutation_.begin(), permutation_.end(), 0);
        for (int i = 255; i >= 0; --i) { std::swap(permutation_[i], permutation_[random.nextInt(i + 1)]); }
    }

    std::array<quint16, 256> permutationPairs() const {
        std::array<quint16, 256> pairs{};
        for (int i = 0; i < int(pairs.size()); ++i) {
            pairs[i] = perm(i) | (perm(i + 1) << 8);
        }
        return pairs;
    }

    float sample(double x, double y) const {
        const double floorX = std::floor(x), floorY = std::floor(y);
        const int ix = coordinateIndex(floorX), iy = coordinateIndex(floorY);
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
        const int ix = coordinateIndex(floorX), iy = coordinateIndex(floorY), iz = coordinateIndex(floorZ);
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
    static int coordinateIndex(double floor) {
        if (std::isnan(floor)) { return 0; }
        return int(std::clamp(floor, double(std::numeric_limits<qint32>::min()),
                            double(std::numeric_limits<qint32>::max()))) & 255;
    }
    static float fade(float t) { return (t * t * t) * std::fma(t, std::fma(t, 6.0f, -15.0f), 10.0f); }
    static float interpolate(float t, float a, float b) { return std::fma(b - a, t, a); }
    int perm(int index) const { return permutation_[index & 255]; }
    static constexpr float Gradients[16][3]{
        {1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0}, {1, 0, 1}, {-1, 0, 1}, {1, 0, -1}, {-1, 0, -1},
        {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}, {1, 1, 0}, {0, -1, 1}, {-1, 1, 0}, {0, -1, -1}
    };
    std::array<int, 256> permutation_;
};

} // namespace wp
