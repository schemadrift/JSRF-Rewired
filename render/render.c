/**
 * Xbox GPU rasterisation on the host GPU: the renderer. See render.h.
 *
 * Renderer backends plan, step 1: this file (until then render.c) holds the
 * renderer's logic and makes no GPU calls of its own; it talks to the GPU
 * through backend.h, answered by backend_gl.c (OpenGL 3.3 core), and names
 * nothing of OpenGL's but the GLSL it generates (step 6.5).
 *
 * Conventions:
 *  - Screen space is the Xbox GPU's: x right, y down, pixel centres at +0.5.
 *    The vertex shader maps y so the top of the surface is the top of the GL
 *    framebuffer; GL row 0 is therefore guest row height-1, and every upload
 *    and readback flips rows. Because the picture keeps its orientation, a
 *    triangle that is clockwise on screen is clockwise to GL as well, and the
 *    title's FRONT_FACE / CULL_FACE values (which are GL enums on the Xbox GPU)
 *    apply unchanged.
 *  - The Xbox GPU takes GL enums for depth/stencil functions, stencil ops, blend
 *    factors and equations, so those pass straight through.
 *  - Positions arrive as the executor's screen coordinates (x, y in pixels,
 *    z in depth units) with the clip-space w kept. x*w etc. is linear in
 *    clip space, so GL clips and interpolates perspective-correctly from it.
 *    Depth clamp stands in for the Xbox GPU's lack of near/far clipping.
 */
#include "render.h"
#include "host.h"                 /* the port's memory and write-watch */
#include <math.h>

#define SDL_MAIN_HANDLED
#include <SDL.h>
#include "backend.h"
#include "backend_ops.h"           /* rb_select */
#include "setups.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#if defined(_WIN32) || defined(PORT_LINUX)     /* (os/linux/include; tools/backend_test has its own stand-ins) */
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

/* ── context ──────────────────────────────────────────────────────────── */

static int s_state = -1;              /* -1 untried, 0 failed/off, 1 active */
static int s_scale = 1;               /* v87: internal resolution, see SC() */
static int s_msaa  = 1;               /* multisampled colour/depth (1 = off) */
static uint32_t s_white2d, s_whitecube, s_white_samp;   /* what a stage without a texture reads */
static uint64_t s_n_draws, s_n_tris, s_n_uploads, s_n_readbacks, s_n_texup;
static uint64_t s_n_gpucopy, s_n_present_reads, s_n_cpu_taken;
static uint32_t s_frame = 1;
#include "timing.h"               /* TM_NOW */

/* v312u: the see-through fix (before render_draw_raw) */
static void see_drawn(const RdState *st);
static void see_frame(void);
static uint32_t s_vis_n, s_vis_zero, s_vis_small;   /* v312v: the frame's visibility tests */
static int s_vis_log = -1;
static int s_see_on;
static void see_clear(uint32_t surf, uint32_t param);
static void see_flush(int why);                     /* v313v */

/* v187: the presented shape (window.c) */
void xbox_PresentFit(int cw, int ch, int *dw, int *dh);
int  xbox_PresentEdgeBars(void);      /* v213 */

/* v217b: on a wide menu that asks for it, the parts of the shown picture
 * outside the 4:3 middle are filled with the column just inside its edge,
 * stretched sideways: each row keeps its own colour out to the screen side.
 * Source rect sw x sh, shown at dx..dx+dw, y0..y1 (y1 < y0 when flipped). */
/* v224: k as it was for the frame being shown, taken when that frame was
 * flipped (ws_fill_latch), not the moment it is shown: the sides
 * stopped one frame after the menu did (the garage's character select) */
double ws_fill_latch(void);      /* v224b: the recomp's executor */
static double s_rf_k;                   /* the latched k for the paths without a GwFrame */

typedef struct GlProg {
    uint32_t id;
    /* For generated vertex programs: the program it was built from. */
    uint32_t key_hash, key_n;
    uint32_t (*key)[4];
    int exact;            /* built with each instruction rounded once (gen_vsh) */
    uint32_t serial;      /* step 6.3: which program this slot holds (render_vsh_new's handles) */
    uint32_t used;
    /* v103: the vertex source, and the twin linked with the fragment shader
     * that leaves depth to GL (early depth test), built when first needed */
    const char *vsrc; int vsrc_owned;
    struct GlProg *nz;
    /* what it was made from, for setups.h: the program with the general fragment shader (itself, for
     * one such), whether depth is left to the GPU, the combiner setup it was specialised to */
    const struct GlProg *base;
    int is_nz;
    const uint32_t *spec;
} GlProg;
static GlProg *P;                    /* the draw's program (pick_prog), for its pipeline */
static GlProg s_p_ff;                /* fixed function */
#define RD_VSH_PROGS 512             /* (the game has some 130) */
static GlProg s_p_vsh[RD_VSH_PROGS];
static uint32_t s_prog_clock;
static uint32_t s_draw_layout;     /* step 6.5: the draw's vertex layout (rb_layout) */
static RbLayoutDesc s_draw_layout_desc;

static const char *VS_FF =
"#version 330 core\n"
"layout(location=0) in vec4 i0;   layout(location=1) in vec4 i1;\n"
"layout(location=2) in vec4 i2;   layout(location=3) in vec4 i3;\n"
"layout(location=4) in vec4 i4;   layout(location=5) in vec4 i5;\n"
"layout(location=6) in vec4 i6;   layout(location=7) in vec4 i7;\n"
"layout(location=8) in vec4 i8;   layout(location=9) in vec4 i9;\n"
"layout(location=10) in vec4 i10; layout(location=11) in vec4 i11;\n"
"layout(location=12) in vec4 i12; layout(location=13) in vec4 i13;\n"
"layout(location=14) in vec4 i14; layout(location=15) in vec4 i15;\n"
"layout(std140) uniform VsDraw {\n"   /* step 6.5: render.c's CbVsDraw */
"  vec2 u_vp; float u_zs; float u_zbase;\n"
"  vec4 u_hud4;\n"
"  vec2 u_fogp; int u_scr; uint u_present;\n"
"  int u_fog_en; uint u_fog_mode;\n"
"};\n"
"#define u_hud u_hud4.xyz\n"
"layout(std140) uniform VsConst { vec4 u_c[192]; };\n"   /* step 6.5: a constant buffer */
/* step 6.5: fixed function's transforms (each object's) and lights as two constant buffers,
   laid out std140 (render.c's CbFfXform, CbFfLight) */
"layout(std140, row_major) uniform FfXform {\n"
"  mat4 u_comp; mat4 u_mv[4]; mat4 u_imv0; mat4 u_texm[4];\n"
"  vec4 u_texpl[16];\n"
"  ivec4 u_ffi; ivec4 u_tmon; ivec4 u_tgen[4];\n"
"};\n"
"layout(std140) uniform FfLight {\n"
"  vec4 u_samb; vec4 u_emis; uvec4 u_ffl;\n"
"  vec4 u_lamb[8]; vec4 u_ldif[8]; vec4 u_lspc[8]; vec4 u_lhalf[8];\n"
"  vec4 u_ldir[8]; vec4 u_lpos[8]; vec4 u_latt[8]; vec4 u_lrng[2];\n"
"};\n"
"#define u_skin u_ffi.x\n"
"#define u_malpha u_emis.w\n"
"#define u_cmat u_ffl.x\n"
"#define u_lmask u_ffl.y\n"
"#define u_spec int(u_ffl.z)\n"
"#ifdef OLD_CLIP\n"
"out vec4 v_d0; out vec4 v_d1; out vec4 v_t0; out vec4 v_t1; out vec4 v_t2;\n"
"out vec4 v_t3; out float v_fog;\n"
"out vec2 v_zw;\n"
"#else\n"
"noperspective out vec4 q_d0; noperspective out vec4 q_d1; noperspective out vec4 q_t0;\n"
"noperspective out vec4 q_t1; noperspective out vec4 q_t2; noperspective out vec4 q_t3;\n"
"noperspective out float q_fog; noperspective out float v_iw;\n"
"#endif\n"
"noperspective out float v_z; noperspective out float v_zr;\n"
"noperspective out float v_behind;\nflat out float v_flat;\n"
"vec4 V[16];\n"
"bool has(int a) { return ((u_present >> uint(a)) & 1u) != 0u; }\n"
"float fogf(float d) {\n"
"  if (u_fog_en == 0) return 1.0;\n"
"  float px = u_fogp.x, py = u_fogp.y, f;\n"
"  if (u_fog_mode == 0x800u || u_fog_mode == 0x802u) f = px + exp2(d * py * 16.0) - 1.5;\n"
"  else if (u_fog_mode == 0x801u || u_fog_mode == 0x803u) f = px + exp2(-d * d * py * py * 32.0) - 1.5;\n"
"  else f = px + d * py - 1.0;\n"
"  if (u_fog_mode == 0x802u || u_fog_mode == 0x803u || u_fog_mode == 0x804u) f = abs(f);\n"
"  if (isnan(f)) f = 1.0;\n"
"  return clamp(f, 0.0, 1.0);\n"
"}\n"
"void light(vec4 eye, inout vec4 d0, inout vec4 d1) {\n"
"  vec4 vd = d0, vs = d1;\n"
"  uint cm = u_cmat;\n"
"  uint em_src = cm & 3u, am_src = (cm >> 2) & 3u, df_src = (cm >> 4) & 3u, sp_src = (cm >> 6) & 3u;\n"
"  vec3 n = has(2) ? (u_imv0 * vec4(V[2].xyz, 0.0)).xyz : vec3(0.0, 0.0, -1.0);\n"
"  float l = length(n);\n"
"  if (l > 0.0) n /= l;\n"
"  vec3 c, sp = vec3(0.0);\n"
"  for (int k = 0; k < 3; k++) {\n"
"    float e = u_emis[k], am = u_samb[k];\n"
"    if (em_src == 1u) e = vd[k]; else if (em_src == 2u) e = vs[k];\n"
"    if (am_src == 1u) am *= vd[k]; else if (am_src == 2u) am *= vs[k];\n"
"    c[k] = e + am;\n"
"  }\n"
"  for (int i = 0; i < 8; i++) {\n"
"    uint mode = (u_lmask >> uint(2 * i)) & 3u;\n"
"    if (mode == 0u) continue;\n"
"    vec3 vp, hv;\n"
"    float att = 1.0;\n"
"    if (mode == 1u) { vp = u_ldir[i].xyz; hv = u_lhalf[i].xyz; }\n"
"    else {\n"
"      vp = u_lpos[i].xyz - eye.xyz;\n"
"      float d = length(vp);\n"
"      if (d > 0.0) vp /= d;\n"
"      float den = u_latt[i].x + u_latt[i].y * d + u_latt[i].z * d * d;\n"
"      att = den > 0.0 ? 1.0 / den : 1.0;\n"
"      float rng = u_lrng[i >> 2][i & 3];\n"
"      if (rng > 0.0 && d > rng) att = 0.0;\n"
"      hv = vec3(vp.xy, vp.z + 1.0);\n"
"      float hl = length(hv);\n"
"      if (hl > 0.0) hv /= hl;\n"
"    }\n"
"    float ndl = max(dot(n, vp), 0.0), ndh = max(dot(n, hv), 0.0);\n"
"    for (int k = 0; k < 3; k++) {\n"
"      float am = u_lamb[i][k], df = u_ldif[i][k];\n"
"      if (am_src == 1u) am *= vd[k]; else if (am_src == 2u) am *= vs[k];\n"
"      if (df_src == 1u) df *= vd[k]; else if (df_src == 2u) df *= vs[k];\n"
"      c[k] += att * (am + df * ndl);\n"
"      if (u_spec != 0 && ndl > 0.0) {\n"
"        float spc = u_lspc[i][k];\n"
"        if (sp_src == 1u) spc *= vd[k]; else if (sp_src == 2u) spc *= vs[k];\n"
"        sp[k] += att * spc * pow(ndh, 10.0);\n"
"      }\n"
"    }\n"
"  }\n"
"  d0.rgb = clamp(c, 0.0, 1.0);\n"
"  d1.rgb = clamp(sp, 0.0, 1.0);\n"
"  d0.a = (df_src == 1u) ? vd.a : (df_src == 2u ? vs.a : u_malpha);\n"
"}\n"
"void run_ff(out vec4 pos, out vec4 d0, out vec4 d1, out float fz, out vec4 t[4]) {\n"
"  vec4 P = V[0];\n"
"  vec4 eye = vec4(0.0), clip;\n"
"  int nmat = 1;\n"
"  if (u_skin == 1 || u_skin == 2) nmat = 2;\n"
"  else if (u_skin == 3 || u_skin == 4) nmat = 3;\n"
"  else if (u_skin == 5 || u_skin == 6) nmat = 4;\n"
"  if (nmat > 1) {\n"
"    vec4 wt = V[1], w = vec4(1.0, 0.0, 0.0, 0.0);\n"
"    float sum = 0.0;\n"
"    for (int i = 0; i < nmat - 1; i++) { w[i] = wt[i]; sum += wt[i]; }\n"
"    w[nmat - 1] = ((u_skin & 1) != 0) ? 1.0 - sum : wt[nmat - 1];\n"
"    for (int i = 0; i < nmat; i++) eye += w[i] * (u_mv[i] * P);\n"
"    clip = u_comp * eye;\n"
"  } else {\n"
"    eye = u_mv[0] * P;\n"
"    clip = u_comp * P;\n"
"  }\n"
"  pos = vec4(0.0, 0.0, 0.0, clip.w);\n"
"  if (clip.w != 0.0) pos.xyz = clip.xyz / clip.w + u_c[59].xyz;\n"
"  d0 = has(3) ? V[3] : vec4(1.0);\n"
"  d1 = has(4) ? V[4] : vec4(0.0);\n"
"#if FF_LIGHT\n"
"  light(eye, d0, d1);\n"
"#endif\n"
"#ifdef FOG_PER_VERTEX\n"
"  fz = abs(eye.z);\n"
"#else\n"
"  /* v130: signed, so it interpolates through the eye plane; the abs is\n"
"   * taken per pixel (u_fog_en 2) */\n"
"  fz = eye.z;\n"
"#endif\n"
"#if FF_TEXGEN\n"
"  bool need_n = false;\n"
"  for (int i = 0; i < 16; i++) {\n"
"    int g = u_tgen[i >> 2][i & 3];\n"
"    if (g == 0x2402 || g == 0x8511 || g == 0x8512) need_n = true;\n"
"  }\n"
"  vec3 en = vec3(0.0), refl = vec3(0.0);\n"
"  if (need_n) {\n"
"    en = (u_imv0 * vec4(V[2].xyz, 0.0)).xyz;\n"
"    float l = length(en);\n"
"    if (l > 0.0) en /= l;\n"
"    l = length(eye.xyz);\n"
"    vec3 ev = l > 0.0 ? eye.xyz / l : vec3(0.0);\n"
"    refl = ev - 2.0 * dot(en, ev) * en;\n"
"  }\n"
"#endif\n"
"  for (int i = 0; i < 4; i++) {\n"
"    vec4 tc = V[9 + i];\n"
"#if FF_TEXGEN\n"
"    for (int c = 0; c < 4; c++) {\n"
"      int g = u_tgen[i][c];\n"
"      vec4 pl = u_texpl[i * 4 + c];\n"
"      if (g == 0x2400) tc[c] = dot(pl, eye);\n"
"      else if (g == 0x2401) tc[c] = dot(pl, P);\n"
"      else if (g == 0x2402) {\n"
"        float m = 2.0 * sqrt(refl.x * refl.x + refl.y * refl.y + (refl.z + 1.0) * (refl.z + 1.0));\n"
"        if (c < 2) tc[c] = m > 0.0 ? refl[c] / m + 0.5 : 0.5;\n"
"      }\n"
"      else if (g == 0x8511) { if (c < 3) tc[c] = en[c]; }\n"
"      else if (g == 0x8512) { if (c < 3) tc[c] = refl[c]; }\n"
"    }\n"
"#endif\n"
"    if (u_tmon[i] != 0) tc = u_texm[i] * tc;\n"
"    t[i] = tc;\n"
"  }\n"
"}\n"
"void main() {\n"
"  vec4 pos, d0, d1, t[4];\n"
"  float fog, fz;\n"
"  V[0] = i0; V[1] = i1; V[2] = i2; V[3] = i3; V[4] = i4; V[5] = i5; V[6] = i6; V[7] = i7;\n"
"  V[8] = i8; V[9] = i9; V[10] = i10; V[11] = i11; V[12] = i12; V[13] = i13; V[14] = i14;\n"
"  V[15] = i15;\n"
"  run_ff(pos, d0, d1, fz, t);\n"
"#ifdef FOG_PER_VERTEX\n"
"  fog = fogf(fz);\n"
"#else\n"
"  /* v130: the fog coordinate itself, turned into the factor per pixel */\n"
"  fog = (u_fog_en != 0) ? (isnan(fz) ? 1.0e30 : fz) : 1.0;\n"
"#endif\n"
"  v_behind = (pos.w > 0.0) ? 0.0 : 1.0e6;\n"
"  v_flat = (u_scr != 0 || abs(pos.w - 1.0) < 1.0e-6) ? 1.0 : 0.0;\n"
"#ifdef OLD_CLIP\n"
"  float w = pos.w;\n"
"  gl_Position = vec4((pos.x * (2.0 / u_vp.x) - 1.0) * w,\n"
"                     (1.0 - pos.y * (2.0 / u_vp.y)) * w,\n"
"                     (pos.z * u_zs * 2.0 - 1.0) * w, w);\n"
"  v_zw = vec2(pos.z * u_zs * w, w);\n"
"  if (u_scr != 0) {\n"
"    /* screen space as given: flat, no w clip; depth from z alone */\n"
"    gl_Position = vec4(pos.x * (2.0 / u_vp.x) - 1.0, 1.0 - pos.y * (2.0 / u_vp.y),\n"
"                       pos.z * u_zs * 2.0 - 1.0, 1.0);\n"
"    v_zw = vec2(pos.z * u_zs, 1.0);\n"
"  }\n"
"#ifndef NO_ZCULL\n"
"  /* v103: the depth-range cull (v96) and the near-w cull as clip\n"
"   * distances -- linear in clip space, so exactly the true-depth test the\n"
"   * fragment shader did, without the discard that cost the early depth\n"
"   * test */\n"
"  gl_ClipDistance[0] = v_zw.x + 1.0e-4 * v_zw.y;\n"
"  gl_ClipDistance[1] = 1.0001 * v_zw.y - v_zw.x;\n"
"  gl_ClipDistance[2] = v_zw.y - 1.0e-3;\n"
"#endif\n"
"  v_d0 = d0; v_d1 = d1; v_t0 = t[0]; v_t1 = t[1]; v_t2 = t[2];\n"
"  v_t3 = t[3]; v_fog = fog;\n"
"#else\n"
"  float w = pos.w;\n"
"  vec3 ndc = vec3(pos.x * (2.0 / u_vp.x) - 1.0, 1.0 - pos.y * (2.0 / u_vp.y),\n"
"                  pos.z * u_zs * 2.0 - 1.0);\n"
"  float iw = (w > 0.0 || w < 0.0) ? 1.0 / w : 1.0;\n"
"  gl_Position = (w < 0.0) ? vec4(ndc * w, w) : vec4(ndc, 1.0);\n"
"  v_iw = iw;\n"
"  q_d0 = d0 * iw; q_d1 = d1 * iw; q_t0 = t[0] * iw; q_t1 = t[1] * iw;\n"
"  q_t2 = t[2] * iw; q_t3 = t[3] * iw; q_fog = fog * iw;\n"
"#endif\n"
"  /* v312k: the HUD scaled about its corner (or folded into it: hidden) */\n"
"  if (u_hud.z != 1.0) {\n"
"    vec2 c = vec2(u_hud.x, u_hud.y != 0.0 ? u_hud.y : (gl_Position.y >= 0.0 ? 1.0 : -1.0));\n"
"    gl_Position.xy = c * gl_Position.w + (gl_Position.xy - c * gl_Position.w) * u_hud.z;\n"
"  }\n"
"  v_z = pos.z; v_zr = pos.z - u_zbase;\n"
"}\n"
"\n";
static const char *VSH_HEAD =
"#version 330 core\n"
"layout(location=0) in vec4 i0;   layout(location=1) in vec4 i1;\n"
"layout(location=2) in vec4 i2;   layout(location=3) in vec4 i3;\n"
"layout(location=4) in vec4 i4;   layout(location=5) in vec4 i5;\n"
"layout(location=6) in vec4 i6;   layout(location=7) in vec4 i7;\n"
"layout(location=8) in vec4 i8;   layout(location=9) in vec4 i9;\n"
"layout(location=10) in vec4 i10; layout(location=11) in vec4 i11;\n"
"layout(location=12) in vec4 i12; layout(location=13) in vec4 i13;\n"
"layout(location=14) in vec4 i14; layout(location=15) in vec4 i15;\n"
"layout(std140) uniform VsDraw {\n"   /* step 6.5: render.c's CbVsDraw */
"  vec2 u_vp; float u_zs; float u_zbase;\n"
"  vec4 u_hud4;\n"
"  vec2 u_fogp; int u_scr; uint u_present;\n"
"  int u_fog_en; uint u_fog_mode;\n"
"};\n"
"#define u_hud u_hud4.xyz\n"
"layout(std140) uniform VsConst { vec4 u_c[192]; };\n"   /* step 6.5: a constant buffer */
"#ifdef OLD_CLIP\n"
"out vec4 v_d0; out vec4 v_d1; out vec4 v_t0; out vec4 v_t1; out vec4 v_t2;\n"
"out vec4 v_t3; out float v_fog;\n"
"out vec2 v_zw;\n"
"#else\n"
"noperspective out vec4 q_d0; noperspective out vec4 q_d1; noperspective out vec4 q_t0;\n"
"noperspective out vec4 q_t1; noperspective out vec4 q_t2; noperspective out vec4 q_t3;\n"
"noperspective out float q_fog; noperspective out float v_iw;\n"
"#endif\n"
"noperspective out float v_z; noperspective out float v_zr;\n"
"noperspective out float v_behind;\nflat out float v_flat;\n"
"float fogf(float d) {\n"
"  if (u_fog_en == 0) return 1.0;\n"
"  float px = u_fogp.x, py = u_fogp.y, f;\n"
"  if (u_fog_mode == 0x800u || u_fog_mode == 0x802u) f = px + exp2(d * py * 16.0) - 1.5;\n"
"  else if (u_fog_mode == 0x801u || u_fog_mode == 0x803u) f = px + exp2(-d * d * py * py * 32.0) - 1.5;\n"
"  else f = px + d * py - 1.0;\n"
"  if (u_fog_mode == 0x802u || u_fog_mode == 0x803u || u_fog_mode == 0x804u) f = abs(f);\n"
"  if (isnan(f)) f = 1.0;\n"
"  return clamp(f, 0.0, 1.0);\n"
"}\n"
"float finf() { return uintBitsToFloat(0x7F800000u); }\n"
"vec4 ucon(int i) { return (i < 0 || i >= 192) ? u_c[0] : u_c[i]; }\n"
"float rcc_(float x) {\n"
"  float f = 1.0 / x, af = abs(f);\n"
"  if (af < 5.42101e-20) f = (f < 0.0) ? -5.42101e-20 : 5.42101e-20;\n"
"  if (af > 1.884467e19) f = (f < 0.0) ? -1.884467e19 : 1.884467e19;\n"
"  return f;\n"
"}\n"
"vec4 exp_(float x) { float fl = floor(x); return vec4(exp2(fl), x - fl, exp2(x), 1.0); }\n"
"vec4 log_(float x) {\n"
"  float ax = abs(x);\n"
"  if (ax == 0.0) return vec4(-finf(), 1.0, -finf(), 1.0);\n"
"  float e = floor(log2(ax));\n"
"  return vec4(e, ax / exp2(e), log2(ax), 1.0);\n"
"}\n"
"vec4 lit_(vec4 c) {\n"
"  float nl = c.x > 0.0 ? c.x : 0.0, nh = c.y > 0.0 ? c.y : 0.0;\n"
"  float p = clamp(c.w, -127.9961, 127.9961);\n"
"  return vec4(1.0, nl, c.x > 0.0 ? pow(nh, p) : 0.0, 1.0);\n"
"}\n"
"vec4 min_(vec4 a, vec4 b) { return vec4(a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z, a.w < b.w ? a.w : b.w); }\n"
"vec4 max_(vec4 a, vec4 b) { return vec4(a.x >= b.x ? a.x : b.x, a.y >= b.y ? a.y : b.y, a.z >= b.z ? a.z : b.z, a.w >= b.w ? a.w : b.w); }\n"
"vec4 slt_(vec4 a, vec4 b) { return vec4(a.x < b.x ? 1.0 : 0.0, a.y < b.y ? 1.0 : 0.0, a.z < b.z ? 1.0 : 0.0, a.w < b.w ? 1.0 : 0.0); }\n"
"vec4 sge_(vec4 a, vec4 b) { return vec4(a.x >= b.x ? 1.0 : 0.0, a.y >= b.y ? 1.0 : 0.0, a.z >= b.z ? 1.0 : 0.0, a.w >= b.w ? 1.0 : 0.0); }\n"
"void main() {\n"
"  vec4 R0 = vec4(0.0), R1 = vec4(0.0), R2 = vec4(0.0), R3 = vec4(0.0), R4 = vec4(0.0);\n"
"  vec4 R5 = vec4(0.0), R6 = vec4(0.0), R7 = vec4(0.0), R8 = vec4(0.0), R9 = vec4(0.0);\n"
"  vec4 R10 = vec4(0.0), R11 = vec4(0.0), R12 = vec4(0.0);\n"
"  vec4 O3 = vec4(0.0, 0.0, 0.0, 1.0), O4 = vec4(0.0, 0.0, 0.0, 1.0), O5 = vec4(0.0);\n"
"  vec4 O1 = vec4(0.0), O2 = vec4(0.0), O6 = vec4(0.0), O7 = vec4(0.0), O8 = vec4(0.0);\n"
"  vec4 O9 = vec4(0.0, 0.0, 0.0, 1.0), O10 = vec4(0.0, 0.0, 0.0, 1.0);\n"
"  vec4 O11 = vec4(0.0, 0.0, 0.0, 1.0), O12 = vec4(0.0, 0.0, 0.0, 1.0);\n"
"  int a0 = 0;\n"
"  vec4 pos, d0, d1, t[4];\n"
"  float fog, fz;\n"
"\n";
static const char *VSH_TAIL =
"  pos = R12; d0 = O3; d1 = O4; fz = O5.x;\n"
"  t[0] = O9; t[1] = O10; t[2] = O11; t[3] = O12;\n"
"#ifdef FOG_PER_VERTEX\n"
"  fog = fogf(fz);\n"
"#else\n"
"  /* v130: the fog coordinate itself, turned into the factor per pixel */\n"
"  fog = (u_fog_en != 0) ? (isnan(fz) ? 1.0e30 : fz) : 1.0;\n"
"#endif\n"
"  v_behind = (pos.w > 0.0) ? 0.0 : 1.0e6;\n"
"  v_flat = (u_scr != 0 || abs(pos.w - 1.0) < 1.0e-6) ? 1.0 : 0.0;\n"
"#ifdef OLD_CLIP\n"
"  float w = pos.w;\n"
"  gl_Position = vec4((pos.x * (2.0 / u_vp.x) - 1.0) * w,\n"
"                     (1.0 - pos.y * (2.0 / u_vp.y)) * w,\n"
"                     (pos.z * u_zs * 2.0 - 1.0) * w, w);\n"
"  v_zw = vec2(pos.z * u_zs * w, w);\n"
"  if (u_scr != 0) {\n"
"    /* screen space as given: flat, no w clip; depth from z alone */\n"
"    gl_Position = vec4(pos.x * (2.0 / u_vp.x) - 1.0, 1.0 - pos.y * (2.0 / u_vp.y),\n"
"                       pos.z * u_zs * 2.0 - 1.0, 1.0);\n"
"    v_zw = vec2(pos.z * u_zs, 1.0);\n"
"  }\n"
"#ifndef NO_ZCULL\n"
"  /* v103: the depth-range cull (v96) and the near-w cull as clip\n"
"   * distances -- linear in clip space, so exactly the true-depth test the\n"
"   * fragment shader did, without the discard that cost the early depth\n"
"   * test */\n"
"  gl_ClipDistance[0] = v_zw.x + 1.0e-4 * v_zw.y;\n"
"  gl_ClipDistance[1] = 1.0001 * v_zw.y - v_zw.x;\n"
"  gl_ClipDistance[2] = v_zw.y - 1.0e-3;\n"
"#endif\n"
"  v_d0 = d0; v_d1 = d1; v_t0 = t[0]; v_t1 = t[1]; v_t2 = t[2];\n"
"  v_t3 = t[3]; v_fog = fog;\n"
"#else\n"
"  float w = pos.w;\n"
"  vec3 ndc = vec3(pos.x * (2.0 / u_vp.x) - 1.0, 1.0 - pos.y * (2.0 / u_vp.y),\n"
"                  pos.z * u_zs * 2.0 - 1.0);\n"
"  float iw = (w > 0.0 || w < 0.0) ? 1.0 / w : 1.0;\n"
"  gl_Position = (w < 0.0) ? vec4(ndc * w, w) : vec4(ndc, 1.0);\n"
"  v_iw = iw;\n"
"  q_d0 = d0 * iw; q_d1 = d1 * iw; q_t0 = t[0] * iw; q_t1 = t[1] * iw;\n"
"  q_t2 = t[2] * iw; q_t3 = t[3] * iw; q_fog = fog * iw;\n"
"#endif\n"
"  /* v312k: the HUD scaled about its corner (or folded into it: hidden) */\n"
"  if (u_hud.z != 1.0) {\n"
"    vec2 c = vec2(u_hud.x, u_hud.y != 0.0 ? u_hud.y : (gl_Position.y >= 0.0 ? 1.0 : -1.0));\n"
"    gl_Position.xy = c * gl_Position.w + (gl_Position.xy - c * gl_Position.w) * u_hud.z;\n"
"  }\n"
"  v_z = pos.z; v_zr = pos.z - u_zbase;\n"
"}\n"
"\n";

