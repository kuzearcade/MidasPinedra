/*
 * MidasPinedra: N64 colour combiner -> OpenGL 1.x GL_COMBINE texture environment.
 * See gfx_pinedra_cc.h for the idea. Original code for MidasPinedra, MIT licensed.
 */
#include "gfx_pinedra_cc.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <vector>

/* fast3d's combiner input codes (gfx_cc.h) */
enum {
    CC_0, CC_IN1, CC_IN2, CC_IN3, CC_IN4, CC_IN5, CC_IN6, CC_IN7,
    CC_TEXEL0, CC_TEXEL0A, CC_TEXEL1, CC_TEXEL1A, CC_1, CC_COMBINED, CC_NOISE, CC_LOD_FRAC,
};

namespace mpcc {

bool Stage::operator==(const Stage& o) const {
    return func == o.func && memcmp(src, o.src, 3) == 0 && memcmp(op, o.op, 3) == 0;
}

/* ---- symbolic polynomials --------------------------------------------------------------
 * A monomial is a product of up to 3 texture factors (0 T0 colour, 1 T0 alpha, 2 T1 colour,
 * 3 T1 alpha), a coefficient term a product of up to 3 per-vertex inputs (0..6), each packed
 * sorted into 3-bit slots (value + 1); 0 is the empty product. */
typedef std::map<uint16_t, float> Coef;   /* input product -> constant factor */
typedef std::map<uint16_t, Coef> Poly;    /* texture monomial -> coefficient */

static int unpack(uint16_t key, int* out) {
    int n = 0;
    for (int i = 0; i < 3; i++) {
        int v = (key >> (3 * i)) & 7;
        if (v) out[n++] = v - 1;
    }
    return n;
}

static bool pack(int* v, int n, uint16_t* key) {
    if (n > 3) return false;
    std::sort(v, v + n);
    uint16_t k = 0;
    for (int i = 0; i < n; i++) k |= (uint16_t)((v[i] + 1) << (3 * i));
    *key = k;
    return true;
}

static bool merge_keys(uint16_t a, uint16_t b, uint16_t* out) {
    int v[6];
    int n = unpack(a, v);
    n += unpack(b, v + n);
    return pack(v, n, out);
}

static void add_into(Poly& p, const Poly& q, float s) {
    for (auto& m : q)
        for (auto& t : m.second) p[m.first][t.first] += s * t.second;
}

static Poly mul(const Poly& a, const Poly& b, bool* approx) {
    Poly r;
    for (auto& ma : a)
        for (auto& mb : b) {
            uint16_t mk;
            if (!merge_keys(ma.first, mb.first, &mk)) { *approx = true; continue; }
            for (auto& ta : ma.second)
                for (auto& tb : mb.second) {
                    uint16_t ik;
                    if (!merge_keys(ta.first, tb.first, &ik)) { *approx = true; continue; }
                    r[mk][ik] += ta.second * tb.second;
                }
        }
    return r;
}

struct Program;
static std::vector<Program*> s_programs;

static Poly leaf(int code, bool alpha_group, const Poly& combined, bool* approx) {
    Poly p;
    switch (code) {
        case CC_0: break;
        case CC_1: p[0][0] = 1.0f; break;
        case CC_NOISE: p[0][0] = 0.5f; *approx = true; break;
        case CC_LOD_FRAC: break; /* the first LOD level */
        case CC_COMBINED: p = combined; break;
        case CC_TEXEL0: p[(uint16_t)((alpha_group ? 1 : 0) + 1)][0] = 1.0f; break;
        case CC_TEXEL0A: p[(uint16_t)(1 + 1)][0] = 1.0f; break;
        case CC_TEXEL1: p[(uint16_t)((alpha_group ? 3 : 2) + 1)][0] = 1.0f; break;
        case CC_TEXEL1A: p[(uint16_t)(3 + 1)][0] = 1.0f; break;
        default:
            if (code >= CC_IN1 && code <= CC_IN7) p[0][(uint16_t)(code - CC_IN1 + 1)] = 1.0f;
            break;
    }
    return p;
}

struct CoefTerm { float k; uint8_t n; uint8_t in[3]; };
struct Term { uint8_t deg; uint8_t f[3]; std::vector<CoefTerm> coef; };
struct Group { std::vector<Term> terms; };

struct Program {
    Group g[2];          /* 0 rgb, 1 alpha */
    uint8_t cc[2][2][4];
    bool two_cycle;
    unsigned long long n_draws, n_approx;
    Program* alias;      /* the same combiner with texel 1 read as texel 0 (both slots hold one image) */
    bool opt_alpha;
    int num_inputs;
    bool tex_used[2];
    bool approx;
};

static void flatten(const Poly& p, Group& g) {
    for (auto& m : p) {
        Term t;
        int f[3];
        t.deg = (uint8_t)unpack(m.first, f);
        for (int i = 0; i < 3; i++) t.f[i] = (uint8_t)(i < t.deg ? f[i] : 0);
        for (auto& c : m.second) {
            if (fabsf(c.second) < 1e-6f) continue;
            CoefTerm ct;
            int in[3];
            ct.k = c.second;
            ct.n = (uint8_t)unpack(c.first, in);
            for (int i = 0; i < 3; i++) ct.in[i] = (uint8_t)(i < ct.n ? in[i] : 0);
            t.coef.push_back(ct);
        }
        if (!t.coef.empty()) g.terms.push_back(t);
    }
}

static Program* compile_one(const uint8_t c[2][2][4], bool two_cycle, bool opt_alpha, int num_inputs);

Program* compile(const uint8_t c[2][2][4], bool two_cycle, bool opt_alpha, int num_inputs) {
    Program* p = compile_one(c, two_cycle, opt_alpha, num_inputs);
    p->alias = nullptr;
    if (p->tex_used[1]) {
        uint8_t a[2][2][4];
        memcpy(a, c, sizeof(a));
        for (int i = 0; i < 16; i++) {
            uint8_t& x = (&a[0][0][0])[i];
            if (x == CC_TEXEL1) x = CC_TEXEL0;
            else if (x == CC_TEXEL1A) x = CC_TEXEL0A;
        }
        p->alias = compile_one(a, two_cycle, opt_alpha, num_inputs);
        p->alias->alias = nullptr;
        s_programs.pop_back(); /* the census counts it under its parent */
    }
    return p;
}

static Program* compile_one(const uint8_t c[2][2][4], bool two_cycle, bool opt_alpha, int num_inputs) {
    Program* p = new Program();
    memcpy(p->cc, c, sizeof(p->cc));
    p->two_cycle = two_cycle;
    p->n_draws = p->n_approx = 0;
    s_programs.push_back(p);
    p->opt_alpha = opt_alpha;
    p->num_inputs = num_inputs;
    p->approx = false;
    for (int grp = 0; grp < 2; grp++) {
        Poly comb;
        if (grp == 1 && !opt_alpha) {
            comb[0][0] = 1.0f;
        } else {
            for (int cyc = 0; cyc < (two_cycle ? 2 : 1); cyc++) {
                const uint8_t* s = c[cyc][grp];
                Poly A = leaf(s[0], grp == 1, comb, &p->approx);
                Poly B = leaf(s[1], grp == 1, comb, &p->approx);
                Poly C = leaf(s[2], grp == 1, comb, &p->approx);
                Poly D = leaf(s[3], grp == 1, comb, &p->approx);
                Poly AmB = A;
                add_into(AmB, B, -1.0f);
                Poly r = mul(AmB, C, &p->approx);
                add_into(r, D, 1.0f);
                comb = r;
            }
        }
        flatten(comb, p->g[grp]);
    }
    p->tex_used[0] = p->tex_used[1] = false;
    for (int grp = 0; grp < 2; grp++)
        for (auto& t : p->g[grp].terms)
            for (int i = 0; i < t.deg; i++) p->tex_used[t.f[i] >> 1] = true;
    return p;
}

void destroy(Program* p) {
    if (p->alias) delete p->alias;
    s_programs.erase(std::remove(s_programs.begin(), s_programs.end(), p), s_programs.end());
    delete p;
}

void census(FILE* f) {
    static const char* nm[16] = { "0", "in1", "in2", "in3", "in4", "in5", "in6", "in7",
                                  "T0", "T0a", "T1", "T1a", "1", "comb", "noise", "lod" };
    std::vector<Program*> v(s_programs);
    std::sort(v.begin(), v.end(), [](Program* a, Program* b) { return a->n_approx > b->n_approx; });
    for (size_t i = 0; i < v.size() && i < 12; i++) {
        Program* p = v[i];
        if (!p->n_approx) break;
        fprintf(f, "mp-gfx: approx %llu/%llu draws %s:", p->n_approx, p->n_draws, p->two_cycle ? "2cyc" : "1cyc");
        for (int cyc = 0; cyc < (p->two_cycle ? 2 : 1); cyc++)
            for (int g = 0; g < 2; g++)
                fprintf(f, " %s(%s-%s)*%s+%s", g ? "A" : "C", nm[p->cc[cyc][g][0] & 15], nm[p->cc[cyc][g][1] & 15],
                        nm[p->cc[cyc][g][2] & 15], nm[p->cc[cyc][g][3] & 15]);
        fprintf(f, " | terms rgb %zu alpha %zu%s\n", p->g[0].terms.size(), p->g[1].terms.size(), p->approx ? " (compile approx)" : "");
    }
}
bool uses_texture(const Program* p, int tex) { return p->tex_used[tex]; }

static Stats s_stats;
const Stats& stats() { return s_stats; }

/* ---- per draw ----------------------------------------------------------------------------- */

static const float EPS = 1.0f / 512.0f;

struct EvTerm {
    int deg;
    int f[3];
    float* c;       /* nverts * nch */
    float absmean;
    bool dead;      /* every value within EPS of 0: drops out of this draw */
};

/* per-draw scratch that keeps its capacity (no heap traffic per draw) */
static std::vector<float> s_tmp[3];
static float* tmp(int i, size_t n) {
    if (s_tmp[i].size() < n) s_tmp[i].resize(n);
    return s_tmp[i].data();
}

struct GroupOut {
    Stage st[2];
    float* prim;    /* nverts * nch, written */
    float konst[2][3];
    bool approx;
};

static std::vector<float> s_scratch;

static Stage mk(uint8_t fn, uint8_t s0, uint8_t o0, uint8_t s1 = SRC_PREVIOUS, uint8_t o1 = OP_COLOR,
                uint8_t s2 = SRC_PREVIOUS, uint8_t o2 = OP_COLOR) {
    Stage s;
    s.func = fn;
    s.src[0] = s0; s.src[1] = s1; s.src[2] = s2;
    s.op[0] = o0; s.op[1] = o1; s.op[2] = o2;
    return s;
}
static const Stage PASS = { FN_REPLACE, { SRC_PREVIOUS, SRC_PREVIOUS, SRC_PREVIOUS }, { OP_COLOR, OP_COLOR, OP_COLOR } };

static bool is_const(const float* c, size_t nv, int nch) {
    for (size_t v = 1; v < nv; v++)
        for (int ch = 0; ch < nch; ch++)
            if (fabsf(c[v * nch + ch] - c[ch]) > EPS) return false;
    return true;
}
static void mean(const float* c, size_t nv, int nch, float* out) {
    for (int ch = 0; ch < nch; ch++) {
        double s = 0;
        for (size_t v = 0; v < nv; v++) s += c[v * nch + ch];
        out[ch] = (float)(s / (double)(nv ? nv : 1));
    }
}
/* 1 all >= 0, -1 all <= 0, 0 mixed */
static int sign_of(const float* c, size_t n) {
    bool pos = true, neg = true;
    for (size_t i = 0; i < n; i++) {
        if (c[i] < -EPS) pos = false;
        if (c[i] > EPS) neg = false;
    }
    return pos ? 1 : (neg ? -1 : 0);
}

/* the operand for texture factor f in this group */
static uint8_t fop(int f, int grp, bool one_minus) {
    if (grp == 1 || !(f & 1)) return one_minus ? OP_ONE_MINUS_COLOR : OP_COLOR;
    return one_minus ? OP_ONE_MINUS_ALPHA : OP_ALPHA;
}

static void clamp01(float* c, size_t n, bool* approx) {
    for (size_t i = 0; i < n; i++) {
        if (c[i] < -EPS || c[i] > 1.0f + EPS) *approx = true;
        c[i] = c[i] < 0.0f ? 0.0f : (c[i] > 1.0f ? 1.0f : c[i]);
    }
}

/* a*T + b = P*T + E*(1-T) with P = a + b, E = b: one INTERPOLATE(P, E, T) stage when P and E
 * are colours (0..1) and one of them is constant over the draw (the other rides in primary).
 * This is the RDP's "lerp between prim and env by the texture" (text, HUD). */
static bool plan_lerp_by_tex(int grp, int nch, size_t nv, int f, int u, const float* a, const float* b, GroupOut& o) {
    const size_t n = nv * nch;
    float* P = tmp(0, n);
    for (size_t i = 0; i < n; i++) {
        P[i] = a[i] + b[i];
        if (P[i] < -EPS || P[i] > 1.0f + EPS || b[i] < -EPS || b[i] > 1.0f + EPS) return false;
    }
    const bool pc = is_const(P, nv, nch), ec = is_const(b, nv, nch);
    if (!pc && !ec) return false;
    const uint8_t top = fop(f, grp, false);
    Stage s;
    if (ec) {
        s = mk(FN_INTERPOLATE, SRC_PRIMARY, OP_COLOR, SRC_CONSTANT, OP_COLOR, SRC_TEXTURE, top);
        memcpy(o.prim, P, n * sizeof(float));
        for (int ch = 0; ch < nch; ch++) o.konst[u][ch] = b[ch];
    } else {
        s = mk(FN_INTERPOLATE, SRC_CONSTANT, OP_COLOR, SRC_PRIMARY, OP_COLOR, SRC_TEXTURE, top);
        memcpy(o.prim, b, n * sizeof(float));
        for (int ch = 0; ch < nch; ch++) o.konst[u][ch] = P[ch];
    }
    if (u == 0) { o.st[0] = s; o.st[1] = PASS; }
    else { o.st[0] = PASS; o.st[1] = s; }
    clamp01(o.prim, n, &o.approx);
    for (int ch = 0; ch < nch; ch++) clamp01(&o.konst[u][ch], 1, &o.approx);
    return true;
}

/* a*T + b, T at unit u */
static void plan_affine(int grp, int nch, size_t nv, int f, int u, float* a, float* b, GroupOut& o) {
    const size_t n = nv * nch;
    bool one_minus = false;
    int sa = sign_of(a, n);
    if (sa == 0 || sign_of(b, n) <= 0) {
        bool bz = true;
        for (size_t i = 0; i < n; i++) if (fabsf(b[i]) > EPS) { bz = false; break; }
        if (!bz && plan_lerp_by_tex(grp, nch, nv, f, u, a, b, o)) return;
    }
    if (sa < 0) {
        /* a*T + b = (-a)*(1 - T) + (a + b) */
        for (size_t i = 0; i < n; i++) { b[i] += a[i]; a[i] = -a[i]; }
        one_minus = true;
    } else if (sa == 0) {
        o.approx = true;
    }
    const uint8_t top = fop(f, grp, one_minus);
    bool bzero = true;
    for (size_t i = 0; i < n; i++) if (fabsf(b[i]) > EPS) { bzero = false; break; }
    if (bzero) {
        if (u == 0) { o.st[0] = mk(FN_MODULATE, SRC_TEXTURE, top, SRC_PRIMARY, OP_COLOR); o.st[1] = PASS; }
        else { o.st[0] = mk(FN_REPLACE, SRC_PRIMARY, OP_COLOR); o.st[1] = mk(FN_MODULATE, SRC_TEXTURE, top, SRC_PREVIOUS, OP_COLOR); }
        memcpy(o.prim, a, n * sizeof(float));
        clamp01(o.prim, n, &o.approx);
        return;
    }
    const bool bc = is_const(b, nv, nch), ac = is_const(a, nv, nch);
    /* K = b / (1 - a) constant: one INTERPOLATE stage (the common lerp toward env/prim) */
    float K[3] = { 0, 0, 0 };
    bool kc = true;
    for (size_t v = 0; v < nv && kc; v++)
        for (int ch = 0; ch < nch; ch++) {
            float d = 1.0f - a[v * nch + ch];
            float k = fabsf(d) < 1e-3f ? (v ? K[ch] : b[v * nch + ch]) : b[v * nch + ch] / d;
            if (v == 0) K[ch] = k;
            else if (fabsf(k - K[ch]) > 2 * EPS) { kc = false; break; }
        }
    if (kc && !bc && !ac) {
        uint8_t ks = (uint8_t)SRC_CONSTANT;
        if (u == 0) { o.st[0] = mk(FN_INTERPOLATE, SRC_TEXTURE, top, ks, OP_COLOR, SRC_PRIMARY, OP_COLOR); o.st[1] = PASS; }
        else { o.st[0] = PASS; o.st[1] = mk(FN_INTERPOLATE, SRC_TEXTURE, top, ks, OP_COLOR, SRC_PRIMARY, OP_COLOR); }
        for (int ch = 0; ch < nch; ch++) o.konst[u][ch] = K[ch];
        memcpy(o.prim, a, n * sizeof(float));
        clamp01(o.prim, n, &o.approx);
        for (int ch = 0; ch < nch; ch++) clamp01(&o.konst[u][ch], 1, &o.approx);
        return;
    }
    if (u == 0) {
        if (!bc && ac) {
            /* const a, varying b: T * K0 + primary */
            int sb = sign_of(b, n);
            if (sb == 0) o.approx = true;
            o.st[0] = mk(FN_MODULATE, SRC_TEXTURE, top, SRC_CONSTANT, OP_COLOR);
            o.st[1] = mk(sb < 0 ? FN_SUBTRACT : FN_ADD, SRC_PREVIOUS, OP_COLOR, SRC_PRIMARY, OP_COLOR);
            for (int ch = 0; ch < nch; ch++) o.konst[0][ch] = a[ch];
            for (size_t i = 0; i < n; i++) o.prim[i] = sb < 0 ? -b[i] : b[i];
            clamp01(o.prim, n, &o.approx);
            for (int ch = 0; ch < nch; ch++) clamp01(&o.konst[0][ch], 1, &o.approx);
            return;
        }
        /* varying (or const) a in primary, b as a constant (its mean when it varies) */
        if (!bc && plan_lerp_by_tex(grp, nch, nv, f, u, a, b, o)) return;
        float bm[3];
        if (!bc) o.approx = true;
        mean(b, nv, nch, bm);
        int sb = sign_of(bm, nch);
        if (sb == 0) o.approx = true;
        o.st[0] = mk(FN_MODULATE, SRC_TEXTURE, top, SRC_PRIMARY, OP_COLOR);
        o.st[1] = mk(sb < 0 ? FN_SUBTRACT : FN_ADD, SRC_PREVIOUS, OP_COLOR, SRC_CONSTANT, OP_COLOR);
        for (int ch = 0; ch < nch; ch++) o.konst[1][ch] = sb < 0 ? -bm[ch] : bm[ch];
        memcpy(o.prim, a, n * sizeof(float));
        clamp01(o.prim, n, &o.approx);
        for (int ch = 0; ch < nch; ch++) clamp01(&o.konst[1][ch], 1, &o.approx);
        return;
    }
    /* T sits on unit 1: stage 0 can only produce something without T.
     * a constant: prim = b / (1 - a), INTERPOLATE(T, previous, K1 = a) */
    if (ac) {
        for (size_t v = 0; v < nv; v++)
            for (int ch = 0; ch < nch; ch++) {
                float d = 1.0f - a[ch];
                o.prim[v * nch + ch] = fabsf(d) < 1e-3f ? 0.0f : b[v * nch + ch] / d;
            }
        o.st[0] = mk(FN_REPLACE, SRC_PRIMARY, OP_COLOR);
        o.st[1] = mk(FN_INTERPOLATE, SRC_TEXTURE, top, SRC_PREVIOUS, OP_COLOR, SRC_CONSTANT, OP_COLOR);
        for (int ch = 0; ch < nch; ch++) o.konst[1][ch] = a[ch];
        clamp01(o.prim, n, &o.approx);
        for (int ch = 0; ch < nch; ch++) clamp01(&o.konst[1][ch], 1, &o.approx);
        return;
    }
    if (plan_lerp_by_tex(grp, nch, nv, f, u, a, b, o)) return;
    /* varying a, b taken constant: stage 0 = K0 = b, stage 1 = T*a + b (as T*a + (1-a)*b: approx) */
    float bm[3];
    mean(b, nv, nch, bm);
    o.approx = true;
    o.st[0] = mk(FN_REPLACE, SRC_CONSTANT, OP_COLOR);
    o.st[1] = mk(FN_INTERPOLATE, SRC_TEXTURE, top, SRC_PREVIOUS, OP_COLOR, SRC_PRIMARY, OP_COLOR);
    for (int ch = 0; ch < nch; ch++) o.konst[0][ch] = bm[ch];
    memcpy(o.prim, a, n * sizeof(float));
    clamp01(o.prim, n, &o.approx);
    for (int ch = 0; ch < nch; ch++) clamp01(&o.konst[0][ch], 1, &o.approx);
}

static void plan_group(int grp, int nch, size_t nv, std::vector<EvTerm>& terms, const int unit_of_tex[2],
                       GroupOut& o) {
    const size_t n = nv * nch;
    o.approx = false;
    for (int u = 0; u < 2; u++) for (int ch = 0; ch < 3; ch++) o.konst[u][ch] = 0.0f;
    for (;;) {
        /* drop what is (numerically) zero for this draw */
        EvTerm* tv[32];
        size_t tn = 0;
        EvTerm* one = nullptr;
        for (auto& e : terms) {
            if (e.dead) continue;
            if (e.deg == 0) one = &e;
            else if (tn < 32) tv[tn++] = &e;
        }
        struct { EvTerm** p; size_t n; bool empty() const { return n == 0; } size_t size() const { return n; }
                 EvTerm* operator[](size_t i) const { return p[i]; } } t = { tv, tn };
        if (t.empty()) {
            o.st[0] = mk(FN_REPLACE, SRC_PRIMARY, OP_COLOR);
            o.st[1] = PASS;
            if (one) { memcpy(o.prim, one->c, n * sizeof(float)); clamp01(o.prim, n, &o.approx); }
            else memset(o.prim, 0, n * sizeof(float));
            return;
        }
        if (t.size() == 1 && t[0]->deg == 1) {
            EvTerm* e = t[0];
            int u = unit_of_tex[e->f[0] >> 1];
            float* b;
            if (one) b = one->c;
            else { b = tmp(1, n); memset(b, 0, n * sizeof(float)); }
            plan_affine(grp, nch, nv, e->f[0], u, e->c, b, o);
            return;
        }
        if (!one && t.size() == 1 && t[0]->deg == 2) {
            EvTerm* e = t[0];
            int t0 = e->f[0] >> 1, t1 = e->f[1] >> 1;
            if (t0 != t1) {
                /* c * T0 * T1: MODULATE chain */
                int fa = unit_of_tex[t0] == 0 ? e->f[0] : e->f[1];
                int fb = unit_of_tex[t0] == 0 ? e->f[1] : e->f[0];
                o.st[0] = mk(FN_MODULATE, SRC_TEXTURE, fop(fa, grp, false), SRC_PRIMARY, OP_COLOR);
                o.st[1] = mk(FN_MODULATE, SRC_TEXTURE, fop(fb, grp, false), SRC_PREVIOUS, OP_COLOR);
                memcpy(o.prim, e->c, n * sizeof(float));
                if (sign_of(o.prim, n) <= 0) o.approx = true;
                clamp01(o.prim, n, &o.approx);
                return;
            }
            if (unit_of_tex[t0] == 0) {
                /* c * Tcolour * Talpha of one texture */
                o.st[0] = mk(FN_MODULATE, SRC_TEXTURE, fop(e->f[0], grp, false), SRC_TEXTURE, fop(e->f[1], grp, false));
                o.st[1] = mk(FN_MODULATE, SRC_PREVIOUS, OP_COLOR, SRC_PRIMARY, OP_COLOR);
                memcpy(o.prim, e->c, n * sizeof(float));
                clamp01(o.prim, n, &o.approx);
                return;
            }
        }
        if (!one && t.size() == 2 && t[0]->deg == 1 && t[1]->deg == 1 &&
            (t[0]->f[0] >> 1) != (t[1]->f[0] >> 1)) {
            /* a*T0 + b*T1: MODULATE(T0, X) then INTERPOLATE(T1, previous, b), X = a / (1 - b) */
            EvTerm* e0 = unit_of_tex[t[0]->f[0] >> 1] == 0 ? t[0] : t[1];
            EvTerm* e1 = e0 == t[0] ? t[1] : t[0];
            float* a = e0->c;
            float* b = e1->c;
            if (sign_of(a, n) <= 0 || sign_of(b, n) <= 0) o.approx = true;
            const bool bc = is_const(b, nv, nch);
            float* x = tmp(2, n);
            for (size_t i = 0; i < n; i++) {
                float d = 1.0f - b[i];
                x[i] = fabsf(d) < 1e-3f ? 0.0f : a[i] / d;
            }
            const bool xc = is_const(x, nv, nch);
            if (bc || !xc) {
                float bm[3];
                if (!bc) { o.approx = true; mean(b, nv, nch, bm); }
                else for (int ch = 0; ch < nch; ch++) bm[ch] = b[ch];
                if (!bc)
                    for (size_t v = 0; v < nv; v++)
                        for (int ch = 0; ch < nch; ch++) {
                            float d = 1.0f - bm[ch];
                            x[v * nch + ch] = fabsf(d) < 1e-3f ? 0.0f : a[v * nch + ch] / d;
                        }
                o.st[0] = mk(FN_MODULATE, SRC_TEXTURE, fop(e0->f[0], grp, false), SRC_PRIMARY, OP_COLOR);
                o.st[1] = mk(FN_INTERPOLATE, SRC_TEXTURE, fop(e1->f[0], grp, false), SRC_PREVIOUS, OP_COLOR, SRC_CONSTANT, OP_COLOR);
                for (int ch = 0; ch < nch; ch++) o.konst[1][ch] = bm[ch];
                memcpy(o.prim, x, n * sizeof(float));
            } else {
                o.st[0] = mk(FN_MODULATE, SRC_TEXTURE, fop(e0->f[0], grp, false), SRC_CONSTANT, OP_COLOR);
                o.st[1] = mk(FN_INTERPOLATE, SRC_TEXTURE, fop(e1->f[0], grp, false), SRC_PREVIOUS, OP_COLOR, SRC_PRIMARY, OP_COLOR);
                for (int ch = 0; ch < nch; ch++) o.konst[0][ch] = x[ch];
                memcpy(o.prim, b, n * sizeof(float));
            }
            clamp01(o.prim, n, &o.approx);
            for (int u = 0; u < 2; u++) for (int ch = 0; ch < nch; ch++) clamp01(&o.konst[u][ch], 1, &o.approx);
            return;
        }
        /* not representable as is: drop the smallest term and try again */
        o.approx = true;
        EvTerm* worst = nullptr;
        for (auto& e : terms) {
            if (!e.dead && e.deg > 0 && (!worst || e.absmean < worst->absmean)) worst = &e;
        }
        if (!worst) { o.st[0] = mk(FN_REPLACE, SRC_PRIMARY, OP_COLOR); o.st[1] = PASS; memset(o.prim, 0, n * sizeof(float)); return; }
        memset(worst->c, 0, n * sizeof(float));
        worst->absmean = 0.0f;
        worst->dead = true;
    }
}

static void eval_terms(const Program* p, int grp, const float* vbuf, size_t stride, size_t input_off,
                       size_t nv, std::vector<EvTerm>& out, float*& scratch) {
    const int nch = grp == 0 ? 3 : 1;
    const int isz = p->opt_alpha ? 4 : 3;
    out.clear();
    for (auto& t : p->g[grp].terms) {
        EvTerm e;
        e.deg = t.deg;
        for (int i = 0; i < 3; i++) e.f[i] = t.f[i];
        e.c = scratch;
        scratch += nv * nch;
        float am = 0.0f, mx = 0.0f;
        const CoefTerm* cts = t.coef.data();
        const size_t ncoef = t.coef.size();
        const int c0 = grp == 0 ? 0 : 3;
        /* coefficient by coefficient over the vertices: each pass has a fixed number of factors
         * (no per-vertex branches), and the sums are the same additions in the same order */
        const size_t n = nv * (size_t)nch;
        float* const oc = e.c;
        for (size_t i = 0; i < n; i++) oc[i] = 0.0f;
        const float* base = vbuf + input_off + c0;
        for (size_t q = 0; q < ncoef; q++) {
            const CoefTerm& ct = cts[q];
            const float k = ct.k;
            const size_t o0 = ct.n > 0 ? (size_t)(ct.in[0] * isz) : 0;
            const size_t o1 = ct.n > 1 ? (size_t)(ct.in[1] * isz) : 0;
            const size_t o2 = ct.n > 2 ? (size_t)(ct.in[2] * isz) : 0;
            const float* in = base;
            float* out = oc;
            switch (ct.n) {
            case 0:
                for (size_t i = 0; i < n; i++) oc[i] += k;
                break;
            case 1:
                for (size_t v = 0; v < nv; v++, in += stride, out += nch)
                    for (int ch = 0; ch < nch; ch++) out[ch] += k * in[o0 + ch];
                break;
            case 2:
                for (size_t v = 0; v < nv; v++, in += stride, out += nch)
                    for (int ch = 0; ch < nch; ch++) out[ch] += k * in[o0 + ch] * in[o1 + ch];
                break;
            default:
                for (size_t v = 0; v < nv; v++, in += stride, out += nch)
                    for (int ch = 0; ch < nch; ch++) out[ch] += k * in[o0 + ch] * in[o1 + ch] * in[o2 + ch];
                break;
            }
        }
        for (size_t i = 0; i < n; i++) {
            const float a = fabsf(oc[i]);
            am += a;
            mx = a > mx ? a : mx;
        }
        e.absmean = am / (float)(nv * nch > 0 ? nv * nch : 1);
        e.dead = mx <= EPS;
        out.push_back(e);
    }
}

static inline uint8_t to_u8(float x) {
    x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
    return (uint8_t)(x * 255.0f + 0.5f);
}

void plan(const Program* p, const float* vbuf, size_t stride, size_t input_off, size_t nv, DrawPlan* out,
          uint8_t* primary_rgba, bool same_tex) {
    const Program* parent = p;
    if (same_tex && p->alias) p = p->alias;
    size_t need = 0;
    for (int grp = 0; grp < 2; grp++) need += p->g[grp].terms.size() * nv * (grp == 0 ? 3 : 1);
    need += nv * 4;
    if (s_scratch.size() < need) s_scratch.resize(need);
    float* scratch = s_scratch.data();
    static std::vector<EvTerm> ev[2];
    eval_terms(p, 0, vbuf, stride, input_off, nv, ev[0], scratch);
    eval_terms(p, 1, vbuf, stride, input_off, nv, ev[1], scratch);

    /* textures this draw really needs */
    bool used[2] = { false, false };
    for (int grp = 0; grp < 2; grp++)
        for (auto& e : ev[grp]) {
            if (e.deg == 0) continue;
            if (e.dead) continue;
            for (int i = 0; i < e.deg; i++) used[e.f[i] >> 1] = true;
        }
    int unit_of_tex[2] = { 0, 0 };
    out->unit_tex[0] = out->unit_tex[1] = -1;
    if (used[0] && used[1]) { unit_of_tex[0] = 0; unit_of_tex[1] = 1; out->unit_tex[0] = 0; out->unit_tex[1] = 1; }
    else if (used[0]) { unit_of_tex[0] = 0; out->unit_tex[0] = 0; }
    else if (used[1]) { unit_of_tex[1] = 0; out->unit_tex[0] = 1; }

    GroupOut g[2];
    g[0].prim = scratch;
    g[1].prim = scratch + nv * 3;
    plan_group(0, 3, nv, ev[0], unit_of_tex, g[0]);
    plan_group(1, 1, nv, ev[1], unit_of_tex, g[1]);

    for (int u = 0; u < 2; u++) {
        out->rgb[u] = g[0].st[u];
        out->alpha[u] = g[1].st[u];
        out->konst[u][0] = g[0].konst[u][0];
        out->konst[u][1] = g[0].konst[u][1];
        out->konst[u][2] = g[0].konst[u][2];
        out->konst[u][3] = g[1].konst[u][0];
    }
    if (!used[0] && !used[1]) out->nunits = 0;
    else if ((used[0] && used[1]) || !(out->rgb[1] == PASS) || !(out->alpha[1] == PASS)) out->nunits = 2;
    else out->nunits = 1;
    out->approx = g[0].approx || g[1].approx || p->approx;

    for (size_t v = 0; v < nv; v++) {
        primary_rgba[v * 4 + 0] = to_u8(g[0].prim[v * 3 + 0]);
        primary_rgba[v * 4 + 1] = to_u8(g[0].prim[v * 3 + 1]);
        primary_rgba[v * 4 + 2] = to_u8(g[0].prim[v * 3 + 2]);
        primary_rgba[v * 4 + 3] = to_u8(g[1].prim[v]);
    }
    s_stats.draws++;
    const_cast<Program*>(parent)->n_draws++;
    if (out->approx) { s_stats.approx_draws++; const_cast<Program*>(parent)->n_approx++; }
    if (p != parent) s_stats.aliased_draws++;
    if (out->nunits == 0) s_stats.notex_draws++;
    if (out->nunits == 2) s_stats.two_unit_draws++;
}

} // namespace mpcc
