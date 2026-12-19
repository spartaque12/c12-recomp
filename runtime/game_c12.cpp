// Game-specific glue for C-12: Final Resistance (SCES-03364).
//
// Fibres: the engine runs its scripts/entities as stack-copying coroutines with a hand-written
// context switch (start 80035970, resume 80035a0c, yield 80035b64, exit-call 80035ae0). The guest
// side effects (stack copy, register save areas, bookkeeping) are kept exactly as the original;
// only the control transfer is replaced by native coroutines, one per guest fibre, on stacks at fixed
// addresses (costack.cpp) so that save states can copy them.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "psx.h"
#include "region.h"
#include <unordered_map>
#include <math.h>
#include "costack.h"
#include "savestate.h"

#define G_FIBRE_BASE GA(0x800cb670u)   // sp of the frame that started/resumed the running fibre
#define G_FIBRE_CUR GA(0x800ef4c4u)    // running fibre struct
#define FN_FIBRE_LOCK GA(0x800358e8u)
#define FN_FIBRE_EPILOGUE GA(0x80035b08u)

enum { FS_RUNNING, FS_YIELDED, FS_FINISHED, FS_EXITCALL };
struct HostFibre {
    CoStack co;          // its native stack (pool index = stack slot)
    bool live = false;
    HostFibre* resumer = nullptr;
    u32 guest = 0, entry = 0, exit_fn = 0, exit_arg = 0;
    int state = FS_RUNNING;
    u32 cs[4096];
    int cs_n = 0;
};
static HostFibre g_fpool[CO_SLOTS];   // [CO_MAIN_SLOT] = the game's main thread
#define g_main_fibre g_fpool[CO_MAIN_SLOT]
static HostFibre* g_cur_fibre = &g_main_fibre;
static std::unordered_map<u32, HostFibre*> g_fibres;
extern "C" { extern u32* g_cs; extern int g_cs_n; }

static inline u32 rd(u32 a) { return mem_r32(&g_ctx, a); }
static inline void wr(u32 a, u32 v) { mem_w32(&g_ctx, a, v); }

static void switch_to(HostFibre* t) {
    HostFibre* from = g_cur_fibre;
    from->cs_n = g_cs_n;
    g_cur_fibre = t;
    g_cs = t->cs;
    g_cs_n = t->cs_n;
    co_switch(&from->co, &t->co);
}

static void fibre_proc(void* p) {
    HostFibre* hf = (HostFibre*)p;
    Ctx* c = &g_ctx;
    c->r[31] = GA(0x80035a04);
    call_indirect(c, hf->entry);
    hf->state = FS_FINISHED;
    switch_to(hf->resumer);
    psx_fatal("finished fibre %08x resumed", hf->guest);
}

static void destroy(HostFibre* hf) {
    auto it = g_fibres.find(hf->guest);
    if (it != g_fibres.end() && it->second == hf) g_fibres.erase(it);
    co_free(&hf->co);
    hf->live = false;
}

static HostFibre* new_fibre(u32 guest, u32 entry) {
    int slot = co_alloc_slot();
    if (slot < 0) psx_fatal("too many fibres");
    HostFibre* hf = &g_fpool[slot];
    hf->live = true;
    hf->guest = guest;
    hf->entry = entry;
    hf->exit_fn = hf->exit_arg = 0;
    hf->state = FS_RUNNING;
    hf->cs_n = 0;
    co_create(&hf->co, slot, fibre_proc, hf);
    return hf;
}

static void run_epilogue(Ctx* c) {
    RecompFn ep = lookup_fn(FN_FIBRE_EPILOGUE);
    if (!ep) psx_fatal("fibre epilogue not recompiled (add 80035b08 to seeds)");
    ep(c);
}

// back on the resumer's context after the fibre yielded / finished / exit-called
static void fibre_proc(void* p);

static void after_switch(Ctx* c, HostFibre* hf) {
    for (;;) {
        switch (hf->state) {
        case FS_YIELDED: return;  // yield already restored the resumer's registers
        case FS_EXITCALL: {
            // 80035ae0(func, arg): the running fibre throws its stack away and continues as
            // func(arg) from the stack base. It is still the same fibre and may yield again, so
            // it gets a fresh native stack and keeps running.
            { static int n; if (n++ < 5) logf("fibre %08x restarted as %08x(%08x)\n", hf->guest, hf->exit_fn, hf->exit_arg); }
            hf->entry = hf->exit_fn;
            hf->state = FS_RUNNING;
            hf->cs_n = 0;
            co_create(&hf->co, hf->co.slot, fibre_proc, hf);   // the old stack is abandoned: start afresh in the same slot
            c->r[4] = hf->exit_arg;
            switch_to(hf);
            continue;   // back here when it yields or finishes
        }
        case FS_FINISHED:
            run_epilogue(c);
            destroy(hf);
            return;
        default: psx_fatal("fibre %08x switched back in state %d", hf->guest, hf->state);
        }
    }
}