static const char *FS =
"#version 330 core\n"
"#ifdef OLD_CLIP\n"
"in vec4 v_d0; in vec4 v_d1; in vec4 v_t0; in vec4 v_t1; in vec4 v_t2;\n"
"in vec4 v_t3; in float v_fog;\n"
"in vec2 v_zw;\n"
"#else\n"
"noperspective in vec4 q_d0; noperspective in vec4 q_d1; noperspective in vec4 q_t0;\n"
"noperspective in vec4 q_t1; noperspective in vec4 q_t2; noperspective in vec4 q_t3;\n"
"noperspective in float q_fog; noperspective in float v_iw;\n"
"vec4 v_d0, v_d1, v_t0, v_t1, v_t2, v_t3; float v_fog;\n"
"#endif\n"
"noperspective in float v_z; noperspective in float v_zr;\n"
"noperspective in float v_behind;\nflat in float v_flat;\n"
"layout(std140) uniform PsDraw {\n"   /* step 6.5: render.c's CbPsDraw */
"  vec4 u_f0[8]; vec4 u_f1[8];\n"
"  vec4 u_fc0; vec4 u_fc1; vec4 u_fogc; vec4 u_poff4;\n"
"  vec4 u_bmat[4];\n"
"  vec2 u_bls[4]; vec2 u_tscale[4];\n"
"  int u_iscube[4]; int u_tvalid[4];\n"
"  uint u_cicw[8]; uint u_aicw[8];\n"
"  uint u_cocw[8]; uint u_aocw[8];\n"
"  int u_rc_on; uint u_final0; uint u_final1; uint u_control;\n"
"  uint u_sp; uint u_clipmode; uint u_afunc; uint u_osi;\n"
"  int u_atest; int u_aref; int u_zdirect; int u_bgfar;\n"
"  float u_zs2; float u_zfr;\n"
"};\n"
"#define u_poff u_poff4.xyz\n"
"/*SPEC*/\n"
"#ifndef ZTOL\n#define ZTOL 1.0e-3\n#endif\n"
"const float u_ztol = ZTOL;\n"
"out vec4 o_col;\n"
"layout(std140) uniform VsDraw {\n"   /* step 6.5: render.c's CbVsDraw */
"  vec2 u_vp; float u_zs; float u_zbase;\n"
"  vec4 u_hud4;\n"
"  vec2 u_fogp; int u_scr; uint u_present;\n"
"  int u_fog_en; uint u_fog_mode;\n"
"};\n"
"#define u_hud u_hud4.xyz\n"
"/* v130: the Xbox GPU applies its fog function per pixel to the interpolated\n"
" * fog coordinate. Done per vertex and clamped there, a big surface whose\n"
" * corners are all far away (JSRF's river, one quad) came out fogged\n"
" * everywhere, near parts included: a flat haze-coloured river. */\n"
"float fogf_px(float d) {\n"
"  float px = u_fogp.x, py = u_fogp.y, f;\n"
"  if (u_fog_mode == 0x800u || u_fog_mode == 0x802u) f = px + exp2(d * py * 16.0) - 1.5;\n"
"  else if (u_fog_mode == 0x801u || u_fog_mode == 0x803u) f = px + exp2(-d * d * py * py * 32.0) - 1.5;\n"
"  else f = px + d * py - 1.0;\n"
"  if (u_fog_mode == 0x802u || u_fog_mode == 0x803u || u_fog_mode == 0x804u) f = abs(f);\n"
"  if (isnan(f)) f = 1.0;\n"
"  return clamp(f, 0.0, 1.0);\n"
"}\n"
"uniform sampler2D u_s0; uniform sampler2D u_s1;\n"
"uniform sampler2D u_s2; uniform sampler2D u_s3;\n"
"uniform samplerCube u_c0; uniform samplerCube u_c1;\n"
"uniform samplerCube u_c2; uniform samplerCube u_c3;\n"
"vec4 R[16];\n"
"bool g_kill;\n"
"/* v312b: DXT1 see-through texels are (0,0,0,0); a filtered edge divided\n"
" * by its alpha has the visible texels' colour, without the dark rim */\n"
"vec4 unpm(int st, vec4 r) {\n"
"  if (u_tvalid[st] == 2 && r.a > 0.0 && r.a < 1.0) r.rgb = min(r.rgb / r.a, vec3(1.0));\n"
"  return r;\n"
"}\n"
"vec4 fetch(int st, vec4 c, sampler2D s2, samplerCube sc) {\n"
"  uint mode = (u_sp >> uint(st * 5)) & 31u;\n"
"  if (mode == 0u) return vec4(0.0, 0.0, 0.0, 1.0);\n"
"  if (mode == 1u || mode == 2u) {\n"
"    float q = c.w != 0.0 ? c.w : 1.0;\n"
"    return unpm(st, texture(s2, c.xy / q * u_tscale[st]));\n"
"  }\n"
"  if (mode == 3u) {\n"
"    if (u_iscube[st] != 0) return texture(sc, c.xyz);\n"
"    return unpm(st, texture(s2, c.xy * u_tscale[st]));\n"
"  }\n"
"  if (mode == 4u) return clamp(c, 0.0, 1.0);\n"
"  if (mode == 5u) {\n"
"    for (int j = 0; j < 4; j++) {\n"
"      bool ge = ((u_clipmode >> uint(st * 4 + j)) & 1u) != 0u;\n"
"      if (ge ? c[j] >= 0.0 : c[j] < 0.0) g_kill = true;\n"
"    }\n"
"    return vec4(0.0);\n"
"  }\n"
"  return vec4(0.0);\n"
"}\n"
"/* v104: bump environment mapping (stage modes 6 and 7), as xemu's psh.c:\n"
" * the previous stage's texel read as a signed (du, dv) from blue and\n"
" * green, turned by the stage's 2x2 matrix, offsets this stage's\n"
" * coordinates; mode 7 also scales by luminance */\n"
"float sgn3(float x) { x *= 255.0; return (x >= 128.0 ? x - 256.0 : x) / 127.0; }\n"
"vec4 bump(int st, vec4 src, vec4 c, sampler2D s2) {\n"
"  vec2 d = vec2(sgn3(src.b), sgn3(src.g));\n"
"  vec4 m = u_bmat[st];\n"
"  d = vec2(m.x * d.x + m.z * d.y, m.y * d.x + m.w * d.y);\n"
"#ifdef BUMP_OLD_LOD\n"
"  vec4 r = texture(s2, (c.xy + d) * u_tscale[st]);\n"
"#else\n"
"  /* v129: the mip level from the stage's own coordinates, not the\n"
"   * perturbed ones: the noise in (du, dv) changes from pixel to pixel, and\n"
"   * counted into the derivatives it pushed the lookup to the smallest mips,\n"
"   * one flat colour (JSRF's river at low camera angles) */\n"
"  vec2 uv0 = c.xy * u_tscale[st];\n"
"  vec4 r = textureGrad(s2, (c.xy + d) * u_tscale[st], dFdx(uv0), dFdy(uv0));\n"
"#endif\n"
"  if (((u_sp >> uint(st * 5)) & 31u) == 7u)\n"
"    r.rgb *= clamp(src.r * u_bls[st].x + u_bls[st].y, 0.0, 1.0);\n"
"  return r;\n"
"}\n"
"bool is_bump(int st) { uint m = (u_sp >> uint(st * 5)) & 31u; return m == 6u || m == 7u; }\n"
"float map_in(float x, uint b) {\n"
"  float p = max(x, 0.0);\n"
"  uint m = (b >> 5) & 7u;\n"
"  if (m == 0u) return p;\n"
"  if (m == 1u) return 1.0 - clamp(x, 0.0, 1.0);\n"
"  if (m == 2u) return 2.0 * p - 1.0;\n"
"  if (m == 3u) return -2.0 * p + 1.0;\n"
"  if (m == 4u) return p - 0.5;\n"
"  if (m == 5u) return -p + 0.5;\n"
"  if (m == 6u) return x;\n"
"  return -x;\n"
"}\n"
"float map_out(float x, uint m) {\n"
"  if (m == 0x08u) return x - 0.5;\n"
"  if (m == 0x10u) return x * 2.0;\n"
"  if (m == 0x18u) return (x - 0.5) * 2.0;\n"
"  if (m == 0x20u) return x * 4.0;\n"
"  if (m == 0x30u) return x * 0.5;\n"
"  return x;\n"
"}\n"
"vec3 rd_rgb(uint b) {\n"
"  vec4 r = R[int(b & 15u)];\n"
"  vec3 v = ((b & 0x10u) != 0u) ? vec3(r.a) : r.rgb;\n"
"  return vec3(map_in(v.x, b), map_in(v.y, b), map_in(v.z, b));\n"
"}\n"
"float rd_a(uint b) {\n"
"  vec4 r = R[int(b & 15u)];\n"
"  return map_in(((b & 0x10u) != 0u) ? r.a : r.b, b);\n"
"}\n"
"void main() {\n"
"#ifndef OLD_CLIP\n"
"  {\n"
"    float rw = 1.0 / v_iw;\n"
"    v_d0 = q_d0 * rw; v_d1 = q_d1 * rw; v_t0 = q_t0 * rw; v_t1 = q_t1 * rw;\n"
"    v_t2 = q_t2 * rw; v_t3 = q_t3 * rw; v_fog = q_fog * rw;\n"
"  }\n"
"#endif\n"
"  g_kill = false;\n"
"  vec4 t[4];\n"
"  t[0] = u_tvalid[0] != 0 || ((u_sp & 31u) >= 4u) ? fetch(0, v_t0, u_s0, u_c0) : vec4(1.0);\n"
"  t[1] = u_tvalid[1] != 0 || (((u_sp >> 5) & 31u) >= 4u) ? fetch(1, v_t1, u_s1, u_c1) : vec4(1.0);\n"
"  t[2] = u_tvalid[2] != 0 || (((u_sp >> 10) & 31u) >= 4u) ? fetch(2, v_t2, u_s2, u_c2) : vec4(1.0);\n"
"  t[3] = u_tvalid[3] != 0 || (((u_sp >> 15) & 31u) >= 4u) ? fetch(3, v_t3, u_s3, u_c3) : vec4(1.0);\n"
"  for (int i = 0; i < 4; i++) {\n"
"    uint mode = (u_sp >> uint(i * 5)) & 31u;\n"
"    if (mode == 0u) t[i] = vec4(0.0, 0.0, 0.0, 1.0);\n"
"  }\n"
"  if (is_bump(1) && u_tvalid[1] != 0) t[1] = bump(1, t[0], v_t1, u_s1);\n"
"  if (is_bump(2) && u_tvalid[2] != 0) {\n"
"    uint k = (u_osi >> 16) & 3u;\n"
"    t[2] = bump(2, k == 1u ? t[1] : t[0], v_t2, u_s2);\n"
"  }\n"
"  if (is_bump(3) && u_tvalid[3] != 0) {\n"
"    uint k = (u_osi >> 20) & 3u;\n"
"    t[3] = bump(3, k == 2u ? t[2] : (k == 1u ? t[1] : t[0]), v_t3, u_s3);\n"
"  }\n"
"  if (g_kill) discard;\n"
"  vec4 outc;\n"
"#ifdef SIMPLE_FS\n"
"  outc = v_d0;\n"
"  if (u_tvalid[0] != 0) outc *= t[0];\n"
"#else\n"
"  if (u_rc_on == 0) {\n"
"    outc = v_d0;\n"
"    if (u_tvalid[0] != 0) outc *= unpm(0, texture(u_s0, v_t0.xy * u_tscale[0]));\n"
"  } else {\n"
"    for (int i = 0; i < 16; i++) R[i] = vec4(0.0);\n"
"#ifdef FOG_PER_VERTEX\n"
"    R[3] = vec4(u_fogc.rgb, v_fog);\n"
"#else\n"
"    R[3] = vec4(u_fogc.rgb, u_fog_en != 0 ? fogf_px(u_fog_en == 2 ? abs(v_fog) : v_fog) : v_fog);\n"
"#endif\n"
"    R[4] = v_d0; R[5] = v_d1;\n"
"    R[8] = t[0]; R[9] = t[1]; R[10] = t[2]; R[11] = t[3];\n"
"    R[12].a = ((u_sp & 31u) != 0u) ? t[0].a : 1.0;\n"
"    uint n = min(u_control & 0xFFu, 8u);\n"
"    uint flags = u_control >> 8;\n"
"    for (uint s = 0u; s < n; s++) {\n"
"      uint icw = u_cicw[s], ocw = u_cocw[s], aicw = u_aicw[s], aocw = u_aocw[s];\n"
"      uint fl = ocw >> 12, afl = aocw >> 12;\n"
"      R[1] = u_f0[((flags & 0x010u) != 0u) ? s : 0u];\n"
"      R[2] = u_f1[((flags & 0x100u) != 0u) ? s : 0u];\n"
"      bool mux_cd = ((flags & 1u) != 0u) ? (R[12].a >= 0.5)\n"
"                  : ((int(R[12].a * 255.0) & 1) != 0);\n"
"      vec3 A = rd_rgb(icw >> 24), B = rd_rgb(icw >> 16);\n"
"      vec3 C = rd_rgb(icw >> 8),  D = rd_rgb(icw);\n"
"      float aA = rd_a(aicw >> 24), aB = rd_a(aicw >> 16);\n"
"      float aC = rd_a(aicw >> 8),  aD = rd_a(aicw);\n"
"      float dab = dot(A, B), dcd = dot(C, D);\n"
"      vec3 ab, cd, ms;\n"
"      for (int i = 0; i < 3; i++) {\n"
"        float pab = ((fl & 2u) != 0u) ? dab : A[i] * B[i];\n"
"        float pcd = ((fl & 1u) != 0u) ? dcd : C[i] * D[i];\n"
"        float sum = ((fl & 4u) != 0u) ? (mux_cd ? pcd : pab) : pab + pcd;\n"
"        ab[i] = clamp(map_out(pab, fl & 0x38u), -1.0, 1.0);\n"
"        cd[i] = clamp(map_out(pcd, fl & 0x38u), -1.0, 1.0);\n"
"        ms[i] = clamp(map_out(sum, fl & 0x38u), -1.0, 1.0);\n"
"      }\n"
"      float apab = aA * aB, apcd = aC * aD;\n"
"      float asum = ((afl & 4u) != 0u) ? (mux_cd ? apcd : apab) : apab + apcd;\n"
"      float aab = clamp(map_out(apab, afl & 0x38u), -1.0, 1.0);\n"
"      float acd = clamp(map_out(apcd, afl & 0x38u), -1.0, 1.0);\n"
"      float ams = clamp(map_out(asum, afl & 0x38u), -1.0, 1.0);\n"
"      uint d;\n"
"      d = (ocw >> 4) & 15u;\n"
"      if (d != 0u) { R[int(d)].rgb = ab; if ((fl & 0x80u) != 0u) R[int(d)].a = ab.b; }\n"
"      d = ocw & 15u;\n"
"      if (d != 0u) { R[int(d)].rgb = cd; if ((fl & 0x40u) != 0u) R[int(d)].a = cd.b; }\n"
"      d = (ocw >> 8) & 15u;\n"
"      if (d != 0u) R[int(d)].rgb = ms;\n"
"      d = (aocw >> 4) & 15u; if (d != 0u) R[int(d)].a = aab;\n"
"      d = aocw & 15u;        if (d != 0u) R[int(d)].a = acd;\n"
"      d = (aocw >> 8) & 15u; if (d != 0u) R[int(d)].a = ams;\n"
"      R[0] = vec4(0.0);\n"
"    }\n"
"    if (u_final0 != 0u || u_final1 != 0u) {\n"
"      uint ff = u_final1 & 0xFFu;\n"
"      R[1] = u_fc0; R[2] = u_fc1;\n"
"      vec3 a = ((ff & 0x40u) != 0u) ? vec3(1.0) - R[5].rgb : R[5].rgb;\n"
"      vec3 b = ((ff & 0x20u) != 0u) ? vec3(1.0) - R[12].rgb : R[12].rgb;\n"
"      R[14] = vec4(((ff & 0x80u) != 0u) ? clamp(a + b, 0.0, 1.0) : a + b, 0.0);\n"
"      vec3 E = rd_rgb(u_final1 >> 24), F = rd_rgb(u_final1 >> 16);\n"
"      R[15] = vec4(E * F, 0.0);\n"
"      vec3 A = rd_rgb(u_final0 >> 24), B = rd_rgb(u_final0 >> 16);\n"
"      vec3 C = rd_rgb(u_final0 >> 8),  D = rd_rgb(u_final0);\n"
"      outc.rgb = D + C * (vec3(1.0) - A) + B * A;\n"
"      outc.a = rd_a(u_final1 >> 8);\n"
"    } else {\n"
"      outc = R[12];\n"
"    }\n"
"  }\n"
"#endif\n"
"  outc = clamp(outc, 0.0, 1.0);\n"
"  if (u_atest != 0) {\n"
"    int v = int(outc.a * 255.0 + 0.5);\n"
"    bool pass = true;\n"
"    if ((u_afunc & 0xFFFu) == 0x200u) pass = false;\n"
"    else if ((u_afunc & 0xFFFu) == 0x201u) pass = v <  u_aref;\n"
"    else if ((u_afunc & 0xFFFu) == 0x202u) pass = v == u_aref;\n"
"    else if ((u_afunc & 0xFFFu) == 0x203u) pass = v <= u_aref;\n"
"    else if ((u_afunc & 0xFFFu) == 0x204u) pass = v >  u_aref;\n"
"    else if ((u_afunc & 0xFFFu) == 0x205u) pass = v != u_aref;\n"
"    else if ((u_afunc & 0xFFFu) == 0x206u) pass = v >= u_aref;\n"
"    /* v312u: the see-through fix's two halves of a draw: its solid\n"
"     * pixels, then its see-through ones */\n"
"    if ((u_afunc & 0x1000u) != 0u && outc.a <  0.95) pass = false;\n"
"    if ((u_afunc & 0x2000u) != 0u && outc.a >= 0.95) pass = false;\n"
"    if (!pass) discard;\n"
"  }\n"
"  o_col = outc;\n"
"#ifdef NZ_MARK\n  o_col = vec4(1.0, 0.0, 1.0, 1.0);\n#endif\n"
"#if !defined(NO_ZCULL) && !defined(OLD_CLIP)\n"
"  /* v96: NV097_SET_ZMIN_MAX_CONTROL CULL_NEAR_FAR (JSRF sets 1, the D3D\n"
"   * default): the chip drops a pixel whose depth falls outside 0..zmax, with\n"
"   * z interpolated linearly on screen -- as the software rasteriser does,\n"
"   * whose result for the traced beam (14 pixels) is the reference. */\n"
"  {\n"
"#ifdef OLD_CLIP\n"
"    /* the true depth here, z/w from perspective-interpolated clip-space z\n"
"     * and w -- right even on a triangle GL clipped, where screen z\n"
"     * interpolated on screen is not (the traced beam's near-plane slivers) */\n"
"    float zn = v_zw.x / v_zw.y;\n"
"    /* and the software rasteriser's near plane, w > 0.001: nothing real is\n"
"     * that close to the eye, and what lies along w = 0 projects to lines\n"
"     * across the whole screen (the beam's last slivers, run 96) */\n"
"    if (v_zw.y < 1.0e-3) discard;\n"
"#else\n"
"    float zn = v_z * u_zs2;\n"
"#endif\n"
"    if (zn < -1.0e-4 || zn > 1.0001) discard;\n"
"  }\n"
"#endif\n"
"  if (u_zdirect != 0 && v_behind <= 0.0) {\n"
"    float z = v_z;\n"
"    if (u_poff.x != 0.0)\n"
"      z += u_poff.y * max(abs(dFdx(v_z)), abs(dFdy(v_z))) + u_poff.z;\n"
"    /* v100: only while it agrees with the true depth here. On a triangle\n"
"     * GL clipped, the flags and screen z interpolated on screen can come\n"
"     * out as anything (run 99: the sky dome writing depth 0 over the\n"
"     * sewer floor, which then lost the depth test in rows). */\n"
"#ifdef OLD_CLIP\n"
"    float zt = v_zw.x / v_zw.y;\n"
"#else\n"
"    float zt = gl_FragCoord.z;\n"
"#endif\n"
"    gl_FragDepth = (abs(v_z * u_zs2 - zt) < u_ztol) ? clamp(z * u_zs2, 0.0, 1.0)\n"
"                                                     : gl_FragCoord.z;\n"
"  } else {\n"
"    gl_FragDepth = gl_FragCoord.z;\n"
"  }\n"
"#if !defined(NO_FRAGDEPTH)\n"
"  /* v200d: the backdrop at the far plane: behind every map piece, shown\n"
"   * only where nothing has been drawn */\n"
"  if (u_bgfar == 1) {\n"
"#ifdef WDEPTH\n"
"    gl_FragDepth = 0.0;\n"
"#else\n"
"    gl_FragDepth = 1.0;\n"
"#endif\n"
"    return;\n"
"  }\n"
"#endif\n"
"#if defined(WDEPTH) && !defined(NO_FRAGDEPTH)\n"
"  /* v197b: reversed depth from 1/w (RECOMP_GL_WDEPTH): a float buffer\n"
"   * keeps the same relative precision at any distance */\n"
"  {\n"
"#ifdef OLD_CLIP\n"
"    float zl = v_zw.x / v_zw.y, ww = v_zw.y;\n"
"#else\n"
"    float zl = v_z * u_zs2, ww = (v_iw != 0.0) ? 1.0 / v_iw : 1.0;\n"
"#endif\n"
"    /* v197e: two bands. Nearer than WDEPTH_NEAR (and everything 2D or\n"
"     * orthographic, every w 1): the title's own z, reversed, in 0.5..1, so\n"
"     * close things -- menus, the map screen, the HUD -- order exactly as on\n"
"     * the console whatever camera drew them. Further out: WDEPTH_NEAR/w in\n"
"     * 0..0.5, where z/w had run out of precision. Any projection puts its\n"
"     * near part in front of its far part, so the bands never disagree. */\n"
"    /* v207b: u_bgfar 2, a menu screen: the depth RECOMP_GL_WDEPTH=0\n"
"     * writes (worked out above), reversed over the whole range, 1 - d:\n"
"     * 1 - d/2 loses the last bit, and menu models sit a step apart.\n"
"     * v207d: from v_zr, the title's z less a base near the menu's range,\n"
"     * and u_zfr = zmax - base: small numbers, so equal z stays exactly\n"
"     * equal and ties go to the later draw as on the console (the third\n"
"     * graffiti button's icon drawn at its body's z); 1 - d over the range */\n"
"    if (u_bgfar == 2)\n"
"      gl_FragDepth = clamp((u_zfr - v_zr) * u_zs2, 0.0, 1.0);\n"
"    else\n"
"    gl_FragDepth = (v_flat > 0.5 || ww < WDEPTH_NEAR) ? 1.0 - 0.5 * clamp(zl, 0.0, 1.0)\n"
"                                                    : 0.5 * WDEPTH_NEAR / ww;\n"
"  }\n"
"#endif\n"
"}\n";

/* v94: RECOMP_GL_OLD_CLIP=1 builds every shader with OLD_CLIP defined: the
 * pre-v94 way of handing positions to GL (see the vertex shader tails). */
static int old_clip(void)
{
    /* v95: v94's screen-space positions made the spotlight band worse
     * (run 94), so the old way is the default again; RECOMP_GL_XEMU_CLIP=1
     * keeps the v94 path for comparison. */
    static int v = -1;
    if (v < 0)
        v = getenv("RECOMP_GL_XEMU_CLIP") == NULL;
    return v;
}

/* v96: RECOMP_GL_NO_ZCULL=1 keeps pixels outside the depth range (pre-v96) */
static int no_zcull(void)
{
    static int v = -1;
    if (v < 0)
        v = getenv("RECOMP_GL_NO_ZCULL") != NULL;
    return v;
}

/* v100: RECOMP_GL_ZDIRECT_CHECK=0 writes the title's depth even where it
 * disagrees with the true depth (pre-v100) */
static int no_zcheck(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RECOMP_GL_ZDIRECT_CHECK");
        v = e && !strcmp(e, "0");
    }
    return v;
}

/* v104, diagnostic: RECOMP_GL_SIMPLE_FS=1 replaces the register-combiner
 * part of the fragment shader with diffuse * texture 0 (wrong colours), to
 * measure what that part costs the GPU */
static int simple_fs(void)
{
    static int v = -1;
    if (v < 0)
        v = getenv("RECOMP_GL_SIMPLE_FS") != NULL;
    return v;
}

/* v129: RECOMP_GL_BUMP_LOD=0 picks a bump-mapped stage's mip level from the
 * perturbed coordinates (pre-v129) */
static int bump_old(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RECOMP_GL_BUMP_LOD");
        v = e && !strcmp(e, "0");
        fprintf(stderr, "[GL] bump-mapped stages: mip level from %s (RECOMP_GL_BUMP_LOD)\n",
                v ? "the perturbed coordinates" : "the unperturbed coordinates");
    }
    return v;
}

/* v197b: RECOMP_GL_WDEPTH (on by default since v197f, =0 off). Depth is stored as 0.001/w in a float depth
 * buffer (reversed: near is large), with every depth func flipped to match
 * and "far" cleared to 0. The tests give the same answers as with z/w, but
 * distant surfaces keep their precision; with z/w everything past a few
 * metres shares the last few thousand steps of the 24-bit range, and close
 * layers fight (the distant flicker, v197 in the software rasteriser). */
static int wdepth(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RECOMP_GL_WDEPTH");
        v = !(e && !strcmp(e, "0"));                 /* v197f: on by default */
        fprintf(stderr, "[GL] depth: %s (RECOMP_GL_WDEPTH)\n",
                v ? "reversed float, 1/w beyond the near band"
                  : "24-bit z, as the console stores it");
    }
    return v;
}

/* v197e: RECOMP_GL_WDEPTH_NEAR, the distance (w) out to which the title's
 * own z is kept (default 128 since v197f) */
static double wdepth_near(void)
{
    static double v = -1.0;
    if (v < 0.0) {
        const char *e = getenv("RECOMP_GL_WDEPTH_NEAR");
        v = e ? atof(e) : 128.0;                      /* v197f: menus need 128 */
        if (v < 0.01) v = 0.01;
        if (wdepth())
            fprintf(stderr, "[GL] title's z kept out to w %g, 1/w beyond"
                    " (RECOMP_GL_WDEPTH_NEAR)\n", v);
    }
    return v;
}

static uint32_t wdepth_func(uint32_t f)
{
    if (!wdepth()) return f;
    switch (f) {
    case RB_CMP_LESS:    return RB_CMP_GREATER;
    case RB_CMP_LEQUAL:  return RB_CMP_GEQUAL;
    case RB_CMP_GREATER: return RB_CMP_LESS;
    case RB_CMP_GEQUAL:  return RB_CMP_LEQUAL;
    default:         return f;
    }
}

/* v130: RECOMP_GL_FOG_VERTEX=1 works the fog factor out per vertex (pre-v130) */
static int fog_vertex(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RECOMP_GL_FOG_VERTEX");
        v = e && e[0] == '1';
        fprintf(stderr, "[GL] fog factor per %s (RECOMP_GL_FOG_VERTEX)\n", v ? "vertex" : "pixel");
    }
    return v;
}

/* The lines put after a shader's #version (RECOMP_GL_* switches that change
 * the shaders), or NULL for none; asked for at each compile, as before.
 * Renderer backends plan: the backend compiles, the renderer says what. */
static const char *shader_defs(void)
{
    if (old_clip() || no_zcull() || no_zcheck() || simple_fs() || bump_old() || fog_vertex() || wdepth()) {
        static char defs[192];
        static char wd[64];
        if (wdepth()) snprintf(wd, sizeof wd, "#define WDEPTH 1\n#define WDEPTH_NEAR %.6f\n", wdepth_near());
        else wd[0] = 0;
        snprintf(defs, sizeof defs, "%s%s%s%s%s%s%s", wd,
                 old_clip() ? "#define OLD_CLIP 1\n" : "",
                 no_zcull() ? "#define NO_ZCULL 1\n" : "",
                 no_zcheck() ? "#define ZTOL 1.0e30\n" : "",
                 simple_fs() ? "#define SIMPLE_FS 1\n" : "",
                 bump_old() ? "#define BUMP_OLD_LOD 1\n" : "",
                 fog_vertex() ? "#define FOG_PER_VERTEX 1\n" : "");
        return defs;
    }
    return NULL;
}

/* What else a cached program depends on, beyond its sources: one string
 * after another (in this order: the shader cache's file names) */
static int shader_salt(const char **out, int max)
{
    static char wd[48];
    int n = 0;
    if (old_clip() && n < max) out[n++] = "OLD_CLIP";
    if (no_zcull() && n < max) out[n++] = "NO_ZCULL";
    if (no_zcheck() && n < max) out[n++] = "NO_ZCHECK";
    if (simple_fs() && n < max) out[n++] = "SIMPLE_FS";
    if (bump_old() && n < max) out[n++] = "BUMP_OLD_LOD";
    if (fog_vertex() && n < max) out[n++] = "FOG_PER_VERTEX";
    if (wdepth() && n < max) {
        snprintf(wd, sizeof wd, "WDEPTH%.6f", wdepth_near());
        out[n++] = wd;
    }
    return n;
}

static void spec_purge(GlProg *base);
static GlProg *nz_twin(GlProg *p);
static uint32_t link_with(const char *vsrc) { return rb_program_build(vsrc, FS, 0); }

/* v103: FS without the gl_FragDepth write */
static const char *fs_nz(void)
{
    static char *src;
    if (!src) {
        const char *nl = strchr(FS, '\n') + 1;
        size_t n = strlen(FS) + 40;
        src = (char *)malloc(n + 40);
        if (!src)
            return FS;
        snprintf(src, n, "%.*s#define NO_FRAGDEPTH 1\n%s", (int)(nl - FS), FS, nl);
    }
    return src;
}


/* v78: fixed-function variants -- bit 0 lighting, bit 1 texgen -- so a batch
 * that needs neither runs a shader without them. */
static GlProg s_p_ffv[4];
static const char *ff_source(int key)
{
    static char *src[4];
    if (!src[key]) {
        const char *body = strchr(VS_FF, '\n') + 1;     /* after #version */
        size_t n = strlen(body) + 96;
        src[key] = (char *)malloc(n);
        if (!src[key])
            return VS_FF;
        snprintf(src[key], n, "#version 330 core\n#define FF_LIGHT %d\n#define FF_TEXGEN %d\n%s",
                 key & 1, (key >> 1) & 1, body);
    }
    return src[key];
}

static GlProg *ff_prog(int key)
{
    GlProg *p = &s_p_ffv[key & 3];
    if (key == 3)
        return &s_p_ff;
    if (!p->id) {
        p->id = link_with(ff_source(key & 3));
        if (!p->id)
            return &s_p_ff;
        p->vsrc = ff_source(key & 3);
    }
    return p;
}

static int build_program(void)
{
    int k;
    s_p_ff.id = link_with(ff_source(3));              /* the general one */
    if (!s_p_ff.id)
        return 0;
    s_p_ff.vsrc = ff_source(3);
    for (k = 0; k < 4; k++) {                 /* the variants, now not mid-game */
        GlProg *p = ff_prog(k);
        if (!wdepth()) nz_twin(p);
    }
    P = &s_p_ff;
    return 1;
}

/* ── v78: a vertex program as straight-line GLSL ─────────────────────────
 *
 * v77 interpreted the program in the shader -- a loop over a uniform array
 * of instructions, registers in indexed arrays. It was right but slow on the
 * GPU: dynamic indexing puts the registers in scratch memory, and the frame
 * took longer to draw than to submit (run 77: "present" 1-2 s of every 10,
 * waiting on the GPU). Each program is now translated once into its own
 * shader, registers as plain variables, every swizzle and mask fixed. */
static void gsrc(char *b, size_t n, uint32_t s)
{
    static const char L[] = "xyzw";
    uint32_t mux = s & 3u, sw = (s >> 3) & 255u, reg = (s >> 12) & 255u;
    char base[48];
    if (mux == 1)
        snprintf(base, sizeof base, "R%u", reg <= 12 ? reg : 0);
    else if (mux == 2)
        snprintf(base, sizeof base, "i%u", reg & 15u);
    else if ((s >> 11) & 1u)
        snprintf(base, sizeof base, "ucon(a0 + %u)", reg);
    else
        snprintf(base, sizeof base, "u_c[%u]", reg < 192 ? reg : 0);
    snprintf(b, n, "%s%s.%c%c%c%c%s", ((s >> 2) & 1u) ? "(-" : "", base,
             L[(sw >> 6) & 3], L[(sw >> 4) & 3], L[(sw >> 2) & 3], L[sw & 3],
             ((s >> 2) & 1u) ? ")" : "");
}

