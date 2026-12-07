#include "include/cvars.h"
#include "include/sdk.h"
#include "include/globals.h"

DECL_CVAR(bhop);
DECL_CVAR(autostrafe);
DECL_CVAR(aimbot);
DECL_CVAR(aimbot_fov);
DECL_CVAR(psilent);
DECL_CVAR(autoshoot);
DECL_CVAR(esp);
DECL_CVAR(esp_enemy_only);
DECL_CVAR(chams);
DECL_CVAR(chams_enemy_vis_r);
DECL_CVAR(chams_enemy_vis_g);
DECL_CVAR(chams_enemy_vis_b);
DECL_CVAR(chams_enemy_invis_r);
DECL_CVAR(chams_enemy_invis_g);
DECL_CVAR(chams_enemy_invis_b);
DECL_CVAR(chams_friend_vis_r);
DECL_CVAR(chams_friend_vis_g);
DECL_CVAR(chams_friend_vis_b);
DECL_CVAR(chams_friend_invis_r);
DECL_CVAR(chams_friend_invis_g);
DECL_CVAR(chams_friend_invis_b);
DECL_CVAR(chams_hands_r);
DECL_CVAR(chams_hands_g);
DECL_CVAR(chams_hands_b);
DECL_CVAR(crosshair);
DECL_CVAR(tracers);
DECL_CVAR(norecoil);
DECL_CVAR(nospread);
DECL_CVAR(clmove);
DECL_CVAR(fov_circle);
DECL_CVAR(grenade_esp);
DECL_CVAR(grenade_fuse);
DECL_CVAR(grenade_circle);
DECL_CVAR(grenade_trail);
DECL_CVAR(grenade_throw_speed);

bool cvars_init(void) {
    REGISTER_CVAR(bhop, 0);
    REGISTER_CVAR(autostrafe, 0);
    REGISTER_CVAR(aimbot, 0);
    REGISTER_CVAR(aimbot_fov, 10);
    /* Silent aim: additive to cv_aimbot. 1 = silent (only cmd->viewangles is
     * corrected, the crosshair never moves); 0 = ordinary visible aim (the
     * local view is moved onto the target). */
    REGISTER_CVAR(psilent, 0);
    REGISTER_CVAR(autoshoot, 0);
    REGISTER_CVAR(esp, 3);
    REGISTER_CVAR(esp_enemy_only, 0);
    REGISTER_CVAR(chams, 0);
    /* Chams colors: 0-255 RGB. Defaults: enemy vis=green, enemy invis=red,
     * friend vis=cyan, friend invis=blue, hands=pink */
    REGISTER_CVAR(chams_enemy_vis_r, 100);
    REGISTER_CVAR(chams_enemy_vis_g, 185);
    REGISTER_CVAR(chams_enemy_vis_b, 105);
    REGISTER_CVAR(chams_enemy_invis_r, 230);
    REGISTER_CVAR(chams_enemy_invis_g, 18);
    REGISTER_CVAR(chams_enemy_invis_b, 70);
    REGISTER_CVAR(chams_friend_vis_r, 40);
    REGISTER_CVAR(chams_friend_vis_g, 180);
    REGISTER_CVAR(chams_friend_vis_b, 245);
    REGISTER_CVAR(chams_friend_invis_r, 25);
    REGISTER_CVAR(chams_friend_invis_g, 50);
    REGISTER_CVAR(chams_friend_invis_b, 180);
    REGISTER_CVAR(chams_hands_r, 240);
    REGISTER_CVAR(chams_hands_g, 170);
    REGISTER_CVAR(chams_hands_b, 240);
    REGISTER_CVAR(crosshair, 0);
    REGISTER_CVAR(tracers, 0);
    REGISTER_CVAR(norecoil, 0);
    REGISTER_CVAR(nospread, 0);
    REGISTER_CVAR(clmove, 0);
    REGISTER_CVAR(fov_circle, 0);
    REGISTER_CVAR(grenade_esp, 0);
    /* DoD grenade fuse in seconds. ShootPickup sets dmgtime = +5.0 and the
     * 0.1s think tick detonates shortly after, so ~5.1 matches the real
     * explosion. Tune in-game if the countdown drifts (cv_grenade_fuse). */
    REGISTER_CVAR(grenade_fuse, 5.1);
    /* Visual radius of the danger circle, in world units. The real DoD damage
     * radius is 450 (180 dmg x 2.5, DMG_BLAST); damage is computed with that
     * value and the circle now matches it by default. Set to 0 to hide the
     * circle, or lower it for a tighter visual aid. */
    REGISTER_CVAR(grenade_circle, 450);
    /* Throw-trajectory preview: while the local player holds a grenade and
     * holds fire (LMB), draw where it will fly. Independent of grenade_esp. */
    REGISTER_CVAR(grenade_trail, 1);
    /* Initial throw speed (units/s) used by the preview. Empirical DoD data
     * puts a horizontal toss at ~650-700 u/s. Tune if the preview overshoots
     * or undershoots the real landing point. */
    REGISTER_CVAR(grenade_throw_speed, 700);

    return true;
}