static void push_frame(Ctx* c) {
    u32 sp = c->r[29] - 64;
    u32 t1 = rd(G_FIBRE_BASE), t3 = rd(G_FIBRE_CUR);
    wr(G_FIBRE_BASE, sp);
    wr(G_FIBRE_CUR, c->r[4]);
    wr(sp + 20, t1);
    wr(sp + 24, t3);
    wr(sp + 16, c->r[31]);
    for (int i = 0; i < 8; i++) wr(sp + 28 + i * 4, c->r[16 + i]);
    wr(sp + 60, c->r[30]);
    c->r[29] = sp;
}

static void hook_fibre_start(Ctx* c, RecompFn) {
    u32 a1 = c->r[5], a2 = c->r[6];
    push_frame(c);
    u32 sp = c->r[29];
    wr(sp + 8, a1);
    wr(sp + 12, a2);
    c->r[4] = 0;
    c->r[5] = 0;
    c->r[31] = GA(0x800359d4);
    call_indirect(c, FN_FIBRE_LOCK);
    u32 f = rd(G_FIBRE_CUR);
    u32 flags = mem_r16(c, f);
    mem_w16(c, f, (flags | 1) & ~0xCu);
    c->r[4] = rd(sp + 12);

    auto old = g_fibres.find(f);
    if (old != g_fibres.end()) destroy(old->second);   // struct reused while its previous incarnation was parked
    HostFibre* hf = new_fibre(f, rd(sp + 8));
    hf->resumer = g_cur_fibre;
    g_fibres[f] = hf;
    switch_to(hf);
    after_switch(c, hf);
}

static void hook_fibre_resume(Ctx* c, RecompFn) {
    u32 f = c->r[4];
    u32 flags = mem_r16(c, f);
    if ((flags & 0x10) || !(flags & 1)) return;
    auto it = g_fibres.find(f);
    if (it == g_fibres.end()) {
        logf("fibre %08x resumed without a native context (flags %04x) - ignored\n", f, flags);
        return;
    }
    HostFibre* hf = it->second;
    push_frame(c);
    u32 sp = c->r[29] + 16;
    u32 src = rd(f + 0x30);
    s32 n = (s16)mem_r16(c, f + 0x2e);
    do {
        sp -= 4;
        wr(sp, rd(src));
        src += 4;
        n -= 4;
    } while (n != 0);
    sp -= 16;
    for (int i = 0; i < 8; i++) c->r[16 + i] = rd(f + 8 + i * 4);
    c->r[30] = rd(f + 0x28);
    c->r[25] = rd(f + 4);
    c->r[31] = GA(0x80035ad0);
    c->r[29] = sp;
    hf->resumer = g_cur_fibre;
    hf->state = FS_RUNNING;
    switch_to(hf);
    after_switch(c, hf);
}

static void hook_fibre_yield(Ctx* c, RecompFn orig) {
    HostFibre* hf = g_cur_fibre;
    if (hf == &g_main_fibre) psx_fatal("fibre yield outside a fibre");
    orig(c);  // saves registers + stack into the fibre, restores the resumer's registers
    hf->state = FS_YIELDED;
    switch_to(hf->resumer);
    // resumed: registers and guest stack were re-established by hook_fibre_resume
}

static void hook_fibre_exitcall(Ctx* c, RecompFn) {
    HostFibre* hf = g_cur_fibre;
    if (hf == &g_main_fibre) psx_fatal("fibre exit-call outside a fibre");
    hf->exit_fn = c->r[4];
    hf->exit_arg = c->r[5];
    hf->state = FS_EXITCALL;
    c->r[29] = rd(G_FIBRE_BASE);
    switch_to(hf->resumer);
    psx_fatal("dead fibre resumed");
}

