/* Circuit Breakers: rain and snow in the widescreen side areas (part of cb.enhancement.widescreen).
 *
 * The game has 32 drops or flakes (0x69398). One that leaves the 512 wide screen is put back at a random place in front
 * of the camera at once, so the added sides of a wide picture stayed dry. Widening that test would spread the same 32
 * over more picture, thin the middle out, and use other random numbers than the original.
 * So the game's 32 stay as they are. One that leaves at a side is taken over here: it goes on falling through the added
 * side until it leaves the wide picture, drawn with the same packet and the same streak from its last place. The game
 * drops new ones evenly over a box wider than the screen, also into the sides, so the sides fill as the middle does.
 * Drawing only: nothing here reads or changes game data apart from the draw list. At 4:3 nothing is taken over.
 * Addresses: SLUS-00697, observed 2026-12-20; scratchpad.md "Phase 3.7" (local). */
#include <stdio.h>
#include <string.h>

#include "cpu_state.h"
#include "mod_plugins.h"

#define ID "cb.widescreen"
#define RTPS 0x180001u

uint8_t* memory_get_ram_ptr(void);
void psx_hle_gte_execute(struct CPUState* cpu, uint32_t command);
uint32_t cb_packet_room(void); /* cb_distance.c */
int cb_smooth_between(void); /* cb_smooth.c: this picture is an in-between */

#define G_PAGE 0xA6674u        /* u8: pause and other pages, the weather stands still */
#define G_CLOCK 0xA692Cu
#define PLACE 0xBF5B4u         /* 32 x s16 x, then y, then height */
#define CORNER 0x1D1724u       /* 32 x s16: upper corners of the last picture: left x, right x (each 64 bytes), left y, right y */
#define FRESH 0x1D4508u        /* 32 x u8: no streak yet */
#define PACKET 52u
#define SPARE 64

typedef struct { int16_t at[3], was[3], corner[4], old_corner[4]; uint8_t used, fresh, taken; } Drop; /* taken: in this pass */
static Drop s_drop[SPARE];
static uint32_t s_clock, s_most;

static int margin(void) { const int m = (int)psx_mod_widescreen_x_margin(); return m > 0 ? m : 0; }
static int16_t r16(uint32_t a) { return (int16_t)psx_mod_read_half(a); }

/* 0x696F4, start of the code that puts drop $s3 somewhere new. The GTE still holds where it is on the screen now. */
static void drop_leaves(struct CPUState* cpu, uint32_t address) {
    (void)address;
    const int m = margin();
    const uint32_t i = cpu->gpr[19] & 31u;
    const int x = (int16_t)cpu->gte_data[14], depth = (int)cpu->gte_data[19] >> 2, last = r16(CORNER + i * 2u);
    if (!m || cb_smooth_between()) return;
    if (last >= -16 && last < 525) return; /* it left for another reason: too low, too near or too far */
    if (last < -16 - m || last >= 525 + m || x < -16 - m || x >= 525 + m) return;
    if (depth < 40 || depth >= 513 || r16(PLACE + 256u + i * 2u) < (int32_t)cpu->gpr[21]) return;
    for (int k = 0; k < SPARE; k++) {
        Drop* d = &s_drop[k];
        if (d->used) continue;
        for (uint32_t j = 0; j < 3u; j++) d->at[j] = d->was[j] = r16(PLACE + j * 128u + i * 2u);
        for (uint32_t j = 0; j < 4u; j++) d->corner[j] = d->old_corner[j] = r16(CORNER + j * 64u + i * 2u);
        d->used = d->taken = 1; /* the game has already let it fall for this pass */
        d->fresh = psx_mod_read_byte(FRESH + i);
        return;
    }
}

static void put16(uint32_t a, int v) { psx_mod_write_half(a, (uint16_t)v); }

