// Entry point: config, boot, run.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "region.h"
#include <commdlg.h>
#include "gpu.h"
#include "ui.h"
#include "savestate.h"
#include <direct.h>
#include <math.h>

// aspect= : "auto" (0: the window's shape), "21:9" / "3440x1440" / "64/27", or a number (2.37).
// Anything else is 16:9.
static double parse_aspect(const std::string& v) {
    const double def = 16.0 / 9.0;
    if (_stricmp(v.c_str(), "auto") == 0) return 0;
    const char* s = v.c_str();
    char* e = nullptr;
    double a = strtod(s, &e);
    if (e == s) return def;
    while (*e == ' ' || *e == '\t') e++;
    if (*e == ':' || *e == 'x' || *e == 'X' || *e == '/') {
        const char* s2 = e + 1;
        double b = strtod(s2, &e);
        if (e == s2 || !(b > 0)) return def;
        a /= b;
    } else if (a == 0) return 0;   // aspect=0: auto
    return a > 0 && a < 1000 ? a : def;
}

static void parse_kv(const std::string& k, const std::string& v) {
    auto I = [&](int& d) { d = atoi(v.c_str()); };
    for (int r = 0; r < 3; r++)   // cue= / cue_usa= / cue_rus=: this build's disc, or kept for the others
        if (k == k_releases[r].ini_key) { (r == C12_RELEASE ? g_cfg.cue : g_cfg.cue_others[r]) = v; return; }
    if (k == "mods") g_cfg.moddir = v;
    else if (k == "memcard") g_cfg.memcard = v;
    else if (k == "hd_textures") { if (!v.empty()) g_cfg.hd_textures = v; }   // empty (saved by older builds): the default folder
    else if (k == "hd_enabled") I(g_cfg.hd_enabled);
    else if (k == "interp") I(g_cfg.interp);
    else if (k == "present_linear") I(g_cfg.present_linear);
    else if (k == "volume") g_cfg.volume = (float)atof(v.c_str());
    else if (k == "mouse") I(g_cfg.mouse);
    else if (k == "mouse_sens") g_cfg.mouse_sens = (float)atof(v.c_str());
    else if (k == "mouse_invert_y") I(g_cfg.mouse_invert_y);
    else if (k == "mouse_invert_x") I(g_cfg.mouse_invert_x);
    else if (k == "pad_invert_x") I(g_cfg.pad_invert_x);
    else if (k == "virtual_pad") { extern int g_virtual_pad; I(g_virtual_pad); }   // tests: the input script drives a virtual SDL controller
    else if (k == "pad_invert_y") I(g_cfg.pad_invert_y);
    else if (k == "rumble") I(g_cfg.rumble);
    else if (k == "mouse_aim_invert") I(g_cfg.mouse_aim_invert);
    else if (k == "mouse_direct_aim") I(g_cfg.mouse_direct_aim);
    else if (k == "mouse_direct_cam") I(g_cfg.mouse_direct_cam);
    else if (k == "cam_autocenter") I(g_cfg.cam_autocenter);
    else if (k == "pause_in_menu") I(g_cfg.pause_in_menu);
    else if (k.rfind("bind_", 0) == 0) {
        for (int b = 0; b < 16; b++)
            if (k.substr(5) == g_btn_key[b]) sscanf(v.c_str(), "%d,%d", &g_cfg.binds[b][0], &g_cfg.binds[b][1]);
    }
    else if (k == "overlays_native") { extern int g_overlays_native; g_overlays_native = atoi(v.c_str()); }
    else if (k == "ws_frustum") { extern int g_ws_frustum; g_ws_frustum = atoi(v.c_str()); }
    else if (k == "shot_from") { extern int g_shot_from; g_shot_from = atoi(v.c_str()); }
    else if (k == "ws_flags") { extern int g_ws_flags; g_ws_flags = atoi(v.c_str()); }
    else if (k == "aim_fix") { extern int g_aim_fix; g_aim_fix = atoi(v.c_str()); }
    else if (k == "record_input") g_cfg.record_input = v;
    else if (k == "store_watch") { extern u32 g_store_watch; g_store_watch = strtoul(v.c_str(), nullptr, 16) & 0x1FFFFF; }
    else if (k == "load_state") { extern std::string g_state_file; g_state_file = v; }
    else if (k == "state_file") { extern std::string g_state_file; g_state_file = v; }
    else if (k == "save_state_at") { extern int g_state_save_frame; g_state_save_frame = atoi(v.c_str()); }
    else if (k == "vr_test") { extern int g_vr_test; extern bool g_vr_active; g_vr_test = atoi(v.c_str()); g_vr_active = g_vr_test != 0; }
    else if (k == "turret_sens") { extern float g_turret_sens; g_turret_sens = (float)atof(v.c_str()); }
    else if (k == "smooth_present") { extern int g_smooth_present; g_smooth_present = atoi(v.c_str()); }
    else if (k == "vr_frustum") { extern float g_vr_frustum; g_vr_frustum = (float)atof(v.c_str()); }
    else if (k == "frustum_margin") { extern float g_frustum_margin; g_frustum_margin = (float)atof(v.c_str()); }
    else if (k == "n3_parts") { extern int g_n3_parts; g_n3_parts = atoi(v.c_str()); }
    else if (k == "level3d") { extern int g_level3d; g_level3d = atoi(v.c_str()); }
    else if (k == "load_state_at") { extern int g_state_load_frame; g_state_load_frame = atoi(v.c_str()); }
    else if (k == "trace_fn") { extern u32 g_trace_fn; g_trace_fn = strtoul(v.c_str(), nullptr, 16); }
    else if (k == "dbg_skip") { extern int g_dbg_skip; g_dbg_skip = atoi(v.c_str()); }
    else if (k == "cam_log") { extern int g_cam_log; g_cam_log = atoi(v.c_str()); }
    else if (k == "ramdump") { extern int g_ramdump_every; g_ramdump_every = atoi(v.c_str()); }
    else if (k == "ws_view") { extern int g_ws_view; g_ws_view = atoi(v.c_str()); }
    else if (k == "hud_fix") { extern int g_hud_fix; g_hud_fix = atoi(v.c_str()); }
    else if (k == "test_classic") { extern int g_test_classic[4]; sscanf(v.c_str(), "%d,%d,%d,%d", &g_test_classic[0], &g_test_classic[1], &g_test_classic[2], &g_test_classic[3]); }
    else if (k == "test_menu") { extern int g_test_menu; g_test_menu = atoi(v.c_str()); }
    else if (k == "dbg_gpu") { extern int g_dbg_gpu; g_dbg_gpu = atoi(v.c_str()); }
    else if (k == "dbg_frame") { extern int g_dbg_frame; g_dbg_frame = atoi(v.c_str()); }
    else if (k.rfind("n3_", 0) == 0) { extern void n3_option(const char*, const char*); n3_option(k.c_str(), v.c_str()); }
    else if (k == "scale") I(g_cfg.scale);
    else if (k == "widescreen") I(g_cfg.widescreen);
    else if (k == "aspect") g_cfg.aspect = parse_aspect(v);
    else if (k == "filter") I(g_cfg.filter);
    else if (k == "vsync") I(g_cfg.vsync);
    else if (k == "fullscreen") I(g_cfg.fullscreen);
    else if (k == "width") I(g_cfg.win_w);
    else if (k == "height") I(g_cfg.win_h);
    else if (k == "cpu_bias") g_cfg.cpu_bias = atof(v.c_str());
    else if (k == "fps60") {}   // removed option (2x-speed 50 fps); still accepted in old ini files
    else if (k == "pgxp" || k == "perspective" || k == "near_clip" || k == "near_keep") {}   // removed with PGXP
    else if (k == "audio_interp") I(g_cfg.audio_interp);
    else if (k == "audio_latency_ms") I(g_cfg.audio_latency_ms);
    else if (k == "reverb") I(g_cfg.reverb);
    else if (k == "log") I(g_log_level);
    else if (k == "dump_textures") I(g_cfg.dump_textures);
    else if (k == "cd_fast") { extern int g_cd_fast; g_cd_fast = atoi(v.c_str()); }
    else if (k.compare(0, 4, "mod.") == 0) { extern void mods_ini_value(const std::string& k, const std::string& v); mods_ini_value(k, v); }
}

