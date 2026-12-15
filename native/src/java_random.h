#pragma once

#include <QtTypes>

namespace wp {

class JavaRandom {
public:
    explicit JavaRandom(qint64 seed) : state_(quint64(seed) ^ Multiplier) {}

    bool nextBoolean() { return next(1) != 0; }
    float nextFloat() { return next(24) / 16777216.0f; }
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
};

} // namespace wp
