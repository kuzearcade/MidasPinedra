/*
 * MidasPinedra: fast3d rendering backend for the Pinedra GPU (OpenGL 1.x / ES 1.1 class, fixed
 * function, no shaders). Replaces Midas's GLSL backend (gfx_opengl.cpp) behind the same
 * GfxRenderingAPI; video.c reaches it as gfx_opengl_api (renamed by the build).
 *
 *  - combiners: gfx_pinedra_cc maps each draw onto GL_COMBINE texture env stages
 *  - vertices: fast3d's clip-space float stream, drawn with identity matrices (the driver clips)
 *  - fog: EXT_fog_coord with the per-vertex fog factor fast3d computes
 *  - render targets: EXT_framebuffer_object
 *
 * Original code for MidasPinedra, MIT licensed.
 */
#include <stddef.h>
#include <sched.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>
#include <unordered_map>

#include <SDL.h>
#include <SDL_opengl.h>

#include "gfx_rendering_api.h"
#include "gfx_cc.h"
#include "gfx_pinedra_cc.h"

#ifndef GL_WINDOW_VERTICES_PND
#define GL_WINDOW_VERTICES_PND 0x1D105 /* pinedra.h, driver 0.5.44+: vertices in window coordinates */
#endif
/* Window-vertex path (MP_WINVERT, on unless =0): a retained draw with nothing at or behind the near
 * plane is projected here and handed over as window x, y, depth and 1/w, which skips the driver
 * thread's transform and clipping (the guard band cuts what runs off the screen). That thread is
 * the limit on open levels (stage 35). The viewport, depth range and polygon offset are mirrored
 * here for it. */
static int s_vp[4] = { 0, 0, 640, 480 };
static float s_dr[2] = { 0.0f, 0.9999995f };
static bool s_poly_off = false;
static bool s_have_win = false;
static bool s_win_on = false;
static std::vector<float> s_rwin;
static unsigned long long s_ret_win;
static void batch_flush(void);
static inline void win_mode(bool on) {
    if (on == s_win_on) return;
    if (on) glEnable(GL_WINDOW_VERTICES_PND); else glDisable(GL_WINDOW_VERTICES_PND);
    s_win_on = on;
}

#ifndef GL_FOG_COORDINATE_SOURCE_EXT
#define GL_FOG_COORDINATE_SOURCE_EXT 0x8450
#define GL_FOG_COORDINATE_EXT 0x8451
#define GL_FOG_COORDINATE_ARRAY_EXT 0x8457
#endif
#ifndef GL_FRAMEBUFFER_EXT
#define GL_FRAMEBUFFER_EXT 0x8D40
#define GL_RENDERBUFFER_EXT 0x8D41
#define GL_COLOR_ATTACHMENT0_EXT 0x8CE0
#define GL_DEPTH_ATTACHMENT_EXT 0x8D00
#define GL_STENCIL_ATTACHMENT_EXT 0x8D20
#define GL_FRAMEBUFFER_COMPLETE_EXT 0x8CD5
#define GL_DEPTH24_STENCIL8_EXT 0x88F0
#endif
#ifndef GL_READ_FRAMEBUFFER_EXT
#define GL_READ_FRAMEBUFFER_EXT 0x8CA8
#define GL_DRAW_FRAMEBUFFER_EXT 0x8CA9
#endif
#ifndef GL_MIRRORED_REPEAT
#define GL_MIRRORED_REPEAT 0x8370
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

/* RDP z modes and texture wrap bits (gbi.h values) */
#define MP_ZMODE_OPA 0x000
#define MP_ZMODE_INTER 0x400
#define MP_ZMODE_XLU 0x800
#define MP_ZMODE_DEC 0xc00
#define MP_TX_MIRROR 0x1
#define MP_TX_CLAMP 0x2

extern "C" int gladLoadGLLoader(void* (*load)(const char*));

/* ---- GL entry points past 1.1 ---------------------------------------------------------- */
typedef void (APIENTRY* PFN_ActiveTexture)(GLenum);
typedef void (APIENTRY* PFN_FogCoordPointer)(GLenum, GLsizei, const void*);
typedef void (APIENTRY* PFN_GenFramebuffers)(GLsizei, GLuint*);
typedef void (APIENTRY* PFN_BindFramebuffer)(GLenum, GLuint);
typedef void (APIENTRY* PFN_FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef void (APIENTRY* PFN_GenRenderbuffers)(GLsizei, GLuint*);
typedef void (APIENTRY* PFN_BindRenderbuffer)(GLenum, GLuint);
typedef void (APIENTRY* PFN_RenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
typedef void (APIENTRY* PFN_FramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
typedef GLenum (APIENTRY* PFN_CheckFramebufferStatus)(GLenum);
typedef void (APIENTRY* PFN_BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);

static PFN_ActiveTexture p_glActiveTexture, p_glClientActiveTexture;
/* the active texture unit as GL has it: every switch goes through act(), so repeats are skipped
 * (each is a libGL call and a command for the driver) */
static int s_act = -1;
static inline void act(int u) {
    if (s_act != u) { p_glActiveTexture(GL_TEXTURE0 + u); s_act = u; }
}
static PFN_FogCoordPointer p_glFogCoordPointer;

/* Client array state, mirrored here: every GL call costs the main thread time, and most draws
 * set the same arrays as the one before (MP_CSCACHE=0 sends every call as before). */
static bool s_cs_cache = true;
struct ArrPtr { GLint size = -1; GLenum type = 0; GLsizei stride = -1; const void* p = nullptr; };
static ArrPtr s_ap_v, s_ap_c, s_ap_t[2], s_ap_f;
static int s_cl_unit = -1;
static int s_tc_on[2] = { -1, -1 };
static inline bool ap_same(ArrPtr& a, GLint size, GLenum type, GLsizei stride, const void* p) {
    if (s_cs_cache && a.size == size && a.type == type && a.stride == stride && a.p == p) return true;
    a.size = size; a.type = type; a.stride = stride; a.p = p;
    return false;
}
static inline void cs_vertex(GLint size, GLsizei stride, const void* p) {
    if (!ap_same(s_ap_v, size, GL_FLOAT, stride, p)) glVertexPointer(size, GL_FLOAT, stride, p);
}
static inline void cs_color(GLsizei stride, const void* p) {
    if (!ap_same(s_ap_c, 4, GL_UNSIGNED_BYTE, stride, p)) glColorPointer(4, GL_UNSIGNED_BYTE, stride, p);
}
static inline void cs_unit(int u) {
    if (!s_cs_cache || s_cl_unit != u) { p_glClientActiveTexture(GL_TEXTURE0 + u); s_cl_unit = u; }
}
/* p == nullptr: unit u takes no texture coordinate array */
static inline void cs_tex(int u, GLint size, GLsizei stride, const void* p) {
    if (p == nullptr) {
        if (!s_cs_cache || s_tc_on[u] != 0) { cs_unit(u); glDisableClientState(GL_TEXTURE_COORD_ARRAY); s_tc_on[u] = 0; }
        return;
    }
    if (!s_cs_cache || s_tc_on[u] != 1) { cs_unit(u); glEnableClientState(GL_TEXTURE_COORD_ARRAY); s_tc_on[u] = 1; }
    if (!ap_same(s_ap_t[u], size, GL_FLOAT, stride, p)) { cs_unit(u); glTexCoordPointer(size, GL_FLOAT, stride, p); }
}
static inline void cs_fog(GLsizei stride, const void* p) {
    if (!ap_same(s_ap_f, 1, GL_FLOAT, stride, p)) p_glFogCoordPointer(GL_FLOAT, stride, p);
}
static PFN_GenFramebuffers p_glGenFramebuffers;
static PFN_BindFramebuffer p_glBindFramebuffer;
static PFN_FramebufferTexture2D p_glFramebufferTexture2D;
static PFN_GenRenderbuffers p_glGenRenderbuffers;
static PFN_BindRenderbuffer p_glBindRenderbuffer;
static PFN_RenderbufferStorage p_glRenderbufferStorage;
static PFN_FramebufferRenderbuffer p_glFramebufferRenderbuffer;
static PFN_CheckFramebufferStatus p_glCheckFramebufferStatus;
static PFN_BlitFramebuffer p_glBlitFramebuffer;

/* ---- programs ----------------------------------------------------------------------------- */
struct ShaderProgram {
    uint64_t id0;
    uint32_t id1;
    struct CCFeatures f;
    int num_floats;
    int tex_off[2];
    int fog_off, skyq_off, input_off;
    mpcc::Program* cc;
};

static std::map<std::pair<uint64_t, uint32_t>, ShaderProgram> s_programs;
static ShaderProgram* s_prg;

/* ---- state -------------------------------------------------------------------------------- */
struct TexInfo { int min_filter, mag_filter, wrap_s, wrap_t; };
/* a texture's parameters as GL has them, by GL name (names are small integers): a vector rather
 * than the std::map it was (a tree walk every draw); {0,...} is "unknown" and forces a set */
static std::vector<TexInfo> s_texinfo_v;
static inline TexInfo& texinfo(GLuint id) {
    if (id >= s_texinfo_v.size()) s_texinfo_v.resize((size_t)id + 64, TexInfo{ 0, 0, 0, 0 });
    return s_texinfo_v[id];
}
static GLuint s_tile_tex[2];
static bool s_tile_linear[2];
static uint32_t s_tile_cms[2], s_tile_cmt[2];
static int s_active_tile;
static GLuint s_white;
static GLuint s_fogtex; /* a 256 x 1 ramp, alpha = s: fog as a texture stage (MP_FOGUNIT) */
static bool s_fogunit_on = true;
/* levels where the fog stage costs more than it saves (MP_FOGUNIT_SKIP=a,b,... stage numbers;
 * the default list is from measurements on the board) */
extern "C" int mpStageNow(void); /* the running stage (patches.json adds it beside Midas's hitch log) */
static uint64_t s_fogunit_skip[2];
static inline bool fogunit_live() {
    const unsigned s = (unsigned)mpStageNow();
    return s_fogunit_on && !(s < 128 && (s_fogunit_skip[s >> 6] >> (s & 63) & 1));
}
static unsigned long long s_fogunit_draws, s_fog_nil_draws, s_fog_coord_draws;
static float s_fog_k = 300.0f;
static int s_max_tex = 1024;
static enum FilteringMode s_filter = FILTER_LINEAR;
static bool s_blend_use_alpha;
static bool s_depth_test, s_depth_mask = true;
static GLenum s_depth_func = GL_LESS, s_gl_depth_func = GL_LESS; /* Midas's / GL's (deferred draws change GL's) */
static int s_sc[4] = { 0, 0, 640, 480 };
static void gl_depth_func(GLenum f) { glDepthFunc(f); s_gl_depth_func = f; }
static bool s_have_fbo, s_have_fogcoord;

struct Fb { GLuint fbo, tex, rb; uint32_t w, h; bool invert_y, has_depth; };
static std::vector<Fb> s_fbs;
static int s_cur_fb;

/* the texture env actually set, to skip redundant calls (each costs driver time and splits the
 * GPU's batches) */
static mpcc::DrawPlan s_env;
static bool s_env_valid; /* unused: per unit below */
static bool s_env_uvalid[2]; /* unit u's stages and constant in s_env are what GL has */
static int s_units_enabled = -1;
static GLuint s_unit_bound[2] = { 0xffffffffu, 0xffffffffu };
static int s_alpha_mode = -1;
static bool s_fog_on;
static float s_fog_rgb[3] = { -1, -1, -1 };
static bool s_colormask_off;

/* ---- textures: fast3d's ids are virtual; equal images share one GL texture ---------------
 * The game rebuilds some textures (font glyphs, HUD digits) in scratch memory every frame and
 * fast3d re-imports them each time. Uploads are among the costliest calls on this GPU (the
 * ARM's memory bandwidth), so an image already on the GPU is found by its content and reused.
 * Released images stay a while (s_idle) in case they come back next frame. */
struct RealTex { GLuint gl; uint64_t hash; uint32_t w, h; int refs; uint32_t idle_since; };
static std::vector<RealTex> s_real;              /* by real index */
static std::vector<int> s_virt;                 /* virtual id -> real index, -1 none */
static std::vector<uint32_t> s_virt_free;
static std::multimap<uint64_t, int> s_by_hash;
static std::vector<int> s_real_free;
static uint32_t s_frame_no;
static size_t s_idle_count;
static const size_t IDLE_MAX = 768;

static std::vector<uint8_t> s_primary;
static std::vector<float> s_tc4[2];

static struct {
    unsigned long long draws, tris, env_changes, uploads, approx, verts;
} s_frame, s_total;
static int s_stats_on = -1;

static void* gl_proc(const char* name) { return SDL_GL_GetProcAddress(name); }

/* ---- API ---------------------------------------------------------------------------------- */
static const char* pnd_get_name(void) { return "Pinedra"; }
static int pnd_get_max_texture_size(void) { return s_max_tex; }
static struct GfxClipParameters pnd_get_clip_parameters(void) {
    struct GfxClipParameters c;
    c.z_is_from_0_to_1 = false;
    c.invert_y = s_cur_fb > 0 && s_cur_fb < (int)s_fbs.size() ? s_fbs[s_cur_fb].invert_y : false;
    return c;
}

static void pnd_unload_shader(struct ShaderProgram* old_prg) { (void)old_prg; }
static void pnd_load_shader(struct ShaderProgram* new_prg) { s_prg = new_prg; }

static struct ShaderProgram* pnd_create_and_load_new_shader(uint64_t id0, uint32_t id1) {
    ShaderProgram& p = s_programs[std::make_pair(id0, id1)];
    memset(&p.f, 0, sizeof(p.f));
    gfx_cc_get_features(id0, id1, &p.f);
    p.id0 = id0;
    p.id1 = id1;
    int n = 4;
    for (int i = 0; i < 2; i++) {
        p.tex_off[i] = -1;
        if (p.f.used_textures[i]) {
            p.tex_off[i] = n;
            n += 2;
            for (int j = 0; j < 2; j++)
                if (p.f.clamp[i][j]) n += 1;
        }
    }
    p.fog_off = -1;
    if (p.f.opt_fog) { p.fog_off = n; n += 4; }
    if (p.f.opt_ge_pixfog) n += 2;
    p.skyq_off = -1;
    if (p.f.opt_ge_sky_pixdiv) { p.skyq_off = n; n += 1; }
    if (p.f.opt_grayscale) n += 4;
    p.input_off = n;
    n += p.f.num_inputs * (p.f.opt_alpha ? 4 : 3);
    p.num_floats = n;
    p.cc = mpcc::compile(p.f.c, p.f.opt_2cyc, p.f.opt_alpha, p.f.num_inputs);
    s_prg = &p;
    return &p;
}

static struct ShaderProgram* pnd_lookup_shader(uint64_t id0, uint32_t id1) {
    auto it = s_programs.find(std::make_pair(id0, id1));
    return it == s_programs.end() ? nullptr : &it->second;
}

static void pnd_shader_get_info(struct ShaderProgram* prg, uint8_t* num_inputs, bool used_textures[2]) {
    *num_inputs = (uint8_t)prg->f.num_inputs;
    used_textures[0] = prg->f.used_textures[0];
    used_textures[1] = prg->f.used_textures[1];
}

static void pnd_clear_shaders(void) { batch_flush();
    for (auto& kv : s_programs) mpcc::destroy(kv.second.cc);
    s_programs.clear();
    s_prg = nullptr;
}

static uint64_t img_hash(const uint8_t* p, size_t n) {
    /* two 32-bit lanes (the A9 has no fast 64-bit multiply) */
    uint32_t a = 0x9E3779B9u ^ (uint32_t)n, b = 0x85EBCA6Bu;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint32_t x, y;
        memcpy(&x, p + i, 4);
        memcpy(&y, p + i + 4, 4);
        a = (a ^ x) * 0x01000193u;
        a = (a << 13) | (a >> 19);
        b = (b ^ y) * 0x27D4EB2Fu;
        b = (b << 11) | (b >> 21);
    }
    for (; i < n; i++) a = (a ^ p[i]) * 0x01000193u;
    a ^= b * 0x165667B1u;
    return ((uint64_t)a << 32) | (b ^ (a >> 7));
}

static void real_release(int r) {
    if (r < 0) return;
    RealTex& t = s_real[r];
    if (--t.refs == 0) {
        t.idle_since = s_frame_no;
        s_idle_count++;
    }
}

static void real_acquire(int r) {
    RealTex& t = s_real[r];
    if (t.refs++ == 0 && t.gl != 0) s_idle_count--;
}

static void hash_erase(int r) {
    auto range = s_by_hash.equal_range(s_real[r].hash);
    for (auto it = range.first; it != range.second; ++it)
        if (it->second == r) { s_by_hash.erase(it); break; }
}

/* frees the oldest idle images down to 3/4 of IDLE_MAX (end of frame) */
static void real_trim(void) {
    if (s_idle_count <= IDLE_MAX) return;
    std::vector<std::pair<uint32_t, int>> idle;
    for (size_t r = 0; r < s_real.size(); r++)
        if (s_real[r].refs == 0 && s_real[r].gl != 0) idle.push_back(std::make_pair(s_real[r].idle_since, (int)r));
    std::sort(idle.begin(), idle.end());
    size_t drop = idle.size() > IDLE_MAX * 3 / 4 ? idle.size() - IDLE_MAX * 3 / 4 : 0;
    for (size_t k = 0; k < drop; k++) {
        int r = idle[k].second;
        hash_erase(r);
        GLuint g = s_real[r].gl;
        glDeleteTextures(1, &g);
        texinfo(g) = TexInfo{ 0, 0, 0, 0 };
        for (int u = 0; u < 2; u++)
            if (s_unit_bound[u] == g) s_unit_bound[u] = 0xffffffffu;
        s_real[r].gl = 0;
        s_real_free.push_back(r);
        s_idle_count--;
    }
}

static int real_new(void) {
    int r;
    if (!s_real_free.empty()) { r = s_real_free.back(); s_real_free.pop_back(); }
    else { r = (int)s_real.size(); s_real.push_back(RealTex{ 0, 0, 0, 0, 0, 0 }); }
    RealTex& t = s_real[r];
    glGenTextures(1, &t.gl);
    t.refs = 0;
    t.hash = 0;
    t.w = t.h = 0;
    s_idle_count++; /* refs 0 until acquired */
    return r;
}

/* the wrap modes each texture was last given: GL keeps them in the texture object, and fast3d
 * relies on that - a cached texture bound again whose recorded modes already match is not told
 * them again, so a per-slot copy would carry the previous texture's modes (a floor that repeats
 * drawn clamped). Index: virtual id; bit 31 = known. */
static std::vector<uint32_t> s_virt_wrap;
static inline void virt_wrap_set(uint32_t v, uint32_t cms, uint32_t cmt) {
    if (v == 0) return;
    if (v >= s_virt_wrap.size()) s_virt_wrap.resize((size_t)v + 64, 0);
    s_virt_wrap[v] = 0x80000000u | (cms & 0xFFu) | ((cmt & 0xFFu) << 8);
}

static uint32_t pnd_new_texture(void) {
    uint32_t v;
    if (!s_virt_free.empty()) { v = s_virt_free.back(); s_virt_free.pop_back(); }
    else {
        if (s_virt.empty()) s_virt.push_back(-1); /* id 0 stays "none" */
        v = (uint32_t)s_virt.size();
        s_virt.push_back(-1);
    }
    s_virt[v] = -1;
    if (v < s_virt_wrap.size()) s_virt_wrap[v] = 0;
    return v;
}

static void pnd_delete_texture(uint32_t v) { batch_flush();
    if (v == 0 || v >= s_virt.size()) return;
    real_release(s_virt[v]);
    s_virt[v] = -1;
    s_virt_free.push_back(v);
}

static bool s_tile_is_gl[2]; /* a framebuffer's texture (a GL id, not a virtual one) */

static void pnd_select_texture(int tile, uint32_t id, bool linear) {
    s_tile_tex[tile & 1] = id;
    if (id < s_virt_wrap.size() && (s_virt_wrap[id] & 0x80000000u)) { /* its own modes, as GL would */
        s_tile_cms[tile & 1] = s_virt_wrap[id] & 0xFFu;
        s_tile_cmt[tile & 1] = (s_virt_wrap[id] >> 8) & 0xFFu;
    }
    s_tile_is_gl[tile & 1] = false;
    s_tile_linear[tile & 1] = linear;
    s_active_tile = tile & 1;
}

static GLuint tile_gl(int tile) {
    if (s_tile_is_gl[tile]) return s_tile_tex[tile];
    uint32_t v = s_tile_tex[tile];
    if (v == 0 || v >= s_virt.size() || s_virt[v] < 0) return s_white;
    return s_real[s_virt[v]].gl;
}

static int wrap_mode(uint32_t cm) {
    if (cm & MP_TX_CLAMP) return GL_CLAMP_TO_EDGE;
    if (cm & MP_TX_MIRROR) return GL_MIRRORED_REPEAT;
    return GL_REPEAT;
}

/* make texture id's parameters match the tile's (texture objects own them in GL 1.x) */
/* id is bound on unit; the unit is made active only when a parameter has to change */
static void apply_tex_params(GLuint id, int tile, int unit) {
    TexInfo want;
    int f = (s_tile_linear[tile] && s_filter != FILTER_NONE) ? GL_LINEAR : GL_NEAREST;
    want.min_filter = want.mag_filter = f;
    want.wrap_s = wrap_mode(s_tile_cms[tile]);
    want.wrap_t = wrap_mode(s_tile_cmt[tile]);
    TexInfo& have = texinfo(id);
    if (have.min_filter == want.min_filter && have.mag_filter == want.mag_filter && have.wrap_s == want.wrap_s &&
        have.wrap_t == want.wrap_t) return;
    act(unit);
    if (have.min_filter != want.min_filter) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, want.min_filter);
    if (have.mag_filter != want.mag_filter) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, want.mag_filter);
    if (have.wrap_s != want.wrap_s) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, want.wrap_s);
    if (have.wrap_t != want.wrap_t) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, want.wrap_t);
    have = want;
}