// ---- save states ---------------------------------------------------------------------------
// Every fibre's native stack is copied (from its saved stack pointer to the top of its slot) together
// with its bookkeeping; the main thread (slot 0) is switched out in state_point() while this runs.
CoStack* game_main_stack() { return &g_main_fibre.co; }
static void fibre_io(StateIO& s, HostFibre* hf) {
    s.pod(hf->guest); s.pod(hf->entry); s.pod(hf->exit_fn); s.pod(hf->exit_arg); s.pod(hf->state);
    int res = hf->resumer ? hf->resumer->co.slot : -1;
    s.pod(res);
    if (s.load) hf->resumer = res >= 0 && res < CO_SLOTS ? &g_fpool[res] : nullptr;
    s.pod(hf->cs_n);
    s.raw(hf->cs, sizeof hf->cs);
    uint64_t rsp = (uint64_t)hf->co.rsp;
    s.pod(rsp);
    uint64_t n = (uint64_t)(hf->co.hi - (uint8_t*)rsp);
    s.pod(n);
    if (s.load) {
        if (rsp < (uint64_t)hf->co.lo || rsp + n != (uint64_t)hf->co.hi) { s.ok = false; return; }
        hf->co.rsp = (void*)rsp;
    }
    s.raw((void*)rsp, (size_t)n);
}
void fibres_state(StateIO& s) {
    s.tag("FIBR");
    int cur = g_cur_fibre->co.slot;
    s.pod(cur);
    if (!s.load) {
        int n = 0;
        for (int i = 0; i < CO_SLOTS; i++) n += g_fpool[i].live;
        s.pod(n);
        for (int i = 0; i < CO_SLOTS; i++) {
            if (!g_fpool[i].live) continue;
            s.pod(i);
            fibre_io(s, &g_fpool[i]);
        }
        return;
    }
    for (int i = 1; i < CO_SLOTS; i++) if (g_fpool[i].live) { co_free(&g_fpool[i].co); g_fpool[i].live = false; }
    co_release_all_but_main();
    g_fibres.clear();
    int n = 0;
    s.pod(n);
    for (int k = 0; k < n && s.ok; k++) {
        int i = -1;
        s.pod(i);
        if (i < 0 || i >= CO_SLOTS) { s.ok = false; break; }
        HostFibre* hf = &g_fpool[i];
        co_claim_slot(&hf->co, i);
        hf->live = true;
        fibre_io(s, hf);
        if (i != CO_MAIN_SLOT) g_fibres[hf->guest] = hf;
    }
    if (cur < 0 || cur >= CO_SLOTS) { s.ok = false; return; }
    g_cur_fibre = &g_fpool[cur];
    g_cs = g_cur_fibre->cs;
}

// ---- frame pacing ----------------------------------------------------------------------------
// libetc's VSync wait is a calibrated busy loop that times out on a faster CPU. Replace it by
// skipping emulated time straight to the next event: no timeouts at any CPU speed, no host CPU burn.
#define G_VCOUNT GA(0x800ee388u)
void idle_until_event(Ctx* c) {
    if (c->cyc < c->evt) c->cyc = c->evt;
    psx_events(c);
}
static void hook_vsync_wait(Ctx* c, RecompFn) {
    if (g_cur_fibre == &g_main_fibre) state_point();   // save / load states between frames
    s32 target = (s32)c->r[4];
    int guard = 0;
    while ((s32)rd(G_VCOUNT) < target) {
        idle_until_event(c);
        if (++guard > 2000000) { logf("VSync wait stuck (target %d, count %d)\n", target, rd(G_VCOUNT)); break; }
    }
}

// ---- native level geometry (level3d.cpp) ----------------------------------------------------
bool level3d_capture(Ctx* c);
static void hook_level_draw(Ctx* c, RecompFn orig) {
    if (!level3d_capture(c)) orig(c);   // captured: drawn natively when its display list is drawn
}
bool meshfx_capture(Ctx* c, RecompFn orig);
bool ptmodel_capture(Ctx* c);
bool sky3d_capture(Ctx* c);
bool shadow3d_capture(Ctx* c, RecompFn orig);
bool decals3d_capture(Ctx* c);
static void hook_sky_draw(Ctx* c, RecompFn orig) { if (!sky3d_capture(c)) orig(c); }
static void hook_shadow_draw(Ctx* c, RecompFn orig) { if (!shadow3d_capture(c, orig)) orig(c); }
static void hook_decals_draw(Ctx* c, RecompFn orig) { if (!decals3d_capture(c)) orig(c); }
bool settings_is_classic();
static void hook_ptmodel_draw(Ctx* c, RecompFn orig) {
    if (ptmodel_capture(c)) return;   // objects: drawn natively (level3d.cpp)
    // the menus' item icons (a view of their own): the game draws them, keeping sub-pixel positions
    extern bool g_prec_on;
    g_prec_on = c->r[6] != mem_r32(c, GA(0x800efde0)) && !settings_is_classic();
    orig(c);
    g_prec_on = false;
}
static void hook_meshfx_draw(Ctx* c, RecompFn orig) {
    if (meshfx_capture(c, orig)) return;
    // Screen-facing effects (flag 4, e.g. lamp glows): the game projects the origin to a screen point,
    // then places a sprite there (translation = screen offset, depth view +0xc4) and projects it again.
    // The widescreen squeeze and a mod's field of view went into both projections, so the glow's
    // distance from the screen centre was scaled twice (glows beside their lamps, pulled toward the
    // centre). The second projection is marked by its depth: gte.cpp keeps its offset as it is.
    extern int g_sprite_trz;
    u32 obj = c->r[4], vw = mem_r32(c, 0x1f800060);
    if ((obj >> 24) != 0x80 || (vw >> 24) != 0x80 || (mem_r32(c, obj + 0xc) & 6) != 4) { orig(c); return; }
    g_sprite_trz = (s32)mem_r16(c, vw + 0xc4);
    orig(c);
    g_sprite_trz = 0;
}

