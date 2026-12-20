/* Circuit Breakers: Smooth Motion (cb.enhancement.smooth-motion), 60 fps from the game's own drawing code.
 *
 * The main loop (0x269B8) draws once, then runs one logic step for every second vblank that passed, and the buffer
 * swap (0x18C7C) waits until two vblanks have passed: 30 pictures a second. "Smooth" lets the swap go at the next
 * vblank and runs the loop once more between two of the game's own passes, as an in-between pass:
 *   - at the loop top the whole RAM is kept, the moving things (camera, cars, objects, effects) are set halfway
 *     between the state the last pass drew and the state now, and the vblank count that drives the logic is zeroed;
 *   - the loop draws that state with the game's own code, the HUD from the game's real state, and swaps;
 *   - at the next loop top the game's data is put back, and the vblanks of both passes are given to the logic loop.
 * So logic, timers and per-picture counters run exactly as often as in the original, and handling is unchanged.
 * Calls that reach hardware (music, sounds, pads) are skipped in the in-between pass.
 * Two passes in two vblanks need more CPU time than the console had, so [timing] guest_cycle_scale is opened while
 * in-betweens run, and only then. CB_60FPS=0/1 overrides the launcher for a test run. Debug: mod_cmd cb_smooth.
 * Addresses: SLUS-00697, observed 2026-12-20; scratchpad.md "Phase 3.1" (local). */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cb_distance.h"
#include "cpu_state.h"
#include "mod_plugins.h"

#define ID "cb.smooth"
#define RAM_BYTES 0x200000u

uint8_t* memory_get_ram_ptr(void);

#define LOOP_TOP 0x0002998Cu   /* first call of every pass of the main loop */
#define SWAP 0x00018C7Cu       /* buffer swap: DrawSync, VSync(wait), display and draw environment, DrawOTag */
#define HUD 0x00060068u        /* first call after the logic loop */
#define VSYNC 0x0007A488u
#define SWAP_VSYNC_RA 0x18CE0u
#define G_WAIT 0xA69BCu        /* swap wait in vblanks (2) */
#define G_VBLANKS 0xA6698u     /* vblanks between the last two swaps: passes of the logic loop */
#define G_PACKETS 0xA71FCu     /* start of the two draw buffers */
#define PACKET_BYTES (2u * 142500u)
#define G_PAGE 0xA6674u        /* u8: pause menu, result page ... 0 = driving */
#define G_FRONT_END 0xA6B24u
#define G_TUNNEL 0xA7318u

static int s_on = 1;
static int s_between;          /* this pass of the loop is an in-between pass */
static int s_armed;            /* the last swap went at one vblank, an in-between pass may follow */
static int s_have_prev;
static uint32_t s_carry;       /* vblanks of the game's own pass, given back after the in-between */
static int s_short_wait;       /* this swap goes at the next vblank */
static int32_t s_clock_part;   /* in-between: 1/256 logic steps after the older state */
static uint8_t *s_prev, *s_cur;
static uint64_t s_passes, s_betweens, s_cuts;
static char s_trace[512];
static FILE* s_trace_file;
static uint32_t s_pace[2][5];  /* [in-between][vblanks of the pass, 4 = more] */
static uint32_t s_rand = 1;
static uint32_t s_gpu_scale = 64; /* some pictures take the original three vblanks, so one vblank needs a faster GPU */

static uint32_t rd32(const uint8_t* m, uint32_t a) { uint32_t v; memcpy(&v, m + a, 4); return v; }
static int32_t rds32(const uint8_t* m, uint32_t a) { return (int32_t)rd32(m, a); }
static int16_t rd16(const uint8_t* m, uint32_t a) { int16_t v; memcpy(&v, m + a, 2); return v; }

