#include "../include/sdk.h"
#include "../include/cvars.h"
#include "../include/globals.h"
#include "../include/mathutil.h"
#include "../include/util.h"
#include "../include/entityutil.h"

#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <GL/gl.h>

/*----------------------------------------------------------------------------*/
/* Constants                                                                  */

#define GE_MAX_ENTS       2048
#define GE_MAX_TRACKED    32
#define GE_MAX_TRAJ       256
#define GE_SIM_DT         0.025f
/* Fallback fuse if cv_grenade_fuse is unset/invalid. DoD: ShootPickup sets
 * dmgtime = time + 5.0 and the 0.1s think tick detonates right after, so a
 * real grenade explodes ~5.1-5.2s after it spawns (throw). */
#define GE_DEFAULT_FUSE   5.1f
#define GE_DEFAULT_GRAVITY 800.0f
#define GE_STOP_SPEED     60.0f
#define GE_CIRCLE_RADIUS  450.0f   /* default visual radius = real DoD (cv_grenade_circle) */
#define GE_CIRCLE_SEGS    24
#define GE_PI             3.14159265358979f
/* Throw-preview defaults. Throw speed is empirical from DoD flight data
 * (~650-700 u/s horizontal); override with cv_grenade_throw_speed. The
 * preview reuses the same bounce sim as live grenades; gravity/friction are
 * the standard GoldSrc projectile values. */
#define GE_DEFAULT_THROW_SPEED 700.0f
#define GE_PREVIEW_GRAVITY     1.0f
#define GE_PREVIEW_FRICTION    0.8f
/* Verified against DoD source + binary: gSkillData.plrDmgHandGrenade = 180.0
 * (dod.dll writes 0x43340000 to 0x10142574), and RadiusDamage uses
 * radius = dmg * 2.5 for DMG_BLAST -> 450. Linear falloff:
 * dmg * (1 - dist / radius); point-blank (<10 units) always full damage. */
#define GE_DMG_BASE       180.0f   /* DoD frag point-blank damage (gSkillData) */
#define GE_DMG_RADIUS     450.0f   /* DoD frag damage radius (180 * 2.5)       */

/* How long a slot may stay "untracked" before its state is fully cleared.
 * Guards against one-frame entity flicker and makes entity-slot reuse start
 * from a clean slate (no stale bounce-latch / first_seen inheritance). */
#define GE_CLEAR_GRACE    0.5f

/* If a tracked slot's origin jumps farther than this in a single frame, the
 * slot was reused by a different grenade entity -> treat it as brand new.
 * Far above any per-frame grenade movement, so no false positives. */
#define GE_SLOT_JUMP_DIST 256.0f

/* GoldSrc movetypes (HLSDK const.h). DoD grenades: MOVETYPE_BOUNCE (10) while
 * flying, MOVETYPE_STEP (4) once they come to rest; dropped pickups are TOSS. */
#define MOVETYPE_NONE    0
#define MOVETYPE_STEP    4
#define MOVETYPE_TOSS    6
#define MOVETYPE_BOUNCE  10

/* A grenade is "static" (residual/stuck/map-placed) if its velocity stays
 * below this threshold. Real thrown grenades move at ~500+ units/s. */
#define GE_STATIC_SPEED  20.0f

/* Effective fuse: cv_grenade_fuse if set to a sane value, else the default. */
static float ge_fuse(void) {
    if (cv_grenade_fuse && cv_grenade_fuse->value >= 0.5f)
        return cv_grenade_fuse->value;
    return GE_DEFAULT_FUSE;
}

/* Visual danger-circle radius: cv_grenade_circle if registered, else the
 * default. A value <= 0 hides the circle. The damage radius (GE_DMG_RADIUS)
 * is independent and always the real 450. */
static float ge_circle_radius(void) {
    if (cv_grenade_circle)
        return cv_grenade_circle->value;
    return GE_CIRCLE_RADIUS;
}

/*----------------------------------------------------------------------------*/
/* Model name matching via engine studio API                                  */

static const char* ge_get_model_name(cl_entity_t* ent) {
    if (!ent)
        return NULL;
    struct model_s* mdl = i_enginestudio->GetModelByIndex(ent->curstate.modelindex);
    if (!mdl)
        return NULL;
    return (const char*)mdl;
}