// ---- overlays ----------------------------------------------------------------------------------
// 800612b8(image, relocs) relocates a freshly loaded RELOCS\*.LVB image in place. Tell the core
// (before the relocation, so it can checksum the pristine image), then let the game relocate.
void overlay_loaded(u32 base, u32 reloc_ptr);
static void hook_relocate(Ctx* c, RecompFn orig) {
    overlay_loaded(c->r[4], c->r[5]);
    orig(c);
}

// ---- widescreen visibility ---------------------------------------------------------------------
// 80065db8 builds the four corner rays of the view frustum (camera space, s16 x/y/z + pad at
// 800f8b30) from a fixed 160x120 half-screen; the world grid is walked inside their footprint.
// For the 16:9 view the rays are spread horizontally so the extra screen area gets its geometry.
extern float g_ws_scale;
int g_ws_frustum = 1;
// option frustum_margin: wider than the picture - cells are tested by their corners, and the test runs
// in the game logic with the camera of the frame before (a turning view reveals the side it turns to)
float g_frustum_margin = 1.3f;
float g_vr_frustum = 10.0f;   // option vr_frustum: degrees added to the eyes' widest angle (-1 = no VR widening)
static void hook_frustum_corners(Ctx* c, RecompFn orig) {
    orig(c);
    extern float g_fov_mult;
    float kx = g_fov_mult, ky = g_fov_mult;   // a wider field of view (mods) widens the rays both ways
    if (g_ws_frustum && g_ws_scale != 1.0f) kx *= 1.0f / g_ws_scale;
    kx *= g_frustum_margin;   // a little margin: cells are tested by their corners
    // VR: the eyes see much more than the game's picture (a headset's lens: 50-60 degrees to each side), and
    // the head turns further before the next game frame: the rays are spread to the widest eye angle plus
    // vr_frustum degrees (10) - the parts left out were black holes at the edges of the view
    extern void (*g_vr_pacer)(double until);
    extern float g_vr_tan_x, g_vr_tan_y;
    float want_x = 0, want_y = 0;
    extern float g_vr_frustum;
    if (g_vr_pacer && g_vr_tan_x > 0.1f && g_vr_frustum >= 0.0f) {
        auto widen = [](float t) { float a = atanf(t) + g_vr_frustum * 0.01745f; return a > 1.4f ? 5.8f : tanf(a); };
        want_x = widen(g_vr_tan_x);
        want_y = widen(g_vr_tan_y);
    }
    if (kx == 1.0f && ky == 1.0f && want_x == 0) return;
    for (u32 a = GA(0x800f8b30); a < GA(0x800f8b30) + 32; a += 8) {
        float rx = kx, ry = ky;
        int z = (s16)mem_r16(c, a + 4), x0 = (s16)mem_r16(c, a), y0 = (s16)mem_r16(c, a + 2);
        if (want_x > 0 && z > 0) {
            if (x0 && fabsf(x0 * rx) < want_x * z) rx = want_x * z / fabsf((float)x0);
            if (y0 && fabsf(y0 * ry) < want_y * z) ry = want_y * z / fabsf((float)y0);
        }
        int x = (int)(x0 * rx), y = (int)(y0 * ry);
        x = x > 32767 ? 32767 : x < -32768 ? -32768 : x;
        y = y > 32767 ? 32767 : y < -32768 ? -32768 : y;
        mem_w16(c, a, (u32)(u16)(s16)x);
        mem_w16(c, a + 2, (u32)(u16)(s16)y);
    }
}

