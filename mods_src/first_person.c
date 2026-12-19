/* C-12 mod: first-person view.
 *
 * The game's own third-person camera keeps running (so movement, lock-on, shooting and every other
 * control work exactly as usual), but the eye is moved from behind the hero to his head. Unlike the
 * game's built-in scope view (R2) there is no scan-line overlay and no scope sound, and the hero can
 * run in any direction.
 *
 * What the mod knows about the game (European release, SCES-03364):
 *   80018320(cam)   camera update (runs for several cameras; the view object's +4 names the one
 *                   that drives the picture - in cutscenes it is not the hero's). cam+0x40 -> view object: camera-to-world rotation (3x3 s16,
 *                   4096 = 1.0, columns = right / down / forward) at +0x0c, eye position (3 x s32)
 *                   at +0x20.
 *   800efdfc        bit 0x400 while the game's own scope view (R2) is open (800f0ca4 = 1 then too;
 *                   800f1338 = 1 only in some places - it is a general "menu open" flag).
 *   80065494        draws the world.
 *   800efdb8        pointer to the hero object. An object carries a world MATRIX at +0x14 (rotation
 *                   3x3 s16, position 3 x s32 at +0x28; the hero's position is at his feet and y
 *                   grows downwards), a parent pointer at +0x50 and a "next attached object" pointer
 *                   at +0x54. The first attached object of the hero is the weapon in his hands.
 *   *(*(obj+0x88))  the object's model instance: draw flags at +0x0c (bit 0 = do not draw; this is
 *                   what the game's scope view sets for the hero) and the matrix that is actually
 *                   drawn at +0x74 (position at +0x88).
 *   80073394        per-frame callback of the AG-35 (the object being processed is in the global at
 *                   800efdc8). Every gun has its own; each one first calls the shared routine that
 *                   attaches the gun to the hero's hand (US 8006be80; its code differs between releases,
 *                   so it is found from the call at 80073394+0x14, identical in every release). The
 *                   ion cannon's and the alien plasma's then fire from the gun's matrix, the laser's and
 *                   the plasma's shots keep steering by it, and the gun is drawn afterwards, so the mod
 *                   moves the weapon as soon as the attach routine returns.
 *
 * Build: mods_src\build_mods.ps1  ->  mods\first_person.dll
 */
#include <stdio.h>
#include <string.h>
#include "c12_mod_api.h"

static const C12ModApi* api;
static int enabled = 1;
static float fov = 1.25f;          /* field-of-view multiplier while the mod is on */
static float eye_up = 300.0f;      /* eye height above the feet, game units (the hero is ~330 tall) */
static float crouch_drop = 95.0f;  /* how much lower the eye is while crouching (his head drops ~95) */
static float cur_drop;             /* the drop now: eases toward crouch_drop / 0 */
#define ACT_CROUCH 0x40000000u     /* hero action flag (*(hero+0xb0)+0x10): crouching (Circle) */
static float eye_fwd = 0.0f;
static int hide_body = 1;
static int direct_look = 1;        /* mouse turns the view directly, no camera easing */
static float look_yaw, look_pitch;
static int look_valid, saved_ac2 = -1;
static int laser_beam = 0;         /* draw the laser sight's beam (its dot is always drawn) */
static int face_view = 1;          /* the hero faces where you look when standing still */
static int cs_move = 1;           /* move relative to the view at once: backpedal and strafe (CS-style) */
static int linear_move = 1;        /* with cs_move: speed follows the stick, no run-up and no slide */
static float lin_m = -1.0f;        /* this frame's stick-driven fraction of the game's speed, -1 = not driving */
static int lin_stop;               /* ticks left to cancel the game's slide after the stick was let go */
static float scope_walk = 12.0f;    /* walking speed while aiming (game units per frame; running is 41) */
static int scope_move;
static float scope_dx, scope_dz;
static int scope_fov = 1;          /* keep the same field of view in the scope view (R2) */
static int last_view_a = -1;
static int cur_face_a = -1;        /* facing when standing (the view), -1 = leave it */
static int cur_move_a = -1;        /* wanted movement direction this frame, -1 = standing */
static int in_scope, scope_frames, scope_entry_a = -1, scope_last_a = -1;
static float look_sign = 1.0f;     /* +1 if the view's facing angle grows with the look yaw */
static int last_view_p, scope_entry_p, scope_last_p;   /* up/down angles, + = up (4096 per turn) */
static int look_set_pitch = 100000;   /* pending pitch for the direct look, 100000 = none */
static float look_turn;           /* view turn owed to the direct look (in facing units) */

/* atan2 in game angle units (4096 per turn), no math library */
static float atan2_4096(float y, float x) {
    float ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    if (ax < 1e-6f && ay < 1e-6f) return 0.0f;
    float t = ax > ay ? ay / ax : ax / ay;                     /* 0..1 */
    float r = t * 0.7853981634f - t * (t - 1.0f) * (0.2447f + 0.0663f * t);
    if (ay > ax) r = 1.5707963268f - r;
    if (x < 0) r = 3.1415926536f - r;
    if (y < 0) r = -r;
    return r * (4096.0f / 6.2831853072f);
}
static int strafe = 1;             /* keep the view direction while moving (camera auto-centre off) */
static int clean_scope = 1;        /* the game's own scope view (R2) without its overlay and sound */

static int was_on;                 /* the mod changed the game's state last frame */
static int saved_autocenter = -1;
static uint32_t g_cam;             /* the camera the game updated this frame */
static int vm_ok;                  /* view basis below is valid for this frame */
static float vm_eye[3], vm_r[3], vm_d[3], vm_f[3];