static void bind_unit(int unit, GLuint id) {
    if (s_unit_bound[unit] == id) return;
    act(unit);
    glBindTexture(GL_TEXTURE_2D, id);
    s_unit_bound[unit] = id;
}

static int s_stats_on_early; /* MP_GFX_STATS: the per-draw timers (a clock read is a system call here) */
static unsigned long long now_us(void) {
    if (!s_stats_on_early) return 0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000000ull + (unsigned long long)(ts.tv_nsec / 1000);
}
static unsigned long long s_t_upload, s_t_plan, s_t_gl, s_dedup;
static unsigned long long s_uni_draws; /* draws planned per distinct input set (MP_CCUNI) */
static std::vector<uint8_t> s_uni_of;
static std::vector<float> s_uni_buf;
enum { PCACHE_N = 512, PCACHE_KEY = 256 };
struct PlanEnt { uint64_t h; const void* prg; uint8_t nu; uint16_t kn; float key[PCACHE_KEY]; mpcc::DrawPlan plan; uint8_t col[32]; };
static PlanEnt s_pcache[PCACHE_N];
static unsigned long long s_pcache_hits;

static void pnd_upload_texture(const uint8_t* rgba32, uint32_t w, uint32_t h) { batch_flush();
    const unsigned long long t0 = now_us();
    const int tile = s_active_tile;
    const uint32_t v = s_tile_tex[tile];
    if (s_tile_is_gl[tile] || v == 0 || v >= s_virt.size()) return;
    const uint64_t hsh = img_hash(rgba32, (size_t)w * h * 4);
    const int old = s_virt[v];
    auto range = s_by_hash.equal_range(hsh);
    for (auto it = range.first; it != range.second; ++it) {
        RealTex& t = s_real[it->second];
        if (t.w == w && t.h == h && t.gl != 0) {
            if (it->second != old) {
                real_acquire(it->second);
                real_release(old);
                s_virt[v] = it->second;
            }
            s_dedup++;
            s_t_upload += now_us() - t0;
            return;
        }
    }
    int r;
    if (old >= 0 && s_real[old].refs == 1) {
        r = old; /* only this id uses it: upload over it */
        hash_erase(r);
    } else {
        real_release(old);
        r = real_new();
        real_acquire(r);
        s_virt[v] = r;
    }
    RealTex& t = s_real[r];
    t.hash = hsh;
    t.w = w;
    t.h = h;
    s_by_hash.insert(std::make_pair(hsh, r));
    bind_unit(0, t.gl);
    /* the driver's one-pass upload wants the (non-mipmap) filter set first */
    apply_tex_params(t.gl, tile, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba32);
    s_frame.uploads++;
    s_t_upload += now_us() - t0;
}

/* mip: Midas would minify this draw through a mip chain; the Pinedra backend uploads level 0 only
 * (the N64's own textures are small), so it samples that. */
static void pnd_set_sampler_parameters(int tile, bool linear, uint32_t cms, uint32_t cmt, bool mip) {
    (void) mip;
    s_tile_linear[tile & 1] = linear;
    s_tile_cms[tile & 1] = cms;
    s_tile_cmt[tile & 1] = cmt;
    if (!s_tile_is_gl[tile & 1]) virt_wrap_set(s_tile_tex[tile & 1], cms, cmt);
}

static void pnd_set_depth_mode(bool depth_test, bool depth_update, bool depth_compare, bool depth_source_prim,
                               uint16_t zmode) {
    if (depth_test) {
        if (!s_depth_test) { glEnable(GL_DEPTH_TEST); s_depth_test = true; }
        glDepthMask(depth_update ? GL_TRUE : GL_FALSE);
        s_depth_mask = depth_update;
        if (depth_compare) {
            switch (zmode) {
                case MP_ZMODE_INTER: s_depth_func = GL_LEQUAL; gl_depth_func(GL_LEQUAL); glDisable(GL_POLYGON_OFFSET_FILL); s_poly_off = false; break;
                case GFX_ZMODE_XRAY: /* spectator X-ray: only where something nearer hides it */
                    s_depth_func = GL_GREATER; gl_depth_func(GL_GREATER);
                    glDisable(GL_POLYGON_OFFSET_FILL);
                    s_poly_off = false;
                    break;
                case MP_ZMODE_DEC:
                    s_depth_func = GL_LEQUAL; gl_depth_func(GL_LEQUAL);
                    glEnable(GL_POLYGON_OFFSET_FILL);
                    glPolygonOffset(-1.0f, -2.0f);
                    s_poly_off = true;
                    break;
                default:
                    s_depth_func = depth_source_prim ? GL_LEQUAL : GL_LESS; gl_depth_func(s_depth_func);
                    glDisable(GL_POLYGON_OFFSET_FILL);
                    s_poly_off = false;
                    break;
            }
        } else {
            s_depth_func = GL_ALWAYS; gl_depth_func(GL_ALWAYS);
            glDisable(GL_POLYGON_OFFSET_FILL);
            s_poly_off = false;
        }
    } else if (s_depth_test) {
        glDisable(GL_DEPTH_TEST);
        s_depth_test = false;
    }
}

static void pnd_set_depth_range(float znear, float zfar) {
    if (zfar > 0.9999995f) zfar = 0.9999995f;
    glDepthRange(znear, zfar);
    s_dr[0] = znear; s_dr[1] = zfar;
}

static void pnd_set_viewport(int x, int y, int w, int h) {
    glViewport(x, y, w, h);
    s_vp[0] = x; s_vp[1] = y; s_vp[2] = w; s_vp[3] = h;
}
static void pnd_set_scissor(int x, int y, int w, int h) {
    glScissor(x, y, w, h);
    s_sc[0] = x; s_sc[1] = y; s_sc[2] = w; s_sc[3] = h;
}

static void pnd_set_use_alpha(bool use_alpha, bool modulate) {
    if (use_alpha) glEnable(GL_BLEND);
    else glDisable(GL_BLEND);
    s_blend_use_alpha = use_alpha;
    if (modulate) glBlendFunc(GL_DST_COLOR, GL_ZERO);
    else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

static GLenum gl_src(uint8_t s) {
    switch (s) {
        case mpcc::SRC_TEXTURE: return GL_TEXTURE;
        case mpcc::SRC_CONSTANT: return GL_CONSTANT;
        case mpcc::SRC_PRIMARY: return GL_PRIMARY_COLOR;
        default: return GL_PREVIOUS;
    }
}
static GLenum gl_op(uint8_t o, bool alpha) {
    if (alpha) return (o == mpcc::OP_ONE_MINUS_COLOR || o == mpcc::OP_ONE_MINUS_ALPHA) ? GL_ONE_MINUS_SRC_ALPHA : GL_SRC_ALPHA;
    switch (o) {
        case mpcc::OP_COLOR: return GL_SRC_COLOR;
        case mpcc::OP_ONE_MINUS_COLOR: return GL_ONE_MINUS_SRC_COLOR;
        case mpcc::OP_ALPHA: return GL_SRC_ALPHA;
        default: return GL_ONE_MINUS_SRC_ALPHA;
    }
}
static GLenum gl_fn(uint8_t f) {
    switch (f) {
        case mpcc::FN_REPLACE: return GL_REPLACE;
        case mpcc::FN_MODULATE: return GL_MODULATE;
        case mpcc::FN_ADD: return GL_ADD;
        case mpcc::FN_SUBTRACT: return GL_SUBTRACT;
        default: return GL_INTERPOLATE;
    }
}
static int nargs(uint8_t f) { return f == mpcc::FN_REPLACE ? 1 : (f == mpcc::FN_INTERPOLATE ? 3 : 2); }

static void set_stage(int unit, const mpcc::Stage& s, bool alpha) {
    const GLenum base_fn = alpha ? GL_COMBINE_ALPHA : GL_COMBINE_RGB;
    const GLenum src0 = alpha ? GL_SOURCE0_ALPHA : GL_SOURCE0_RGB;
    const GLenum op0 = alpha ? GL_OPERAND0_ALPHA : GL_OPERAND0_RGB;
    glTexEnvi(GL_TEXTURE_ENV, base_fn, gl_fn(s.func));
    for (int i = 0; i < nargs(s.func); i++) {
        glTexEnvi(GL_TEXTURE_ENV, src0 + i, gl_src(s.src[i]));
        glTexEnvi(GL_TEXTURE_ENV, op0 + i, gl_op(s.op[i], alpha));
    }
    (void)unit;
}

static void apply_env(const mpcc::DrawPlan& p) {
    if (p.nunits != s_units_enabled) {
        for (int u = 0; u < 2; u++) {
            act(u);
            if (u < p.nunits) {
                glEnable(GL_TEXTURE_2D);
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE);
            } else {
                glDisable(GL_TEXTURE_2D);
            }
        }
        s_units_enabled = p.nunits;
        /* a unit keeps its environment while disabled: the cached stages stay valid */
    }
    for (int u = 0; u < p.nunits; u++) {
        const bool rgb_same = s_env_uvalid[u] && s_env.rgb[u] == p.rgb[u];
        const bool a_same = s_env_uvalid[u] && s_env.alpha[u] == p.alpha[u];
        const bool k_same = s_env_uvalid[u] && memcmp(s_env.konst[u], p.konst[u], sizeof(p.konst[u])) == 0;
        if (rgb_same && a_same && k_same) continue;
        act(u);
        if (!rgb_same) set_stage(u, p.rgb[u], false);
        if (!a_same) set_stage(u, p.alpha[u], true);
        if (!k_same) glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, p.konst[u]);
        s_frame.env_changes++;
    }
    for (int u = 0; u < p.nunits; u++) {
        s_env.rgb[u] = p.rgb[u];
        s_env.alpha[u] = p.alpha[u];
        memcpy(s_env.konst[u], p.konst[u], sizeof(p.konst[u]));
        s_env_uvalid[u] = true;
    }
}

/* the blender takes coverage (cvg_sel): an opaque interior */
static void cvg_sel_fix(const ShaderProgram* prg, mpcc::DrawPlan& plan, uint8_t* primary, size_t nv) {
    const struct CCFeatures& f = prg->f;
    if (f.opt_alpha && f.opt_alpha_cvg_sel) {
        for (int u = 0; u < 2; u++) {
            plan.alpha[u].func = mpcc::FN_REPLACE;
            plan.alpha[u].src[0] = mpcc::SRC_PRIMARY;
            plan.alpha[u].op[0] = mpcc::OP_COLOR;
        }
        for (size_t v = 0; v < nv; v++) primary[v * 4 + 3] = 255;
    }
}

/* alpha test, colour mask, textures on their units, the texture environment */
static void apply_draw_state(const ShaderProgram* prg, const mpcc::DrawPlan& plan) {
    const struct CCFeatures& f = prg->f;
    int alpha_mode = 0;
    if (f.opt_alpha && f.opt_texture_edge) alpha_mode = 1;
    else if (f.opt_alpha && f.opt_alpha_threshold) alpha_mode = 2;
    if (alpha_mode != s_alpha_mode) {
        if (alpha_mode == 0) glDisable(GL_ALPHA_TEST);
        else {
            glEnable(GL_ALPHA_TEST);
            if (alpha_mode == 1) glAlphaFunc(GL_GREATER, 0.19f);
            else glAlphaFunc(GL_GEQUAL, 8.0f / 256.0f);
        }
        s_alpha_mode = alpha_mode;
    }
    const bool invisible = f.opt_alpha && f.opt_invisible;
    if (invisible != s_colormask_off) {
        glColorMask(!invisible, !invisible, !invisible, !invisible);
        s_colormask_off = invisible;
    }

    /* textures to units */
    for (int u = 0; u < plan.nunits; u++) {
        const int t = plan.unit_tex[u];
        const GLuint id = t == -2 ? s_fogtex : (t < 0 ? s_white : tile_gl(t));
        bind_unit(u, id);
        if (t >= 0) apply_tex_params(id, t, u);
    }
    apply_env(plan);
}

static std::vector<float> s_vu;      /* unique vertices of the draw */
struct DrawVtx { float x, y, z, w; uint8_t rgba[4]; float fog; float t[2][2]; }; /* 40 bytes */
static std::vector<DrawVtx> s_dv;     /* what the driver reads: only what the draw uses */
/* the packed form of a retained draw without fog and with at most one texture unit: the driver
 * copies the vertices' whole span into its command stream (entry.c record_draw), so the 12 bytes
 * of fog and second coordinate such a draw never reads are 30 % of that copy */
struct DrawVtxS { float x, y, z, w; uint8_t rgba[4]; float t[2]; }; /* 28 bytes */
static std::vector<DrawVtxS> s_pvs;
static bool s_compact_on = true; /* MP_COMPACT=0: every packed draw in the 40-byte form */
static std::vector<uint16_t> s_idx;  /* its triangles */
static std::vector<int32_t> s_slot;  /* hash slots: vertex index + 1, 0 empty */

/* fast3d's vertex reuse (mpbuild's patch to gfx_sp_tri1): per vertex of the batch being drawn,
 * the index of the earlier vertex it is a copy of, or its own; nullptr when not known */
extern "C" const uint32_t* mp_vid_live;
static std::vector<uint16_t> s_vmap;
static unsigned long long s_vid_draws, s_hash_draws;

static size_t dedup_vertices(const float* buf, size_t stride, size_t nidx, const uint32_t* vid = nullptr) {
    if (s_vu.size() < nidx * stride) s_vu.resize(nidx * stride);
    if (s_idx.size() < nidx) s_idx.resize(nidx);
    if (vid != nullptr) {
        /* known copies: no hashing, no compares */
        if (s_vmap.size() < nidx) s_vmap.resize(nidx);
        const size_t bytes = stride * sizeof(float);
        size_t nu = 0;
        bool ok = true;
        for (size_t i = 0; i < nidx; i++) {
            const uint32_t c = vid[i];
            if (c == i) {
                memcpy(&s_vu[nu * stride], buf + i * stride, bytes);
                s_vmap[i] = (uint16_t)nu;
                s_idx[i] = (uint16_t)nu++;
            } else if (c < i) {
                s_idx[i] = s_vmap[c];
                s_vmap[i] = s_vmap[c];
            } else {
                ok = false;
                break;
            }
        }
        if (ok) { s_vid_draws++; return nu; }
    }
    s_hash_draws++;
    size_t cap = 64;
    while (cap < nidx * 2) cap <<= 1;
    if (s_slot.size() < cap) s_slot.resize(cap);
    std::fill(s_slot.begin(), s_slot.begin() + (ptrdiff_t)cap, 0);
    const size_t bytes = stride * sizeof(float);
    size_t nu = 0;
    for (size_t i = 0; i < nidx; i++) {
        const float* v = buf + i * stride;
        const uint32_t* w = (const uint32_t*)v;
        uint32_t h = 0x811C9DC5u;
        /* position and the first texture coordinate tell vertices apart nearly always; the
         * memcmp below settles the rest */
        const size_t hk = stride < 6 ? stride : 6;
        for (size_t k = 0; k < hk; k++) h = (h ^ w[k]) * 0x01000193u;
        h ^= h >> 15;
        size_t s = h & (cap - 1);
        for (;;) {
            const int32_t e = s_slot[s];
            if (e == 0) {
                memcpy(&s_vu[nu * stride], v, bytes);
                s_slot[s] = (int32_t)(nu + 1);
                s_idx[i] = (uint16_t)nu++;
                break;
            }
            if (memcmp(&s_vu[(size_t)(e - 1) * stride], v, bytes) == 0) {
                s_idx[i] = (uint16_t)(e - 1);
                break;
            }
            s = (s + 1) & (cap - 1);
        }
    }
    return nu;
}


/* ---- retained room geometry (Midas's room_cache = 2) ------------------------------------------
 * A room's display list is captured once; its draws then live here in object space and each
 * frame costs a matrix and one draw call per draw, no per-triangle work on the CPU. The GLSL
 * backend does this with a vertex program; the fixed-function equivalent:
 *   - the room's matrix (with the interpreter's x and z fixups folded in) as the modelview,
 *   - the combiner planned once at build time (a room's combiner inputs are static),
 *   - fog per vertex on the CPU from the same z/w the interpreter uses (two dot products).
 * What that can't express is refused at build, and Midas keeps such lists on the interpreter:
 * lit draws, vertices on other matrix slots (model parts), inputs patched per frame (prim/env).
 */
struct RetVtx { float x, y, z; uint8_t rgba[4]; float t[2][2]; }; /* 32 bytes */
struct RetDesc {
    bool used = false;
    int buffer = -1;
    ShaderProgram* prg = nullptr;
    uint32_t first = 0, count = 0;       /* the vertices of the buffer this draw covers */
    std::vector<float> pos;              /* unique vertices: object x y z */
    std::vector<uint8_t> col;            /* their primary colour */
    std::vector<float> tc[2];            /* their texture coordinates per tile */
    std::vector<RetVtx> iv;              /* the same, interleaved for the driver */
    uint32_t iv_ver = 0;                 /* bumped when ret_patch rewrites iv's colours */
    std::vector<DrawVtx> tpl;            /* MP_PERSIST: the packed vertices (40-byte form) */
    std::vector<DrawVtxS> tpls;          /* ... and the 28-byte form */
    int tpl_key = -1;                    /* the form and tiles they were filled for */
    uint32_t tpl_ver = 0xffffffffu;      /* the iv_ver they were filled from */
    std::vector<float> fogv;             /* their captured fog alpha */
    std::vector<uint16_t> idx;           /* the triangles */
    std::vector<uint16_t> remap;         /* buffer vertex - first -> unique vertex */
    mpcc::DrawPlan plan;
    bool fog = false;
    bool has_tc[2] = { false, false };
    /* draws with per-frame inputs */
    bool dyn = false, same_tex = false, have_pe = false;
    std::vector<float> stream;           /* unique vertices' fast3d floats */
    uint32_t stride = 0;
    uint8_t kinds[8] = { 0 };
    float pe[12];                        /* the prim / env / lod the plan was made with */
    /* model parts (guns, characters, props) */
    std::vector<uint8_t> slot;           /* per unique vertex: its matrix slot (0 = the draw's mvp) */
    std::vector<float> nrm;              /* per unique vertex: model-space normal (lit draws) */
    bool multi = false;                  /* a vertex on a slot other than 0: transformed here */
    bool lit = false;
    int shade_slot = -1;                 /* the combiner input the lighting replaces */
    bool have_lights = false;
    float lights[20];                    /* the lights the plan was made with */
    float bmin[3], bmax[3];              /* object-space bounding box (single-matrix draws) */
    uint32_t xr_frame = 0xffffffffu;     /* the frame its last sorted (indexed) draw was in */
};
struct RetBuf { bool used = false; uint32_t count = 0; };
/* the game's F3DEX (v1) geometry mode bits, as Midas compiles its gbi.h */
#define G_CULL_FRONT 0x00001000u
#define G_CULL_BACK 0x00002000u
#define G_CULL_BOTH 0x00003000u
static std::vector<RetDesc> s_rdesc;
static std::vector<RetBuf> s_rbuf;
static std::vector<float> s_rfog;
static std::vector<float> s_rclip;   /* per unique vertex: ndc x, ndc y, clip z, clip w */
static std::vector<uint8_t> s_rcode; /* its outcode */
static std::vector<uint16_t> s_ridx;
static float s_rmats[16][16];        /* retained_matrices: slots 1..15 (row-vector), slot 0 unused */
static std::vector<float> s_rcv;     /* clip x y z w per unique vertex, for draws transformed here */
struct FDraw { int desc; const void* prg; unsigned tex; uint32_t nu; bool multi; bool opaque; bool fog; };
static std::vector<FDraw> s_fd;     /* MP_GFX_STATS: this frame's retained draws, for the census */
/* MP_PERSIST=1: packed vertices kept in the descriptor. Off: on stage 41 (b72, 2026-12-27) the main
 * thread's gfx_run was the same with and without it, the span copy the driver makes eating the
 * gather it saves. */