// ---- third-person camera ----------------------------------------------------------------------
// 80015b50(cam) turns the right stick into this frame's target angles: pitch at cam+0x2c, yaw at
// cam+0x2e (12-bit, 4096 per turn), current angles at cam+0x20/+0x22, flags at cam+0x18
// (0x800 / 0x1000 = pitch / yaw target given). Raw mouse: the same targets, set from mouse counts.
// When the player gives no target and the hero moves, the game swings the camera back behind him;
// holding the targets every frame instead breaks the camera's position follow (tried), so the
// auto-centre is left alone.
extern long g_cam_mx, g_cam_my;
int g_cam_log;
static void hook_cam_stick(Ctx* c, RecompFn orig) {
    u32 cam = c->r[4];
    orig(c);
    static float fx, fy;
    float scale = 0.55f * g_cfg.mouse_sens;
    fx += (float)g_cam_mx * scale;
    fy += (float)g_cam_my * scale;
    g_cam_mx = g_cam_my = 0;
    int ix = (int)fx, iy = (int)fy;
    fx -= ix; fy -= iy;
    if (g_cam_log >= 2) {
        auto v3 = [&](u32 o, int* p) { for (int i = 0; i < 3; i++) p[i] = (s16)mem_r16(c, cam + o + i * 2); };
        int e[3], t[3], a[3], f[3];
        v3(0xe4, e); v3(0x104, t); v3(0xa4, a); v3(0xf4, f);
        logf("camv e4 %d,%d,%d  104 %d,%d,%d  a4 %d,%d,%d  f4 %d,%d,%d  d38 %d d6c %d\n", e[0], e[1], e[2], t[0], t[1], t[2], a[0], a[1], a[2], f[0], f[1], f[2], (s16)mem_r16(c, cam + 0x38), (s16)mem_r16(c, cam + 0x6c));
    }
    if (g_cam_log) logf("cam %08x mode %d pitch %d yaw %d  target %d %d flags %08x\n", cam, mem_r8(c, cam + 0x77), (s16)mem_r16(c, cam + 0x20), (s16)mem_r16(c, cam + 0x22), (s16)mem_r16(c, cam + 0x2c), (s16)mem_r16(c, cam + 0x2e), mem_r32(c, cam + 0x18));
    if (!g_cfg.mouse_direct_cam) ix = iy = 0;
    u32 fl = mem_r32(c, cam + 0x18);
    if (!g_cfg.cam_autocenter) {
        // Auto-centre off: the view the player chose is held by giving it as the target every frame
        static bool valid;
        static int sp, sy, last = -100;
        if (g_frame - last > 8) valid = false;   // camera was elsewhere (first-person view, cutscene, loading)
        last = g_frame;
        // A wall behind the fixed direction squeezes the camera into the hero (cam+0x38 = current
        // distance, cam+0x6c = wanted distance). While squeezed the game's own follow takes over and
        // swings the camera into free space; the direction it ends up with is held from then on.
        static bool squeezed;
        int dist = (s16)mem_r16(c, cam + 0x38), want = (s16)mem_r16(c, cam + 0x6c);
        if (want > 0) {
            if (dist * 100 < want * 45) squeezed = true;
            else if (dist * 100 > want * 75) squeezed = false;
        }
        if (squeezed && !ix && !iy && mem_r16(c, cam + 0x2c) == 0xffff && mem_r16(c, cam + 0x2e) == 0xffff) { valid = false; return; }
        if (!valid) { sp = ((s16)mem_r16(c, cam + 0x20) + 0x400) & 0xfff; sy = mem_r16(c, cam + 0x22) & 0xfff; valid = true; }
        if (mem_r16(c, cam + 0x2c) != 0xffff) sp = (mem_r16(c, cam + 0x2c) + 0x400) & 0xfff;   // pad stick moved it
        if (mem_r16(c, cam + 0x2e) != 0xffff) sy = mem_r16(c, cam + 0x2e) & 0xfff;
        sp -= iy;
        if (sp < 0x20) sp = 0x20;
        if (sp > 0x7e0) sp = 0x7e0;
        sy = (sy + ix) & 0xfff;
        mem_w16(c, cam + 0x2c, (u32)((sp - 0x400) & 0xfff));
        mem_w16(c, cam + 0x2e, (u32)sy);
        mem_w32(c, cam + 0x18, (fl | 0x1800) & ~4u);
        return;
    }
    if (!ix && !iy) return;
    if (iy) {
        int p = (((s16)mem_r16(c, cam + 0x20) + 0x400) & 0xfff) - iy;
        if (p < 0x20) p = 0x20;
        if (p > 0x7e0) p = 0x7e0;
        mem_w16(c, cam + 0x2c, (u32)((p - 0x400) & 0xfff));
        fl |= 0x800;
    }
    if (ix) {
        mem_w16(c, cam + 0x2e, (u32)(((s16)mem_r16(c, cam + 0x22) + ix) & 0xfff));
        fl |= 0x1000;
    }
    mem_w32(c, cam + 0x18, fl & ~4u);
}

