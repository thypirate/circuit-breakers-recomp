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
 * Calls that reach hardware (music, sounds, pads, the loader) are skipped in the in-between pass.
 * Races, the car room, course select and the tunnel get in-betweens. Pages (pause, result, options) do not: the game
 * stands still behind them, and their code reaches the memory card and the drive.
 * Two passes in two vblanks need more CPU time than the console had, so [timing] guest_cycle_scale is opened while
 * in-betweens run, and only then. CB_60FPS=0/1 overrides the launcher for a test run. Debug: mod_cmd cb_smooth.
 * Addresses: SLUS-00697, observed 2026-12-20; scratchpad.md "Phase 3.1" and "Phase 3.7" (local). */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cb_distance.h"
#include "cb_env.h"
#include "cb_ram.h"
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
#define G_BUFFER 0xA6E1Cu      /* number of the draw buffer, 0 or 1 */
#define G_MENU 0xA64A8u        /* front end: 0 = car room, 2 = course select */
#define G_LEAVE 0xA716Cu       /* passes until the main loop is left, 0 = stay */

static int s_on = 1;
static int s_between;          /* this pass of the loop is an in-between pass */
static int s_armed;            /* the last swap went at one vblank, an in-between pass may follow */
static int s_have_prev;
static uint32_t s_carry;       /* vblanks of the game's own pass, given back after the in-between */
static int s_short_wait;       /* this swap goes at the next vblank */
static uint32_t s_parity;      /* draw buffer this pass would use without in-betweens */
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
    {0x000A60B0u, 0x000A74A0u}, {0x000A7524u, 0x000A788Cu}, /* globals; controller data lies between the two */
    {0x000BE120u, 0x000BF120u}, /* messages on the screen; their count is a global */
    {0x000BF2C4u, 0x000BF5B4u}, /* sprites to give back at the next pass */
    {0x000BF5B4u, 0x000BF734u}, /* rain and snow: positions */
    {0x00100000u, 0x001D1720u}, /* course: animated models, and the grid the draw code marks visited cells in */
    {0x001D1724u, 0x001D1924u}, {0x001D1948u, 0x001D4548u}, {0x001D800Cu, 0x001D8D78u},
    {0x001D8DA0u, 0x001D91A0u}, {0x001D91ECu, 0x001D96ECu},
    {0x001F0200u, 0x001F1000u}, /* sprites of the HUD and the messages */
    {0x001F75C0u, 0x001F8640u}, /* car records */
};
#define COURSE_LO 0x100000u
#define COURSE_HI 0x1D91A0u
static const uint32_t KEEP[] = { /* words inside those ranges that belong to the swap or to interrupt handlers */
    G_BUFFER,
    0xA6880u, 0xA71BCu, G_VBLANKS, /* vblank counts of the swap */
    0xA6984u, /* packet pointer */
    0xA6E58u, 0xA7228u, /* last CD command, "track ended": set by the CD callbacks */
    0xA6288u, 0xA6474u, 0xA7168u, /* library data between the globals */
};
static int kept(uint32_t a) {
    for (size_t i = 0; i < sizeof KEEP / sizeof KEEP[0]; i++) if (KEEP[i] == a) return 1;
    return 0;
}
/* Messages written for the next 0x45CC0: the list and its count, the sprites they use, and the sprites to give back. */
static int message_list(uint32_t a) {
    return (a >= 0xBE120u && a < 0xBF120u) || a == 0xA725Cu || (a >= 0x1F0200u && a < 0x1F1000u) ||
           (a >= 0xBF2C4u && a < 0xBF5B4u) || a == 0xA6C4Cu;
}
static void restore(int keep_messages) {
    const uint8_t* m = memory_get_ram_ptr();
    /* The second draw buffer reaches into the course range. It holds the picture being drawn: leave it alone. */
    const uint32_t packets = rd32(m, G_PACKETS);
    const int tunnel = rd32(s_cur, G_TUNNEL) != 0;
    for (size_t r = 0; r < sizeof RESTORE / sizeof RESTORE[0]; r++) {
        /* The tunnel loads the next course behind the picture: what the drive has written meanwhile must stay. */
        if (tunnel && RESTORE[r].lo >= COURSE_LO && RESTORE[r].lo < COURSE_HI) continue;
        for (uint32_t a = RESTORE[r].lo; a < RESTORE[r].hi; a += 4)
            if (rd32(m, a) != rd32(s_cur, a) && a - packets >= PACKET_BYTES && !kept(a) && !(keep_messages && message_list(a)))
                psx_mod_write_word(a, rd32(s_cur, a));
    }
}