static void gmask(char *b, uint32_t m)
{
    int k = 0;
    if (m & 8) b[k++] = 'x';
    if (m & 4) b[k++] = 'y';
    if (m & 2) b[k++] = 'z';
    if (m & 1) b[k++] = 'w';
    b[k] = 0;
}

/* The exact variant (vs->exact): each instruction worked out in double precision and rounded to
 * float once, as the console's vertex unit gives it, where GLSL's float arithmetic rounds after
 * every multiply and add. The graffiti menu's selected icons: drawn by a program, an icon 1.8 depth
 * steps in front of its button came out level with it (the rounding of z/w near the far end of the
 * range is about two steps) and the button, drawn later, won; rounded once it is a step in front,
 * as on the console. Products of floats are exact in double. Used for the menu screens only
 * (doubles are slow on most GPUs); RECOMP_GL_EXACT_VSH=0 turns it off. */
static const char *VSH_EXACT =
"#extension GL_ARB_gpu_shader_fp64 : require\n"
"float drcp_(float x) { return x == 0.0 ? uintBitsToFloat(0x7F800000u) : float(1.0lf / double(x)); }\n"
"float drcc_(float x) {\n"
"  float f = float(1.0lf / double(x)), af = abs(f);\n"
"  if (af < 5.42101e-20) f = (f < 0.0) ? -5.42101e-20 : 5.42101e-20;\n"
"  if (af > 1.884467e19) f = (f < 0.0) ? -1.884467e19 : 1.884467e19;\n"
"  return f;\n"
"}\n";

static int exact_ok(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RECOMP_GL_EXACT_VSH");
        v = rb_caps()->fp64 && !(e && e[0] == '0');
        fprintf(stderr, "[GL] menu screens' vertex programs rounded once per instruction: %s\n",
                v ? "on (RECOMP_GL_EXACT_VSH=0 for off)" : rb_caps()->fp64 ? "off" : "off (no fp64 in shaders)");
    }
    return v;
}

static char *gen_vsh(const uint32_t (*prog)[4], int n, int exact)
{
    size_t cap = strlen(VSH_HEAD) + strlen(VSH_TAIL) + strlen(VSH_EXACT) + (size_t)n * 760 + 64, len = 0;
    char *out = (char *)malloc(cap);
    const char *nl = strchr(VSH_HEAD, '\n') + 1;   /* the #version line, which must come first */
    int k;
    if (!out)
        return NULL;
#define EMIT(...) do { len += (size_t)snprintf(out + len, cap - len, __VA_ARGS__); } while (0)
    if (exact)
        EMIT("%.*s%s%s", (int)(nl - VSH_HEAD), VSH_HEAD, VSH_EXACT, nl);
    else
        EMIT("%s", VSH_HEAD);
    for (k = 0; k < n; k++) {
        const uint32_t *I = prog[k];
        uint32_t mac = I[3] & 15u, ilu = (I[3] >> 4) & 7u, mm = (I[3] >> 7) & 15u;
        uint32_t im = (I[3] >> 11) & 15u, td = (I[3] >> 15) & 15u, om = (I[3] >> 19) & 15u;
        uint32_t oa = (I[0] >> 20) & 255u, oreg = (I[0] >> 28) & 1u, oilu = (I[0] >> 29) & 1u;
        char a[64], b[64], c[64], m1[8];
        gsrc(a, sizeof a, I[0]); gsrc(b, sizeof b, I[1]); gsrc(c, sizeof c, I[2]);
        EMIT("  { vec4 a = %s, b = %s, c = %s, mr = vec4(0.0), ir = vec4(0.0);\n", a, b, c);
        if (exact && (mac == 2 || mac == 3 || mac == 4 || mac == 5 || mac == 6 || mac == 7)) {
            switch (mac) {
            case 2: EMIT("    mr = vec4(dvec4(a) * dvec4(b));\n"); break;
            case 3: EMIT("    mr = vec4(dvec4(a) + dvec4(c));\n"); break;
            case 4: EMIT("    mr = vec4(dvec4(a) * dvec4(b) + dvec4(c));\n"); break;
            case 5: EMIT("    mr = vec4(float(dot(dvec3(a.xyz), dvec3(b.xyz))));\n"); break;
            case 6: EMIT("    mr = vec4(float(dot(dvec3(a.xyz), dvec3(b.xyz)) + double(b.w)));\n"); break;
            default: EMIT("    mr = vec4(float(dot(dvec4(a), dvec4(b))));\n"); break;
            }
        } else
        switch (mac) {
        case 0: break;
        case 2: EMIT("    mr = a * b;\n"); break;
        case 3: EMIT("    mr = a + c;\n"); break;
        case 4: EMIT("    mr = a * b + c;\n"); break;
        case 5: EMIT("    mr = vec4(dot(a.xyz, b.xyz));\n"); break;
        case 6: EMIT("    mr = vec4(dot(a.xyz, b.xyz) + b.w);\n"); break;
        case 7: EMIT("    mr = vec4(dot(a, b));\n"); break;
        case 8: EMIT("    mr = vec4(1.0, a.y * b.y, a.z, b.w);\n"); break;
        case 9: EMIT("    mr = min_(a, b);\n"); break;
        case 10: EMIT("    mr = max_(a, b);\n"); break;
        case 11: EMIT("    mr = slt_(a, b);\n"); break;
        case 12: EMIT("    mr = sge_(a, b);\n"); break;
        case 13: EMIT("    mr = a; a0 = int(floor(a.x + 0.001));\n"); break;
        default: EMIT("    mr = a;\n"); break;              /* mov, and the unknown ones */
        }
        switch (ilu) {
        case 0: break;
        case 2: EMIT(exact ? "    ir = vec4(drcp_(c.x));\n" : "    ir = vec4(c.x == 0.0 ? finf() : 1.0 / c.x);\n"); break;
        case 3: EMIT(exact ? "    ir = vec4(drcc_(c.x));\n" : "    ir = vec4(rcc_(c.x));\n"); break;
        case 4: EMIT("    ir = vec4(1.0 / sqrt(abs(c.x)));\n"); break;
        case 5: EMIT("    ir = exp_(c.x);\n"); break;
        case 6: EMIT("    ir = log_(c.x);\n"); break;
        case 7: EMIT("    ir = lit_(c);\n"); break;
        default: EMIT("    ir = c;\n"); break;
        }
        if (mac && mac != 13 && mm && td <= 12) {
            gmask(m1, mm);
            EMIT("    R%u.%s = mr.%s;\n", td, m1, m1);
        }
        if (ilu && im) {
            uint32_t it = mac ? 1u : td;
            if (it <= 12) {
                gmask(m1, im);
                EMIT("    R%u.%s = ir.%s;\n", it, m1, m1);
            }
        }
        if (om && oreg) {
            gmask(m1, om);
            if (oa == 0)
                EMIT("    R12.%s = %s.%s;\n", m1, oilu ? "ir" : "mr", m1);
            else if (oa < 13)
                EMIT("    O%u.%s = %s.%s;\n", oa, m1, oilu ? "ir" : "mr", m1);
        }
        EMIT("  }\n");
        if (len + 700 > cap)
            break;
    }
    EMIT("%s", VSH_TAIL);
#undef EMIT
    return out;
}

static uint32_t vsh_hash(const uint32_t (*prog)[4], int n)
{
    uint32_t h = 2166136261u;
    int k, j;
    for (k = 0; k < n; k++)
        for (j = 0; j < 4; j++)
            h = (h ^ prog[k][j]) * 16777619u;
    return h ^ (uint32_t)n;
}

static uint32_t s_vsh_serial;

static GlProg *vsh_find(const uint32_t (*prog)[4], int n, int build, int exact)
{
    uint32_t h = vsh_hash(prog, n);
    int i, victim = 0;
    exact = exact && exact_ok();
    for (i = 0; i < RD_VSH_PROGS; i++) {
        GlProg *p = &s_p_vsh[i];
        if (p->id && p->key_hash == h && p->key_n == (uint32_t)n && p->exact == exact
                && !memcmp(p->key, prog, (size_t)n * 16)) {
            p->used = ++s_prog_clock;
            return p;
        }
        if (!s_p_vsh[i].id || s_p_vsh[i].used < s_p_vsh[victim].used)
            victim = i;
    }
    if (!build)
        return NULL;
    {
        static int fails;
        GlProg *p = &s_p_vsh[victim];
        char *src = gen_vsh(prog, n, exact);
        uint32_t id = src ? link_with(src) : 0;
        if (!id) {
            if (fails++ < 4)
                fprintf(stderr, "[GL] vertex program (%d instructions) did not build. Source:\n%s\n", n, src ? src : "");
            free(src);
            return NULL;
        }
        if (p->id) {
            if (P == p || (p->nz && P == p->nz)) P = &s_p_ff;
            rb_program_delete(p->id);
            free(p->key);
            if (p->nz && p->nz != p) {
                rb_program_delete(p->nz->id);
                free(p->nz);
            }
            spec_purge(p);
            if (p->vsrc_owned)
                free((void *)p->vsrc);
        }
        memset(p, 0, sizeof *p);
        p->id = id;
        p->key = (uint32_t (*)[4])malloc((size_t)n * 16);
        if (p->key)
            memcpy(p->key, prog, (size_t)n * 16);
        p->key_hash = h;
        p->key_n = (uint32_t)n;
        p->exact = exact;
        p->serial = ++s_vsh_serial;
        p->used = ++s_prog_clock;
        p->vsrc = src; p->vsrc_owned = 1;      /* kept for the twin */
        return p;
    }
}

/* v103: the program to draw with -- p itself when the fragment shader is to
 * write the title's depth, else p's twin whose shader leaves depth to GL, so
 * the GPU tests depth before shading (see zdirect_wanted in the recomp's executor).
 * RECOMP_GL_NZ_TWINS=0 always uses p (pre-v103). */
static GlProg *nz_twin(GlProg *p)
{
    if (!p->nz) {
        GlProg *q = (GlProg *)calloc(1, sizeof *q);
        p->nz = p;                              /* p itself, should it not build */
        if (q && (q->id = rb_program_build(p->vsrc, fs_nz(), p->id)) != 0) {
            q->base = p;
            q->is_nz = 1;
            p->nz = q;
        } else
            free(q);
    }
    return p->nz;
}

static int wants_nz(const RdState *st)
{
    static int direct = -1, twins = -1;
    if (direct < 0) {
        const char *e = getenv("RECOMP_GL_FRAGDEPTH");
        direct = !(e && !strcmp(e, "0"));
        e = getenv("RECOMP_GL_NZ_TWINS");
        twins = !(e && !strcmp(e, "0"));
    }
    return twins && !(direct && !st->zdirect_off) && !wdepth() && st->bg_far != 1;
}

/* v105: fragment shaders specialised to the combiner setup. The general
 * shader runs the register combiners as a loop over uniforms, reading and
 * writing its sixteen registers through run-time indices, and at 3x that
 * cost the GPU 4-5 ms a frame (run 104: with RECOMP_GL_SIMPLE_FS=1, the
 * frames came in even). Here the same source has the stage words as
 * constants and the stage loop written out, so every register index is
 * known when it compiles and the compiler folds the rest away. One program
 * per vertex shader, depth variant and combiner setup, built on first use
 * (and kept in the shader cache). RECOMP_GL_RC_SPECIAL=0 keeps the general
 * shader. */
/* v106: 1024 entries with a 16-slot probe was far too few: Shibuya
 * terminal needs thousands of vertex shader x combiner pairs, and entries
 * were evicted and loaded back from the shader cache all the time (run 105:
 * 18,000 cache loads in about a minute, frames at 55 ms). */
#define SPEC_N 16384
#define SPEC_PROBE 64
#define SPEC_KEY SETUP_KEY
typedef struct {
    GlProg *base; int nz;
    uint32_t key[SPEC_KEY];
    GlProg *prog;            /* NULL: built and failed */
    uint32_t used;
    int live;
} SpecEnt;
static SpecEnt s_spec[SPEC_N];
static unsigned s_spec_built, s_spec_failed, s_spec_evicted, s_spec_live, s_spec_new;
static uint32_t s_spec_clock;

static int spec_on(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RECOMP_GL_RC_SPECIAL");
        v = !(e && !strcmp(e, "0"));
    }
    return v;
}

static void spec_key(const RdState *st, uint32_t k[SPEC_KEY])
{
    uint32_t n = st->rc.control & 0xFF, i;
    if (n > 8) n = 8;
    memset(k, 0, SPEC_KEY * 4);
    k[0] = st->rc.control;
    k[1] = st->rc.final0;
    k[2] = st->rc.final1;
    k[3] = n;
    k[4] = 0;
    for (i = 0; i < n; i++) {
        k[5 + i] = st->rc.color_icw[i];
        k[13 + i] = st->rc.alpha_icw[i];
        k[21 + i] = st->rc.color_ocw[i];
        k[29 + i] = st->rc.alpha_ocw[i];
    }
}

/* text replace, once; returns a new string (or NULL) */
static char *str_rep(const char *src, const char *old, const char *new_)
{
    const char *at = strstr(src, old);
    size_t a, lo, ln, ls;
    char *out;
    if (!at) return NULL;
    a = (size_t)(at - src); lo = strlen(old); ln = strlen(new_); ls = strlen(src);
    out = (char *)malloc(ls - lo + ln + 1);
    if (!out) return NULL;
    memcpy(out, src, a);
    memcpy(out + a, new_, ln);
    memcpy(out + a + ln, at + lo, ls - a - lo + 1);
    return out;
}

static char *spec_src(const char *fs, const uint32_t k[SPEC_KEY])
{
    char buf[1024], *cur, *nx;
    const char *hdr = "    for (uint s = 0u; s < n; s++) {\n";
    const char *tail = "      R[0] = vec4(0.0);\n    }\n";
    const char *h, *t;
    size_t blen, cap, len;
    uint32_t n = k[3], i;
    char *body, *unrolled;

#define REPL(o, nw) do { nx = str_rep(cur, (o), (nw)); if (!nx) { free(cur); return NULL; } \
                         free(cur); cur = nx; } while (0)
    cur = (char *)malloc(strlen(fs) + 1);
    if (!cur) return NULL;
    strcpy(cur, fs);
    /* step 6.5: the combiner's words become constants; their members of PsDraw are renamed (the
     * block's layout stays the same) and the constants follow the block */
    REPL("  uint u_cicw[8]; uint u_aicw[8];\n", "  uint p_cicw[8]; uint p_aicw[8];\n");
    REPL("  uint u_cocw[8]; uint u_aocw[8];\n", "  uint p_cocw[8]; uint p_aocw[8];\n");
    REPL("  int u_rc_on; uint u_final0; uint u_final1; uint u_control;\n",
         "  int p_rc_on; uint p_final0; uint p_final1; uint p_control;\n");
    {
        char *cb = (char *)malloc(2048);
        int o;
        if (!cb) { free(cur); return NULL; }
        o = snprintf(cb, 2048, "const int u_rc_on = 1;\n"
                     "const uint u_cicw[8] = uint[8](%uu,%uu,%uu,%uu,%uu,%uu,%uu,%uu);\n"
                     "const uint u_aicw[8] = uint[8](%uu,%uu,%uu,%uu,%uu,%uu,%uu,%uu);\n",
                     k[5], k[6], k[7], k[8], k[9], k[10], k[11], k[12],
                     k[13], k[14], k[15], k[16], k[17], k[18], k[19], k[20]);
        o += snprintf(cb + o, 2048 - (size_t)o,
                      "const uint u_cocw[8] = uint[8](%uu,%uu,%uu,%uu,%uu,%uu,%uu,%uu);\n"
                      "const uint u_aocw[8] = uint[8](%uu,%uu,%uu,%uu,%uu,%uu,%uu,%uu);\n"
                      "const uint u_final0 = %uu; const uint u_final1 = %uu; const uint u_control = %uu;\n",
                      k[21], k[22], k[23], k[24], k[25], k[26], k[27], k[28],
                      k[29], k[30], k[31], k[32], k[33], k[34], k[35], k[36], k[1], k[2], k[0]);
        (void)o;
        nx = str_rep(cur, "/*SPEC*/\n", cb);
        free(cb);
        if (!nx) { free(cur); return NULL; }
        free(cur);
        cur = nx;
    }
#undef REPL
    /* the stage loop, written out */
    h = strstr(cur, hdr);
    t = h ? strstr(h, tail) : NULL;
    if (!h || !t) { free(cur); return NULL; }
    blen = (size_t)(t - (h + strlen(hdr))) + strlen("      R[0] = vec4(0.0);\n");
    body = (char *)malloc(blen + 1);
    if (!body) { free(cur); return NULL; }
    memcpy(body, h + strlen(hdr), blen); body[blen] = 0;
    cap = (blen + 64) * (n + 1) + 64;
    unrolled = (char *)malloc(cap);
    if (!unrolled) { free(body); free(cur); return NULL; }
    len = 0; unrolled[0] = 0;
    for (i = 0; i < n; i++)
        len += (size_t)snprintf(unrolled + len, cap - len, "    { const uint s = %uu;\n%s    }\n", i, body);
    free(body);
    {
        size_t pre = (size_t)(h - cur), post = strlen(t + strlen(tail));
        char *out = (char *)malloc(pre + len + post + 1);
        if (!out) { free(unrolled); free(cur); return NULL; }
        memcpy(out, cur, pre);
        memcpy(out + pre, unrolled, len);
        memcpy(out + pre + len, t + strlen(tail), post + 1);
        free(unrolled); free(cur);
        return out;
    }
}

static void spec_purge(GlProg *base)
{
    int i;
    for (i = 0; i < SPEC_N; i++)
        if (s_spec[i].live && s_spec[i].base == base) {
            if (s_spec[i].prog) {
                if (P == s_spec[i].prog) P = &s_p_ff;
                rb_program_delete(s_spec[i].prog->id);
                free(s_spec[i].prog);
            }
            s_spec[i].live = 0;
            s_spec_live--;
        }
}

static GlProg *spec_prog(GlProg *p, int nz, const uint32_t k[SPEC_KEY])
{
    GlProg *z = nz ? nz_twin(p) : p;           /* the general one: drawn with until this one is ready */
    uint32_t h = 2166136261u;
    int i, slot, victim = -1;
    SpecEnt *e;
    char *src;
    GlProg *q;
    for (i = 0; i < SPEC_KEY; i++) h = (h ^ k[i]) * 16777619u;
    h ^= (uint32_t)(uintptr_t)p * 2654435761u ^ (uint32_t)nz;
    for (i = 0; i < SPEC_PROBE; i++) {
        slot = (int)((h + (uint32_t)i) & (SPEC_N - 1));
        e = &s_spec[slot];
        /* v107: an empty slot always beats evicting a live one (v105/v106
         * evicted a live entry whenever one came first in the probe, so the
         * table stayed almost empty while thousands were rebuilt) */
        if (!e->live) { if (victim < 0 || s_spec[victim].live) victim = slot; continue; }
        if (e->base == p && e->nz == nz && !memcmp(e->key, k, sizeof e->key)) {
            e->used = ++s_spec_clock;
            return e->prog ? e->prog : z;
        }
        if (victim < 0 || (s_spec[victim].live && e->used < s_spec[victim].used))
            victim = slot;
    }
    e = &s_spec[victim];
    if (e->live && e->prog) {
        if (P == e->prog) P = &s_p_ff;
        rb_program_delete(e->prog->id);
        free(e->prog);
    }
    if (e->live) s_spec_evicted++; else s_spec_live++;
    s_spec_new++;
    memset(e, 0, sizeof *e);
    e->live = 1; e->base = p; e->nz = nz; memcpy(e->key, k, sizeof e->key);
    e->used = ++s_spec_clock;
    src = spec_src(nz ? fs_nz() : FS, k);
    if (src && getenv("RECOMP_GL_DUMP_SPEC") && s_spec_built < 2)
        fprintf(stderr, "[GL] specialised fragment shader:\n%s\n", src);
    q = src ? (GlProg *)calloc(1, sizeof *q) : NULL;
    if (q && (q->id = rb_program_build(p->vsrc, src, z->id)) != 0) {
        q->base = p;
        q->is_nz = nz;
        q->spec = e->key;
        e->prog = q;
        if (s_spec_built++ == 0)
            fprintf(stderr, "[GL] fragment shaders specialised to each combiner setup"
                    " (RECOMP_GL_RC_SPECIAL=0 for the general one)\n");
    } else {
        free(q);
        if (s_spec_failed++ < 3)
            fprintf(stderr, "[GL] a specialised fragment shader did not build;"
                    " that setup keeps the general one\n");
    }
    free(src);
    return e->prog ? e->prog : z;
}

/* the program to draw with: p's variant for the draw's depth and combiners */
static GlProg *pick_prog(GlProg *p, const RdState *st)
{
    const int nz = wants_nz(st);
    uint32_t k[SPEC_KEY];
    if (!spec_on() || !st->rc_seen)
        return nz ? nz_twin(p) : p;
    spec_key(st, k);
    return spec_prog(p, nz, k);
}


/* Step 6.3: the programs Direct3D created, by handle. A draw names its program by handle, so the
 * program it runs is looked up in O(1): the GL program each variant (usual, exact) was last built
 * into, still valid while that slot holds the same build (serial). Only the first draw, or one after
 * the slot was given to another program, goes to vsh_find. */
typedef struct {
    uint32_t (*w)[4];
    int      n;
    uint32_t name[2];        /* setups.h */
    GlProg  *p[2];
    uint32_t ser[2];
    uint32_t cmask[6];       /* the constants it reads (bit r: c[r]); all with a0-relative reads */
} VshObj;
#define RD_VSH_OBJS 1024
static VshObj s_vobj[RD_VSH_OBJS];
static int s_vobj_free[RD_VSH_OBJS], s_vobj_nfree = -1;
static volatile unsigned s_vobj_made;        /* how many ever: setups wait for theirs (setups_ahead) */
static SDL_SpinLock s_vobj_lock;            /* shaders may be made on a loading thread */

/* The constants a packed program reads (gsrc's reading of a source: mux 3 is c[reg], or with the
 * relative bit c[a0 + reg], which may be any of them) */
static void vsh_constant_mask(const uint32_t (*w)[4], int n, uint32_t m[6])
{
    int k, j;
    memset(m, 0, 6 * sizeof *m);
    for (k = 0; k < n; k++)
        for (j = 0; j < 3; j++) {
            uint32_t s = w[k][j] & 0xFFFFFu, reg = (s >> 12) & 255u;
            if ((s & 3u) != 3u)
                continue;
            if ((s >> 11) & 1u) {
                memset(m, 0xFF, 6 * sizeof *m);
                return;
            }
            if (reg < VSH_CONSTANTS)
                m[reg >> 5] |= 1u << (reg & 31);
        }
}

static void vobj_init(void)                 /* handle 0 is "none" */
{
    int h;
    for (h = RD_VSH_OBJS - 1; h > 0; h--)
        s_vobj_free[RD_VSH_OBJS - 1 - h] = h;
    s_vobj_nfree = RD_VSH_OBJS - 1;
}

int render_vsh_new(const uint32_t (*prog)[4], int n)
{
    VshObj *o;
    int h;
    uint32_t (*w)[4];
    if (n <= 0 || n > VSH_SLOTS || !(w = (uint32_t (*)[4])malloc((size_t)n * 16)))
        return 0;
    memcpy(w, prog, (size_t)n * 16);
    SDL_AtomicLock(&s_vobj_lock);
    if (s_vobj_nfree < 0)
        vobj_init();
    if (!s_vobj_nfree) {
        SDL_AtomicUnlock(&s_vobj_lock);
        free(w);
        return 0;
    }
    h = s_vobj_free[--s_vobj_nfree];
    o = &s_vobj[h];
    o->n = n;
    o->p[0] = o->p[1] = NULL;
    vsh_constant_mask(w, n, o->cmask);
    setups_program(w, n, o->name);
    o->w = w;
    s_vobj_made++;
    SDL_AtomicUnlock(&s_vobj_lock);
    return h;
}

void render_vsh_free(int h)
{
    uint32_t (*w)[4];
    if (h <= 0 || h >= RD_VSH_OBJS || !s_vobj[h].w)
        return;
    SDL_AtomicLock(&s_vobj_lock);
    w = s_vobj[h].w;
    memset(&s_vobj[h], 0, sizeof s_vobj[h]);
    s_vobj_free[s_vobj_nfree++] = h;
    SDL_AtomicUnlock(&s_vobj_lock);
    free(w);
}

const uint32_t (*render_vsh_words(int h, int *n))[4]
{
    if (h <= 0 || h >= RD_VSH_OBJS || !s_vobj[h].w)
        return NULL;
    *n = s_vobj[h].n;
    return (const uint32_t (*)[4])s_vobj[h].w;
}

static GlProg *vsh_of(int h, int exact)
{
    VshObj *o = &s_vobj[h];
    GlProg *p;
    int e = exact && exact_ok();
    p = o->p[e];
    if (p && p->id && p->serial == o->ser[e]) {
        p->used = ++s_prog_clock;
        return p;
    }
    p = vsh_find((const uint32_t (*)[4])o->w, o->n, 1, e);
    o->p[e] = p;
    o->ser[e] = p ? p->serial : 0;
    return p;
}

int render_prepare_vsh_handle(int h, int exact)
{
    if (s_state != 1 || h <= 0 || h >= RD_VSH_OBJS || !s_vobj[h].w)
        return 0;
    return vsh_of(h, exact) != NULL;
}

/* ── setups known (setups.h) ───────────────────────────────────────────── */

/* a pipeline the game drew with, written down the first time: its program as how to make it */
static void setup_note(const RbPipeDesc *d, uint32_t handle)
{
    static uint8_t noted[16384 / 8];           /* by the pipeline's handle: nothing to look up again */
    const uint32_t bit = 1u << (handle & 7), at = handle >> 3 & (sizeof noted - 1);
    const GlProg *b = P->base ? P->base : P;
    const RbLayoutDesc *l = &s_draw_layout_desc;
    Setup s;
    if (noted[at] & bit)
        return;
    noted[at] |= (uint8_t)bit;
    memset(&s, 0, sizeof s);
    if (b->key) {
        s.program = 1;
        s.exact = (uint32_t)b->exact;
        setups_program((const uint32_t (*)[4])b->key, (int)b->key_n, s.vprog);
    } else
        s.ff = b == &s_p_ff ? 3u : (uint32_t)(b - s_p_ffv);
    s.nz = (uint32_t)P->is_nz;
    if (P->spec) { s.spec = 1; memcpy(s.key, P->spec, sizeof s.key); }
    s.cmask = d->cmask;
    if (d->blend) { s.blend = 1; s.blend_src = d->blend_src; s.blend_dst = d->blend_dst; s.blend_eq = d->blend_eq; }
    s.layout = *l;
    setups_note(&s);
}

/* the program of a setup; NULL while the game hasn't created its vertex program */
static GlProg *setup_prog(const Setup *s, GlProg **general)
{
    GlProg *p = NULL;
    int h;
    if (!s->program)
        p = ff_prog((int)(s->ff & 3));
    else
        for (h = 1; h < RD_VSH_OBJS && !p; h++)
            if (s_vobj[h].w && !memcmp(s_vobj[h].name, s->vprog, sizeof s->vprog))
                p = vsh_of(h, (int)s->exact);
    if (!p)
        return NULL;
    *general = s->nz ? nz_twin(p) : p;
    return s->spec && spec_on() ? spec_prog(p, s->nz != 0, s->key) : *general;
}

/* the shaders and pipelines of the known setups asked for, those whose vertex program is there: from
 * the i-th on, for as long as `until`; where it stopped. done[]: those asked for already. */
static unsigned s_setups, s_setups_waiting;    /* known at the start; of them, waiting for a program */
static uint8_t *s_setup_done;
static unsigned setups_ahead(unsigned i, uint64_t until)
{
    for (; i < s_setups; i++) {
        const Setup s = *setups_at(i);
        GlProg *p, *general;
        RbPipeDesc d;
        if (s_setup_done[i])
            continue;
        if (TM_NOW() >= until)
            break;
        if (!(p = setup_prog(&s, &general))) {
            s_setups_waiting++;
            continue;
        }
        s_setup_done[i] = 1;
        memset(&d, 0, sizeof d);
        d.prog = p->id;
        if (!(d.layout = rb_layout(&s.layout)))
            continue;
        d.cmask = (uint8_t)s.cmask;
        d.blend = s.blend != 0; d.blend_src = s.blend_src; d.blend_dst = s.blend_dst; d.blend_eq = s.blend_eq;
        rb_pipeline_ahead(&d, (uint32_t)s_msaa, wdepth(), 0);
        /* and, when there is time, the one that stands in for a combiner setup not seen before */
        d.prog = general->id;
        if (p != general)
            rb_pipeline_ahead(&d, (uint32_t)s_msaa, wdepth(), 1);
    }
    return i;
}

/* Vertices, indices and constants stream through ring buffers the CPU writes straight into: each
 * batch behind the last one. The ring is cut into segments; leaving one fences it, entering one
 * waits for its fence -- which the GPU has long passed, a ring holding ~15 frames. A batch too big
 * for a segment waits for the GPU to finish. */
#define RD_VB_BYTES (32u << 20)
#define RD_IB_BYTES (8u << 20)
#define RD_SEGS 8
typedef struct {
    uint32_t buf;                     /* the backend's buffer (rb_buf_make) */
    uint8_t *map;                     /* ...its memory */
    size_t   size, off;
    int      seg, seg_lo;             /* segments the current writes span */
    void    *fence[RD_SEGS];
    uint64_t lin;                     /* v313v: bytes passed through, wraps counted */
} GlRing;
static GlRing s_rv, s_ri;             /* vertices, indices */
/* Step 6.5: the vertex constants as a constant buffer. Each generation of the 192 (the port's
 * Direct3D starts one at each write) is copied whole into the next slot of a ring and that range
 * bound to slot RB_CB_VSCONST, which every program reads: once per generation for all programs,
 * where each program used to be sent the constants changed since it last ran. */
#define RD_CB_BYTES (8u << 20)
static GlRing s_rc;
static uint32_t s_rc_gen;      /* the generation the bound range holds, 0 none */
static uint32_t s_rc_rows[6];  /* ...and which of its rows are written (the rest are stale) */
static uint64_t s_n_ccopy;     /* ranges written */
/* Where the ring stood when each slot's range was written (s_rc.lin). A range stays bound until its
 * slot is written again, while the other slots' writes move the ring on: once it has moved half its
 * size the range is about to be written over, and is made again before a draw reads it (p223's
 * HUD spray can, lit by fixed function's lights read from memory that the constants had since
 * reused). */
static uint64_t s_cb_lin[RB_CB_N];
static int cb_stale(int slot) { return s_rc.lin - s_cb_lin[slot] > s_rc.size / 2; }
static uint64_t s_n_ring_waits, s_n_ring_big;