static bool ge_is_grenade_model(const char* name) {
    if (!name || !name[0])
        return false;
    /* Only match actual grenade world models, not sprites/effects */
    if (strstr(name, "sprites/") != NULL)
        return false;
    return (strstr(name, "grenade") != NULL ||
            strstr(name, "gren")    != NULL ||
            strstr(name, "stick")   != NULL ||
            strstr(name, "mills")   != NULL ||
            strstr(name, "smoke")   != NULL ||
            strstr(name, "splode")  != NULL ||
            strstr(name, "frag")    != NULL ||
            strstr(name, "satchel") != NULL);
}

/*----------------------------------------------------------------------------*/
/* Vector helpers                                                             */

static inline float ge_dot(vec3_t a, vec3_t b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static inline float ge_vec_len(vec3_t v) {
    return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

/*----------------------------------------------------------------------------*/
/* Grenade tracking — each frame we scan entities and build a fresh draw list */
/* No persistent tracking across frames — just use what the engine gives us.  */

static float g_last_recon = 0.0f;

/*----------------------------------------------------------------------------*/
/* Trajectory prediction                                                      */

static int ge_predict(vec3_t start, vec3_t startvel, float sim_time,
                      float ent_gravity, float ent_friction,
                      vec3_t* out, int max_pts) {
    vec3_t pos, vel;
    vec_copy(pos, start);
    vec_copy(vel, startvel);

    int n = 0;
    vec_copy(out[n], pos);
    n++;

    float sv_grav = GE_DEFAULT_GRAVITY;
    cvar_t* g = i_engine->pfnGetCvarPointer("sv_gravity");
    if (g)
        sv_grav = g->value;

    float gravity = sv_grav;
    if (ent_gravity > 0.0f)
        gravity *= ent_gravity;

    float overbounce = 1.0f;
    if (ent_friction != 0.0f)
        overbounce = 2.0f - ent_friction;

    bool stopped = false;
    float t = 0.0f;

    i_engine->pEventAPI->EV_PushPMStates();
    i_engine->pEventAPI->EV_SetSolidPlayers(-1);
    i_engine->pEventAPI->EV_SetTraceHull(2);

    while (t < sim_time && n < max_pts && !stopped) {
        float dt = GE_SIM_DT;
        if (t + dt > sim_time)
            dt = sim_time - t;

        vel[2] -= gravity * dt;

        vec3_t end;
        end[0] = pos[0] + vel[0] * dt;
        end[1] = pos[1] + vel[1] * dt;
        end[2] = pos[2] + vel[2] * dt;

        pmtrace_t tr;
        i_engine->pEventAPI->EV_PlayerTrace(pos, end, 0, -1, &tr);

        if (tr.fraction < 1.0f) {
            vec_copy(pos, tr.endpos);

            float backoff = ge_dot(vel, tr.plane.normal) * overbounce;
            vel[0] -= backoff * tr.plane.normal[0];
            vel[1] -= backoff * tr.plane.normal[1];
            vel[2] -= backoff * tr.plane.normal[2];

            float spd = ge_vec_len(vel);
            if (spd < GE_STOP_SPEED) {
                vel[0] = vel[1] = vel[2] = 0.0f;
                stopped = true;
            }
        } else {
            vec_copy(pos, end);
        }

        vec_copy(out[n], pos);
        n++;
        t += dt;
    }

    i_engine->pEventAPI->EV_PopPMStates();
    return n;
}

/*----------------------------------------------------------------------------*/
/* Line-of-sight check: does world geometry block the line from -> to?         */
/* Players are ignored (EV_SetSolidPlayers(-1)) so only walls/brushes block.   */

/* LOS between the detonation point and the local player, using elevated
 * endpoints. Hull-2 traces hang ~36 units below the trace line, so tracing
 * ground-level -> feet always clips the floor and reads as "blocked" (this
 * made damage 0 everywhere). Lift the start above the blast point and aim at
 * the player's eyes instead. */
#define GE_LOS_START_LIFT 48.0f

/* Robust eye-position helper. EV_LocalPlayerViewheight is declared float*
 * (scalar) in the SDK, but the engine may write either a scalar into [0] or a
 * vector into [2] depending on build. A real eye height is ~36 (ducked) to
 * ~64 (standing); anything outside [30,80] is garbage (the engine was observed
 * writing 22/18/14 there), so fall through to the duck-aware constant. */
static float ge_eye_height(void) {
    vec3_t view_ofs = { 0.0f, 0.0f, 0.0f };
    i_engine->pEventAPI->EV_LocalPlayerViewheight(view_ofs);

    if (view_ofs[2] >= 30.0f && view_ofs[2] <= 80.0f)
        return view_ofs[2];               /* vector write: z = height */
    if (view_ofs[0] >= 30.0f && view_ofs[0] <= 80.0f)
        return view_ofs[0];               /* scalar write: x = height */

    int ducking = i_engine->pEventAPI->EV_LocalPlayerDucking();
    return ducking ? 36.0f : 64.0f;       /* sane fallback */
}

static bool ge_damage_los_blocked(vec3_t det_pos, vec3_t player_origin,
                                  pmtrace_t* out_tr) {
    vec3_t start = { det_pos[0], det_pos[1], det_pos[2] + GE_LOS_START_LIFT };
    vec3_t end   = { player_origin[0], player_origin[1],
                     player_origin[2] + ge_eye_height() };

    i_engine->pEventAPI->EV_PushPMStates();
    i_engine->pEventAPI->EV_SetSolidPlayers(-1);
    i_engine->pEventAPI->EV_SetTraceHull(2);
    pmtrace_t tr;
    pmtrace_t* ptr = out_tr ? out_tr : &tr;
    if (out_tr)
        memset(out_tr, 0, sizeof(*out_tr));
    i_engine->pEventAPI->EV_PlayerTrace(start, end, 0, -1, ptr);
    i_engine->pEventAPI->EV_PopPMStates();
    return ptr->fraction < 1.0f;
}

/*----------------------------------------------------------------------------*/
/* Damage at a detonation point.                                              */
/* Requirement: damage through a wall must be 0. So we trace line-of-sight     */
/* from the PREDICTED detonation point to the player; if a wall blocks it the  */
/* player takes 0. Otherwise a distance falloff from that point.               */

static float ge_compute_damage(vec3_t det_pos, vec3_t player_pos) {
    vec3_t diff = vec_sub(det_pos, player_pos);
    float dist = ge_vec_len(diff);

    if (dist > GE_DMG_RADIUS)
        return 0.0f;

    /* Wall between the detonation point and the player? Then 0 damage.
     * DoD exception: point-blank (<10 units) always damages, even if the
     * trace clips something (mirrors RadiusDamage's dist<10 bypass). */
    if (dist >= 10.0f && ge_damage_los_blocked(det_pos, player_pos, NULL))
        return 0.0f;

    /* DoD linear falloff: dmg * (1 - dist / radius). */
    float dmg = GE_DMG_BASE * (1.0f - dist / GE_DMG_RADIUS);
    if (dmg < 0.0f)
        dmg = 0.0f;
    return dmg;
}

/*----------------------------------------------------------------------------*/
/* Drawing                                                                    */

static void ge_draw_circle_3d(vec3_t center, float radius) {
    vec2_t prev_scr;
    bool had_prev = false;
    const rgb_t col = { 255, 40, 40 };

    for (int i = 0; i <= GE_CIRCLE_SEGS; i++) {
        float a = 2.0f * GE_PI * (float)i / (float)GE_CIRCLE_SEGS;
        vec3_t pt = vec3(center[0] + cosf(a) * radius,
                         center[1] + sinf(a) * radius,
                         center[2]);

        vec2_t scr;
        if (world_to_screen(pt, scr)) {
            if (had_prev)
                gl_drawline(prev_scr[0], prev_scr[1], scr[0], scr[1],
                            2.0f, col);
            prev_scr[0] = scr[0];
            prev_scr[1] = scr[1];
            had_prev = true;
        } else {
            had_prev = false;
        }
    }
}

static void ge_draw_warning(vec3_t det_pos, float dmg, float remain) {
    vec3_t above = vec3(det_pos[0], det_pos[1], det_pos[2] + 40.0f);

    vec2_t scr;
    if (!world_to_screen(above, scr))
        return;

    int sx = (int)scr[0];
    int sy = (int)scr[1];

    char buf[64];

    /* Timer */
    rgb_t time_col;
    if (remain < 1.5f)
        time_col = (rgb_t){ 255, 40, 40 };
    else if (remain < 3.0f)
        time_col = (rgb_t){ 255, 200, 40 };
    else
        time_col = (rgb_t){ 40, 255, 40 };

    snprintf(buf, sizeof(buf), "%.1fs", remain);
    engine_draw_text(sx - 12, sy - 28, buf, time_col);

    /* Damage — always show, even if 0 */
    rgb_t dmg_col;
    if (dmg > 80.0f)
        dmg_col = (rgb_t){ 255, 40, 40 };
    else if (dmg > 40.0f)
        dmg_col = (rgb_t){ 255, 200, 40 };
    else
        dmg_col = (rgb_t){ 200, 200, 200 };

    snprintf(buf, sizeof(buf), "~%.0f dmg", dmg);
    engine_draw_text(sx - 20, sy - 14, buf, dmg_col);

    /* Warning exclamation */
    rgb_t warn_col = { 255, 40, 40 };
    engine_draw_text(sx - 4, sy, (char*)"!", warn_col);
}

/*----------------------------------------------------------------------------*/
/* Per-slot tracking state.                                                    */
/* Cleared as a whole (ge_clear_slot) when a slot goes stale, so entity-slot   */
/* reuse never inherits state from a previous grenade.                         */

static vec3_t g_prev_origin[GE_MAX_ENTS];
static float  g_prev_time[GE_MAX_ENTS];
static bool   g_prev_valid[GE_MAX_ENTS];
static float  g_first_seen[GE_MAX_ENTS];
static bool   g_was_bounce[GE_MAX_ENTS];
static bool   g_exploded[GE_MAX_ENTS];     /* fuse expired -> stop warning   */
static float  g_last_tracked[GE_MAX_ENTS]; /* time slot was last tracked     */
static float  g_last_state_log[GE_MAX_ENTS]; /* rate-limit per-slot state log */

/* Position history for movement detection (kept for every grenade-like
 * entity, tracked or not). A thrown grenade moves; static corpses (post-blast
 * leftovers, grenades stuck in geometry, map-placed grenade models) never do.
 * Movement speed gates the BOUNCE latch so static entities never get a
 * countdown. */
static vec3_t g_seen_pos[GE_MAX_ENTS];
static float  g_seen_time[GE_MAX_ENTS];
static bool   g_seen_valid[GE_MAX_ENTS];

static void ge_clear_slot(int i) {
    g_prev_valid[i]     = false;
    g_was_bounce[i]     = false;
    g_exploded[i]       = false;
    g_first_seen[i]     = 0.0f;
    g_last_tracked[i]   = 0.0f;
    g_prev_time[i]      = 0.0f;
    g_last_state_log[i] = 0.0f;
    g_seen_valid[i]     = false;
    if (cv_grenade_esp && cv_grenade_esp->value >= 2.0f)
        printf("[ge] #%d slot cleared\n", i);
}

/*----------------------------------------------------------------------------*/
/* Recon / debug mode                                                         */

static void ge_recon(float curtime) {
    if (curtime - g_last_recon < 0.5f)
        return;
    g_last_recon = curtime;

    int maxcl = i_engine->GetMaxClients();

    for (int i = maxcl + 1; i < GE_MAX_ENTS; i++) {
        cl_entity_t* ent = i_engine->GetEntityByIndex(i);
        if (!ent || !ent->model)
            continue;

        const char* mdl_name = ge_get_model_name(ent);
        if (!mdl_name || !mdl_name[0])
            continue;

        /* Only log grenade-like or recently tracked entities */
        bool is_gren = ge_is_grenade_model(mdl_name);
        bool was_tracked = g_prev_valid[i];
        if (!is_gren && !was_tracked)
            continue;

        printf("[ge] #%d  mdl=%-30s  mt=%d  msg=%d  "
               "org=(%.0f %.0f %.0f)  midx=%d  ef=%d  spd=%.0f\n",
               i, mdl_name, ent->curstate.movetype,
               ent->curstate.messagenum,
               ent->origin[0], ent->origin[1], ent->origin[2],
               ent->curstate.modelindex, ent->curstate.effects,
               ge_vec_len(ent->curstate.velocity));
    }
}

/*----------------------------------------------------------------------------*/
/* Throw-trajectory preview ("aim your throw").                               */
/* While the local player holds a grenade AND holds fire (LMB), predict where  */
/* it will fly and draw the trail. Direction = current view; speed is tunable  */
/* (cv_grenade_throw_speed). Independent of the warning ESP (cv_grenade_esp).  */

/* Is the local player holding a grenade? Checked via the view model, which is
 * the first-person grenade model (v_grenade / v_mills / v_stick / v_satchel). */
static bool ge_holding_grenade(void) {
    cl_entity_t* vm = i_engine->GetViewModel();
    if (!vm)
        return false;

    const char* name = ge_get_model_name(vm);
    if ((!name || !name[0]) && vm->model)
        name = (const char*)vm->model;   /* fallback: direct model pointer */

    return (name != NULL) && ge_is_grenade_model(name);
}

static void ge_draw_throw_preview(void) {
    if (!cv_grenade_trail || cv_grenade_trail->value == 0.0f)
        return;

    cl_entity_t* local = i_engine->GetLocalPlayer();
    if (!local || !is_alive(local))
        return;

    /* Must be holding a grenade ... */
    bool holding = ge_holding_grenade();

    /* Diagnostic (esp>=2): show what the engine reports for the held weapon's
     * view model, so the grenade detection can be confirmed / debugged. */
    if (cv_grenade_esp && cv_grenade_esp->value >= 2.0f) {
        static float last_diag = 0.0f;
        float now = i_engine->GetClientTime();
        if (now - last_diag >= 1.0f) {
            last_diag = now;
            cl_entity_t* vm = i_engine->GetViewModel();
            const char* vmn = vm ? ge_get_model_name(vm) : NULL;
            printf("[ge] trail vm=%-28s hold=%d lmb=%d\n",
                   vmn ? vmn : "(none)",
                   holding ? 1 : 0,
                   (GetAsyncKeyState(VK_LBUTTON) & 0x8000) ? 1 : 0);
        }
    }

    if (!holding)
        return;

    /* ... and holding fire. The engine overwrites cmd->buttons, so read the
     * physical mouse state (same pattern as aimbot / tracers). */
    if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0)
        return;

    /* Launch from the player's eyes. */
    vec3_t eyes = { local->origin[0], local->origin[1],
                    local->origin[2] + ge_eye_height() };

    /* Direction = current view; speed = tunable throw speed. */
    vec3_t viewangles;
    i_engine->GetViewAngles(viewangles);
    vec3_t fwd;
    i_engine->pfnAngleVectors(viewangles, fwd, NULL, NULL);

    float speed = (cv_grenade_throw_speed && cv_grenade_throw_speed->value > 0.0f)
                  ? cv_grenade_throw_speed->value
                  : GE_DEFAULT_THROW_SPEED;
    vec3_t vel = { fwd[0] * speed, fwd[1] * speed, fwd[2] * speed };

    /* Simulate the flight (gravity + bounce) until it stops or the fuse ends. */
    vec3_t traj[GE_MAX_TRAJ];
    int npts = ge_predict(eyes, vel, ge_fuse(),
                          GE_PREVIEW_GRAVITY, GE_PREVIEW_FRICTION,
                          traj, GE_MAX_TRAJ);
    if (npts < 2)
        return;

    /* Draw the trail (white, to distinguish it from the red warning line). */
    const rgb_t col = { 255, 255, 255 };
    for (int j = 0; j < npts - 1; j++) {
        vec2_t s1, s2;
        if (world_to_screen(traj[j], s1) && world_to_screen(traj[j + 1], s2))
            gl_drawline(s1[0], s1[1], s2[0], s2[1], 2.0f, col);
    }
}

/*----------------------------------------------------------------------------*/
/* Main entry point — called from h_HUD_Redraw                               */

void grenade_esp(void) {
    /* Throw-trajectory preview is independent of the warning ESP. */
    ge_draw_throw_preview();

    if (!cv_grenade_esp || cv_grenade_esp->value == 0.0f)
        return;

    float curtime = i_engine->GetClientTime();

    if (cv_grenade_esp->value >= 2.0f) {
        ge_recon(curtime);
        if (cv_grenade_esp->value >= 3.0f)
            return;
    }

    cl_entity_t* local = i_engine->GetLocalPlayer();
    if (!local)
        return;
    if (!i_engine->pEventAPI)
        return;

    int maxcl = i_engine->GetMaxClients();

    for (int i = maxcl + 1; i < GE_MAX_ENTS; i++) {
        cl_entity_t* ent = i_engine->GetEntityByIndex(i);

        /* Is this slot currently holding a grenade-like entity? */
        bool is_gren = false;
        if (ent && ent->model)
            is_gren = ge_is_grenade_model(ge_get_model_name(ent));

        if (!is_gren) {
            /* Slot is empty / no longer a grenade. Drop stale tracking state
             * after a grace period so entity-slot reuse starts clean, while a
             * brief one-frame flicker doesn't wipe a live grenade's countdown. */
            if ((g_prev_valid[i] || g_was_bounce[i]) &&
                curtime - g_last_tracked[i] > GE_CLEAR_GRACE)
                ge_clear_slot(i);
            continue;
        }

        vec3_t origin;
        vec_copy(origin, ent->origin);
        if (vec_is_zero(origin))
            continue;

        int mt = ent->curstate.movetype;

        /* MOVETYPE_NONE = dropped / static pickup, never a live projectile. */
        if (mt == MOVETYPE_NONE) {
            if (g_prev_valid[i] && curtime - g_last_tracked[i] > GE_CLEAR_GRACE)
                ge_clear_slot(i);
            continue;
        }

        /* MOVETYPE_TOSS = dropped pickup spinning in place. It must NEVER get
         * a countdown, even when the slot still carries a stale latch from a
         * previously thrown grenade that reused this entity slot — that leak
         * produced bogus 60s+ "countdowns" and phantom explosions on pickups.
         * Clear slot state (once — the clear itself is what removes the latch,
         * so later frames find it clean) and skip. */
        if (mt == MOVETYPE_TOSS) {
            if (g_was_bounce[i] || g_prev_valid[i] || g_exploded[i])
                ge_clear_slot(i);
            continue;
        }

        /* Movement detection. A thrown grenade moves; static entities
         * (post-blast corpses, grenades stuck in geometry, map-placed grenade
         * models) do not. Speed comes from curstate.velocity or from a
         * position delta over the last frames, whichever is larger. */
        float move_spd = ge_vec_len(ent->curstate.velocity);
        if (g_seen_valid[i]) {
            float dt = curtime - g_seen_time[i];
            if (dt > 0.01f) {
                float delta_spd =
                    ge_vec_len(vec_sub(origin, g_seen_pos[i])) / dt;
                if (delta_spd > move_spd)
                    move_spd = delta_spd;
            }
        }
        vec_copy(g_seen_pos[i], origin);
        g_seen_time[i] = curtime;
        g_seen_valid[i] = true;

        /* Slot reuse: if this slot is still marked exploded (a leftover corpse
         * from a previous grenade) but the entity is now moving, a fresh
         * grenade took this slot -> reset so it gets its own countdown. */
        if (g_exploded[i] && move_spd > GE_STATIC_SPEED)
            ge_clear_slot(i);

        /* A thrown grenade is MOVETYPE_BOUNCE. Latch it — but only while it is
         * actually moving — so tracking survives brief movetype changes (e.g.
         * landing, BOUNCE -> STEP). Static corpses and dropped pickups (TOSS)
         * never latch, so they never get a countdown. */
        if (mt == MOVETYPE_BOUNCE && move_spd > GE_STATIC_SPEED)
            g_was_bounce[i] = true;
        if (!g_was_bounce[i])
            continue;

        /* Detect entity-slot reuse: if we were tracking something here but the
         * position jumped (a different grenade spawned elsewhere), start over. */
        if (g_prev_valid[i]) {
            vec3_t jump = vec_sub(origin, g_prev_origin[i]);
            if (ge_vec_len(jump) > GE_SLOT_JUMP_DIST)
                ge_clear_slot(i);
        }

        /* Actively tracking this slot this frame. */
        g_last_tracked[i] = curtime;

        /* First frame of a (new) grenade: seed velocity-estimate state. */
        if (!g_prev_valid[i]) {
            vec_copy(g_prev_origin[i], origin);
            g_prev_time[i]  = curtime;
            g_prev_valid[i] = true;
            g_first_seen[i] = curtime;
            g_exploded[i]   = false;
            if (cv_grenade_esp->value >= 2.0f)
                printf("[ge] #%d t=%.1f track start (thrown) org=(%.0f %.0f %.0f)\n",
                       i, curtime, origin[0], origin[1], origin[2]);
            continue; /* need at least 2 frames for velocity */
        }

        float age = curtime - g_first_seen[i];
        float fuse = ge_fuse();

        /* Fuse already expired: the grenade has (probably) detonated. Stop the
         * active warning (no countdown / trajectory) but keep the slot marked
         * so its state is cleared cleanly once the entity disappears. This is
         * the fix for the old "infinite countdown" bug: it used to reset here
         * and restart the fuse on a stationary entity, forever. */
        if (age >= fuse) {
            if (!g_exploded[i]) {
                g_exploded[i] = true;
                if (cv_grenade_esp->value >= 2.0f)
                    printf("[ge] #%d exploded (fuse expired) age=%.2f\n", i, age);
            }
            vec_copy(g_prev_origin[i], origin);
            g_prev_time[i] = curtime;
            continue;
        }

        /* Velocity from curstate, or estimate from position delta */
        vec3_t velocity;
        vec_copy(velocity, ent->curstate.velocity);

        if (velocity[0] == 0.0f && velocity[1] == 0.0f && velocity[2] == 0.0f) {
            float dt = curtime - g_prev_time[i];
            if (dt > 0.001f) {
                velocity[0] = (origin[0] - g_prev_origin[i][0]) / dt;
                velocity[1] = (origin[1] - g_prev_origin[i][1]) / dt;
                velocity[2] = (origin[2] - g_prev_origin[i][2]) / dt;
            }
        }

        vec_copy(g_prev_origin[i], origin);
        g_prev_time[i] = curtime;

        float remain = fuse - age;
        if (remain <= 0.0f)
            remain = 0.1f;

        /* Detonation point. A grenade that is actually moving is predicted
         * forward; a grenade at rest (landed / residual corpse) detonates
         * exactly where it lies. Predicting a stationary grenade makes the sim
         * drop it through the floor (org z=59 -> det z=0), so the LOS trace
         * starts inside geometry and always reads "blocked" — that is what
         * made damage 0 for a nearby, already-landed grenade. */
        vec3_t det;
        bool predicted = false;
        vec3_t traj[GE_MAX_TRAJ];
        int npts = 0;

        if (move_spd >= GE_STOP_SPEED) {
            float ent_grav = ent->curstate.gravity;
            float ent_fric = ent->curstate.friction;
            npts = ge_predict(origin, velocity, remain,
                              ent_grav, ent_fric, traj, GE_MAX_TRAJ);
            if (npts >= 1) {
                vec_copy(det, traj[npts - 1]);
                predicted = true;
            }
        }
        if (!predicted)
            vec_copy(det, origin);

        /* Draw trajectory line (red) — only for an in-flight (predicted) grenade */
        if (predicted) {
            const rgb_t traj_col = { 255, 40, 40 };
            for (int j = 0; j < npts - 1; j++) {
                vec2_t s1, s2;
                bool v1 = world_to_screen(traj[j], s1);
                bool v2 = world_to_screen(traj[j + 1], s2);
                if (v1 && v2)
                    gl_drawline(s1[0], s1[1], s2[0], s2[1], 2.0f, traj_col);
            }
        }

        /* Draw 3-D circle at detonation point (visual radius only; damage
         * radius stays the real 450). 0 hides the circle. */
        float circle_r = ge_circle_radius();
        if (circle_r > 0.0f)
            ge_draw_circle_3d(det, circle_r);

        /* Damage at the predicted detonation point; 0 if a wall blocks LOS */
        float dmg = ge_compute_damage(det, local->origin);

        /* Periodic state log (rate-limited per slot) — verifies the LOS/damage
         * behavior and the countdown lifecycle when debugging. */
        if (cv_grenade_esp->value >= 2.0f &&
            curtime - g_last_state_log[i] >= 0.5f) {
            g_last_state_log[i] = curtime;
            pmtrace_t tr;
            bool blocked = ge_damage_los_blocked(det, local->origin, &tr);
            printf("[ge] #%d state age=%.2f remain=%.2f mt=%d pred=%d "
                   "org=(%.0f %.0f %.0f) det=(%.0f %.0f %.0f) "
                   "ply=(%.0f %.0f %.0f) "
                   "dmg=%.0f los_blocked=%d eye=%.0f frac=%.2f "
                   "ent=%d ss=%d as=%d\n",
                   i, age, remain, mt, predicted ? 1 : 0,
                   origin[0], origin[1], origin[2],
                   det[0], det[1], det[2],
                   local->origin[0], local->origin[1], local->origin[2],
                   dmg, blocked ? 1 : 0,
                   ge_eye_height(), tr.fraction, tr.ent,
                   tr.startsolid ? 1 : 0, tr.allsolid ? 1 : 0);
        }

        /* Warning marker + timer */
        ge_draw_warning(det, dmg, remain);
    }
}