static bool s_persist_on = false;
static const char* s_pv_fogbase;
static unsigned long long s_pack_persist, s_persist_fills;
static bool s_multi_neon = true;    /* MP_MULTINEON=0: model parts' vertices all through the scalar loop */
static std::vector<uint32_t> s_mtail;
static unsigned long long s_multi_neon_verts, s_multi_rcv_late;
static std::vector<float> s_rz;      /* un-remapped clip z per unique vertex (fog) */
static bool s_mv_custom;    /* a room matrix is in the modelview (the interpreter wants identity) */
static int s_cull_state;    /* 0 off, else G_CULL bits */
static unsigned long long s_ret_draws, s_ret_tris, s_ret_refused, s_ret_culled, s_ret_boxin;
static unsigned long long s_box_bits[6], s_box_multi;
static unsigned long long s_refuse_why[12]; /* args, lit, sky, input kinds 0..7 (+3), matrix slot */

static void set_cull(int want) {
    if (want == s_cull_state) return;
    if (want == 0) glDisable(GL_CULL_FACE);
    else {
        glEnable(GL_CULL_FACE);
        glFrontFace(GL_CCW); /* as the GLSL backend found by comparison: front = counter-clockwise */
        if (want == (int)G_CULL_BOTH) glCullFace(GL_FRONT_AND_BACK);
        else if (want & (int)G_CULL_FRONT) glCullFace(GL_FRONT);
        else glCullFace(GL_BACK);
    }
    s_cull_state = want;
}

/* the interpreter's draws: identity modelview, no culling (fast3d culls on the CPU) */
static void interp_state(void) {
    if (s_mv_custom) {
        glLoadIdentity();
        s_mv_custom = false;
    }
    set_cull(0);
}

static int pnd_retained_create(uint32_t vertex_count) {
    if (vertex_count == 0) return -1;
    for (size_t i = 0; i < s_rbuf.size(); i++)
        if (!s_rbuf[i].used) { s_rbuf[i].used = true; s_rbuf[i].count = vertex_count; return (int)i; }
    s_rbuf.push_back(RetBuf{ true, vertex_count });
    return (int)s_rbuf.size() - 1;
}

static void rj_drain(); /* below: no prepared room draw may be in flight while descriptors change */
static void pnd_retained_destroy(int buffer) {
    rj_drain();
    if (buffer < 0 || (size_t)buffer >= s_rbuf.size()) return;
    for (RetDesc& d : s_rdesc)
        if (d.used && d.buffer == buffer) d = RetDesc();
    s_rbuf[buffer] = RetBuf();
}

static int pnd_retained_build(int buffer, uint32_t first_vertex, struct ShaderProgram* prg, const float* buf_vbo,
                              size_t stride, size_t num_tris, const float* model_pos, const float* model_nrm,
                              const uint32_t tex_id[2], const bool tex_used[2], const uint8_t input_kind[8],
                              int shade_slot) {
    (void)tex_used;
    const size_t nverts = num_tris * 3;
    if (buffer < 0 || (size_t)buffer >= s_rbuf.size() || !s_rbuf[buffer].used || prg == nullptr ||
        stride != (size_t)prg->num_floats || first_vertex + nverts > s_rbuf[buffer].count || nverts == 0 ||
        nverts > 65535) {
        s_ret_refused++; s_refuse_why[0]++;
        return -1;
    }
    if (prg->skyq_off >= 0) { s_ret_refused++; s_refuse_why[2]++; return -1; }
    bool dyn = false; /* inputs Midas patches per draw from the frame's prim / env colours */
    for (int j = 0; j < prg->f.num_inputs && j < 8; j++)
        if (input_kind[j] >= 1 && input_kind[j] <= 6) dyn = true;
    for (size_t k = 0; k < nverts; k++)
        if (!(model_pos[k * 4 + 3] >= 0.0f && model_pos[k * 4 + 3] < 15.5f)) {
            s_ret_refused++; s_refuse_why[11]++; return -1;
        }
    const bool lit = model_nrm != nullptr && shade_slot >= 0 && shade_slot < prg->f.num_inputs;

    /* the stream with object positions (and the matrix slot) in place of the capture's clip
     * ones, and the normal after it for lit draws; the combiner inputs keep their offsets */
    const size_t st2 = stride + (lit ? 3 : 0);
    std::vector<float> tmp(nverts * st2);
    for (size_t k = 0; k < nverts; k++) {
        float* v = &tmp[k * st2];
        memcpy(v, buf_vbo + k * stride, stride * sizeof(float));
        v[0] = model_pos[k * 4 + 0];
        v[1] = model_pos[k * 4 + 1];
        v[2] = model_pos[k * 4 + 2];
        v[3] = (float)(int)(model_pos[k * 4 + 3] + 0.5f);
        if (lit)
            for (int c = 0; c < 3; c++) v[stride + c] = model_nrm[k * 3 + c];
    }
    const size_t nu = dedup_vertices(tmp.data(), st2, nverts);
    int id = -1;
    rj_drain();
    for (size_t i = 0; i < s_rdesc.size(); i++)
        if (!s_rdesc[i].used) { id = (int)i; break; }
    if (id < 0) { s_rdesc.emplace_back(); id = (int)s_rdesc.size() - 1; }
    RetDesc& d = s_rdesc[id];
    d = RetDesc();
    d.used = true;
    d.buffer = buffer;
    d.prg = prg;
    d.first = first_vertex;
    d.count = (uint32_t)nverts;
    d.idx.assign(s_idx.begin(), s_idx.begin() + (ptrdiff_t)nverts);
    d.remap = d.idx;
    d.pos.resize(nu * 3);
    d.slot.resize(nu);
    for (size_t u = 0; u < nu; u++) {
        for (int c = 0; c < 3; c++) d.pos[u * 3 + c] = s_vu[u * st2 + c];
        d.slot[u] = (uint8_t)s_vu[u * st2 + 3];
        if (d.slot[u]) d.multi = true;
    }
    if (!d.multi) std::vector<uint8_t>().swap(d.slot);
    for (int c = 0; c < 3; c++) { d.bmin[c] = 1e30f; d.bmax[c] = -1e30f; }
    for (size_t u = 0; u < nu; u++)
        for (int c = 0; c < 3; c++) {
            const float v = d.pos[u * 3 + c];
            if (v < d.bmin[c]) d.bmin[c] = v;
            if (v > d.bmax[c]) d.bmax[c] = v;
        }
    if (lit) {
        d.lit = true;
        d.shade_slot = shade_slot;
        d.nrm.resize(nu * 3);
        for (size_t u = 0; u < nu; u++)
            for (int c = 0; c < 3; c++) d.nrm[u * 3 + c] = s_vu[u * st2 + stride + c];
    }
    for (int t = 0; t < 2; t++) {
        if (prg->tex_off[t] < 0) continue;
        d.tc[t].resize(nu * 2);
        for (size_t u = 0; u < nu; u++) {
            d.tc[t][u * 2 + 0] = s_vu[u * st2 + prg->tex_off[t]];
            d.tc[t][u * 2 + 1] = s_vu[u * st2 + prg->tex_off[t] + 1];
        }
    }
    d.fog = prg->f.opt_fog && prg->fog_off >= 0 && s_have_fogcoord;
    if (d.fog) {
        d.fogv.resize(nu);
        for (size_t u = 0; u < nu; u++) d.fogv[u] = s_vu[u * st2 + prg->fog_off + 3];
    }
    bool same_tex = prg->tex_off[0] >= 0 && prg->tex_off[1] >= 0 && tex_id[0] == tex_id[1];
    for (size_t u = 0; u < nu && same_tex; u++)
        if (fabsf(d.tc[0][u * 2] - d.tc[1][u * 2]) > 1e-5f || fabsf(d.tc[0][u * 2 + 1] - d.tc[1][u * 2 + 1]) > 1e-5f)
            same_tex = false;
    d.col.resize(nu * 4);
    mpcc::plan(prg->cc, s_vu.data(), st2, (size_t)prg->input_off, nu, &d.plan, d.col.data(), same_tex);
    cvg_sel_fix(prg, d.plan, d.col.data(), nu);
    if (dyn || lit) {
        /* re-planned when the frame's prim / env or lights differ from the last ones (ret_patch) */
        d.dyn = dyn;
        d.stream.assign(s_vu.begin(), s_vu.begin() + (ptrdiff_t)(nu * st2));
        d.stride = (uint32_t)st2;
        memcpy(d.kinds, input_kind, 8);
        d.same_tex = same_tex;
        d.have_pe = false;
    }
    d.iv.resize(nu);
    for (size_t u = 0; u < nu; u++) {
        RetVtx& v = d.iv[u];
        v.x = d.pos[u * 3]; v.y = d.pos[u * 3 + 1]; v.z = d.pos[u * 3 + 2];
        memcpy(v.rgba, &d.col[u * 4], 4);
        for (int t = 0; t < 2; t++) {
            v.t[t][0] = d.tc[t].empty() ? 0.0f : d.tc[t][u * 2];
            v.t[t][1] = d.tc[t].empty() ? 0.0f : d.tc[t][u * 2 + 1];
        }
    }
    std::vector<float>().swap(d.tc[0]);
    std::vector<float>().swap(d.tc[1]);
    std::vector<uint8_t>().swap(d.col);
    d.has_tc[0] = prg->tex_off[0] >= 0;
    d.has_tc[1] = prg->tex_off[1] >= 0;
    return id;
}

static void pnd_retained_matrices(int first_slot, int count, const float* mats) {
    if (mats == nullptr) return;
    if (first_slot < 1) { mats += (1 - first_slot) * 16; count -= 1 - first_slot; first_slot = 1; }
    if (first_slot + count > 16) count = 16 - first_slot;
    for (int i = 0; i < count; i++) memcpy(s_rmats[first_slot + i], mats + i * 16, 16 * sizeof(float));
}

/* a draw whose combiner reads the frame's prim / env: patch them into its inputs and plan again,
 * when they changed since the last time */
static void ret_patch(RetDesc& d, const float* pe, const float* lights) {
    /* rooms pass no prim / env: the captured values hold (the GLSL backend's kinds 0) */
    const bool do_pe = d.dyn && pe != nullptr && !(d.have_pe && memcmp(d.pe, pe, sizeof(d.pe)) == 0);
    const bool do_lit = d.lit && lights != nullptr && !(d.have_lights && memcmp(d.lights, lights, sizeof(d.lights)) == 0);
    if (!do_pe && !do_lit) return;
    const ShaderProgram* prg = d.prg;
    const size_t nu = d.iv.size(), st = d.stride;
    const int isz = prg->f.opt_alpha ? 4 : 3;
    if (do_lit) {
        /* N64 lighting from the model-space normal (the light directions come in model space):
         * the shade input's rgb, its alpha as captured */
        memcpy(d.lights, lights, sizeof(d.lights));
        d.have_lights = true;
        const float* L = lights;
        const float* n = d.nrm.data();
        for (size_t u = 0; u < nu; u++, n += 3) {
            float* v = &d.stream[u * st + (size_t)prg->input_off + (size_t)d.shade_slot * isz];
            const float d1 = n[0] * L[4] + n[1] * L[5] + n[2] * L[6];
            const float d2 = n[0] * L[12] + n[1] * L[13] + n[2] * L[14];
            const float k1 = d1 > 0.0f ? d1 : 0.0f, k2 = d2 > 0.0f ? d2 : 0.0f;
            for (int c = 0; c < 3; c++) {
                const float x = L[c] + k1 * L[8 + c] + k2 * L[16 + c];
                v[c] = x < 1.0f ? x : 1.0f;
            }
        }
    }
    if (!do_pe) goto plan;
    memcpy(d.pe, pe, sizeof(d.pe));
    d.have_pe = true;
    for (size_t u = 0; u < nu; u++) {
        float* in = &d.stream[u * st + (size_t)prg->input_off];
        for (int j = 0; j < prg->f.num_inputs && j < 8; j++) {
            float* v = in + j * isz;
            const float* prim = pe;
            const float* env = pe + 4;
            switch (d.kinds[j]) {
                case 1: for (int c = 0; c < isz; c++) v[c] = prim[c]; break;
                case 2: for (int c = 0; c < isz; c++) v[c] = env[c]; break;
                case 3: v[0] = v[1] = v[2] = prim[3]; break;
                case 4: v[0] = v[1] = v[2] = env[3]; break;
                case 5: v[0] = v[1] = v[2] = pe[8]; break;
                case 6: if (isz == 4) v[3] = pe[8]; break;
                default: break;
            }
        }
    }
plan:
    if (s_primary.size() < nu * 4) s_primary.resize(nu * 4);
    mpcc::plan(prg->cc, d.stream.data(), st, (size_t)prg->input_off, nu, &d.plan, s_primary.data(), d.same_tex);
    cvg_sel_fix(prg, d.plan, s_primary.data(), nu);
    for (size_t u = 0; u < nu; u++) memcpy(d.iv[u].rgba, &s_primary[u * 4], 4);
    d.iv_ver++;
}

/* Draw merging (MP_BATCH, on unless =0). The driver costs about 10 us of its thread a draw call
 * however small the draw, and open levels hand it several hundred room draws a frame (stage 35 ~460),
 * one per texture change. Opaque, depth-written window-vertex draws don't depend on their order (the
 * depth buffer sorts them), so they are deferred into buckets keyed by a snapshot of every state they
 * draw with, and each bucket goes to the driver as one call. Buckets are drawn before anything whose
 * result depends on order: a blended or non-depth-written draw, a clear, a framebuffer copy, a
 * texture upload or delete, the end of the frame. Only the vertices a draw's kept triangles use are
 * copied. */
struct BVtx { float x, y, z, w; uint8_t rgba[4]; float t[2][2]; float fog; }; /* 44 bytes */
struct BKey {
    const ShaderProgram* prg;
    mpcc::DrawPlan plan;
    GLuint tex[2];
    TexInfo tp[2];
    float fog_rgb[3];
    int sc[4];
    GLenum depth_func;
    int cull;
    int8_t tc[2]; /* per unit: the tile whose coordinates it reads, -1 none */
    bool fog;
};
struct Bucket { BKey k; uint32_t hash; float bb[6]; std::vector<BVtx> v; std::vector<uint16_t> i; };
/* window-space boxes (x, y, depth) overlap: a draw may not jump ahead of one it could tie with */
static bool bb_overlap(const float* a, const float* b) {
    const float e = 1e-4f;
    return a[0] <= b[3] + 1.0f && b[0] <= a[3] + 1.0f && a[1] <= b[4] + 1.0f && b[1] <= a[4] + 1.0f &&
           a[2] <= b[5] + e && b[2] <= a[5] + e;
}
static std::vector<Bucket> s_buckets;
static size_t s_nbuckets;     /* buckets in use this flush */
static bool s_batch_on = false;
static bool s_batch_order = true;  /* MP_BATCH_ORDER=0: a draw joins its state's bucket even past draws it overlaps */
#define BK_FOGTC 9                 /* BKey.tc: this unit's coordinate is the vertex's fog amount */
static unsigned long long s_gl_calls, s_batch_merged, s_batch_fogunit;
static std::vector<uint32_t> s_vstamp, s_vnew;
static uint32_t s_vgen;

static bool opaque_now(const ShaderProgram* prg) {
    return !s_blend_use_alpha && s_depth_test && s_depth_mask && !s_poly_off &&
           !(prg != nullptr && prg->f.opt_alpha && prg->f.opt_invisible);
}

static TexInfo tex_want(int tile) {
    TexInfo want;
    const int f = (s_tile_linear[tile] && s_filter != FILTER_NONE) ? GL_LINEAR : GL_NEAREST;
    want.min_filter = want.mag_filter = f;
    want.wrap_s = wrap_mode(s_tile_cms[tile]);
    want.wrap_t = wrap_mode(s_tile_cmt[tile]);
    return want;
}

static void draw_bucket(Bucket& b) {
    const BKey& k = b.k;
    win_mode(true);
    /* apply_draw_state with the snapshot's textures */
    const struct CCFeatures& f = k.prg->f;
    int alpha_mode = 0;
    if (f.opt_alpha && f.opt_texture_edge) alpha_mode = 1;
    else if (f.opt_alpha && f.opt_alpha_threshold) alpha_mode = 2;
    if (alpha_mode != s_alpha_mode) {
        if (alpha_mode == 0) glDisable(GL_ALPHA_TEST);
        else {
            glEnable(GL_ALPHA_TEST);
            if (alpha_mode == 1) glAlphaFunc(GL_GREATER, 0.19f);
            else glAlphaFunc(GL_GEQUAL, 8.0f / 256.0f);
        }
        s_alpha_mode = alpha_mode;
    }
    if (s_colormask_off) { glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); s_colormask_off = false; }
    for (int u = 0; u < k.plan.nunits; u++) {
        bind_unit(u, k.tex[u]);
        if (k.plan.unit_tex[u] >= 0) {
            TexInfo& have = texinfo(k.tex[u]);
            const TexInfo& want = k.tp[u];
            if (have.min_filter != want.min_filter || have.mag_filter != want.mag_filter || have.wrap_s != want.wrap_s ||
                have.wrap_t != want.wrap_t) act(u);
            if (have.min_filter != want.min_filter) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, want.min_filter);
            if (have.mag_filter != want.mag_filter) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, want.mag_filter);
            if (have.wrap_s != want.wrap_s) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, want.wrap_s);
            if (have.wrap_t != want.wrap_t) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, want.wrap_t);
            have = want;
        }
    }
    apply_env(k.plan);
    if (k.depth_func != s_gl_depth_func) gl_depth_func(k.depth_func);
    glScissor(k.sc[0], k.sc[1], k.sc[2], k.sc[3]);
    const BVtx* v = b.v.data();
    cs_vertex(4, sizeof(BVtx), &v->x);
    cs_color(sizeof(BVtx), v->rgba);
    for (int u = 0; u < 2; u++) cs_tex(u, 2, sizeof(BVtx), k.tc[u] >= 0 ? v->t[u] : nullptr); /* BK_FOGTC too */
    if (k.fog != s_fog_on) {
        if (k.fog) { glEnable(GL_FOG); glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT); }
        else { glDisable(GL_FOG); glDisableClientState(GL_FOG_COORDINATE_ARRAY_EXT); }
        s_fog_on = k.fog;
    }
    if (k.fog) {
        const float* c3 = k.fog_rgb;
        if (c3[0] != s_fog_rgb[0] || c3[1] != s_fog_rgb[1] || c3[2] != s_fog_rgb[2]) {
            GLfloat c[4] = { c3[0], c3[1], c3[2], 1.0f };
            glFogfv(GL_FOG_COLOR, c);
            s_fog_rgb[0] = c3[0]; s_fog_rgb[1] = c3[1]; s_fog_rgb[2] = c3[2];
        }
        cs_fog(sizeof(BVtx), &v->fog);
    }
    set_cull(k.cull);
    glDrawElements(GL_TRIANGLES, (GLsizei)b.i.size(), GL_UNSIGNED_SHORT, b.i.data());
    s_gl_calls++;
    b.v.clear();
    b.i.clear();
}

static void batch_flush(void) {
    if (s_nbuckets == 0) return;
    const bool blend = s_blend_use_alpha;
    if (blend) glDisable(GL_BLEND); /* a blended draw may be what flushes: the buckets are opaque */
    /* ... and depth-tested, depth-written, without the decal offset */
    if (!s_depth_test) glEnable(GL_DEPTH_TEST);
    if (!s_depth_mask) glDepthMask(GL_TRUE);
    if (s_poly_off) glDisable(GL_POLYGON_OFFSET_FILL);
    for (size_t n = 0; n < s_nbuckets; n++) if (!s_buckets[n].i.empty()) draw_bucket(s_buckets[n]);
    s_nbuckets = 0;
    /* back to the state Midas last set (it re-sends only what it changes) */
    if (blend) glEnable(GL_BLEND);
    if (!s_depth_test) glDisable(GL_DEPTH_TEST);
    if (!s_depth_mask) glDepthMask(GL_FALSE);
    if (s_poly_off) glEnable(GL_POLYGON_OFFSET_FILL);
    if (s_gl_depth_func != s_depth_func) gl_depth_func(s_depth_func);
    glScissor(s_sc[0], s_sc[1], s_sc[2], s_sc[3]);
}