static int ring_create(GlRing *r, int kind, size_t size)
{
    memset(r, 0, sizeof *r);
    r->size = size;
    r->seg = r->seg_lo = -1;
    r->map = (uint8_t *)rb_buf_make(kind, size, &r->buf);
    return r->map != NULL;
}

static void ring_wait(void **f)
{
    if (!*f)
        return;
    if (!rb_fence_wait(*f, 0)) {
        s_n_ring_waits++;
        rb_fence_wait(*f, 2000000000ull);
    }
    rb_fence_free(*f);
    *f = NULL;
}

/* Room for `bytes` at a multiple of `align`, safe to write: no draw the GPU
 * has still to run reads it. Returns its offset in the ring. Every draw that
 * used the ring so far has been issued when this is called. */
static void see_ring_guard(const GlRing *r, size_t bytes);   /* v313v */
static size_t ring_alloc(GlRing *r, size_t bytes, size_t align)
{
    size_t seg = r->size / RD_SEGS;
    size_t off;
    int k, lo, i;

    see_ring_guard(r, bytes);
    off = (r->off + align - 1) / align * align;

    if (bytes + align > seg) {
        /* Bigger than a segment: everything in flight finishes, and the
         * batch goes at the start. */
        rb_wait_idle();
        for (i = 0; i < RD_SEGS; i++)
            if (r->fence[i]) { rb_fence_free(r->fence[i]); r->fence[i] = NULL; }
        s_n_ring_big++;
        off = 0;
        lo = 0;
        k = (int)((bytes - 1) / seg);
    } else {
        if (off + bytes > r->size) {
            off = 0;
        } else if (off / seg != (off + bytes - 1) / seg) {
            off = (off / seg + 1) * seg;
            off = (off + align - 1) / align * align;
            if (off + bytes > r->size)
                off = 0;
        }
        lo = k = (int)(off / seg);
    }
    if (k != r->seg || lo != r->seg_lo) {
        if (r->seg >= 0)
            for (i = r->seg_lo; i <= r->seg; i++) {
                if (r->fence[i]) rb_fence_free(r->fence[i]);
                r->fence[i] = rb_fence();
            }
        for (i = lo; i <= k; i++)
            ring_wait(&r->fence[i]);
        r->seg_lo = lo;
        r->seg = k;
    }
    r->lin += (off >= r->off ? off - r->off : r->size - r->off + off) + bytes;
    r->off = off + bytes;
    return off;
}

extern const RbOps rbgl_ops, rbvk_ops;     /* backend_gl.c, backend_vk.c */

static int init_gl(void)
{
    const char *r = getenv("RECOMP_RENDERER");
    static const uint32_t white = 0xFFFFFFFFu;
    int i;

    if (r && (!strcmp(r, "sw") || !strcmp(r, "software")))
        return 0;
    {   /* step 2: each backend call counted and timed, for [PERF] */
        const char *e = getenv("RECOMP_RB_PROFILE");
        rb_prof_on(e && e[0] == '1');
    }
    if (r && (!strcmp(r, "vulkan") || !strcmp(r, "vk"))) {
        rb_select(&rbvk_ops);               /* step 6.6 */
        if (!rb_init()) {
            fprintf(stderr, "[VK] not possible here: OpenGL instead\n");
            rb_select(&rbgl_ops);
            putenv("RECOMP_RENDERER=opengl");   /* what the log's name and the information box say */
        }
    }
    if (g_rb == &rbgl_ops && !rb_init())
        return 0;
    rb_shader_options(shader_defs, shader_salt);
    {
        void present_overlay_f_fwd(int cw, int ch, int flip);
        rb_set_overlay(present_overlay_f_fwd);
    }
    fprintf(stderr, "[%s] %s on %s (%s) -- triangles are drawn on the GPU"
            " (RECOMP_RENDERER=sw for the software rasteriser)\n",
            g_rb->name, rb_caps()->version, rb_caps()->renderer, rb_caps()->vendor);
    if (!build_program())
        return 0;
    {
        const char *e = getenv("RECOMP_GL_SCALE");
        int mx = rb_caps()->max_target;
        s_scale = e ? atoi(e) : 1;
        if (s_scale < 1) s_scale = 1;
        if (s_scale > 8) s_scale = 8;
        while (s_scale > 1 && 1024 * s_scale > mx) s_scale--;
        if (s_scale > 1)
            fprintf(stderr, "[GL] internal resolution x%d (640x480 renders at %dx%d)"
                    " -- RECOMP_GL_SCALE\n", s_scale, 640 * s_scale, 480 * s_scale);
    }
    {
        const char *e = getenv("RECOMP_GL_MSAA");
        int mx = rb_caps()->max_samples;
        s_msaa = e ? atoi(e) : 1;
        if (s_msaa < 1) s_msaa = 1;
        if (mx > 0 && s_msaa > mx) s_msaa = mx;
        if (s_msaa < 2) s_msaa = 1;
        if (s_msaa > 1)
            fprintf(stderr, "[GL] MSAA %dx (RECOMP_GL_MSAA)\n", s_msaa);
    }

    if (!ring_create(&s_rv, RB_BUF_VERTEX, RD_VB_BYTES) || !ring_create(&s_ri, RB_BUF_INDEX, RD_IB_BYTES)
            || !ring_create(&s_rc, RB_BUF_CONST, RD_CB_BYTES)) {
        fprintf(stderr, "[GL] no memory for the vertices, indices and constants\n");
        return 0;
    }

    /* Stand-ins for a stage whose texture is unusable: the software sampler
     * reads such a stage as white, and so does this. */
    {
        RbTexDesc d;
        RbSamplerDesc sd;
        memset(&d, 0, sizeof d);
        d.format = RB_TF_BGRA8; d.w = d.h = d.levels = 1;
        s_white2d = rb_tex_make(&d);
        rb_tex_write(s_white2d, 0, 0, 4, &white);
        d.cube = 1;
        s_whitecube = rb_tex_make(&d);
        for (i = 0; i < 6; i++)
            rb_tex_write(s_whitecube, i, 0, 4, &white);
        memset(&sd, 0, sizeof sd);
        sd.mag = sd.min = RB_FILTER_NEAREST; sd.mip = RB_MIP_NONE;
        sd.addr_u = sd.addr_v = sd.addr_w = RB_ADDR_CLAMP;
        sd.aniso = 1;
        s_white_samp = rb_sampler(&sd);
    }

    rb_init_state(old_clip() && !no_zcull() ? 3 : 0);   /* v103: the depth-range cull */
    {
        /* v172: from here on the GL calls are made on the GL thread
         * (not with the opt-in DXGI presentation, which stays as it was) */
        const char *pm = getenv("RECOMP_GL_PRESENT");
        if (!(pm && !strcmp(pm, "dxgi")))
            rb_thread_start();
    }
    return 1;
}

int render_active(void)
{
    if (s_state < 0) {
        s_state = init_gl();
        if (!s_state)
            fprintf(stderr, "[GL] using the software rasteriser\n");
    }
    return s_state;
}

/* ── hashing ──────────────────────────────────────────────────────────── */

/* Four independent lanes, so the multiplies overlap: textures up to 256 KB
 * are hashed on every bind (see bind_texture), and one serial chain made that
 * a visible share of the frame. */
/* v142: CRC32C (SSE4.2) in three independent streams, about three times the
 * old hash's speed; hash values are only ever compared with others from the
 * same function, so the change is invisible but for the time. The old
 * multiply-xorshift hash stays as the fallback for CPUs without SSE4.2
 * (RECOMP_GL_HASH=old forces it). */
#if defined(__x86_64__) || defined(_M_X64)
#include <nmmintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#define HASH_CRC_TARGET
#else
#include <cpuid.h>
#if defined(__clang__)
/* clang (and Zig) name the CRC32 instruction as its own feature */
#define HASH_CRC_TARGET __attribute__((target("sse4.2,crc32")))
#else
#define HASH_CRC_TARGET __attribute__((target("sse4.2")))
#endif
#endif
static int crc_ok(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RECOMP_GL_HASH");
        unsigned c = 0;
#if defined(_MSC_VER)
        int r[4];
        __cpuid(r, 1);
        c = (unsigned)r[2];
#else
        unsigned a, b, d;
        if (!__get_cpuid(1, &a, &b, &c, &d)) c = 0;
#endif
        v = ((c >> 20) & 1) && !(e && !strcmp(e, "old"));
    }
    return v;
}
static HASH_CRC_TARGET uint64_t crc_hash(const uint8_t *p, size_t n)
{
    uint64_t c0 = 0x9E3779B9u ^ n, c1 = 0x85EBCA6Bu, c2 = 0xC2B2AE35u, w0, w1, w2;
    size_t third = (n / 24) * 8, i;
    const uint8_t *a = p, *b = p + third, *c = p + 2 * third;
    for (i = 0; i < third; i += 8) {
        memcpy(&w0, a + i, 8); memcpy(&w1, b + i, 8); memcpy(&w2, c + i, 8);
        c0 = _mm_crc32_u64(c0, w0);
        c1 = _mm_crc32_u64(c1, w1);
        c2 = _mm_crc32_u64(c2, w2);
    }
    for (i = 3 * third; i + 8 <= n; i += 8) {
        memcpy(&w0, p + i, 8);
        c0 = _mm_crc32_u64(c0, w0);
    }
    for (; i < n; i++)
        c0 = _mm_crc32_u8((uint32_t)c0, p[i]);
    return (c0 << 32 | c1) ^ (c2 * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)n << 1);
}
#else
static int crc_ok(void) { return 0; }
static uint64_t crc_hash(const uint8_t *p, size_t n) { (void)p; (void)n; return 0; }
#endif

static uint64_t hash_bytes_old(const uint8_t *p, size_t n);
static uint64_t hash_bytes(const uint8_t *p, size_t n)
{
    return crc_ok() ? crc_hash(p, n) : hash_bytes_old(p, n);
}

static uint64_t hash_bytes_old(const uint8_t *p, size_t n)
{
    uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
    size_t i = 0;
    if (n >= 32) {
        uint64_t l0 = h, l1 = h ^ 0x51ED27u, l2 = h ^ 0xA5A5A5A5u, l3 = h ^ 0x0F0F0F0Fu;
        for (; i + 32 <= n; i += 32) {
            uint64_t w0, w1, w2, w3;
            memcpy(&w0, p + i, 8); memcpy(&w1, p + i + 8, 8);
            memcpy(&w2, p + i + 16, 8); memcpy(&w3, p + i + 24, 8);
            l0 = (l0 ^ w0) * 0x100000001B3ull; l0 ^= l0 >> 29;
            l1 = (l1 ^ w1) * 0x100000001B3ull; l1 ^= l1 >> 29;
            l2 = (l2 ^ w2) * 0x100000001B3ull; l2 ^= l2 >> 29;
            l3 = (l3 ^ w3) * 0x100000001B3ull; l3 ^= l3 >> 29;
        }
        h = ((l0 * 31 + l1) * 31 + l2) * 31 + l3;
    }
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    for (; i < n; i++)
        h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

/* v117: "are these guest bytes still what hashed to `want`?" The write-watch
 * answers without reading them when it can; otherwise the range is re-marked
 * (protected) and hashed as before, so the next check can be answered by the
 * watch. */
extern ptrdiff_t xbox_GetMemoryOffset(void);   /* guest memory (render/host.h) */
static uint64_t s_n_wskip, s_n_whash;
/* checks answered by the write-watch, and those hashed (host/d3d_native.c's report) */
void render_watch_counts(uint64_t *skipped, uint64_t *hashed)
{
    *skipped = s_n_wskip;
    *hashed = s_n_whash;
}

/* render targets: read back by cause, uploaded from guest memory, copied to textures on the GPU,
   taken from or dropped for the CPU's writes (host/d3d_native.c's report) */
static uint64_t s_n_rb[4], s_n_surf_overwritten;
int render_surface_counts(char *b, int n)
{
    return snprintf(b, (size_t)n, "targets: read back %llu (reshape %llu, evict %llu, texture %llu,"
                    " lock %llu), uploaded %llu, copied to textures %llu, CPU's copy taken %llu,"
                    " dropped %llu, frames read %llu",
                    (unsigned long long)(s_n_rb[0] + s_n_rb[1] + s_n_rb[2] + s_n_rb[3]),
                    (unsigned long long)s_n_rb[0], (unsigned long long)s_n_rb[1],
                    (unsigned long long)s_n_rb[2], (unsigned long long)s_n_rb[3],
                    (unsigned long long)s_n_uploads, (unsigned long long)s_n_gpucopy,
                    (unsigned long long)s_n_cpu_taken, (unsigned long long)s_n_surf_overwritten,
                    (unsigned long long)s_n_present_reads);
}
static int guest_same(uint32_t va, const uint8_t *p, uint32_t bytes, XboxGwMark *m,
                      uint64_t want)
{
    if (xbox_gw_clean(va, bytes, m)) {
        s_n_wskip++;
        return 1;
    }
    xbox_gw_mark(va, bytes, m);
    s_n_whash++;
    return hash_bytes(p, bytes) == want;
}

/* ── surfaces ─────────────────────────────────────────────────────────── */

#define RD_SURFS 16
typedef struct {
    uint32_t va, pitch, bpp, w, h;
    int      alpha;
    uint8_t *host;
    uint32_t target;          /* the backend's target drawn into, 0: a free entry */
    int      dirty;           /* GPU holds newer pixels than guest memory */
    uint32_t draws;           /* draws and clears into it, for render_present */
    uint64_t hash;            /* guest bytes as of the last upload/readback */
    uint32_t used;
    uint32_t cpu_checked;     /* frame its guest copy was last checked for CPU writes */
    XboxGwMark wm;            /* v117: write-watch over its guest bytes, from `hash` */
} GlSurf;
static GlSurf s_surf[RD_SURFS];
static GlSurf *s_cur;
static uint32_t s_use_clock;

/* v87: internal resolution scale. Every render target, its depth buffer, the
 * viewport and the scissor are RECOMP_GL_SCALE times the guest's size; the
 * guest keeps seeing its own resolution wherever it reads pixels back
 * (surf_readback scales down first) or writes them (surf_upload scales up),
 * and the window is handed the full-size frame. Vertex positions need
 * nothing: the shaders map guest pixels to clip space through u_vp, which
 * stays the guest size. 1 = off. */
#define SC(v) ((int)(v) * s_scale)

typedef struct { uint32_t key, w, h, depth; } GlZeta;    /* depth: the backend's depth buffer */
static GlZeta s_zeta[8];

static uint32_t *s_scratch;
static size_t s_scratch_n;

static uint32_t *scratch(size_t n)
{
    if (n > s_scratch_n) {
        free(s_scratch);
        s_scratch = (uint32_t *)malloc(n * 4);
        s_scratch_n = s_scratch ? n : 0;
    }
    return s_scratch;
}

static size_t surf_bytes(const GlSurf *s)
{
    return (size_t)s->pitch * s->h;
}

/* Guest pixels into the surface's texture: rows flipped, 16-bit 5:6:5 or
 * 32-bit A8R8G8B8 widened to A8R8G8B8. */
static void surf_upload(GlSurf *s)
{
    uint32_t *px = scratch((size_t)s->w * s->h), x, y;
    if (!px || !s->host)
        return;
    for (y = 0; y < s->h; y++) {
        const uint8_t *row = s->host + (size_t)y * s->pitch;
        uint32_t *dst = px + (size_t)(s->h - 1 - y) * s->w;
        if (s->bpp == 4) {
            memcpy(dst, row, (size_t)s->w * 4);
            if (!s->alpha)
                for (x = 0; x < s->w; x++) dst[x] |= 0xFF000000u;
        } else {
            const uint16_t *r16 = (const uint16_t *)row;
            for (x = 0; x < s->w; x++) {
                uint32_t t = r16[x];
                uint32_t r = (t >> 11) & 31, g = (t >> 5) & 63, b = t & 31;
                dst[x] = 0xFF000000u | (((r << 3) | (r >> 2)) << 16)
                       | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
            }
        }
    }
    rb_target_write(s->target, (int)s->w, (int)s->h, px);
    xbox_gw_mark(s->va, (uint32_t)surf_bytes(s), &s->wm);
    s->hash = hash_bytes(s->host, surf_bytes(s));
    s_n_uploads++;
}

static void textures_invalidate_range(uint32_t va, uint32_t bytes);

static void surf_store(GlSurf *s, const uint32_t *px);

/* Why a surface was read back into guest memory (host/d3d_native.c's report: step 6.2 keeps
   render targets on the GPU and reads back only where the CPU reads them) */
enum { RB_RESHAPE, RB_EVICT, RB_TEXTURE, RB_LOCK, RB_WHY };
static const char *const s_rb_name[RB_WHY] = { "reshape", "evict", "texture", "lock" };

static void surf_readback(GlSurf *s, int why)
{
    see_flush(2);                              /* v313v: the held glass first */
    uint32_t *px;
    if (!s->dirty)
        return;
    s->dirty = 0;
    if (!s->host)
        return;
    s_n_rb[why]++;
    {
        static int said[RB_WHY];
        if (said[why]++ < 6)
            fprintf(stderr, "[GL] read back (%s): surface %08X %ux%u %u bytes/px\n",
                    s_rb_name[why], s->va, s->w, s->h, s->bpp);
    }
    px = scratch((size_t)s->w * s->h);
    if (!px)
        return;
    rb_target_read(s->target, (int)s->w, (int)s->h, px);
    surf_store(s, px);
    s_n_readbacks++;
}

/* GL rows (bottom-up, A8R8G8B8) into the surface's guest memory. */
static void surf_store(GlSurf *s, const uint32_t *px)
{
    uint32_t x, y;
    /* v117: one unprotect for the whole store rather than a fault per
     * write-watched page */
    xbox_gw_host_write(s->host, surf_bytes(s), 1);
    for (y = 0; y < s->h; y++) {
        uint8_t *row = s->host + (size_t)y * s->pitch;
        const uint32_t *src = px + (size_t)(s->h - 1 - y) * s->w;
        if (s->bpp == 4) {
            memcpy(row, src, (size_t)s->w * 4);
        } else {
            uint16_t *r16 = (uint16_t *)row;
            for (x = 0; x < s->w; x++) {
                uint32_t c = src[x];
                r16[x] = (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0)
                                  | ((c >> 3) & 0x001F));
            }
        }
    }
    xbox_gw_host_write(s->host, surf_bytes(s), 0);
    xbox_gw_mark(s->va, (uint32_t)surf_bytes(s), &s->wm);
    s->hash = hash_bytes(s->host, surf_bytes(s));
    textures_invalidate_range(s->va, (uint32_t)surf_bytes(s));
}

/* the depth buffer for a guest one (key) of this size */
static uint32_t zeta_depth(uint32_t key, uint32_t w, uint32_t h)
{
    RbDepthDesc d;
    int i, lru = 0;
    for (i = 0; i < 8; i++)
        if (s_zeta[i].depth && s_zeta[i].key == key && s_zeta[i].w == w
                && s_zeta[i].h == h)
            return s_zeta[i].depth;
    for (i = 0; i < 8; i++)
        if (!s_zeta[i].depth) { lru = i; break; }
    if (i == 8)
        lru = (int)(s_use_clock % 8);       /* rare: evict something */
    rb_depth_free(s_zeta[lru].depth);
    /* starts at "far", as the software one does */
    d.w = w; d.h = h; d.samples = (uint32_t)s_msaa;
    d.float32 = wdepth() ? 1 : 0;
    d.clear = wdepth() ? 0.0f : 1.0f;
    s_zeta[lru].depth = rb_depth_make(&d);
    s_zeta[lru].key = key; s_zeta[lru].w = w; s_zeta[lru].h = h;
    return s_zeta[lru].depth;
}

static void present_finish_if(GlSurf *s);
static int surf_cpu_wrote(GlSurf *s);

static GlSurf *surf_get(const RdState *st)
{
    GlSurf *s = NULL, *victim = &s_surf[0];
    int i;

    for (i = 0; i < RD_SURFS; i++) {
        GlSurf *c = &s_surf[i];
        if (c->target && c->va == st->surf_va && c->pitch == st->pitch
                && c->bpp == st->bpp && c->w == st->width && c->h == st->height
                && c->alpha == st->surf_has_alpha) {
            s = c;
            break;
        }
        if (!c->target || c->used < victim->used)
            victim = c;
    }
    if (!s) {
        /* A surface at the same address in another shape is the same memory:
         * write it back before reusing the address. */
        for (i = 0; i < RD_SURFS; i++)
            if (s_surf[i].target && s_surf[i].va == st->surf_va)
                surf_readback(&s_surf[i], RB_RESHAPE);
        s = victim;
        present_finish_if(s);
        surf_readback(s, RB_EVICT);
        if (!s->target || s->w != st->width || s->h != st->height || s->alpha != st->surf_has_alpha) {
            RbTargetDesc d;
            rb_target_free(s->target);
            d.w = (uint32_t)SC(st->width); d.h = (uint32_t)SC(st->height);
            d.alpha = st->surf_has_alpha ? 1 : 0;
            d.samples = (uint32_t)s_msaa;
            s->target = rb_target_make(&d);
        }
        s->va = st->surf_va; s->pitch = st->pitch; s->bpp = st->bpp;
        s->w = st->width; s->h = st->height; s->alpha = st->surf_has_alpha;
        s->hash = ~0ull;                /* force the first upload */
        s->wm.ok = 0;
        s->dirty = 0;
    }
    s->host = (uint8_t *)xbox_GetMemoryOffset() + s->va;
    s->used = ++s_use_clock;
    return s;
}

/* The scissor of the last bind_surface (GL rows), for a clear to be cut to */
static int s_clip[4];

/* Make `st`'s surface the target of the draws that follow, bringing guest memory in if it changed
 * since the GPU last saw it. Returns NULL when there is nowhere to draw. */
static GlSurf *bind_surface(const RdState *st)
{
    GlSurf *s;

    if (!st->surf_va || !st->width || !st->height
            || (st->bpp != 2 && st->bpp != 4))
        return NULL;
    s = surf_get(st);
    /* Leaving a surface used to write it back at once. Now it stays on the
     * GPU until something reads the guest copy: a texture over its memory
     * (bind_texture), the presentation at a flip, the software rasteriser,
     * or eviction. JSRF switches to its render targets and back several
     * times a frame, and each switch was a synchronous full-screen
     * glReadPixels (run 53: 1.3 s of every 10). The CPU reading a target
     * it drew locks it first (render_cpu_access). */
    if (s_cur != s)
        surf_cpu_wrote(s);
    s_cur = s;
    if (!s->dirty && s->host
            && !guest_same(s->va, s->host, (uint32_t)surf_bytes(s), &s->wm, s->hash))
        surf_upload(s);
    rb_pass(s->target, zeta_depth(st->zeta_key, (uint32_t)SC(s->w), (uint32_t)SC(s->h)));
    {
        int x = (int)st->clip_x, y = (int)st->clip_y;
        int w = (int)st->clip_w, h = (int)st->clip_h;
        int sy;
        if (!w || !h) { x = 0; y = 0; w = (int)s->w; h = (int)s->h; }
        sy = (int)s->h - (y + h);
        x = SC(x); sy = SC(sy); w = SC(w); h = SC(h);
        if (st->ws_cut < 0.0f)
            w = h = 0;                         /* v217c: left out */
        else if (st->ws_cut > 0.0f) {
            /* v217c: off the columns present_row_fill fills the sides from */
            int sw = SC(s->w), in = sw / 320 > 1 ? sw / 320 : 1;
            int el = (int)(sw * (1.0 - st->ws_cut) * 0.5 + 0.5);
            int a = el + in + 1, b = sw - el - in - 1;
            int x0 = x > a ? x : a, x1 = x + w < b ? x + w : b;
            x = x0; w = x1 > x0 ? x1 - x0 : 0;
        }
        s_clip[0] = x; s_clip[1] = sy; s_clip[2] = w; s_clip[3] = h;
        rb_scissor(x, sy, w, h);
    }
    return s;
}

/* Presenting without stalling. The frame used to be read back with a plain
 * glReadPixels at every flip, which waits for the GPU to finish the whole
 * frame before the executor can queue the next -- CPU and GPU took turns
 * (run 61: about 1-1.5 s of every 10 in "present"). Now the flip starts an
 * asynchronous read into a pixel-pack buffer and shows the frame the
 * previous flip started, which by then has arrived. One frame of latency.
 * A surface drawn again before its read is collected stays GPU-side.
 * RECOMP_GL_SYNC_PRESENT=1 restores the synchronous path. */
static struct { GlSurf *surf; uint32_t draws; int win; uint32_t pw, ph; } s_pend;

/* v67: the finished frame goes from the pixel-pack buffer straight to the
 * window, not into guest memory first. Storing it there (16-bit conversion,
 * hash) and having the window convert it back was most of "present", and
 * left the surface clean, so the next texture made from it (JSRF samples its
 * previous frame every frame) was a synchronous glReadPixels. Now the surface
 * stays on the GPU until something on the CPU side needs it. */
extern int window_Accepts(uint32_t w, uint32_t h);
extern int window_PresentPixels(const uint32_t *px, uint32_t w, uint32_t h);

/* A surface the GPU owns whose guest copy changed anyway: the title's CPU
 * wrote it (a movie frame, a software clear). The write wins, as it would on
 * the hardware, and the GPU copy is refreshed from it. Checked at most once a
 * frame per surface, when it is presented or becomes the target. */
static int surf_cpu_wrote(GlSurf *s)
{
    if (!s->dirty || !s->host || s->cpu_checked == s_frame)
        return 0;
    s->cpu_checked = s_frame;
    if (guest_same(s->va, s->host, (uint32_t)surf_bytes(s), &s->wm, s->hash))
        return 0;
    {
        static int said;
        if (said++ < 8)
            fprintf(stderr, "[GL] surface %08X written by the CPU while on the GPU;"
                    " taking the CPU's copy\n", s->va);
    }
    s->dirty = 0;
    surf_upload(s);
    s_n_cpu_taken++;
    return 1;
}

static void present_collect(void)
{
    GlSurf *s = s_pend.surf;
    const uint32_t *px;
    if (!s)
        return;
    s_pend.surf = NULL;
    px = rb_read_map();
    /* Not if it was read back synchronously after more drawing: guest
     * memory is newer than this. */
    if (px && s_pend.win) {
        window_PresentPixels(px, s_pend.pw, s_pend.ph);
    } else if (px && s->host && !(s->draws != s_pend.draws && !s->dirty)) {
        surf_store(s, px);
        if (s->draws == s_pend.draws)
            s->dirty = 0;                 /* nothing drawn since: guest is current */
    }
    rb_read_done();
    s_n_present_reads++;
}

static void present_finish_if(GlSurf *s)
{
    if (s_pend.surf == s)
        present_collect();
}

static void start_present_read(GlSurf *s, int win);

/* v88: the finished frame straight into the game's window on the GPU.
 *
 * The window used to receive every frame through the CPU: an asynchronous
 * read of the whole render target, a row flip into a buffer, a copy, and a
 * GDI StretchDIBits. At 640x480 that was cheap; at RECOMP_GL_SCALE=3 it is
 * 11 MB a frame three times over, the window thread fell behind, and frames
 * were skipped while the counter (which counts flips) still said 60 -- "feels
 * like 30" (run 87: 1.4 s of every 10 in the read alone).
 *
 * Now this context draws into the window itself: its DC is given the pixel
 * format of the context's own (hidden) window, the context is made current
 * on it just long enough to blit the render target, scaled to the client
 * area in 4:3, and SwapBuffers, then goes back. Nothing crosses to the CPU.
 * The window thread stops painting once this has succeeded. Any failure
 * falls back to the old path for the rest of the run. RECOMP_GL_WINDOW_CPU=1
 * keeps the old path; RECOMP_GL_VSYNC=1 waits for vertical blank. */
#include "overlay.h"   
static int gl_window_present(GlSurf *s)
{
    see_flush(2);                              /* v313v: the held glass first */
    return rb_window_present(s->target, s_rf_k);
}

static GlSurf *s_last_win;   /* v252: the frame last shown in the game window */

/* ── v313: photo mode's photos ──
 * A (input/xinput_device.c, xbox_PhotoShotTake) saves the next frame the
 * game shows: the game's own picture at the renderer's resolution, read from
 * its surface (so never the legend, which is drawn on the window only; the
 * HUD is hidden by the game side, jsrf_photo.c), widened back to the
 * window's shape in widescreen (the surface holds the wide view squeezed into
 * 4:3), as a PNG in the Screenshots folder (made if missing), named by the
 * date and time. Written on a thread of its own (stb_image_write, public
 * domain), so the game doesn't wait; "Photo saved: ..." shows at the bottom
 * for two seconds. */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "../third_party/stb/stb_image_write.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
#include <time.h>
#if !defined(_WIN32)
#include <sys/stat.h>
#endif
extern int xbox_PhotoShotTake(void);      /* input/xinput_device.c */
extern char g_xbox_note[96];
typedef struct { unsigned char *rgb; int w, h; char path[96]; } PhotoJob;
static volatile LONG s_photo_note_until;  /* GetTickCount when the note goes */

static int SDLCALL photo_write(void *arg)
{
    PhotoJob *j = (PhotoJob *)arg;
    int ok = stbi_write_png(j->path, j->w, j->h, 3, j->rgb, j->w * 3);
    fprintf(stderr, "[PHOTO] %s %s (%dx%d)\n", ok ? "saved" : "could not save", j->path, j->w, j->h);
    if (ok) {
        snprintf(g_xbox_note, sizeof g_xbox_note, "Photo saved: %s", j->path);
        InterlockedExchange(&s_photo_note_until, (LONG)(GetTickCount() + 2000u));
    }
    free(j->rgb);
    free(j);
    return 0;
}

static void photo_save(GlSurf *s)
{
    see_flush(2);                              /* v313v: the held glass first */
    int w = SC(s->w), h = SC(s->h), x, y;
    uint32_t *px;
    PhotoJob *j;
    px = (uint32_t *)malloc((size_t)w * h * 4);
    j = (PhotoJob *)calloc(1, sizeof *j);
    if (!px || !j || !(j->rgb = (unsigned char *)malloc((size_t)w * h * 3))) {
        free(px);
        if (j) free(j->rgb);
        free(j);
        return;
    }
    rb_target_read(s->target, w, h, px);
    for (y = 0; y < h; y++) {
        const uint32_t *src = px + (size_t)(h - 1 - y) * w;      /* GL rows: bottom-up */
        unsigned char *dst = j->rgb + (size_t)y * w * 3;
        for (x = 0; x < w; x++) {         /* BGRA in memory: red is bits 16-23 */
            dst[x * 3 + 0] = (unsigned char)(src[x] >> 16);
            dst[x * 3 + 1] = (unsigned char)(src[x] >> 8);
            dst[x * 3 + 2] = (unsigned char)src[x];
        }
    }
    free(px);
    {
        time_t t = time(NULL);
        struct tm *lt = localtime(&t);
        static int same_second;
        static time_t last;
        same_second = t == last ? same_second + 1 : 0;
        last = t;
#if defined(_WIN32)
        CreateDirectoryA("Screenshots", NULL);
#else
        mkdir("Screenshots", 0755);
#endif
        if (lt)
            snprintf(j->path, sizeof j->path, "Screenshots/JSRF_%04d-%02d-%02d_%02d-%02d-%02d%s%.0d.png",
                     lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday, lt->tm_hour, lt->tm_min,
                     lt->tm_sec, same_second ? "_" : "", same_second);
        else
            snprintf(j->path, sizeof j->path, "Screenshots/JSRF_%lld.png", (long long)t);
    }
    j->w = w;
    j->h = h;
    {
        SDL_Thread *th = SDL_CreateThread(photo_write, "photo", j);
        if (th) SDL_DetachThread(th);
        else photo_write(j);
    }
}