static void load_ini(const char* path) {
    FILE* f = fopen(path, "r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == ';' || *p == '[' || !*p) continue;
        char* eq = strchr(p, '=');
        if (!eq) continue;
        std::string k(p, eq), v(eq + 1);
        for (size_t i = 1; i < v.size(); i++)   // inline comment: whitespace followed by '#'
            if (v[i] == '#' && (v[i - 1] == ' ' || v[i - 1] == '\t')) { v.erase(i); break; }
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
        while (!v.empty() && (v[0] == ' ' || v[0] == '"')) v.erase(0, 1);
        while (!v.empty() && v.back() == '"') v.pop_back();
        parse_kv(k, v);
    }
    fclose(f);
}

void gpu_set_backend(GpuBackend* b);
extern float g_ws_scale;
u32 g_peek_ptr, g_peek_off;

// The one place that knows the picture's shape. widescreen = 0: 4:3. Else `aspect`, or with aspect = auto (0)
// the window's own shape (the configured window size while there is no window: headless, start-up).
// Narrower than 4:3 stays 4:3 (letterboxed); wider than 32:9 stays 32:9.
double video_aspect() {
    if (!g_cfg.widescreen) return 4.0 / 3.0;
    double a = g_cfg.aspect;
    if (!(a > 0)) {
        static double seen;   // the window's last known shape: kept while it's minimised
        int w = 0, h = 0;
        if (plat_client_size(w, h)) seen = (double)w / h;
        a = seen > 0 ? seen : g_cfg.win_w > 0 && g_cfg.win_h > 0 ? (double)g_cfg.win_w / g_cfg.win_h : 16.0 / 9.0;
    }
    if (a < 4.0 / 3.0) a = 4.0 / 3.0;
    if (a > 32.0 / 9.0) a = 32.0 / 9.0;
    return a;
}

