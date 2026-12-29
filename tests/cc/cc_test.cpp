/*
 * MidasPinedra: checks gfx_pinedra_cc against a direct evaluation of the N64 combiner.
 * For random combiners of the shapes fast3d produces, random per-vertex inputs (prim/env-like
 * inputs constant over the draw, shade-like ones varying) and random texels, the GL_COMBINE
 * stages are emulated in software and compared with (A-B)*C+D. Original code, MIT licensed.
 */
#include "gfx_pinedra_cc.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace mpcc;

enum { CC_0, CC_IN1, CC_IN2, CC_IN3, CC_IN4, CC_IN5, CC_IN6, CC_IN7,
       CC_TEXEL0, CC_TEXEL0A, CC_TEXEL1, CC_TEXEL1A, CC_1, CC_COMBINED };

static float frand() { return (float)rand() / (float)RAND_MAX; }

/* reference: N64 combiner on one vertex, texels t[2][4] */
static void ref_eval(const uint8_t c[2][2][4], bool two, const float* in, int isz, const float t[2][4], float out[4]) {
    float comb[4] = { 0, 0, 0, 0 };
    for (int cyc = 0; cyc < (two ? 2 : 1); cyc++) {
        float res[4];
        for (int ch = 0; ch < 4; ch++) {
            int grp = ch == 3 ? 1 : 0;
            float v[4];
            for (int k = 0; k < 4; k++) {
                int s = c[cyc][grp][k];
                float x = 0;
                switch (s) {
                    case CC_0: x = 0; break;
                    case CC_1: x = 1; break;
                    case CC_COMBINED: x = comb[ch]; break;
                    case CC_TEXEL0: x = t[0][ch]; break;
                    case CC_TEXEL0A: x = t[0][3]; break;
                    case CC_TEXEL1: x = t[1][ch]; break;
                    case CC_TEXEL1A: x = t[1][3]; break;
                    default: x = in[(s - CC_IN1) * isz + ch]; break;
                }
                v[k] = x;
            }
            res[ch] = (v[0] - v[1]) * v[2] + v[3];
        }
        memcpy(comb, res, sizeof(res));
    }
    for (int ch = 0; ch < 4; ch++) out[ch] = comb[ch] < 0 ? 0 : (comb[ch] > 1 ? 1 : comb[ch]);
}

