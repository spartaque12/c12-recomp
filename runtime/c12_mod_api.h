/* C-12 recompiled: native mod API (plain C ABI, x64).
 *
 * Build a DLL exporting
 *     __declspec(dllexport) int c12_mod_init(const C12ModApi* api);
 * and drop it into the mods\ folder next to c12.exe.
 *
 * Every function of the original game is a hookable native function identified by its original
 * PSX address (see gen\main_map.txt for the list, re\main_decomp.c for decompiled reference code).
 * A hook receives the guest register file and the original implementation:
 *
 *     static void my_hook(uint32_t* r, void (*orig)(uint32_t* r)) {
 *         // r[4..7] = a0..a3, r[2] = v0, r[29] = sp, r[31] = ra
 *         orig(r);            // optional: run the original
 *         r[2] = 99;          // e.g. change the return value
 *     }
 *     api->hook(0x80012345, my_hook);
 *
 * Build mods without stack protection (MSVC /GS-, see mods_src\build_mods.ps1): save states copy the
 * game's stacks, which can hold your hook's frames, and a /GS frame checks a cookie that differs
 * from run to run. A mod's own variables are not part of a save state.
 */
#pragma once
#include <stdint.h>

#define C12_MOD_API_VERSION 8   /* check api->version >= the version your mod was written for */

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*C12OrigFn)(uint32_t* regs);

/* VR (version 4). Poses are in the headset's tracking space as OpenXR has it: x right, y up, -z ahead,
 * metres; q = rotation quaternion x, y, z, w. */
typedef struct C12VrPose { float q[4]; float p[3]; } C12VrPose;
/* One eye: its pose and its field of view as tangents (left and down negative). */
typedef struct C12VrView { C12VrPose eye; float tan_left, tan_right, tan_up, tan_down; } C12VrView;
/* What vr_render drew (ID3D11Texture2D*, RGBA8 UNORM, on d3d11_device()); valid until the next call. */
typedef struct C12VrImages {
    void* eye[2];             /* the 3D view per eye (scene == 1), eye_w x eye_h */
    void* hud_black;          /* the HUD over black and over white (hud_w x hud_h): colour = hud_black, */
    void* hud_white;          /*   coverage = 1 - (hud_white - hud_black) */
    void* cinema;             /* the window's picture (menus, loading screens, films), cinema_w x cinema_h */
    int scene;                /* 1: eyes and HUD drawn; 0: no 3D view now (show the cinema picture) */
    int eye_w, eye_h, hud_w, hud_h, cinema_w, cinema_h;
} C12VrImages;
typedef void (*C12HookFn)(uint32_t* regs, C12OrigFn orig);