static void photo_frame(GlSurf *s)
{
    if (s_photo_note_until && (LONG)(GetTickCount() - (DWORD)s_photo_note_until) >= 0) {
        InterlockedExchange(&s_photo_note_until, 0);
        if (!strncmp(g_xbox_note, "Photo saved", 11)) g_xbox_note[0] = 0;
    }
    if (s && xbox_PhotoShotTake())
        photo_save(s);
}

uint32_t render_present(uint32_t surf_va)
{
    static int sync = -1;
    GlSurf *s = NULL;
    uint32_t shown = 0;
    int i;

    if (s_state != 1)
        return surf_va;
    s_rf_k = ws_fill_latch();         /* v224: the row fill of this frame */
    if (sync < 0)
        sync = getenv("RECOMP_GL_SYNC_PRESENT") != NULL;
    for (i = 0; i < RD_SURFS; i++)
        if (s_surf[i].target && s_surf[i].va == surf_va)
            s = &s_surf[i];
    photo_frame(s);                       /* v313 */
    {
        int win = !sync && s && s->host && s->dirty
               && window_Accepts((uint32_t)SC(s->w), (uint32_t)SC(s->h));
        if (win && surf_cpu_wrote(s))
            win = 0;                      /* guest is current again: show it */
        if (win && gl_window_present(s)) {
            present_collect();            /* a read still in flight, if any */
            s_last_win = s;
            return 0;                     /* shown already */
        }
        s_last_win = NULL;
        if (win) {
            present_collect();            /* the previous frame, to the window */
            start_present_read(s, 1);
            return 0;                     /* nothing for the caller to show */
        }
    }
    if (sync || !s || !s->dirty || !s->host) {
        present_collect();
        return surf_va;
    }
    if (s_pend.surf) {
        shown = s_pend.win ? 0 : s_pend.surf->va;
        present_collect();
    }
    start_present_read(s, 0);
    return shown;
}

/* v252: the quit window holds the game. Called at the frame's flip: while
 * the window is open the game's thread stays here, so nothing in the game
 * moves (its sound is held too, apu_core.c); the last frame is shown again
 * with the window over it, about 60 times a second, and the window reads
 * the controllers itself. Only when that frame went to the game window (the
 * window is drawn on that path); otherwise the game runs on under it. */
extern int xbox_QuitDialogOpen(void);
extern int xbox_DialogOpen(void);       /* v278: the quit window or a list menu */
extern void xbox_QuitDialogPoll(void);
extern volatile LONG g_xbox_game_held;

/* v276e: after a hold, the sound chip catches up before the game goes on.
 * While the game is held the APU runs no voices, so a voice DirectSound had
 * just stopped never reports it is idle. Released at once, the game's next
 * Play of that buffer waited for the report inside DirectSound's critical
 * section (sub_001A308E, from sub_001A3E58), where the APU interrupt that
 * brings it is held off: the game froze for good, opening and closing the
 * quit window a few times in a row. Here, at the flip,
 * no DirectSound call is in progress, so the interrupt gets through. */
extern void xbox_HoldClock(int on);   /* v312d: kernel_hal.c, time held */
static void game_unhold(void)
{
    xbox_HoldClock(0);
    InterlockedExchange(&g_xbox_game_held, 0);
    Sleep(50);                            /* ~30 APU frames: the voices run, the interrupt is taken */
}

void render_quit_hold(void)
{
    if (!xbox_DialogOpen() || !s_last_win || s_state != 1)
        return;
    xbox_HoldClock(1);
    InterlockedExchange(&g_xbox_game_held, 1);
    fprintf(stderr, "[QUIT] game held\n");
    while (xbox_DialogOpen()) {
        xbox_QuitDialogPoll();
        if (!gl_window_present(s_last_win))
            break;
        Sleep(16);
    }
    game_unhold();
    fprintf(stderr, "[QUIT] game goes on\n");
}

/* a message that ends the game (host/message.cpp): held as by the quit window, and never let go */
extern char g_xbox_message[13][96];
extern void xbox_MessagePoll(void);

void render_message_hold(void)
{
    if (!g_xbox_message[0][0] || !s_last_win || s_state != 1)
        return;
    InterlockedExchange(&g_xbox_game_held, 1);
    for (;;) {
        gl_window_present(s_last_win);
        xbox_MessagePoll();
        Sleep(16);
    }
}

/* v253: shaders built before the game starts. At the game's first frame in the window the shaders and
 * pipelines of every known setup (setups.h) are asked for, and the game held there (as by the quit
 * window, its sound too) until they are made, with "Building Shaders (x of y)" at the bottom of the
 * window if it takes a moment. After that, once a frame: those whose vertex program the game has
 * only now created. RECOMP_GL_PREBUILD=0 turns it off. */
char g_gl_build_msg[64];   /* drawn by overlay.h while not empty */

void render_prebuild_hold(void)
{
    static int done;
    static unsigned programs;                  /* s_vobj_made when the setups were last gone through */
    const uint64_t sec = (uint64_t)SDL_GetPerformanceFrequency();
    const char *e;
    uint64_t t0, shown;
    unsigned i = 0, made = 0, total = 0;
    int held = 0;
    if (s_state != 1 || !s_last_win)
        return;
    if (done) {
        if (s_setups_waiting && programs != s_vobj_made) {
            programs = s_vobj_made;
            s_setups_waiting = 0;
            setups_ahead(0, ~0ull);
        }
        return;
    }
    done = 1;
    e = getenv("RECOMP_GL_PREBUILD");
    if (e && e[0] == '0')
        return;
    s_setups = setups_count();
    if (!s_setups || !(s_setup_done = (uint8_t *)calloc(s_setups, 1)))
        return;
    programs = s_vobj_made;
    t0 = shown = TM_NOW();
    for (;;) {
        if (i < s_setups)
            i = setups_ahead(i, TM_NOW() + sec / 60);
        else
            Sleep(16);
        rb_pipes_ahead(&made, &total);
        if ((i == s_setups && made >= total) || TM_NOW() - t0 > sec * 300)
            break;                             /* all made (or 5 minutes: the rest while playing) */
        if (TM_NOW() - shown < sec / 30)
            continue;
        shown = TM_NOW();
        if (!held) {
            held = 1;
            xbox_HoldClock(1);
            InterlockedExchange(&g_xbox_game_held, 1);
        }
        /* a backend without pipelines of its own: the setups are the count */
        snprintf(g_gl_build_msg, sizeof g_gl_build_msg, "Building Shaders (%u out of %u built)",
                 total ? made : i, total && i == s_setups ? total : s_setups);
        if (!gl_window_present(s_last_win))
            break;
    }
    g_gl_build_msg[0] = 0;
    if (held)
        game_unhold();
    fprintf(stderr, "[SETUPS] ready before the start: %u of %u (%u wait for the game's vertex programs), %u pipelines, %.1f s\n",
            i - s_setups_waiting, s_setups, s_setups_waiting, made, (double)(TM_NOW() - t0) / (double)sec);
}

/* v312e: the new boost effect, at the place in the frame
 * the game drew its own (jsrf_boost.c puts a mark in the command stream
 * there: the recomp's executor, ws_fill_mark): the 3D picture drawn so far, in the
 * surface being drawn into, goes through a radial blur with speed lines
 * (boost_fx.h); the HUD is drawn over it after. strength 0..1. */
void render_boost_fx(float strength)
{
    static int said;
    static unsigned frames;
    GlSurf *c = s_cur;
    float cy;
    if (s_state != 1 || !c || !c->target || c->w < 320 || c->h < 240 || strength <= 0.0f)
        return;
    {   /* the clear centre's height: RECOMP_BOOST_CENTER_Y (0 top .. 1 bottom
         * of the picture), the player's place by default */
        static float y = -1.0f;
        if (y < 0.0f) {
            const char *e = getenv("RECOMP_BOOST_CENTER_Y");
            y = e && *e ? (float)atof(e) : 0.53f;   /* v312g */
            if (y < 0.0f || y > 1.0f) y = 0.53f;
        }
        cy = 1.0f - y;                  /* GL's texture rows go up */
    }
    if (!said++)
        fprintf(stderr, "[BOOST] the new boost effect drawn (%dx%d)\n", SC(c->w), SC(c->h));
    rb_target_boost(c->target, strength > 1.0f ? 1.0f : strength, (float)(frames++) / 60.0f, 0.5f, cy);
    c->dirty = 1;
    c->draws++;
}

static void start_present_read(GlSurf *s, int win)
{
    see_flush(2);                              /* v313v: the held glass first */
    {
        uint32_t pw = win ? (uint32_t)SC(s->w) : s->w, ph = win ? (uint32_t)SC(s->h) : s->h;
        /* the window takes the full-size frame; guest memory its own size */
        rb_read_start(s->target, (int)pw, (int)ph);
        s_pend.surf = s;
        s_pend.draws = s->draws;
        s_pend.win = win;
        s_pend.pw = pw; s_pend.ph = ph;
    }
}

/* ── textures ─────────────────────────────────────────────────────────── */

#define RD_TEXTURES 512
typedef struct {
    uint32_t va, w, h, pitch, color, palette, cube, bytes;
    uint64_t hash;
    uint32_t checked_frame;   /* hash verified this frame */
    uint64_t shash;           /* v143: sparse hash, see tex_sparse */
    uint32_t full_frame;      /* v143: frame of the last full hash */
    uint32_t used;
    uint32_t id;         /* the backend's texture, 0 before the first upload */
    RbTexDesc d;         /* ...its shape */
    int      mips;       /* its other levels hold level 0's mips */
    int      rewritten;  /* seen changing between two binds of one frame */
    int      from_gpu;   /* contents copied from a render target on the GPU */
    uint32_t src_target; /* ...from this one */
    uint32_t src_draws;  /* ...as of this many draws into it */
    int      comp;       /* v80: uploaded as S3TC with the guest's mip chain */
    int      standin;    /* v310i: a bigger stand-in went up: mips whatever the filter */
    XboxGwMark wm, wmp;  /* v117: write-watch over its bytes and its palette */
    uint32_t w_dirty_frame, w_ban;   /* ...last frame it reported a write; off until */
    int      w_streak;   /* ...frames in a row it did */
    uint32_t probe_frame;   /* v167: frame of the mid-frame re-checks below */
    int      probes;        /* ...how many of them so far */
} GlTex;
static int s_dxt_ok = -1;      /* S3TC uploads usable */
static uint32_t s_n_texcomp;   /* of the uploads, how many went up compressed */

/* The compressed format and block bytes for a guest DXT colour format, or -1. */
static int tex_dxt_format(uint32_t color, uint32_t *block)
{
    switch (color) {
    case 0x0C: *block = 8;  return RB_TF_DXT1;
    case 0x0E: *block = 16; return RB_TF_DXT3;
    case 0x0F: *block = 16; return RB_TF_DXT5;
    }
    return -1;
}

/* e's backend texture in this shape: the one it has when that is it, else a new one */
static int tex_shape(GlTex *e, int format, int cube, uint32_t w, uint32_t h, uint32_t levels)
{
    RbTexDesc d;
    d.format = (uint32_t)format; d.cube = cube ? 1 : 0; d.w = w; d.h = h; d.levels = levels;
    if (e->id && !memcmp(&d, &e->d, sizeof d))
        return 1;
    rb_tex_free(e->id);
    e->d = d;
    e->id = rb_tex_make(&d);
    return e->id != 0;
}
static uint32_t tex_levels(uint32_t w, uint32_t h)      /* down to 1x1 */
{
    uint32_t n = 1;
    while (w > 1 || h > 1) { w >>= 1; h >>= 1; n++; }
    return n;
}
/* mipmapped when the title asks: a power of two each way and normalised coordinates */
static int tex_mippable(const RdTexture *t)
{
    return !(t->width & (t->width - 1)) && !(t->height & (t->height - 1)) && t->normalised;
}
static GlTex s_tex[RD_TEXTURES];
static uint32_t s_tex_clock;
#define RD_TEX_HINTS 2048
static uint16_t s_tex_hint[RD_TEX_HINTS];   /* index + 1 into s_tex */

static void textures_invalidate_range(uint32_t va, uint32_t bytes)
{
    int i;
    for (i = 0; i < RD_TEXTURES; i++)
        if (s_tex[i].id && s_tex[i].va < va + bytes && va < s_tex[i].va + s_tex[i].bytes) {
            s_tex[i].checked_frame = 0;
            s_tex[i].wm.ok = 0;
        }
}

/* v143: without the write-watch (Wine/Proton), every texture bound in a
 * frame was hashed in full every frame: ~100k hashes, 0.7 s in 10 s on a
 * Steam Deck. Now a texture of 16 KB or more is checked each frame by a
 * sparse hash (8 bytes every 512, plus the last 8 and the palette), and in
 * full every 16 frames or when the sparse hash changes. New data loaded over
 * a texture changes nearly every sampled word and is caught at once; an edit
 * that misses every sample shows within 16 frames. Textures seen changing
 * within a frame keep the full check on every bind.
 * RECOMP_GL_TEX_FULLCHECK=1 hashes everything in full, as before. */
static uint64_t s_n_sparse;            /* checks answered by tex_sparse */
static int tex_sparse_on(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RECOMP_GL_TEX_FULLCHECK");
        v = !(e && e[0] == '1');
    }
    return v;
}
static uint64_t tex_sparse(const RdTexture *t, const uint8_t *mem)
{
    const uint8_t *p = mem + t->offset;
    uint64_t h = 0x9E3779B97F4A7C15ull ^ t->bytes, w;
    uint32_t i;
    for (i = 0; i + 8 <= t->bytes; i += 512) {
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    if (t->bytes >= 8) {
        memcpy(&w, p + t->bytes - 8, 8);
        h = (h ^ w) * 0x100000001B3ull;
    }
    if (t->palette)
        h ^= hash_bytes(mem + t->palette, 1024) * 31u;
    return h;
}

/* ---- v310: bigger stand-ins for DXT textures (render.h) ---- */

/* DXT3 blocks: 8 bytes of alpha (4 bits a pixel), two RGB565 colours, 2-bit
 * indices. Decoded to 16 RGBA pixels, and back. */
static void dxt3_dec(const uint8_t *b, uint8_t px[16][4])
{
    uint8_t c[4][3];
    int i;
    for (i = 0; i < 2; i++) {
        unsigned v = b[8 + i * 2] | b[9 + i * 2] << 8;
        c[i][0] = (uint8_t)(((v >> 11) & 31) * 255 / 31);
        c[i][1] = (uint8_t)(((v >> 5) & 63) * 255 / 63);
        c[i][2] = (uint8_t)((v & 31) * 255 / 31);
    }
    for (i = 0; i < 3; i++) {
        c[2][i] = (uint8_t)((2 * c[0][i] + c[1][i]) / 3);
        c[3][i] = (uint8_t)((c[0][i] + 2 * c[1][i]) / 3);
    }
    for (i = 0; i < 16; i++) {
        int ix = (b[12 + i / 4] >> ((i & 3) * 2)) & 3;
        px[i][0] = c[ix][0]; px[i][1] = c[ix][1]; px[i][2] = c[ix][2];
        px[i][3] = (uint8_t)(((b[i >> 1] >> ((i & 1) * 4)) & 15) * 17);
    }
}

static unsigned rgb565(int r, int g, int b)
{
    return (unsigned)((r * 31 + 127) / 255) << 11 | (unsigned)((g * 63 + 127) / 255) << 5
         | (unsigned)((b * 31 + 127) / 255);
}

static void dxt3_enc(uint8_t px[16][4], uint8_t *b)
{
    int lo[3] = {255, 255, 255}, hi[3] = {0, 0, 0}, i, j, c[4][3];
    unsigned c0, c1;
    memset(b, 0, 16);
    for (i = 0; i < 16; i++) {
        b[i >> 1] |= (uint8_t)(((px[i][3] * 15 + 127) / 255) << ((i & 1) * 4));
        for (j = 0; j < 3; j++) {
            if (px[i][j] < lo[j]) lo[j] = px[i][j];
            if (px[i][j] > hi[j]) hi[j] = px[i][j];
        }
    }
    c0 = rgb565(hi[0], hi[1], hi[2]);
    c1 = rgb565(lo[0], lo[1], lo[2]);
    b[8] = (uint8_t)c0; b[9] = (uint8_t)(c0 >> 8);
    b[10] = (uint8_t)c1; b[11] = (uint8_t)(c1 >> 8);
    for (i = 0; i < 2; i++) {
        unsigned v = i ? c1 : c0;
        c[i][0] = (int)((v >> 11) & 31) * 255 / 31;
        c[i][1] = (int)((v >> 5) & 63) * 255 / 63;
        c[i][2] = (int)(v & 31) * 255 / 31;
    }
    for (j = 0; j < 3; j++) {
        c[2][j] = (2 * c[0][j] + c[1][j]) / 3;
        c[3][j] = (c[0][j] + 2 * c[1][j]) / 3;
    }
    for (i = 0; i < 16; i++) {
        int best = 0, bd = 1 << 30, k;
        for (k = 0; k < 4; k++) {
            int dr = px[i][0] - c[k][0], dg = px[i][1] - c[k][1], db = px[i][2] - c[k][2];
            int d = dr * dr * 2 + dg * dg * 4 + db * db;
            if (d < bd) { bd = d; best = k; }
        }
        b[12 + i / 4] |= (uint8_t)(best << ((i & 3) * 2));
    }
}

/* ---- v312b: no dark seams around 2D art (finding from ReJet,
 * github.com/Rossybergg/ReJet) ----
 * A texel whose alpha is 0 keeps a colour, mostly black. The bilinear filter
 * mixes that colour into the edge of the art next to it, so menu art, the
 * HUD and text had a dark rim, more visible the higher the resolution.
 * DXT1's see-through texels are always (0,0,0,0), so the shader divides the
 * filtered colour by its alpha (u_tvalid == 2). For DXT3 and DXT5 the colour
 * is whatever the artist stored: at upload (a copy, never the guest's
 * memory) each see-through texel takes the colour index of the nearest
 * visible texel of its block, and a block with none visible takes its
 * neighbours' average colour. RECOMP_GL_DXT_FRINGE=0: off. */
static int dxt_fringe_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("RECOMP_GL_DXT_FRINGE");
        on = !(e && e[0] == '0');
    }
    return on;
}

