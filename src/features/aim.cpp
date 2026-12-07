#include <cmath>
#include <cstdio>
#include <cstring>
#include <windows.h>

#include "../include/sdk.h"
#include "../include/util.h"
#include "../include/entityutil.h"
#include "../include/mathutil.h"
#include "../include/cvars.h"
#include "features.h"

/* Game units to add to the entity origin to get the head */
#define HEAD_OFFSET 25.f

/* Scale factor for aim punch */
#define AIM_PUNCH_MULT 2

static bool is_visible(vec3_t start, vec3_t end, int target_idx) {
    if (!i_engine || !i_engine->pEventAPI || !localplayer)
        return false;

    event_api_t* ev = i_engine->pEventAPI;

    /* Client-side trace with ALL players made solid, following the SDK
     * pattern (cl_dll/ev_hldm.cpp). i_pmove->physents only contains the world
     * during prediction, so a raw PM_TraceLine can never hit a player.
     * Hull 2 + PM_NORMAL = point trace, same as the SDK bullet trace. */
    pmtrace_t tr;
    memset(&tr, 0, sizeof(tr));

    const int num_phys_before = i_pmove ? i_pmove->numphysent : -1;
    /* cl_solid_players cvar value: hw.dll 0x10319fec (VA 0x10319fec, base
     * 0x10000000) gates EV_SetSolidPlayers. */
    const float solid_players_val = hw ? *(float*)((byte*)hw + 0x319fec) : -1.0f;

    ev->EV_SetUpPlayerPrediction(false, 1);
    const int num_phys_after_setup = i_pmove ? i_pmove->numphysent : -1;
    ev->EV_PushPMStates();
    ev->EV_SetSolidPlayers(localplayer->index - 1);
    const int num_phys_after_solid = i_pmove ? i_pmove->numphysent : -1;
    ev->EV_SetTraceHull(2);
    ev->EV_PlayerTrace(start, end, PM_NORMAL, -1, &tr);
    const int hit = ev->EV_IndexFromTrace(&tr);
    ev->EV_PopPMStates();

    /* Nothing blocked the ray, or the first thing hit is the target itself. */
    const bool visible = (tr.fraction >= 1.0f) || (hit == target_idx);

    static int vis_log = 0;
    if (!visible && vis_log < 30) {
        vis_log++;
        printf("  vis#%d: tgt=%d hit=%d frac=%.3f ent=%d start=(%.1f,%.1f,%.1f) "
               "end=(%.1f,%.1f,%.1f) endpos=(%.1f,%.1f,%.1f) "
               "all=%d start_solid=%d phys=%d/%d/%d solid_cvar=%.2f\n",
               vis_log, target_idx, hit, tr.fraction, tr.ent,
               start.x, start.y, start.z, end.x, end.y, end.z,
               tr.endpos.x, tr.endpos.y, tr.endpos.z,
               tr.allsolid, tr.startsolid, num_phys_before,
               num_phys_after_setup, num_phys_after_solid, solid_players_val);
        fflush(stdout);
    }

    return visible;
}

/* Diagnostic counters filled by get_closest_delta each frame, read by
 * aimbot() for logging. Reset on every call. */
static int g_dbg_total = 0;   /* alive, enemy-team players scanned */
static int g_dbg_vis   = 0;   /* of those, the ones we can see */
static int g_dbg_tgt   = -1;  /* index of the chosen target (-1 = none) */
static vec3_t g_dbg_eye = { 0, 0, 0 };
static vec3_t g_dbg_head = { 0, 0, 0 };
static vec3_t g_dbg_viewheight = { 0, 0, 0 };