static int driving(const uint8_t* m) { return !rd32(m, G_FRONT_END) && !rd32(m, G_TUNNEL) && !m[G_PAGE]; }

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
#define TURN 0xA64F0u          /* course select: steps left of a turn of the ring, 0 = still */
#define SLIDE 0xA6740u         /* ... of the texts sliding in, 0-16 */
#define SCROLL_WIDE 0xA6B30u   /* ... of the scrolling texts */
#define SCROLL 0xA687Cu
#define RING_UP 0xA6BCAu       /* s16: the ring's height while it changes over */
#define CLOCK 0xA692Cu         /* logic steps since the start: drives bobbing, rippling water and lights */
#define PARTICLES 0x1D91ECu    /* 64 x {s32 x, y, z, -, s16 age, u8 type (0 = free), u8 angle}; a draw ages them */
#define PARTICLE_FAR (64 << 12)
#define RAIN 0xBF5B4u          /* rain and snow: 32 x s16 x, then y, then height */
#define RAIN_SPEED 0x1D1724u   /* 4 x 32 x s16 */
#define RAIN_FLAG 0x1D4508u    /* 32 x u8 */
#define RAIN_FAR 96
#define OBJECTS 15u            /* movable objects of a course: model, state, position and angles in arrays */
#define OBJ_MODEL 0xA70B8u
#define PRESSES 0xA67D8u       /* 8 x u16: buttons that went down, one word per pad */
#define TURN_HEIGHTS 0xA786Cu  /* car room: 8 x s32, the heights of the turning cars; a draw moves them */
#define TUNNEL_PIECE 0xA6DE4u  /* tunnel: pieces passed; the car is put back by one piece length at each */
#define TUNNEL_LENGTH (512 << 12)

/* The tunnel repeats: the car goes back by one piece and the count goes up. Undo it in the older state. */
static void tunnel_unwrap(void) {
    static const uint32_t Y[] = {CAM_Y, CAR(0) + 24u, CAR(0) + 56u};
    if (!rd32(s_cur, G_TUNNEL) || rd32(s_cur, TUNNEL_PIECE) != rd32(s_prev, TUNNEL_PIECE) + 1u) return;
    for (size_t i = 0; i < sizeof Y / sizeof Y[0]; i++) {
        const int32_t y = rds32(s_prev, Y[i]) + TUNNEL_LENGTH;
        memcpy(s_prev + Y[i], &y, 4);
    }
}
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
    if (!rd32(s_cur, G_TUNNEL)) blend_rain(); /* its tables lie where the tunnel loads the next course */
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
    mix_word(SLIDE); /* course select: also the lights and the size of the discs */
    for (int i = 0; i < 8; i++) {
        mix_pos(CAR(i) + 20u, CAM_CUT);
        mix_angle(CAR(i) + 84u); mix_angle(CAR(i) + 86u);
        mix_angle(CAR(i) + 158u); mix_angle(CAR(i) + 166u); mix_angle(CAR(i) + 168u);
        mix_half(CAR(i) + 120u);                        /* height over the ground, for the shadow */
        mix_word(CAR(i) + 320u);                        /* steering */
        mix_word(CAR(i) + 388u); mix_half(CAR(i) + 406u); /* body tilt */
        mix_word(TURN_HEIGHTS + (uint32_t)i * 4u);
    }
}

