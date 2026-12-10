#ifndef FEATURES_H_
#define FEATURES_H_

#include "../include/sdk.h"

/*----------------------------------------------------------------------------*/

/* src/features/movement.cpp */
void bhop(usercmd_t* cmd);

/* src/features/esp.cpp */
void esp(void);
void correct_movement(usercmd_t* cmd, vec3_t old_angles);

/* src/features/chams.cpp */
bool chams(void* this_ptr);
void chams_init(void);
void chams_restore(void);
void chams_unhook_hw(void);

/* src/features/aim.cpp */
void aimbot(usercmd_t* cmd);

/* src/features/misc.cpp */
void custom_crosshair(void);
void bullet_tracers(usercmd_t* cmd);
void draw_fov_circle(void);

/* src/features/nospread.cpp */
void nospread_recon(void);
void nospread_on_createmove(usercmd_t* cmd, int active);
bool nospread_supported_dod(void);
void nospread_begin_prediction(const local_state_t* from, const usercmd_t* cmd,
                               unsigned int random_seed, int runfuncs);
void nospread_end_prediction(void);
bool nospread_event_angles(const float* original, float* corrected,
                           unsigned short event, float x, float y);
void nospread_observe_state(const local_state_t* to, const usercmd_t* cmd,
                           unsigned int random_seed);

/* src/features/grenade_esp.cpp */
void grenade_esp(void);

#endif /* FEATURES_H_ */
