#pragma once
#include <cmath>
#include <cstdint>

// DoD 1.3 shared-random spread and its inverse. No engine state or hooks.
namespace dod_ns {
static const unsigned int seed_table[256] = {
    28985, 27138, 26457, 9451, 17764, 10909, 28790, 8716, 6361, 4853, 17798, 21977, 19643, 20662, 10834, 20103,
    27067, 28634, 18623, 25849, 8576, 26234, 23887, 18228, 32587, 4836, 3306, 1811, 3035, 24559, 18399, 315,
    26766, 907, 24102, 12370, 9674, 2972, 10472, 16492, 22683, 11529, 27968, 30406, 13213, 2319, 23620, 16823,
    10013, 23772, 21567, 1251, 19579, 20313, 18241, 30130, 8402, 20807, 27354, 7169, 21211, 17293, 5410, 19223,
    10255, 22480, 27388, 9946, 15628, 24389, 17308, 2370, 9530, 31683, 25927, 23567, 11694, 26397, 32602, 15031,
    18255, 17582, 1422, 28835, 23607, 12597, 20602, 10138, 5212, 1252, 10074, 23166, 19823, 31667, 5902, 24630,
    18948, 14330, 14950, 8939, 23540, 21311, 22428, 22391, 3583, 29004, 30498, 18714, 4278, 2437, 22430, 3439,
    28313, 23161, 25396, 13471, 19324, 15287, 2563, 18901, 13103, 16867, 9714, 14322, 15197, 26889, 19372, 26241,
    31925, 14640, 11497, 8941, 10056, 6451, 28656, 10737, 13874, 17356, 8281, 25937, 1661, 4850, 7448, 12744,
    21826, 5477, 10167, 16705, 26897, 8839, 30947, 27978, 27283, 24685, 32298, 3525, 12398, 28726, 9475, 10208,
    617, 13467, 22287, 2376, 6097, 26312, 2974, 9114, 21787, 28010, 4725, 15387, 3274, 10762, 31695, 17320,
    18324, 12441, 16801, 27376, 22464, 7500, 5666, 18144, 15314, 31914, 31627, 6495, 5226, 31203, 2331, 4668,
    12650, 18275, 351, 7268, 31319, 30119, 7600, 2905, 13826, 11343, 13053, 15583, 30055, 31093, 5067, 761,
    9685, 11070, 21369, 27155, 3663, 26542, 20169, 12161, 15411, 30401, 7580, 31784, 8985, 29367, 20989, 14203,
    29694, 21167, 10337, 1706, 28578, 887, 3373, 19477, 14382, 675, 7033, 15111, 26138, 12252, 30996, 21409,
    25678, 18555, 13256, 23316, 22407, 16727, 991, 9236, 5373, 29402, 6117, 15241, 27715, 19291, 19888, 19847
};
inline float shared_float(std::uint32_t seed) {
    // The low eight bits of floatbits(-0.5) + floatbits(0.5) are zero.
    std::uint32_t state = seed_table[seed & 255u];
    std::uint32_t value = 0;
    for (int i = 0; i < 3; ++i) {
        state *= 69069u;
        state += seed_table[state & 255u];
        value = ++state & 0x0fffffffu;
    }
    return -0.5f + float(value & 65535u) / 65536.0f;
}
struct Spread { float x, y; };
inline Spread spread(std::uint32_t seed, float cone) {
    return {(shared_float(seed) + shared_float(seed + 1u)) * cone,
            (shared_float(seed + 2u) + shared_float(seed + 3u)) * cone};
}
struct Angles { float pitch, yaw; };
inline bool inverse(Angles target, Spread s, Angles& result) {
    constexpr double rad = 3.14159265358979323846 / 180.0;
    if (!std::isfinite(target.pitch) || !std::isfinite(target.yaw) ||
        !std::isfinite(s.x) || !std::isfinite(s.y) ||
        std::abs(target.pitch) > 89.0f) return false;
    // Solve normalize(F(p,y) + s.x*R(p,y) + s.y*U(p,y)) == F(target).
    const double length = std::sqrt(1.0 + double(s.x)*s.x + double(s.y)*s.y);
    const double q = length * std::sin(target.pitch * rad) /
                     std::sqrt(1.0 + double(s.y)*s.y);
    if (std::abs(q) > 1.0) return false; // no solution with zero roll
    const double a = std::asin(q), phase = std::atan(double(s.y));
    const double candidates[] = {phase + a, phase + 3.14159265358979323846 - a};
    for (double p : candidates) {
        p = std::remainder(p, 2.0 * 3.14159265358979323846);
        if (std::abs(p / rad) > 89.0) continue;
        const double forward_xy = std::cos(p) + s.y * std::sin(p);
        result = {float(p / rad), float(std::remainder(
            target.yaw + std::atan2(double(s.x), forward_xy) / rad, 360.0))};
        return true;
    }
    return false; // do not clamp an unsolvable correction and claim accuracy
}
inline bool firearm(int id) {
    return (id >= 3 && id <= 12) || id == 17 || id == 18 ||
           (id >= 20 && id <= 28);
}
struct Accuracy { float base, moving, alternate; };
inline float cone(int id, int state, bool deployed, bool zoomed,
                  bool moving, const Accuracy* table) {
    float value = table[id].base;
    const bool bipod = id == 11 || id == 17 || id == 18 || id == 21 || id == 27;
    if (bipod && deployed) value = table[id].alternate;
    if ((id == 6 || id == 9) && zoomed) value = table[id].alternate;
    if (id == 25 && (state & 1))
        value = zoomed ? table[38].alternate : table[38].base;
    if (id == 23)
        value = (state & 1) ? (zoomed ? 0.008f : table[id].base)
                           : (deployed ? table[id].alternate : table[id].base);
    if (moving && !(bipod && deployed)) value += table[id].moving;
    return value;
}
} // namespace dod_ns