/* Pages (pause, result, options) stop the logic loop, so nothing moves behind them. */
static int scene(const uint8_t* m) { return !m[G_PAGE]; }
static int same_scene(void) {
    static const uint32_t G[] = {G_FRONT_END, G_TUNNEL, G_MENU};
    for (size_t i = 0; i < sizeof G / sizeof G[0]; i++) if (rd32(s_prev, G[i]) != rd32(s_cur, G[i])) return 0;
    return s_prev[G_PAGE] == s_cur[G_PAGE];
}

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
        restore(0);
        psx_mod_write_word(G_VBLANKS, s_carry + n);
    } else if (s_armed && s_have_prev && scene(m)) {
        memcpy(s_cur, m, RAM_BYTES);
        tunnel_unwrap();
        if (!same_scene() || camera_cut()) s_cuts++;
        else blend();
        psx_mod_write_word(G_LEAVE, 0);                   /* only the game's own pass counts down */
        for (uint32_t i = 0; i < 16u; i += 4) psx_mod_write_word(PRESSES + i, 0); /* a press counts once */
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
    s_parity = s_have_prev ? s_parity ^ 1u : rd32(m, G_BUFFER);
    s_have_prev = s_on && scene(m) && rd32(m, G_LEAVE) != 1u; /* 1: this pass leaves the loop, for loading */
    psx_mod_set_guest_cycle_scale_gate(s_have_prev || cb_distance_active()); /* a longer view needs the time too */
    psx_mod_set_gpu_time_scale(s_have_prev ? smooth_gpu_scale() : plain_gpu_scale());
    return 0;
}
static void swap(struct CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    const uint8_t* m = memory_get_ram_ptr();
    if (!s_between) s_armed = s_have_prev && scene(m) && rd32(m, G_WAIT) == 2u;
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
/* The HUD comes after the logic loop and shows the newer state: same counters, same blinking in both pictures.
 * The front end writes its texts anew for every picture, some of them before this point: those stay. */
static void hud(struct CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    if (!s_between) return;
    restore(!driving(s_cur));
    if (!rd32(s_cur, G_FRONT_END)) return;
    /* Course select: the draw code steps these itself, by 2, 4 and 2 for each picture. Show half a step. */
    int32_t slide = rds32(s_cur, SLIDE), wide = rds32(s_cur, SCROLL_WIDE), scroll = rds32(s_cur, SCROLL);
    if (rd32(s_cur, TURN)) { if (slide > 0) slide++; }
    else if (slide == 16) { if (wide >= 2) wide -= 2; if (scroll >= 1) scroll--; }
    else if (slide > 0) slide--;
    psx_mod_write_word(SLIDE, (uint32_t)slide);
    psx_mod_write_word(SCROLL_WIDE, (uint32_t)wide);
    psx_mod_write_word(SCROLL, (uint32_t)scroll);
}
/* Calls an in-between pass leaves out: they reach hardware or step the game's flow. */
static int skip_between(struct CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    return s_between;
}
/* A race keeps its messages in a list for many pictures. The front end writes them for each picture. */
static int message_between(struct CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    return s_between && driving(s_cur);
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
int cb_smooth_between(void) { return s_between; }
/* Rippling courses: the register holds clock << 2 (1/256 turns) or clock << 6 (1/4096 turns). */
uint32_t cb_smooth_ripple(void) { return s_between ? (uint32_t)(s_clock_part >> 6) : 0; }
static void ripple_t0(struct CPUState* cpu, uint32_t a) { (void)a; if (s_between) cpu->gpr[8] += (uint32_t)(s_clock_part >> 6); }
static void ripple_a1(struct CPUState* cpu, uint32_t a) { (void)a; if (s_between) cpu->gpr[5] += (uint32_t)(s_clock_part >> 6); }
static void sway_s0(struct CPUState* cpu, uint32_t a) { (void)a; if (s_between) cpu->gpr[16] += (uint32_t)(s_clock_part >> 2); }

/* The turning cars of the car room: the register holds clock << 3 (1/4096 turns). cb_detail.c turns their wheels too. */
int32_t cb_smooth_turn_part(void) { return s_between ? s_clock_part >> 5 : 0; }
static void turn_v0(struct CPUState* cpu, uint32_t a) { (void)a; cpu->gpr[2] += (uint32_t)cb_smooth_turn_part(); }

/* Spinning wheels: each car draw scrambles the wheel angle of its model (+88) by the speed, so a wheel never turns smoothly
 * and the angle jumps with every picture. An in-between picture would scramble it once more, to an angle the game never
 * shows, and the wheels change shape 60 times a second. Cars of one type share the model, and each car steps it, so each
 * car keeps the angle it was drawn with in the game's last picture. */
#define G_MODELS 0xA6A8Cu
#define MODEL_SPIN 88u
static struct { uint64_t pass; uint32_t spin; } s_spin[8];
static void spin(struct CPUState* cpu, uint32_t a) { /* 0x1F798: the angle is stepped; $s5 = car, $s4 = car type */
    (void)a;
    const uint32_t car = cpu->gpr[21], model = psx_mod_read_word(G_MODELS + cpu->gpr[20] * 4u) + MODEL_SPIN;
    if (car >= 8u) return;
    if (!s_between) { s_spin[car].pass = s_passes; s_spin[car].spin = psx_mod_read_word(model); }
    else if (s_spin[car].pass + 1u == s_passes) psx_mod_write_word(model, s_spin[car].spin);
}
/* Steering: the car draw also turns the front wheels (+320) by 60 toward the stick (+316: -56, 0, 56), at most 360
 * (0x1F798-0x1F840). Blended halfway and then stepped once more, an in-between would turn them too far. After the step
 * it takes the middle of what the game draws in the picture before and in the next. */
#define STEER 320u
#define STEER_INPUT 316u
static int32_t steer_step(const uint8_t* m, uint32_t car) { /* the draw's step, on a kept state */
    int32_t v = rds32(m, car + STEER);
    const int32_t in = rds32(m, car + STEER_INPUT);
    if (in == 56) v += 60;
    if (in == -56) v -= 60;
    if (in == 0) {
        if (v > 0) v -= 60;
        if (v < 0) v += 60;
    }
    return v > 360 ? 360 : v < -360 ? -360 : v;
}
static void steer(struct CPUState* cpu, uint32_t a) { /* 0x1F844: the step is done; $s2 = car record */
    (void)a;
    if (!s_between) return;
    const uint32_t car = cpu->gpr[18] & 0x1FFFFFu;
    if (car < CAR(0) || car >= CAR(8)) return;
    psx_mod_write_word(car + STEER, (uint32_t)mix(steer_step(s_prev, car), steer_step(s_cur, car)));
}
/* Course select: the ring of discs turns by a table, and the middle course changes on the way. The angle of a disc is
 * s2 + 512 * (course - s1), so this is what moves evenly: half of it back toward the picture before. */
static void ring(struct CPUState* cpu, uint32_t a) {
    (void)a;
    static int32_t last, last_up;
    const uint8_t* m = memory_get_ram_ptr();
    const int32_t now = (int32_t)cpu->gpr[18] - 512 * (int32_t)cpu->gpr[17], up = rd16(m, RING_UP);
    if (!s_between) { last = now; last_up = up; return; }
    const int32_t d = last - now, u = last_up - up;
    if (d > -256 && d < 256) { cpu->gpr[18] += (uint32_t)(d / 2); cpu->gpr[4] += (uint32_t)(d / 2); }
    if (u > -256 && u < 256) psx_mod_write_half(RING_UP, (uint16_t)(up + u / 2));
}

/* Every second picture of the game steps moving textures, two sound fades and a sound pattern: the game asks for the
 * number of the draw buffer. With in-betweens the game's own pictures all use the same buffer, so count them instead. */
static void parity_v0(struct CPUState* cpu, uint32_t a) { (void)a; if (s_have_prev) cpu->gpr[2] = s_parity; }
static void parity_v1(struct CPUState* cpu, uint32_t a) { (void)a; if (s_have_prev) cpu->gpr[3] = s_parity; }

static void reset(void) { s_between = s_armed = s_have_prev = s_short_wait = 0; }
/* A state saved inside an in-between pass holds the blended scene: at most half a logic step older than the game's. */
static void restored(void) { reset(); }
static void apply(void) {
    static int warned;
    char v[32];
    s_on = !(psx_mod_current_option_value("frame_rate", v, sizeof v) && !strcmp(v, "original"));
    const char* e = getenv("CB_60FPS");
    if (e && *e) s_on = *e != '0';
    (void)cb_env_uint("CB_GPU_SCALE", 1, 64, &s_gpu_scale, &warned); /* the range of psx_mod_set_gpu_time_scale */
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
    return snprintf(reply, (size_t)cap, "{\"is_between\":%d,\"on\":%d,\"gpu_scale\":%u,\"passes\":%llu,\"betweens\":%llu,\"cuts\":%llu,"
                    "\"game\":[%u,%u,%u,%u,%u],\"between\":[%u,%u,%u,%u,%u]}", s_between, s_on, s_gpu_scale, (unsigned long long)s_passes,
                    (unsigned long long)s_betweens, (unsigned long long)s_cuts, s_pace[0][0], s_pace[0][1], s_pace[0][2],
                    s_pace[0][3], s_pace[0][4], s_pace[1][0], s_pace[1][1], s_pace[1][2], s_pace[1][3], s_pace[1][4]);
}

PSX_MOD_CONSTRUCTOR(cb_register_smooth) {
    static const uint32_t SKIP[] = {0x29B54u, 0x2A550u, 0x4E980u, 0x717F4u, 0x30614u, 0x28624u};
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
    (void)psx_mod_register_function_filter_plugin(ID, 0x45328u, message_between);
    (void)psx_mod_register_instruction_plugin(ID, 0x1AB40u, 0x3C050001u, ripple_t0);
    (void)psx_mod_register_instruction_plugin(ID, 0x1BC24u, 0x3C060001u, ripple_t0);
    (void)psx_mod_register_instruction_plugin(ID, 0x1C848u, 0x3C080001u, ripple_a1);
    (void)psx_mod_register_instruction_plugin(ID, 0x21F94u, 0x32100FFFu, sway_s0);
    (void)psx_mod_register_instruction_plugin(ID, 0x6BAE8u, 0x30420FFFu, turn_v0);
    (void)psx_mod_register_instruction_plugin(ID, 0x5CEA8u, 0x34050001u, ring);
    (void)psx_mod_register_instruction_plugin(ID, 0x30740u, 0x14400008u, parity_v0); /* moving textures */
    (void)psx_mod_register_instruction_plugin(ID, 0x71DF0u, 0x00431021u, parity_v1);
    (void)psx_mod_register_instruction_plugin(ID, 0x7466Cu, 0x1040001Bu, parity_v0);
    (void)psx_mod_register_instruction_plugin(ID, 0x746C4u, 0x10400005u, parity_v0);
    (void)psx_mod_register_instruction_plugin(ID, 0x1F760u, 0x000310C0u, parity_v1); /* spinning wheels */
    (void)psx_mod_register_instruction_plugin(ID, 0x1F798u, 0x8E43013Cu, spin);
    (void)psx_mod_register_instruction_plugin(ID, 0x1F844u, 0x34020400u, steer);
    for (size_t i = 0; i < sizeof SKIP / sizeof SKIP[0]; i++)
        (void)psx_mod_register_function_filter_plugin(ID, SKIP[i], skip_between);
}
