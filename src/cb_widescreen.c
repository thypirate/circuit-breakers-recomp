/* Circuit Breakers: widescreen view (cb.enhancement.widescreen).
 *
 * The framework shows more to the left and right of the original picture. The game itself leaves out, or never covers,
 * what it knows is outside its 512 x 240 screen, so this plugin moves those edges out by the same margin:
 *   - the course: cells outside the screen are not drawn, and the list of cells to draw is short;
 *   - cars, movable objects, lamps and flares;
 *   - fades, the pause dimming, wipes, the black cover between scenes and the iris.
 * All of these are drawing only: no hook here touches the cars, the camera or the rules. The HUD and all texts keep
 * their places in the 4:3 middle. At 4:3 the margin is 0 and every hook leaves the original values. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cb_distance.h"
#include "cpu_state.h"
#include "gpu.h"
#include "gpu_render.h"
#include "mod_plugins.h"

#define ID "cb.widescreen"

/* Pixels added on each side: 85 at 16:9, 192 at 21:9, 0 at 4:3. */
static int margin(void) { const int m = (int)psx_mod_widescreen_x_margin(); return m > 0 ? m : 0; }

/* A wider picture has up to 1.75 times the pixels, and the console's GPU (modelled) was busy already: without this the
 * heavy courses drop from 30 to 20 steps a second, which slows the race down. cb_smooth.c sets the time scale once per
 * pass and asks here what it is without in-between pictures. */
#define WIDE_GPU_SCALE 2u
uint32_t cb_wide_gpu_scale(void) { return margin() ? WIDE_GPU_SCALE : 1u; }

/* The course is drawn cell by cell, spreading from the camera's cell to every neighbour whose box is on the screen
 * (0x325AC). $s7 and $fp hold the left and right edge of the screen for that test. */
static uint32_t s_cells_max;
static uint16_t s_slot[1024]; /* queue number of a cell: its place in the list */
static void cells_edges(struct CPUState* cpu, uint32_t a) { /* 0x32738 ori s4,zero,240 */
    (void)a;
    cpu->gpr[23] = (uint32_t)-margin();
    cpu->gpr[30] = (uint32_t)(512 + margin());
    s_slot[0] = 0;
    if (margin() && psx_mod_gpu_time_scale() < WIDE_GPU_SCALE) (void)psx_mod_set_gpu_time_scale(WIDE_GPU_SCALE);
}
/* The list of cells to draw holds 300, enough for the original view; a 21:9 view can need more, and the cells that no
 * longer fit are the far ones at the sides. Cells already drawn are never read again, so use their places once more.
 * A batch of up to six new cells is written in one go, so a batch that starts near the end may run past 300, as in the
 * original. */
int cb_cells_room(struct CPUState* cpu, uint32_t queued, uint32_t drawn) {
    if (cb_distance_active()) return cb_cells_more(cpu, queued);
    return margin() ? queued < 1000u && queued - drawn < 288u : queued < 300u;
}
static void cells_more(struct CPUState* cpu, uint32_t a) { /* 0x330B0: $v0 = is there room, $a0 = cells queued */
    (void)a;
    const uint32_t queued = cpu->gpr[4], drawn = psx_mod_read_word(cpu->gpr[17] + 24u), all = drawn ? 0 : cb_course_cells(cpu);
    if (all) { /* nothing is left for the game's loop */
        psx_mod_write_word(cpu->gpr[17] + 24u, all - 1u);
        psx_mod_write_word(cpu->gpr[17] + 28u, all);
    }
    cpu->gpr[2] = !all && cb_cells_room(cpu, queued, drawn);
}
static void cells_write(struct CPUState* cpu, uint32_t a) { /* 0x330D0: $v0 = offset of the first new cell */
    (void)a;
    const uint32_t queued = cpu->gpr[4], place = margin() ? queued % 300u : queued;
    if (cb_distance_active()) { cpu->gpr[2] = cb_cells_place(queued, cpu->gpr[21]); return; }
    if (queued > 1000u) return;
    for (uint32_t i = 0; i < 6u; i++) s_slot[queued + i] = (uint16_t)(place + i);
    cpu->gpr[2] = place * 20u;
}
static void cells_read(struct CPUState* cpu, uint32_t a) { /* 0x32CD0: $v1 = number of the next cell */
    (void)a;
    if (cb_distance_active()) { cpu->gpr[2] = cb_cells_offset(cpu->gpr[3]); return; }
    if (margin() && cpu->gpr[3] < 1024u) cpu->gpr[2] = s_slot[cpu->gpr[3]] * 20u;
}
static void cells_end(struct CPUState* cpu, uint32_t a) { /* 0x33414 lw v1,28(s1): cells queued */
    (void)a;
    const uint32_t n = psx_mod_read_word(cpu->gpr[17] + 28u);
    if (n > s_cells_max) s_cells_max = n;
}
/* Movable objects (0x33484) and lamps or flares (0x5F310) are left out when their middle is a fixed distance outside
 * the 512 wide screen. $v1 is that middle: pull it in by the margin, so the same distance counts from the wide edge. */
