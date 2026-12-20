/* Circuit Breakers: native drawing of the course pieces.
 *
 * At 60 pictures a second, wide and with a longer view, the routine that draws one piece of the course (0x1A15C, with
 * 0x1B2A0 for pieces of 75 or more points and 0x1C39C for far ones) took a third of the host's time. This is the same
 * work in C: light and project every point with the GTE code of the framework, leave out faces that point away, write
 * the same packets and link them at the same places. PGXP's exact points go along with the packets.
 * Only while the CPU time scale is open (60 fps or a longer view): without those the game's own code and its timing
 * stay. 0 from the filter runs the original.
 *
 * Piece: +82 number of faces, +84 mesh. Mesh: number of points, then 20 bytes a point (position, normal, colour), then
 * the faces: +0 shape (1, 3 = triangle, 5, 7 = quad; 3 and 7 with a colour per point), +2 two-sided, +4 the points,
 * +24 near texture, from +34 (shape below 4) or +36 a smaller far one.
 *
 * Which pieces are drawn: the game spreads from the camera's own cell of the course grid to its neighbours (0x325AC). It
 * checks the neighbours against the grid, but not the first cell. With the camera above the top layer it read behind the
 * grid, drew rubbish with it, and wrote over its own code. Here the first cell is the nearest one inside the grid.
 * Wheels, car bodies and shadows look up cells too, and reach below the bottom layer or above the top one now and then.
 * What lies there in memory can look like a piece of the course. Here a cell outside the grid is an empty one. */
#include <stdlib.h>
#include <string.h>

#include "cb_distance.h"
#include "cpu_state.h"
#include "mod_plugins.h"
#include "pgxp.h"

uint8_t* memory_get_ram_ptr(void);
void psx_hle_gte_execute(struct CPUState* cpu, uint32_t command);

#define ID "cb.distance"
#define DRAW_PIECE 0x1A15Cu
#define SCRATCH 0x1F800000u   /* the piece's place: three halfwords */
#define SCRATCH_POINTS 0x1F800080u
#define G_PACKET 0xA6984u
#define G_DEPTH 0xA7224u      /* the piece's own depth / 4 */
#define G_FADE 0xA6A54u       /* depth / 4 where the fade starts */
#define G_FAR 0xA6FD4u        /* depth / 4 where the far drawing starts */
#define G_CAMERA 0xA6904u
#define G_SPECIAL 0xA6D8Cu    /* 1: another routine (0x1D1B0) draws */
#define G_WATER 0xA6D34u      /* 2: under water, points ripple */
#define G_CLOCK 0xA692Cu
#define G_CAMERA_X 0xA668Cu   /* 12 fraction bits; a cell is 512 wide */
#define G_CAMERA_Y 0xA669Cu
#define G_CAMERA_Z 0xA66A0u
#define G_START_X 0xA7020u    /* added to the camera's place: the grid's corner */
#define G_START_Y 0xA7308u
#define G_CELLS 0xA66D0u      /* address of the grid, 4 bytes a cell: piece, turn, mark */
#define G_GRID 0xA6C48u       /* address of the grid's size: columns, rows, layers */
#define POINTS 256u
#define RTPS 0x180001u
#define RTPT 0x280030u
#define NCCS 0x108041Bu
#define NCDS 0xE80413u

#ifndef PUT /* the check build keeps the writes apart */
#define PUT(a, v) psx_mod_write_word(a, v)
#define PUT_TEXTURE(a, v, k) psx_mod_write_word(a, v)
#define PUT_TAG(p, e, len) (psx_mod_write_word(p, psx_mod_read_word(e) | (len) << 24), psx_mod_write_word(e, p))
#define PUBLISH(at, exact, n) (void)pgxp_native_publish_words(at, exact, n)
#define DONE(p) (psx_mod_write_word(G_PACKET, p), 1)
#endif

static int s_on = 1;
static uint32_t s_xy[POINTS], s_z[POINTS], s_rgb[POINTS];
static PGXPNativeWord s_exact[POINTS];

static const uint8_t* s_ram;
static uint32_t w32(uint32_t a) { uint32_t v; memcpy(&v, s_ram + a, 4); return v; }
static uint32_t u16(uint32_t a) { uint16_t v; memcpy(&v, s_ram + a, 2); return v; }