/* the 16 alphas of a DXT3 (dxt5 = 0) or DXT5 block */
static void dxt_alphas(const uint8_t *b, int dxt5, uint8_t a[16])
{
    int i;
    if (!dxt5) {
        for (i = 0; i < 16; i++)
            a[i] = (uint8_t)(((b[i >> 1] >> ((i & 1) * 4)) & 15) * 17);
        return;
    }
    {
        unsigned a0 = b[0], a1 = b[1], pal[8];
        uint64_t bits = 0;
        for (i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
        pal[0] = a0; pal[1] = a1;
        if (a0 > a1) {
            for (i = 1; i < 7; i++) pal[i + 1] = ((7 - i) * a0 + i * a1) / 7;
        } else {
            for (i = 1; i < 5; i++) pal[i + 1] = ((5 - i) * a0 + i * a1) / 5;
            pal[6] = 0; pal[7] = 255;
        }
        for (i = 0; i < 16; i++)
            a[i] = (uint8_t)pal[(bits >> (3 * i)) & 7];
    }
}

/* One mip level of bw x bh DXT3/DXT5 blocks, in place. */
static void dxt_bleed_level(uint8_t *blk, uint32_t bw, uint32_t bh, int dxt5)
{
    uint32_t n = bw * bh, i, bx, by;
    /* per block: 0 all see-through, 1 some visible; and the visible average */
    uint8_t *vis = (uint8_t *)calloc(n, 1);
    uint8_t (*avg)[3] = (uint8_t (*)[3])malloc(n * 3);
    if (!vis || !avg) { free(vis); free(avg); return; }
    for (i = 0; i < n; i++) {
        uint8_t *b = blk + i * 16, a[16], px[16][4];
        int k, j, sum[3] = {0, 0, 0}, nv = 0, any0 = 0;
        dxt_alphas(b, dxt5, a);
        for (k = 0; k < 16; k++) { if (a[k]) nv++; else any0 = 1; }
        if (!nv) continue;
        dxt3_dec(b, px);
        for (k = 0; k < 16; k++)
            if (a[k]) for (j = 0; j < 3; j++) sum[j] += px[k][j];
        for (j = 0; j < 3; j++) avg[i][j] = (uint8_t)(sum[j] / nv);
        vis[i] = 1;
        if (!any0) continue;
        {   /* see-through texels: the index of the nearest visible one */
            uint32_t idx = (uint32_t)b[12] | (uint32_t)b[13] << 8
                         | (uint32_t)b[14] << 16 | (uint32_t)b[15] << 24, out = idx;
            for (k = 0; k < 16; k++) {
                int best = -1, bd = 99, m;
                if (a[k]) continue;
                for (m = 0; m < 16; m++) {
                    int dx = (k & 3) - (m & 3), dy = (k >> 2) - (m >> 2), d;
                    if (!a[m]) continue;
                    d = dx * dx + dy * dy;
                    if (d < bd) { bd = d; best = m; }
                }
                out &= ~(3u << (2 * k));
                out |= ((idx >> (2 * best)) & 3u) << (2 * k);
            }
            b[12] = (uint8_t)out; b[13] = (uint8_t)(out >> 8);
            b[14] = (uint8_t)(out >> 16); b[15] = (uint8_t)(out >> 24);
        }
    }
    /* blocks with nothing visible next to ones with something: one colour */
    for (by = 0; by < bh; by++)
        for (bx = 0; bx < bw; bx++) {
            uint8_t *b = blk + (by * bw + bx) * 16;
            int sum[3] = {0, 0, 0}, nn = 0, dx, dy, j;
            unsigned c;
            if (vis[by * bw + bx]) continue;
            for (dy = -1; dy <= 1; dy++)
                for (dx = -1; dx <= 1; dx++) {
                    int x = (int)bx + dx, y = (int)by + dy;
                    if (x < 0 || y < 0 || x >= (int)bw || y >= (int)bh) continue;
                    if (!vis[y * bw + x]) continue;
                    for (j = 0; j < 3; j++) sum[j] += avg[y * bw + x][j];
                    nn++;
                }
            if (!nn) continue;
            c = rgb565(sum[0] / nn, sum[1] / nn, sum[2] / nn);
            b[8] = b[10] = (uint8_t)c;
            b[9] = b[11] = (uint8_t)(c >> 8);
            b[12] = b[13] = b[14] = b[15] = 0;
        }
    free(vis);
    free(avg);
}

void render_dxt3_shrink(const void *src_, int w, int h, int k, void *dst_)
{
    const uint8_t *src = (const uint8_t *)src_;
    uint8_t *dst = (uint8_t *)dst_;
    int sbw = w / 4, nbw = w / k / 4, nbh = h / k / 4, bx, by;
    uint8_t tmp[16][4], out[16][4];
    for (by = 0; by < nbh; by++)
        for (bx = 0; bx < nbw; bx++) {
            unsigned sum[16][4];
            int i, j, x, y;
            memset(sum, 0, sizeof sum);
            /* the k x k source blocks behind this one */
            for (j = 0; j < k; j++)
                for (i = 0; i < k; i++) {
                    dxt3_dec(src + ((size_t)(by * k + j) * (size_t)sbw + (size_t)(bx * k + i)) * 16, tmp);
                    for (y = 0; y < 4; y++)
                        for (x = 0; x < 4; x++) {
                            int q = ((j * 4 + y) / k) * 4 + (i * 4 + x) / k, c;
                            for (c = 0; c < 4; c++) sum[q][c] += tmp[y * 4 + x][c];
                        }
                }
            for (i = 0; i < 16; i++)
                for (j = 0; j < 4; j++)
                    out[i][j] = (uint8_t)((sum[i][j] + (unsigned)(k * k) / 2) / (unsigned)(k * k));
            dxt3_enc(out, dst + ((size_t)by * (size_t)nbw + (size_t)bx) * 16);
        }
}

#define STANDIN_MAX 8
#define STANDIN_LEV 4   /* the levels above the guest's own: up to 8 times */
typedef struct {
    uint64_t key;       /* hash_bytes of the guest's level 0 */
    size_t n;           /* its size */
    int w, h, nlev;     /* the biggest level; how many levels above the guest's */
    uint8_t *lev[STANDIN_LEV];
    size_t lsz[STANDIN_LEV];
    int rgba;           /* v310i: lev[0] is w x h B8G8R8A8, nothing compressed */
    uint32_t used;      /* for throwing out the oldest */
    int hits;
} StandIn;
static StandIn s_standin[STANDIN_MAX];
static SDL_SpinLock s_standin_lock;
static uint32_t s_standin_clock;
static int s_standin_any;

static void standin_free(StandIn *e)
{
    int i;
    for (i = 0; i < e->nlev; i++) free(e->lev[i]);
    e->nlev = 0;
}

static void standin_put(StandIn *ne);

void render_tex_standin(const void *guest, size_t n, int w, int h, const void *data, size_t size)
{
    uint64_t key = hash_bytes((const uint8_t *)guest, n);
    StandIn ne;
    memset(&ne, 0, sizeof ne);
    ne.key = key; ne.n = n; ne.w = w; ne.h = h;
    /* the given level, then each half of it until the guest's size (n bytes) */
    while (ne.nlev < STANDIN_LEV) {
        size_t sz = ne.nlev ? ne.lsz[ne.nlev - 1] / 4 : size;
        int lw = w >> ne.nlev, lh = h >> ne.nlev;
        if (sz <= n || lw < 8 || lh < 8)
            break;
        ne.lev[ne.nlev] = (uint8_t *)malloc(sz);
        if (!ne.lev[ne.nlev])
            break;
        if (ne.nlev)
            render_dxt3_shrink(ne.lev[ne.nlev - 1], lw * 2, lh * 2, 2, ne.lev[ne.nlev]);
        else
            memcpy(ne.lev[0], data, size);
        ne.lsz[ne.nlev++] = sz;
    }
    if (!ne.nlev)
        return;
    standin_put(&ne);
}

static void standin_put(StandIn *ne_)
{
    StandIn ne = *ne_, *e = NULL;
    uint64_t key = ne.key;
    size_t n = ne.n;
    int i, w = ne.w, h = ne.h;
    SDL_AtomicLock(&s_standin_lock);
    for (i = 0; i < STANDIN_MAX; i++)
        if (s_standin[i].nlev && s_standin[i].key == key && s_standin[i].n == n) { e = &s_standin[i]; break; }
    for (i = 0; !e && i < STANDIN_MAX; i++)        /* a free one */
        if (!s_standin[i].nlev) e = &s_standin[i];
    if (!e) {                                       /* else the oldest */
        e = &s_standin[0];
        for (i = 1; i < STANDIN_MAX; i++)
            if (s_standin[i].used < e->used) e = &s_standin[i];
    }
    standin_free(e);
    *e = ne;
    e->used = ++s_standin_clock;
    s_standin_any = 1;
    SDL_AtomicUnlock(&s_standin_lock);
    fprintf(stderr, "[GL] stand-in %dx%d (%s) for a %u-byte texture (%016llX)\n", w, h,
            ne.rgba ? "uncompressed" : ne.nlev > 1 ? "with mips" : "one level", (unsigned)n,
            (unsigned long long)key);
}

void render_tex_standin_bgra(const void *guest, size_t n, int w, int h, const void *bgra)
{
    StandIn ne;
    memset(&ne, 0, sizeof ne);
    ne.key = hash_bytes((const uint8_t *)guest, n);
    ne.n = n; ne.w = w; ne.h = h; ne.rgba = 1;
    ne.lsz[0] = (size_t)w * (size_t)h * 4u;
    ne.lev[0] = (uint8_t *)malloc(ne.lsz[0]);
    if (!ne.lev[0])
        return;
    memcpy(ne.lev[0], bgra, ne.lsz[0]);
    ne.nlev = 1;
    standin_put(&ne);
}

void render_dxt3_decode(const void *src, int w, int h, void *bgra)
{
    const uint8_t *b = (const uint8_t *)src;
    uint8_t *o = (uint8_t *)bgra, px[16][4];
    int bx, by, i;
    for (by = 0; by < h / 4; by++)
        for (bx = 0; bx < w / 4; bx++, b += 16) {
            dxt3_dec(b, px);
            for (i = 0; i < 16; i++) {
                uint8_t *q = o + ((size_t)(by * 4 + i / 4) * (size_t)w + (size_t)(bx * 4 + (i & 3))) * 4u;
                q[0] = px[i][2]; q[1] = px[i][1]; q[2] = px[i][0]; q[3] = px[i][3];
            }
        }
}

/* The guest's DXT chain at t: the levels of it in memory, each one's bytes in size[]. */
static uint32_t dxt_chain(const RdTexture *t, uint32_t block, uint32_t size[16])
{
    uint32_t n, levels = t->levels ? t->levels : 1, w = t->width, h = t->height;
    uint32_t off = 0, limit = 2u * t->bytes;             /* chain < 4/3 */
    for (n = 0; n < levels && n < 16; ) {
        uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
        size[n] = (bw ? bw : 1) * (bh ? bh : 1) * block;
        if (off + size[n] > limit)
            break;
        off += size[n++];
        if (w == 1 && h == 1)
            break;
        w = w > 1 ? w >> 1 : 1;
        h = h > 1 ? h >> 1 : 1;
    }
    return n;
}

/* The stand-in for t (its level 0's hash h) into tex: its own levels, then the
 * guest's chain from mem. How many levels went up, or 0; -1 for one
 * uncompressed level (v310i). */
static int standin_upload(GlTex *tex, const RdTexture *t, const uint8_t *mem, uint64_t h, int fmt,
                          uint32_t block)
{
    int i, n = 0;
    if (!s_standin_any)
        return 0;
    SDL_AtomicLock(&s_standin_lock);
    for (i = 0; i < STANDIN_MAX; i++) {
        StandIn *e = &s_standin[i];
        if (e->nlev && e->key == h && e->n == t->bytes && e->rgba) {
            tex_shape(tex, RB_TF_BGRA8, 0, (uint32_t)e->w, (uint32_t)e->h,
                      tex_levels((uint32_t)e->w, (uint32_t)e->h));
            rb_tex_write(tex->id, 0, 0, (uint32_t)e->lsz[0], e->lev[0]);
            e->used = ++s_standin_clock;
            if (e->hits++ < 3)
                fprintf(stderr, "[GL] stand-in %dx%d (uncompressed) used for texture %ux%u at 0x%08X\n",
                        e->w, e->h, t->width, t->height, t->offset);
            n = -1;
            break;
        }
        if (e->nlev && e->key == h && e->n == t->bytes) {
            uint32_t size[16], lv, chain = dxt_chain(t, block, size), off = t->offset;
            if (chain > 16u - (uint32_t)e->nlev)
                chain = 16u - (uint32_t)e->nlev;
            tex_shape(tex, fmt, 0, (uint32_t)e->w, (uint32_t)e->h, (uint32_t)e->nlev + chain);
            for (n = 0; n < e->nlev; n++)
                rb_tex_write(tex->id, 0, n, (uint32_t)e->lsz[n], e->lev[n]);
            for (lv = 0; lv < chain; lv++) {
                rb_tex_write(tex->id, 0, n++, size[lv], mem + off);
                off += size[lv];
            }
            e->used = ++s_standin_clock;
            if (e->hits++ < 3)
                fprintf(stderr, "[GL] stand-in %dx%d used for texture %ux%u at 0x%08X (%016llX), %d levels\n",
                        e->w, e->h, t->width, t->height, t->offset, (unsigned long long)h, n);
            break;
        }
    }
    SDL_AtomicUnlock(&s_standin_lock);
    return n;
}

/* v310c: a texture the size of a stand-in's that it didn't match, logged
 * (the first 24): what to look at when a bigger graffiti doesn't show */
static void standin_miss(const RdTexture *t, uint64_t h)
{
    static int logged;
    int i, same_size = 0;
    if (!s_standin_any || logged >= 24)
        return;
    for (i = 0; i < STANDIN_MAX; i++)
        if (s_standin[i].nlev && s_standin[i].n == t->bytes && s_standin[i].key != h) same_size = 1;
        else if (s_standin[i].nlev && s_standin[i].key == h) return;
    if (!same_size)
        return;
    logged++;
    fprintf(stderr, "[GL] stand-in not matched: texture %ux%u format 0x%02X levels %u at 0x%08X (%016llX)\n",
            t->width, t->height, t->color, t->levels, t->offset, (unsigned long long)h);
}

/* v310e: bigger stand-ins for textures uploaded decoded (any format but
 * DXT), matched by the decoded texels (A8R8G8B8, row 0 first): the same
 * pixels whatever format and swizzle the title made of them. */
#define RGBA_STANDIN_MAX 16
typedef struct {
    uint64_t key;       /* hash_bytes of the small texels */
    int sw, sh, w, h;
    uint32_t *data;     /* w x h */
    uint32_t *small;    /* sw x sh: v310h, looked for inside bigger textures */
    uint32_t used;
    int hits;
} RgbaStandIn;
static RgbaStandIn s_rstandin[RGBA_STANDIN_MAX];
static SDL_SpinLock s_rstandin_lock;
static int s_rstandin_any;

void render_tex_standin_rgba(const void *small, int sw, int sh, const void *big, int w, int h)
{
    uint64_t key = hash_bytes((const uint8_t *)small, (size_t)sw * (size_t)sh * 4u);
    uint32_t *copy = (uint32_t *)malloc((size_t)w * (size_t)h * 4u);
    uint32_t *scopy = (uint32_t *)malloc((size_t)sw * (size_t)sh * 4u);
    RgbaStandIn *e = NULL;
    int i;
    if (!copy || !scopy || sw < 8 || sh < 8 || w % sw || h % sh || w / sw != h / sh) {
        free(copy);
        free(scopy);
        return;
    }
    memcpy(copy, big, (size_t)w * (size_t)h * 4u);
    memcpy(scopy, small, (size_t)sw * (size_t)sh * 4u);
    SDL_AtomicLock(&s_rstandin_lock);
    for (i = 0; i < RGBA_STANDIN_MAX; i++)
        if (s_rstandin[i].data && s_rstandin[i].key == key) { e = &s_rstandin[i]; break; }
    for (i = 0; !e && i < RGBA_STANDIN_MAX; i++)
        if (!s_rstandin[i].data) e = &s_rstandin[i];
    if (!e) {
        e = &s_rstandin[0];
        for (i = 1; i < RGBA_STANDIN_MAX; i++)
            if (s_rstandin[i].used < e->used) e = &s_rstandin[i];
    }
    free(e->data);
    free(e->small);
    e->key = key; e->sw = sw; e->sh = sh; e->w = w; e->h = h; e->data = copy; e->small = scopy; e->hits = 0;
    e->used = ++s_standin_clock;
    s_rstandin_any = 1;
    SDL_AtomicUnlock(&s_rstandin_lock);
}

/* v310h: where small (sw x sh) is inside px (W x H), by its middle row
 * and then all of it: 1 and *ox, *oy */
static int rgba_find(const uint32_t *px, int W, int H, const uint32_t *small, int sw, int sh,
                     int *ox, int *oy)
{
    const int r = sh / 2;
    const uint32_t *need = small + (size_t)r * (size_t)sw;
    int y, x, j;
    if (sw > W || sh > H)
        return 0;
    for (y = r; y <= H - (sh - r); y++) {
        const uint32_t *row = px + (size_t)y * (size_t)W;
        for (x = 0; x <= W - sw; x++) {
            if (row[x] != need[0] || memcmp(row + x, need, (size_t)sw * 4u))
                continue;
            for (j = 0; j < sh; j++)
                if (memcmp(px + (size_t)(y - r + j) * (size_t)W + (size_t)x,
                           small + (size_t)j * (size_t)sw, (size_t)sw * 4u))
                    break;
            if (j == sh) {
                *ox = x;
                *oy = y - r;
                return 1;
            }
        }
    }
    return 0;
}

/* the decoded texels px of t: a stand-in for them, or a bigger copy of
 * them with the stand-ins found inside put over their small ones (v310h:
 * the graffiti select copies its pictures into a bigger texture), uploaded:
 * 1. Texel coordinates are scaled by the guest's size, so a bigger GL
 * texture is drawn the same either way. */
#define RGBA_FOUND_MAX 8
static int rgba_standin_upload(GlTex *tex, const RdTexture *t, const uint32_t *px)
{
    int i, done = 0, nf = 0, K = 1;
    uint64_t key = 0;
    int fx[RGBA_FOUND_MAX], fy[RGBA_FOUND_MAX];
    RgbaStandIn *fe[RGBA_FOUND_MAX];
    const int W = (int)t->width, H = (int)t->height;
    static int logged;
    if (!s_rstandin_any || t->cube || W < 8 || H < 8)
        return 0;
    SDL_AtomicLock(&s_rstandin_lock);
    for (i = 0; i < RGBA_STANDIN_MAX; i++) {
        RgbaStandIn *e = &s_rstandin[i];
        if (!e->data)
            continue;
        if (e->sw == W && e->sh == H) {
            if (!key)
                key = hash_bytes((const uint8_t *)px, (size_t)W * (size_t)H * 4u);
            if (e->key == key) {
                tex_shape(tex, RB_TF_BGRA8, 0, (uint32_t)e->w, (uint32_t)e->h,
                          tex_mippable(t) ? tex_levels((uint32_t)e->w, (uint32_t)e->h) : 1);
                rb_tex_write(tex->id, 0, 0, (uint32_t)e->w * (uint32_t)e->h * 4u, e->data);
                e->used = ++s_standin_clock;
                if (e->hits++ < 2)
                    fprintf(stderr, "[GL] stand-in %dx%d used for texture %ux%u format 0x%02X at 0x%08X\n",
                            e->w, e->h, t->width, t->height, t->color, t->offset);
                done = 1;
                break;
            }
        } else if (nf < RGBA_FOUND_MAX && e->small && rgba_find(px, W, H, e->small, e->sw, e->sh, &fx[nf], &fy[nf])) {
            int k = e->w / e->sw;
            if ((size_t)W * (size_t)k * (size_t)H * (size_t)k <= (size_t)8192 * 8192) {
                fe[nf++] = e;
                if (k > K) K = k;
            }
        }
    }
    if (!done && nf) {
        size_t BW = (size_t)W * (size_t)K, BH = (size_t)H * (size_t)K;
        uint32_t *big = (uint32_t *)malloc(BW * BH * 4u);
        if (big) {
            size_t x, y;
            int n;
            for (y = 0; y < BH; y++) {                      /* the texture, each texel K x K */
                const uint32_t *src = px + (y / (size_t)K) * (size_t)W;
                uint32_t *dst = big + y * BW;
                for (x = 0; x < BW; x++) dst[x] = src[x / (size_t)K];
            }
            for (n = 0; n < nf; n++) {                      /* the big pictures over them */
                const RgbaStandIn *e = fe[n];
                int f = K / (e->w / e->sw);                 /* 1 when this one is the biggest */
                size_t pw = (size_t)e->w * (size_t)f, ph = (size_t)e->h * (size_t)f;
                for (y = 0; y < ph; y++) {
                    uint32_t *dst = big + ((size_t)fy[n] * (size_t)K + y) * BW + (size_t)fx[n] * (size_t)K;
                    const uint32_t *src = e->data + (y / (size_t)f) * (size_t)e->w;
                    for (x = 0; x < pw; x++) dst[x] = src[x / (size_t)f];
                }
                fe[n]->used = ++s_standin_clock;
            }
            tex_shape(tex, RB_TF_BGRA8, 0, (uint32_t)BW, (uint32_t)BH,
                      tex_mippable(t) ? tex_levels((uint32_t)BW, (uint32_t)BH) : 1);
            rb_tex_write(tex->id, 0, 0, (uint32_t)(BW * BH * 4u), big);
            free(big);
            done = 1;
            if (logged < 24) {
                logged++;
                fprintf(stderr, "[GL] texture %ux%u format 0x%02X at 0x%08X made %zux%zu: %d bigger picture(s), the first at %d,%d\n",
                        t->width, t->height, t->color, t->offset, BW, BH, nf, fx[0], fy[0]);
            }
        }
    }
    SDL_AtomicUnlock(&s_rstandin_lock);
    return done;
}

static uint64_t tex_hash(const RdTexture *t, const uint8_t *mem)
{
    uint64_t h = hash_bytes(mem + t->offset, t->bytes);
    if (t->palette)
        h ^= hash_bytes(mem + t->palette, 1024) * 31u;
    return h;
}


static uint8_t tex_addr(uint32_t mode)
{
    return mode == 1 ? RB_ADDR_WRAP : mode == 2 ? RB_ADDR_MIRROR : RB_ADDR_CLAMP;
}

/* v80: DXT textures go up as they are. Decoding every block to RGBA8 on the CPU, uploading four to
 * eight times the bytes and then generating mips was the other half of the area-entry hitches (run
 * 79: 96-120 uploads, 180-220 ms in one frame). The GPU reads S3TC natively and the guest's own mip
 * chain follows level 0 in memory, so there is nothing to decode or generate. RECOMP_GL_DXT=0
 * restores the CPU decode. 0: the driver refused it. */
static int dxt_upload(GlTex *e, const RdTexture *t, const uint8_t *mem, int dxt, uint32_t block)
{
    uint32_t size[16], lv, n = dxt_chain(t, block, size), off = t->offset;
    if (!n || !tex_shape(e, dxt, 0, t->width, t->height, n))
        return 0;
    for (lv = 0; lv < n; lv++) {
        /* v312b: DXT3/5 see-through texels take their visible neighbours' colour
         * (dxt_bleed_level) */
        const uint8_t *src = mem + off;
        uint8_t *cp = NULL;
        int ok;
        if (block == 16 && dxt_fringe_on() && (cp = (uint8_t *)malloc(size[lv])) != NULL) {
            uint32_t bw = ((t->width >> lv) + 3) / 4, bh = ((t->height >> lv) + 3) / 4;
            memcpy(cp, src, size[lv]);
            dxt_bleed_level(cp, bw ? bw : 1, bh ? bh : 1, dxt == RB_TF_DXT5);
            src = cp;
        }
        ok = rb_tex_write(e->id, 0, (int)lv, size[lv], src);
        free(cp);
        if (!ok)
            return 0;
        off += size[lv];
    }
    return 1;
}

/* Can `g`'s GL texture stand for texture `t`? Same memory from its first
 * byte, same row pitch, inside the surface, a linear format whose decode of
 * what the surface would hold is what the GL copy holds. */
static int tex_from_surface_ok(const GlSurf *g, const RdTexture *t)
{
    if (t->cube || t->palette || !t->width || !t->height)
        return 0;
    if (t->offset != g->va || t->pitch != g->pitch
            || t->width > g->w || t->height > g->h)
        return 0;
    switch (t->color) {
    case 0x11: return g->bpp == 2;              /* LIN_R5G6B5 */
    case 0x12:                                  /* LIN_A8R8G8B8 */
    case 0x1E: return g->bpp == 4;              /* LIN_X8R8G8B8 */
    }
    return 0;
}

/* Guest rows run top-down; a surface's GL rows bottom-up (surf_upload), a
 * texture's top-down (bind_texture). So the blit flips. */
static void see_flush_for(uint32_t va);             /* v313v */
static void tex_copy_from_surface(GlTex *e, const RdTexture *t, GlSurf *g)
{
    see_flush_for(g->va);                      /* v313v: the held glass first */
    /* v314: a small target (128x128 or less) is read at its own size, as on
     * the Xbox. The game's boost bends its 128x128 picture of the scene over
     * the screen; at the console's 128x128 that picture is soft when
     * stretched across the screen, the haze's blur. Drawn at the renderer's
     * scale (2x-4x) it stayed sharp: the haze came out blocky, not blurred
     * (against the Xbox, JSRF-PC and JSRF Unleashed). The picture is
     * still drawn at the scale; the texture made from it is scaled down.
     * RECOMP_GL_SMALL_TARGETS=scaled: as before. */
    static int small_native = -1;
    int native;
    if (small_native < 0) {
        const char *v = getenv("RECOMP_GL_SMALL_TARGETS");
        small_native = !(v && v[0] == 's');
    }
    native = small_native && s_scale > 1 && g->w <= 128 && g->h <= 128;
    /* at the scaled size (v87), or the guest's */
    tex_shape(e, t->color == 0x1E ? RB_TF_BGRX8 : RB_TF_BGRA8, 0,
              native ? t->width : (uint32_t)SC(t->width),
              native ? t->height : (uint32_t)SC(t->height), 1);
    rb_tex_from_target(e->id, g->target, native ? (int)g->w : SC(g->w), native ? (int)g->h : SC(g->h));
    e->from_gpu = 1;
    e->src_target = g->target;
    e->src_draws = g->draws;
    e->hash = 0;            /* guest bytes are not what it holds */
    e->wm.ok = 0;
    e->checked_frame = s_frame;
    e->comp = 0;
    e->standin = 0;
    s_n_gpucopy++;
}

/* Bind stage `stage`'s texture to its unit, uploading it when its bytes have
 * changed. */
/* RECOMP_GL_TEX_PROBES: mid-frame re-checks per small texture on every 8th
 * frame (v167, default 3); a large value restores the old every-bind check */
static int s_tex_probes = -1;
/* v187t: a surface the GPU drew whose memory the CPU has since rewritten is
 * no longer that surface: the title freed it and loaded something else
 * there. Leaving graffiti select, the garage's textures were read from disc
 * into memory its previews had been drawn in; the first texture bound over
 * it read the stale previews back on top of them (the scrambled garage,
 * run 187s, 4:3 as well). The CPU's write wins: the GPU copy is dropped. */
static int surf_overwritten(GlSurf *g)
{
    if (!g->dirty || !g->host)
        return 0;
    if (guest_same(g->va, g->host, (uint32_t)surf_bytes(g), &g->wm, g->hash))
        return 0;
    {
        static int said;
        if (said++ < 8)
            fprintf(stderr, "[GL] surface %08X rewritten by the CPU after it was drawn;"
                    " its GPU copy is dropped\n", g->va);
    }
    g->dirty = 0;
    s_n_surf_overwritten++;
    xbox_gw_mark(g->va, (uint32_t)surf_bytes(g), &g->wm);
    g->hash = hash_bytes(g->host, surf_bytes(g));
    return 1;
}

/* The CPU is about to read or write [va, va + bytes) (a Direct3D lock, src/D3D/d3d_resource.cpp):
 * a target the GPU drew there and whose memory the CPU hasn't since rewritten is read back first, so
 * the CPU sees what was drawn and a partial write keeps the rest. The only time a target's pixels
 * leave the GPU for the game. */
void render_cpu_access(uint32_t va, uint32_t bytes)
{
    int k;
    if (s_state != 1 || !bytes)
        return;
    for (k = 0; k < RD_SURFS; k++) {
        GlSurf *g = &s_surf[k];
        if (g->target && g->dirty && g->va < va + bytes && va < g->va + (uint32_t)surf_bytes(g)
                && !surf_overwritten(g)) {
            present_finish_if(g);
            surf_readback(g, RB_LOCK);
        }
    }
}

/* Anisotropic filtering, the settings menu's choice (host/settings_menu.cpp): 0 for RECOMP_GL_ANISO;
   each change counted (tex_aniso) */
static volatile int s_aniso_set, s_aniso_gen;

void render_set_aniso(int n)
{
    s_aniso_set = n < 1 ? 1 : n;
    s_aniso_gen++;
}

/* v313f: RECOMP_TEX_FILTER=nearest (the textures are crisp
 * in the mod tool, blurred in the game). The game asks for bilinear and the
 * Xbox GPU smooths, as here; with this every texture the game binds is sampled
 * nearest, its pixels sharp up close (mipmapped ones still blend between
 * levels, so the distance doesn't shimmer). Our own passes (AA, upscaling,
 * the boost blur's final pass) keep their own samplers. */
static int tex_nearest(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("RECOMP_TEX_FILTER");
        on = e && (!strcmp(e, "nearest") || !strcmp(e, "point") || !strcmp(e, "1"));
        fprintf(stderr, "[GL] texture filter: %s (RECOMP_TEX_FILTER)\n",
                on ? "nearest (sharp pixels)" : "as the game asks");
    }
    return on;
}

/* v187v: RECOMP_GL_ANISO=2/4/8/16, or the settings menu's choice (render_set_aniso, read again when
 * it changes): anisotropic filtering of mipmapped textures (sharper ground and walls at an angle);
 * the original is off (1). Capped at what the driver offers. */
static int tex_aniso(void)
{
    static int aniso = -1, seen;
    if (aniso < 0 || seen != s_aniso_gen) {
        const char *ev = getenv("RECOMP_GL_ANISO");
        int mx = rb_caps()->aniso;
        seen = s_aniso_gen;
        aniso = s_aniso_set > 0 ? s_aniso_set : ev ? atoi(ev) : 1;
        if (aniso > 1 && mx) {
            if (aniso > mx) aniso = mx;
            if (aniso > 16) aniso = 16;
            fprintf(stderr, "[GL] anisotropic filtering %dx (RECOMP_GL_ANISO; driver"
                    " maximum reported %d)\n", aniso, mx);
        } else {
            if (aniso > 1)
                fprintf(stderr, "[GL] anisotropic filtering not offered by the driver\n");
            aniso = 1;
        }
    }
    return aniso;
}

static void bind_texture(int stage, const RdTexture *t)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    GlTex *e = NULL, *victim = &s_tex[0];
    if (s_tex_probes < 0) {
        const char *ev = getenv("RECOMP_GL_TEX_PROBES");
        s_tex_probes = ev ? atoi(ev) : 3;
    }
    uint32_t mag = (t->filter >> 24) & 0xF, min = (t->filter >> 16) & 0xFF;
    int i, linear, mips, gpu_now = 0;

#define TEX_MATCH(c) ((c)->used && (c)->va == t->offset && (c)->w == t->width \
        && (c)->h == t->height && (c)->color == t->color && (c)->palette == t->palette \
        && (c)->cube == (uint32_t)t->cube && (c)->pitch == t->pitch)
    /* v117: a direct-mapped hint before the scan of all 512 */
    uint32_t hk = ((t->offset >> 7) ^ (t->offset >> 17) ^ (t->width * 31u)
                   ^ (t->color * 131u)) & (RD_TEX_HINTS - 1);
    if (s_tex_hint[hk] && TEX_MATCH(&s_tex[s_tex_hint[hk] - 1]))
        e = &s_tex[s_tex_hint[hk] - 1];
    for (i = 0; !e && i < RD_TEXTURES; i++) {
        GlTex *c = &s_tex[i];
        if (TEX_MATCH(c)) {
            e = c;
            break;
        }
        if (c->used < victim->used)
            victim = c;
    }
#undef TEX_MATCH
    if (!e) {
        e = victim;
        e->va = t->offset; e->w = t->width; e->h = t->height;
        e->color = t->color; e->palette = t->palette; e->cube = (uint32_t)t->cube;
        e->pitch = t->pitch; e->bytes = t->bytes;
        e->hash = 0; e->checked_frame = 0; e->mips = 0; e->rewritten = 0;
        e->from_gpu = 0; e->src_target = 0; e->src_draws = 0;
        e->comp = 0; e->standin = 0;
        e->wm.ok = e->wmp.ok = 0; e->w_streak = 0; e->w_ban = 0;
    }
    s_tex_hint[hk] = (uint16_t)(e - s_tex + 1);
    e->used = ++s_tex_clock;

    /* A texture over a surface the GPU has drawn and not written back reads
     * the guest copy, so bring that up to date first (see bind_surface).
     *
     * v67: when the texture is exactly that surface's memory in a format the
     * GPU copy can stand for, copy it texture-to-texture on the GPU instead.
     * The read-back was a synchronous glReadPixels (CPU waits for the whole
     * queue, GPU then idles), plus a store, a hash, a decode and an upload:
     * run 66 spent 1.1-1.9 s of every 10 there, JSRF sampling its previous
     * frame. */
    {
        int k, n = 0;
        GlSurf *only = NULL;
        for (k = 0; k < RD_SURFS; k++) {
            GlSurf *g = &s_surf[k];
            if (g->target && g->dirty && g->va < t->offset + t->bytes
                    && t->offset < g->va + (uint32_t)surf_bytes(g)
                    && !surf_overwritten(g)) {
                n++;
                only = g;
            }
        }
        if (n == 1 && tex_from_surface_ok(only, t)) {
            if (!e->from_gpu || e->src_target != only->target || e->src_draws != only->draws)
                tex_copy_from_surface(e, t, only);
            gpu_now = 1;
        } else if (n) {
            for (k = 0; k < RD_SURFS; k++) {
                GlSurf *g = &s_surf[k];
                if (g->target && g->dirty && g->va < t->offset + t->bytes
                        && t->offset < g->va + (uint32_t)surf_bytes(g))
                {
                    static int said;
                    if (said++ < 6)
                        fprintf(stderr, "[GL] texture %08X %ux%u fmt %02X over surface %08X %ux%u"
                                " (%u surfaces): not copied on the GPU\n", t->offset, t->width,
                                t->height, t->color, g->va, g->w, g->h, n);
                    surf_readback(g, RB_TEXTURE);
                }
            }
        }
    }

    /* Small textures are re-checked on every bind: a title that streams
     * decals through one buffer rewrites it between draws of a frame, and
     * checking once a frame drew every one of them with the first image --
     * the flickering textures. Big ones (stage textures) once a frame. */
    /* ...but only the ones that have been caught doing it. Hashing every
     * small texture on every bind was 1.1 s of every 10 in play (run 58).
     * Every 8th frame all of them are checked on every bind; one whose bytes
     * change between two binds of the same frame is marked and from then on
     * always checked. The rest are checked once a frame. */
    /* v117: ...unless the write-watch has its pages. Then it is checked on
     * every bind, at no cost unless something wrote to the window since the
     * last check, and is hashed only when one of its pages was written. A
     * texture whose pages are written frame after frame (sharing them with
     * data the title rewrites) is left to the old policy for ten seconds at
     * a time, so it is not protected and faulted every frame. */
    if (e->bytes != t->bytes) {           /* same key, other level count */
        e->bytes = t->bytes;
        e->wm.ok = 0;
    }
    int watched = !gpu_now && e->wm.ok && (!t->palette || e->wmp.ok);
    int need;
    if (watched) {
        need = !(xbox_gw_clean(t->offset, t->bytes, &e->wm)
                 && (!t->palette || xbox_gw_clean(t->palette, 1024, &e->wmp)));
        if (!need) {
            s_n_wskip++;
        } else {
            if (s_frame - e->w_dirty_frame <= 2) e->w_streak++;
            else e->w_streak = 1;
            e->w_dirty_frame = s_frame;
            if (e->w_streak >= 16) {
                e->w_ban = s_frame + 600;
                e->w_streak = 0;
            }
        }
    } else {
        /* v167: on the every-8th-frame pass, a few re-checks per texture
         * rather than one on every bind: one change between two binds of the
         * frame is enough to mark it rewritten, and those are then checked on
         * every bind as before. Hashing it at each of its binds that frame
         * was most of the texture-check time in busy areas. */
        int probe = 0;
        if (!gpu_now && e->checked_frame == s_frame && t->bytes <= 256u * 1024u
                && !e->rewritten && (s_frame & 7) == 0) {
            if (e->probe_frame != s_frame) {
                e->probe_frame = s_frame;
                e->probes = 0;
            }
            probe = e->probes < s_tex_probes;
            if (probe)
                e->probes++;
        }
        need = !gpu_now && (e->checked_frame != s_frame
            || (t->bytes <= 256u * 1024u && e->rewritten) || probe);
        if (need && !e->rewritten && e->hash && t->bytes >= 16384u && tex_sparse_on()) {
            uint64_t sh = tex_sparse(t, mem);
            if (sh == e->shash && (uint32_t)(s_frame - e->full_frame) < 16u) {
                need = 0;
                e->checked_frame = s_frame;
                s_n_sparse++;
            }
        }
    }
    if (!e->id)
        need = 1;                      /* nothing uploaded yet */
    if (need) {
        uint64_t h;
        int same_frame = e->checked_frame == s_frame;
        if ((int32_t)(e->w_ban - s_frame) <= 0) {
            xbox_gw_mark(t->offset, t->bytes, &e->wm);
            if (t->palette)
                xbox_gw_mark(t->palette, 1024, &e->wmp);
        } else {
            e->wm.ok = 0;
        }
        h = tex_hash(t, mem);
        s_n_whash++;
        e->checked_frame = s_frame;
        e->full_frame = s_frame;
        if (t->bytes >= 16384u && tex_sparse_on())
            e->shash = tex_sparse(t, mem);
        if (h != e->hash && same_frame && e->hash)
            e->rewritten = 1;
        if (h != e->hash) {
            uint32_t faces = t->cube ? 6 : 1, f, block = 0;
            int dxt = tex_dxt_format(t->color, &block), n;
            uint32_t *px;
            if (s_dxt_ok < 0) {
                const char *ev = getenv("RECOMP_GL_DXT");
                s_dxt_ok = rb_caps()->dxt
                           && !(ev && ev[0] == '0');
                fprintf(stderr, "[GL] DXT textures uploaded %s\n",
                        s_dxt_ok ? "compressed (S3TC)" : "decoded on the CPU");
            }
            e->standin = 0;
            if (s_standin_any)
                standin_miss(t, h);
            /* v310: a bigger stand-in (render_tex_standin); v310i: an
             * uncompressed one gets mips from level 0, as any other */
            if (dxt == RB_TF_DXT3 && s_dxt_ok && !t->cube && !t->palette
                    && !(t->width & 3) && !(t->height & 3)
                    && (n = standin_upload(e, t, mem, h, dxt, block)) != 0) {
                e->comp = n > 0;
                e->standin = 1;
            } else if (dxt >= 0 && s_dxt_ok && !t->cube && !t->palette
                    && !(t->width & 3) && !(t->height & 3) && dxt_upload(e, t, mem, dxt, block)) {
                e->comp = 1;
            } else {                   /* decoded on the CPU */
                e->comp = 0;
                px = (uint32_t *)malloc((size_t)t->width * t->height * 4);
                for (f = 0; px && f < faces; f++) {
                    if (!host_texture_decode(t, f, px))
                        memset(px, 0xFF, (size_t)t->width * t->height * 4);
                    else if (!f && s_rstandin_any && rgba_standin_upload(e, t, px))
                        continue;           /* v310e: a bigger one went up */
                    if (!f)
                        tex_shape(e, RB_TF_BGRA8, t->cube, t->width, t->height,
                                  tex_mippable(t) ? tex_levels(t->width, t->height) : 1);
                    rb_tex_write(e->id, (int)f, 0, t->width * t->height * 4u, px);
                }
                free(px);
            }
            e->hash = h;
            e->mips = 0;
            e->from_gpu = 0;
            s_n_texup++;
            s_n_texcomp += e->comp;
        }
    }
    /* Mip-mapped minification when the title asks for it. The Xbox GPU would
     * read the title's own mip chain; generating one from level 0 is close
     * and is what stops distant textures shimmering into noise. */
    linear = (mag == 2 || min == 2 || min == 4 || min == 6);
    mips = (min >= 3 && min <= 6) && tex_mippable(t);
    if (e->standin && min == 2 && t->normalised) {
        /* v310i: a stand-in is bigger than the guest's texture, so the
         * game's plain linear filter would shimmer: trilinear over its mips */
        mips = 1;
        min = 6;
    }
    /* a compressed one has the guest's own chain, with one level no mip filter at all (what the
     * Xbox GPU does: LOD clamps to the levels in FORMAT); the others' are made from level 0 */
    mips = mips && e->id && e->d.levels > 1;
    if (mips && !e->comp && !e->mips) {
        rb_tex_mips(e->id);
        e->mips = 1;
    }
    {
        RbSamplerDesc sd;
        sd.mag = mag == 2 ? RB_FILTER_LINEAR : RB_FILTER_NEAREST;
        if (mips) {
            sd.min = min == 3 || min == 5 ? RB_FILTER_NEAREST : RB_FILTER_LINEAR;
            sd.mip = min == 3 || min == 4 ? RB_MIP_NEAREST : RB_MIP_LINEAR;
        } else {
            sd.min = linear ? RB_FILTER_LINEAR : RB_FILTER_NEAREST;
            sd.mip = RB_MIP_NONE;
        }
        if (tex_nearest()) {
            sd.mag = sd.min = RB_FILTER_NEAREST;
            if (mips) sd.mip = RB_MIP_LINEAR;
        }
        sd.addr_u = tex_addr(t->addr_u);
        sd.addr_v = tex_addr(t->addr_v);
        sd.addr_w = RB_ADDR_CLAMP;
        sd.aniso = (uint8_t)(mips ? tex_aniso() : 1);
        rb_tex_bind((t->cube ? RB_TS_CUBE : RB_TS_2D) + stage, e->id, rb_sampler(&sd));
    }
}

/* v118: a safety net under the write-watch. Each frame one texture the watch
 * calls unchanged is hashed anyway, in rotation; a mismatch means some write
 * reached it without the watch seeing it. It is logged ([GW] missed) and the
 * texture re-checked at its next bind, so a hole costs a few frames of a
 * stale image rather than a stale area. RECOMP_GL_TEX_VERIFY=0 turns it off. */
static void fx_frame(void);   /* v122, with the draws below */
static uint64_t s_n_wmissed;
void render_verify_watched(void)
{
    static int on = -1;
    static int cur;
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    int k;
    if (on < 0) {
        const char *e = getenv("RECOMP_GL_TEX_VERIFY");
        on = !(e && e[0] == '0');
    }
    if (!on || s_state != 1 || !xbox_gw_enabled())
        return;
    for (k = 0; k < RD_TEXTURES; k++) {
        GlTex *e = &s_tex[cur];
        cur = (cur + 1) % RD_TEXTURES;
        if (!e->id || !e->wm.ok || e->from_gpu || !e->hash || e->bytes > (4u << 20))
            continue;
        if (!xbox_gw_clean(e->va, e->bytes, &e->wm)
                || (e->palette && !xbox_gw_clean(e->palette, 1024, &e->wmp)))
            return;                     /* already known changed: its bind handles it */
        {
            uint64_t h = hash_bytes(mem + e->va, e->bytes);
            if (e->palette)
                h ^= hash_bytes(mem + e->palette, 1024) * 31u;
            if (h != e->hash) {
                if (s_n_wmissed++ < 20)
                    fprintf(stderr, "[GW] missed a write: texture %08X %ux%u fmt %02X"
                            " (%u bytes) changed with its pages still marked clean\n",
                            e->va, e->w, e->h, e->color, e->bytes);
                e->wm.ok = 0;
                e->checked_frame = 0;
            }
        }
        return;
    }
}