static vec3_t get_closest_delta(vec3_t viewangles) {
    /* Compensate aim punch. We get g_punchAngles from CalcRefdef hook */
    viewangles.x += g_punchAngles.x * AIM_PUNCH_MULT;
    viewangles.y += g_punchAngles.y * AIM_PUNCH_MULT;
    viewangles.z += g_punchAngles.z * AIM_PUNCH_MULT;

    vec3_t view_height;
    i_engine->pEventAPI->EV_LocalPlayerViewheight(view_height);
    vec3_t local_eyes = vec_add(localplayer->origin, view_height);
    vec_copy(g_dbg_viewheight, view_height);
    vec_copy(g_dbg_eye, local_eyes);
    vec_copy(g_dbg_head, vec3(0, 0, 0));

    /* These 2 vars are used to store the best target across iterations.
     * Silent aim has NO FOV gate: every visible enemy is a candidate and we
     * keep the one with the smallest angular delta from the current aim. The
     * crosshair position is irrelevant, so we never restrict by cv_aimbot_fov. */
    float best_fov    = 1e9f;
    vec3_t best_delta = { 0, 0, 0 };
    int best_idx = -1;

    g_dbg_total = 0;
    g_dbg_vis   = 0;

    for (int i = 1; i <= i_engine->GetMaxClients(); i++) {
        cl_entity_t* ent = get_player(i);

        if (!is_alive(ent) || is_friend(ent))
            continue;

        g_dbg_total++;

        /* TODO: Get bones origin instead of calculating from ent origin */
        vec3_t head_pos = ent->origin;
        if (ent->curstate.usehull != 1) /* Get head if not crouched */
            head_pos.z += HEAD_OFFSET;

        if (g_dbg_total == 1)
            vec_copy(g_dbg_head, head_pos);

        if (!is_visible(local_eyes, head_pos, i)) /* We can't see player */
            continue;

        g_dbg_vis++;

        const vec3_t enemy_angle = vec_to_ang(vec_sub(head_pos, local_eyes));

        vec3_t delta = vec_sub(enemy_angle, viewangles);
        vec_norm(&delta);
        ang_clamp(&delta);

        float fov = hypotf(delta.x, delta.y);
        if (fov < best_fov) {
            best_fov = fov;
            vec_copy(best_delta, delta);
            vec_copy(g_dbg_head, head_pos);
            best_idx = i;
        }
    }

    g_dbg_tgt = best_idx;
    return best_delta;
}

void aimbot(usercmd_t* cmd) {
    /* Master toggle: cv_aimbot gates both the ordinary and the silent mode. */
    if (!CVAR_ON(aimbot))
        return;

    /* Engine overwrites cmd->buttons after CL_CreateMove, so check
     * physical mouse state instead */
    bool attacking = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (!attacking)
        return;

    bool can = can_shoot();
    bool silent = CVAR_ON(psilent);

    /* Base aim direction we correct from.
     *  - silent:  the command's own viewangles (what the server will use)
     *  - ordinary: the engine's current viewangles (what the crosshair uses) */
    vec3_t base;
    if (silent)
        vec_copy(base, cmd->viewangles);
    else
        i_engine->GetViewAngles(base);

    vec3_t best_delta = get_closest_delta(base);
    bool found = (g_dbg_tgt >= 0);

    /* Rate-limited diagnostic: tells us whether the gate opened, a target was
     * found, and what got written. Read C:\lambdahook-log.txt after testing. */
    static int aim_log = 0;
    if (aim_log < 150) {
        aim_log++;
        printf("  aim#%d: mode=%s can_shoot=%d total=%d vis=%d tgt=%d "
               "delta=(%.3f,%.3f,%.3f) base=(%.3f,%.3f,%.3f) "
               "lp=(%.1f,%.1f,%.1f) vo=(%.1f,%.1f,%.1f) eye=(%.1f,%.1f,%.1f) "
               "head=(%.1f,%.1f,%.1f) punch=(%.2f,%.2f)\n",
               aim_log, silent ? "silent" : "visible", can,
               g_dbg_total, g_dbg_vis, g_dbg_tgt,
               best_delta.x, best_delta.y, best_delta.z,
               base.x, base.y, base.z,
               localplayer ? localplayer->origin.x : 0.f,
               localplayer ? localplayer->origin.y : 0.f,
               localplayer ? localplayer->origin.z : 0.f,
               g_dbg_viewheight.x, g_dbg_viewheight.y, g_dbg_viewheight.z,
               g_dbg_eye.x, g_dbg_eye.y, g_dbg_eye.z,
               g_dbg_head.x, g_dbg_head.y, g_dbg_head.z,
               g_punchAngles.x, g_punchAngles.y);
        fflush(stdout);
    }

    if (!can || !found)
        return;

    if (silent) {
        /* SILENT aim: apply the correction to cmd->viewangles only. The server
         * derives the bullet direction from cmd->viewangles, while the visible
         * crosshair is driven by cl.viewangles (which we leave untouched).
         * Deliberately do NOT call SetViewAngles here — that would move the
         * local view and produce the visible "magnet"/snap. */
        cmd->viewangles.x += best_delta.x;
        cmd->viewangles.y += best_delta.y;
        cmd->viewangles.z += best_delta.z;
    } else {
        /* ORDINARY aim: move the local view onto the target (classic magnet). */
        base.x += best_delta.x;
        base.y += best_delta.y;
        base.z += best_delta.z;
        i_engine->SetViewAngles(base);
    }
}