// The GTE's horizontal squeeze for that shape: 4:3 / aspect. Exactly 1 at 4:3 (code tests != 1.0f for
// "widescreen is on") and exactly 0.75 at 16:9.
void video_update_aspect() {
    double a = video_aspect();
    if (!g_cfg.widescreen || fabs(a - 4.0 / 3.0) < 1e-6) g_ws_scale = 1.0f;
    else if (fabs(a - 16.0 / 9.0) < 1e-6) g_ws_scale = 0.75f;
    else g_ws_scale = (float)((4.0 / 3.0) / a);
}

// Double-click friendly start-up: run from wherever c12.ini lives (next to the exe or one level up),
// so the relative paths (hd_textures, mods, saves) resolve no matter how the program was launched.
static void find_home() {
    if (GetFileAttributesA("c12.ini") != INVALID_FILE_ATTRIBUTES) return;   // started from the right folder
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string dir = exe;
    dir.erase(dir.find_last_of("\\/"));
    std::string up = dir.substr(0, dir.find_last_of("\\/"));
    if (GetFileAttributesA((dir + "\\c12.ini").c_str()) != INVALID_FILE_ATTRIBUTES) SetCurrentDirectoryA(dir.c_str());
    else if (GetFileAttributesA((up + "\\c12.ini").c_str()) != INVALID_FILE_ATTRIBUTES) SetCurrentDirectoryA(up.c_str());
    else SetCurrentDirectoryA(dir.c_str());
}

static void fail(const char* msg) {
    logf("%s\n", msg);
    if (!g_cfg.headless) MessageBoxA(nullptr, msg, "C-12: Final Resistance", MB_OK | MB_ICONERROR);
}

// Ask for the disc image when none is configured (or the configured one is gone).
static bool pick_disc() {
    char file[MAX_PATH] = "";
    char cwd[MAX_PATH];
    GetCurrentDirectoryA(MAX_PATH, cwd);
    OPENFILENAMEA ofn = {};
    ofn.lStructSize = sizeof ofn;
    ofn.lpstrFilter = "PlayStation disc image (*.cue)\0*.cue\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    std::string title = std::string("Select your C-12: Final Resistance (") + k_releases[C12_RELEASE].label + ") disc image";
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    bool ok = GetOpenFileNameA(&ofn) != 0;
    SetCurrentDirectoryA(cwd);
    if (ok) g_cfg.cue = file;
    return ok;
}

// One Windows command-line argument, quoted so the program it's passed to reads it back unchanged.
static std::string quote_arg(const std::string& a) {
    if (!a.empty() && a.find_first_of(" \t\"") == std::string::npos) return a;
    std::string q = "\"";
    size_t bs = 0;
    for (char ch : a) {
        if (ch == '\\') { bs++; continue; }
        if (ch == '"') q.append(bs * 2 + 1, '\\');
        else q.append(bs, '\\');
        bs = 0;
        q += ch;
    }
    q.append(bs * 2, '\\');
    return q + "\"";
}

