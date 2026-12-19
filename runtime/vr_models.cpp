// The controllers' own 3D models in the headset, from the user's SteamVR install (never shipped: SteamVR and
// its drivers keep them as <name>\<name>.json + OBJ parts + one PNG under resources\rendermodels). Each part's
// vertices are already in the model's space; the JSON's "openxr_grip" component is where the OpenXR grip pose
// sits in it, so a model is drawn at the grip pose times the inverse of that. Loaded once on a background
// thread: the texture is sampled into vertex colours (the native triangle path textures only from the
// emulated VRAM) and the mesh is simplified by vertex clustering (about 80k triangles a controller in the
// PlayStation VR2 Sense models, a few thousand after).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincodec.h>
#include <atomic>
#include <math.h>
#include <stdio.h>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "psx.h"
#include "gpu3d.h"
#include "c12_mod_api.h"

namespace {

struct Mesh {
    std::vector<float> pos, nrm;   // grip space (x right, y up, -z ahead, metres), 3 per vertex
    std::vector<u32> col;          // 0x00BBGGRR
    std::vector<u32> idx;          // 3 per triangle
};
Mesh g_mesh[2];
std::atomic<int> g_state{0};      // 0 not started, 1 loading, 2 ready, 3 failed
bool g_on;
bool g_pose_ok[2];
C12VrPose g_pose[2];
float g_tune[6];

std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
bool is_dir(const std::string& p) { DWORD a = GetFileAttributesA(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
bool is_file(const std::string& p) { DWORD a = GetFileAttributesA(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
std::vector<std::string> subdirs(const std::string& d) {
    std::vector<std::string> r;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((d + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return r;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != '.') r.push_back(fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return r;
}
bool read_text(const std::string& p, std::string& out) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? (size_t)n : 0);
    bool ok = n <= 0 || fread(&out[0], 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    return ok;
}

// Steam's install and its other libraries (libraryfolders.vdf "path" entries)
std::vector<std::string> steam_libraries() {
    std::vector<std::string> libs;
    char buf[MAX_PATH];
    DWORD n = sizeof buf;
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamPath", RRF_RT_REG_SZ, nullptr, buf, &n) == ERROR_SUCCESS) {
        std::string root = buf;
        for (auto& c : root) if (c == '/') c = '\\';
        libs.push_back(root);
        std::string vdf;
        if (read_text(root + "\\steamapps\\libraryfolders.vdf", vdf)) {
            size_t p = 0;
            while ((p = vdf.find("\"path\"", p)) != std::string::npos) {
                size_t a = vdf.find('"', p + 6), b = a == std::string::npos ? a : vdf.find('"', a + 1);
                if (b == std::string::npos) break;
                std::string s;
                for (size_t i = a + 1; i < b; i++) { if (vdf[i] == '\\' && i + 1 < b && vdf[i + 1] == '\\') i++; s += vdf[i]; }
                if (lower(s) != lower(root)) libs.push_back(s);
                p = b;
            }
        }
    }
    if (libs.empty()) libs.push_back("C:\\Program Files (x86)\\Steam");
    return libs;
}

// every resources\rendermodels folder of SteamVR, its drivers and add-ons (the PlayStation VR2 app's plug-in)
std::vector<std::string> model_roots() {
    std::vector<std::string> roots;
    for (const auto& lib : steam_libraries()) {
        std::string common = lib + "\\steamapps\\common";
        std::string svr = common + "\\SteamVR";
        if (is_dir(svr + "\\resources\\rendermodels")) roots.push_back(svr + "\\resources\\rendermodels");
        for (const auto& d : subdirs(svr + "\\drivers"))
            if (is_dir(svr + "\\drivers\\" + d + "\\resources\\rendermodels")) roots.push_back(svr + "\\drivers\\" + d + "\\resources\\rendermodels");
        for (const auto& d : subdirs(common))
            if (is_dir(common + "\\" + d + "\\SteamVR_Plug-In\\resources\\rendermodels")) roots.push_back(common + "\\" + d + "\\SteamVR_Plug-In\\resources\\rendermodels");
    }
    return roots;
}

// a left/right pair: <base>_left and <base>_right folders, each with its <name>.json; the most likely ones first
bool find_pair(std::string& left, std::string& right) {
    static const char* prefer[] = {"playstation_vr2", "knu", "quest", "oculus", "vive", "wmr", ""};
    for (const char* want : prefer)
        for (const auto& root : model_roots())
            for (const auto& d : subdirs(root)) {
                std::string l = lower(d);
                if (l.size() < 5 || l.compare(l.size() - 5, 5, "_left") || l.find(want) == std::string::npos) continue;
                std::string base = d.substr(0, d.size() - 5);
                std::string L = root + "\\" + d, R = root + "\\" + base + "_right";
                if (is_file(L + "\\" + d + ".json") && is_file(R + "\\" + base + "_right.json")) { left = L; right = R; return true; }
            }
    return false;
}

struct Image { int w = 0, h = 0; std::vector<u8> px; };   // RGBA
bool load_png(const std::string& path, Image& img) {
    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    std::wstring wp(path.begin(), path.end());
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    bool ok = false;
    if (SUCCEEDED(wic->CreateDecoderFromFilename(wp.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
        UINT w, h;
        conv->GetSize(&w, &h);
        img.px.resize((size_t)w * h * 4);
        if (SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)img.px.size(), img.px.data()))) { img.w = (int)w; img.h = (int)h; ok = true; }
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    wic->Release();
    return ok;
}

// a JSON number array after "key" inside the block that starts at `from`
bool json_vec3(const std::string& js, size_t from, const char* key, float out[3]) {
    size_t end = js.find('}', from);
    size_t k = js.find(std::string("\"") + key + "\"", from);
    if (k == std::string::npos || (end != std::string::npos && k > end)) return false;
    size_t a = js.find('[', k);
    if (a == std::string::npos) return false;
    return sscanf(js.c_str() + a, "[ %f , %f , %f", &out[0], &out[1], &out[2]) == 3;
}

struct V3 { float x, y, z; };
V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

// a model's parts as triangles with a colour per corner, in model space
struct Soup { std::vector<V3> p; std::vector<u32> c; std::vector<u8> a; };   // 3 entries per triangle
void load_obj(const std::string& dir, const std::string& file, std::unordered_map<std::string, Image>& texs, Soup& s) {
    std::string txt;
    if (!read_text(dir + "\\" + file, txt)) return;
    std::vector<V3> v;
    std::vector<float> vt;
    const Image* tex = nullptr;
    size_t p = 0;
    while (p < txt.size()) {
        size_t e = txt.find('\n', p);
        if (e == std::string::npos) e = txt.size();
        const char* l = txt.c_str() + p;
        if (l[0] == 'v' && l[1] == ' ') { V3 q; if (sscanf(l + 2, "%f %f %f", &q.x, &q.y, &q.z) == 3) v.push_back(q); }
        else if (l[0] == 'v' && l[1] == 't') { float a, b; if (sscanf(l + 3, "%f %f", &a, &b) == 2) { vt.push_back(a); vt.push_back(b); } }
        else if (!strncmp(l, "mtllib ", 7)) {
            std::string mtl(l + 7, txt.c_str() + e);
            while (!mtl.empty() && (mtl.back() == '\r' || mtl.back() == ' ')) mtl.pop_back();
            std::string m;
            if (read_text(dir + "\\" + mtl, m)) {
                size_t k = m.find("map_Kd ");
                if (k != std::string::npos) {
                    size_t ke = m.find_first_of("\r\n", k);
                    std::string png = m.substr(k + 7, ke == std::string::npos ? std::string::npos : ke - k - 7);
                    auto it = texs.find(png);
                    if (it == texs.end()) { Image img; load_png(dir + "\\" + png, img); it = texs.emplace(png, std::move(img)).first; }
                    if (it->second.w) tex = &it->second;
                }
            }
        } else if (l[0] == 'f' && l[1] == ' ') {
            int vi[16], ti[16], n = 0;
            const char* q = l + 2;
            while (n < 16 && q < txt.c_str() + e) {
                while (*q == ' ') q++;
                if (q >= txt.c_str() + e || *q == '\r') break;
                int a = 0, b = 0;
                a = atoi(q);
                const char* sl = q;
                while (*sl && *sl != '/' && *sl != ' ' && *sl != '\r' && *sl != '\n') sl++;
                if (*sl == '/') b = atoi(sl + 1);
                vi[n] = a < 0 ? (int)v.size() + a : a - 1;
                ti[n] = b < 0 ? (int)vt.size() / 2 + b : b - 1;
                n++;
                while (*q && *q != ' ' && *q != '\r' && *q != '\n') q++;
            }
            for (int k = 1; k + 1 < n; k++) {
                int c3[3] = {0, k, k + 1};
                bool valid = true;
                for (int j : c3) valid = valid && vi[j] >= 0 && vi[j] < (int)v.size();
                if (!valid) continue;
                for (int j : c3) {
                    s.p.push_back(v[vi[j]]);
                    u32 col = 0xc0c0c0;
                    u8 al = 255;
                    if (tex && ti[j] >= 0 && ti[j] * 2 + 1 < (int)vt.size()) {
                        float u = vt[ti[j] * 2], w = vt[ti[j] * 2 + 1];
                        u -= floorf(u); w -= floorf(w);
                        int x = (int)(u * tex->w), y = (int)((1.0f - w) * tex->h);
                        x = x < 0 ? 0 : x >= tex->w ? tex->w - 1 : x;
                        y = y < 0 ? 0 : y >= tex->h ? tex->h - 1 : y;
                        const u8* px = &tex->px[((size_t)y * tex->w + x) * 4];
                        col = px[0] | (px[1] << 8) | (px[2] << 16);
                        al = px[3];
                    }
                    s.c.push_back(col);
                    s.a.push_back(al);
                }
            }
        }
        p = e + 1;
    }
}

// vertex clustering: every corner snaps to its cell's average, triangles that collapse go
void simplify(const Soup& s, float cell, Mesh& m) {
    struct Acc { double x = 0, y = 0, z = 0, r = 0, g = 0, b = 0, nx = 0, ny = 0, nz = 0; int n = 0; };
    std::unordered_map<long long, u32> id;
    std::vector<Acc> acc;
    std::vector<u32> tri;
    auto key = [&](V3 q) {
        long long x = (long long)floorf(q.x / cell) + 4096, y = (long long)floorf(q.y / cell) + 4096, z = (long long)floorf(q.z / cell) + 4096;
        return (x << 26) | (y << 13) | z;
    };
    std::unordered_map<unsigned long long, bool> seen;
    for (size_t t = 0; t + 2 < s.p.size(); t += 3) {
        if (s.a[t] < 128 && s.a[t + 1] < 128 && s.a[t + 2] < 128) continue;   // see-through in the texture
        V3 fn = cross(sub(s.p[t + 1], s.p[t]), sub(s.p[t + 2], s.p[t]));
        u32 c[3];
        for (int j = 0; j < 3; j++) {
            long long k = key(s.p[t + j]);
            auto it = id.find(k);
            if (it == id.end()) { it = id.emplace(k, (u32)acc.size()).first; acc.emplace_back(); }
            Acc& A = acc[it->second];
            A.x += s.p[t + j].x; A.y += s.p[t + j].y; A.z += s.p[t + j].z;
            u32 col = s.c[t + j];
            A.r += col & 255; A.g += (col >> 8) & 255; A.b += (col >> 16) & 255;
            A.nx += fn.x; A.ny += fn.y; A.nz += fn.z;
            A.n++;
            c[j] = it->second;
        }
        if (c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
        u32 lo = c[0] < c[1] ? (c[0] < c[2] ? c[0] : c[2]) : (c[1] < c[2] ? c[1] : c[2]);
        u32 hi = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : (c[1] > c[2] ? c[1] : c[2]);
        u32 mid = c[0] + c[1] + c[2] - lo - hi;
        unsigned long long sk = ((unsigned long long)lo << 42) | ((unsigned long long)mid << 21) | hi;
        if (!seen.emplace(sk, true).second) continue;
        tri.insert(tri.end(), c, c + 3);
    }
    m.pos.resize(acc.size() * 3);
    m.nrm.resize(acc.size() * 3);
    m.col.resize(acc.size());
    for (size_t i = 0; i < acc.size(); i++) {
        const Acc& A = acc[i];
        double n = A.n ? A.n : 1, l = sqrt(A.nx * A.nx + A.ny * A.ny + A.nz * A.nz);
        m.pos[i * 3] = (float)(A.x / n); m.pos[i * 3 + 1] = (float)(A.y / n); m.pos[i * 3 + 2] = (float)(A.z / n);
        if (l < 1e-12) l = 1;
        m.nrm[i * 3] = (float)(A.nx / l); m.nrm[i * 3 + 1] = (float)(A.ny / l); m.nrm[i * 3 + 2] = (float)(A.nz / l);
        m.col[i] = (u32)(A.r / n) | ((u32)(A.g / n) << 8) | ((u32)(A.b / n) << 16);
    }
    m.idx = std::move(tri);
}

// rotate_xyz (degrees, about x, then y, then z) as a 3x3 row-major matrix
void euler(const float d[3], float R[9]) {
    float a = d[0] * 0.01745329f, b = d[1] * 0.01745329f, c = d[2] * 0.01745329f;
    float ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b), cc = cosf(c), sc = sinf(c);
    float X[9] = {1, 0, 0, 0, ca, -sa, 0, sa, ca}, Y[9] = {cb, 0, sb, 0, 1, 0, -sb, 0, cb}, Z[9] = {cc, -sc, 0, sc, cc, 0, 0, 0, 1};
    float T[9];
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) T[i * 3 + j] = Y[i * 3] * X[j] + Y[i * 3 + 1] * X[3 + j] + Y[i * 3 + 2] * X[6 + j];
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) R[i * 3 + j] = Z[i * 3] * T[j] + Z[i * 3 + 1] * T[3 + j] + Z[i * 3 + 2] * T[6 + j];
}

bool load_hand(const std::string& dir, Mesh& m) {
    std::string name = dir.substr(dir.find_last_of('\\') + 1), js;
    if (!read_text(dir + "\\" + name + ".json", js)) return false;
    // into grip space: the inverse of where OpenXR's grip pose sits on the model
    float o[3] = {0, 0, 0}, r[3] = {0, 0, 0}, R[9];
    size_t g = js.find("\"openxr_grip\"");
    if (g != std::string::npos) { json_vec3(js, g, "origin", o); json_vec3(js, g, "rotate_xyz", r); }
    euler(r, R);
    const float cell = 0.0035f;   // metres: about 10k triangles a controller, close to the original up close
    // Each part is simplified on its own: the shells of a body lie a millimetre or two apart, and clustered
    // together the dark inner one showed through the white outer one in specks.
    std::unordered_map<std::string, Image> texs;
    size_t p = 0, in = 0;
    while ((p = js.find("\"filename\"", p)) != std::string::npos) {
        size_t a = js.find('"', p + 10), b = a == std::string::npos ? a : js.find('"', a + 1);
        if (b == std::string::npos) break;
        std::string f = js.substr(a + 1, b - a - 1);
        p = b;
        if (lower(f).size() <= 4 || lower(f).compare(f.size() - 4, 4, ".obj") != 0) continue;
        Soup s;
        load_obj(dir, f, texs, s);
        for (auto& q : s.p) {
            float d[3] = {q.x - o[0], q.y - o[1], q.z - o[2]};
            q = {R[0] * d[0] + R[3] * d[1] + R[6] * d[2], R[1] * d[0] + R[4] * d[1] + R[7] * d[2], R[2] * d[0] + R[5] * d[1] + R[8] * d[2]};
        }
        in += s.p.size() / 3;
        Mesh part;
        simplify(s, cell, part);
        u32 base = (u32)m.col.size();
        m.pos.insert(m.pos.end(), part.pos.begin(), part.pos.end());
        m.nrm.insert(m.nrm.end(), part.nrm.begin(), part.nrm.end());
        m.col.insert(m.col.end(), part.col.begin(), part.col.end());
        for (u32 i : part.idx) m.idx.push_back(base + i);
    }
    logf("vr models: %s: %u triangles -> %u (%s)\n", name.c_str(), (unsigned)in, (unsigned)(m.idx.size() / 3), g != std::string::npos ? "at openxr_grip" : "no openxr_grip");
    return !m.idx.empty();
}
void load_all() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::string l, r;
    bool ok = false;
    if (!find_pair(l, r)) logf("vr models: no controller models found in the SteamVR install\n");
    else {
        logf("vr models: %s and %s\n", l.c_str(), r.c_str());
        ok = load_hand(l, g_mesh[0]) && load_hand(r, g_mesh[1]);
    }
    g_state.store(ok ? 2 : 3, std::memory_order_release);
}

void qmul(const float a[4], const float b[4], float o[4]) {
    o[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    o[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    o[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    o[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}
void qrot(const float q[4], const float v[3], float o[3]) {
    float t[3] = {2 * (q[1] * v[2] - q[2] * v[1]), 2 * (q[2] * v[0] - q[0] * v[2]), 2 * (q[0] * v[1] - q[1] * v[0])};
    o[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
    o[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
    o[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
}
void axis_q(int ax, float deg, float q[4]) {
    float h = deg * 0.00872665f;
    q[0] = q[1] = q[2] = 0;
    q[ax] = sinf(h);
    q[3] = cosf(h);
}

// this frame's models in tracking space (both eyes use them)
std::vector<float> g_wp;      // positions
std::vector<u32> g_wc;        // shaded colours
std::vector<u32> g_widx;      // triangles (into g_wp)
}   // namespace

void vr_models_set(int on, const C12VrPose* left, const C12VrPose* right, const float tune[6]) {
    g_on = on != 0;
    g_pose_ok[0] = left != nullptr; if (left) g_pose[0] = *left;
    g_pose_ok[1] = right != nullptr; if (right) g_pose[1] = *right;
    for (int i = 0; i < 6; i++) g_tune[i] = tune ? tune[i] : 0.0f;
    int expect = 0;
    if (g_on && g_state.compare_exchange_strong(expect, 1)) std::thread(load_all).detach();
}

// once per frame: the models where the controllers are (tune: the right hand's offset, x y z in metres along the
// grip's axes, and pitch / yaw / roll in degrees; the left hand's mirrored)
void vr_models_prepare() {
    g_wp.clear(); g_wc.clear(); g_widx.clear();
    if (!g_on || g_state.load(std::memory_order_acquire) != 2) return;
    static const float L[3] = {0.27f, 0.89f, 0.37f};   // light from above, a little ahead and right (tracking space)
    for (int h = 0; h < 2; h++) {
        if (!g_pose_ok[h]) continue;
        const Mesh& m = g_mesh[h];
        float sx = h == 0 ? -1.0f : 1.0f;
        float qp[4], qy[4], qr[4], t1[4], tq[4], q[4];
        axis_q(0, g_tune[3], qp); axis_q(1, sx * g_tune[4], qy); axis_q(2, sx * g_tune[5], qr);
        qmul(qy, qp, t1); qmul(t1, qr, tq);
        qmul(g_pose[h].q, tq, q);
        float tp[3] = {sx * g_tune[0], g_tune[1], g_tune[2]}, off[3];
        qrot(g_pose[h].q, tp, off);
        u32 base = (u32)(g_wp.size() / 3);
        size_t nv = m.col.size();
        for (size_t i = 0; i < nv; i++) {
            float w[3], n[3];
            qrot(q, &m.pos[i * 3], w);
            qrot(q, &m.nrm[i * 3], n);
            for (int k = 0; k < 3; k++) g_wp.push_back(g_pose[h].p[k] + off[k] + w[k]);
            float d = n[0] * L[0] + n[1] * L[1] + n[2] * L[2];
            float s = 0.42f + 0.58f * (d > 0 ? d : -0.3f * d);   // two-sided (the parts' winding is not consistent)
            u32 c = m.col[i];
            int r = (int)((c & 255) * s), g = (int)(((c >> 8) & 255) * s), b = (int)(((c >> 16) & 255) * s);
            g_wc.push_back((u32)(r > 255 ? 255 : r) | ((u32)(g > 255 ? 255 : g) << 8) | ((u32)(b > 255 ? 255 : b) << 16));
        }
        for (u32 i : m.idx) g_widx.push_back(base + i);
    }
}

// the prepared models as triangles in eye `v`'s own space (game axes and units)
int vr_models_for_eye(const C12VrView& v, float upm, std::vector<N3Vtx>& out) {
    out.clear();
    if (g_widx.empty()) return 0;
    float iq[4] = {-v.eye.q[0], -v.eye.q[1], -v.eye.q[2], v.eye.q[3]};
    size_t nv = g_wc.size();
    static std::vector<N3Vtx> ev;
    ev.resize(nv);
    for (size_t i = 0; i < nv; i++) {
        float d[3] = {g_wp[i * 3] - v.eye.p[0], g_wp[i * 3 + 1] - v.eye.p[1], g_wp[i * 3 + 2] - v.eye.p[2]}, e[3];
        qrot(iq, d, e);
        ev[i] = N3Vtx{e[0] * upm, -e[1] * upm, -e[2] * upm, 0, 0, g_wc[i]};
    }
    out.reserve(g_widx.size());
    for (size_t t = 0; t + 2 < g_widx.size(); t += 3) {
        const N3Vtx &a = ev[g_widx[t]], &b = ev[g_widx[t + 1]], &c = ev[g_widx[t + 2]];
        if (a.z < 1.0f && b.z < 1.0f && c.z < 1.0f) continue;
        out.push_back(a); out.push_back(b); out.push_back(c);
    }
    return (int)(out.size() / 3);
}