static int16_t r16(uint32_t a) { int16_t v; memcpy(&v, api->ram + (a & 0x1FFFFF), 2); return v; }
/* data addresses are the European release's; A() turns one into the running release's (API 7) */
static uint32_t A(uint32_t pal) { return api->version >= 7 && api->addr ? api->addr(pal) : pal; }
static int32_t r32(uint32_t a) { int32_t v; memcpy(&v, api->ram + (a & 0x1FFFFF), 4); return v; }
static void w16(uint32_t a, int v) { int16_t s = (int16_t)v; memcpy(api->ram + (a & 0x1FFFFF), &s, 2); }
static void w32(uint32_t a, int32_t v) { memcpy(api->ram + (a & 0x1FFFFF), &v, 4); }
static int scope_open(void) { return (r32(A(0x800efdfc)) & 0x400) || r16(A(0x800f0ca4)) == 1; }
/* manning a gun turret: the game looks through the turret with its own vision overlay (800f0ca4 = 2 then) */
static int turret_mode(void) { return (r32(A(0x800efdfc)) & 0x200) != 0; }
static int is_ptr(uint32_t p) { return p >= 0x80010000u && p < 0x80200000u && (p & 3) == 0; }

/* an object's model instance, or 0 */
static uint32_t model_of(uint32_t obj) {
    uint32_t q = (uint32_t)r32(obj + 0x88);
    if (!is_ptr(q)) return 0;
    q = (uint32_t)r32(q);
    return is_ptr(q) ? q : 0;
}

static void set_hidden(uint32_t obj, int hidden) {
    uint32_t m = model_of(obj);
    if (m) w32(m + 0x0c, hidden ? (r32(m + 0x0c) | 1) : (r32(m + 0x0c) & ~1));
}

/* small sine: good to ~1e-6 (the VR basis is built from it), avoids pulling in the math library */
static float fsin(float deg) {
    float x = deg * 0.01745329252f;
    while (x > 3.14159265f) x -= 6.28318531f;
    while (x < -3.14159265f) x += 6.28318531f;
    if (x > 1.57079633f) x = 3.14159265f - x;
    if (x < -1.57079633f) x = -3.14159265f - x;
    float x2 = x * x;
    return x * (1.0f - x2 / 6.0f * (1.0f - x2 / 20.0f * (1.0f - x2 / 42.0f * (1.0f - x2 / 72.0f * (1.0f - x2 / 110.0f)))));
}
static float fcos(float deg) { return fsin(deg + 90.0f); }
static float fsqrt1(float v) {   /* square root without the math library: exponent-halving guess + Newton */
    if (v <= 0.0f) return 0.0f;
    union { float f; uint32_t u; } g = {v};
    g.u = (g.u >> 1) + 0x1fc00000u;
    float x = g.f;
    for (int i = 0; i < 4; i++) x = 0.5f * (x + v / x);
    return x;
}

/* The hero's facing angle is kept in several copies in the hero object and in his controller
 * (hero+0xb0), and his matrix is a turn about the vertical axis by it. */
static void set_facing(uint32_t hero, int a) {
    static const int hero_offs[] = {0x116, 0x118, 0x11e, 0x120, 0x126, 0x128, 0x12e, 0x130, 0x154};
    for (int i = 0; i < (int)(sizeof hero_offs / sizeof hero_offs[0]); i++) w16(hero + hero_offs[i], a);
    uint32_t ctl = (uint32_t)r32(hero + 0xb0);
    if (is_ptr(ctl)) {
        static const int ctl_offs[] = {0x50, 0x5c, 0x68, 0x74, 0xa8};
        for (int i = 0; i < (int)(sizeof ctl_offs / sizeof ctl_offs[0]); i++) w16(ctl + ctl_offs[i], a);
    }
    float c = fcos(a * (360.0f / 4096.0f)), s = fsin(a * (360.0f / 4096.0f));
    w16(hero + 0x14 + 0, (int)(c * 4096.0f));    /* m00 */
    w16(hero + 0x14 + 4, (int)(s * 4096.0f));    /* m02 */
    w16(hero + 0x14 + 12, (int)(-s * 4096.0f));  /* m20 */
    w16(hero + 0x14 + 16, (int)(c * 4096.0f));   /* m22 */
}

static int on_foot(uint32_t hero);

static void restore(uint32_t hero, int scope) {
    if (!was_on) return;
    if (is_ptr(hero) && !scope) set_hidden(hero, 0);
    api->set_fov(1.0f);
    api->game_option("aim_to_view", 0);
    api->set_aim_origin(0, 0, 0, 0);
    api->game_option("laser_beam", 1);
    api->game_option("pad_forward", 0);
    cur_move_a = -1;
    cur_face_a = -1;
    lin_m = -1.0f;
    if (saved_autocenter >= 0) { api->game_option("cam_autocenter", saved_autocenter); saved_autocenter = -1; }
    was_on = 0;
    vm_ok = 0;
}

/* Put the eye at the hero's head, hide his body, set the field of view. Runs after the game's camera
 * update and again right before the world is drawn (the game moves the eye a little in between). */
static int32_t saved_eye[3];
static uint32_t saved_eye_vo;
static int in_render;               /* inside the game's render function (8003836c) */
/* The player's movement input (W/A/S/D or stick) as a world direction relative to the view, as a facing
 * angle (4096 per turn), or -1 when not moving. */
static int stick_a;   /* the same input as a stick angle (0 = up, 1024 = right) */
static int input_world_a(void) {
    int lx = 0, ly = 0;
    uint32_t b = api->pad(&lx, &ly);
    float mx = (float)lx, my = (float)-ly;
    if (b & (1u << 4)) my += 127.0f;
    if (b & (1u << 6)) my -= 127.0f;
    if (b & (1u << 5)) mx += 127.0f;
    if (b & (1u << 7)) mx -= 127.0f;
    if (mx * mx + my * my <= 40.0f * 40.0f) { stick_a = -1; return -1; }
    stick_a = (int)(atan2_4096(mx, my)) & 0xfff;
    float dx = vm_f[0] * my + vm_r[0] * mx, dz = vm_f[2] * my + vm_r[2] * mx;
    return (int)(atan2_4096(dx, dz)) & 0xfff;
}