/* The game's test: the sign of the area in whole pixels. With precise culling it is the sign of the exact area. */
static int64_t area(uint32_t a, uint32_t b, uint32_t c) {
    const uint32_t i[3] = {a, b, c};
    int64_t x[3], y[3];
    int exact = pgxp_culling();
    for (int k = 0; k < 3 && exact; k++) {
        const PGXPWordShadow* w = &s_exact[i[k]].word;
        const int32_t dx = (w->x16 >> 16) - (int16_t)s_xy[i[k]], dy = (w->y16 >> 16) - (int16_t)(s_xy[i[k]] >> 16);
        exact = w->valid && (w->flags & PGXP_F_VXY) == PGXP_F_VXY && dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1;
        x[k] = w->x16;
        y[k] = w->y16;
    }
    if (exact) {
        const int64_t r = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
        if (r) return r;
    }
    for (int k = 0; k < 3; k++) { x[k] = (int16_t)s_xy[i[k]]; y[k] = (int16_t)(s_xy[i[k]] >> 16); }
    return (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
}
static void keep(const struct CPUState* cpu, uint32_t i, uint32_t reg, uint32_t ripple, uint32_t time) {
    uint32_t at = SCRATCH_POINTS + i * 4u;
    s_xy[i] = cpu->gte_data[reg];
    psx_mod_write_word(at, s_xy[i]);
    pgxp_store_gte_reg(at, (uint8_t)reg);
    if (ripple) { cb_ripple(at, time); s_xy[i] = psx_mod_read_word(at); }
    if (!pgxp_native_capture_words(&at, &s_xy[i], &s_exact[i], 1)) s_exact[i].word.valid = 0;
    s_exact[i].word.flags &= (uint16_t)~PGXP_F_PLACED; /* the pixel agrees, so it is an ordinary point */
}
static void points(struct CPUState* cpu, uint32_t mesh, uint32_t n, uint32_t turn, int far) {
    static const uint32_t LIGHT[4] = {64u, 120u, 152u, 184u}; /* the light's direction, turned the other way round */
    const uint32_t px = psx_mod_read_half(SCRATCH), py = psx_mod_read_half(SCRATCH + 2u), pz = psx_mod_read_half(SCRATCH + 4u);
    const uint32_t light = (w32(G_CAMERA) & 0x1FFFFFu) + LIGHT[turn], water = w32(G_WATER) == 2u;
    const uint32_t time = water ? (w32(G_CLOCK) << 2) + cb_smooth_ripple() : 0;
    uint32_t* d = cpu->gte_data;
    for (uint32_t i = 0; i < 5u; i++) gte_write_ctrl(cpu, (uint8_t)(8u + i), w32(light + i * 4u));
    for (uint32_t i = 0; i < n;) {
        const uint32_t batch = !far && n - i >= 3u ? 3u : 1u;
        for (uint32_t k = 0; k < batch; k++) {
            const uint32_t v = mesh + 4u + (i + k) * 20u, x = u16(v), z = u16(v + 4u);
            if (!far) {
                d[0] = w32(v + 8u); d[1] = w32(v + 12u); d[6] = w32(v + 16u);
                psx_hle_gte_execute(cpu, NCCS);
                s_rgb[i + k] = d[22];
            }
            /* turn bit 1: x the other way round; 1 and 3: z the other way round */
            s_z[i + k] = ((turn & 2u ? px - x : px + x) & 0xFFFFu) | (py + u16(v + 2u)) << 16;
            s_xy[i + k] = (turn & 1u ? pz - z : pz + z) & 0xFFFFu;
        }
        for (uint32_t k = 0; k < batch; k++) { d[k * 2u] = s_z[i + k]; d[k * 2u + 1u] = s_xy[i + k]; }
        psx_hle_gte_execute(cpu, batch == 3u ? RTPT : RTPS);
        for (uint32_t k = 0; k < batch; k++) {
            s_z[i + k] = d[20u - batch + k];
            keep(cpu, i + k, 15u - batch + k, water, time);
        }
        if (far) { /* the light uses the fog of this very point */
            const uint32_t v = mesh + 4u + i * 20u;
            d[0] = w32(v + 8u); d[1] = w32(v + 12u); d[6] = w32(v + 16u);
            psx_hle_gte_execute(cpu, NCDS);
            s_rgb[i] = d[22];
        }
        i += batch;
    }
}
static int piece(struct CPUState* cpu, uint32_t address) {
    (void)address;
    const uint32_t at = cpu->gpr[4] & 0x1FFFFFFFu, ot = cpu->gpr[5], turn = cpu->gpr[6];
    if (!s_on || psx_mod_guest_cycle_scale() <= 1u || at > 0x1FFF00u || turn > 3u) return 0;
    s_ram = memory_get_ram_ptr();
    const uint32_t mesh = w32(at + 84u) & 0x1FFFFFFFu;
    if (w32(G_SPECIAL) == 1u || mesh > 0x1F0000u) return 0;
    const uint32_t n = w32(mesh);
    if (n > POINTS) return 0;
    cpu->gte_data[0] = psx_mod_read_word(SCRATCH);
    cpu->gte_data[1] = psx_mod_read_word(SCRATCH + 4u);
    psx_hle_gte_execute(cpu, RTPS);
    const int32_t depth = (int32_t)cpu->gte_data[19] >> 2;
    const int far = (int32_t)w32(G_FAR) < depth;
    PUT(G_DEPTH, (uint32_t)depth);
    if (!far && n >= 112u) return 1; /* the original draws nothing then */
    points(cpu, mesh, n, turn, far);

    const int mirrored = turn == 1u || turn == 2u;
    int small = depth >= 401; /* the small texture */
    uint32_t p = psx_mod_read_word(G_PACKET), q = mesh + 4u + n * 20u, shape = 0;
    for (int32_t count = (int16_t)u16(at + 82u); count > 0; count--) {
        const uint32_t type = s_ram[q], quad = far ? shape == 7u || type >= 4u : type >= 5u, size = quad ? 44u : 40u;
        const uint32_t a = s_ram[q + 4u], b = s_ram[q + 5u], c = s_ram[q + 6u], e = s_ram[q + 7u], face = q;
        if (far) shape = quad ? 7u : 3u;
        else {
            if (type < shape || (type != 1u && type != 3u && type != 5u && type != 7u)) break;
            shape = type;
        }
        q += size;
        if (!s_ram[face + 2u]) {
            const int64_t s = area(a, b, c);
            if (mirrored ? s > 0 : s < 0) continue;
        }
        uint32_t z = s_z[a] > s_z[b] ? s_z[a] : s_z[b], texture[4];
        if (s_z[c] > z) z = s_z[c];
        if (quad && s_z[e] > z) z = s_z[e];
        if (far) {
            const int32_t fade = (int32_t)(z >> 2) - (int32_t)w32(G_FADE);
            uint32_t clut = u16(face + 26u);
            if (fade >= 121) {
                if (quad) small = 1; /* as in the original: it goes on in the other loop */
                continue;
            }
            if (fade >= 0) { /* 15 palettes from full colour to the sky's */
                const uint32_t k = ((clut & 8128u) >> 2) + ((uint32_t)fade >> 3);
                clut = ((clut & 8128u) >> 2) < 256u ? k * 64u + 36u : (k - 256u) * 64u + 38u;
            }
            const uint32_t t = face + (quad ? 36u : 34u);
            texture[0] = (small ? u16(t) : u16(face + 24u)) | clut << 16;
            texture[1] = small ? u16(t + 2u) | 15u << 16 : u16(face + 28u) | u16(face + 30u) << 16;
            texture[2] = small ? u16(t + 4u) : u16(face + 32u);
            texture[3] = !quad ? 0 : small ? u16(t + 6u) : u16(face + 34u);
        } else {
            if (!z) continue;
            texture[0] = w32(face + 24u);
            texture[1] = w32(face + 28u);
            texture[2] = u16(face + 32u);
            texture[3] = quad ? u16(face + 34u) : 0;
        }
        static const uint32_t CODE[8] = {0, 0x24000000u, 0, 0x34000000u, 0, 0x2C000000u, 0, 0x3C000000u};
        const uint32_t corner[4] = {a, b, c, e}, corners = quad ? 4u : 3u, shaded = shape & 2u;
        uint32_t o = p + 4u, places[4];
        PGXPNativeWord exact[4];
        for (uint32_t k = 0; k < corners; k++) {
            if (!k || shaded) { PUT(o, s_rgb[corner[k]] | (k ? 0 : CODE[shape])); o += 4u; }
            PUT(o, s_xy[corner[k]]);
            places[k] = o;
            exact[k] = s_exact[corner[k]];
            PUT_TEXTURE(o + 4u, texture[k], k);
            o += 8u;
        }
        PUBLISH(places, exact, corners);
        PUT_TAG(p, cb_distance_entry(ot + (z >> 2) * 4u), (o - p) / 4u - 1u);
        p = o;
    }
    return DONE(p);
}

/* 0x32B18: the first cell is chosen. On the scratchpad: its place seen from the camera (three halfwords: row, layer and
 * column, 512 less for each step up) and from +8 its column, row x columns and layer x columns x rows. */
static void first_cell(struct CPUState* cpu, uint32_t address) {
    static const uint32_t PLACE[3] = {4u, 0u, 2u};
    (void)cpu; (void)address;
    const uint32_t grid = psx_mod_read_word(G_GRID);
    const int32_t size[3] = {(int32_t)psx_mod_read_word(grid), (int32_t)psx_mod_read_word(grid + 4u), (int32_t)psx_mod_read_word(grid + 8u)};
    const int32_t step[3] = {1, size[0], size[0] * size[1]};
    int32_t cell[3] = {
        (int32_t)(psx_mod_read_word(G_CAMERA_X) + psx_mod_read_word(G_START_X)) >> 21,
        (int32_t)(psx_mod_read_word(G_CAMERA_Y) + psx_mod_read_word(G_START_Y)) >> 21,
        (int32_t)psx_mod_read_word(G_CAMERA_Z) >> 21};
    for (uint32_t i = 0; i < 3u; i++) {
        const int32_t in = cell[i] < 0 ? 0 : cell[i] >= size[i] ? size[i] - 1 : cell[i];
        if (in == cell[i] || size[i] <= 0) continue;
        psx_mod_write_half(SCRATCH + 8u + i * 2u, (uint16_t)(in * step[i]));
        psx_mod_write_half(SCRATCH + PLACE[i], (uint16_t)(psx_mod_read_half(SCRATCH + PLACE[i]) + (cell[i] - in) * 512));
    }
}

/* The branches that leave out an empty cell: the register with the cell's address and the one with its piece, 0 = none. */
static const struct { uint32_t at, word; uint8_t cell, piece; } LOOKUPS[] = {
    {0x3DD58u, 0x1240001Eu, 7, 18}, {0x3DE30u, 0x10400022u, 7, 2}, {0x3DF18u, 0x10400025u, 7, 2}, /* car body: its layer, below, above */
    {0x40380u, 0x12E00250u, 4, 23}, {0x411E4u, 0x12E0024Cu, 4, 23},                               /* wheels and corners */
    {0x41FC4u, 0x12C0029Fu, 4, 22}, {0x42EF0u, 0x12C0029Fu, 4, 22},
    {0x2163Cu, 0x10800032u, 7, 4}, {0x3AD68u, 0x10800015u, 7, 4}, {0x3AF48u, 0x10800016u, 7, 4}}; /* height of the ground */
static void lookup(struct CPUState* cpu, uint32_t address) {
    const uint32_t grid = psx_mod_read_word(G_GRID);
    const uint32_t cells = psx_mod_read_word(grid) * psx_mod_read_word(grid + 4u) * psx_mod_read_word(grid + 8u);
    for (size_t i = 0; i < sizeof LOOKUPS / sizeof LOOKUPS[0]; i++) {
        if (LOOKUPS[i].at != (address & 0x1FFFFFFFu)) continue;
        if ((cpu->gpr[LOOKUPS[i].cell] - psx_mod_read_word(G_CELLS)) / 4u >= cells) cpu->gpr[LOOKUPS[i].piece] = 0;
        return;
    }
}

PSX_MOD_CONSTRUCTOR(cb_register_course) {
    const char* e = getenv("CB_COURSE"); /* test aid: 0 = the game's own drawing */
    if (e && *e) s_on = *e != '0';
    (void)psx_mod_register_function_filter_plugin(ID, DRAW_PIECE, piece);
    (void)psx_mod_register_instruction_plugin(ID, 0x32B18u, 0x9382032Cu, first_cell);
    for (size_t i = 0; i < sizeof LOOKUPS / sizeof LOOKUPS[0]; i++)
        (void)psx_mod_register_instruction_plugin(ID, LOOKUPS[i].at, LOOKUPS[i].word, lookup);
}