/* one window-vertex draw into its bucket: s_rwin holds its window positions, s_rfog its fog */
static void batch_add(const RetDesc& d, const uint16_t* ix, uint32_t n, size_t nu, const float fog_rgb[3], int cull) {
    BKey k;
    memset(&k, 0, sizeof(k)); /* padding too: keys are compared whole */
    k.prg = d.prg;
    memcpy(&k.plan, &d.plan, sizeof(d.plan));
    k.tc[0] = k.tc[1] = -1;
    for (int u = 0; u < d.plan.nunits && u < 2; u++) {
        const int t = d.plan.unit_tex[u];
        k.tex[u] = t < 0 ? s_white : tile_gl(t);
        if (t >= 0) { k.tp[u] = tex_want(t); if (d.has_tc[t]) k.tc[u] = (int8_t)t; }
    }
    /* the draw's window box */
    float bb[6] = { 1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f };
    for (uint32_t q = 0; q < n; q++) {
        const float* p = s_rwin.data() + (size_t)ix[q] * 4;
        for (int c = 0; c < 3; c++) { if (p[c] < bb[c]) bb[c] = p[c]; if (p[c] > bb[c + 3]) bb[c + 3] = p[c]; }
    }
    /* fog as ret_draw picks it: none where the amount is nil at every kept vertex; else as a
     * texture stage after the combiner's (the ramp on the next unit, the vertex's amount its
     * coordinate) where the draw is small on screen for its vertices; else by the coordinate */
    int fogmode = 0;
    if (d.fog) {
        float gmax = 0.0f;
        for (uint32_t q = 0; q < n; q++) { const float g = s_rfog[ix[q]]; gmax = g > gmax ? g : gmax; }
        if (gmax >= 0.5f / 255.0f) {
            const bool fu_ok = fogunit_live() && d.plan.nunits < 2;
            fogmode = fu_ok && (bb[3] - bb[0]) * (bb[4] - bb[1]) <= (float)nu * s_fog_k ? 2 : 1;
        }
    }
    k.fog = fogmode == 1;
    if (k.fog) { k.fog_rgb[0] = fog_rgb[0]; k.fog_rgb[1] = fog_rgb[1]; k.fog_rgb[2] = fog_rgb[2]; }
    if (fogmode == 2) {
        const int fu = d.plan.nunits;
        mpcc::DrawPlan& fp = k.plan;
        fp.nunits = fu + 1;
        fp.unit_tex[fu] = -2;
        const uint8_t prev = fu ? mpcc::SRC_PREVIOUS : mpcc::SRC_PRIMARY;
        fp.rgb[fu] = mpcc::Stage{ mpcc::FN_INTERPOLATE, { mpcc::SRC_CONSTANT, prev, mpcc::SRC_TEXTURE },
                                  { mpcc::OP_COLOR, mpcc::OP_COLOR, mpcc::OP_ALPHA } };
        fp.alpha[fu] = mpcc::Stage{ mpcc::FN_REPLACE, { prev, 0, 0 }, { mpcc::OP_ALPHA, 0, 0 } };
        fp.konst[fu][0] = fog_rgb[0]; fp.konst[fu][1] = fog_rgb[1]; fp.konst[fu][2] = fog_rgb[2]; fp.konst[fu][3] = 1.0f;
        k.tex[fu] = s_fogtex;
        k.tc[fu] = BK_FOGTC;
        s_batch_fogunit++;
    }
    memcpy(k.sc, s_sc, sizeof(k.sc));
    k.depth_func = s_depth_func;
    k.cull = cull;
    uint32_t h = 2166136261u;
    {
        const uint8_t* p = (const uint8_t*)&k;
        for (size_t q = 0; q < sizeof(k); q += 4) { uint32_t w; memcpy(&w, p + q, 4); h = (h ^ w) * 16777619u; }
    }
    /* the latest bucket with this state that no later-submitted draw overlaps: joining it moves the
     * draw ahead only of draws it can't touch, so depth ties resolve as they would in order */
    Bucket* b = nullptr;
    for (size_t q = s_nbuckets; q-- > 0;) {
        Bucket& c = s_buckets[q];
        if (c.hash == h && memcmp(&c.k, &k, sizeof(k)) == 0) { b = &c; break; }
        if (s_batch_order && bb_overlap(bb, c.bb)) break;
    }
    if (b != nullptr && (b->v.size() + nu > 4096 || b->i.size() + n > 12288)) {
        batch_flush(); /* full: draw everything pending, in order */
        b = nullptr;
    }
    if (b == nullptr) {
        if (s_nbuckets == s_buckets.size()) s_buckets.emplace_back();
        b = &s_buckets[s_nbuckets++];
        b->k = k;
        b->hash = h;
        b->v.clear();
        b->i.clear();
        memcpy(b->bb, bb, sizeof(bb));
    } else {
        s_batch_merged++;
        for (int c = 0; c < 3; c++) { if (bb[c] < b->bb[c]) b->bb[c] = bb[c]; if (bb[c + 3] > b->bb[c + 3]) b->bb[c + 3] = bb[c + 3]; }
    }
    /* only the vertices the kept triangles use */
    if (s_vstamp.size() < nu) { s_vstamp.resize(nu, 0); s_vnew.resize(nu); }
    if (++s_vgen == 0) { std::fill(s_vstamp.begin(), s_vstamp.end(), 0u); s_vgen = 1; }
    const float* w = s_rwin.data();
    const RetVtx* iv = d.iv.data();
    const size_t b0 = b->i.size();
    b->i.resize(b0 + n);
    uint16_t* bi = b->i.data() + b0;
    for (uint32_t q = 0; q < n; q++) {
        const uint16_t u = ix[q];
        if (s_vstamp[u] != s_vgen) {
            s_vstamp[u] = s_vgen;
            s_vnew[u] = (uint32_t)b->v.size();
            BVtx o;
            const float* p = w + (size_t)u * 4;
            o.x = p[0]; o.y = p[1]; o.z = p[2]; o.w = p[3];
            memcpy(o.rgba, iv[u].rgba, 4);
            for (int t = 0; t < 2; t++) {
                if (k.tc[t] == BK_FOGTC) { o.t[t][0] = s_rfog[u]; o.t[t][1] = 0.5f; }
                else if (k.tc[t] >= 0) { o.t[t][0] = iv[u].t[k.tc[t]][0]; o.t[t][1] = iv[u].t[k.tc[t]][1]; }
                else { o.t[t][0] = o.t[t][1] = 0.0f; }
            }
            o.fog = d.fog ? s_rfog[u] : 0.0f;
            b->v.push_back(o);
        }
        bi[q] = (uint16_t)s_vnew[u];
    }
}

#if defined(__ARM_NEON) && defined(__arm__)
#include <arm_neon.h>
/* ret_draw's per-vertex pass for single-matrix draws (no decal), four vertices at a time: clip
 * position with the fixups (mf), the raw z for fog (m), outcodes, and the window mapping. The
 * same values as the scalar loop but for 1/w (two Newton steps from the estimate: within an ulp
 * or two, and only drawing reads it). n is a multiple of 4. MP_NEON=0 keeps the scalar loop. */
static bool s_neon_on = true;
static void ret_xf_neon(const float* p, size_t n, const float mf[16], const float m[16], bool wv,
                        float ox, float oy, float hx, float hy, float oz, float hz,
                        float* rz, float* rclip, float* rwin, uint8_t* rcode) {
    const float32x4_t m0 = vdupq_n_f32(mf[0]), m4 = vdupq_n_f32(mf[4]), m8 = vdupq_n_f32(mf[8]), m12 = vdupq_n_f32(mf[12]);
    const float32x4_t m1 = vdupq_n_f32(mf[1]), m5 = vdupq_n_f32(mf[5]), m9 = vdupq_n_f32(mf[9]), m13 = vdupq_n_f32(mf[13]);
    const float32x4_t m2 = vdupq_n_f32(mf[2]), m6 = vdupq_n_f32(mf[6]), m10 = vdupq_n_f32(mf[10]), m14 = vdupq_n_f32(mf[14]);
    const float32x4_t m3 = vdupq_n_f32(mf[3]), m7 = vdupq_n_f32(mf[7]), m11 = vdupq_n_f32(mf[11]), m15 = vdupq_n_f32(mf[15]);
    const float32x4_t r2 = vdupq_n_f32(m[2]), r6 = vdupq_n_f32(m[6]), r10 = vdupq_n_f32(m[10]), r14 = vdupq_n_f32(m[14]);
    const float32x4_t eps = vdupq_n_f32(1e-5f), k03 = vdupq_n_f32(0.3f), zero = vdupq_n_f32(0.0f), one = vdupq_n_f32(1.0f);
    const float32x4_t vox = vdupq_n_f32(ox), voy = vdupq_n_f32(oy), vhx = vdupq_n_f32(hx), vhy = vdupq_n_f32(hy);
    const float32x4_t voz = vdupq_n_f32(oz), vhz = vdupq_n_f32(hz);
    const uint32x4_t b1 = vdupq_n_u32(1), b2 = vdupq_n_u32(2), b4 = vdupq_n_u32(4), b8 = vdupq_n_u32(8);
    const uint32x4_t b16 = vdupq_n_u32(16), b32 = vdupq_n_u32(32);
    for (size_t u = 0; u < n; u += 4, p += 12) {
        const float32x4x3_t v = vld3q_f32(p);
        const float32x4_t px = v.val[0], py = v.val[1], pz = v.val[2];
        const float32x4_t x = vmlaq_f32(vmlaq_f32(vmlaq_f32(m12, px, m0), py, m4), pz, m8);
        const float32x4_t y = vmlaq_f32(vmlaq_f32(vmlaq_f32(m13, px, m1), py, m5), pz, m9);
        const float32x4_t z = vmlaq_f32(vmlaq_f32(vmlaq_f32(m14, px, m2), py, m6), pz, m10);
        const float32x4_t w = vmlaq_f32(vmlaq_f32(vmlaq_f32(m15, px, m3), py, m7), pz, m11);
        vst1q_f32(rz + u, vmlaq_f32(vmlaq_f32(vmlaq_f32(r14, px, r2), py, r6), pz, r10));
        const float32x4_t nw = vnegq_f32(w);
        uint32x4_t oc = vandq_u32(vcltq_f32(x, nw), b1);
        oc = vorrq_u32(oc, vandq_u32(vcgtq_f32(x, w), b2));
        oc = vorrq_u32(oc, vandq_u32(vcltq_f32(y, nw), b4));
        oc = vorrq_u32(oc, vandq_u32(vcgtq_f32(y, w), b8));
        oc = vorrq_u32(oc, vandq_u32(vcltq_f32(vmulq_f32(k03, z), nw), b16));
        const uint32x4_t wbad = vcleq_f32(w, eps);
        oc = vorrq_u32(oc, vandq_u32(wbad, b32));
        float32x4_t iw = vrecpeq_f32(w);
        iw = vmulq_f32(iw, vrecpsq_f32(w, iw));
        iw = vmulq_f32(iw, vrecpsq_f32(w, iw));
        iw = vbslq_f32(wbad, zero, iw);
        float32x4x4_t c;
        c.val[0] = vmulq_f32(x, iw);
        c.val[1] = vmulq_f32(y, iw);
        c.val[2] = z;
        c.val[3] = w;
        vst4q_f32(rclip + u * 4, c);
        if (wv) {
            float32x4x4_t q;
            q.val[0] = vmlaq_f32(vox, c.val[0], vhx);
            q.val[1] = vmlaq_f32(voy, c.val[1], vhy);
            float32x4_t dz = vmlaq_f32(voz, vmulq_f32(vmulq_f32(k03, z), iw), vhz);
            q.val[2] = vminq_f32(vmaxq_f32(dz, zero), one);
            q.val[3] = iw;
            vst4q_f32(rwin + u * 4, q);
        }
        const uint16x4_t oc16 = vmovn_u32(oc);
        const uint8x8_t oc8 = vmovn_u16(vcombine_u16(oc16, oc16));
        vst1_lane_u32((uint32_t*)(rcode + u), vreinterpret_u32_u8(oc8), 0);
    }
}
#endif

/* MP_PACK (on unless =0): window-vertex draws go to the driver as one interleaved array of the
 * vertices their kept triangles use, the form the SDK calls cheapest */
static bool s_pack_on = true;
static std::vector<DrawVtx> s_pv;
static std::vector<uint16_t> s_pidx, s_pmap;
static std::vector<uint32_t> s_pstamp;
static uint32_t s_pgen;
static unsigned long long s_ret_packed, s_pack_verts, s_pack_seq, s_pack_compact;

static inline float ret_fog_at(float z, float w, const float fogp[4], const float fogsel[4], float fv) {
    float g = 0.0f;
    if (fogsel[0] != 0.0f) {
        const float wf = w > fogp[2] ? w : fogp[2];
        const float iw = 1.0f / wf + (w < -fogp[2] ? 31767.0f : 0.0f);
        g = z * iw * fogp[0] + fogp[1];
        g = g < 0.0f ? 0.0f : (g > 1.0f ? 1.0f : g);
    }
    return g * fogsel[0] + fogp[3] * fogsel[1] + fv * fogsel[2];
}

/* ---- room draws prepared on the second core (MP_RETMT, on unless =0) ------------------------
 * A room's draws are handed over at once (mp_ret_room, from mpbuild's patch to roc_replay_gpu).
 * The transform, frustum classification and culling of each (ret_prep: CPU only, no GL) are then
 * split between this thread, from the front as it reaches each draw, and a helper thread on
 * core 1, from the back; ret_draw takes a prepared draw's buffers by swapping vectors. The driver
 * thread on core 1 has had room since the fog moved to a texture stage. */
struct PrepBuf { std::vector<float> rwin, rclip, rz; std::vector<uint8_t> rcode; std::vector<uint16_t> ridx; };
struct PrepRes {
    uint32_t nout = 0, culled = 0;
    const uint16_t* draw_idx = nullptr; /* the descriptor's own index list, or nullptr: ridx */
    bool own_idx = false, near_any = false, cpu_xf = false, boxin = false, multi = false, rcv_lazy = false;
    int box = 1;
    uint8_t box_bits = 0;
};
#if defined(__ARM_NEON) && defined(__arm__)
static inline bool neon_wanted() { return s_neon_on; }
#else
static inline bool neon_wanted() { return false; }
#endif
static inline void prep_swap(PrepBuf& B) {
    B.rwin.swap(s_rwin); B.rclip.swap(s_rclip); B.rz.swap(s_rz); B.rcode.swap(s_rcode); B.ridx.swap(s_ridx);
}
/* row-vector matrix: clip_j = x*m[0][j] + y*m[1][j] + z*m[2][j] + m[3][j], with the x and z
 * fixups folded into columns 0 and 2 (mf) */
static inline void ret_mats(const float mvp[16], const float fixup[4], float m[16], float mf[16]) {
    memcpy(m, mvp, 16 * sizeof(float));
    memcpy(mf, mvp, 16 * sizeof(float));
    for (int i = 0; i < 4; i++) {
        const float w = mvp[i * 4 + 3];
        mf[i * 4 + 0] = mvp[i * 4 + 0] * fixup[0] + fixup[1] * w;
        mf[i * 4 + 2] = mvp[i * 4 + 2] * fixup[2] + fixup[3] * w;
    }
}

/* Transform, classify and cull one draw into B (the helper thread calls it too: no GL, no shared
 * state written; cpu_xf draws, which read s_rmats and write s_rcv, only on the main thread) */
