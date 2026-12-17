#pragma once

#include <algorithm>

#include <QtTypes>
#include <cmath>

namespace wp {

class JavaRandom {
public:
    explicit JavaRandom(qint64 seed) : state_(quint64(seed) ^ Multiplier) {}
    void setSeed(qint64 seed) {
        state_ = (quint64(seed) ^ Multiplier) & ((1ULL << 48) - 1);
        hasGaussian_ = false;
    }

    qint64 nextLong() {
        const qint64 high = qint32(next(32));
        const qint64 low = qint32(next(32));
        return qint64((quint64(high) << 32) + quint64(low));
    }
    bool nextBoolean() { return next(1) != 0; }
    qint32 nextInt() { return qint32(next(32)); }
    // Random.nextBytes: four bytes per nextInt, least significant first.
    void nextBytes(quint8 *bytes, int count) {
        for (int i = 0; i < count;) {
            for (qint32 value = nextInt(), n = std::min(count - i, 4); n-- > 0; value >>= 8) { bytes[i++] = quint8(value); }
        }
    }
    float nextFloat() { return next(24) / 16777216.0f; }
    double nextDouble() {
        const quint64 high = next(26);
        return double((high << 27) | next(27)) / 9007199254740992.0;
    }
    double nextGaussian() {
        if (hasGaussian_) {
            hasGaussian_ = false;
            return gaussian_;
        }
        double x, y, radiusSquared;
        do {
            x = nextDouble() * 2 - 1;
            y = nextDouble() * 2 - 1;
            radiusSquared = x * x + y * y;
        } while (radiusSquared >= 1 || radiusSquared == 0);
        const auto scale = std::sqrt((-2 * std::log(radiusSquared)) / radiusSquared);
        gaussian_ = y * scale;
        hasGaussian_ = true;
        return x * scale;
    }
    int nextInt(int bound) {
        if ((bound & (bound - 1)) == 0) { return int(quint64(bound) * next(31) >> 31); }
        quint32 bits, value;
        do {
            bits = next(31);
            value = bits % quint32(bound);
        } while (bits - value + quint32(bound - 1) >= (1U << 31));
        return int(value);
    }

private:
    quint32 next(int bits) {
        state_ = (state_ * Multiplier + 11) & ((1ULL << 48) - 1);
        return quint32(state_ >> (48 - bits));
    }

    static constexpr quint64 Multiplier = 25214903917ULL;
    quint64 state_;
    double gaussian_ = 0;
    bool hasGaussian_ = false;
};

} // namespace wp