static int cur_pad_dir = -1;
static void set_pad_dir(int d) { if (d != cur_pad_dir) { api->game_option("pad_dir", d); cur_pad_dir = d; } }
static int frame_pass;    /* set for the one apply() per game frame that runs before the frame is drawn */
static int wall_c = -1;   /* the game's camera reference for the controls while climbing */

static void apply(void) {
    uint32_t cam = g_cam;
    if (!is_ptr(cam)) return;
    uint32_t hero = (uint32_t)r32(A(0x800efdb8));
    uint32_t vo = (uint32_t)r32(cam + 0x40);
    int scope = scope_open();
    /* The view object records the camera that drives it (+4). In cutscenes another camera does:
     * then the mod steps aside and the cutscene plays as made. */
    int cutscene = is_ptr(vo) && (uint32_t)r32(vo + 4) != cam;
    /* Menus opened in play (inventory, giving an item to someone) draw their item icons as 3D models
     * placed in front of the game's camera, and wait for them to settle before taking input: the
     * game's own camera is kept while one is open. They switch the player's controls off
     * (*(hero+0xbc)+0x108 bit 0x40; the inventory also sets 800efdfc bit 0x80). Menus in general,
     * also the save point's memory card menu, set 800f1338 = 1 (outside the scope view). */
    if (!cutscene && is_ptr(hero)) {
        uint32_t st = (uint32_t)r32(hero + 0xbc);
        if ((r32(A(0x800efdfc)) & 0x80) || (is_ptr(st) && (r16(st + 0x108) & 0x40))) cutscene = 1;
        if (!scope && r32(A(0x800f1338)) == 1) cutscene = 1;
        if (turret_mode()) cutscene = 1;
    }
    if (enabled && scope && !cutscene) {
        if (!in_scope) {
            /* entering the scope: it looks where the first-person view looked (its yaw at 800f0ca8 uses
             * the hero's facing units) */
            in_scope = 1;
            scope_frames = 0;
            if (last_view_a >= 0) scope_entry_a = last_view_a;
            scope_entry_p = last_view_p;
        }
        if (scope_frames < 3 && scope_entry_a >= 0) {
            /* and up/down: the scope's pitch (800f0ca6, + = up, +-780) */
            int p = scope_entry_p > 780 ? 780 : scope_entry_p < -780 ? -780 : scope_entry_p;
            w16(A(0x800f0ca8), scope_entry_a);
            w16(A(0x800f0ca6), p);
            scope_frames++;
        }
        scope_last_a = r16(A(0x800f0ca8)) & 0xfff;
        scope_last_p = r16(A(0x800f0ca6));
        if (scope_walk > 0.0f) {
            /* walking while aiming: the movement keys no longer turn the aim (the mouse does), and the
             * hero is moved slowly along the scope's own view, relative to where it looks */
            api->game_option("pad_forward", 2);
            int lx = 0, ly = 0;
            uint32_t b = api->pad(&lx, &ly);
            float mx = (float)lx / 127.0f, my = (float)-ly / 127.0f;
            if (b & (1u << 4)) my += 1.0f;
            if (b & (1u << 6)) my -= 1.0f;
            if (b & (1u << 5)) mx += 1.0f;
            if (b & (1u << 7)) mx -= 1.0f;
            float len = mx * mx + my * my;
            scope_move = 0;
            if (len > 0.1f) {
                float a = scope_last_a * (360.0f / 4096.0f);
                float fx = fsin(a), fz = fcos(a);                  /* forward on the ground */
                float dx = fx * my + fz * mx, dz = fz * my - fx * mx;   /* right = forward turned 90 deg */
                float k = 1.0f / fsqrt1(len);
                scope_dx = dx * k; scope_dz = dz * k;
                scope_move = 1;   /* applied in the game's physics step (physics_hook) */
            }
        }
    }
    if (!scope && in_scope) {
        /* leaving the scope: carry on looking where the scope looked */
        in_scope = 0;
        api->game_option("pad_forward", 0);
        scope_move = 0;
        if (scope_entry_a >= 0 && scope_last_a >= 0) {
            int d = ((scope_last_a - scope_entry_a + 2048) & 0xfff) - 2048;
            look_turn += (float)d;
            look_set_pitch = scope_last_p;   /* the view keeps the scope's up/down angle */
        }
        scope_entry_a = scope_last_a = -1;
    }
    if (!enabled || !is_ptr(hero) || !is_ptr(vo) || scope || cutscene) {
        set_pad_dir(-1);
        wall_c = -1;
        restore(hero, scope);
        if (enabled && scope && scope_fov && !cutscene) api->set_fov(fov);
        return;
    }
    if (!was_on) saved_autocenter = -1;
    was_on = 1;
    if (!direct_look) {   /* without direct look, strafing relies on the runtime's "hold direction" option */
        if (strafe) { int prev = api->game_option("cam_autocenter", 0); if (saved_autocenter < 0) saved_autocenter = prev; }
        else if (saved_autocenter >= 0) { api->game_option("cam_autocenter", saved_autocenter); saved_autocenter = -1; }
    }
    for (int i = 0; i < 3; i++) {
        vm_r[i] = r16(vo + 0x0c + i * 6 + 0) / 4096.0f;
        vm_d[i] = r16(vo + 0x0c + i * 6 + 2) / 4096.0f;
        vm_f[i] = r16(vo + 0x0c + i * 6 + 4) / 4096.0f;
    }
    /* crouching (Circle) lowers the head: the eye follows, eased over a few frames */
    if (frame_pass) {
        uint32_t ac = (uint32_t)r32(hero + 0xb0);
        float want = (is_ptr(ac) && (r32(ac + 0x10) & ACT_CROUCH)) ? crouch_drop : 0.0f;
        cur_drop += (want - cur_drop) * 0.3f;
        if (cur_drop - want < 0.5f && want - cur_drop < 0.5f) cur_drop = want;
    }
    for (int i = 0; i < 3; i++) vm_eye[i] = (float)r32(hero + 0x28 + i * 4) + vm_f[i] * eye_fwd;
    vm_eye[1] -= eye_up - cur_drop;
    api->set_aim_origin(1, (int)vm_eye[0], (int)vm_eye[1], (int)vm_eye[2]);
    /* only for drawing: the game logic keeps its own camera position (see render_hook) */
    if (in_render) {
        if (saved_eye_vo != vo) {
            for (int i = 0; i < 3; i++) saved_eye[i] = r32(vo + 0x20 + i * 4);
            saved_eye_vo = vo;
        }
        for (int i = 0; i < 3; i++) w32(vo + 0x20 + i * 4, (int)vm_eye[i]);
    }
    set_hidden(hero, hide_body);
    /* view direction as a facing angle (4096 per turn, forward = (sin a, 0, cos a)) */
    int view_a = (int)(atan2_4096(vm_f[0], vm_f[2])) & 0xfff;
    last_view_a = view_a;
    {
        float hz = fsqrt1(vm_f[0] * vm_f[0] + vm_f[2] * vm_f[2]);
        last_view_p = -(int)atan2_4096(vm_f[1], hz);   /* the view's down axis is +y */
    }
    int move_a = -1;
    if (cs_move) {
        /* CS-style movement: the game's controls are relative to the camera and the hero runs where he
         * faces, so he is pointed at the wanted direction (view-relative W/S/A/D or stick) at once, and
         * the game moves him there with its own collision. Shots are traced from the eye anyway. */
        int lx = 0, ly = 0;
        uint32_t b = api->pad(&lx, &ly);
        float mx = (float)lx, my = (float)-ly;
        if (b & (1u << 4)) my += 127.0f;
        if (b & (1u << 6)) my -= 127.0f;
        if (b & (1u << 5)) mx += 127.0f;
        if (b & (1u << 7)) mx -= 127.0f;
        if (mx * mx + my * my > 40.0f * 40.0f) {
            float dx = vm_f[0] * my + vm_r[0] * mx, dz = vm_f[2] * my + vm_r[2] * mx;
            move_a = (int)(atan2_4096(dx, dz)) & 0xfff;
        }
        /* Linear movement. The game sets off creeping when the stick starts in its middle (a thumb pushing
         * it) and only runs most of a second later; its physics then ramps the speed up (+10 a tick to 35)
         * and slides on after the stick is let go. So while the stick is out the game is told "run"
         * (pad_forward 1; the direction is the mod's anyway), its speed is scaled by how far the stick is
         * out and reached at once (physics_hook), and the slide is cancelled on letting go. The stick's
         * own length counts (a strong stick also presses the d-pad - that is full length only without it). */
        int drive = linear_move && move_a >= 0 && is_ptr(hero) && on_foot(hero);
        if (drive) {
            float sl = fsqrt1((float)(lx * lx + ly * ly)) / 127.0f;
            if (sl < 0.2f && (b & 0xF0u)) sl = 1.0f;
            float m = (sl - 40.0f / 127.0f) / (1.0f - 40.0f / 127.0f);
            lin_m = m < 0.05f ? 0.05f : m > 1.0f ? 1.0f : m;
        } else {
            if (lin_m >= 0.0f) lin_stop = 4;
            lin_m = -1.0f;
        }
        api->game_option("pad_forward", drive ? 1 : 0);
        /* the game runs straight "forward" relative to its camera; for the hero's update (which comes
         * before the next camera update) the camera's yaw is turned to the movement direction - the
         * picture was already built from the real view above */
        cur_move_a = move_a;   /* applied again inside the game's steering (steer_hook) */
    }
    if (frame_pass) {
        /* On a climbing wall the game reads the stick relative to a camera direction of its own (not
         * the view; it is where third person shows the wall from) and climbs towards the result: into
         * the wall = up, along it = sideways. It stores the resulting world direction at controller
         * +0x74, so the reference is that minus the stick angle it saw; the stick is then turned so
         * W/A/S/D act relative to the view (W into the wall = up). */
        uint32_t ctl = (uint32_t)r32(hero + 0xb0);
        int w = input_world_a(), pd = -1;
        if (is_ptr(ctl) && (r32(ctl + 0x10) & 0x04000000u)) {
            int seen = cur_pad_dir >= 0 ? cur_pad_dir : stick_a;
            if (seen >= 0) wall_c = (r16(ctl + 0x74) - seen) & 0xfff;
            if (w >= 0 && wall_c >= 0) pd = (w - wall_c) & 0xfff;
        } else wall_c = -1;
        set_pad_dir(pd);
    }
    /* The facing itself is only set inside the game's on-foot steering (steer_hook): while the
     * game runs anything else for the hero - climbing a ladder, vaulting, cutscene moves - the mod
     * leaves him alone. */
    cur_face_a = face_view ? view_a : -1;
    api->set_fov(fov);
    api->game_option("aim_to_view", 1);   /* shots go to the centre of the screen */
    api->game_option("laser_beam", laser_beam);
    vm_ok = 1;
}