// ---- shots go to the crosshair ---------------------------------------------------------------------
// Every gun has its own per-frame callbacks (an update one and a draw one, through a per-object-type
// table, no static caller) and in them its own function per trigger, which reads the gun's own ammo
// count (800F38EC AG-35, F0 RV-40, F2 XK-50, F4 ion cannon, F6 alien plasma). Those are hooked here,
// one by one: 80073474 / 80073804 (AG-35 shot / grenade), 8007b7a8 / 8007bbec (RV-40), 80078b3c /
// 8007afc8 (XK-50), 80075574 / 800768c8 + 80076f34 (ion cannon: shot / beam start + each beam tick),
// 8006e2c4 / 8006f414 (alien plasma). The ion cannon's and the plasma's fire from inside their DRAW
// callbacks (80074c20, 8006e060), right after those re-attach the gun to the hand (8006be80 on the US
// build), so hooking the whole callback was undone before the shot; only the trigger functions
// themselves are safe. All are PAL addresses (SCES-03364) remapped through GA() by runtime/region_X.inc
// (80073474 is 0x80073888 on the US build); an address read off another release's exe must NOT go
// through GA() - region_addr() does not reject a PAL-range address it has no exact mapping for, it
// returns its nearest neighbour's mapping and silently hooks the wrong place. The weapon object is in the
// global at 800efdc8; its world MATRIX at +0x14 (rotation s16, 4096 = 1.0; position s32 at +0x28) comes
// from the hand animation. A hitscan shot is traced from the muzzle (the matrix applied to the local
// point at *(obj+0xbc)+0) along the matrix's third column, for the gun's range (squared, at
// *(obj+0xbc)+0x50); the end point (the hit, or the end of the range) is left at *(obj+0xbc)+0x38. A
// projectile starts along that column the same way. The muzzle flash and the tracer are drawn afterwards
// from the model's own matrix, so they stay with the visible gun.
// In the game's scope view the gun already fires through the crosshair. In a mod's first-person view
// (game_option "aim_to_view") the gun is beside the eye, so for the duration of the call the matrix is
// replaced by the camera's (view object 800f0110: rotation at +0x0c, rows = (right, down, forward)
// components; eye s32 at +0x20) placed so that the muzzle sits on the eye: the trace then runs exactly
// through the centre of the screen.
int g_aim_fix = 1;   // debug switch (aim_fix=0 disables)