static float clampf(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

/* GL_COMBINE emulation */
static float arg(const Stage& s, int i, bool alpha, int ch, const float tex[4], const float prev[4], const float prim[4], const float k[4]) {
    const float* src;
    switch (s.src[i]) {
        case SRC_TEXTURE: src = tex; break;
        case SRC_CONSTANT: src = k; break;
        case SRC_PRIMARY: src = prim; break;
        default: src = prev; break;
    }
    float x;
    switch (s.op[i]) {
        case OP_COLOR: x = alpha ? src[3] : src[ch]; break;
        case OP_ONE_MINUS_COLOR: x = 1 - (alpha ? src[3] : src[ch]); break;
        case OP_ALPHA: x = src[3]; break;
        default: x = 1 - src[3]; break;
    }
    return x;
}
static float apply(const Stage& s, bool alpha, int ch, const float tex[4], const float prev[4], const float prim[4], const float k[4]) {
    float a0 = arg(s, 0, alpha, ch, tex, prev, prim, k), a1 = arg(s, 1, alpha, ch, tex, prev, prim, k), a2 = arg(s, 2, alpha, ch, tex, prev, prim, k);
    switch (s.func) {
        case FN_REPLACE: return clampf(a0);
        case FN_MODULATE: return clampf(a0 * a1);
        case FN_ADD: return clampf(a0 + a1);
        case FN_SUBTRACT: return clampf(a0 - a1);
        default: return clampf(a0 * a2 + a1 * (1 - a2));
    }
}

static void gl_eval(const DrawPlan& p, const uint8_t* prim8, const float t[2][4], float out[4]) {
    float prim[4], prev[4];
    for (int i = 0; i < 4; i++) prim[i] = prim8[i] / 255.0f;
    memcpy(prev, prim, sizeof(prev));
    const float white[4] = { 1, 1, 1, 1 };
    for (int u = 0; u < p.nunits; u++) {
        const float* tex = p.unit_tex[u] < 0 ? white : t[p.unit_tex[u]];
        float res[4];
        for (int ch = 0; ch < 3; ch++) res[ch] = apply(p.rgb[u], false, ch, tex, prev, prim, p.konst[u]);
        res[3] = apply(p.alpha[u], true, 3, tex, prev, prim, p.konst[u]);
        memcpy(prev, res, sizeof(res));
    }
    memcpy(out, prev, sizeof(prev));
}

struct Case { const char* name; uint8_t c[2][2][4]; bool two; };

int main() {
    /* IN1 = shade (varying), IN2 = env, IN3 = prim (constant over a draw) */
    const Case cases[] = {
        { "shade", { { { 0, 0, 0, CC_IN1 }, { 0, 0, 0, CC_IN1 } } }, false },
        { "tex*shade", { { { CC_TEXEL0, 0, CC_IN1, 0 }, { CC_TEXEL0, 0, CC_IN1, 0 } } }, false },
        { "tex", { { { 0, 0, 0, CC_TEXEL0 }, { 0, 0, 0, CC_TEXEL0 } } }, false },
        { "lerp(env,tex,shade)", { { { CC_TEXEL0, CC_IN2, CC_IN1, CC_IN2 }, { CC_TEXEL0, 0, CC_IN1, 0 } } }, false },
        { "tex*prim", { { { CC_TEXEL0, 0, CC_IN3, 0 }, { CC_TEXEL0, 0, CC_IN3, 0 } } }, false },
        { "tex*shade+env", { { { CC_TEXEL0, 0, CC_IN1, CC_IN2 }, { CC_TEXEL0, 0, CC_IN1, 0 } } }, false },
        { "tex*prim+shade", { { { CC_TEXEL0, 0, CC_IN3, CC_IN1 }, { 0, 0, 0, CC_IN1 } } }, false },
        { "(1-tex)*shade", { { { CC_1, CC_TEXEL0, CC_IN1, 0 }, { 0, 0, 0, CC_1 } } }, false },
        { "lerp(t0,t1,prim)", { { { CC_TEXEL1, CC_TEXEL0, CC_IN3, CC_TEXEL0 }, { CC_TEXEL1, CC_TEXEL0, CC_IN3, CC_TEXEL0 } } }, false },
        { "t0*t1*shade 2cyc", { { { CC_TEXEL0, 0, CC_TEXEL1, 0 }, { CC_TEXEL0, 0, CC_TEXEL1, 0 } },
                               { { CC_COMBINED, 0, CC_IN1, 0 }, { CC_COMBINED, 0, CC_IN1, 0 } } }, true },
        { "tex*shade then lerp fog-ish env 2cyc", { { { CC_TEXEL0, 0, CC_IN1, 0 }, { CC_TEXEL0, 0, CC_IN1, 0 } },
                               { { CC_IN2, CC_COMBINED, CC_IN3, CC_COMBINED }, { 0, 0, 0, CC_COMBINED } } }, true },
        { "texA as rgb * shade", { { { CC_TEXEL0A, 0, CC_IN1, 0 }, { 0, 0, 0, CC_TEXEL0 } } }, false },
        { "tex1 only * shade", { { { CC_TEXEL1, 0, CC_IN1, 0 }, { CC_TEXEL1, 0, CC_IN1, 0 } } }, false },
        { "rgb t0, alpha t1", { { { CC_TEXEL0, 0, CC_IN1, 0 }, { CC_TEXEL1, 0, CC_IN1, 0 } } }, false },
        { "prim-env*tex+env", { { { CC_IN3, CC_IN2, CC_TEXEL0, CC_IN2 }, { CC_IN3, CC_IN2, CC_TEXEL0, CC_IN2 } } }, false },
    };
    int failures = 0, approx = 0;
    srand(1234);
    for (const Case& cs : cases) {
        Program* p = compile(cs.c, cs.two, true, 3);
        double worst = 0;
        bool anyapprox = false;
        for (int trial = 0; trial < 200; trial++) {
            const int nv = 6, isz = 4, stride = 12;
            float vb[nv * stride];
            float env[4], prm[4];
            for (int i = 0; i < 4; i++) { env[i] = frand(); prm[i] = frand(); }
            for (int v = 0; v < nv; v++) {
                float* in = vb + v * stride;
                for (int i = 0; i < 4; i++) { in[i] = frand(); in[4 + i] = env[i]; in[8 + i] = prm[i]; }
            }
            DrawPlan dp;
            uint8_t prim[nv * 4];
            plan(p, vb, stride, 0, nv, &dp, prim);
            anyapprox |= dp.approx;
            for (int v = 0; v < nv; v++)
                for (int k = 0; k < 8; k++) {
                    float t[2][4];
                    for (int i = 0; i < 4; i++) { t[0][i] = frand(); t[1][i] = frand(); }
                    float r[4], g[4];
                    ref_eval(cs.c, cs.two, vb + v * stride, isz, t, r);
                    gl_eval(dp, prim + v * 4, t, g);
                    for (int ch = 0; ch < 4; ch++) worst = fmax(worst, fabs(r[ch] - g[ch]));
                }
        }
        const bool ok = worst <= 3.0 / 255.0 || anyapprox;
        printf("%-40s max err %.4f%s%s\n", cs.name, worst, anyapprox ? " (approximated)" : "", ok ? "" : "  FAIL");
        if (!ok) failures++;
        if (anyapprox) approx++;
        destroy(p);
    }
    printf("%d failures, %d approximated of %d\n", failures, approx, (int)(sizeof(cases) / sizeof(cases[0])));
    return failures ? 1 : 0;
}