/* RAM the in-between pass changes and the game must not see: its own data, without the display state. */
typedef struct { uint32_t lo, hi; } Range;
static const Range RESTORE[] = {
    {0x0008D000u, 0x0008DCF0u}, /* initialised data, up to the library's */
    {0x000A60B0u, 0x000A74A0u}, {0x000A7524u, 0x000A786Cu}, /* globals; controller data lies between the two */
    {0x000BE120u, 0x000BF120u}, /* messages on the screen; their count is a global */
    {0x000BF5B4u, 0x000BF734u}, /* rain and snow: positions */
    {0x00100000u, 0x001D1720u}, /* course: animated models, and the grid the draw code marks visited cells in */
    {0x001D1724u, 0x001D1924u}, {0x001D1948u, 0x001D4548u}, {0x001D800Cu, 0x001D8D78u},
    {0x001D8DA0u, 0x001D91A0u}, {0x001D91ECu, 0x001D96ECu},
    {0x001F0200u, 0x001F1000u}, /* HUD items */
    {0x001F75C0u, 0x001F8640u}, /* car records */
};
static const uint32_t KEEP[] = { /* words inside those ranges that belong to the swap or to interrupt handlers */
    0xA6E1Cu, /* draw buffer index */
    0xA6880u, 0xA71BCu, G_VBLANKS, /* vblank counts of the swap */
    0xA6984u, /* packet pointer */
    0xA6E58u, 0xA7228u, /* last CD command, "track ended": set by the CD callbacks */
    0xA6288u, 0xA6474u, 0xA7168u, /* library data between the globals */
};
static int kept(uint32_t a) {
    for (size_t i = 0; i < sizeof KEEP / sizeof KEEP[0]; i++) if (KEEP[i] == a) return 1;
    return 0;
}
static void restore(void) {
    const uint8_t* m = memory_get_ram_ptr();
    /* The second draw buffer reaches into the course range. It holds the picture being drawn: leave it alone. */
    const uint32_t packets = rd32(m, G_PACKETS);
    for (size_t r = 0; r < sizeof RESTORE / sizeof RESTORE[0]; r++)
        for (uint32_t a = RESTORE[r].lo; a < RESTORE[r].hi; a += 4)
            if (rd32(m, a) != rd32(s_cur, a) && a - packets >= PACKET_BYTES && !kept(a)) psx_mod_write_word(a, rd32(s_cur, a));
}

static int32_t mix(int32_t a, int32_t b) { return a + (int32_t)(((int64_t)b - a) / 2); }
static void mix_pos(uint32_t a, int32_t limit) { /* a triple of 20.12 world coordinates */
    for (int i = 0; i < 3; i++) {
        const int64_t d = (int64_t)rds32(s_cur, a + i * 4u) - rds32(s_prev, a + i * 4u);
        if (d > limit || d < -limit) return;
    }
    for (uint32_t i = 0; i < 3; i++)
        psx_mod_write_word(a + i * 4u, (uint32_t)mix(rds32(s_prev, a + i * 4u), rds32(s_cur, a + i * 4u)));
}
static void mix_word(uint32_t a) { psx_mod_write_word(a, (uint32_t)mix(rds32(s_prev, a), rds32(s_cur, a))); }
static void mix_half(uint32_t a) { psx_mod_write_half(a, (uint16_t)mix(rd16(s_prev, a), rd16(s_cur, a))); }
static void mix_angle(uint32_t a) { /* 4096 = one turn, the short way round */
    int d = (rd16(s_cur, a) - rd16(s_prev, a)) & 4095;
    if (d > 2048) d -= 4096;
    psx_mod_write_half(a, (uint16_t)(rd16(s_prev, a) + d / 2));
}

#define CAR(i) (0x1F75C0u + (uint32_t)(i) * 528u)
#define CAM_X 0xA668Cu
#define CAM_Y 0xA669Cu
#define CAM_Z 0xA66A0u
#define CAM_ANGLES 0xA6EF0u
#define CAM_DISTANCE 0xA6F40u
#define CAM_CUT (400 << 12)
#define CLOCK 0xA692Cu         /* logic steps since the start: drives bobbing, rippling water and lights */
#define PARTICLES 0x1D91ECu    /* 64 x {s32 x, y, z, -, s16 age, u8 type (0 = free), u8 angle}; a draw ages them */
#define PARTICLE_FAR (64 << 12)
#define RAIN 0xBF5B4u          /* rain and snow: 32 x s16 x, then y, then height */
#define RAIN_SPEED 0x1D1724u   /* 4 x 32 x s16 */
#define RAIN_FLAG 0x1D4508u    /* 32 x u8 */
#define RAIN_FAR 96
#define OBJECTS 15u            /* movable objects of a course: model, state, position and angles in arrays */
#define OBJ_MODEL 0xA70B8u