/* VR: where each gun sits in the hand, cm along its barrel (+ = forward): the model's origin is not at the
 * grip on every gun. By the weapon object's type (*(obj+0x10)+0x32). */
static float grip_smg, grip_rpg, grip_laser, grip_ion, grip_plasma, grip_blade;
static int show_hands;   /* draw the real controllers (an axis cross at each grip) while adjusting these */
static float grip_of(uint32_t gun) {
    uint32_t d = (uint32_t)r32(gun + 0x10);
    switch (is_ptr(d) ? r16(d + 0x32) : -1) {
    case 4: return grip_smg;
    case 46: return grip_rpg;
    case 45: return grip_laser;
    case 44: return grip_ion;
    case 43: return grip_plasma;
    case 3: return grip_blade;
    }
    return 0.0f;
}

/* VR: the weapon sits in the tracked right hand, pointing where the controller points. */
static void place_weapon(uint32_t gun, const float hp[3], const float hr[9]) {
    float ax[3][3], base[3];   /* ax[k] = k-th local axis of the weapon in world space */
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < 3; i++) ax[k][i] = hr[i * 3 + k];
    float fwd = grip_of(gun) * 1.83f;   /* cm -> game units (the VR world scale's default 183 per metre) */
    for (int i = 0; i < 3; i++) base[i] = hp[i] + ax[2][i] * fwd;
    uint32_t model = model_of(gun);
    for (int i = 0; i < 3; i++) {
        int t = (int)base[i];
        for (int k = 0; k < 3; k++) {
            int v = (int)(ax[k][i] * 4096.0f);
            w16(gun + 0x14 + i * 6 + k * 2, v);
            if (model) w16(model + 0x74 + i * 6 + k * 2, v);
        }
        w32(gun + 0x28 + i * 4, t);
        if (model) w32(model + 0x88 + i * 4, t);
    }
}