int g_aim_to_view;   // set by mods while their own first-person view is active
int g_aim_origin_set, g_aim_origin[3];   // where those shots start (the mod's eye), if set
int g_aim_ray_set;                        // VR: shots along a controller instead of the view centre
double g_aim_ray_org[3], g_aim_ray_rot[9];   // origin (world) and axes (columns right, down, forward)
static void log_shot(Ctx* c, u32 obj, const char* tag) {
    if (g_log_level < 3) return;
    u32 st = mem_r32(c, obj + 0xbc);
    if ((st >> 24) != 0x80) return;
    double e[3], f[3], p[3], d = 0, t = 0;
    for (int i = 0; i < 3; i++) { e[i] = (g_aim_to_view && g_aim_origin_set) ? g_aim_origin[i] : (s32)mem_r32(c, GA(0x800f0110) + 0x20 + i * 4); f[i] = (s16)mem_r16(c, GA(0x800f0110) + 0x0c + i * 6 + 4) / 4096.0; p[i] = (s16)mem_r16(c, st + 0x38 + i * 2); t += (p[i] - e[i]) * f[i]; }
    for (int i = 0; i < 3; i++) { double q = p[i] - (e[i] + f[i] * t); d += q * q; }
    logf("shot %s frame %d: end %.0f,%.0f,%.0f  %.0f along the view, %.1f off the centre line\n", tag, g_frame, p[0], p[1], p[2], t, sqrt(d));
}
// The grenade launcher (80073804, the second fire) launches a projectile from the muzzle instead of
// tracing: from the eye it would start inside the hero and blow up on him, so it starts this far in
// front of the eye along the view.
static const double GRENADE_FWD = 300.0;
static void fire_aimed(Ctx* c, RecompFn orig, double fwd);
static void hook_fire(Ctx* c, RecompFn orig) { fire_aimed(c, orig, 0.0); }
static void hook_fire_grenade(Ctx* c, RecompFn orig) { fire_aimed(c, orig, GRENADE_FWD); }
static void fire_aimed(Ctx* c, RecompFn orig, double fwd) {
    u32 obj = mem_r32(c, GA(0x800efdc8));
    bool scope = (mem_r32(c, GA(0x800efdfc)) & 0x400) || (s16)mem_r16(c, GA(0x800f0ca4)) == 1;
    u32 st = (obj >> 24) == 0x80 ? mem_r32(c, obj + 0xbc) : 0;
    // The mod steps aside in the game's own aim-down-sights view (it already fires through the crosshair
    // there) UNLESS a VR controller is the one aiming: entering that view clears aim_to_view, but the
    // controller ray (g_aim_ray_set) is tracked independently of it, so every weapon keeps aiming with the
    // hand instead of falling back to the game's lock-on (which follows the hero's facing, the head in VR).
    bool use_fix = g_aim_ray_set || (g_aim_to_view && !scope);
    if (!use_fix || !g_aim_fix || (st >> 24) != 0x80) { orig(c); if (st) log_shot(c, obj, "(game)"); return; }
    const u32 vo = GA(0x800f0110);
    u16 rot[9];
    u32 pos[3];
    for (int i = 0; i < 9; i++) rot[i] = (u16)mem_r16(c, obj + 0x14 + i * 2);
    for (int i = 0; i < 3; i++) pos[i] = mem_r32(c, obj + 0x28 + i * 4);
    double m[9], off[3];
    for (int i = 0; i < 9; i++) {
        m[i] = g_aim_ray_set ? g_aim_ray_rot[i] : (s16)mem_r16(c, vo + 0x0c + i * 2) / 4096.0;
        mem_w16(c, obj + 0x14 + i * 2, (u16)(s16)lround(m[i] * 4096.0));
    }
    double org[3];
    for (int i = 0; i < 3; i++) org[i] = g_aim_ray_set ? g_aim_ray_org[i] : g_aim_origin_set ? g_aim_origin[i] : (s32)mem_r32(c, vo + 0x20 + i * 4);
    for (int k = 0; k < 3; k++) off[k] = (s16)mem_r16(c, st + k * 2);   // muzzle, in the gun's own space
    for (int i = 0; i < 3; i++) {
        double eye = org[i] + m[i * 3 + 2] * fwd;
        double mo = m[i * 3 + 0] * off[0] + m[i * 3 + 1] * off[1] + m[i * 3 + 2] * off[2];
        mem_w32(c, obj + 0x28 + i * 4, (u32)(s32)lround(eye - mo));
    }
    // the firing code also uses the view's eye: it is the mod's eye for the duration of the call
    u32 eye_saved[3];
    for (int i = 0; i < 3; i++) eye_saved[i] = mem_r32(c, vo + 0x20 + i * 4);
    u16 vrot[9];
    for (int i = 0; i < 9; i++) vrot[i] = (u16)mem_r16(c, vo + 0x0c + i * 2);
    if (g_aim_origin_set || g_aim_ray_set) for (int i = 0; i < 3; i++) mem_w32(c, vo + 0x20 + i * 4, (u32)(s32)lround(org[i] + m[i * 3 + 2] * fwd));
    if (g_aim_ray_set) for (int i = 0; i < 9; i++) mem_w16(c, vo + 0x0c + i * 2, (u16)(s16)lround(m[i] * 4096.0));   // the view looks along the ray for the shot
    orig(c);
    log_shot(c, obj, "(aimed)");
    for (int i = 0; i < 3; i++) mem_w32(c, vo + 0x20 + i * 4, eye_saved[i]);
    if (g_aim_ray_set) for (int i = 0; i < 9; i++) mem_w16(c, vo + 0x0c + i * 2, vrot[i]);
    if (mem_r32(c, GA(0x800efdc8)) == obj) {
        for (int i = 0; i < 9; i++) mem_w16(c, obj + 0x14 + i * 2, rot[i]);
        for (int i = 0; i < 3; i++) mem_w32(c, obj + 0x28 + i * 4, pos[i]);
    }
}

// 80071f5c throws the blade's second attack, called from the hero's animation (not from the blade's own
// callbacks): from the blade's position (*(hero+0x54)+0x28) toward the lock-on target (8006c05c below),
// else along the matrix of the object in 800efdd0 (or the blade's own while 800f14b8 is set) - the
// body's facing, the head in VR. With a controller aiming, both matrices look along it for the call.
static void hook_blade_throw(Ctx* c, RecompFn orig) {
    u32 hero = mem_r32(c, GA(0x800efdb8)), aim = mem_r32(c, GA(0x800efdd0));
    u32 blade = (hero >> 24) == 0x80 ? mem_r32(c, hero + 0x54) : 0;
    if (!g_aim_ray_set || !g_aim_fix || (blade >> 24) != 0x80 || (aim >> 24) != 0x80) { orig(c); return; }
    u16 rb[9], ra[9];
    for (int i = 0; i < 9; i++) {
        rb[i] = (u16)mem_r16(c, blade + 0x14 + i * 2);
        ra[i] = (u16)mem_r16(c, aim + 0x14 + i * 2);
    }
    for (int i = 0; i < 9; i++) {
        u16 v = (u16)(s16)lround(g_aim_ray_rot[i] * 4096.0);
        mem_w16(c, blade + 0x14 + i * 2, v);
        mem_w16(c, aim + 0x14 + i * 2, v);
    }
    orig(c);
    for (int i = 0; i < 9; i++) mem_w16(c, aim + 0x14 + i * 2, ra[i]);
    for (int i = 0; i < 9; i++) mem_w16(c, blade + 0x14 + i * 2, rb[i]);
}