static int camera_cut(void) {
    static const uint32_t P[3] = {CAM_X, CAM_Y, CAM_Z};
    for (int i = 0; i < 3; i++) {
        const int64_t d = (int64_t)rds32(s_cur, P[i]) - rds32(s_prev, P[i]);
        if (d > CAM_CUT || d < -CAM_CUT) return 1;
    }
    return 0;
}
static void older(uint32_t a, uint32_t bytes) { /* take the older state: for things without a partner */
    for (uint32_t i = 0; i < bytes; i += 4) psx_mod_write_word(a + i, rd32(s_prev, a + i));
}
static void blend_particles(void) {
    for (uint32_t p = PARTICLES; p < PARTICLES + 64u * 20u; p += 20u) {
        const int same = s_prev[p + 18u] == s_cur[p + 18u] && rd16(s_cur, p + 16u) >= rd16(s_prev, p + 16u);
        older(p, 20u);
        if (same) mix_pos(p, PARTICLE_FAR);
    }
}
static void blend_rain(void) {
    for (uint32_t i = 0; i < 32u; i++) {
        int near = 1;
        for (uint32_t k = 0; k < 3u; k++) {
            const int d = rd16(s_cur, RAIN + k * 128u + i * 2u) - rd16(s_prev, RAIN + k * 128u + i * 2u);
            if (d > RAIN_FAR || d < -RAIN_FAR) near = 0;
        }
        for (uint32_t k = 0; k < 3u; k++) {
            const uint32_t a = RAIN + k * 128u + i * 2u;
            if (near) mix_half(a);
            else psx_mod_write_half(a, (uint16_t)rd16(s_prev, a));
        }
    }
    older(RAIN_SPEED, 0x200u);
    older(RAIN_FLAG, 32u);
}
static void blend(void) {
    blend_particles();
    blend_rain();
    for (uint32_t i = 0; i < OBJECTS; i++) {
        if (rd32(s_prev, OBJ_MODEL + i * 4u) != rd32(s_cur, OBJ_MODEL + i * 4u)) continue;
        mix_word(0xA7348u + i * 4u); mix_word(0xA7388u + i * 4u); mix_word(0xA73D0u + i * 4u);
        mix_angle(0xA64F8u + i * 4u); mix_angle(0xA6538u + i * 4u);
    }
    /* Headlight spots on night courses: each pass projects them (0x1E7A8) for the next one to light the road with. */
    for (uint32_t a = 0xA70FCu; a <= 0xA7110u; a += 4) mix_word(a);
    psx_mod_write_word(CLOCK, rd32(s_prev, CLOCK)); /* the part of a step is added where the clock is used */
    s_clock_part = (int32_t)(rd32(s_cur, CLOCK) - rd32(s_prev, CLOCK)) * 128;
    mix_word(CAM_X); mix_word(CAM_Y); mix_word(CAM_Z);
    for (uint32_t i = 0; i < 3; i++) mix_angle(CAM_ANGLES + i * 2u);
    /* 0x2753C makes the view vector from these before every draw */
    mix_word(CAM_DISTANCE); mix_word(0xA665Cu); mix_word(0xA6670u); mix_word(0xA6688u);
    for (int i = 0; i < 8; i++) {
        mix_pos(CAR(i) + 20u, CAM_CUT);
        mix_angle(CAR(i) + 84u); mix_angle(CAR(i) + 86u);
        mix_angle(CAR(i) + 158u); mix_angle(CAR(i) + 166u); mix_angle(CAR(i) + 168u);
        mix_half(CAR(i) + 120u);                        /* height over the ground, for the shadow */
        mix_word(CAR(i) + 320u);                        /* steering */
        mix_word(CAR(i) + 388u); mix_half(CAR(i) + 406u); /* body tilt */
    }
}

static int driving(const uint8_t* m) { return !rd32(m, G_FRONT_END) && !rd32(m, G_TUNNEL) && !m[G_PAGE]; }