static int sext12(int v) { v &= 0xfff; return v >= 0x800 ? v - 0x1000 : v; }

/* The orientation the runtime removes again when it draws each eye: yaw(y) * pitch(x), as a quaternion
 * (x, y, z, w) from the head's yaw (+ = left) and pitch (+ = up) in facing units, 4096 per turn. */
static void make_basis(float yu, float pu, float basis[4]) {
    float ya = yu * (360.0f / 4096.0f) * 0.5f, pa = pu * (360.0f / 4096.0f) * 0.5f;   /* half angles in degrees */
    float sy = fsin(ya), cy = fcos(ya), sp = fsin(pa), cp = fcos(pa);
    basis[0] = cy * sp; basis[1] = sy * cp; basis[2] = -sy * sp; basis[3] = cy * cp;
}

/* VR (a headset mod publishes the head pose, API 4): the head turns the view - its yaw is added to the
 * body's (mouse) yaw, the pitch is the head's - so walking and aiming follow where you look. The
 * orientation applied is handed back to the runtime (vr_set_basis), which adds only what is left
 * (roll, the newest head motion) when it draws each eye. Facing units: 4096 per turn, + = right / up. */
static int vr_head(float* yaw_u, float* pitch_u, float basis[4]) {
    if (api->version < 4 || !api->vr_get_head) return 0;
    C12VrPose h;
    if (!api->vr_get_head(&h)) return 0;
    const float* q = h.q;   /* OpenXR: x right, y up, -z ahead */
    float fx = -2.0f * (q[0] * q[2] + q[1] * q[3]);
    float fy = -2.0f * (q[1] * q[2] - q[0] * q[3]);
    float fz = -(1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]));
    float hz = fsqrt1(fx * fx + fz * fz);
    float yu = atan2_4096(-fx, -fz);                      /* + = left (about +y), facing units */
    float pu = atan2_4096(fy, hz);                        /* + = up */
    if (pu > 900.0f) pu = 900.0f;
    if (pu < -900.0f) pu = -900.0f;
    *yaw_u = -yu;
    *pitch_u = pu;
    make_basis(yu, pu, basis);
    return 1;
}

/* Direct look: the mod keeps the view angles itself (cam+0x20 pitch, cam+0x22 yaw, 4096 per turn,
 * pitch 0 = level), adds the raw mouse movement to them and rebuilds the view rotation from them with
 * the game's own angle-to-matrix routine (800a1db8). The game's camera normally eases towards a
 * target direction; that easing is what made mouse look feel slow. */
static void camera_hook(uint32_t* r, C12OrigFn orig) {
    uint32_t cam = r[4];
    uint32_t hero = (uint32_t)r32(A(0x800efdb8)), vo = (uint32_t)r32(cam + 0x40);
    /* the game updates more than one camera per frame; only the one that follows the hero is ours */
    if (!is_ptr(hero) || !is_ptr(vo) || (uint32_t)r32(cam + 0x44) != hero + 0x14) { orig(r); return; }
    g_cam = cam;
    int active = enabled && direct_look && !scope_open() && !turret_mode() && (uint32_t)r32(vo + 4) == cam;
    if (active) {
        if (!look_valid) {
            look_yaw = (float)(r16(cam + 0x22) & 0xfff);
            look_pitch = (float)sext12(r16(cam + 0x20));
            saved_ac2 = api->game_option("cam_autocenter", 1);   /* the runtime's own "hold direction" would fight this */
            look_valid = 1;
        }
    }
    float hy = 0.0f, hp = 0.0f, basis[4];
    int vr = active && vr_head(&hy, &hp, basis);
    if (active) {
        float dy = 0, dp = 0;
        api->mouse_look(&dy, &dp);
        look_yaw += dy + look_turn * look_sign;
        look_turn = 0;
        if (look_set_pitch != 100000) { look_pitch = (float)look_set_pitch; look_set_pitch = 100000; }
        if (!vr) look_pitch -= dp;   /* in VR the head alone looks up and down */
        w16(cam + 0x20, (int)(vr ? hp : look_pitch) & 0xfff);
        w16(cam + 0x22, (int)(look_yaw + hy) & 0xfff);
    }
    orig(r);
    if (active) {
        if (!strafe) {   /* let the game swing the view behind the hero as in third person */
            look_yaw = (float)(r16(cam + 0x22) & 0xfff) - hy;
            if (!vr) look_pitch = (float)sext12(r16(cam + 0x20));
        }
        if (look_pitch > 900.0f) look_pitch = 900.0f;
        if (look_pitch < -900.0f) look_pitch = -900.0f;
        while (look_yaw >= 4096.0f) look_yaw -= 4096.0f;
        while (look_yaw < 0.0f) look_yaw += 4096.0f;
        w16(cam + 0x20, (int)(vr ? hp : look_pitch) & 0xfff);
        w16(cam + 0x22, (int)(look_yaw + hy) & 0xfff);
        if (vr) {
            /* The game keeps its view angles in whole 1/4096 turns: what its matrix is built from is the
             * rounded angle, not the head's. Hand the runtime that one, so that only the head's own
             * motion since this frame is added when each eye is drawn (else every frame's rounding error
             * shows as a small shake of the whole picture). */
            float d = (float)((int)(look_yaw + hy) & 0xfff) - look_yaw;
            if (d > 2048.0f) d -= 4096.0f;
            if (d < -2048.0f) d += 4096.0f;
            make_basis(-d, (float)sext12((int)hp), basis);
            api->vr_set_basis(basis);
        }
        uint32_t v0 = r[2], v1 = r[3];
        r[4] = cam + 0x20;
        r[5] = vo + 0x0c;
        api->call(0x800a1db8);
        r[2] = v0; r[3] = v1;
    } else if (look_valid) {
        look_valid = 0;
        if (saved_ac2 >= 0) api->game_option("cam_autocenter", saved_ac2);
    }
    apply();   /* the weapon's callback, later in the frame, needs this frame's view */
}