static void object_edges(struct CPUState* cpu, uint32_t a) {
    (void)a;
    const int32_t x = (int32_t)cpu->gpr[3], m = margin();
    if (x < 0) cpu->gpr[3] = (uint32_t)(x + m < 0 ? x + m : 0);
    else if (x > 512) cpu->gpr[3] = (uint32_t)(x - m > 512 ? x - m : 512);
}
/* Glows around lamps (0x6861C) are left out when their middle is more than 127 pixels outside: $v0 = x + 127. */
static void glow_edges(struct CPUState* cpu, uint32_t a) {
    (void)a;
    const int x = (int16_t)(cpu->gpr[2] - 127u), m = margin();
    if (m && x >= -127 - m && x < 640 + m && (x < -127 || x >= 640)) cpu->gpr[2] = 0;
}
/* A car is drawn when its middle is at most 32 pixels outside the screen (0x200A0, $v0 = x + 32). The answer is also kept
 * in the car (offset 402), where the car's own logic reads it. So a car in the added sides is drawn, but its flag stays 0
 * as in the 4:3 view; the drawing code gets the true answer where it reads the flag. $s5 = car number. */
static uint8_t s_side[32];
static int s_beside; /* this car is in the added sides; it counts once the height test passed too (0x200DC) */
static void car_edges(struct CPUState* cpu, uint32_t a) {
    (void)a;
    const int32_t x = (int16_t)cpu->gpr[2] - 32, m = margin();
    s_beside = m && (x < -32 || x > 544) && x >= -32 - m && x <= 544 + m;
    s_side[cpu->gpr[21] & 31u] = 0;
    if (s_beside) cpu->gpr[2] = 32;
}
static void car_flag_write(struct CPUState* cpu, uint32_t a) {
    (void)a;
    s_side[cpu->gpr[21] & 31u] = (uint8_t)s_beside;
    if (s_beside) cpu->gpr[2] = 0;
}
static void car_flag_read(struct CPUState* cpu, uint32_t a) { (void)a; if (margin() && s_side[cpu->gpr[21] & 31u]) cpu->gpr[2] = 1; }
/* Fades, the pause dimming and the bars of a wipe are textured quads from x 0 to 512 (setXY4, 0x47330). */
static void full_width_quad(struct CPUState* cpu, uint32_t a) {
    (void)a;
    const int m = margin();
    const uint32_t sp = cpu->gpr[29];
    if (!m || cpu->gpr[5] || cpu->gpr[7] || psx_mod_read_word(sp + 20u) != 512u || psx_mod_read_word(sp + 28u) != 512u)
        return;
    cpu->gpr[5] = cpu->gpr[7] = (uint32_t)-m;
    psx_mod_write_word(sp + 20u, (uint32_t)(512 + m));
    psx_mod_write_word(sp + 28u, (uint32_t)(512 + m));
}
/* The black cover between two scenes is a flat quad with its own code (0x4F098). */
static void black_cover(struct CPUState* cpu, uint32_t a) { /* 0x4F0FC sb zero,4(s0): the corners are written */
    (void)a;
    const int m = margin();
    if (!m) return;
    for (uint32_t i = 0; i < 4u; i++) {
        const uint32_t p = cpu->gpr[16] + 8u + 4u * i;
        psx_mod_write_word(p, (psx_mod_read_word(p) & 0xFFFF0000u) | (uint16_t)(i < 2u ? -m : 512 + m));
    }
}
/* The iris (0x4F7A0) is a soft disc and, around it, a black ring of 32 pieces with a fixed outer edge of 331 x 208
 * pixels: enough for the corners of the 4:3 picture only. Move that outer edge out to the wide corners. */
static void iris_ring(struct CPUState* cpu, uint32_t a) { /* 0x4FAF0: $a3 = x2 from the middle, stack = y2, x3, x4, y3, y4 */
    (void)a;
    const int m = margin();
    if (!m) return;
    const float w = (256.0f + (float)m) / 331.0f, h = 128.0f / 208.0f, k = sqrtf(w * w + h * h) * 1.02f;
    const uint32_t sp = cpu->gpr[29];
    const int mid = (int32_t)cpu->gpr[18];
    if (k <= 1.0f) return;
    cpu->gpr[7] = (uint32_t)(int32_t)((float)(int32_t)cpu->gpr[7] * k);
    psx_mod_write_word(sp + 16u, (uint32_t)(128 + (int)((float)((int32_t)psx_mod_read_word(sp + 16u) - 128) * k)));
    psx_mod_write_word(sp + 28u, (uint32_t)(mid + (int)((float)((int32_t)psx_mod_read_word(sp + 28u) - mid) * k)));
    psx_mod_write_word(sp + 32u, (uint32_t)(128 + (int)((float)((int32_t)psx_mod_read_word(sp + 32u) - 128) * k)));
}
/* Test aid: the margin, the most cells drawn since the last "reset", and the cars now drawn in the added sides. */
static int command(const char* args, char* reply, int cap) {
    uint32_t side = 0;
    for (uint32_t i = 0; i < 32u; i++) side |= (uint32_t)(s_side[i] != 0) << i;
    const int n = snprintf(reply, (size_t)cap, "{\"margin\":%d,\"cells_max\":%u,\"side_cars\":%u}", margin(), s_cells_max, side);
    if (args && !strcmp(args, "reset")) s_cells_max = 0;
    return n;
}

