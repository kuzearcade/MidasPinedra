/*
 * MidasPinedra: N64 colour combiner -> OpenGL 1.x texture environment (GL_COMBINE).
 *
 * Pinedra has no shaders. fast3d hands each draw a combiner (one or two cycles of
 * (A - B) * C + D per channel group) and per-vertex values for every non-texture input. The
 * combiner is expanded once into a polynomial over the texture samples, whose coefficients are
 * products of the inputs:  out = sum_m coef_m(inputs) * m(T0, T1).  For each draw the
 * coefficients are evaluated per vertex and the result mapped onto at most two texture units,
 * the vertex (primary) colour and one constant colour per unit.
 *
 * Original code for MidasPinedra, MIT licensed.
 */
#ifndef GFX_PINEDRA_CC_H
#define GFX_PINEDRA_CC_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace mpcc {

enum Src : uint8_t { SRC_TEXTURE, SRC_CONSTANT, SRC_PRIMARY, SRC_PREVIOUS };
enum Op : uint8_t { OP_COLOR, OP_ONE_MINUS_COLOR, OP_ALPHA, OP_ONE_MINUS_ALPHA };
enum Func : uint8_t { FN_REPLACE, FN_MODULATE, FN_ADD, FN_SUBTRACT, FN_INTERPOLATE };

struct Stage {
    uint8_t func;
    uint8_t src[3];
    uint8_t op[3];
    bool operator==(const Stage& o) const;
};

/* One draw's texture environment. */
struct DrawPlan {
    int nunits;           /* 0: no texturing (primary colour only), 1 or 2 */
    int unit_tex[2];      /* the fast3d texture (0 or 1) each unit samples, -1: a white dummy */
    Stage rgb[2], alpha[2];
    float konst[2][4];    /* GL_TEXTURE_ENV_COLOR per unit */
    bool approx;          /* something was approximated (see stats) */
};

struct Program;

/* c: fast3d's CCFeatures.c (cycle, group, A/B/C/D as SHADER_* codes). */
Program* compile(const uint8_t c[2][2][4], bool two_cycle, bool opt_alpha, int num_inputs);
void destroy(Program* p);
bool uses_texture(const Program* p, int tex);

/* vbuf: the draw's vertex floats, stride floats a vertex, inputs at input_off (num_inputs blocks
 * of 3 or 4 floats). Writes nverts RGBA bytes of primary colour. */
void plan(const Program* p, const float* vbuf, size_t stride, size_t input_off, size_t nverts,
          DrawPlan* out, uint8_t* primary_rgba, bool same_tex = false);

/* counters for MP_CC_STATS */
struct Stats { unsigned long long draws, approx_draws, notex_draws, two_unit_draws, aliased_draws; };
const Stats& stats();
/* prints the combiners drawn approximately, most often first */
void census(FILE* f);

} // namespace mpcc

#endif