typedef struct C12ModApi {
    uint32_t version;
    uint8_t* ram;        /* 2 MB guest RAM; guest address 0x80000000+x lives at ram[x] */
    uint32_t* regs;      /* guest registers r0..r31 */
    void (*log)(const char* msg);
    int (*hook)(uint32_t guest_addr, C12HookFn fn);              /* 1 on success */
    void (*call)(uint32_t guest_addr);                           /* call a game function (set regs[4..7] first) */
    uint32_t (*read32)(uint32_t guest_addr);
    void (*write32)(uint32_t guest_addr, uint32_t value);
    void (*on_frame)(void (*cb)(void));                          /* called once per displayed frame */
    int (*override_file)(const char* disc_path, uint32_t offset, const void* data, uint32_t len);
    /* ---- version 2 ---- */
    /* Show the mod in the settings menu (tab "Mods") with an on/off switch bound to *enabled.
     * Call once from c12_mod_init, before registering settings. */
    void (*mod_info)(const char* name, const char* description, int* enabled);
    /* Settings shown under the mod's name; values live in the mod, are loaded from c12.ini
     * (mod.<name>.<key>=...) when registered and written back by "Save settings". */
    void (*setting_bool)(const char* key, const char* label, int* value);
    void (*setting_float)(const char* key, const char* label, float* value, float min, float max);
    /* Field of view: 1.0 = the game's own, 1.25 = 25% wider. Visibility culling follows. */
    void (*set_fov)(float multiplier);
    /* Change one of the runtime's own options for as long as the mod needs it; returns the previous
     * value (-1 = unknown key) so the mod can put it back. Keys: "cam_autocenter" (0/1),
     * "mouse_direct_cam" (0/1), "interp" (0/1), "scope_overlay" (0 = draw the game's scope view
     * without its scan lines and green tint), "pad_forward" (1 = the game sees only "run straight forward" as movement input, 2 = no movement input at all), "aim_to_view" (1 = shots go to the screen centre), "laser_beam" (0 = hide the laser sight's beam, keep its dot),
     * "pad_dir" (-1 = off, 0..4095 = the game sees the movement input as the stick pushed fully at this angle: 0 = up, 1024 = right),
     * "vr_show_hands" (1 = draw each tracked controller in the headset as a small axis cross at its grip). */
    int (*game_option)(const char* key, int value);
    /* Take the mouse movement collected since the last call, already scaled by the user's
     * sensitivity and invert settings into game angle units (4096 = full turn): yaw > 0 = right,
     * pitch > 0 = down. The runtime's own camera mouse-look then sees no movement. (Movement is only
     * collected outside the scope view and while "raw mouse camera" is on.) */
    void (*mouse_look)(float* yaw, float* pitch);
    /* Controller 1 as the player is pressing it (before "pad_forward"): PSX button bits, 1 = pressed (bit 4 up, 5 right,
     * 6 down, 7 left, 8 L2, 9 R2, 10 L1, 11 R1, 12 triangle, 13 circle, 14 cross, 15 square), and the
     * left stick (-128..127, x right, y down). Keyboard and mouse bindings are included. */
    uint32_t (*pad)(int* lx, int* ly);
    /* With "aim_to_view": where shots start (the mod's eye), set = 0 to use the view object's eye. */
    void (*set_aim_origin)(int set, int x, int y, int z);
    /* ---- version 3 ---- */
    /* Called right after a save state was loaded (the game's RAM and registers are those of the
     * saved moment; a mod's own variables are not): drop anything remembered from before. */
    void (*on_state_loaded)(void (*cb)(void));
    /* ---- version 4: VR ---- */
    void* (*d3d11_device)(void);   /* ID3D11Device* of the renderer (null with the software renderer) */
    /* Frame pacing: the runtime calls wait_until(t) instead of sleeping until time t (time_now() clock,
     * seconds) before each of the game's frames; it must return once t has passed. Null = the runtime's own. */
    void (*set_pacer)(void (*wait_until)(double t));
    double (*time_now)(void);
    /* Draw the last world frame for two eyes (each eye_w x eye_h), the HUD and the window's picture.
     * units_per_metre: game units per metre (the hero is about 330 units tall). Returns images->scene. */
    int (*vr_render)(const C12VrView eyes[2], float units_per_metre, int eye_w, int eye_h, C12VrImages* images);
    /* The head pose, for other mods (a first-person mod looks where the head looks): set by the VR mod each
     * frame (null = no headset), read with vr_get_head (0 = none). */
    void (*vr_set_head)(const C12VrPose* head);
    int (*vr_get_head)(C12VrPose* head);
    /* The head orientation the game camera of this frame was built from (a first-person mod that turned
     * the camera with the head); call before the frame is drawn. Default: identity (the head only looks
     * around the game camera). */
    void (*vr_set_basis)(const float q[4]);
    /* ---- version 5: VR controllers ---- */
    /* A second controller pressed together with the player's own (motion controllers): PSX button bits as
     * in pad() and the sticks (-128..127, x right, y down; 0 = centred). Held until the next call; dropped
     * when not renewed for 0.2 s. A strong left stick also presses the direction buttons (menus). */
    void (*pad_inject)(uint32_t buttons, int lx, int ly, int rx, int ry);
    /* Turn the view as the mouse would (game angle units, 4096 per turn, + = right / down). */
    void (*turn)(float yaw, float pitch);
    /* A pose of the headset's tracking space (a hand) in the game world of the last drawn frame: position
     * (game units) and axes as columns right, down, forward (row-major 3x3). 0 before the first VR frame. */
    int (*vr_to_world)(const C12VrPose* tracking, float pos[3], float rot[9]);
    /* With "aim_to_view": shots start at `origin` (world) and go along rot's forward column, set = 0 to aim
     * at the view centre again. */
    void (*set_aim_ray)(int set, const float origin[3], const float rot[9]);
    /* A laser beam drawn in the headset from `from` (tracking space, -z ahead) length_m metres ahead,
     * stopped by walls; on = 0 hides it. rgb = 0x00BBGGRR. */
    void (*vr_set_beam)(int on, const C12VrPose* from, float length_m, uint32_t rgb);
    /* Hand poses (0 left, 1 right; the controller's grip, tracking space) for other mods, like the head:
     * set by the VR mod each frame (null = not tracked), read with vr_get_hand (0 = none). */
    void (*vr_set_hand)(int hand, const C12VrPose* pose);
    int (*vr_get_hand)(int hand, C12VrPose* pose);
    /* ---- version 6 ---- */
    /* When the pictures of the next vr_render will be shown (time_now() clock: the headset's predicted
     * display time). The scene is blended to that moment, on a steady timeline. 0 = the time of the call. */
    void (*vr_set_display_time)(double t);
    /* ---- version 7: other releases ---- */
    /* hook() and call() take the European release's (PAL, SCES-03364) addresses in every build. Data a mod
     * reads or writes by address must go through addr(): it turns a PAL address into the running release's
     * (the same in a PAL build; RAM offsets without 0x80000000 work too). region: "PAL", "USA" (NTSC,
     * 30 game frames a second, a 240-line screen) or "RUS" (the Russian SCES-03426: PAL timing and screen,
     * but its own addresses, so addr() matters there too). */
    uint32_t (*addr)(uint32_t pal_address);
    const char* region;
    /* ---- version 8 ---- */
    /* hook() by the running release's own address, for a function whose code differs between releases (no
     * PAL address of its own): found e.g. from a call in an identical function (read32 of its jal). */
    int (*hook_native)(uint32_t addr, C12HookFn fn);
    /* The controllers' own 3D models, found in the user's SteamVR install (never shipped), drawn at each
     * hand's OpenXR grip pose (tracking space; null = not tracked). tune moves them: x, y, z (metres, along the
     * grip's axes) and pitch, yaw, roll (degrees), for the right hand; the left hand's is mirrored. on = 0
     * hides them. Call every frame. */
    void (*vr_controller_models)(int on, const C12VrPose* left_grip, const C12VrPose* right_grip, const float tune[6]);
} C12ModApi;

#ifdef __cplusplus
}
#endif