/* Draws one drop as the game does. 0 = it has left the picture. */
static int draw(struct CPUState* cpu, Drop* d, const int16_t at[3], int between, int length) {
    const uint32_t sp = cpu->gpr[29], p = cpu->gpr[16];
    const int m = margin();
    const uint16_t vx = (uint16_t)(psx_mod_read_half(sp + 50u) - at[1]), vy = (uint16_t)(psx_mod_read_half(sp + 52u) - at[2]);
    cpu->gte_data[0] = vx | (uint32_t)vy << 16;
    cpu->gte_data[1] = (uint32_t)(int32_t)(int16_t)(psx_mod_read_half(sp + 48u) - at[0]);
    psx_hle_gte_execute(cpu, RTPS);
    const int x = (int16_t)cpu->gte_data[14], y = (int16_t)(cpu->gte_data[14] >> 16), depth = (int)cpu->gte_data[19] >> 2;
    if (depth < 41 || depth >= 513 || at[2] < (int32_t)cpu->gpr[21] || d->corner[0] < -16 - m || d->corner[0] >= 525 + m) return 0;
    const int w = length / depth, h = 768 / depth;
    const int16_t now[4] = {(int16_t)(x - w), (int16_t)x, (int16_t)(y - h), (int16_t)(y - h)};
    int16_t top[4];
    memcpy(top, d->fresh ? now : between ? d->old_corner : d->corner, sizeof top);
    if (!between) {
        memcpy(d->old_corner, top, sizeof top);
        memcpy(d->corner, now, sizeof now);
        d->fresh = 0;
    }
    psx_mod_write_word(p + 4u, 0x3E201E1Cu); psx_mod_write_word(p + 16u, 0x3E201E1Cu);
    psx_mod_write_word(p + 28u, 0x3E807870u); psx_mod_write_word(p + 40u, 0x3E807870u);
    psx_mod_write_word(p + 12u, 0x78F98A1Au); psx_mod_write_word(p + 24u, 0x00298A23u);
    put16(p + 36u, -28646); put16(p + 48u, -28637);
    put16(p + 8u, top[0]); put16(p + 10u, top[2]); put16(p + 20u, top[1]); put16(p + 22u, top[3]);
    put16(p + 32u, x - w); put16(p + 34u, y); put16(p + 44u, x); put16(p + 46u, y);
    const uint32_t slot = psx_mod_read_word(sp + 64u) + (uint32_t)depth * 4u;
    psx_mod_write_word(p, psx_mod_read_word(slot) | 0x0C000000u);
    psx_mod_write_word(slot, p);
    cpu->gpr[16] = p + PACKET;
    return 1;
}

/* 0x69A68, after the game's own 32: $s0 = next packet. */
static void side_drops(struct CPUState* cpu, uint32_t address) {
    (void)address;
    const uint8_t* ram = memory_get_ram_ptr();
    const uint32_t sp = cpu->gpr[29], clock = psx_mod_read_word(G_CLOCK);
    const int between = cb_smooth_between(), still = ram[G_PAGE] != 0;
    const int step = (int)psx_mod_read_word(sp + 72u), length = (int)psx_mod_read_word(sp + 80u);
    if (!between) {
        if (!margin() || clock - s_clock > 8u) memset(s_drop, 0, sizeof s_drop); /* another race or a loaded state */
        s_clock = clock;
    }
    uint32_t n = 0;
    for (int k = 0; k < SPARE; k++) {
        Drop* d = &s_drop[k];
        if (!d->used) continue;
        if (cb_packet_room() < 2u * PACKET) { d->used = 0; continue; }
        n++;
        if (between) { /* halfway between the place it was drawn at and its next one */
            int16_t mid[3];
            for (int j = 0; j < 3; j++) mid[j] = (int16_t)(d->was[j] + (int16_t)(d->at[j] - d->was[j]) / 2);
            (void)draw(cpu, d, mid, 1, length);
            continue;
        }
        if (!d->taken && d->corner[2] < -16) { /* still above the picture: the game lets it fall faster */
            d->at[2] = (int16_t)(d->at[2] - (d->corner[2] < -32 ? 32 : 8));
            d->fresh = 1;
        }
        d->taken = 0;
        if (!draw(cpu, d, d->at, 0, length)) { d->used = 0; continue; }
        memcpy(d->was, d->at, sizeof d->was);
        if (!still) d->at[2] = (int16_t)(d->at[2] - step);
    }
    if (n > s_most) s_most = n;
}

static int command(const char* args, char* reply, int cap) { /* test aid: the most in use so far, and where they are */
    int r = snprintf(reply, (size_t)cap, "{\"most\":%u,\"x\":[", s_most), n = 0;
    (void)args;
    for (int k = 0; k < SPARE && r < cap - 12; k++)
        if (s_drop[k].used) r += snprintf(reply + r, (size_t)(cap - r), "%s%d", n++ ? "," : "", s_drop[k].corner[0]);
    return r + snprintf(reply + r, (size_t)(cap - r), "]}");
}
static void restored(void) { memset(s_drop, 0, sizeof s_drop); }

PSX_MOD_CONSTRUCTOR(cb_register_weather) {
    (void)psx_mod_register_command("cb_weather", command);
    (void)psx_mod_register_savestate_plugin(ID, restored);
    (void)psx_mod_register_instruction_plugin(ID, 0x696F4u, 0x305100FFu, drop_leaves);
    (void)psx_mod_register_instruction_plugin(ID, 0x69A68u, 0x3C01000Au, side_drops);
}
