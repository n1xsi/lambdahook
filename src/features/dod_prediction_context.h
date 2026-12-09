#pragma once
#include "dod_spread_math.h"

namespace dod_ns {
struct CommandRecord {
    bool valid = false;
    std::uint32_t seed = 0;
    int weapon = 0;
    Angles target = {}, command = {};
    Spread spread = {};
};
struct CommandHistory {
    CommandRecord records[64] = {};
    void store(std::uint32_t seed, int weapon, Angles target, Angles command, Spread spread) {
        records[seed & 63u] = {true, seed, weapon, target, command, spread};
    }
    const CommandRecord* find(std::uint32_t seed, int weapon, Angles command) const {
        const auto& r = records[seed & 63u];
        if (!r.valid || r.seed != seed || r.weapon != weapon ||
            !std::isfinite(command.pitch) || !std::isfinite(command.yaw) ||
            std::abs(r.command.pitch - command.pitch) > 0.0001f ||
            std::abs(std::remainder(r.command.yaw-command.yaw,360.0f)) > 0.0001f)
            return nullptr;
        return &r;
    }
};
inline bool event_angles(const CommandRecord* record, Angles& angles) {
    if (!record) return false;
    angles = record->command;
    return true;
}
} // namespace dod_ns