static void ret_prep(const RetDesc& d, const uint16_t* idx, uint32_t nidx, const float m[16], const float mf[16],
                     const float fixup[4], uint32_t cull_mode, const float* decal, bool wv, const int vp[4],
                     const float dr[2], bool neon, PrepBuf& B, PrepRes& R) {
    (void)neon;
    const size_t nu = d.pos.size() / 3;
    /* The interpreter culls on the CPU; a room drawn whole would hand the driver every
     * triangle behind the camera and every back face. Classify each vertex against the
     * frustum (x, y and the near plane of the 0.3-squeezed z), drop the triangles outside one
     * plane, and those facing away where the room asks for culling. */
    if (B.rclip.size() < nu * 4) { B.rclip.resize(nu * 4); B.rcode.resize(nu); B.rz.resize(nu); }
    /* Draws whose vertices select other matrices (a model's limbs), or that take the decal
     * pull, are transformed here and handed over in clip coordinates; the rest keep the
     * driver's transform. */
    const bool cpu_xf = d.multi || decal != nullptr;
    R.cpu_xf = cpu_xf;
    if (cpu_xf && s_rcv.size() < nu * 4) s_rcv.resize(nu * 4);
    /* window-vertex mapping: x, y to pixels, the 0.3-squeezed z to the depth range (clamped, as
     * the RSP clamps), w to 1/w */
    const float hx = (float)vp[2] * 0.5f, hy = (float)vp[3] * 0.5f;
    const float ox = (float)vp[0] + hx, oy = (float)vp[1] + hy;
    const float hz = (dr[1] - dr[0]) * 0.5f, oz = dr[0] + hz;
    if (wv && B.rwin.size() < nu * 4) B.rwin.resize(nu * 4);
    bool near_any = false; /* a kept triangle touches the near plane: the driver must clip it */
    /* Single-matrix draws: classify the bounding box first. Wholly outside one plane: nothing to
     * draw. Wholly inside: no per-vertex work but fog's depth, and the triangles go as they are
     * (the GL cull state drops back faces). Only boxes across an edge take the per-vertex pass. */
    int box = 1; /* 0 outside, 1 across, 2 inside */
    if (cpu_xf) R.multi = true;
    if (!cpu_xf) {
        uint8_t all_and = 0xff, all_or = 0;
        for (int k = 0; k < 8; k++) {
            const float px = (k & 1) ? d.bmax[0] : d.bmin[0];
            const float py = (k & 2) ? d.bmax[1] : d.bmin[1];
            const float pz = (k & 4) ? d.bmax[2] : d.bmin[2];
            const float x = px * mf[0] + py * mf[4] + pz * mf[8] + mf[12];
            const float y = px * mf[1] + py * mf[5] + pz * mf[9] + mf[13];
            const float z = px * mf[2] + py * mf[6] + pz * mf[10] + mf[14];
            const float w = px * mf[3] + py * mf[7] + pz * mf[11] + mf[15];
            uint8_t oc = 0;
            if (x < -w) oc |= 1;
            if (x > w) oc |= 2;
            if (y < -w) oc |= 4;
            if (y > w) oc |= 8;
            if (0.3f * z < -w) oc |= 16;
            if (w <= 1e-5f) oc |= 32;
            all_and &= oc; all_or |= oc;
        }
        if (all_and & 31) box = 0;
        else if (all_or == 0) box = 2;
        else R.box_bits = all_or;
    }
    R.box = box;
    if (box == 0) {
        R.culled += (idx ? nidx : (uint32_t)d.idx.size()) / 3;
        R.nout = 0;
        return;
    }
    uint32_t nout = 0;
    const uint16_t* draw_idx = nullptr; /* set once B.ridx has its size (a resize moves it) */
    if (box == 2) {
        R.boxin = true;
        if (wv) {
            size_t u0 = 0;
#if defined(__ARM_NEON) && defined(__arm__)
            if (neon && nu >= 4) {
                u0 = nu & ~(size_t)3;
                ret_xf_neon(d.pos.data(), u0, mf, m, true, ox, oy, hx, hy, oz, hz, B.rz.data(), B.rclip.data(),
                            B.rwin.data(), B.rcode.data());
            }
#endif
            const float* p = d.pos.data() + u0 * 3;
            float* q = B.rwin.data() + u0 * 4;
            for (size_t u = u0; u < nu; u++, p += 3, q += 4) {
                const float x = p[0] * mf[0] + p[1] * mf[4] + p[2] * mf[8] + mf[12];
                const float y = p[0] * mf[1] + p[1] * mf[5] + p[2] * mf[9] + mf[13];
                const float zf = p[0] * mf[2] + p[1] * mf[6] + p[2] * mf[10] + mf[14];
                const float w = p[0] * mf[3] + p[1] * mf[7] + p[2] * mf[11] + mf[15];
                B.rz[u] = p[0] * m[2] + p[1] * m[6] + p[2] * m[10] + m[14];
                B.rclip[u * 4 + 3] = w;
                const float iw = 1.0f / w; /* inside the box: w > 0 */
                float dz = oz + 0.3f * zf * iw * hz;
                dz = dz < 0.0f ? 0.0f : (dz > 1.0f ? 1.0f : dz);
                q[0] = ox + x * iw * hx; q[1] = oy + y * iw * hy; q[2] = dz; q[3] = iw;
            }
        } else if (d.fog) {
            if (B.rclip.size() < nu * 4) { B.rclip.resize(nu * 4); B.rcode.resize(nu); B.rz.resize(nu); }
            const float* p = d.pos.data();
            for (size_t u = 0; u < nu; u++, p += 3) {
                B.rz[u] = p[0] * m[2] + p[1] * m[6] + p[2] * m[10] + m[14];
                B.rclip[u * 4 + 3] = p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
            }
        }
        if (idx) {
            if (B.ridx.size() < nidx) B.ridx.resize(nidx);
            for (uint32_t i = 0; i < nidx; i++) {
                int32_t rel = (int32_t)idx[i] - (int32_t)d.first;
                rel = rel < 0 ? 0 : (rel >= (int32_t)d.count ? (int32_t)d.count - 1 : rel);
                B.ridx[i] = d.remap[(size_t)rel];
            }
            nout = nidx;
        } else {
            draw_idx = d.idx.data();
            nout = (uint32_t)d.idx.size();
        }
    }
    bool own_idx = draw_idx == nullptr;
    if (box == 1) {
    {
        size_t u0 = 0;
#if defined(__ARM_NEON) && defined(__arm__)
        if (!cpu_xf && neon && nu >= 4) {
            u0 = nu & ~(size_t)3;
            if (wv && B.rwin.size() < nu * 4) B.rwin.resize(nu * 4);
            ret_xf_neon(d.pos.data(), u0, mf, m, wv, ox, oy, hx, hy, oz, hz, B.rz.data(), B.rclip.data(),
                        wv ? B.rwin.data() : nullptr, B.rcode.data());
        }
#endif
        /* Model parts (MP_MULTINEON, on unless =0): a part's vertices come in runs on one matrix
         * slot. Each run of four or more takes the NEON pass with its slot's matrices; the rest
         * (tl) take the scalar loop below. Window-vertex draws only, and no decal pull; the clip
         * coordinates such a draw hands over only when it touches the near plane are made in
         * ret_draw then (R.rcv_lazy). Main thread only, as every cpu_xf draw. */
        const uint32_t* tl = nullptr;
        size_t ntl = 0;
#if defined(__ARM_NEON) && defined(__arm__)
        if (cpu_xf && d.multi && decal == nullptr && wv && neon && s_multi_neon && nu >= 4) {
            if (B.rwin.size() < nu * 4) B.rwin.resize(nu * 4);
            if (s_mtail.size() < nu) s_mtail.resize(nu);
            uint32_t* tw = s_mtail.data();
            size_t u = 0;
            while (u < nu) {
                const uint8_t s = d.slot[u];
                size_t e = u + 1;
                while (e < nu && d.slot[e] == s) e++;
                const size_t n4 = (e - u) & ~(size_t)3;
                if (n4) {
                    float mm[16], mfs[16];
                    ret_mats(s ? s_rmats[s] : m, fixup, mm, mfs);
                    ret_xf_neon(d.pos.data() + u * 3, n4, mfs, mm, true, ox, oy, hx, hy, oz, hz, B.rz.data() + u,
                                B.rclip.data() + u * 4, B.rwin.data() + u * 4, B.rcode.data() + u);
                    s_multi_neon_verts += n4;
                }
                for (size_t k = u + n4; k < e; k++) tw[ntl++] = (uint32_t)k;
                u = e;
            }
            tl = tw;
            u0 = nu;
            R.rcv_lazy = true;
        }
#endif
        const size_t nsc = tl ? ntl : nu - u0;
        for (size_t k = 0; k < nsc; k++) {
            const size_t u = tl ? (size_t)tl[k] : u0 + k;
            const float* p = d.pos.data() + u * 3;
            float* c = B.rclip.data() + u * 4;
            const float* M = (d.multi && d.slot[u]) ? s_rmats[d.slot[u]] : m;
            float x = p[0] * M[0] + p[1] * M[4] + p[2] * M[8] + M[12];
            const float y = p[0] * M[1] + p[1] * M[5] + p[2] * M[9] + M[13];
            float z = p[0] * M[2] + p[1] * M[6] + p[2] * M[10] + M[14];
            const float w = p[0] * M[3] + p[1] * M[7] + p[2] * M[11] + M[15];
            /* GE decal pull (gfx_sp_tri1, ZMODE_DEC): z += b*k / (w - k) for w > 4k */
            if (decal != nullptr && w > decal[2]) {
                const float dw = w - decal[1];
                z += decal[0] / (dw > 1.0f ? dw : 1.0f);
            }
            B.rz[u] = z;
            /* the interpreter's x (aspect) and z (remap) fixups */
            x = x * fixup[0] + fixup[1] * w;
            z = z * fixup[2] + fixup[3] * w;
            if (cpu_xf && !R.rcv_lazy) { float* q = &s_rcv[u * 4]; q[0] = x; q[1] = y; q[2] = z; q[3] = w; }
            uint8_t oc = 0;
            if (x < -w) oc |= 1;
            if (x > w) oc |= 2;
            if (y < -w) oc |= 4;
            if (y > w) oc |= 8;
            if (0.3f * z < -w) oc |= 16;
            if (w <= 1e-5f) oc |= 32;
            const float iw = w > 1e-5f ? 1.0f / w : 0.0f;
            c[0] = x * iw; c[1] = y * iw; c[2] = z; c[3] = w;
            if (wv) {
                float* q = &B.rwin[u * 4];
                float dz = oz + 0.3f * z * iw * hz;
                dz = dz < 0.0f ? 0.0f : (dz > 1.0f ? 1.0f : dz);
                q[0] = ox + c[0] * hx; q[1] = oy + c[1] * hy; q[2] = dz; q[3] = iw;
            }
            B.rcode[u] = oc;
        }
    }
    const int cull = (int)(cull_mode & (uint32_t)G_CULL_BOTH);
    const uint16_t* src = idx ? nullptr : d.idx.data();
    const uint32_t nsrc = idx ? nidx : (uint32_t)d.idx.size();
    if (B.ridx.size() < nsrc) B.ridx.resize(nsrc);
    for (uint32_t i = 0; i + 2 < nsrc; i += 3) {
        uint16_t a, b, e;
        if (idx) {
            uint16_t q[3];
            for (int k = 0; k < 3; k++) {
                int32_t rel = (int32_t)idx[i + k] - (int32_t)d.first;
                rel = rel < 0 ? 0 : (rel >= (int32_t)d.count ? (int32_t)d.count - 1 : rel);
                q[k] = d.remap[(size_t)rel];
            }
            a = q[0]; b = q[1]; e = q[2];
        } else {
            a = src[i]; b = src[i + 1]; e = src[i + 2];
        }
        const uint8_t ca = B.rcode[a], cb = B.rcode[b], ce = B.rcode[e];
        if (ca & cb & ce & 31) continue;
        if (cull && !((ca | cb | ce) & 32)) {
            const float* TA = &B.rclip[a * 4];
            const float* TB = &B.rclip[b * 4];
            const float* TE = &B.rclip[e * 4];
            const float area = (TB[0] - TA[0]) * (TE[1] - TA[1]) - (TE[0] - TA[0]) * (TB[1] - TA[1]);
            if (area == 0.0f) continue;
            if (cull == (int)G_CULL_BOTH) continue;
            if ((cull & (int)G_CULL_BACK) && area < 0.0f) continue;
            if ((cull & (int)G_CULL_FRONT) && area > 0.0f) continue;
        }
        if ((ca | cb | ce) & 48) near_any = true;
        B.ridx[nout++] = a;
        B.ridx[nout++] = b;
        B.ridx[nout++] = e;
    }
    R.culled += (nsrc - nout) / 3;
    } /* box == 1 */
    R.nout = nout;
    R.draw_idx = draw_idx;
    R.own_idx = own_idx;
    R.near_any = near_any;
}

struct RetJob {
    int desc;
    float mvp[16], fixup[4];
    uint32_t cull;
    bool wv;
    int vp[4];
    float dr[2];
    PrepBuf B;
    PrepRes R;
    std::atomic<int> st; /* 0 open or the helper's (being prepared), 2 prepared, 3 this thread's */
};
#define RJ_MAX 64
#define RJ_CLOSED 0x40000000
static RetJob s_rj[RJ_MAX];
static int s_rj_n = 0, s_rj_cur = 0;
/* a two-stage pipeline: both threads take the next open draw from the front, so the helper
 * prepares draw k+1 while this thread packs and draws k; this thread prepares a draw itself
 * when the helper hasn't reached it (it is woken per room and may be late) */
static std::atomic<int> s_rj_next{ RJ_CLOSED };
static std::atomic<int> s_rj_count{ 0 };
static std::mutex s_rj_mx;
static std::condition_variable s_rj_cv;
static std::atomic<unsigned> s_rj_gen{ 0 };
static bool s_rj_on = false, s_rj_started = false; /* off by default: measured slower on stage 35 (b45) */
static int s_rj_core = 1;
static int s_rj_spin_us = 300; /* MP_RETMT_SPIN: how long the helper stays awake after a room */
static unsigned long long s_rj_rooms, s_rj_main, s_rj_miss;
static std::atomic<unsigned long long> s_rj_helper{ 0 };

static void rj_compute(RetJob& j) {
    float m[16], mf[16];
    ret_mats(j.mvp, j.fixup, m, mf);
    j.R = PrepRes{};
    ret_prep(s_rdesc[(size_t)j.desc], nullptr, 0, m, mf, j.fixup, j.cull, nullptr, j.wv, j.vp, j.dr, neon_wanted(), j.B, j.R);
}

static inline void rj_relax(unsigned& n) {
    if (++n > 64) { sched_yield(); n = 0; }
#if defined(__arm__)
    else __asm__ __volatile__("yield");
#endif
}

static unsigned long long rj_now_us() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000000ull + (unsigned long long)(ts.tv_nsec / 1000);
}