static void draw_hook(uint32_t* r, C12OrigFn orig) {
    api->game_option("scope_overlay", enabled && clean_scope && !turret_mode() ? 0 : 1);
    apply();
    orig(r);
}

/* 8003836c renders a frame: the camera update and every draw happen inside it, the game logic (controls,
 * shooting) before it. The eye sits in the hero's head only during it; afterwards the game's own camera
 * position is put back, because the game works out camera-relative controls (on ladders, on top of
 * boxes) and smooths its camera from it, and a camera inside the hero breaks both. */
/* 8006540c(world) picks the visible part of the level for this frame (camera setup 80065570, then the
 * walk over the level's cells 800681a0) - in the game logic, before 8003836c, where the view object
 * still holds the game's own camera position. Seen from there, places the eye sees (beside and below
 * it, from high ground) were left out and stayed black: it gets the eye for the duration of the call. */
static void visibility_hook(uint32_t* r, C12OrigFn orig) {
    uint32_t cam = g_cam;
    uint32_t vo = is_ptr(cam) ? (uint32_t)r32(cam + 0x40) : 0;
    if (!was_on || !vm_ok || !is_ptr(vo) || in_render) { orig(r); return; }
    int32_t keep[3];
    /* the test runs from a point a little behind the eye: the frustum's footprint starts at its apex,
     * so seen from inside the head it is too narrow beside the hero and cells right next to him at the
     * screen's edges (a wall at arm's length) were left out */
    for (int i = 0; i < 3; i++) { keep[i] = r32(vo + 0x20 + i * 4); w32(vo + 0x20 + i * 4, (int32_t)(vm_eye[i] - vm_f[i] * 120.0f)); }
    orig(r);
    for (int i = 0; i < 3; i++) w32(vo + 0x20 + i * 4, keep[i]);
}

static void render_hook(uint32_t* r, C12OrigFn orig) {
    api->game_option("vr_show_hands", show_hands);
    saved_eye_vo = 0;
    in_render = 1;
    frame_pass = 1;
    apply();
    frame_pass = 0;
    orig(r);
    in_render = 0;
    if (saved_eye_vo) {
        /* The game turns the player's input into a direction from where its camera stands relative to
         * the hero. Its own camera lags behind turns and is pushed aside by walls, so it is put
         * straight behind the hero along the view instead, at the game camera's own distance. */
        uint32_t hero = (uint32_t)r32(A(0x800efdb8));
        if (is_ptr(hero) && vm_ok) {
            float hx = (float)r32(hero + 0x28), hz = (float)r32(hero + 0x30);
            float dx = hx - (float)saved_eye[0], dz = hz - (float)saved_eye[2];
            float dist = fsqrt1(dx * dx + dz * dz);
            if (dist < 300.0f) dist = 300.0f;
            if (dist > 1500.0f) dist = 1500.0f;   /* e.g. right after a teleport */
            float fl = fsqrt1(vm_f[0] * vm_f[0] + vm_f[2] * vm_f[2]);
            if (fl > 0.1f) {
                saved_eye[0] = (int32_t)(hx - vm_f[0] / fl * dist);
                saved_eye[2] = (int32_t)(hz - vm_f[2] / fl * dist);
            }
        }
        for (int i = 0; i < 3; i++) w32(saved_eye_vo + 0x20 + i * 4, saved_eye[i]);
        saved_eye_vo = 0;
    }
}

static void weapon_hook(uint32_t* r, C12OrigFn orig) {
    uint32_t hero = (uint32_t)r32(A(0x800efdb8)), cur = (uint32_t)r32(A(0x800efdc8));
    orig(r);
    C12VrPose vh;
    float hp[3], hr[9];
    /* also in the scope view (R2): there the gun's matrix steers the laser's and the plasma's shots too */
    if (((was_on && vm_ok) || (enabled && in_scope)) && is_ptr(hero) && is_ptr(cur) && cur == (uint32_t)r32(hero + 0x54) && (uint32_t)r32(cur + 0x50) == hero &&
        api->version >= 5 && api->vr_get_hand(1, &vh) && api->vr_to_world(&vh, hp, hr))
        place_weapon(cur, hp, hr);   /* VR: the weapon follows the controller */
}

/* 80035d90(mode) opens the game's own views (1 = scope, 2 = turret) and starts the scope level, facing
 * the hero's way. Its view is built from those angles before the mod's per-frame code runs again, so the
 * first frames looked level and then jumped to where the first-person view had looked: the angles are
 * set right here instead. */
static void scope_open_hook(uint32_t* r, C12OrigFn orig) {
    int mode = (int)r[4];
    orig(r);
    if (enabled && mode == 1 && was_on && last_view_a >= 0) {
        int p = last_view_p > 780 ? 780 : last_view_p < -780 ? -780 : last_view_p;
        w16(A(0x800f0ca8), last_view_a);
        w16(A(0x800f0ca6), p);
    }
}