static void trace(const uint8_t* m) { /* test aid: one line per pass of the game, to compare on and off */
    if (!s_trace_file && !(s_trace_file = fopen(s_trace, "w"))) { s_trace[0] = 0; return; }
    fprintf(s_trace_file, "%u %u %u", rd32(m, 0xA692Cu), rd32(m, 0xA674Cu), rd32(m, G_VBLANKS));
    for (int i = 0; i < 8; i++) fprintf(s_trace_file, " %d,%d,%d,%d", rds32(m, CAR(i) + 20u), rds32(m, CAR(i) + 24u), rds32(m, CAR(i) + 28u), rd16(m, CAR(i) + 158u));
    fputc('\n', s_trace_file);
    fflush(s_trace_file);
}
uint32_t cb_wide_gpu_scale(void);   /* cb_widescreen.c */
uint32_t cb_detail_gpu_scale(void); /* cb_detail.c */
static uint32_t plain_gpu_scale(void) { /* without in-between pictures */
    const uint32_t w = cb_wide_gpu_scale(), d = cb_detail_gpu_scale(), v = cb_distance_gpu_scale(), m = w > d ? w : d;
    return m > v ? m : v;
}
static uint32_t smooth_gpu_scale(void) { const uint32_t v = cb_distance_gpu_scale(); return s_gpu_scale > v ? s_gpu_scale : v; }
static int loop_top(struct CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    uint8_t* m = memory_get_ram_ptr();
    if (!s_prev) return 0;
    s_passes++;
    { const uint32_t n = rd32(m, G_VBLANKS); s_pace[s_between][n < 4 ? n : 4]++; }
    if (s_between) { /* the in-between pass is over: back to the game's state */
        s_between = 0;
        const uint32_t n = rd32(m, G_VBLANKS);
        restore();
        psx_mod_write_word(G_VBLANKS, s_carry + n);
    } else if (s_armed && s_have_prev && driving(m)) {
        memcpy(s_cur, m, RAM_BYTES);
        if (camera_cut()) s_cuts++;
        else blend();
        s_carry = rd32(m, G_VBLANKS);
        psx_mod_write_word(G_VBLANKS, 0);
        s_between = 1;
        s_betweens++;
        psx_mod_set_guest_cycle_scale_gate(1);
        return 1; /* 0x2998C steps the fades: not in an in-between */
    }
    s_armed = 0;
    if (s_trace[0]) trace(m);
    memcpy(s_prev, m, RAM_BYTES);
    s_have_prev = s_on && driving(m);
    psx_mod_set_guest_cycle_scale_gate(s_have_prev || cb_distance_active()); /* a longer view needs the time too */
    psx_mod_set_gpu_time_scale(s_have_prev ? smooth_gpu_scale() : plain_gpu_scale());
    return 0;
}
static void swap(struct CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    const uint8_t* m = memory_get_ram_ptr();
    if (!s_between) s_armed = s_have_prev && driving(m) && rd32(m, G_WAIT) == 2u;
    s_short_wait = s_between || s_armed;
    /* The library's wait loops give up after a count of passes, which a faster CPU reaches before the vblank. */
    if (s_short_wait || cb_distance_active()) psx_mod_set_guest_cycle_scale_gate(0);
}
/* VSync(2) in the swap becomes VSync(0), the next vblank. The game's own variable stays 2, also in savestates. */
static int vsync(struct CPUState* cpu, uint32_t address) {
    (void)address;
    if (s_short_wait && (cpu->gpr[31] & 0x1FFFFFFFu) == SWAP_VSYNC_RA) {
        cpu->gpr[4] = 0;
        s_short_wait = 0;
    }
    return 0;
}
/* The HUD comes after the logic loop and shows the newer state: same counters, same blinking in both pictures. */
static void hud(struct CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    if (s_between) restore();
}
/* Calls an in-between pass leaves out: they reach hardware or step the game's flow. */
static int skip_between(struct CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    return s_between;
}
/* rand() is the BIOS's: an in-between pass draws its own numbers, so the game's sequence stays the same. */
static int rand_between(struct CPUState* cpu, uint32_t address) {
    (void)address;
    if (!s_between) return 0;
    s_rand = s_rand * 1103515245u + 12345u;
    cpu->gpr[2] = (s_rand >> 16) & 0x7FFFu;
    return 1;
}

/* Bobbing boats: sin((4 * car + clock) << 8), called from the car and wheel routines. */
static int bob(struct CPUState* cpu, uint32_t address) {
    (void)address;
    const uint32_t ra = cpu->gpr[31] & 0x1FFFFFFFu; /* return address */
    if (s_between && (ra == 0x1FE6Cu || ra == 0x1FEDCu || ra == 0x230ACu || ra == 0x23130u))
        cpu->gpr[4] += (uint32_t)s_clock_part;
    return 0;
}
/* Rippling courses: the register holds clock << 2 (1/256 turns) or clock << 6 (1/4096 turns). */
uint32_t cb_smooth_ripple(void) { return s_between ? (uint32_t)(s_clock_part >> 6) : 0; }
static void ripple_t0(struct CPUState* cpu, uint32_t a) { (void)a; if (s_between) cpu->gpr[8] += (uint32_t)(s_clock_part >> 6); }
static void ripple_a1(struct CPUState* cpu, uint32_t a) { (void)a; if (s_between) cpu->gpr[5] += (uint32_t)(s_clock_part >> 6); }
static void sway_s0(struct CPUState* cpu, uint32_t a) { (void)a; if (s_between) cpu->gpr[16] += (uint32_t)(s_clock_part >> 2); }