void render_end_frame(void)
{
    see_flush(0);                              /* v313v: the held glass, before the frame ends */
    see_frame();                               /* v312u */
    if (s_state == 1) {
        fx_frame();
    }
    rb_frame_end();            /* v172: at most RECOMP_GL_THREAD_LAG frames queued */
    if (++s_frame == 0)
        s_frame = 1;
    rb_pump();
}

/* ── state ────────────────────────────────────────────────────────────── */

static void unpack(uint32_t c, float o[4])
{
    o[0] = (float)((c >> 16) & 0xFF) / 255.0f;
    o[1] = (float)((c >>  8) & 0xFF) / 255.0f;
    o[2] = (float)( c        & 0xFF) / 255.0f;
    o[3] = (float)( c >> 24        ) / 255.0f;
}

#define RANGE_SAME(a, b, first, end) \
    (!memcmp(&(a)->first, &(b)->first, offsetof(RdState, end) - offsetof(RdState, first)))

/* Step 6.5: the draw's constants, std140 as the shaders' VsDraw (every stage) and PsDraw (the
 * fragment shader) blocks; vec2, int and uint array elements take 16 bytes each */
typedef struct {
    float    vp[2], zs, zbase;
    float    hud[4];                  /* v312k: the HUD scale's centre and factor */
    float    fogp[2];
    int32_t  scr;
    uint32_t present;                 /* the inputs fixed function has arrays for */
    int32_t  fog_en;
    uint32_t fog_mode;
    int32_t  pad_[2];
} CbVsDraw;
typedef struct {
    float    f0[8][4], f1[8][4];
    float    fc0[4], fc1[4], fogc[4], poff[4];
    float    bmat[4][4];
    float    bls[4][4], tscale[4][4];
    int32_t  iscube[4][4], tvalid[4][4];
    uint32_t cicw[8][4], aicw[8][4], cocw[8][4], aocw[8][4];
    int32_t  rc_on;
    uint32_t final0, final1, control, sp, clipmode, afunc, osi;
    int32_t  atest, aref, zdirect, bgfar;
    float    zs2, zfr;
    int32_t  pad_[2];
} CbPsDraw;
static void cb_push(int slot, const void *data, size_t bytes);
static CbVsDraw s_vsd, s_vsd_sent;
static CbPsDraw s_psd, s_psd_sent;
static int s_vsd_sent_ok, s_psd_sent_ok;

static void apply_state(const RdState *st, const GlSurf *s)
{
    int i;
    int isc[4], tv[4];
    float tsc[4][2];

    /* The pipeline: the draw's program (P, picked by render_draw_raw) with the
     * state a pipeline fixes, and the values set with it (stencil reference,
     * blend colour, depth bias) */
    {
        static int direct = -1;
        RbPipeDesc f;
        RbDynamic y;
        memset(&f, 0, sizeof f);
        memset(&y, 0, sizeof y);
        f.prog = P ? P->id : 0;
        f.layout = s_draw_layout;
        f.depth_test = st->depth_test != 0;
        f.depth_func = st->depth_test ? wdepth_func(st->depth_func ? st->depth_func : RB_CMP_LESS) : 0;
        f.depth_mask = st->depth_mask != 0;
        f.stencil_test = st->stencil_test != 0;
        if (st->stencil_test) {
            f.stencil_func = st->stencil_func ? st->stencil_func : RB_CMP_ALWAYS;
            y.stencil_ref = st->stencil_ref & 0xFF;
            f.stencil_mask = st->stencil_mask & 0xFF;
            /* 0 is GL_ZERO for the ops, a real op, so they pass as they are. */
            f.stencil_fail = st->stencil_fail;
            f.stencil_zfail = st->stencil_zfail;
            f.stencil_zpass = st->stencil_zpass;
        }
        f.stencil_wmask = st->stencil_wmask & 0xFF;
        f.blend = st->blend_enable != 0;
        if (st->blend_enable) {
            f.blend_src = st->blend_sfactor;
            f.blend_dst = st->blend_dfactor;
            f.blend_eq = st->blend_equation ? st->blend_equation : RB_BLEND_ADD;
            unpack(st->blend_color, y.blend_color);
        }
        f.cmask = (uint8_t)(((st->color_mask & 0x00010000u) ? 1 : 0) | ((st->color_mask & 0x00000100u) ? 2 : 0)
                  | ((st->color_mask & 0x00000001u) ? 4 : 0)
                  | (((st->color_mask & 0x01000000u) && s->alpha) ? 8 : 0));
        /* Depth bias. The the Xbox GPU's units are depth-buffer units, as GL's are
         * (the smallest resolvable step), so the values pass through. Depth
         * is written by the fragment shader straight from the title's
         * depth-buffer value (u_zdirect, run 63); the polygon offset then has
         * to be applied in the shader too, GL's own does not touch
         * gl_FragDepth. RECOMP_GL_FRAGDEPTH=0 goes back to GL's depth. Not
         * for a batch with a vertex behind the eye (zdirect_off): GL clips
         * those triangles, and JSRF's shadow volumes are extruded that far
         * (run 64). */
        if (direct < 0) {
            const char *e = getenv("RECOMP_GL_FRAGDEPTH");
            direct = !(e && !strcmp(e, "0"));
        }
        if (!(direct && !st->zdirect_off) && st->poly_offset) {
            f.poly_offset = 1;
            y.poly_factor = st->poly_factor;
            y.poly_units = st->poly_units;
        }
        f.cull = st->cull_enable != 0;
        if (st->cull_enable) {
            f.cull_face = st->cull_face ? st->cull_face : RB_CULL_BACK;
            f.front_face = st->front_face ? st->front_face : RB_FRONT_CCW;
        }
        /* step 6.5: the program and this state as one pipeline (made at its first use) */
        {
            const uint32_t h = rb_pipeline(&f);
            rb_bind_pipeline(h, &y);
            setup_note(&f, h);
        }
    }

    /* Step 6.5: the draw's constants for both stages (CbVsDraw's part, CbPsDraw), made
     * whenever any of it differs from what was last made (the textures' flags below) */
    {
        static int direct = -1;
        CbPsDraw *p = &s_psd;
        float zm = st->zmax > 0.0f ? st->zmax : 16777215.0f;
        float h[3] = { st->hud[0], st->hud[1], st->hud[2] };
        if (direct < 0) {
            const char *e = getenv("RECOMP_GL_FRAGDEPTH");
            direct = !(e && !strcmp(e, "0"));
        }
        if (h[2] == 0.0f && h[0] == 0.0f && h[1] == 0.0f) h[2] = 1.0f;   /* v312k: not set: none */
        s_vsd.vp[0] = (float)s->w; s_vsd.vp[1] = (float)s->h;
        s_vsd.zs = 1.0f / zm;
        s_vsd.zbase = floorf(zm * 0.999f);   /* v207d: the menus' exact depth: an integer base */
        s_vsd.hud[0] = h[0]; s_vsd.hud[1] = h[1]; s_vsd.hud[2] = h[2]; s_vsd.hud[3] = 0.0f;
        s_vsd.scr = (int32_t)st->screen_space;
        memset(p, 0, sizeof *p);
        for (i = 0; i < 8; i++) {
            unpack(st->rc.factor0[i], p->f0[i]);
            unpack(st->rc.factor1[i], p->f1[i]);
            p->cicw[i][0] = st->rc.color_icw[i];
            p->aicw[i][0] = st->rc.alpha_icw[i];
            p->cocw[i][0] = st->rc.color_ocw[i];
            p->aocw[i][0] = st->rc.alpha_ocw[i];
        }
        unpack(st->rc.final_c0, p->fc0);
        unpack(st->rc.final_c1, p->fc1);
        memcpy(p->fogc, st->fog_color, sizeof p->fogc);
        p->poff[0] = st->poly_offset ? 1.0f : 0.0f; p->poff[1] = st->poly_factor; p->poff[2] = st->poly_units;
        memcpy(p->bmat, st->rc.bump_mat, sizeof p->bmat);
        for (i = 0; i < 4; i++) {
            p->bls[i][0] = st->rc.bump_ls[i][0];
            p->bls[i][1] = st->rc.bump_ls[i][1];
        }
        p->rc_on = (int32_t)st->rc_seen;
        p->final0 = st->rc.final0; p->final1 = st->rc.final1; p->control = st->rc.control;
        p->sp = st->rc.stage_program; p->clipmode = st->clip_plane_mode;
        p->afunc = st->alpha_func; p->osi = st->rc.other_input;
        p->atest = st->alpha_test ? 1 : 0;
        p->aref = (int32_t)(st->alpha_ref & 0xFF);
        p->zdirect = direct && !st->zdirect_off;
        p->bgfar = (int32_t)st->bg_far;            /* v200d */
        p->zs2 = 1.0f / zm;
        p->zfr = zm - s_vsd.zbase;
    }

    for (i = 0; i < 4; i++) {
        const RdTexture *t = &st->tex[i];
        /* Without combiners only stage 0 is read; with them, only stages the
         * stage program uses. */
        int used = st->rc_seen ? (((st->rc.stage_program >> (i * 5)) & 0x1F) != 0)
                               : (i == 0);
        tv[i] = t->valid && used;
        /* v312b: DXT1 with blending by alpha or the alpha test: the shader
         * divides by alpha (dxt_fringe_on) */
        if (tv[i] && t->color == 0x0C && dxt_fringe_on()
                && ((st->blend_enable && st->blend_sfactor == 0x0302) || st->alpha_test))
            tv[i] = 2;
        isc[i] = t->cube;
        tsc[i][0] = t->normalised ? 1.0f : (t->width ? 1.0f / (float)t->width : 1.0f);
        tsc[i][1] = t->normalised ? 1.0f : (t->height ? 1.0f / (float)t->height : 1.0f);
        if (tv[i]) {
            /* Always: bind_texture is also where a changed image is noticed. */
            bind_texture(i, t);
            /* The other binding point of the stage gets the stand-in. */
            if (t->cube)
                rb_tex_bind(RB_TS_2D + i, s_white2d, s_white_samp);
            else
                rb_tex_bind(RB_TS_CUBE + i, s_whitecube, s_white_samp);
        } else {
            rb_tex_bind(RB_TS_2D + i, s_white2d, s_white_samp);
            rb_tex_bind(RB_TS_CUBE + i, s_whitecube, s_white_samp);
        }
    }
    for (i = 0; i < 4; i++) {
        s_psd.iscube[i][0] = isc[i];
        s_psd.tvalid[i][0] = tv[i];
        s_psd.tscale[i][0] = tsc[i][0];
        s_psd.tscale[i][1] = tsc[i][1];
    }
    if (!s_psd_sent_ok || cb_stale(RB_CB_PSDRAW) || memcmp(&s_psd, &s_psd_sent, sizeof s_psd)) {
        cb_push(RB_CB_PSDRAW, &s_psd, sizeof s_psd);
        memcpy(&s_psd_sent, &s_psd, sizeof s_psd);
        s_psd_sent_ok = 1;
    }
}

/* v121: on a traced frame, how many samples each draw actually wrote
 * (GL_SAMPLES_PASSED), so a draw that is issued but never seen -- depth,
 * clipping, alpha -- tells itself apart from one that is never issued. */
#define RD_TQ 4096
static int s_tq_on, s_tq_cur, s_tq_n;
static uint32_t s_tq_ids[RD_TQ];
static int s_tq_draw[RD_TQ];

/* v122: RECOMP_GL_EFFECTLOG=1: every frame, each additive draw (blend
 * dst factor ONE: sparks, glows) with its texture, triangles and the samples
 * it wrote, read back a frame later. One [FX] line per frame that has any. */
#define RD_FXQ 64
static int s_fx_on = -1, s_fx_n[2], s_fx_cur;
static uint32_t s_fx_q[2][RD_FXQ];
static uint32_t s_fx_tex[2][RD_FXQ], s_fx_tris[2][RD_FXQ];
static uint64_t s_fx_ms[2];

static int fx_begin(const RdState *st, uint32_t tris)
{
    int b, i;
    if (s_fx_on < 0) {
        s_fx_on = getenv("RECOMP_GL_EFFECTLOG") != NULL;
        if (s_fx_on) {
            rb_query_new(RD_FXQ, s_fx_q[0]);
            rb_query_new(RD_FXQ, s_fx_q[1]);
        }
    }
    if (!s_fx_on || !st->blend_enable || st->blend_dfactor != RB_BLEND_ONE || s_tq_on)
        return 0;
    b = s_fx_cur;
    i = s_fx_n[b];
    if (i >= RD_FXQ)
        return 0;
    s_fx_tex[b][i] = st->tex[0].valid ? st->tex[0].offset : 0;
    s_fx_tris[b][i] = tris;
    rb_query_begin(s_fx_q[b][i]);
    return 1;
}

static void fx_end(int began)
{
    if (!began)
        return;
    rb_query_end();
    s_fx_n[s_fx_cur]++;
}

/* at a frame's end: report the frame before (its queries are done by now),
 * then start this one's set */
static void fx_frame(void)
{
    int prev = s_fx_cur ^ 1, i;
    if (s_fx_on != 1)
        return;
    if (s_fx_n[prev]) {
        fprintf(stderr, "[FX] t=%llu ms:", (unsigned long long)s_fx_ms[prev]);
        for (i = 0; i < s_fx_n[prev]; i++) {
            uint32_t v = 0;
            rb_query_result(s_fx_q[prev][i], &v);
            fprintf(stderr, " %08X %u tris %u px%s", s_fx_tex[prev][i], s_fx_tris[prev][i],
                    v / (uint32_t)(s_scale * s_scale), i + 1 < s_fx_n[prev] ? " |" : "");
        }
        fputc('\n', stderr);
    }
    s_fx_n[prev] = 0;
#ifdef _WIN32
    s_fx_ms[prev] = GetTickCount64();
#else
    s_fx_ms[prev] = SDL_GetTicks();
#endif
    s_fx_cur = prev;
}

static int tq_begin(void)
{
    if (!s_tq_on || !s_tq_cur || s_tq_n >= RD_TQ)
        return 0;
    rb_query_begin(s_tq_ids[s_tq_n]);
    return 1;
}

static void tq_end(int began)
{
    if (!began)
        return;
    rb_query_end();
    s_tq_draw[s_tq_n++] = s_tq_cur;
    s_tq_cur = 0;
}

/* ── draws ────────────────────────────────────────────────────────────── */

static void see_before(const RdState *st);
/* ── v77: vertices processed on the GPU ──────────────────────────────── */

static uint32_t s_raw_k;
static int      s_raw_mapped;
/* v147: the batch, in the ring as the title stored it */
static int    s_nat_base;           /* base vertex (one stream), else 0 */
static uint32_t s_nat_ns;
static RdNatAttr s_nat_a[16];
static float    s_nat_cval[16][4];    /* v149: values of the constant inputs */
/* v169: per stream, for the attribute-binding path of several streams */
static size_t   s_nat_at[16];
static uint32_t s_nat_sstr[16];

static const RenderKept *s_raw_kept;    /* the draw's vertices and indices, where they are kept (render_map_kept) */

static void nat_inputs(uint32_t k, const RdNatAttr *a, const float (*cval)[4])
{
    uint32_t i;
    for (i = 0; i < k; i++) {
        s_nat_a[i] = a[i];
        if (a[i].type == RD_NAT_CONST)
            memcpy(s_nat_cval[i], cval[i], sizeof s_nat_cval[i]);
    }
    s_raw_k = k;
}

int render_map_native(uint32_t k, const RdNatAttr *a, const float (*cval)[4],
                       uint32_t ns, const uint8_t *const *src, const uint32_t *len,
                       const uint32_t *stride)
{
    size_t total = 0, off, at[16];
    uint32_t i;
    if (s_state != 1 || !k || k > 16 || !ns || ns > 16)
        return 0;
    for (i = 0; i < ns; i++)
        total += ((size_t)len[i] + 15) & ~(size_t)15;
    if (total > RD_VB_BYTES / 16)
        return 0;
    /* One allocation for all the streams (the ring fences per allocation).
     * A single stream sits at a multiple of its stride, so the base vertex
     * reaches it and the attribute pointers stay as they were. */
    if (ns == 1) {
        off = ring_alloc(&s_rv, len[0], stride[0]);
        at[0] = off;
        s_nat_base = (int)(off / stride[0]);
    } else {
        off = ring_alloc(&s_rv, total, 16);
        for (i = 0; i < ns; i++) {
            at[i] = off;
            off += ((size_t)len[i] + 15) & ~(size_t)15;
        }
        s_nat_base = 0;
    }
    for (i = 0; i < ns; i++) {
        memcpy(s_rv.map + at[i], src[i], len[i]);
        rb_buf_written(s_rv.buf, (intptr_t)at[i], (intptr_t)len[i]);
    }
    for (i = 0; i < ns; i++) {
        s_nat_at[i] = at[i];
        s_nat_sstr[i] = stride[i];
    }
    nat_inputs(k, a, cval);
    s_nat_ns = ns;
    s_raw_kept = NULL;
    s_raw_mapped = 1;
    return 1;
}

int render_map_kept(uint32_t k, const RdNatAttr *a, const float (*cval)[4], uint32_t stride, const RenderKept *kept)
{
    if (s_state != 1 || !k || k > 16)
        return 0;
    nat_inputs(k, a, cval);
    s_nat_base = kept->base;
    s_nat_sstr[0] = stride;
    s_nat_ns = 1;
    s_raw_kept = kept;
    s_raw_mapped = 1;
    return 1;
}

static uint64_t s_n_cvec;      /* constant vectors uploaded */
/* The vertex shader's uniforms, sent only when they changed (per program). */
static int s_see_replay;   /* v313x: drawing the held see-through halves */
/* the GL calls and the GL thread's share since the last call (host/d3d_native.c's report) */
int render_gl_stats(char *b, size_t n, uint64_t draws)
{
    if (s_state != 1)
        return 0;
    return rb_call_stats(b, n, draws);
}

/* Step 6.5: a constant buffer's data for the draws that follow: into the next slot of the
 * constants' ring (s_rc), bound to its slot */
static void cb_push(int slot, const void *data, size_t bytes)
{
    size_t off = ring_alloc(&s_rc, bytes, (size_t)rb_caps()->cbuf_align);
    s_cb_lin[slot] = s_rc.lin;
    memcpy(s_rc.map + off, data, bytes);
    rb_buf_written(s_rc.buf, (intptr_t)off, (intptr_t)bytes);
    rb_cbuf_bind(slot, s_rc.buf, (intptr_t)off, (intptr_t)bytes);
}

/* Fixed function's two constant buffers, std140 as VS_FF's blocks: the transforms (each object's)
 * and the lights (made only when lit draws change them). Matrices row-major, as RdFF has them. */
typedef struct {
    float   comp[16], mv[4][16], imv0[16], texm[4][16];
    float   texpl[16][4];
    int32_t ffi[4], tmon[4], tgen[4][4];      /* ffi: skin mode */
} CbFfXform;
typedef struct {
    float    samb[4], emis[4];                /* emis[3]: the material's alpha */
    uint32_t ffl[4];                          /* colour material, light modes, specular */
    float    lamb[8][4], ldif[8][4], lspc[8][4], lhalf[8][4];
    float    ldir[8][4], lpos[8][4], latt[8][4], lrng[8];
} CbFfLight;
static struct RdFF s_ff_last;
static int s_ff_have;          /* 1 the transforms sent, 2 the lights too */

static void ff_buffers(const struct RdFF *f)
{
    const size_t split = offsetof(struct RdFF, scene_ambient);
    int i;
    if (s_ff_have && cb_stale(RB_CB_FFXFORM))
        s_ff_have = 0;                        /* both made again */
    else if (s_ff_have == 2 && cb_stale(RB_CB_FFLIGHT))
        s_ff_have = 1;                        /* the lights made again at the next lit draw */
    if (!s_ff_have || memcmp(f, &s_ff_last, split)) {
        CbFfXform x;
        memcpy(x.comp, f->composite, sizeof x.comp);
        memcpy(x.mv, f->mv, sizeof x.mv);
        memcpy(x.imv0, f->inv_mv0, sizeof x.imv0);
        memcpy(x.texm, f->texmat, sizeof x.texm);
        memcpy(x.texpl, f->texplane, sizeof x.texpl);
        memset(x.ffi, 0, sizeof x.ffi);
        x.ffi[0] = f->skin_mode;
        x.ffi[1] = f->lighting;
        memcpy(x.tmon, f->texmat_on, sizeof x.tmon);
        memcpy(x.tgen, f->texgen, sizeof x.tgen);
        cb_push(RB_CB_FFXFORM, &x, sizeof x);
        memcpy(&s_ff_last, f, split);
        if (!s_ff_have)
            s_ff_have = 1;
    }
    if (f->lighting && (s_ff_have < 2 || memcmp((const char *)f + split, (const char *)&s_ff_last + split,
                                                sizeof *f - split))) {
        CbFfLight l;
        memset(&l, 0, sizeof l);
        memcpy(l.samb, f->scene_ambient, 3 * sizeof(float));
        memcpy(l.emis, f->emission, 3 * sizeof(float));
        l.emis[3] = f->mat_alpha;
        l.ffl[0] = f->color_material;
        l.ffl[1] = f->light_enable;
        l.ffl[2] = f->specular_on;
        for (i = 0; i < 8; i++) {
            memcpy(l.lamb[i], f->l_amb[i], 3 * sizeof(float));
            memcpy(l.ldif[i], f->l_dif[i], 3 * sizeof(float));
            memcpy(l.lspc[i], f->l_spc[i], 3 * sizeof(float));
            memcpy(l.lhalf[i], f->l_half[i], 3 * sizeof(float));
            memcpy(l.ldir[i], f->l_dir[i], 3 * sizeof(float));
            memcpy(l.lpos[i], f->l_pos[i], 3 * sizeof(float));
            memcpy(l.latt[i], f->l_att[i], 3 * sizeof(float));
            l.lrng[i] = f->l_range[i];
        }
        cb_push(RB_CB_FFLIGHT, &l, sizeof l);
        memcpy((char *)&s_ff_last + split, (const char *)f + split, sizeof *f - split);
        s_ff_have = 2;
    }
}

/* the vertex constants: ranges made and rows copied into them (host/d3d_native.c's report) */
void render_constant_counts(uint64_t *ranges, uint64_t *rows)
{
    *ranges = s_n_ccopy;
    *rows = s_n_cvec;
}

static void upload_vs(const RdVsState *vs)
{
    if (vs->mode == RD_VS_FF)
        s_vsd.present = vs->present;
    /* The constants: a new range when the generation changed, with the rows
     * this draw's program reads (only those: the range is the whole block, the
     * rows no program reads are left stale); with the same generation, a new
     * range only when the program reads rows the bound one lacks, those added.
     * A held see-through half drawn later (s_see_replay) brings its own copy,
     * and leaves the next draw to make its own range. */
    if (vs->consts) {
        static const uint32_t ff_rows[6] = { 0, 1u << (59 - 32), 0, 0, 0, 0 };   /* VS_FF: c[59] */
        static const uint32_t all_rows[6] = { ~0u, ~0u, ~0u, ~0u, ~0u, ~0u };
        const uint32_t *need = vs->mode == RD_VS_FF ? ff_rows
                             : vs->vsh > 0 && vs->vsh < RD_VSH_OBJS && s_vobj[vs->vsh].w
                             ? s_vobj[vs->vsh].cmask : all_rows;
        uint32_t rows[6];
        int i, fresh = vs->const_gen != s_rc_gen || s_see_replay || cb_stale(RB_CB_VSCONST), any = 0;
        for (i = 0; i < 6; i++) {
            rows[i] = fresh ? need[i] : need[i] | s_rc_rows[i];
            any |= (need[i] & ~(fresh ? 0u : s_rc_rows[i])) != 0;
        }
        if (any) {
            const size_t bytes = VSH_CONSTANTS * 16;
            size_t off = ring_alloc(&s_rc, bytes, (size_t)rb_caps()->cbuf_align);
            int r = 0;
            s_cb_lin[RB_CB_VSCONST] = s_rc.lin;
            while (r < VSH_CONSTANTS) {           /* each run of rows, one copy */
                int e;
                if (!(rows[r >> 5] >> (r & 31) & 1u)) { r++; continue; }
                for (e = r + 1; e < VSH_CONSTANTS && (rows[e >> 5] >> (e & 31) & 1u); e++) ;
                memcpy(s_rc.map + off + (size_t)r * 16, vs->consts + (size_t)r * 4, (size_t)(e - r) * 16);
                s_n_cvec += (uint64_t)(e - r);
                r = e;
            }
            rb_buf_written(s_rc.buf, (intptr_t)off, (intptr_t)bytes);
            rb_cbuf_bind(RB_CB_VSCONST, s_rc.buf, (intptr_t)off, (intptr_t)bytes);
            memcpy(s_rc_rows, rows, sizeof rows);
            s_rc_gen = s_see_replay ? 0 : vs->const_gen;
            s_n_ccopy++;
        }
    }
    if (vs->mode == RD_VS_FF)
        ff_buffers(&vs->ff);
    /* v130: fog 2 = fixed function, whose fog distance (|eye z|) the fragment
     * shader takes the absolute value of per pixel */
    s_vsd.fog_en = vs->fog_enable ? (vs->mode == RD_VS_FF ? 2 : 1) : 0;
    s_vsd.fog_mode = vs->fog_mode;
    s_vsd.fogp[0] = vs->fog_param[0];
    s_vsd.fogp[1] = vs->fog_param[1];
    if (!s_vsd_sent_ok || cb_stale(RB_CB_VSDRAW) || memcmp(&s_vsd, &s_vsd_sent, sizeof s_vsd)) {
        cb_push(RB_CB_VSDRAW, &s_vsd, sizeof s_vsd);
        memcpy(&s_vsd_sent, &s_vsd, sizeof s_vsd);
        s_vsd_sent_ok = 1;
    }
}

/* ── v312u: the see-through fix (the way of it follows
 * JSRF-PC's see-through fix, spriteice/JSRF-PC, written for this renderer) ──
 * The game draws glass blended, with depth writes and the alpha test, as it
 * draws nearly everything else, so what it draws after the glass and behind
 * it -- the crowd behind Shibuya Terminal's panes, the graffiti souls --
 * fails the depth test against it. The draw's state can't tell glass from a
 * wall; the alpha its pixels end up with can. A draw that is blended (a
 * destination factor other than ZERO), writes colour and depth and has the
 * alpha test is drawn twice, back to back: its solid pixels (alpha 0.95 and
 * up) as the game draws them, then its see-through pixels with no depth
 * writes. Glass then hides nothing drawn after it; what is drawn after it
 * behind it shows, over it, not tinted by it (JSRF-PC's first step; holding
 * the see-through pixels back to the end of the pass, for the tint, is for
 * later).
 * Left as the game draws them: draws with the stencil test (characters and
 * their outlines, whose inside the body's depth must hide, and the shadows),
 * screen-space draws, and draws over the finished picture (after a depth
 * clear of a surface the frame has already drawn to with the depth test: the
 * HUD's 3D icons, menus), and draws the game asks to keep the exact depth
 * of (bg_far 2: menu screens, the race's FINAL LAP banner, whose parts -- a
 * face inside a black outline shell, all at alpha 0.85 -- hide each other
 * only by depth; p148). RECOMP_SEETHRU=0 turns it off; RECOMP_SEETHRU_LOG=1
 * lists one frame in 600's split draws. */
static int s_see_fix = -1, s_see_log = -1;
static uint32_t s_see_fr, s_see_n_split, s_see_n_draws;
static uint32_t s_seel_c_whole, s_seel_c_see, s_seel_c_asked;   /* v313w */
static int s_seel_on = -1;
static void see_learn_frame(void);
static struct { uint32_t surf; uint8_t drawn, over; } s_see_sf[8];
static int s_see_nsf;
#define SEE_PIECES 1024
static uint32_t s_see_piece[SEE_PIECES];       /* signatures, 0 = empty */
static uint32_t s_see_hist[16], s_see_hist_n[16], s_see_hn;

static int see_sf(uint32_t surf)
{
    int i;
    for (i = 0; i < s_see_nsf; i++)
        if (s_see_sf[i].surf == surf) return i;
    if (s_see_nsf == 8) return -1;
    s_see_sf[s_see_nsf].surf = surf;
    s_see_sf[s_see_nsf].drawn = s_see_sf[s_see_nsf].over = 0;
    return s_see_nsf++;
}

/* Every draw with the depth test: the surface has been drawn to. */
static void see_drawn(const RdState *st)
{
    int i;
    if (st->depth_test && (i = see_sf(st->surf_va)) >= 0)
        s_see_sf[i].drawn = 1;
}

/* A clear of depth on a surface drawn to this frame: the picture is done,
 * what comes after is drawn over it. */
static void see_clear(uint32_t surf, uint32_t param)
{
    int i;
    if ((param & 1) && (i = see_sf(surf)) >= 0 && s_see_sf[i].drawn)
        s_see_sf[i].over = 1;
}

static void see_frame(void)
{
    if (s_vis_log > 0 && (s_see_on || s_see_fr % 60u == 0))
        fprintf(stderr, "  [VIS] frame %u: %u visibility tests, %u answered 0 pixels, %u under 16\n",
                s_see_fr, s_vis_n, s_vis_zero, s_vis_small);
    s_vis_n = s_vis_zero = s_vis_small = 0;
    if (s_see_on && s_see_log > 0)
        fprintf(stderr, "  [SEETHRU] frame %u: %u GPU-vertex draws, %u split "
                "(solid pixels, then see-through ones without depth writes)\n",
                s_see_fr, s_see_n_draws, s_see_n_split);
    if (s_see_on && s_see_log > 0) {          /* v313v */
        extern uint32_t s_seeh_c_held_x, s_seeh_c_flush_x[4];
        fprintf(stderr, "  [SEETHRU] frame %u: %u see-through halves held back, drawn over the picture at:"
                " frame end %u, clear %u, surface read %u, before an overlay/effect or surface change %u\n",
                s_see_fr, s_seeh_c_held_x, s_seeh_c_flush_x[0], s_seeh_c_flush_x[1],
                s_seeh_c_flush_x[2], s_seeh_c_flush_x[3]);
    }
    {
        extern uint32_t s_seeh_c_held_x, s_seeh_c_flush_x[4];
        s_seeh_c_held_x = 0;
        memset(s_seeh_c_flush_x, 0, sizeof s_seeh_c_flush_x);
    }
    if (s_see_on && s_see_log > 0)            /* v313w */
        fprintf(stderr, "  [SEETHRU] frame %u: learnt kinds: %u draws whole (no see-through pixels), %u split (have some), %u asked\n",
                s_see_fr, s_seel_c_whole, s_seel_c_see, s_seel_c_asked);
    s_seel_c_whole = s_seel_c_see = s_seel_c_asked = 0;
    s_see_fr++;
    if (s_seel_on > 0)
        see_learn_frame();
    s_see_on = (s_see_log > 0 || s_vis_log > 0) && s_see_fr % 600u == 300u;
    s_see_n_split = s_see_n_draws = 0;
    s_see_nsf = 0;
    s_see_hn = 0;                              /* v312y: the outline history is the frame's */
}

