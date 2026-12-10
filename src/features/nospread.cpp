#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <cstddef>
#include "../include/sdk.h"
#include "../include/globals.h"
#include "../include/cvars.h"
#include "features.h"
#include "dod_spread_math.h"
#include "dod_prediction_context.h"

// Layout verified against the supplied Steam GoldSrc/DoD DLLs. An unknown
// build is deliberately unsupported: no heuristic detours and no seed guess.
namespace {
constexpr std::size_t kSequence = 0x1408e30;
constexpr std::size_t kMask = 0x31a230;
constexpr std::size_t kCommands = 0x138f508;
constexpr std::size_t kCommandStride = 0x4c;
constexpr std::size_t kAccuracy = 0xca0c0;
constexpr std::size_t kWeaponStride = 348;
byte* engine = nullptr;
byte* client = nullptr;
bool ready = false;
bool have_state = false;
int weapon_id = 0;
int weapon_state = 0;
float health = 0;
int clip = 0;
dod_ns::Accuracy accuracy[41] = {};

// Latest command is retained only for prediction diagnostics, never as the
// seed source for a new command. Replayed/split commands may repeat a seed.
unsigned int last_built_seed = 0;
vec3_t last_built_angles = {};
bool have_built = false;
dod_ns::CommandHistory commands;
const dod_ns::CommandRecord* prediction_command = nullptr;

template<class T> T read(const byte* base, std::size_t offset) {
    T value;
    std::memcpy(&value, base + offset, sizeof(value));
    return value;
}
bool build_matches(byte* base, DWORD stamp, DWORD size, DWORD checksum) {
    if (!base) return false;
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        dos->e_lfanew > 0x1000) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE &&
           nt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
           nt->FileHeader.TimeDateStamp == stamp &&
           nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC &&
           nt->OptionalHeader.SizeOfImage == size &&
           nt->OptionalHeader.CheckSum == checksum;
}
bool operand_matches(byte* base, std::size_t at, const byte* opcode,
                     std::size_t length, std::size_t target) {
    return std::memcmp(base + at, opcode, length) == 0 &&
           read<std::uintptr_t>(base, at + length) ==
           reinterpret_cast<std::uintptr_t>(base + target);
}
bool readable(const void* ptr, std::size_t bytes) {
    MEMORY_BASIC_INFORMATION m = {};
    if (!ptr || !VirtualQuery(ptr, &m, sizeof(m)) || m.State != MEM_COMMIT ||
        (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    const auto offset = reinterpret_cast<std::uintptr_t>(ptr) -
                        reinterpret_cast<std::uintptr_t>(m.BaseAddress);
    return offset <= m.RegionSize && bytes <= m.RegionSize - offset;
}
int current_weapon() {
    // CHud::GetCurrentWeaponId -> CHudAmmo::GetCurrentWeaponId:
    // HUD+0xd05c, current weapon pointer at +0x1c, id at +0x9c.
    const byte* w = read<const byte*>(client, 0x1080b0 + 0xd05c + 0x1c);
    return readable(w, 0xa0) ? read<int>(w, 0x9c) : -1;
}
// cv_nospread 2 enables a bounded runtime report, including rejected commands.
// This does not bypass a failing validity check or fabricate compensation.
void diagnose(const char* stage, const usercmd_t* cmd, int active) {
    if (!cv_nospread || cv_nospread->value < 2.0f) return;
    static DWORD last_tick = 0;
    static bool first = true;
    const DWORD now = GetTickCount();
    if (!first && DWORD(now - last_tick) < 2000) return;
    first = false;
    last_tick = now;
    unsigned seed = 0, mask = 0;
    int connected = -1, demo = -1, observed = -1, selected = -1;
    const void* expected = nullptr;
    if (ready) {
        seed = read<unsigned>(engine, kSequence);
        mask = read<unsigned>(engine, kMask);
        connected = read<int>(engine, 0x1408de0);
        demo = read<int>(engine, 0x140e9f4);
        observed = read<int>(client, 0xe88d4);
        selected = current_weapon();
        if (mask <= 63) expected = engine + kCommands + (seed & mask)*kCommandStride;
    }
    std::printf("[ns-diag] stage=%s active=%d ready=%d conn=%d demo=%d "
                "seed=%u mask=%u cmd=%p expected=%p cv=%.1f buttons=0x%x "
                "have_state=%d weapon=%d hud_weapon=%d health=%.1f clip=%d "
                "pmove=%p dead=%d spectator=%d observer=%d select=%d roll=%.4f\n",
                stage, active, ready, connected, demo, seed, mask,
                static_cast<const void*>(cmd), expected, cv_nospread->value,
                cmd ? unsigned(static_cast<unsigned short>(cmd->buttons)) : 0,
                have_state, weapon_id, selected, health, clip, static_cast<void*>(i_pmove),
                i_pmove ? int(i_pmove->dead) : -1,
                i_pmove ? int(i_pmove->spectator) : -1,
                observed, cmd ? int(cmd->weaponselect) : -1,
                cmd ? cmd->viewangles.z : 0.0f);
}

} // namespace

void nospread_recon() {
    engine = static_cast<byte*>(hw);
    client = reinterpret_cast<byte*>(client_dll);
    ready = false;
    have_state = have_built = false;
    commands = {};
    prediction_command = nullptr;
    static_assert(sizeof(void*) == 4, "DoD profile is x86 only");
    static_assert(sizeof(usercmd_t) == 0x34, "usercmd ABI mismatch");
    static_assert(offsetof(usercmd_t, viewangles) == 4, "usercmd ABI mismatch");
    static_assert(offsetof(usercmd_t, buttons) == 0x1e, "usercmd ABI mismatch");
    if (!build_matches(engine, 0x670493da, 0x14aa000, 0x3799ef) ||
        !build_matches(client, 0x5f28ce96, 0x1b4000, 0xf0c77)) {
        std::printf("[ns] unsupported DLL build; command compensation disabled\n");
        return;
    }
    const byte and_ecx[] = {0x23, 0x0d}, add_edi[] = {0x81, 0xc7};
    const byte fld[] = {0xd9, 0x05}, load_ecx[] = {0x8b, 0x0d};
    // Check relocated instructions as well as PE metadata.
    if (!operand_matches(engine, 0x1a3b90, and_ecx, 2, kSequence) ||
        !operand_matches(engine, 0x1a3bb3, add_edi, 2, kCommands) ||
        !operand_matches(client, 0x11a00, fld, 2, 0xea47c) ||
        !operand_matches(client, 0x22ba0, load_ecx, 2, 0xe88dc) ||
        std::memcmp(client + kAccuracy + 3*kWeaponStride,
                    "models/p_colt.mdl", 18) != 0) {
        std::printf("[ns] DLL instruction/layout validation failed; disabled\n");
        return;
    }
    for (int id = 0; id < 41; ++id) {
        const std::size_t at = kAccuracy + id*kWeaponStride + 336;
        accuracy[id] = read<dod_ns::Accuracy>(client, at);
    }
    ready = true;
    std::printf("[ns] ABI v3: weapon_data=%u local_state=%u weapondata_offset=%u\n",
                unsigned(sizeof(weapon_data_t)), unsigned(sizeof(local_state_t)),
                unsigned(offsetof(local_state_t, weapondata)));
    std::printf("[ns] verified Steam DoD profile: outgoing command seed, "
                "live weapon table; first-bullet compensation (MG42 seed+0)\n");
}

bool nospread_supported_dod() { return ready; }

void nospread_begin_prediction(const local_state_t* from, const usercmd_t* cmd,
                               unsigned int seed, int runfuncs) {
    prediction_command = nullptr;
    if (!ready || !from || !cmd || !runfuncs || !cv_nospread ||
        cv_nospread->value == 0.0f) return;
    prediction_command = commands.find(seed, from->client.m_iId,
                                      {cmd->viewangles.x, cmd->viewangles.y});
    if (cv_nospread->value >= 2.0f && (cmd->buttons & IN_ATTACK)) {
        static unsigned logged = 0;
        if (logged++ < 32)
            std::printf("[ns-predict] seed=%u weapon=%d matched_command=%d\n",
                        seed, from->client.m_iId, prediction_command != nullptr);
    }
}

void nospread_end_prediction() { prediction_command = nullptr; }

bool nospread_event_angles(const float* original, float* corrected,
                           unsigned short event, float x, float y) {
    dod_ns::Angles angles;
    if (!ready || !original || !corrected ||
        !dod_ns::event_angles(prediction_command, angles)) return false;
    corrected[0] = angles.pitch;
    corrected[1] = angles.yaw;
    corrected[2] = 0.0f;
    if (cv_nospread && cv_nospread->value >= 2.0f) {
        static unsigned logged = 0;
        // Bounded capture of actual prediction-event payloads. These remain
        // unchanged: rotating the basis must never zero the spread payload.
        if (logged++ < 96) {
            const auto& r = *prediction_command;
            const bool match = std::abs(x-r.spread.x) < 0.000001f &&
                               std::abs(y-r.spread.y) < 0.000001f;
            std::printf("[ns-event] seed=%u weapon=%d event=%u "
                        "original=(%.5f,%.5f) command=(%.5f,%.5f) "
                        "payload=(%.6f,%.6f) model=(%.6f,%.6f) primary_match=%d\n",
                        r.seed, r.weapon, unsigned(event), original[0], original[1],
                        angles.pitch, angles.yaw, x, y, r.spread.x, r.spread.y, match);
        }
    }
    return true;
}

void nospread_observe_state(const local_state_t* to, const usercmd_t* cmd,
                           unsigned int seed) {
    if (!ready || !to || !cmd) return;
    // Validate the id before indexing weapondata, including during map changes.
    const int id = to->client.m_iId;
    have_state = id > 0 && id < MAX_WEAPONS;
    if (cv_nospread && cv_nospread->value >= 2.0f) {
        static int previous_id = -999, logged = 0;
        if (id != previous_id && logged++ < 32) {
            previous_id = id;
            std::printf("[ns-state] seed=%u weapon=%d valid=%d health=%.1f clip=%d\n",
                        seed, id, have_state, to->client.health,
                        have_state ? to->weapondata[id].m_iClip : -1);
        }
    }
    if (!have_state) return;
    weapon_id = id;
    weapon_state = to->weapondata[id].m_iWeaponState;
    health = to->client.health;
    clip = to->weapondata[id].m_iClip;
    if (have_built && cmd->viewangles.x == last_built_angles.x &&
        cmd->viewangles.y == last_built_angles.y) {
        static int logged = 0;
        if (logged++ < 12)
            std::printf("[ns-check] built=%u predicted=%u match=%d\n",
                        last_built_seed, seed, last_built_seed == seed);
    }
}

void nospread_on_createmove(usercmd_t* cmd, int active) {
    if (!ready || !cmd || !active) { diagnose("entry", cmd, active); return; }
    if (read<int>(engine, 0x1408de0) != 5 || // ca_active
        read<int>(engine, 0x140e9f4) != 0) { // demo playback
        have_state = have_built = false;
        commands = {};
        prediction_command = nullptr;
        diagnose("connection_or_demo", cmd, active);
        return;
    }
    const auto seed = read<unsigned int>(engine, kSequence);
    const auto mask = read<unsigned int>(engine, kMask);
    if (mask == 0 || mask > 63 || (mask & (mask + 1u)) != 0) {
        diagnose("mask", cmd, active); return;
    }
    // CL_Move passes the current ring entry to CL_CreateMove before incrementing
    // outgoing_sequence. The same sequence is passed to CL_RunUsercmd/PRNG.
    if (reinterpret_cast<byte*>(cmd) !=
        engine + kCommands + (seed & mask)*kCommandStride) {
        diagnose("command_ring", cmd, active); return;
    }

    if (!cv_nospread || cv_nospread->value == 0.0f) return;
    if (!(cmd->buttons & IN_ATTACK)) { diagnose("not_attacking", cmd, active); return; }
    if (!have_state) { diagnose("prediction_state", cmd, active); return; }
    if (health <= 0) { diagnose("health", cmd, active); return; }
    if (clip <= 0) { diagnose("clip", cmd, active); return; }
    if (!i_pmove || i_pmove->dead || i_pmove->spectator ||
        read<int>(client, 0xe88d4) != 0) {
        diagnose("player_state", cmd, active); return;
    }
    if (cmd->weaponselect || current_weapon() != weapon_id) {
        diagnose("weapon_selection", cmd, active); return;
    }
    if (!dod_ns::firearm(weapon_id) || std::abs(cmd->viewangles.z) > 0.001f) {
        diagnose("weapon_or_roll", cmd, active); return;
    }
    const bool deployed = read<int>(client, 0xe88dc) == 2 ||
                          read<int>(client, 0xea46c) == 2;
    const float fov = read<float>(client, 0xea47c);
    const vec3_t v = i_pmove->velocity;
    const double speed2 = double(v.x)*v.x + double(v.y)*v.y + double(v.z)*v.z;
    if (!std::isfinite(speed2) || !std::isfinite(fov)) {
        diagnose("nonfinite_state", cmd, active); return;
    }
    const float cone = dod_ns::cone(weapon_id, weapon_state, deployed,
                                    fov > 0.0f, speed2 > 45.0*45.0, accuracy);
    if (!std::isfinite(cone) || cone < 0 || cone > 1) {
        diagnose("cone", cmd, active); return;
    }
    const auto spread = dod_ns::spread(seed, cone);
    dod_ns::Angles corrected;
    if (!dod_ns::inverse({cmd->viewangles.x, cmd->viewangles.y}, spread, corrected)) {
        diagnose("angle_limit", cmd, active); return;
    }
    commands.store(seed, weapon_id, {cmd->viewangles.x, cmd->viewangles.y},
                   corrected, spread);
    cmd->viewangles.x = corrected.pitch;
    cmd->viewangles.y = corrected.yaw;
    last_built_seed = seed;
    last_built_angles = cmd->viewangles;
    have_built = true;
    diagnose("applied", cmd, active);
    static int logged = 0;
    if (logged++ < 24)
        std::printf("[ns-cmd] seed=%u weapon=%d cone=%.6f spread=(%.6f,%.6f)\n",
                    seed, weapon_id, cone, spread.x, spread.y);
}