static void reset(void) { s_between = s_armed = s_have_prev = s_short_wait = 0; }
/* A state saved inside an in-between pass holds the blended scene: at most half a logic step older than the game's. */
static void restored(void) { reset(); }
static void apply(void) {
    char v[32];
    s_on = !(psx_mod_current_option_value("frame_rate", v, sizeof v) && !strcmp(v, "original"));
    const char* e = getenv("CB_60FPS");
    if (e && *e) s_on = *e != '0';
    if ((e = getenv("CB_GPU_SCALE")) && *e) s_gpu_scale = (uint32_t)atoi(e);
}
static void activate(void) {
    if (!s_prev) { s_prev = malloc(RAM_BYTES); s_cur = malloc(RAM_BYTES); }
    if (!s_prev || !s_cur) { free(s_prev); free(s_cur); s_prev = s_cur = NULL; }
    reset();
    apply();
    fprintf(stdout, "cb: smooth motion %s (cb.enhancement.smooth-motion 1.0)\n", s_on ? "60 fps" : "original 30 fps");
    fflush(stdout);
}
static int option_changed(const char* option_id, const char* value) {
    (void)option_id; (void)value;
    apply();
    return 1;
}
static int command(const char* args, char* reply, int cap) {
    if (args && !strcmp(args, "on")) s_on = 1;
    if (args && !strcmp(args, "off")) s_on = 0;
    if (args && !strncmp(args, "trace ", 6)) snprintf(s_trace, sizeof s_trace, "%s", args + 6);
    if (args && !strcmp(args, "pace")) memset(s_pace, 0, sizeof s_pace);
    return snprintf(reply, (size_t)cap, "{\"is_between\":%d,\"on\":%d,\"passes\":%llu,\"betweens\":%llu,\"cuts\":%llu,"
                    "\"game\":[%u,%u,%u,%u,%u],\"between\":[%u,%u,%u,%u,%u]}", s_between, s_on, (unsigned long long)s_passes,
                    (unsigned long long)s_betweens, (unsigned long long)s_cuts, s_pace[0][0], s_pace[0][1], s_pace[0][2],
                    s_pace[0][3], s_pace[0][4], s_pace[1][0], s_pace[1][1], s_pace[1][2], s_pace[1][3], s_pace[1][4]);
}

PSX_MOD_CONSTRUCTOR(cb_register_smooth) {
    static const uint32_t SKIP[] = {0x29B54u, 0x2A550u, 0x4E980u, 0x717F4u, 0x45328u, 0x30614u};
    (void)psx_mod_register_command("cb_smooth", command);
    (void)psx_mod_register_activation_plugin(ID, activate);
    (void)psx_mod_register_option_changed_plugin(ID, option_changed);
    (void)psx_mod_register_savestate_plugin(ID, restored);
    (void)psx_mod_register_function_filter_plugin(ID, LOOP_TOP, loop_top);
    (void)psx_mod_register_function_entry_plugin(ID, SWAP, swap);
    (void)psx_mod_register_function_entry_plugin(ID, HUD, hud);
    (void)psx_mod_register_function_filter_plugin(ID, VSYNC, vsync);
    (void)psx_mod_register_function_filter_plugin(ID, 0x751E8u, rand_between);
    (void)psx_mod_register_function_filter_plugin(ID, 0x80398u, bob);
    (void)psx_mod_register_instruction_plugin(ID, 0x1AB40u, 0x3C050001u, ripple_t0);
    (void)psx_mod_register_instruction_plugin(ID, 0x1BC24u, 0x3C060001u, ripple_t0);
    (void)psx_mod_register_instruction_plugin(ID, 0x1C848u, 0x3C080001u, ripple_a1);
    (void)psx_mod_register_instruction_plugin(ID, 0x21F94u, 0x32100FFFu, sway_s0);
    for (size_t i = 0; i < sizeof SKIP / sizeof SKIP[0]; i++)
        (void)psx_mod_register_function_filter_plugin(ID, SKIP[i], skip_between);
}