/* 8005f380(desc, ...) queues a sound effect. Opening the scope view requests two: 800d24cc and
 * 800d24e8 (the switch-on blip and the hum that loops while the view is open). A skipped one must return
 * -1, the game's "no sound": the view keeps the handle and stops it on closing, and 0 is a real handle
 * (sound node 0), so stopping it freed that node twice and broke the sound pool (black screen after a
 * later reload). */
static void sfx_hook(uint32_t* r, C12OrigFn orig) {
    if (enabled && clean_scope && (r[4] == A(0x800d24ccu) || r[4] == A(0x800d24e8u))) { r[2] = 0xffffffffu; return; }
    orig(r);
}

/* The hero's action flags (*(hero+0xb0)+0x10): only low bits while standing or running, plus 0x40000000
 * while crouching; climbing a wall or ladder (0x04000000), vaulting onto something (0x00400000) and
 * pushing a crate (0x10000000) set other high ones. In those the game steers him itself (relative to the
 * wall or crate), so the mod keeps out. */
static int on_foot(uint32_t hero) {
    uint32_t c = (uint32_t)r32(hero + 0xb0);
    return !is_ptr(c) || (r32(c + 0x10) & 0xffff0000u & ~ACT_CROUCH) == 0;
}

/* 8001dea0 steers the current object (800efdc8) towards the target angle at *(obj+0x9c)+0x1a. For
 * the hero, while CS-style movement is on and he is moving, target and facing are the wanted
 * direction right before it runs, so he runs exactly that way (with the game's own collision). */
static void steer_hook(uint32_t* r, C12OrigFn orig) {
    uint32_t hero = (uint32_t)r32(A(0x800efdb8));
    if (was_on && is_ptr(hero) && (uint32_t)r32(A(0x800efdc8)) == hero && on_foot(hero)) {
        int a = (cs_move && cur_move_a >= 0) ? cur_move_a : cur_face_a;
        if (a >= 0) {
            uint32_t tg = (uint32_t)r32(hero + 0x9c);
            /* the physics body: current yaw at +0x1a and the yaw it turns towards at +0x48 (low 12 bits;
             * the game sets that one from its own camera-relative reading of the controls) */
            if (is_ptr(tg)) { w16(tg + 0x1a, a); w32(tg + 0x48, (r32(tg + 0x48) & ~0xfff) | a); }
            set_facing(hero, a);
        }
    }
    orig(r);
}

/* 8002bb90(obj, dir, speed) prepares an object's movement: it turns the physics body's yaw (+0x1a)
 * towards the wanted yaw (+0x48, which the game sets from its camera-relative reading of the controls
 * using its own camera position - that lags and is pushed aside by walls) and gives the direction to
 * the physics step. For the hero both yaws are the wanted direction right before it runs. */
static void move_prep_hook(uint32_t* r, C12OrigFn orig) {
    uint32_t hero = (uint32_t)r32(A(0x800efdb8));
    if (was_on && is_ptr(hero) && r[4] == hero) {
        uint32_t tg = (uint32_t)r32(hero + 0x9c);
        if (on_foot(hero)) {
            int a = (cs_move && cur_move_a >= 0) ? cur_move_a : cur_face_a;
            if (a >= 0 && is_ptr(tg)) { w16(tg + 0x1a, a); w32(tg + 0x48, (r32(tg + 0x48) & ~0xfff) | a); }
        }
    }
    orig(r);
}

/* 80053da0(controller) reads the controls into the hero's wanted direction (controller +0x50, also kept
 * at +0x74): the stick angle plus the game camera's yaw (800f1344). The moves the hero can start on a
 * button - climbing onto a ledge (Circle, 8001ff20) among them - need it within 45 degrees of his
 * facing; in the first-person view the game's camera is not where he heads, so Circle crouched instead
 * of climbing. While he moves on foot it is the direction the mod moves him in. */
static void controls_hook(uint32_t* r, C12OrigFn orig) {
    uint32_t ctl = r[4], hero = (uint32_t)r32(A(0x800efdb8));
    orig(r);
    if (was_on && is_ptr(hero) && is_ptr(ctl) && ctl == (uint32_t)r32(hero + 0xb0) && on_foot(hero) && r32(ctl + 0x54) != 0) {
        int a = (cs_move && cur_move_a >= 0) ? cur_move_a : cur_face_a;
        if (a >= 0) {
            if ((r32(ctl + 0x50) & 0xfff) == (r32(ctl + 0x74) & 0xfff)) w32(ctl + 0x74, a);
            w32(ctl + 0x50, a);
        }
    }
}

/* 80022154(obj, ...) starts and stops running. Starting from a standstill it compares the direction
 * it read from the controls (800eff04, relative to its own camera) with the hero's facing and, if they
 * are more than 22.5 degrees apart, turns him on the spot first. The mod keeps the facing at the
 * wanted direction itself, so that turn would never finish (on stretches where the game's camera does
 * not look along the view he stood still): the game's reading is set to the same direction. */
static void run_hook(uint32_t* r, C12OrigFn orig) {
    uint32_t hero = (uint32_t)r32(A(0x800efdb8));
    if (was_on && is_ptr(hero) && r[4] == hero && on_foot(hero)) {
        int a = (cs_move && cur_move_a >= 0) ? cur_move_a : cur_face_a;
        if (a >= 0) {
            set_facing(hero, a);
            w32(A(0x800eff04), (r32(A(0x800eff04)) & ~0xfffu) | a);
        }
    }
    orig(r);
}

/* 8002c048(obj, dir, speed) is the game's physics step: it moves an object along dir (unit vector
 * x 4096, in the scratchpad) at speed, with the game's own collision. In the scope view it is called
 * for the hero with speed 0; while walking there the mod passes its direction and a slow speed. */