static void side_fill_activate(void) {
    static const struct { const char* name; int mode; } modes[] = {
        { "black", PSX_MOD_SIDE_FILL_BLACK }, { "mirror", PSX_MOD_SIDE_FILL_MIRROR },
        { "stretch", PSX_MOD_SIDE_FILL_STRETCH }, { "repeat", PSX_MOD_SIDE_FILL_REPEAT },
    };
    char choice[16];
    const char* fill = getenv("CB_SIDE_FILL");
    if (!fill || !*fill) {
        if (!psx_mod_current_option_value("side_fill", choice, sizeof choice)) return;
        fill = choice;
    }
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++)
        if (strcmp(fill, modes[i].name) == 0) { (void)psx_mod_set_side_fill(modes[i].mode); return; }
}
static void activate(void) {
    const char* aspect = getenv("CB_WIDESCREEN");
    char choice[16];
    unsigned num = 16, den = 9;
    if (!aspect || !*aspect) {
        if (!psx_mod_current_option_value("aspect", choice, sizeof choice)) return;
        aspect = choice;
    }
    const int fit = !strcmp(aspect, "fit");
    if (!fit && sscanf(aspect, "%u%*[_:]%u", &num, &den) != 2) return;
    if (!num || !den || (uint64_t)num * 3u == (uint64_t)den * 4u) return; /* 4:3 is the original view */
    if ((uint64_t)num * 9u > (uint64_t)den * 21u) { num = 21u; den = 9u; }
    if (!psx_mod_set_fixed_display_aspect(num, den)) return;
    if (fit) (void)psx_mod_set_adaptive_display_aspect(21u, 9u);
    side_fill_activate();
    fprintf(stdout, "cb: widescreen %u:%u%s\n", num, den, fit ? " (fit to window, up to 21:9)" : "");
    fflush(stdout);
}

PSX_MOD_CONSTRUCTOR(cb_register_widescreen) {
    (void)psx_mod_register_activation_plugin(ID, activate);
    (void)psx_mod_register_command("cb_widescreen", command);
    (void)psx_mod_register_instruction_plugin(ID, 0x32738u, 0x341400F0u, cells_edges);
    (void)psx_mod_register_instruction_plugin(ID, 0x330B0u, 0x104000D4u, cells_more);
    (void)psx_mod_register_instruction_plugin(ID, 0x330D0u, 0x02A28021u, cells_write);
    (void)psx_mod_register_instruction_plugin(ID, 0x32CD0u, 0x02A28021u, cells_read);
    (void)psx_mod_register_instruction_plugin(ID, 0x33414u, 0x8E23001Cu, cells_end);
    (void)psx_mod_register_instruction_plugin(ID, 0x33800u, 0x2862FF40u, object_edges);
    (void)psx_mod_register_instruction_plugin(ID, 0x33848u, 0x2862FFC0u, object_edges);
    (void)psx_mod_register_instruction_plugin(ID, 0x5F360u, 0x2862FE81u, object_edges);
    (void)psx_mod_register_instruction_plugin(ID, 0x68B04u, 0x2C4202FFu, glow_edges);
    (void)psx_mod_register_instruction_plugin(ID, 0x47330u, 0x8FA20010u, full_width_quad);
    (void)psx_mod_register_instruction_plugin(ID, 0x4F0FCu, 0xA2000004u, black_cover);
    (void)psx_mod_register_instruction_plugin(ID, 0x4FAF0u, 0x02002021u, iris_ring);
    (void)psx_mod_register_instruction_plugin(ID, 0x200A0u, 0x2C420241u, car_edges);
    (void)psx_mod_register_instruction_plugin(ID, 0x200DCu, 0xA6420192u, car_flag_write);
    (void)psx_mod_register_instruction_plugin(ID, 0x1F6A0u, 0x10400069u, car_flag_read);
    (void)psx_mod_register_instruction_plugin(ID, 0x1F8F4u, 0x104000D1u, car_flag_read);
    (void)psx_mod_register_instruction_plugin(ID, 0x1FE20u, 0x10400033u, car_flag_read);
}