static void rj_helper() {
    {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(s_rj_core, &set);
        sched_setaffinity(0, sizeof(set), &set); /* 0: this thread */
    }
    unsigned seen = 0;
    for (;;) {
        /* stay awake a little after a room (the next comes soon in a frame), then sleep */
        const unsigned long long until = rj_now_us() + (unsigned long long)s_rj_spin_us;
        unsigned n = 0;
        while (s_rj_gen.load(std::memory_order_acquire) == seen && rj_now_us() < until) {
            if (++n > 16) { sched_yield(); n = 0; }
        }
        if (s_rj_gen.load(std::memory_order_acquire) == seen) {
            std::unique_lock<std::mutex> lk(s_rj_mx);
            s_rj_cv.wait(lk, [&] { return s_rj_gen.load(std::memory_order_acquire) != seen; });
        }
        seen = s_rj_gen.load(std::memory_order_acquire);
        for (;;) {
            int k = s_rj_next.load(std::memory_order_acquire);
            if (k >= s_rj_count.load(std::memory_order_acquire)) break;
            if (!s_rj_next.compare_exchange_weak(k, k + 1, std::memory_order_acq_rel)) continue;
            RetJob& j = s_rj[k];
            rj_compute(j);
            j.st.store(2, std::memory_order_release);
            s_rj_helper.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

/* no job may be in the helper's hands: before the descriptors change, at a room's end, at the
 * frame's end */
static void rj_drain() {
    if (s_rj_n == 0) return;
    const int taken = s_rj_next.exchange(RJ_CLOSED, std::memory_order_acq_rel);
    const int lim = taken < s_rj_n ? taken : s_rj_n;
    unsigned n = 0;
    for (int k = 0; k < lim; k++) {
        /* below the cursor and not this thread's: the helper's, finished or about to be */
        for (;;) {
            const int s = s_rj[k].st.load(std::memory_order_acquire);
            if (s == 2 || s == 3) break;
            rj_relax(n);
        }
    }
    s_rj_n = 0;
    s_rj_cur = 0;
}

void mp_ret_room(int n, const int* desc, const float* mvp, const float (*fx)[4], const uint32_t* cull,
                 const float (*decal)[4]) {
    rj_drain();
    if (!s_rj_on || n < 2) return;
    const bool wv = s_have_win && !s_poly_off;
    int k = 0;
    for (int i = 0; i < n && k < RJ_MAX; i++) {
        const int ds = desc[i];
        if (ds < 0 || (size_t)ds >= s_rdesc.size()) continue;
        const RetDesc& d = s_rdesc[(size_t)ds];
        if (!d.used || d.multi || d.dyn || d.lit || decal[i][0] != 0.0f) continue;
        RetJob& j = s_rj[k++];
        j.desc = ds;
        memcpy(j.mvp, mvp, sizeof(j.mvp));
        memcpy(j.fixup, fx[i], sizeof(j.fixup));
        j.cull = cull[i];
        j.wv = wv;
        memcpy(j.vp, s_vp, sizeof(j.vp));
        memcpy(j.dr, s_dr, sizeof(j.dr));
        j.st.store(0, std::memory_order_relaxed);
    }
    if (k < 2) return;
    if (!s_rj_started) {
        std::thread(rj_helper).detach();
        s_rj_started = true;
    }
    s_rj_n = k;
    s_rj_cur = 0;
    s_rj_count.store(k, std::memory_order_release);
    s_rj_next.store(0, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(s_rj_mx);
        s_rj_gen.fetch_add(1, std::memory_order_acq_rel);
    }
    s_rj_cv.notify_one();
    s_rj_rooms++;
}

void mp_ret_room_end(void) { rj_drain(); }

/* the prepared draw for this call, if there is one and it was prepared with what it draws with */
static bool ret_job_take(int desc, const uint16_t* idx, const float* mvp, const float* fixup, uint32_t cull,
                         const float* decal, bool wv, PrepRes& R) {
    if (s_rj_n == 0 || idx != nullptr || decal != nullptr) return false;
    int jx = -1;
    for (int k = s_rj_cur; k < s_rj_n; k++)
        if (s_rj[k].desc == desc) { jx = k; break; }
    if (jx < 0) { s_rj_miss++; return false; }
    RetJob& J = s_rj[jx];
    s_rj_cur = jx + 1;
    if (memcmp(J.mvp, mvp, sizeof(J.mvp)) != 0 || memcmp(J.fixup, fixup, sizeof(J.fixup)) != 0 || J.cull != cull ||
        J.wv != wv || memcmp(J.vp, s_vp, sizeof(J.vp)) != 0 || memcmp(J.dr, s_dr, sizeof(J.dr)) != 0) {
        s_rj_miss++;
        return false;
    }
    for (;;) {
        int k = s_rj_next.load(std::memory_order_acquire);
        if (jx < k) { /* the helper's (this thread's skipped ones are marked 3 and never waited on) */
            unsigned n = 0;
            while (J.st.load(std::memory_order_acquire) != 2) rj_relax(n);
            break;
        }
        if (s_rj_next.compare_exchange_weak(k, jx + 1, std::memory_order_acq_rel)) {
            for (int s = k; s < jx; s++) s_rj[s].st.store(3, std::memory_order_relaxed); /* skipped */
            J.st.store(3, std::memory_order_relaxed);
            rj_compute(J);
            s_rj_main++;
            break;
        }
    }
    R = J.R;
    prep_swap(J.B);
    return true;
}

static unsigned long long s_xr_draws, s_xr_verts, s_xr_distinct, s_xr_dverts, s_xr_tris;
static void ret_draw(int desc, const uint16_t* idx, uint32_t nidx, const float mvp[16], const float fixup[4],
                     const float fogp[4], const float fogsel[4], const float fog_rgb[3], uint32_t cull_mode,
                     const float* prim_env, const float* lights, const float* decal) {
    if (desc < 0 || (size_t)desc >= s_rdesc.size() || !s_rdesc[desc].used) return;
    RetDesc& d = s_rdesc[desc];
    if (idx != nullptr) {
        const size_t nv = d.pos.size() / 3;
        s_xr_draws++; s_xr_verts += nv; s_xr_tris += nidx / 3;
        if (d.xr_frame != s_frame_no) { d.xr_frame = s_frame_no; s_xr_distinct++; s_xr_dverts += nv; }
    }
    if (s_prg != d.prg) return; /* the room cache loads the draw's shader first */
    if (d.dyn || d.lit) ret_patch(d, prim_env, lights);
    const unsigned long long t0 = now_us();
    const size_t nu = d.pos.size() / 3;

    float m[16], mf[16];
    ret_mats(mvp, fixup, m, mf);
    /* Midas passes the decal constants on every draw: a zero pull is no pull */
    if (decal != nullptr && decal[0] == 0.0f) decal = nullptr;
    const bool wv = s_have_win && !s_poly_off;
    PrepRes R;
    if (!ret_job_take(desc, idx, mvp, fixup, cull_mode, decal, wv, R)) {
        PrepBuf B;
        prep_swap(B);
        ret_prep(d, idx, nidx, m, mf, fixup, cull_mode, decal, wv, s_vp, s_dr, neon_wanted(), B, R);
        prep_swap(B);
    }
    s_ret_culled += R.culled;
    if (R.multi) s_box_multi++;
    if (R.boxin) s_ret_boxin++;
    for (int bit = 0; bit < 6; bit++) if (R.box_bits & (1 << bit)) s_box_bits[bit]++;
    if (R.box == 0) {
        s_t_plan += now_us() - t0;
        return;
    }
    const bool cpu_xf = R.cpu_xf;
    uint32_t nout = R.nout;
    const uint16_t* draw_idx = R.draw_idx;
    bool own_idx = R.own_idx;
    const bool near_any = R.near_any;
    if (nout == 0) {
        s_t_plan += now_us() - t0;
        return;
    }

    const bool use_win = wv && !near_any;
    if (s_stats_on) {
        const int t0u = d.plan.nunits > 0 ? d.plan.unit_tex[0] : -1;
        s_fd.push_back(FDraw{ desc, (const void*)d.prg, t0u >= 0 ? tile_gl(t0u) : 0u, (uint32_t)nu, d.multi, opaque_now(d.prg), d.fog });
    }
    if (R.rcv_lazy && !use_win) {
        /* a part from the NEON pass that touches the near plane: its clip coordinates now */
        const float* p = d.pos.data();
        for (size_t u = 0; u < nu; u++, p += 3) {
            const float* M = d.slot[u] ? s_rmats[d.slot[u]] : m;
            const float x = p[0] * M[0] + p[1] * M[4] + p[2] * M[8] + M[12];
            const float y = p[0] * M[1] + p[1] * M[5] + p[2] * M[9] + M[13];
            const float z = p[0] * M[2] + p[1] * M[6] + p[2] * M[10] + M[14];
            const float w = p[0] * M[3] + p[1] * M[7] + p[2] * M[11] + M[15];
            float* q = &s_rcv[u * 4];
            q[0] = x * fixup[0] + fixup[1] * w; q[1] = y; q[2] = z * fixup[2] + fixup[3] * w; q[3] = w;
        }
        s_multi_rcv_late++;
    }
    const bool packed = use_win && s_pack_on && !(s_batch_on && opaque_now(d.prg));
    if (d.fog && !packed) {
        /* the interpreter's fog: clamp(z/w * mul + ofs) from the un-remapped z, w clamped as
         * gfx_sp_vertex does; or the flat or captured value, as fogsel weighs them */
        if (s_rfog.size() < nu) s_rfog.resize(nu);
        for (size_t u = 0; u < nu; u++)  /* z before the z fixup, as the interpreter's fog uses */
            s_rfog[u] = ret_fog_at(s_rz[u], s_rclip[u * 4 + 3], fogp, fogsel, d.fogv[u]);
    }
    if (own_idx) draw_idx = s_ridx.data();
    if (use_win && s_batch_on && opaque_now(d.prg)) {
        batch_add(d, draw_idx, nout, nu, fog_rgb, (int)(cull_mode & (uint32_t)G_CULL_BOTH));
        s_ret_win++;
        s_ret_tris += nout / 3;
        s_frame.tris += nout / 3;
        s_ret_draws++;
        s_frame.draws++;
        s_frame.verts += nu;
        s_t_plan += now_us() - t0;
        return;
    }
    if (!opaque_now(d.prg)) batch_flush();
    /* Fog, per draw (packed draws): none where the draw's fog amount is nil everywhere (the
     * driver's fast path); else as a texture stage after the combiner's (MP_FOGUNIT), a ramp
     * texture's alpha sampled at the fog amount, where the draw is small on screen for its
     * vertices; else by the coordinate. The driver sends fog by the coordinate down its exact
     * path (binary64, a 240-byte vertex an element: ~1.7 us of its thread a vertex here), while
     * the second texture unit costs the GPU's fill every pixel (stage 37's foliage). MP_FOGK: the
     * window-box pixels a vertex may cost before the coordinate wins. */
    const int fu = d.plan.nunits;
    const bool fu_ok = packed && d.fog && fogunit_live() && fu < 2;
    int fogmode = d.fog ? 1 : 0; /* 0 none, 1 by the coordinate, 2 a texture stage */
    const char* base = (const char*)d.iv.data();
    win_mode(use_win);
    if (packed && s_persist_on) {
        /* MP_PERSIST (on unless =0): the draw's packed vertices live in the descriptor. Colour and
         * texture coordinates are written once (again when ret_patch changes the colours or the
         * draw reads other tiles); each frame writes only the window positions and the fog. The
         * triangles keep the build's vertex numbers, so there is no index rewrite; the driver
         * copies the span of vertices the kept triangles use. */
        int tsel[2];
        for (int u = 0; u < 2; u++) {
            const int t = u < d.plan.nunits ? d.plan.unit_tex[u] : -1;
            tsel[u] = (t >= 0 && d.has_tc[t]) ? t : -1;
        }
        const RetVtx* iv = d.iv.data();
        const float* wp = s_rwin.data();
        const bool fog = d.fog;
        const bool compact = s_compact_on && !fog && tsel[1] < 0 && !fu_ok;
        const int key = compact ? (1 | ((tsel[0] + 1) << 4))
                                : (2 | ((tsel[0] + 1) << 4) | ((tsel[1] + 1) << 8) | ((fu_ok ? 1 : 0) << 12) | (fu << 13));
        const bool refill = d.tpl_key != key || d.tpl_ver != d.iv_ver;
        if (refill) { d.tpl_key = key; d.tpl_ver = d.iv_ver; s_persist_fills++; }
        float gmax = 0.0f, bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
        const char* pb;
        if (compact) {
            if (refill) {
                d.tpls.resize(nu);
                const int t0 = tsel[0];
                for (size_t u = 0; u < nu; u++) {
                    DrawVtxS& o = d.tpls[u];
                    memcpy(o.rgba, iv[u].rgba, 4);
                    if (t0 >= 0) { o.t[0] = iv[u].t[t0][0]; o.t[1] = iv[u].t[t0][1]; }
                    else { o.t[0] = o.t[1] = 0.0f; }
                }
            }
            DrawVtxS* ps = d.tpls.data();
            for (size_t u = 0; u < nu; u++) memcpy(&ps[u].x, wp + u * 4, 4 * sizeof(float));
            pb = (const char*)ps;
        } else {
            if (refill) {
                d.tpl.resize(nu);
                for (size_t u = 0; u < nu; u++) {
                    DrawVtx& o = d.tpl[u];
                    memcpy(o.rgba, iv[u].rgba, 4);
                    o.fog = 0.0f;
                    for (int k = 0; k < 2; k++) {
                        if (tsel[k] >= 0) { o.t[k][0] = iv[u].t[tsel[k]][0]; o.t[k][1] = iv[u].t[tsel[k]][1]; }
                        else { o.t[k][0] = o.t[k][1] = 0.0f; }
                    }
                    if (fu_ok) o.t[fu][1] = 0.5f;
                }
            }
            DrawVtx* pv = d.tpl.data();
            if (!fog) {
                for (size_t u = 0; u < nu; u++) memcpy(&pv[u].x, wp + u * 4, 4 * sizeof(float));
            } else {
                const bool fogfast = fogsel[0] == 1.0f && fogsel[1] == 0.0f && fogsel[2] == 0.0f && fogp[2] >= 1e-5f;
                const float fz0 = fogp[0], fz1 = fogp[1], fwc = fogp[2];
                const float fwi = fogfast ? 1.0f / fwc : 0.0f;
                const float vx0 = (float)s_vp[0], vx1 = (float)(s_vp[0] + s_vp[2]);
                const float vy0 = (float)s_vp[1], vy1 = (float)(s_vp[1] + s_vp[3]);
                const float* rz = s_rz.data();
                const float* rc = s_rclip.data();
                for (size_t u = 0; u < nu; u++) {
                    DrawVtx& o = pv[u];
                    memcpy(&o.x, wp + u * 4, 4 * sizeof(float));
                    float g;
                    if (fogfast) {
                        const float w = rc[u * 4 + 3];
                        const float iwf = w > fwc ? wp[u * 4 + 3] : fwi + (w < -fwc ? 31767.0f : 0.0f);
                        g = rz[u] * iwf * fz0 + fz1;
                        g = g < 0.0f ? 0.0f : (g > 1.0f ? 1.0f : g);
                    } else {
                        g = ret_fog_at(rz[u], rc[u * 4 + 3], fogp, fogsel, d.fogv[u]);
                    }
                    o.fog = g;
                    gmax = g > gmax ? g : gmax;
                    if (fu_ok) {
                        o.t[fu][0] = g;
                        const float x = o.x < vx0 ? vx0 : (o.x > vx1 ? vx1 : o.x);
                        const float y = o.y < vy0 ? vy0 : (o.y > vy1 ? vy1 : o.y);
                        bx0 = x < bx0 ? x : bx0; bx1 = x > bx1 ? x : bx1;
                        by0 = y < by0 ? y : by0; by1 = y > by1 ? y : by1;
                    }
                }
            }
            pb = (const char*)pv;
        }
        if (d.fog) {
            if (gmax < 0.5f / 255.0f) fogmode = 0;
            else if (fu_ok && (bx1 - bx0) * (by1 - by0) <= (float)nu * s_fog_k) fogmode = 2;
        }
        s_ret_packed++;
        s_pack_verts += nu;
        s_ret_win++;
        s_pack_persist++;
        if (compact) {
            cs_vertex(4, sizeof(DrawVtxS), pb);
            cs_color(sizeof(DrawVtxS), pb + offsetof(DrawVtxS, rgba));
            cs_tex(0, 2, sizeof(DrawVtxS), tsel[0] >= 0 ? pb + offsetof(DrawVtxS, t) : nullptr);
            cs_tex(1, 2, sizeof(DrawVtxS), nullptr);
            s_pack_compact++;
        } else {
            cs_vertex(4, sizeof(DrawVtx), pb);
            cs_color(sizeof(DrawVtx), pb + offsetof(DrawVtx, rgba));
            for (int u = 0; u < 2; u++)
                cs_tex(u, 2, sizeof(DrawVtx), (tsel[u] >= 0 || (fogmode == 2 && u == fu)) ? pb + offsetof(DrawVtx, t) + (size_t)u * 2 * sizeof(float) : nullptr);
            s_pv_fogbase = pb + offsetof(DrawVtx, fog);
        }
        if (own_idx) draw_idx = s_ridx.data();
        own_idx = false;
    } else if (packed) {
        /* the kept triangles' vertices, once each, in the order first used */
        if (s_pstamp.size() < nu) { s_pstamp.resize(nu, 0); s_pmap.resize(nu); }
        if (++s_pgen == 0) { std::fill(s_pstamp.begin(), s_pstamp.end(), 0u); s_pgen = 1; }
        if (s_pv.size() < nu) s_pv.resize(nu);
        if (s_pidx.size() < nout) s_pidx.resize(nout);
        int tsel[2];
        for (int u = 0; u < 2; u++) {
            const int t = u < d.plan.nunits ? d.plan.unit_tex[u] : -1;
            tsel[u] = (t >= 0 && d.has_tc[t]) ? t : -1;
        }
        const RetVtx* iv = d.iv.data();
        const float* wp = s_rwin.data();
        uint32_t* stamp = s_pstamp.data();
        uint16_t* pmap = s_pmap.data();
        DrawVtx* pv = s_pv.data();
        uint16_t* pi = s_pidx.data();
        const uint32_t gen = s_pgen;
        const bool fog = d.fog;
        uint32_t np = 0;
        float gmax = 0.0f, bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
        /* A whole draw inside the frustum keeps every triangle, and the build numbered its
         * vertices in the order its triangles first use them: the packed array is the vertices
         * in order and the triangles keep the build's indices (no stamps, no index rewrite). */
        const bool seq = R.boxin && draw_idx == d.idx.data() && nout == (uint32_t)d.idx.size();
        const uint32_t nloop = seq ? (uint32_t)nu : nout;
        /* MP_COMPACT: no fog and one unit: the 28-byte form */
        const bool compact = s_compact_on && !fog && tsel[1] < 0 && !fu_ok;
        if (compact) {
            if (s_pvs.size() < nu) s_pvs.resize(nu);
            DrawVtxS* ps = s_pvs.data();
            const int t0 = tsel[0];
            for (uint32_t i = 0; i < nloop; i++) {
                const uint16_t v = seq ? (uint16_t)i : draw_idx[i];
                if (seq || stamp[v] != gen) {
                    if (!seq) { stamp[v] = gen; pmap[v] = (uint16_t)np; }
                    DrawVtxS& o = ps[np++];
                    memcpy(&o.x, wp + (size_t)v * 4, 4 * sizeof(float));
                    memcpy(o.rgba, iv[v].rgba, 4);
                    if (t0 >= 0) { o.t[0] = iv[v].t[t0][0]; o.t[1] = iv[v].t[t0][1]; }
                }
                if (!seq) pi[i] = pmap[v];
            }
        } else {
        /* the computed fog alone (fogsel 1, 0, 0), w past the clamp: its 1/w is the window
         * vertex's, no divide */
        const bool fogfast = fog && fogsel[0] == 1.0f && fogsel[1] == 0.0f && fogsel[2] == 0.0f && fogp[2] >= 1e-5f;
        const float fz0 = fogp[0], fz1 = fogp[1], fwc = fogp[2];
        const float fwi = fogfast ? 1.0f / fwc : 0.0f;
        for (uint32_t i = 0; i < nloop; i++) {
            const uint16_t v = seq ? (uint16_t)i : draw_idx[i];
            if (seq || stamp[v] != gen) {
                if (!seq) { stamp[v] = gen; pmap[v] = (uint16_t)np; }
                DrawVtx& o = pv[np++];
                memcpy(&o.x, wp + (size_t)v * 4, 4 * sizeof(float));
                memcpy(o.rgba, iv[v].rgba, 4);
                if (tsel[0] >= 0) { o.t[0][0] = iv[v].t[tsel[0]][0]; o.t[0][1] = iv[v].t[tsel[0]][1]; }
                if (tsel[1] >= 0) { o.t[1][0] = iv[v].t[tsel[1]][0]; o.t[1][1] = iv[v].t[tsel[1]][1]; }
                if (fogfast) {
                    const float w = s_rclip[(size_t)v * 4 + 3];
                    const float iwf = w > fwc ? wp[(size_t)v * 4 + 3] : fwi + (w < -fwc ? 31767.0f : 0.0f);
                    float g = s_rz[v] * iwf * fz0 + fz1;
                    o.fog = g < 0.0f ? 0.0f : (g > 1.0f ? 1.0f : g);
                } else {
                    o.fog = fog ? ret_fog_at(s_rz[v], s_rclip[(size_t)v * 4 + 3], fogp, fogsel, d.fogv[v]) : 0.0f;
                }
                if (fu_ok) {
                    o.t[fu][0] = o.fog; o.t[fu][1] = 0.5f;
                    gmax = o.fog > gmax ? o.fog : gmax;
                    bx0 = o.x < bx0 ? o.x : bx0; bx1 = o.x > bx1 ? o.x : bx1;
                    by0 = o.y < by0 ? o.y : by0; by1 = o.y > by1 ? o.y : by1;
                } else if (fog) {
                    gmax = o.fog > gmax ? o.fog : gmax;
                }
            }
            if (!seq) pi[i] = pmap[v];
        }
        }
        if (d.fog) {
            if (gmax < 0.5f / 255.0f) fogmode = 0;
            else if (fu_ok && (bx1 - bx0) * (by1 - by0) <= (float)np * s_fog_k) fogmode = 2;
        }
        s_ret_packed++;
        s_pack_verts += np;
        s_ret_win++;
        if (compact) {
            const char* pb = (const char*)s_pvs.data();
            cs_vertex(4, sizeof(DrawVtxS), pb);
            cs_color(sizeof(DrawVtxS), pb + offsetof(DrawVtxS, rgba));
            cs_tex(0, 2, sizeof(DrawVtxS), tsel[0] >= 0 ? pb + offsetof(DrawVtxS, t) : nullptr);
            cs_tex(1, 2, sizeof(DrawVtxS), nullptr);
            s_pack_compact++;
        } else {
        const char* pb = (const char*)pv;
        cs_vertex(4, sizeof(DrawVtx), pb);
        cs_color(sizeof(DrawVtx), pb + offsetof(DrawVtx, rgba));
        for (int u = 0; u < 2; u++)
            cs_tex(u, 2, sizeof(DrawVtx), (tsel[u] >= 0 || (fogmode == 2 && u == fu)) ? pb + offsetof(DrawVtx, t) + (size_t)u * 2 * sizeof(float) : nullptr);
        }
        if (seq) s_pack_seq++;
        s_pv_fogbase = (const char*)s_pv.data() + offsetof(DrawVtx, fog);
        draw_idx = seq ? d.idx.data() : pi;
        own_idx = false;
    } else {
    if (use_win) { cs_vertex(4, 0, s_rwin.data()); s_ret_win++; }
    else if (cpu_xf) cs_vertex(4, 0, s_rcv.data());
    else cs_vertex(3, sizeof(RetVtx), base);
    cs_color(sizeof(RetVtx), base + offsetof(RetVtx, rgba));
    for (int u = 0; u < 2; u++) {
        const int t = u < d.plan.nunits ? d.plan.unit_tex[u] : -1;
        cs_tex(u, 2, sizeof(RetVtx), (t >= 0 && d.has_tc[t]) ? base + offsetof(RetVtx, t) + (size_t)t * 2 * sizeof(float) : nullptr);
    }
    }
    if (fogmode == 2) {
        mpcc::DrawPlan fp = d.plan;
        fp.nunits = fu + 1;
        fp.unit_tex[fu] = -2;
        const uint8_t prev = fu ? mpcc::SRC_PREVIOUS : mpcc::SRC_PRIMARY;
        fp.rgb[fu] = mpcc::Stage{ mpcc::FN_INTERPOLATE, { mpcc::SRC_CONSTANT, prev, mpcc::SRC_TEXTURE },
                                  { mpcc::OP_COLOR, mpcc::OP_COLOR, mpcc::OP_ALPHA } };
        fp.alpha[fu] = mpcc::Stage{ mpcc::FN_REPLACE, { prev, 0, 0 }, { mpcc::OP_ALPHA, 0, 0 } };
        fp.konst[fu][0] = fog_rgb[0]; fp.konst[fu][1] = fog_rgb[1]; fp.konst[fu][2] = fog_rgb[2]; fp.konst[fu][3] = 1.0f;
        apply_draw_state(d.prg, fp);
        s_fogunit_draws++;
    } else {
        apply_draw_state(d.prg, d.plan);
        if (d.fog && fogmode == 0) s_fog_nil_draws++;
        if (fogmode == 1) s_fog_coord_draws++;
    }
    const bool fog = fogmode == 1;
    if (fog != s_fog_on) {
        if (fog) { glEnable(GL_FOG); glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT); }
        else { glDisable(GL_FOG); glDisableClientState(GL_FOG_COORDINATE_ARRAY_EXT); }
        s_fog_on = fog;
    }
    if (fog) {
        if (fog_rgb[0] != s_fog_rgb[0] || fog_rgb[1] != s_fog_rgb[1] || fog_rgb[2] != s_fog_rgb[2]) {
            GLfloat c[4] = { fog_rgb[0], fog_rgb[1], fog_rgb[2], 1.0f };
            glFogfv(GL_FOG_COLOR, c);
            s_fog_rgb[0] = fog_rgb[0]; s_fog_rgb[1] = fog_rgb[1]; s_fog_rgb[2] = fog_rgb[2];
        }
        if (packed) cs_fog(sizeof(DrawVtx), s_pv_fogbase);
        else cs_fog(0, s_rfog.data());
    }
    /* the row-vector matrix's memory order is GL's column-major order of the transposed
     * (column-vector) matrix */
    if (use_win) {
        /* no matrices apply to window vertices */
    } else if (cpu_xf) {
        if (s_mv_custom) { glLoadIdentity(); s_mv_custom = false; }
    } else {
        glLoadMatrixf(mf);
        s_mv_custom = true;
    }
    set_cull((int)(cull_mode & (uint32_t)G_CULL_BOTH));
    const unsigned long long t1 = now_us();
    s_t_plan += t1 - t0;
    if (own_idx) draw_idx = s_ridx.data();
    glDrawElements(GL_TRIANGLES, (GLsizei)nout, GL_UNSIGNED_SHORT, draw_idx);
    s_gl_calls++;
    s_ret_tris += nout / 3;
    s_frame.tris += nout / 3;
    s_t_gl += now_us() - t1;
    s_ret_draws++;
    s_frame.draws++;
    s_frame.verts += nu;
}

static void pnd_retained_draw(int desc, const float mvp[16], const float fixup[4], const float fogp[4],
                              const float fogsel[4], const float fog_rgb[3], uint32_t cull_mode,
                              const float* lights, const float* prim_env, const float* decal) {
    ret_draw(desc, nullptr, 0, mvp, fixup, fogp, fogsel, fog_rgb, cull_mode, prim_env, lights, decal);
}

static void pnd_retained_draw_indexed(int desc, const uint16_t* idx, uint32_t n, const float mvp[16],
                                      const float fixup[4], const float fogp[4], const float fogsel[4],
                                      const float fog_rgb[3], uint32_t cull_mode, const float* lights,
                                      const float* prim_env, const float* decal) {
    if (idx == nullptr || n < 3) return;
    ret_draw(desc, idx, n - n % 3u, mvp, fixup, fogp, fogsel, fog_rgb, cull_mode, prim_env, lights, decal);
}

/* Sky / water (SHADER_OPT_GE_SKY_PIXDIV) arrive screen-linear at w = 1, and the draw below turns
 * their per-pixel divide into the perspective-correct interpolation (w = 1/q). That is exact for
 * the texture but weights the colours by q too: a cloud colour fading to the sky's toward the
 * horizon kept its full strength there. Each such triangle is first cut into an n x n grid (every
 * attribute is screen-linear here, so the cut is exact), which bounds the colour's error to one
 * cell. MP_SKYSUB=<n> (default 6; 1 = off). */
static int s_sky_sub = -1;
static std::vector<float> s_sky_buf;
static size_t sky_subdivide(const float* buf, size_t stride, size_t ntris, int n) {
    const size_t per = (size_t)n * n;
    s_sky_buf.resize(ntris * per * 3 * stride);
    float* o = s_sky_buf.data();
    auto put = [&](const float* a, const float* b, const float* c, float i, float j) {
        /* the point (i, j) / n of the triangle a, b, c (barycentric along a->b and a->c) */
        const float u = i / (float)n, v = j / (float)n, w0 = 1.0f - u - v;
        for (size_t k = 0; k < stride; k++) *o++ = a[k] * w0 + b[k] * u + c[k] * v;
    };
    for (size_t t = 0; t < ntris; t++) {
        const float* a = buf + (t * 3) * stride;
        const float* b = a + stride;
        const float* c = b + stride;
        for (int i = 0; i < n; i++)
            for (int j = 0; j < n - i; j++) {
                put(a, b, c, (float)i, (float)j); put(a, b, c, (float)(i + 1), (float)j); put(a, b, c, (float)i, (float)(j + 1));
                if (j < n - i - 1) {
                    put(a, b, c, (float)(i + 1), (float)j); put(a, b, c, (float)(i + 1), (float)(j + 1)); put(a, b, c, (float)i, (float)(j + 1));
                }
            }
    }
    return (size_t)(o - s_sky_buf.data()) / (3 * stride);
}

static void pnd_draw_triangles(float buf[], size_t buf_len, size_t ntris) {
    ShaderProgram* prg = s_prg;
    if (prg == nullptr || ntris == 0) return;
    const uint32_t* vid_live = mp_vid_live;
    if (prg->skyq_off >= 0) {
        if (s_sky_sub < 0) { const char* e = getenv("MP_SKYSUB"); s_sky_sub = e ? atoi(e) : 6; if (s_sky_sub < 1) s_sky_sub = 1; if (s_sky_sub > 16) s_sky_sub = 16; }
        const size_t st = (size_t)prg->num_floats;
        bool flat_w = s_sky_sub > 1 && st * ntris * 3 <= buf_len;
        for (size_t v = 0; v < ntris * 3 && flat_w; v++) flat_w = buf[v * st + 3] == buf[3];
        if (flat_w) {
            ntris = sky_subdivide(buf, st, ntris, s_sky_sub);
            buf = s_sky_buf.data();
            buf_len = ntris * 3 * st;
            vid_live = nullptr;
        }
    }
    if (!opaque_now(prg)) batch_flush(); /* deferred opaque room draws go first */
    const size_t nidx = ntris * 3;
    const size_t stride = (size_t)prg->num_floats;
    if (stride * nidx > buf_len) return;
    interp_state();

    const unsigned long long t0 = now_us();
    /* fast3d hands over three full vertices a triangle. Equal ones are merged into one
     * indexed vertex: the planner, the colour pass and the driver's vertex work then run once
     * per corner shared by the mesh rather than once per triangle corner. */
    const size_t nv = dedup_vertices(buf, stride, nidx, vid_live);
    buf = s_vu.data();
    if (s_primary.size() < nv * 4) s_primary.resize(nv * 4);
    /* both texture slots showing the same image the same way: texel 1 is texel 0 (fast3d's
     * non-detail LOD draws bind one tile to both, and lerp(T0, T1, f) is then T0 exactly) */
    bool same_tex = false;
    if (prg->tex_off[0] >= 0 && prg->tex_off[1] >= 0 && tile_gl(0) == tile_gl(1) &&
        s_tile_cms[0] == s_tile_cms[1] && s_tile_cmt[0] == s_tile_cmt[1] && s_tile_linear[0] == s_tile_linear[1]) {
        same_tex = true;
        const int o0 = prg->tex_off[0], o1 = prg->tex_off[1];
        for (size_t v = 0; v < nv && same_tex; v++) {
            const float* p = buf + v * stride;
            if (fabsf(p[o0] - p[o1]) > 1e-5f || fabsf(p[o0 + 1] - p[o1 + 1]) > 1e-5f) same_tex = false;
        }
    }
    mpcc::DrawPlan plan;
    /* mpbuild: the combiner planner reads only each vertex's combiner inputs, and its stage choice
     * depends on which input values occur, not on how often (outside approximation). 2D text (a
     * glyph and its outline copies), flat sprites and smoke carry a few distinct input sets over
     * many vertices: plan one vertex of each set and give every vertex its set's colour. An
     * approximated plan (it weighs the vertices) is redone over all of them. MP_CCUNI=0 turns
     * this off. */
    static int s_uni_on = -1;
    if (s_uni_on < 0) { const char* e = getenv("MP_CCUNI"); s_uni_on = !(e && e[0] == '0'); }
    bool planned = false;
    if (s_uni_on && nv > 2) {
        enum { MAXU = 8 };
        const size_t in_n = (size_t)prg->f.num_inputs * (prg->f.opt_alpha ? 4 : 3);
        const float* in0 = buf + prg->input_off;
        size_t rep[MAXU];
        size_t nu = 0;
        if (s_uni_of.size() < nv) s_uni_of.resize(nv);
        bool ok = true;
        for (size_t v = 0; v < nv && ok; v++) {
            const float* a = in0 + v * stride;
            size_t k = 0;
            while (k < nu && memcmp(a, in0 + rep[k] * stride, in_n * sizeof(float)) != 0) k++;
            if (k == nu) {
                if (nu == MAXU) { ok = false; break; }
                rep[nu++] = v;
            }
            s_uni_of[v] = (uint8_t)k;
        }
        if (ok && nu * 2 <= nv) {
            /* the same program, texture sharing and input sets as an earlier draw (the HUD's
             * glyphs, frame after frame): its plan again, without the planner */
            uint8_t col[MAXU * 4];
            const size_t kn = nu * in_n;
            uint64_t h = (uint64_t)(uintptr_t)prg * 0x9E3779B97F4A7C15ull ^ ((uint64_t)nu << 1) ^ (same_tex ? 1u : 0u);
            float key[PCACHE_KEY];
            if (kn <= PCACHE_KEY) {
                for (size_t k = 0; k < nu; k++) memcpy(&key[k * in_n], in0 + rep[k] * stride, in_n * sizeof(float));
                const uint32_t* kw = (const uint32_t*)key;
                for (size_t i = 0; i < kn; i++) h = (h ^ kw[i]) * 0x100000001B3ull;
                PlanEnt& pe = s_pcache[h & (PCACHE_N - 1)];
                if (pe.h == h && pe.prg == prg && pe.nu == nu && pe.kn == kn && memcmp(pe.key, key, kn * sizeof(float)) == 0) {
                    plan = pe.plan;
                    memcpy(col, pe.col, nu * 4);
                    uint8_t* pc = s_primary.data(); /* byte pointer: s_primary has no 4-byte alignment (a uint32_t* let the compiler use alignment-faulting stores) */
                    for (size_t v = 0; v < nv; v++) memcpy(pc + v * 4, &col[s_uni_of[v] * 4], 4);
                    planned = true;
                    s_pcache_hits++;
                }
            }
            if (!planned) {
            if (s_uni_buf.size() < nu * stride) s_uni_buf.resize(nu * stride);
            for (size_t k = 0; k < nu; k++) memcpy(&s_uni_buf[k * stride], buf + rep[k] * stride, stride * sizeof(float));
            mpcc::plan(prg->cc, s_uni_buf.data(), stride, (size_t)prg->input_off, nu, &plan, col, same_tex);
            if (!plan.approx && kn <= PCACHE_KEY) {
                PlanEnt& pe = s_pcache[h & (PCACHE_N - 1)];
                pe.h = h; pe.prg = prg; pe.nu = (uint8_t)nu; pe.kn = (uint16_t)kn;
                memcpy(pe.key, key, kn * sizeof(float));
                pe.plan = plan;
                memcpy(pe.col, col, nu * 4);
            }
            if (!plan.approx) {
                uint8_t* pc = s_primary.data(); /* byte pointer: s_primary has no 4-byte alignment (a uint32_t* let the compiler use alignment-faulting stores) */
                for (size_t v = 0; v < nv; v++) memcpy(pc + v * 4, &col[s_uni_of[v] * 4], 4);
                planned = true;
                s_uni_draws++;
            }
            }
        }
    }
    if (!planned) mpcc::plan(prg->cc, buf, stride, (size_t)prg->input_off, nv, &plan, s_primary.data(), same_tex);
    const unsigned long long t1 = now_us();
    s_t_plan += t1 - t0;
    if (plan.approx) s_frame.approx++;

    cvg_sel_fix(prg, plan, s_primary.data(), nv);
    const struct CCFeatures& f = prg->f;
    const int skyq = prg->skyq_off;
    bool compact = true;
    if (skyq >= 0)
        for (size_t v = 0; v < nv; v++)
            if (!(buf[v * stride + skyq] > 1e-20f)) { compact = false; break; }
    /* fog per draw as ret_draw chooses it: none, a texture stage, or by the coordinate */
    const bool fog_in = f.opt_fog && prg->fog_off >= 0 && s_have_fogcoord;
    const bool fu_ok = fog_in && compact && fogunit_live() && plan.nunits < 2;
    const int fu = plan.nunits;
    bool fogunit = false;
    bool fog = fog_in;

    /* what the driver copies and reads per vertex: position, colour, the units' coordinates and
     * the fog factor (40 bytes) rather than fast3d's whole stream (up to ~90) */
    /* Sky / water (SHADER_OPT_GE_SKY_PIXDIV) carry (u*q, v*q, q), screen-linear, at w = 1, for a
     * divide by q per pixel. The driver's projective-texture (exact) path draws them as streaks,
     * so the divide is moved into the perspective-correct interpolation instead: clip position
     * scaled by 1/q (same point on screen, w = 1/q) and texture coordinates u, v. Per pixel that
     * gives lerp(u*q) / lerp(q), the RDP's S/W walk, on the fast path. */
    if (compact) {
        if (s_dv.size() < nv) s_dv.resize(nv);
        int tsrc[2] = { -1, -1 };
        for (int u = 0; u < 2 && u < plan.nunits; u++)
            if (plan.unit_tex[u] >= 0) tsrc[u] = prg->tex_off[plan.unit_tex[u]];
        const int fo = fog_in ? prg->fog_off + 3 : -1;
        const uint32_t* pc = (const uint32_t*)s_primary.data();
        float gmax = 0.0f, bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
        bool behind = false;
        for (size_t v = 0; v < nv; v++) {
            const float* s = buf + v * stride;
            DrawVtx& o = s_dv[v];
            o.x = s[0]; o.y = s[1]; o.z = s[2]; o.w = s[3];
            if (skyq >= 0) {
                const float iq = 1.0f / s[skyq];
                o.x *= iq; o.y *= iq; o.z *= iq; o.w *= iq;
                memcpy(o.rgba, &pc[v], 4);
                o.fog = fo >= 0 ? s[fo] : 0.0f;
                if (tsrc[0] >= 0) { o.t[0][0] = s[tsrc[0]] * iq; o.t[0][1] = s[tsrc[0] + 1] * iq; }
                if (tsrc[1] >= 0) { o.t[1][0] = s[tsrc[1]] * iq; o.t[1][1] = s[tsrc[1] + 1] * iq; }
                if (fu_ok) { o.t[fu][0] = o.fog; o.t[fu][1] = 0.5f; gmax = o.fog > gmax ? o.fog : gmax; behind = true; }
                continue;
            }
            memcpy(o.rgba, &pc[v], 4);
            o.fog = fo >= 0 ? s[fo] : 0.0f;
            if (tsrc[0] >= 0) { o.t[0][0] = s[tsrc[0]]; o.t[0][1] = s[tsrc[0] + 1]; }
            if (tsrc[1] >= 0) { o.t[1][0] = s[tsrc[1]]; o.t[1][1] = s[tsrc[1] + 1]; }
            if (fu_ok) {
                o.t[fu][0] = o.fog; o.t[fu][1] = 0.5f;
                gmax = o.fog > gmax ? o.fog : gmax;
                if (o.w > 1e-5f) {
                    const float iw = 1.0f / o.w, sx = o.x * iw, sy = o.y * iw;
                    bx0 = sx < bx0 ? sx : bx0; bx1 = sx > bx1 ? sx : bx1;
                    by0 = sy < by0 ? sy : by0; by1 = sy > by1 ? sy : by1;
                } else {
                    behind = true;
                }
            } else if (fog_in) {
                gmax = o.fog > gmax ? o.fog : gmax;
            }
        }
        if (fog_in) {
            /* the box in pixels: NDC halves times the viewport's */
            const float area = (bx1 - bx0) * (by1 - by0) * 0.25f * (float)s_vp[2] * (float)s_vp[3];
            if (gmax < 0.5f / 255.0f) { fog = false; s_fog_nil_draws++; }
            else if (fu_ok && !behind && area <= (float)nv * s_fog_k) { fog = false; fogunit = true; }
        }
        const char* base = (const char*)s_dv.data();
        cs_vertex(4, sizeof(DrawVtx), base);
        cs_color(sizeof(DrawVtx), base + offsetof(DrawVtx, rgba));
        for (int u = 0; u < 2; u++)
            cs_tex(u, 2, sizeof(DrawVtx), (tsrc[u] >= 0 || (fogunit && u == fu)) ? base + offsetof(DrawVtx, t) + (size_t)u * 2 * sizeof(float) : nullptr);
    } else {
    cs_vertex(4, (GLsizei)(stride * sizeof(float)), buf);
    cs_color(0, s_primary.data());
    for (int u = 0; u < 2; u++) {
        const int t = u < plan.nunits ? plan.unit_tex[u] : -1;
        if (t >= 0 && prg->tex_off[t] >= 0) {
            if (prg->skyq_off >= 0) {
                /* sky/water: (u*q, v*q) with q, a projective texture coordinate */
                std::vector<float>& tc = s_tc4[u];
                if (tc.size() < nv * 4) tc.resize(nv * 4);
                for (size_t v = 0; v < nv; v++) {
                    const float* s = buf + v * stride;
                    tc[v * 4 + 0] = s[prg->tex_off[t]];
                    tc[v * 4 + 1] = s[prg->tex_off[t] + 1];
                    tc[v * 4 + 2] = 0.0f;
                    tc[v * 4 + 3] = s[prg->skyq_off];
                }
                cs_tex(u, 4, 0, tc.data());
            } else {
                cs_tex(u, 2, (GLsizei)(stride * sizeof(float)), buf + prg->tex_off[t]);
            }
        } else {
            cs_tex(u, 0, 0, nullptr);
        }
    }
    }
    if (fogunit) {
        const float* fc = buf + prg->fog_off;
        const uint8_t prev = fu ? mpcc::SRC_PREVIOUS : mpcc::SRC_PRIMARY;
        plan.nunits = fu + 1;
        plan.unit_tex[fu] = -2;
        plan.rgb[fu] = mpcc::Stage{ mpcc::FN_INTERPOLATE, { mpcc::SRC_CONSTANT, prev, mpcc::SRC_TEXTURE },
                                    { mpcc::OP_COLOR, mpcc::OP_COLOR, mpcc::OP_ALPHA } };
        plan.alpha[fu] = mpcc::Stage{ mpcc::FN_REPLACE, { prev, 0, 0 }, { mpcc::OP_ALPHA, 0, 0 } };
        plan.konst[fu][0] = fc[0]; plan.konst[fu][1] = fc[1]; plan.konst[fu][2] = fc[2]; plan.konst[fu][3] = 1.0f;
        s_fogunit_draws++;
    } else if (fog) {
        s_fog_coord_draws++;
    }
    apply_draw_state(prg, plan);
    if (fog != s_fog_on) {
        if (fog) { glEnable(GL_FOG); glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT); }
        else { glDisable(GL_FOG); glDisableClientState(GL_FOG_COORDINATE_ARRAY_EXT); }
        s_fog_on = fog;
    }
    if (fog) {
        const float* fc = buf + prg->fog_off;
        if (fc[0] != s_fog_rgb[0] || fc[1] != s_fog_rgb[1] || fc[2] != s_fog_rgb[2]) {
            GLfloat c[4] = { fc[0], fc[1], fc[2], 1.0f };
            glFogfv(GL_FOG_COLOR, c);
            s_fog_rgb[0] = fc[0]; s_fog_rgb[1] = fc[1]; s_fog_rgb[2] = fc[2];
        }
        if (compact) cs_fog(sizeof(DrawVtx), (const char*)s_dv.data() + offsetof(DrawVtx, fog));
        else cs_fog((GLsizei)(stride * sizeof(float)), buf + prg->fog_off + 3);
    }
    win_mode(false);
    glDrawElements(GL_TRIANGLES, (GLsizei)nidx, GL_UNSIGNED_SHORT, s_idx.data());
    s_gl_calls++;
    s_t_gl += now_us() - t1;
    s_frame.verts += nv;
    s_frame.draws++;
    s_frame.tris += ntris;
}

static void load_procs(void) {
    p_glActiveTexture = (PFN_ActiveTexture)gl_proc("glActiveTexture");
    if (!p_glActiveTexture) p_glActiveTexture = (PFN_ActiveTexture)gl_proc("glActiveTextureARB");
    p_glClientActiveTexture = (PFN_ActiveTexture)gl_proc("glClientActiveTexture");
    if (!p_glClientActiveTexture) p_glClientActiveTexture = (PFN_ActiveTexture)gl_proc("glClientActiveTextureARB");
    p_glFogCoordPointer = (PFN_FogCoordPointer)gl_proc("glFogCoordPointerEXT");
    if (!p_glFogCoordPointer) p_glFogCoordPointer = (PFN_FogCoordPointer)gl_proc("glFogCoordPointer");
    p_glGenFramebuffers = (PFN_GenFramebuffers)gl_proc("glGenFramebuffersEXT");
    p_glBindFramebuffer = (PFN_BindFramebuffer)gl_proc("glBindFramebufferEXT");
    p_glFramebufferTexture2D = (PFN_FramebufferTexture2D)gl_proc("glFramebufferTexture2DEXT");
    p_glGenRenderbuffers = (PFN_GenRenderbuffers)gl_proc("glGenRenderbuffersEXT");
    p_glBindRenderbuffer = (PFN_BindRenderbuffer)gl_proc("glBindRenderbufferEXT");
    p_glRenderbufferStorage = (PFN_RenderbufferStorage)gl_proc("glRenderbufferStorageEXT");
    p_glFramebufferRenderbuffer = (PFN_FramebufferRenderbuffer)gl_proc("glFramebufferRenderbufferEXT");
    p_glCheckFramebufferStatus = (PFN_CheckFramebufferStatus)gl_proc("glCheckFramebufferStatusEXT");
    p_glBlitFramebuffer = (PFN_BlitFramebuffer)gl_proc("glBlitFramebufferEXT");
    const char* ext = (const char*)glGetString(GL_EXTENSIONS);
    s_have_fbo = ext && strstr(ext, "GL_EXT_framebuffer_object") && p_glGenFramebuffers && p_glBindFramebuffer;
    s_have_fogcoord = ext && strstr(ext, "GL_EXT_fog_coord") && p_glFogCoordPointer;
    {
        const char* wvenv = getenv("MP_WINVERT");
        s_have_win = !(wvenv && wvenv[0] == '0');
        if (s_have_win) { /* Pinedra's own switch: another GL (the x64 build's) refuses the enum */
            while (glGetError() != GL_NO_ERROR) {}
            glEnable(GL_WINDOW_VERTICES_PND);
            const bool took = glGetError() == GL_NO_ERROR;
            glDisable(GL_WINDOW_VERTICES_PND);
            if (!took) s_have_win = false;
        }
        fprintf(stderr, "mp-gfx: window-vertex path %s\n", s_have_win ? "on (MP_WINVERT=0 turns it off)" : "off");
        const char* benv = getenv("MP_BATCH");
        /* off by default: on stage 35 it gained ~2 fps unordered and lost ~3 with the order checks */
        s_batch_on = s_have_win && (benv && benv[0] == '1');
        const char* boenv = getenv("MP_BATCH_ORDER");
        s_batch_order = !(boenv && boenv[0] == '0');
        fprintf(stderr, "mp-gfx: draw merging %s, order checks %s\n", s_batch_on ? "on (MP_BATCH=1)" : "off (MP_BATCH=1 turns it on)",
                s_batch_order ? "on (MP_BATCH_ORDER=0 turns them off)" : "off");
        const char* penv = getenv("MP_PACK");
        s_pack_on = !(penv && penv[0] == '0');
        const char* kenv = getenv("MP_COMPACT");
        s_compact_on = !(kenv && kenv[0] == '0');
        fprintf(stderr, "mp-gfx: packed draws without fog in 28-byte vertices: %s\n", s_compact_on ? "on (MP_COMPACT=0 turns it off)" : "off");
        const char* cenv = getenv("MP_CSCACHE");
        s_cs_cache = !(cenv && cenv[0] == '0');
#if defined(__ARM_NEON) && defined(__arm__)
        const char* nenv = getenv("MP_NEON");
        s_neon_on = !(nenv && nenv[0] == '0');
        fprintf(stderr, "mp-gfx: NEON vertex pass %s (MP_NEON=0 turns it off)\n", s_neon_on ? "on" : "off");
#endif
        const char* psenv = getenv("MP_PERSIST");
        s_persist_on = psenv && psenv[0] == '1';
        fprintf(stderr, "mp-gfx: persistent packed vertices %s (MP_PERSIST=1 turns it on)\n", s_persist_on ? "on" : "off");
        const char* mnenv = getenv("MP_MULTINEON");
        s_multi_neon = !(mnenv && mnenv[0] == '0');
        fprintf(stderr, "mp-gfx: NEON pass for model parts %s (MP_MULTINEON=0 turns it off)\n", s_multi_neon ? "on" : "off");
        const char* rjenv = getenv("MP_RETMT");
        s_rj_on = rjenv && rjenv[0] == '1';
        const char* rjc = getenv("MP_RETMT_CORE");
        if (rjc) s_rj_core = atoi(rjc);
        const char* rjs = getenv("MP_RETMT_SPIN");
        if (rjs) s_rj_spin_us = atoi(rjs);
        fprintf(stderr, "mp-gfx: room draws prepared on core %d too: %s (MP_RETMT=1 turns it on)\n", s_rj_core, s_rj_on ? "on" : "off");
        const char* fuenv = getenv("MP_FOGUNIT");
        s_fogunit_on = !(fuenv && fuenv[0] == '0');
        const char* fkenv = getenv("MP_FOGK");
        if (fkenv && *fkenv) s_fog_k = (float)atof(fkenv);
        {
            const char* sk = getenv("MP_FOGUNIT_SKIP");
            if (!sk) sk = "37"; /* stage 37: 50 fps with the stage, 53 without (b40, 2026-12-25) */
            for (const char* q = sk; *q;) {
                char* end;
                const long n = strtol(q, &end, 10);
                if (end == q) { q++; continue; }
                if (n >= 0 && n < 128) s_fogunit_skip[n >> 6] |= 1ull << (n & 63);
                q = end;
            }
            fprintf(stderr, "mp-gfx: fog as a texture stage %s (MP_FOGUNIT=0 turns it off), skipped on stages [%s] (MP_FOGUNIT_SKIP)\n",
                    s_fogunit_on ? "on" : "off", sk);
        }
        fprintf(stderr, "mp-gfx: packed window draws %s, client array cache %s\n", s_pack_on ? "on" : "off", s_cs_cache ? "on" : "off");
    }
}

static void stats_report(void) {
    const mpcc::Stats& c = mpcc::stats();
    fprintf(stderr, "mp-gfx: draws planned per distinct input set %llu, of them from the plan cache %llu\n", s_uni_draws + s_pcache_hits, s_pcache_hits);
    fprintf(stderr, "mp-gfx: totals draws=%llu tris=%llu env_changes=%llu uploads=%llu approx_draws=%llu notex=%llu twounit=%llu aliased=%llu retained_draws=%llu retained_tris=%llu refused=%llu culled=%llu boxin=%llu window=%llu gl_calls=%llu merged=%llu packed=%llu packed_verts=%llu fogunit=%llu fog_nil=%llu fog_coord=%llu batch_fogunit=%llu vid_draws=%llu hash_draws=%llu rj_rooms=%llu rj_main=%llu rj_helper=%llu rj_miss=%llu\n",
            s_total.draws, s_total.tris, s_total.env_changes, s_total.uploads, c.approx_draws, c.notex_draws, c.two_unit_draws, c.aliased_draws,
            s_ret_draws, s_ret_tris, s_ret_refused, s_ret_culled, s_ret_boxin, s_ret_win, s_gl_calls, s_batch_merged, s_ret_packed, s_pack_verts, s_fogunit_draws, s_fog_nil_draws, s_fog_coord_draws, s_batch_fogunit, s_vid_draws, s_hash_draws, s_rj_rooms, s_rj_main, (unsigned long long)s_rj_helper.load(), s_rj_miss);
        fprintf(stderr, "mp-gfx: box across: -x %llu +x %llu -y %llu +y %llu near %llu w %llu | per-vertex (multi/decal) %llu | parts' NEON verts %llu, late clip %llu | persistent draws %llu fills %llu\n",
                s_box_bits[0], s_box_bits[1], s_box_bits[2], s_box_bits[3], s_box_bits[4], s_box_bits[5], s_box_multi, s_multi_neon_verts, s_multi_rcv_late, s_pack_persist, s_persist_fills);
        fprintf(stderr, "mp-gfx: sorted (indexed) draws %llu verts %llu tris %llu | distinct descriptors a frame %llu verts %llu\n", s_xr_draws, s_xr_verts, s_xr_tris, s_xr_distinct, s_xr_dverts);
        mpcc::census(stderr);
        fprintf(stderr, "mp-gfx: retained refusals: args %llu lit %llu sky %llu prim %llu env %llu primA %llu envA %llu lodrgb %llu loda %llu slot %llu\n",
                s_refuse_why[0], s_refuse_why[1], s_refuse_why[2], s_refuse_why[4], s_refuse_why[5], s_refuse_why[6],
                s_refuse_why[7], s_refuse_why[8], s_refuse_why[9], s_refuse_why[11]);
}

static void pnd_init(void) {
    gladLoadGLLoader(gl_proc); /* gfx_sdl2.cpp calls GL through glad's pointers */
    load_procs();
    GLint mt = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &mt);
    if (mt > 0) s_max_tex = mt;
    fprintf(stderr, "mp-gfx: %s / %s / %s; fbo %d, fog_coord %d, max texture %d\n",
            (const char*)glGetString(GL_VENDOR), (const char*)glGetString(GL_RENDERER),
            (const char*)glGetString(GL_VERSION), (int)s_have_fbo, (int)s_have_fogcoord, s_max_tex);

    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);
    glEnable(GL_SCISSOR_TEST);
    glShadeModel(GL_SMOOTH);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    /* no depth clamp on this GPU: squeeze clip z so geometry fast3d leaves past the far plane
     * (the RSP clamps rather than clips there) stays inside, as the GLSL backend does without
     * GL_DEPTH_CLAMP */
    glMatrixMode(GL_PROJECTION);
    const GLfloat m[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0.3f, 0, 0, 0, 0, 1 };
    glLoadMatrixf(m);
    glMatrixMode(GL_MODELVIEW);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glFogi(GL_FOG_MODE, GL_LINEAR);
    glFogf(GL_FOG_START, 0.0f);
    glFogf(GL_FOG_END, 1.0f);
    if (s_have_fogcoord) glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    glGenTextures(1, &s_white);
    act(0);
    glBindTexture(GL_TEXTURE_2D, s_white);
    const uint32_t px[4] = { 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu };
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    s_unit_bound[0] = s_white;
    {
        /* the fog ramp: texel i has alpha i, so a coordinate s samples a fog amount of about s */
        uint8_t ramp[256 * 4];
        for (int i = 0; i < 256; i++) { ramp[i * 4 + 0] = ramp[i * 4 + 1] = ramp[i * 4 + 2] = 255; ramp[i * 4 + 3] = (uint8_t)i; }
        glGenTextures(1, &s_fogtex);
        glBindTexture(GL_TEXTURE_2D, s_fogtex);
        /* stored as A8 (a byte a texel, the driver's FMT_A8) and sampled nearest: one byte read a
         * pixel rather than two 4-byte texels. The GPU shares the DDR with the CPU, and stage 37's
         * foliage overdraw made the RGBA8888 bilinear ramp slow the main thread by ~8%.
         * MP_FOGTEX=rgba / =linear bring back the old storage / filter, for comparison. */
        const char* fte = getenv("MP_FOGTEX");
        /* measured on stage 37 (b40): A8 nearest made no difference, so the default stays the
         * RGBA8888 linear ramp whose look was checked; MP_FOGTEX=a8 / =nearest pick the others */
        const bool ft_rgba = !(fte && strstr(fte, "a8"));
        const GLint ft_filt = fte && strstr(fte, "nearest") ? GL_NEAREST : GL_LINEAR;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, ft_filt);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, ft_filt);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (ft_rgba) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, ramp);
        } else {
            uint8_t a8[256];
            for (int i = 0; i < 256; i++) a8[i] = (uint8_t)i;
            glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, 256, 1, 0, GL_ALPHA, GL_UNSIGNED_BYTE, a8); /* unpack alignment is 1 (above) */
        }
        fprintf(stderr, "mp-gfx: fog ramp %s, %s (MP_FOGTEX=a8,nearest for the byte ramp)\n",
                ft_rgba ? "RGBA8888" : "A8", ft_filt == GL_LINEAR ? "linear" : "nearest");
        glBindTexture(GL_TEXTURE_2D, s_white);
    }

    s_fbs.clear();
    s_fbs.push_back(Fb{ 0, 0, 0, 640, 480, false, true }); /* 0: the window */
    s_cur_fb = 0;
    const char* e = getenv("MP_GFX_STATS");
    s_stats_on = (e && e[0] == '1');
    s_stats_on_early = s_stats_on;
    if (s_stats_on) atexit(stats_report);
}