// 8006c05c() returns the target the hero's shots go to (his lock-on target), or 0. In a mod's
// first-person view a target is only used when it lies within 3 degrees of the screen centre, so
// shots go where you look instead of jumping to an enemy elsewhere on screen.
static void hook_shot_target(Ctx* c, RecompFn orig) {
    orig(c);
    u32 t = c->r[2];
    // Same override as fire_aimed: a VR controller ray restricts the lock-on even while the mod's own
    // aim_to_view/aim_origin are cleared for the game's aim-down-sights view.
    bool use_fix = g_aim_ray_set || (g_aim_to_view && g_aim_origin_set);
    if (!use_fix || (t >> 24) != 0x80) return;
    const u32 vo = GA(0x800f0110);
    double along = 0, d2 = 0, p[3], f[3];
    for (int i = 0; i < 3; i++) {
        p[i] = (s16)mem_r16(c, t + 0x44 + i * 2) - (g_aim_ray_set ? g_aim_ray_org[i] : (double)g_aim_origin[i]);
        f[i] = g_aim_ray_set ? g_aim_ray_rot[i * 3 + 2] : (s16)mem_r16(c, vo + 0x0c + i * 6 + 4) / 4096.0;
        along += p[i] * f[i];
    }
    for (int i = 0; i < 3; i++) { double q = p[i] - f[i] * along; d2 += q * q; }
    if (along <= 0 || sqrt(d2) > along * 0.0524) c->r[2] = 0;   // tan(3 deg)
}

// debug: --trace_fn ADDR logs every call of a main-image function with a0..a3 and the guest call stack
u32 g_trace_fn;
static void hook_trace(Ctx* c, RecompFn orig) {
    logf("trace %08x frame %d a0=%08x a1=%08x a2=%08x a3=%08x ra=%08x stack:", g_trace_fn, g_frame, c->r[4], c->r[5], c->r[6], c->r[7], c->r[31]);
    if ((c->r[5] >> 24) == 0x80 || (c->r[5] >> 20) == 0x1f8) logf(" [a1: %d %d %d %d]", (s32)mem_r32(c, c->r[5]), (s32)mem_r32(c, c->r[5] + 4), (s32)mem_r32(c, c->r[5] + 8), (s32)mem_r32(c, c->r[5] + 12));
    for (int i = g_cs_n - 1, k = 0; i >= 0 && k < 10; i--, k++) logf(" %08x", g_cs[i & 4095]);
    logf("\n");
    orig(c);
}

void game_init() {
    hook_set(GA(0x80073474), hook_fire);   // each gun's own fire function per trigger (region_X.inc remaps per release)
    hook_set(GA(0x8007b7a8), hook_fire);   // RV-40 main, second
    hook_set(GA(0x8007bbec), hook_fire);
    hook_set(GA(0x80078b3c), hook_fire);   // XK-50 main, second
    hook_set(GA(0x8007afc8), hook_fire);
    hook_set(GA(0x80075574), hook_fire);   // ion cannon main, second (start, then each tick of the beam)
    hook_set(GA(0x800768c8), hook_fire);
    hook_set(GA(0x80076f34), hook_fire);
    hook_set(GA(0x8006e2c4), hook_fire);   // alien plasma main, second
    hook_set(GA(0x8006f414), hook_fire);
    hook_set(GA(0x8006c05c), hook_shot_target);
    hook_set(GA(0x80073804), hook_fire_grenade);
    hook_set(GA(0x80071f5c), hook_blade_throw);
    if (g_trace_fn) hook_set(g_trace_fn, hook_trace);
    hook_set(GA(0x80015b50), hook_cam_stick);
    hook_set(GA(0x80065db8), hook_frustum_corners);
    hook_set(GA(0x800612b8), hook_relocate);
    hook_set(GA(0x8006737c), hook_level_draw);
    hook_set(GA(0x80086810), hook_meshfx_draw);
    hook_set(GA(0x800b8cb4), hook_ptmodel_draw);
    hook_set(GA(0x8005da74), hook_sky_draw);
    hook_set(GA(0x8002dc88), hook_shadow_draw);
    hook_set(GA(0x8007e8c8), hook_decals_draw);
    hook_set(GA(0x800a1128), hook_vsync_wait);
    g_main_fibre.live = true;
    g_cs = g_main_fibre.cs;
    hook_set(GA(0x80035970), hook_fibre_start);
    hook_set(GA(0x80035a0c), hook_fibre_resume);
    hook_set(GA(0x80035b64), hook_fibre_yield);
    hook_set(GA(0x80035ae0), hook_fibre_exitcall);
}