/* v312y: the stencil draws too. Shibuya Terminal's and Chuo Street's
 * breakable panes are objects, drawn among the characters with the stencil
 * test on (the stencil counting the shadows: they write 0 where they pass),
 * so v312u left them whole and they still hid the crowd (the x-ray
 * test, v312x: the crowd is drawn behind them). Those are split now as well,
 * keeping their stencil state in both halves. Except a character's pieces: a
 * character, or the level's arrow, gets its dark outline from a slightly
 * larger untextured copy of its pieces drawn right after them, as many
 * vertices as they have together, whose inside the pieces' depth hides; a
 * piece with see-through pixels (faded) split would let the outline fill
 * them. The pieces are learnt from the outlines seen (the draws whose vertex
 * counts add up to the outline's) and kept whole from then on. */

static uint32_t see_sig(const RdState *st, uint32_t n_idx)
{
    uint32_t h = (st->tex[0].valid ? st->tex[0].offset : 0x5EE00000u) ^ (n_idx * 2654435761u);
    return h ? h : 1u;
}

static int see_piece_find(uint32_t sig, int add)
{
    uint32_t i, at = (sig * 2246822519u) >> 22;
    for (i = 0; i < SEE_PIECES; i++) {
        uint32_t k = (at + i) & (SEE_PIECES - 1);
        if (s_see_piece[k] == sig) return 1;
        if (!s_see_piece[k]) {
            if (add) s_see_piece[k] = sig;
            return 0;
        }
    }
    return 0;
}

/* Every GPU-vertex draw with the stencil test, in order: an untextured one
 * whose vertex count is the sum of the last few draws' is an outline, and
 * those draws are pieces. */
static void see_learn(const RdState *st, uint32_t n_idx)
{
    uint32_t k, sum = 0;
    if (!st->stencil_test)
        return;
    if (!st->tex[0].valid && n_idx >= 3)
        for (k = 0; k < 8 && k < s_see_hn; k++) {
            uint32_t j = (s_see_hn - 1 - k) & 15;
            sum += s_see_hist_n[j];
            if (sum == n_idx) {
                uint32_t q;
                for (q = 0; q <= k; q++)
                    see_piece_find(s_see_hist[(s_see_hn - 1 - q) & 15], 1);
                break;
            }
            if (sum > n_idx) break;
        }
    s_see_hist[s_see_hn & 15] = see_sig(st, n_idx);
    s_see_hist_n[s_see_hn & 15] = n_idx;
    s_see_hn++;
}

/* ── v313w: only the draws that have see-through pixels are split ──
 * JSRF draws nearly everything blended with the alpha test and depth
 * writes, so v313u/v so split most of the frame: about three times the
 * draws (the v313v run: 966k draws in 1200 frames against 306k), and
 * frame drops. Most have no pixel between the alpha test's cut and full
 * alpha (cut-outs, solid walls): their see-through half draws nothing. Each
 * kind of draw (its first texture, vertex count, alpha cut) is now learnt:
 * its see-through half drawn with a sample count the first times, read 4
 * frames later (done by then, no wait); one that drew pixels is split from
 * then on (asked again after 30 s), one that drew none 3 times running is
 * drawn whole for 1.5 s, then asked again (a pane can come into sight).
 * v314a: glass when at least a quarter of it is see-through, or (p204) when
 * its see-through part is a pane's size whatever the rest; (p207) a kind
 * found to be glass is never asked again.
 * RECOMP_SEETHRU_LEARN=0 splits them all, as v313v. */
#define SEEL_N    4096
#define SEEQ_N    256
#define SEEQ_FR   64                      /* new questions a frame, at most */
typedef struct { uint32_t sig, until; uint8_t state, zeros; } SeeLearn;  /* state: 0 ?, 1 see, 2 solid, 3 asked, 4 glass for good (p207) */
static SeeLearn s_seel[SEEL_N];
static uint32_t s_seeq_id[SEEQ_N], s_seeq_id2[SEEQ_N], s_seeq_slot[SEEQ_N], s_seeq_fr[SEEQ_N];
static uint32_t s_seeq_head, s_seeq_tail, s_seeq_asked;
static uint32_t s_see_q;                  /* the query for the see-through half being made, or 0 */
static uint32_t s_see_q2;                 /* v314a: and for its solid half */

static uint32_t seel_sig(const RdState *st, uint32_t n_idx)
{
    uint32_t h = see_sig(st, n_idx) ^ ((st->alpha_ref & 0xFFu) << 24) ^ (st->tex[0].color * 0x9E3779B1u);
    return h ? h : 1u;
}

static SeeLearn *seel_find(uint32_t sig)
{
    uint32_t i, at = (sig * 2654435761u) >> 20;
    for (i = 0; i < 32; i++) {
        SeeLearn *e = &s_seel[(at + i) & (SEEL_N - 1)];
        if (e->sig == sig) return e;
        if (!e->sig) { e->sig = sig; e->state = 0; e->zeros = 0; e->until = 0; return e; }
    }
    return NULL;
}

/* A draw see_split picked: 0 draw it whole, 1 split it. Sets s_see_q when
 * its see-through half is to be counted. */
static int see_learn_use(const RdState *st, uint32_t n_idx)
{
    SeeLearn *e;
    s_see_q = s_see_q2 = 0;
    if (s_seel_on < 0) {
        const char *v = getenv("RECOMP_SEETHRU_LEARN");
        s_seel_on = !(v && v[0] == '0');
        if (s_seel_on) {
            rb_query_new(SEEQ_N, s_seeq_id);
            rb_query_new(SEEQ_N, s_seeq_id2);
            fprintf(stderr, "[GL] see-through fix: only draws seen to have see-through pixels are split (RECOMP_SEETHRU_LEARN=0: all)\n");
        }
    }
    if (!s_seel_on || !(e = seel_find(seel_sig(st, n_idx))))
        return 1;
    if ((e->state == 1 || e->state == 2) && (int32_t)(s_see_fr - e->until) >= 0)
        e->state = 0;                      /* time to ask again */
    if (e->state == 2) { s_seel_c_whole++; return 0; }
    if (e->state == 1 || e->state == 4) { s_seel_c_see++; return 1; }
    if (e->state == 0 && s_seeq_asked < SEEQ_FR && s_seeq_head - s_seeq_tail < SEEQ_N) {
        uint32_t k = s_seeq_head++ % SEEQ_N;
        s_seeq_slot[k] = (uint32_t)(e - s_seel);
        s_seeq_fr[k] = s_see_fr;
        s_see_q = s_seeq_id[k];
        s_see_q2 = s_seeq_id2[k];
        e->state = 3;
        s_seeq_asked++;
        s_seel_c_asked++;
    }
    return 1;                              /* unknown or being asked: split */
}

/* At a frame's start: the answers 4 frames old. */
static void see_learn_frame(void)
{
    s_seeq_asked = 0;
    while (s_seeq_tail != s_seeq_head) {
        uint32_t k = s_seeq_tail % SEEQ_N, v = 1, v2 = 0;
        SeeLearn *e;
        if (s_see_fr - s_seeq_fr[k] < 4u)
            break;
        rb_query_result(s_seeq_id[k], &v);
        rb_query_result(s_seeq_id2[k], &v2);
        e = &s_seel[s_seeq_slot[k]];
        /* v314a: glass when at least a quarter of what it drew is see-through.
         * v313w split any draw with a see-through pixel, and nearly every
         * alpha-tested texture has some: bilinear filtering softens a
         * cut-out's edges. the v314 run drew more than ever (975k draws
         * in 10 s against v313t's 86-201k). */
        /* p204: ...unless the see-through part is large in itself, a pane's
         * worth (1/64 of the 640x480 screen, at the render scale): a window
         * drawn in one draw with its solid frame and walls is under a quarter
         * see-through, so it was taken for solid, drawn whole for 1.5 s, asked
         * again (split while asked) and taken for solid again: the glass
         * blinked between hiding and showing what is behind it. A cut-out's
         * soft edges are thin lines, far below this. */
        if (v && v2 && v * 4u < v + v2) {
            uint32_t pane = 640u * 480u / 64u * (uint32_t)(s_scale * s_scale);
            static int said;
            if (v < pane)
                v = 0;
            else if (said < 16) {
                said++;
                fprintf(stderr, "[GL] see-through fix: a draw %u%% see-through (%u of %u pixels) kept as glass for its area\n",
                        (unsigned)((uint64_t)v * 100u / (v + v2)), v, v + v2);
            }
        }
        if (e->state == 3) {
            /* p207: glass once, glass for good. Asked again, a window seen at
             * another angle (most of the draw its solid frame and walls, little
             * of the pane in view) came out solid and was drawn whole for 90
             * frames, then split while asked: it blinked between hiding and
             * showing what is behind it, on and off as the view changed. */
            if (v) { e->state = 4; e->zeros = 0; }
            else if (++e->zeros >= 3) { e->state = 2; e->zeros = 0; e->until = s_see_fr + 90u; }
            else e->state = 0;
        }
        s_seeq_tail++;
    }
}

static int see_split(const RdState *st, uint32_t n_idx)
{
    int i;
    if (s_see_fix < 0) {
        const char *e = getenv("RECOMP_SEETHRU");
        s_see_fix = e && e[0] == '1';          /* p212: off until glass is handled at source */
        e = getenv("RECOMP_SEETHRU_LOG");
        s_see_log = e && e[0] == '1';
        fprintf(stderr, "[GL] see-through fix: %s\n",
                s_see_fix ? "on (RECOMP_SEETHRU=1)" : "off (RECOMP_SEETHRU=1 for on)");
    }
    s_see_n_draws++;
    if (!s_see_fix || !st->blend_enable || st->blend_dfactor == 0
            || !(st->color_mask & 0x00010101u) || !st->depth_test || !st->depth_mask
            || !st->alpha_test || (st->alpha_func & 0xFFFu) == 0x0200u
            || st->screen_space || st->bg_far == 2)
        return 0;                              /* p148: exact depth (menus, the race banner) as drawn */
    if (st->stencil_test && (!st->tex[0].valid || see_piece_find(see_sig(st, n_idx), 0)))
        return 0;                              /* an outline, or a piece one follows */
    if ((i = see_sf(st->surf_va)) >= 0 && s_see_sf[i].over)
        return 0;
    if (!see_learn_use(st, n_idx))            /* v313w */
        return 0;
    s_see_n_split++;
    if (s_see_on && s_see_log > 0)
        fprintf(stderr, "  [SEETHRU] split: blend %04X/%04X, alpha func %04X ref %u, tex0 %08X %ux%u fmt %02X, surf %08X\n",
                st->blend_sfactor, st->blend_dfactor, st->alpha_func, st->alpha_ref & 0xFF,
                st->tex[0].valid ? st->tex[0].offset : 0, st->tex[0].width, st->tex[0].height,
                st->tex[0].color, st->surf_va);
    return 1;
}

/* v312x (diagnostic): RECOMP_SEETHRU_XRAY=128x128,64x64 -- textured draws
 * with the stencil test on (the characters, the crowd) whose first texture
 * has one of these sizes are drawn with the depth test off, so they show
 * through everything: whether the people behind an unbroken pane are drawn
 * at all. */
static int see_xray(const RdState *st)
{
    static uint32_t w[8], h[8];
    static int n = -1;
    int i;
    if (n < 0) {
        const char *e = getenv("RECOMP_SEETHRU_XRAY");
        n = 0;
        while (e && *e && n < 8) {
            unsigned a, b;
            if (sscanf(e, "%ux%u", &a, &b) != 2) break;
            w[n] = a; h[n] = b; n++;
            e = strchr(e, ',');
            if (!e) break;
            e++;
        }
        if (n)
            fprintf(stderr, "[GL] RECOMP_SEETHRU_XRAY: %d texture size(s) drawn through everything\n", n);
        else if (getenv("RECOMP_SEETHRU_XRAY"))
            fprintf(stderr, "[GL] RECOMP_SEETHRU_XRAY: no size read (write them as 128x128,64x64)\n");
    }
    if (!n || !st->stencil_test || !st->depth_test || !st->tex[0].valid)
        return 0;
    for (i = 0; i < n; i++)
        if (st->tex[0].width == w[i] && st->tex[0].height == h[i])
            return 1;
    return 0;
}

/* ── v313v: the glass's tint (JSRF-PC's way: "holds see-through draws back
 * and draws them again over the finished picture, tinted by the glass") ──
 * v313u drew a glass draw's see-through half right after its solid half, so
 * what the game draws behind the glass after it (the crowd, the souls)
 * showed, but over the glass, untinted. The see-through half is now held
 * back -- its state, vertex program and constants, where its vertices are in
 * the vertex ring, its indices -- and drawn with no depth writes over the
 * picture once the scene is done: before the surface is cleared, left for
 * another, read (as a texture, back into the game's memory, for the
 * window), before a draw without the depth test or in screen space (the
 * HUD, 2D overlays: they stay over the glass), before the ring could come
 * round to the held vertices, and at the end of the frame. Held only when
 * there is room for them; otherwise drawn in place as in v313u. RECOMP_SEETHRU_TINT=0 for v313u's way. */
#define SEEH_MAX 512
typedef struct {
    RdState   st;
    RdVsState vs;
    uint32_t    k, n_idx, idx_at;
    RdNatAttr a[16];
    size_t      at[16];
    uint32_t    sstr[16], ns;
    float       cval[16][4];
    int       base;
    long        consts, prog;          /* in s_seeh_ar, or -1 */
    uint32_t    q;                     /* v313w: its sample count, or 0 */
} SeeHeld;
static SeeHeld *s_seeh;
static uint32_t s_seeh_n, *s_seeh_idx, s_seeh_idx_n, s_seeh_idx_cap;
static uint8_t *s_seeh_ar;
static size_t s_seeh_ar_n, s_seeh_ar_cap;
static uint32_t s_seeh_surf, s_seeh_zeta;
static uint64_t s_seeh_lin0;
static int s_see_tint = -1;
uint32_t s_seeh_c_held_x, s_seeh_c_flush_x[4];   /* the log's counts */
static const float *s_seeh_lcp; static uint32_t s_seeh_lcg; static long s_seeh_lc = -1;
static const void *s_seeh_lpp; static uint32_t s_seeh_lpg; static long s_seeh_lp = -1;

static int see_tint_on(void)
{
    if (s_see_tint < 0) {
        const char *e = getenv("RECOMP_SEETHRU_TINT");
        s_see_tint = !(e && e[0] == '0');
        fprintf(stderr, "[GL] see-through fix's tint: %s\n",
                s_see_tint ? "on, glass drawn over the finished picture (RECOMP_SEETHRU_TINT=0 for off)"
                           : "off, glass drawn in place (RECOMP_SEETHRU_TINT=0)");
    }
    return s_see_tint;
}

static int seeh_grow(void **p, size_t *cap, size_t want, size_t unit)
{
    size_t c = *cap ? *cap : 4096;
    void *q;
    if (want <= *cap) return 1;
    while (c < want) c *= 2;
    if (!(q = realloc(*p, c * unit))) return 0;
    *p = q; *cap = c;
    return 1;
}

static long seeh_put(const void *src, size_t n)
{
    size_t at = (s_seeh_ar_n + 15) & ~(size_t)15;
    if (!seeh_grow((void **)&s_seeh_ar, &s_seeh_ar_cap, at + n, 1))
        return -1;
    memcpy(s_seeh_ar + at, src, n);
    s_seeh_ar_n = at + n;
    return (long)at;
}

/* The see-through half of the draw being made, held back; 0 = not held
 * (draw it in place). base: its base vertex, as worked out for the draw. */
static int see_hold(const RdState *st, const RdVsState *vs, const uint32_t *idx,
                    uint32_t n_idx, int32_t base)
{
    SeeHeld *h;
    long c = -1, pg = -1;
    if (s_see_replay || !see_tint_on())
        return 0;
    if (s_seeh_n && (st->surf_va != s_seeh_surf || st->zeta_key != s_seeh_zeta))
        see_flush(3);
    if (s_seeh_n >= SEEH_MAX)
        see_flush(3);
    if (!s_seeh && !(s_seeh = (SeeHeld *)malloc(SEEH_MAX * sizeof *s_seeh)))
        return 0;
    {
        size_t cap = s_seeh_idx_cap;
        if (!seeh_grow((void **)&s_seeh_idx, &cap, (size_t)s_seeh_idx_n + n_idx, 4))
            return 0;
        s_seeh_idx_cap = (uint32_t)cap;
    }
    if (vs->consts) {
        if (s_seeh_lc >= 0 && s_seeh_lcp == vs->consts && s_seeh_lcg == vs->const_gen)
            c = s_seeh_lc;
        else if ((c = seeh_put(vs->consts, VSH_CONSTANTS * 16)) < 0)
            return 0;
        s_seeh_lc = c; s_seeh_lcp = vs->consts; s_seeh_lcg = vs->const_gen;
    }
    if (vs->mode == RD_VS_PROGRAM && vs->prog && vs->nins > 0) {
        if (s_seeh_lp >= 0 && s_seeh_lpp == (const void *)vs->prog && s_seeh_lpg == vs->prog_gen)
            pg = s_seeh_lp;
        else if ((pg = seeh_put(vs->prog, (size_t)vs->nins * 16)) < 0)
            return 0;
        s_seeh_lp = pg; s_seeh_lpp = vs->prog; s_seeh_lpg = vs->prog_gen;
    }
    if (!s_seeh_n) {
        s_seeh_surf = st->surf_va;
        s_seeh_zeta = st->zeta_key;
        s_seeh_lin0 = s_rv.lin - s_rv.size / RD_SEGS;   /* the held draw's own vertices, before */
    }
    h = &s_seeh[s_seeh_n++];
    h->st = *st;
    h->st.depth_mask = 0;
    h->st.alpha_func = (st->alpha_func & ~0x1000u) | 0x2000u;
    h->vs = *vs;
    h->consts = c;
    h->prog = pg;
    h->q = s_see_q;
    h->k = s_raw_k;
    h->base = base;
    memcpy(h->a, s_nat_a, sizeof h->a);
    memcpy(h->at, s_nat_at, sizeof h->at);
    memcpy(h->sstr, s_nat_sstr, sizeof h->sstr);
    memcpy(h->cval, s_nat_cval, sizeof h->cval);
    h->ns = s_nat_ns;
    memcpy(s_seeh_idx + s_seeh_idx_n, idx, (size_t)n_idx * 4);
    h->idx_at = s_seeh_idx_n;
    h->n_idx = n_idx;
    s_seeh_idx_n += n_idx;
    s_seeh_c_held_x++;
    return 1;
}

/* The held list drawn, in the game's order. why: 0 end of frame, 1 clear,
 * 2 surface read, 3 surface change / full / ring, for the log. */
static void see_flush(int why)
{
    /* the globals of a draw possibly being mapped, kept */
    int k_mapped = s_raw_mapped;
    uint32_t k_k = s_raw_k, k_ns = s_nat_ns, i;
    int k_base = s_nat_base;
    RdNatAttr k_a[16];
    size_t k_at[16];
    uint32_t k_sstr[16];
    float k_cval[16][4];
    if (!s_seeh_n || s_see_replay)
        return;
    if (s_state == 1) {
        memcpy(k_a, s_nat_a, sizeof k_a); memcpy(k_at, s_nat_at, sizeof k_at);
        memcpy(k_sstr, s_nat_sstr, sizeof k_sstr); memcpy(k_cval, s_nat_cval, sizeof k_cval);
        s_see_replay = 1;
        for (i = 0; i < s_seeh_n; i++) {
            SeeHeld *h = &s_seeh[i];
            if (h->consts >= 0)
                h->vs.consts = (const float *)(s_seeh_ar + h->consts);   /* all sent (upload_vs) */
            if (h->prog >= 0)
                h->vs.prog = (const uint32_t (*)[4])(s_seeh_ar + h->prog);
            s_raw_k = h->k;
            s_raw_mapped = 1;
            memcpy(s_nat_a, h->a, sizeof h->a); memcpy(s_nat_at, h->at, sizeof h->at);
            memcpy(s_nat_sstr, h->sstr, sizeof h->sstr); memcpy(s_nat_cval, h->cval, sizeof h->cval);
            s_nat_ns = h->ns;
            s_nat_base = h->base;
            if (h->q) rb_query_begin(h->q);
            render_draw_raw(&h->st, &h->vs, s_seeh_idx + h->idx_at, h->n_idx);
            if (h->q) rb_query_end();
        }
        s_see_replay = 0;
        memcpy(s_nat_a, k_a, sizeof k_a); memcpy(s_nat_at, k_at, sizeof k_at);
        memcpy(s_nat_sstr, k_sstr, sizeof k_sstr); memcpy(s_nat_cval, k_cval, sizeof k_cval);
        s_nat_ns = k_ns; s_nat_base = k_base;
        s_raw_mapped = k_mapped; s_raw_k = k_k;
    }
    if (why >= 0 && why < 4) s_seeh_c_flush_x[why]++;
    s_seeh_n = 0;
    s_seeh_idx_n = 0;
    s_seeh_ar_n = 0;
    s_seeh_lc = s_seeh_lp = -1;
}

static void see_flush_for(uint32_t va)
{
    if (s_seeh_n && va == s_seeh_surf)
        see_flush(2);
}

/* Before the ring gives out room: the held vertices are not to be written
 * over (the room comes out of the segments after the write position). */
static void see_ring_guard(const GlRing *r, size_t bytes)
{
    size_t seg;
    if (r != &s_rv || !s_seeh_n || s_see_replay)
        return;
    seg = r->size / RD_SEGS;
    if (bytes + 64 > seg || r->lin + bytes + 2 * seg - s_seeh_lin0 > r->size)
        see_flush(3);
}

/* Before a draw: the held list first, if this one must stay over it. */
static void see_before(const RdState *st)
{
    if (!s_seeh_n || s_see_replay)
        return;
    if (st->surf_va != s_seeh_surf || st->zeta_key != s_seeh_zeta
            || !st->depth_test || st->screen_space)
        see_flush(3);
    /* effects (smoke, sparks: blended, the depth test without depth writes)
     * come after the scene's solid things; they stay over the glass, or the
     * glass behind them would be drawn over them. Stencil draws (the
     * shadows) are left out. */
    else if (!st->depth_mask && (st->color_mask & 0x00010101u) && !st->stencil_test)
        see_flush(3);
    /* A stencil-only draw (a shadow volume: the stencil changed, the colour
     * left as it is): the held pieces first. Characters write the stencil,
     * and a piece of one drawn after the shadow's volumes wrote over their
     * count: a character in shade kept that piece lit (an arm while the
     * speed marks were up, which is when the held pieces were drawn). */
    else if (st->stencil_test && st->stencil_wmask && !st->depth_mask
             && (st->stencil_fail != 0x1E00 || st->stencil_zfail != 0x1E00 || st->stencil_zpass != 0x1E00)
             && (!(st->color_mask & 0x01010101u)
                 || (st->blend_enable && st->blend_sfactor == 0 && st->blend_dfactor == 1)))
        see_flush(3);
}

/* After the solid half's draw: the see-through half, the same draw again. */
static void see_second(const RdState *st, const GlSurf *s, uint32_t n, uint32_t first, int32_t base)
{
    RdState b = *st;
    b.depth_mask = 0;
    b.alpha_func = (st->alpha_func & ~0x1000u) | 0x2000u;
    apply_state(&b, s);
    if (s_see_q) rb_query_begin(s_see_q);     /* v313w */
    rb_draw(n, first, base);
    if (s_see_q) rb_query_end();
}

void render_draw_raw(const RdState *st, const RdVsState *vs,
                      const uint32_t *idx, uint32_t n_idx)
{
    GlSurf *s;
    size_t ib = (size_t)n_idx * 4;
    const uint32_t k = s_raw_k;
    const RenderKept *kept = s_see_replay ? NULL : s_raw_kept;
    uint32_t i;
    RdState solid;
    int see;

    if (s_state != 1 || !s_raw_mapped)
        return;
    see_before(st);                           /* v313v */
    if (!s_see_replay) {
        see_drawn(st);
        see_learn(st, n_idx);                 /* v312y */
    }
    see = s_see_replay ? 0 : see_split(st, n_idx);   /* v312u */
    if (see) {
        solid = *st;
        solid.alpha_func |= 0x1000u;
        st = &solid;
    } else if (see_xray(st)) {                /* v312x */
        solid = *st;
        solid.depth_func = 0x0207;            /* ALWAYS */
        st = &solid;
    }
    s_raw_mapped = 0;
    if (n_idx < 3 || ib > RD_IB_BYTES)
        return;
    {
        GlProg *pr;
        if (vs->mode == RD_VS_PROGRAM) {
            pr = vs->vsh > 0 && vs->vsh < RD_VSH_OBJS && s_vobj[vs->vsh].w
                 ? vsh_of(vs->vsh, vs->exact) : vsh_find(vs->prog, vs->nins, 1, vs->exact);
        } else {
            int key = vs->ff.lighting ? 1 : 0, i, c;
            for (i = 0; i < 4; i++)
                for (c = 0; c < 4; c++)
                    if (vs->ff.texgen[i][c] >= 0x2400 && vs->ff.texgen[i][c] != 0)
                        key |= 2;
            pr = ff_prog(key);
        }
        if (!pr || !pr->id)
            return;
        P = pick_prog(pr, st);           /* bound with the state, as one pipeline (apply_state) */
    }
    s = bind_surface(st);
    if (!s)
        return;
    {
        RbLayoutDesc ld;
        memset(&ld, 0, sizeof ld);
        ld.nattr = k;
        for (i = 0; i < k; i++) {
            const RdNatAttr *na = &s_nat_a[i];
            RbVertexAttr *a = &ld.a[i];
            a->loc = na->loc;
            a->size = na->size;
            if (na->type == RD_NAT_CONST) {
                a->type = RB_VT_CONST;
                continue;
            }
            a->type = na->type == 0 ? RB_VT_BGRA8 : na->type == 2 ? RB_VT_FLOAT
                    : na->type == 4 ? RB_VT_UNORM8 : RB_VT_SHORT;
            a->stream = na->stream;
            a->offset = na->rel;
        }
        ld.nstream = s_nat_ns;
        for (i = 0; i < s_nat_ns; i++)
            ld.stride[i] = s_nat_sstr[i];
        s_draw_layout = rb_layout(&ld);
        if (!s_draw_layout)
            return;
        s_draw_layout_desc = ld;
    }
    apply_state(st, s);
    /* step 6.5: the streams for the draw's layout (described before apply_state, which binds it
     * into the pipeline), where render_map_native put them: one stream at 0, the base vertex
     * reaching it */
    {
        intptr_t offs[16];
        for (i = 0; i < s_nat_ns; i++)
            offs[i] = s_nat_ns == 1 ? 0 : (intptr_t)s_nat_at[i];
        rb_bind_vertex(s_draw_layout, kept ? kept->vbuf : s_rv.buf, offs, kept ? kept->ibuf : s_ri.buf,
                       (const float (*)[4])s_nat_cval);
    }
    upload_vs(vs);
    {
        const size_t ioff = kept ? (size_t)kept->first * 4 : ring_alloc(&s_ri, ib, 4);
        const uint32_t first = (uint32_t)(ioff / 4);
        int tq = tq_begin(), fx = fx_begin(st, n_idx / 3);
        if (!kept) {
            memcpy(s_ri.map + ioff, idx, ib);
            rb_buf_written(s_ri.buf, (intptr_t)ioff, (intptr_t)ib);
        }
        if (see && s_see_q2) rb_query_begin(s_see_q2);    /* v314a */
        rb_draw(n_idx, first, s_nat_base);
        if (see && s_see_q2) rb_query_end();
        if (see && !see_hold(&solid, vs, idx, n_idx, s_nat_base))
            see_second(st, s, n_idx, first, s_nat_base);
        tq_end(tq); fx_end(fx);
    }
    s->dirty = 1;
    s->draws++;
    s_n_draws++;
    rb_gpu_frame_mark();
    s_n_tris += n_idx / 3;
}

static int s_clr_rect[4] = {0, 0x7FFF, 0, 0x7FFF};

void render_clear_rect(const RdState *st, uint32_t param, uint32_t argb,
                        float zclear, uint32_t sclear,
                        int x0, int x1, int y0, int y1)
{
    s_clr_rect[0] = x0; s_clr_rect[1] = x1; s_clr_rect[2] = y0; s_clr_rect[3] = y1;
    render_clear(st, param, argb, zclear, sclear);
    s_clr_rect[0] = 0; s_clr_rect[1] = 0x7FFF; s_clr_rect[2] = 0; s_clr_rect[3] = 0x7FFF;
}

void render_clear(const RdState *st, uint32_t param, uint32_t argb,
                   float zclear, uint32_t sclear)
{
    see_flush(1);                              /* v313v */
    see_clear(st->surf_va, param);             /* v312u */
    GlSurf *s;
    RbClear c;
    int r[4];

    if (s_state != 1)
        return;
    s = bind_surface(st);
    if (!s)
        return;
    /* Only the clear rectangle. JSRF's graffiti picker renders five previews
     * into tiles of one 1024x1024 target, clearing just the tile before each;
     * clearing the whole surface every time left only the last tile, the XL
     * one, and the other four came out black (run 62). The rectangle is
     * intersected with the clip. */
    {
        int x0 = s_clip[0], y0 = s_clip[1], x1 = x0 + s_clip[2], y1 = y0 + s_clip[3];
        int rx0 = SC(s_clr_rect[0]), rx1 = SC(s_clr_rect[1] + 1);      /* exclusive, GL y-up */
        int ry0 = SC((int)s->h - (s_clr_rect[3] + 1)), ry1 = SC((int)s->h - s_clr_rect[2]);
        if (rx0 > x0) x0 = rx0;
        if (rx1 < x1) x1 = rx1;
        if (ry0 > y0) y0 = ry0;
        if (ry1 < y1) y1 = ry1;
        if (x1 <= x0 || y1 <= y0)
            return;
        r[0] = x0; r[1] = y0; r[2] = x1 - x0; r[3] = y1 - y0;
    }
    memset(&c, 0, sizeof c);
    /* The software clear writes every channel whenever any colour bit is
     * set; match it (alpha only on a surface that has it). */
    if (param & 0xF0) {
        c.color = 1;
        c.alpha = s->alpha != 0;
        unpack(argb, c.rgba);
        if (!s->alpha) c.rgba[3] = 1.0f;
    }
    if (param & 0x01) {
        double d = st->zmax > 0.0f ? zclear / st->zmax : 1.0;
        c.depth = 1;
        c.z = wdepth() ? (d >= 0.999999 ? 0.0 : st->bg_far == 2 ? 1.0 - d   /* v207b */
                                              : 1.0 - 0.5 * d) : d;
    }
    if (param & 0x02) {
        c.stencil = 1;
        c.sval = (uint8_t)(sclear & 0xFF);
    }
    rb_clear(r, &c);
    if (c.color) {
        s->dirty = 1;
        s->draws++;
    }
}