static void physics_hook(uint32_t* r, C12OrigFn orig) {
    uint32_t hero = (uint32_t)r32(A(0x800efdb8));
    if (enabled && in_scope && scope_move && scope_walk > 0.0f && r[4] == hero && r[6] == 0) {
        api->write32(r[5] + 0, (uint32_t)(int32_t)(scope_dx * 4096.0f));
        api->write32(r[5] + 4, 0);
        api->write32(r[5] + 8, (uint32_t)(int32_t)(scope_dz * 4096.0f));
        r[6] = (uint32_t)(int)scope_walk;
    }
    /* Linear movement (see the camera hook): the physics body (*(hero+0x9c)) keeps its current speed at
     * +0x84, which it raises towards the wanted speed by 10 a tick, and a slide velocity (x, y, z at +0x64,
     * 1/4096 units a tick) the game sets when the hero stops. */
    uint32_t tg = is_ptr(hero) ? (uint32_t)r32(hero + 0x9c) : 0;
    int lin = linear_move && was_on && !in_scope && r[4] == hero && is_ptr(tg) && on_foot(hero);
    if (lin && lin_m >= 0.0f && (int)r[6] > 0 && (int)r[6] <= 64) {
        int s = (int)((float)(int)r[6] * lin_m + 0.5f);
        r[6] = (uint32_t)(s < 1 ? 1 : s);
        w32(tg + 0x84, (int)r[6]);
    } else if (lin && lin_m < 0.0f && lin_stop > 0 && (int)r[6] > 0 && (int)r[6] <= 64) {
        r[6] = 0;   /* the game read "run" once more before the stick was let go */
        w32(tg + 0x84, 0);
    }
    orig(r);
    if (lin && lin_m < 0.0f && lin_stop > 0) {
        lin_stop--;
        w32(tg + 0x64, 0); w32(tg + 0x68, 0); w32(tg + 0x6c, 0);
    }
}

/* A save state was loaded: the view and the scope bookkeeping start again from the game's own camera. */
static void state_loaded(void) {
    if (look_valid && saved_ac2 >= 0) api->game_option("cam_autocenter", saved_ac2);   /* taken again on the next frame */
    look_valid = 0;
    look_turn = 0.0f;
    look_set_pitch = 100000;
    in_scope = 0;
    scope_move = 0;
    scope_entry_a = scope_last_a = -1;
    last_view_a = -1;
    vm_ok = 0;
    saved_eye_vo = 0;
    wall_c = -1;
}

__declspec(dllexport) int c12_mod_init(const C12ModApi* a) {
    if (a->version < 2) return 0;
    api = a;
    api->mod_info("First person", "Play from the hero's eyes with the normal controls. No scope overlay, no scope sound.", &enabled);
    api->setting_float("fov", "Field of view (1 = original)", &fov, 0.7f, 2.0f);
    api->setting_float("eye_up", "Eye height", &eye_up, 150.0f, 450.0f);
    api->setting_float("crouch_drop", "Eye drop when crouching", &crouch_drop, 0.0f, 200.0f);
    api->setting_float("eye_fwd", "Eye forward / back", &eye_fwd, -150.0f, 150.0f);
    api->setting_bool("direct_look", "Direct mouse look (no camera easing)", &direct_look);
    api->setting_bool("strafe", "Keep looking where you aim while moving (strafe)", &strafe);
    api->setting_bool("cs_move", "CS-style movement (backpedal and strafe relative to the view)", &cs_move);
    api->setting_bool("show_hands", "VR: show the real controllers (to adjust the grips below)", &show_hands);
    api->setting_float("grip_smg", "VR: AG-35 in the hand (cm, + = forward)", &grip_smg, -40.0f, 40.0f);
    api->setting_float("grip_rpg", "VR: RV-40 in the hand (cm, + = forward)", &grip_rpg, -40.0f, 40.0f);
    api->setting_float("grip_laser", "VR: XK-50 laser in the hand (cm, + = forward)", &grip_laser, -40.0f, 40.0f);
    api->setting_float("grip_ion", "VR: ion cannon in the hand (cm, + = forward)", &grip_ion, -40.0f, 40.0f);
    api->setting_float("grip_plasma", "VR: alien plasma in the hand (cm, + = forward)", &grip_plasma, -40.0f, 40.0f);
    api->setting_float("grip_blade", "VR: blade in the hand (cm, + = forward)", &grip_blade, -40.0f, 40.0f);
    api->setting_bool("linear_move", "Speed follows the stick at once (no run-up, no slide; with CS-style movement)", &linear_move);
    api->setting_float("scope_walk", "Walking speed while aiming (0 = keys turn the aim; running is 41)", &scope_walk, 0.0f, 41.0f);
    api->setting_bool("scope_fov", "Same field of view in the scope (R2)", &scope_fov);
    api->setting_bool("laser_beam", "Laser sight beam (the dot stays)", &laser_beam);
    api->setting_bool("face_view", "Hero faces where you look (shots go to the crosshair)", &face_view);
    api->setting_bool("hide_body", "Hide the hero's body", &hide_body);
    api->setting_bool("clean_scope", "Scope view (R2) without scan lines, tint and hum", &clean_scope);
    api->hook(0x8005f380, sfx_hook);
    api->hook(0x80035d90, scope_open_hook);
    api->hook(0x80053da0, controls_hook);
    if (api->version >= 3) api->on_state_loaded(state_loaded);
    if (api->version >= 8) {   /* the hand attach routine every gun calls: the jal at 80073394+0x14 */
        uint32_t w = (uint32_t)r32(A(0x80073394) + 0x14);
        if ((w >> 26) == 3) api->hook_native(0x80000000u | ((w & 0x03FFFFFFu) << 2), weapon_hook);
    }
    return api->hook(0x80018320, camera_hook) && api->hook(0x80065494, draw_hook) && api->hook(0x80073394, weapon_hook) && api->hook(0x8001dea0, steer_hook) && api->hook(0x8002c048, physics_hook) && api->hook(0x8003836c, render_hook) && api->hook(0x8002bb90, move_prep_hook) && api->hook(0x80022154, run_hook) && api->hook(0x8006540c, visibility_hook);
}