// --disc names a disc of any release (RecompLauncher passes the player's copy this way). When it's another
// release's, its program (c12.exe, c12_usa.exe or c12_rus.exe, beside this one) plays it with the same
// arguments. Returns false if that program isn't there; otherwise exits with its exit code.
static bool play_with_other_release(int argc, char** argv, const char* program) {
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string other = exe;
    other.erase(other.find_last_of("\\/") + 1);
    other += program;
    if (GetFileAttributesA(other.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    std::string cmd = quote_arg(other);
    for (int i = 1; i < argc; i++) cmd += " " + quote_arg(argv[i]);
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessA(other.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    WaitForSingleObject(pi.hProcess, INFINITE);   // stay running, so whoever started us sees the game's exit code
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    exit((int)code);
}

int main(int argc, char** argv) {
    // crashes: note the exception and where it happened in c12.log
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG {
        u64 a = (u64)e->ExceptionRecord->ExceptionAddress;
        HMODULE m = nullptr;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m)) GetModuleFileNameA(m, name, MAX_PATH);
        logf("CRASH: exception %08x at %p (%s+%llx), rsp %p, frame %d\n", (unsigned)e->ExceptionRecord->ExceptionCode, (void*)a, name,
             (unsigned long long)(a - (u64)m), (void*)e->ContextRecord->Rsp, g_frame);
        return EXCEPTION_CONTINUE_SEARCH;
    });
    if (AttachConsole(ATTACH_PARENT_PROCESS)) freopen("CONOUT$", "w", stdout);   // keep logging when run from a terminal
    find_home();
    setvbuf(stdout, nullptr, _IONBF, 0);
    settings_defaults();
    load_ini("c12.ini");
    bool sw = false, hw = false, save_cfg = false;
    std::string disc;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--headless") g_cfg.headless = 1;
        else if (a == "--disc" && i + 1 < argc) disc = argv[++i];
        else if (a == "--sw") sw = true;
        else if (a == "--hw") hw = true;
        else if (a == "--save-config") save_cfg = true;
        else if (a == "--peek" && i + 2 < argc) { g_peek_ptr = strtoul(argv[i + 1], nullptr, 16); g_peek_off = strtoul(argv[i + 2], nullptr, 16); i += 2; }
        else if (a == "--bioslog" && i + 1 < argc) { extern int g_bios_log_from; g_bios_log_from = atoi(argv[++i]); }
        else if (a == "--pcm" && i + 1 < argc) { extern FILE* g_wav; g_wav = fopen(argv[++i], "wb"); }
        else if (a == "--frames" && i + 1 < argc) g_cfg.max_frames = atoi(argv[++i]);
        else if (a == "--shots" && i + 1 < argc) g_cfg.shot_dir = argv[++i];
        else if (a == "--every" && i + 1 < argc) g_cfg.shot_every = atoi(argv[++i]);
        else if (a == "--input" && i + 1 < argc) g_cfg.input_script = argv[++i];
        else if (a == "--watch" && i + 1 < argc) { extern u32 g_watch_addr; g_watch_addr = strtoul(argv[++i], nullptr, 16); }
        else if (a.rfind("--", 0) == 0 && i + 1 < argc) parse_kv(a.substr(2), argv[i + 1]), i++;
    }
    if (save_cfg) { settings_save("c12.ini"); return 0; }
    if (!disc.empty()) g_cfg.cue = disc;   // this run's disc; c12.ini keeps its own
    bool picked = false;
    if (g_cfg.cue.empty() || GetFileAttributesA(g_cfg.cue.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (g_cfg.headless || !pick_disc()) {
            fail((std::string("No disc image selected. Set ") + k_releases[C12_RELEASE].ini_key + "=<path to .cue> in c12.ini.").c_str());
            return 1;
        }
        picked = true;
    }
    if (!g_cfg.shot_dir.empty()) _mkdir(g_cfg.shot_dir.c_str());
    core_init();
    { extern void profiler_start(); profiler_start(); }
    if (!cdrom_init(g_cfg.cue)) { fail(("Cannot open the disc image:\n" + g_cfg.cue + "\n(the .bin files must be next to the .cue)").c_str()); return 1; }
    std::vector<u8> exe;
    const C12Release& me = k_releases[C12_RELEASE];
    if (!disc.empty()) {
        u32 lba, size;
        if (!cdrom_find_file(me.boot, &lba, &size))
            for (int r = 0; r < 3; r++)
                if (r != C12_RELEASE && cdrom_find_file(k_releases[r].boot, &lba, &size)) {
                    play_with_other_release(argc, argv, k_releases[r].exe);   // returns only if that program is missing
                    break;
                }
    }
    if (!cdrom_read_file(me.boot, exe) || !load_exe_mem(exe.data(), exe.size())) {
        fail((std::string("This disc is not C-12: Final Resistance (") + me.label + "), the release " + me.exe + " plays (" + me.ini_key +
              "= in c12.ini). The others: c12.exe Europe, c12_usa.exe USA, c12_rus.exe Russia.").c_str());
        return 1;
    }
    video_update_aspect();
    if (picked) settings_save("c12.ini");
    if (!plat_init()) { fail("Could not create the game window."); return 1; }
    video_update_aspect();   // again: aspect=auto follows the window that now exists
    bios_init();
    timers_init();
    gpu_init();
    spu_init();
    sio_init();
    { extern void game_init(); game_init(); }
    mods_init();   // after the built-in hooks so mods can replace them
    if (!sw && (!g_cfg.headless || hw)) {
        if (hw_backend_init()) gpu_set_backend(&g_hw_backend);
        else logf("hardware renderer unavailable, using software\n");
    }
    logf("boot: pc=%08x sp=%08x\n", g_ctx.pc, g_ctx.r[29]);
    // the game runs on its own coroutine stack so that save states can copy it (savestate.cpp)
    state_run_game([](void*) {
        guest_call(&g_ctx, g_ctx.pc);
        logf("guest main returned\n");
        exit(0);
    });
    return 0;
}