static void pnd_on_resize(void) { batch_flush();}

static void pnd_start_frame(void) { batch_flush(); memset(&s_frame, 0, sizeof(s_frame)); }

static void pnd_end_frame(void) { batch_flush(); rj_drain();
    s_frame_no++;
    real_trim();
    s_total.draws += s_frame.draws;
    s_total.tris += s_frame.tris;
    s_total.env_changes += s_frame.env_changes;
    s_total.uploads += s_frame.uploads;
    s_total.approx += s_frame.approx;
    if (s_stats_on) {
        static unsigned frames;
        static unsigned long long d, t, ec, up, ap, vt;
        static unsigned long long tu, tp, tg, dd, gc;
        frames++;
        vt += s_frame.verts; d += s_frame.draws; t += s_frame.tris; ec += s_frame.env_changes; up += s_frame.uploads; ap += s_frame.approx;
        if (frames == 60 && !s_fd.empty()) {
            /* the census of one frame's retained draws: how many repeat a descriptor drawn earlier
             * in the frame, and how many could join the draw before them (same program, texture) */
            std::unordered_map<int, int> seen;
            unsigned rep = 0, cdesc = 0, cstate = 0, multi = 0, small = 0, maxrep = 0;
            for (size_t i = 0; i < s_fd.size(); i++) {
                const FDraw& f = s_fd[i];
                int& c = seen[f.desc];
                if (c > 0) rep++;
                c++;
                if ((unsigned)c > maxrep) maxrep = (unsigned)c;
                if (f.multi) multi++;
                if (f.nu <= 16) small++;
                if (i > 0) {
                    const FDraw& p = s_fd[i - 1];
                    if (p.desc == f.desc) cdesc++;
                    if (p.prg == f.prg && p.tex == f.tex) cstate++;
                }
            }
            std::unordered_map<unsigned long long, int> st;
            unsigned nop = 0, nfog = 0;
            for (const FDraw& f : s_fd) {
                if (!f.opaque) continue;
                nop++;
                if (f.fog) nfog++;
                st[((unsigned long long)(uintptr_t)f.prg << 32) ^ f.tex]++;
            }
            fprintf(stderr, "mp-gfx: census: opaque %u (fogged %u) in %zu program+texture states\n", nop, nfog, st.size());
            fprintf(stderr, "mp-gfx: census: retained %zu distinct %zu repeats %u (max %u of one) multi %u small(<=16 verts) %u | after the same desc %u, same program+texture %u\n",
                    s_fd.size(), seen.size(), rep, maxrep, multi, small, cdesc, cstate);
        }
        s_fd.clear();
        if (frames == 60) {
            fprintf(stderr, "mp-gfx: per frame draws=%llu calls=%llu tris=%llu verts=%llu env=%llu uploads=%llu dedup=%llu approx=%llu | us: plan %llu gl %llu upload %llu | textures %zu idle %zu\n",
                    d / 60, (s_gl_calls - gc) / 60, t / 60, vt / 60, ec / 60, up / 60, (s_dedup - dd) / 60, ap / 60,
                    (s_t_plan - tp) / 60, (s_t_gl - tg) / 60, (s_t_upload - tu) / 60, s_real.size() - s_real_free.size(), s_idle_count);
            frames = 0;
            d = t = ec = up = ap = vt = 0;
            tu = s_t_upload; tp = s_t_plan; tg = s_t_gl; dd = s_dedup; gc = s_gl_calls;
        }
    }
}

