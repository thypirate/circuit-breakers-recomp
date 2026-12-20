/* Circuit Breakers: steady geometry (cb.enhancement.geometry).
 *
 * The framework's PGXP keeps the exact place and depth of every projected corner, for geometry without wobble and
 * textures with perspective. This mod is its switch (game.toml: pgxp_mod_only). It follows a corner through loads,
 * stores and copies. Under water the game moves each finished screen point sideways by a sine of its height and the
 * time, and that sum loses both. The hooks carry them over, and take the sine between its table steps, so the water
 * moves smoothly too.
 * The game rounds twice (point and sine), so the whole pixel of the sum can be one further right. It is stored, because
 * PGXP believes an exact place only inside the pixel of the stored one. These points are scratchpad data of the drawing
 * code. Nothing happens while geometry correction is off. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "cpu_state.h"
#include "mod_plugins.h"
#include "pgxp.h"

#define ID "cb.geometry"
#define SINE 0x14E60u /* 256 halfwords, 0 to 4095; a ripple is value / 512 pixels, at most 8 */

static struct { uint32_t address; int32_t x16, y16; uint16_t depth; int exact; } s_point;
static int s_on = 1;

static double ripple(double angle) {
    const double whole = floor(angle), part = angle - whole;
    const uint32_t i = (uint32_t)(int64_t)whole;
    const double a = psx_mod_read_half(SINE + (i & 255u) * 2u), b = psx_mod_read_half(SINE + ((i + 1u) & 255u) * 2u);
    return (a + (b - a) * part) / 512.0;
}
/* sh v0,0(v1): the point at $v1 is about to get its new x. */
static void before_at(uint32_t p) {
    const uint32_t word = psx_mod_read_word(p);
    s_point.address = p;
    s_point.exact = s_on && pgxp_peek_precise_vertex_depth(p, word, (int16_t)word, (int16_t)(word >> 16), &s_point.x16,
                                                           &s_point.y16, &s_point.depth) && s_point.depth;
}
static void before(struct CPUState* cpu, uint32_t a) { (void)a; before_at(cpu->gpr[3]); }
/* The instruction after it. The time is in $t0, or in $a1 at the third site. */
static void after_at(uint32_t p, uint32_t time) {
    if (!s_point.exact || s_point.address != p) return;
    const double move = ripple(s_point.y16 / 65536.0 * 2.0 + (double)(int32_t)time);
    const int32_t x16 = s_point.x16 + (int32_t)(move * 65536.0);
    psx_mod_write_half(p, (uint16_t)(x16 >> 16));
    psx_mod_pgxp_place_vertex(p, psx_mod_read_word(p), x16, s_point.y16, (float)s_point.depth);
    s_point.exact = 0;
}
static void after_t0(struct CPUState* cpu, uint32_t a) { (void)a; after_at(cpu->gpr[3], cpu->gpr[8]); }
static void after_a1(struct CPUState* cpu, uint32_t a) { (void)a; after_at(cpu->gpr[3], cpu->gpr[5]); }
/* The whole step for one point, for cb_course.c. */
void cb_ripple(uint32_t p, uint32_t time) {
    const uint32_t word = psx_mod_read_word(p), angle = (uint32_t)((int32_t)word >> 16) * 2u + time;
    before_at(p);
    psx_mod_write_half(p, (uint16_t)(word + (uint32_t)((int16_t)psx_mod_read_half(SINE + (angle & 255u) * 2u) >> 9)));
    after_at(p, time);
}

/* The game leaves out faces that point away by the sign of their whole-pixel area. At exact places that sign is wrong for
 * thin faces: far cars show dark inner faces, and wall tops have holes. Ask for the test on the exact places instead.
 * The request also turns on geometry correction and perspective textures. */
static void activate(void) {
    const char* e = getenv("CB_WATER");
    if (e && *e) s_on = *e != '0';
    pgxp_mod_request(1, 0, 1); /* PSX_PGXP_CULLING=0 turns it off for a test run */
}

PSX_MOD_CONSTRUCTOR(cb_register_geometry) {
    (void)psx_mod_register_activation_plugin(ID, activate);
    (void)psx_mod_register_instruction_plugin(ID, 0x1AB80u, 0xA4620000u, before);
    (void)psx_mod_register_instruction_plugin(ID, 0x1AB84u, 0x2718FFFFu, after_t0);
    (void)psx_mod_register_instruction_plugin(ID, 0x1BC64u, 0xA4620000u, before);
    (void)psx_mod_register_instruction_plugin(ID, 0x1BC68u, 0x2718FFFFu, after_t0);
    (void)psx_mod_register_instruction_plugin(ID, 0x1C888u, 0xA4620000u, before);
    (void)psx_mod_register_instruction_plugin(ID, 0x1C88Cu, 0x2718FFFFu, after_a1);
}