static void pnd_finish_render(void) { batch_flush();}

static int pnd_create_framebuffer(void) { batch_flush();
    s_fbs.push_back(Fb{ 0, 0, 0, 0, 0, false, false });
    return (int)s_fbs.size() - 1;
}

static void pnd_update_framebuffer_parameters(int fb_id, uint32_t w, uint32_t h, uint32_t msaa, bool invert_y,
                                              bool render_target, bool has_depth, bool can_extract_depth) { batch_flush();
    (void)msaa; (void)render_target; (void)can_extract_depth;
    if (fb_id < 0 || fb_id >= (int)s_fbs.size()) return;
    Fb& fb = s_fbs[fb_id];
    fb.invert_y = invert_y;
    if (fb_id == 0) { fb.w = w; fb.h = h; return; }
    if (!s_have_fbo || (fb.w == w && fb.h == h && fb.fbo != 0 && fb.has_depth == has_depth)) return;
    if (fb.fbo == 0) {
        p_glGenFramebuffers(1, &fb.fbo);
        glGenTextures(1, &fb.tex);
    }
    act(0);
    glBindTexture(GL_TEXTURE_2D, fb.tex);
    s_unit_bound[0] = fb.tex;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    texinfo(fb.tex) = TexInfo{ GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE };
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    p_glBindFramebuffer(GL_FRAMEBUFFER_EXT, fb.fbo);
    p_glFramebufferTexture2D(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, fb.tex, 0);
    if (has_depth) {
        if (fb.rb == 0) p_glGenRenderbuffers(1, &fb.rb);
        p_glBindRenderbuffer(GL_RENDERBUFFER_EXT, fb.rb);
        p_glRenderbufferStorage(GL_RENDERBUFFER_EXT, GL_DEPTH24_STENCIL8_EXT, (GLsizei)w, (GLsizei)h);
        p_glFramebufferRenderbuffer(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, fb.rb);
        p_glFramebufferRenderbuffer(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, fb.rb);
    }
    fb.w = w;
    fb.h = h;
    fb.has_depth = has_depth;
    p_glBindFramebuffer(GL_FRAMEBUFFER_EXT, s_cur_fb > 0 ? s_fbs[s_cur_fb].fbo : 0);
}

static bool pnd_start_draw_to_framebuffer(int fb_id, float noise_scale) { batch_flush();
    (void)noise_scale;
    if (fb_id < 0 || fb_id >= (int)s_fbs.size()) return false;
    if (s_have_fbo) p_glBindFramebuffer(GL_FRAMEBUFFER_EXT, fb_id > 0 ? s_fbs[fb_id].fbo : 0);
    s_cur_fb = fb_id;
    return true;
}

static void pnd_clear_framebuffer(bool clear_color, bool clear_depth) { batch_flush();
    glDisable(GL_SCISSOR_TEST);
    if (clear_depth) glDepthMask(GL_TRUE);
    if (s_colormask_off) { glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); s_colormask_off = false; }
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClearDepth(1.0);
    glClear((clear_color ? GL_COLOR_BUFFER_BIT : 0) | (clear_depth ? GL_DEPTH_BUFFER_BIT : 0));
    if (clear_depth) glDepthMask(s_depth_mask ? GL_TRUE : GL_FALSE);
    glEnable(GL_SCISSOR_TEST);
}

static void blit(int dst, int src, bool flip_y) {
    if (!s_have_fbo || !p_glBlitFramebuffer || dst == src) return;
    if (src < 0 || dst < 0 || src >= (int)s_fbs.size() || dst >= (int)s_fbs.size()) return;
    const Fb& s = s_fbs[src];
    const Fb& d = s_fbs[dst];
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER_EXT, src > 0 ? s.fbo : 0);
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER_EXT, dst > 0 ? d.fbo : 0);
    glDisable(GL_SCISSOR_TEST);
    p_glBlitFramebuffer(0, 0, (GLint)s.w, (GLint)s.h, 0, flip_y ? (GLint)d.h : 0, (GLint)d.w, flip_y ? 0 : (GLint)d.h,
                        GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glEnable(GL_SCISSOR_TEST);
    p_glBindFramebuffer(GL_FRAMEBUFFER_EXT, s_cur_fb > 0 ? s_fbs[s_cur_fb].fbo : 0);
}

static void pnd_copy_framebuffer(int fb_dst, int fb_src, int left, int top, bool flip_y, bool use_back) { batch_flush();
    (void)left; (void)top; (void)use_back;
    blit(fb_dst, fb_src, flip_y);
}

static void pnd_resolve_msaa_color_buffer(int fb_dst, int fb_src) { batch_flush(); blit(fb_dst, fb_src, false); }

static void* pnd_get_framebuffer_texture_id(int fb_id) { batch_flush();
    if (fb_id <= 0 || fb_id >= (int)s_fbs.size()) return nullptr;
    return (void*)(uintptr_t)s_fbs[fb_id].tex;
}

static void pnd_select_texture_fb(int fb_id) { batch_flush();
    if (fb_id <= 0 || fb_id >= (int)s_fbs.size()) return;
    s_tile_tex[0] = s_fbs[fb_id].tex;
    s_tile_is_gl[0] = true;
    s_tile_linear[0] = true;
}

static void pnd_set_texture_filter(enum FilteringMode mode) { s_filter = mode; }
static enum FilteringMode pnd_get_texture_filter(void) { return s_filter; }

/* ---- what the rest of Midas links against in gfx_opengl.cpp ------------------------------- */
extern "C" {
unsigned g_GfxUploadError;
unsigned g_GfxUploadErrorCount;
unsigned long long g_GfxUpDrainUs, g_GfxUpTexUs, g_GfxUpMipUs, g_GfxUpErrUs;
unsigned g_GfxUpW, g_GfxUpH;
int g_GfxPresentX = 0;
int g_GfxPresentW = 0;
/* glGetError would wait for the driver thread every frame: not here */
unsigned gfx_opengl_poll_gl_error(void) { return 0; }
void gfx_opengl_retained_stats(unsigned* draws, unsigned* tris, unsigned* buffers, unsigned* descs) {
    if (draws) *draws = 0;
    if (tris) *tris = 0;
    if (buffers) *buffers = 0;
    if (descs) *descs = 0;
}
}

/* gfx_dxlu.inl's translucency A/B capture lives in Midas's GL backend; nothing to capture here. */
extern "C" void gfx_opengl_dbg_xluab(int op, const char* path) {
    (void) op;
    (void) path;
}

/* Decals keep the polygon offset set in pnd_set_depth_mode; Midas's projection-based decal pull is
 * a shader feature of its GL backend. */
static void pnd_set_decal_params(float b, float d) {
    (void) b;
    (void) d;
}

static void pnd_retained_stats(unsigned* draws, unsigned* tris, unsigned* buffers, unsigned* descs) {
    *draws = 0;
    *tris = 0;
    *buffers = 0;
    *descs = 0;
}

struct GfxRenderingAPI gfx_pinedra_api = {
    pnd_get_name,
    pnd_get_max_texture_size,
    pnd_get_clip_parameters,
    pnd_unload_shader,
    pnd_load_shader,
    pnd_create_and_load_new_shader,
    pnd_lookup_shader,
    pnd_shader_get_info,
    pnd_clear_shaders,
    pnd_new_texture,
    pnd_select_texture,
    pnd_upload_texture,
    pnd_set_sampler_parameters,
    pnd_set_depth_mode,
    pnd_set_depth_range,
    pnd_set_viewport,
    pnd_set_scissor,
    pnd_set_use_alpha,
    pnd_draw_triangles,
    pnd_init,
    pnd_on_resize,
    pnd_start_frame,
    pnd_end_frame,
    pnd_finish_render,
    pnd_create_framebuffer,
    pnd_update_framebuffer_parameters,
    pnd_start_draw_to_framebuffer,
    pnd_copy_framebuffer,
    pnd_clear_framebuffer,
    pnd_resolve_msaa_color_buffer,
    pnd_get_framebuffer_texture_id,
    pnd_select_texture_fb,
    pnd_delete_texture,
    pnd_set_texture_filter,
    pnd_get_texture_filter,
    pnd_retained_create,
    pnd_retained_destroy,
    pnd_retained_build,
    pnd_retained_draw,
    pnd_retained_matrices,
    pnd_retained_draw_indexed,
    nullptr, /* resolve_n64_aa */
    nullptr, /* present_rect: Pinedra has one screen, no per-player windows */
    pnd_set_decal_params,
    nullptr, /* set_xlu_pass: the solid-core translucency passes need a shader alpha window */
    nullptr, /* poll_error */
    pnd_retained_stats,
};

/* Midas's render thread (GE_RENDERTHREAD=1 or midas.ini render_thread=1) takes over GL from the
 * main thread once the handoff is done. Threads started after the GL context opened run on core 0
 * with the main thread, which would leave sim and render taking turns there: move the render thread
 * to core 1 (MP_RT_CORE, -1 = leave it), where the driver thread leaves room. video.c calls this
 * first thing in the render thread (mpbuild compat fix). */
extern "C" void mp_render_thread_pin(void) {
    const char* e = getenv("MP_RT_CORE");
    const int core = (e && *e) ? atoi(e) : 1;
    if (core < 0) { fprintf(stderr, "mp-gfx: render thread left on its core\n"); return; }
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    const int r = sched_setaffinity(0, sizeof(set), &set);
    fprintf(stderr, "mp-gfx: render thread on core %d%s\n", core, r == 0 ? "" : " (refused)");
    /* MP_MAIN_CORE=N: the game's own thread (the process's first, tid = pid) to core N, so the
     * simulation can run beside the driver thread while this one renders */
    const char* me = getenv("MP_MAIN_CORE");
    if (me && *me) {
        const int mc = atoi(me);
        cpu_set_t ms;
        CPU_ZERO(&ms);
        CPU_SET(mc, &ms);
        const int mr = sched_setaffinity(getpid(), sizeof(ms), &ms);
        fprintf(stderr, "mp-gfx: game thread on core %d%s\n", mc, mr == 0 ? "" : " (refused)");
    }
}
