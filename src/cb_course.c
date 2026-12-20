/* Circuit Breakers: native drawing of the course pieces.
 *
 * At 60 pictures a second, wide and with a longer view, the routine that draws one piece of the course (0x1A15C, with
 * 0x1B2A0 for pieces of 75 or more points and 0x1C39C for far ones) took a third of the host's time. This is the same
 * work in C: light and project every point with the GTE code of the framework, leave out faces that point away, write
 * the same packets and link them at the same places. PGXP's exact points go along with the packets.
 * The choice of the pieces, cell by cell, is done here too, with the game's tests in the game's order.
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
#define G_PIECES 0xA7038u     /* address of the pieces, 88 bytes each */
#define G_LAYER 0xA6ED8u      /* cells in a layer */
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
#define CELLS 2048u
#define RTPS 0x180001u
#define RTPT 0x280030u
#define NCCS 0x108041Bu
#define NCDS 0xE80413u

#ifndef PUT /* the check build keeps the writes apart */
#define PUT(a, v) put(a, v)
#define PUT_TEXTURE(a, v, k) put(a, v)
#define PUT_TAG(p, e, len) put_link(p, e, len)
#define PUBLISH(at, exact, n) (void)pgxp_native_publish_words(at, exact, n)
#define DONE(p) (send(), psx_mod_write_word(G_PACKET, p), 1)

/* The packets of a piece go to the draw buffer in blocks. Word by word took a tenth of the host's time. */
static uint32_t s_block[1024], s_block_at, s_block_words;
static void put_block(uint32_t a, const uint32_t* v, uint32_t n) {
    if (psx_mod_write_gpu_draw_memory(a, v, n * 4u)) return;
    for (uint32_t i = 0; i < n; i++) psx_mod_write_word(a + i * 4u, v[i]); /* the game's own buffer */
}
static void send(void) {
    if (s_block_words) put_block(s_block_at, s_block, s_block_words);
    s_block_words = 0;
}
/* Words come in order. The first word of a packet, its link, comes last: put_link() fills the place kept for it. */
static void put(uint32_t a, uint32_t v) {
    if (!s_block_words) s_block_at = a - 4u, s_block_words = 1;
    const uint32_t i = (a - s_block_at) / 4u;
    s_block[i] = v;
    s_block_words = i + 1u;
}
static void put_link(uint32_t p, uint32_t e, uint32_t len) {
    s_block[(p - s_block_at) / 4u] = psx_mod_read_word(e) | len << 24;
    put_block(e, &p, 1);
    if (s_block_words > 1024u - 16u) send();
}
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
    if (ripple) psx_mod_write_word(at, s_xy[i]);
    pgxp_store_gte_reg(at, (uint8_t)reg);
    if (ripple) { cb_ripple(at, time); s_xy[i] = psx_mod_read_word(at); }
    if (!pgxp_native_capture_words(&at, &s_xy[i], &s_exact[i], 1)) s_exact[i].word.valid = 0;
    s_exact[i].word.flags &= (uint16_t)~PGXP_F_PLACED; /* the pixel agrees, so it is an ordinary point */
}
static void points(struct CPUState* cpu, uint32_t mesh, uint32_t n, uint32_t turn, int far, uint32_t px, uint32_t py, uint32_t pz) {
    static const uint32_t LIGHT[4] = {64u, 120u, 152u, 184u}; /* the light's direction, turned the other way round */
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
/* Draws one piece at a place seen from the camera. 0: one for the game's own code. */
static int draw(struct CPUState* cpu, uint32_t at, uint32_t ot, uint32_t turn, uint32_t px, uint32_t py, uint32_t pz) {
    if (at > 0x1FFF00u || turn > 3u) return 0;
    s_ram = memory_get_ram_ptr();
    const uint32_t mesh = w32(at + 84u) & 0x1FFFFFFFu;
    if (w32(G_SPECIAL) == 1u || mesh > 0x1F0000u) return 0;
    const uint32_t n = w32(mesh);
    if (n > POINTS) return 0;
    cpu->gte_data[0] = px | py << 16;
    cpu->gte_data[1] = pz;
    psx_hle_gte_execute(cpu, RTPS);
    const int32_t depth = (int32_t)cpu->gte_data[19] >> 2;
    const int far = (int32_t)w32(G_FAR) < depth;
    psx_mod_write_word(G_DEPTH, (uint32_t)depth);
    if (!far && n >= 112u) return 1; /* the original draws nothing then */
    points(cpu, mesh, n, turn, far, px, py, pz);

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

static int piece(struct CPUState* cpu, uint32_t address) {
    (void)address;
    if (!s_on || psx_mod_guest_cycle_scale() <= 1u) return 0;
    return draw(cpu, cpu->gpr[4] & 0x1FFFFFFFu, cpu->gpr[5], cpu->gpr[6], psx_mod_read_half(SCRATCH), psx_mod_read_half(SCRATCH + 2u),
                psx_mod_read_half(SCRATCH + 4u));
}

/* A cell: its place seen from the camera, its column, row x columns and layer x columns x rows, its address in the grid. */
typedef struct { int16_t x, y, z; int32_t column, row, layer; uint32_t at; } Cell;
static Cell s_cell[CELLS + 8u];

static void point(struct CPUState* cpu, uint32_t i, int32_t x, int32_t y, int32_t z) {
    cpu->gte_data[i * 2u] = (uint16_t)x | (uint32_t)(uint16_t)y << 16;
    cpu->gte_data[i * 2u + 1u] = (uint16_t)z;
}
static int32_t sx(const struct CPUState* cpu, uint32_t i) { return (int16_t)cpu->gte_data[12u + i]; }
static int32_t sy(const struct CPUState* cpu, uint32_t i) { return (int16_t)(cpu->gte_data[12u + i] >> 16); }
static int32_t least(int32_t a, int32_t b) { return a < b ? a : b; }
static int32_t most(int32_t a, int32_t b) { return a > b ? a : b; }

/* The game's test, 0x32CFC to 0x33068: can the box of this cell be on the screen? An empty one is tested by its middle. The
 * two corners of the box that matter for its height depend on the camera's direction (dx, dz). */
static int visible(struct CPUState* cpu, const Cell* c, int empty, int32_t dx, int32_t dz, int32_t high) {
    const int32_t limit = (int32_t)cpu->gpr[19], left = (int32_t)cpu->gpr[23], right = (int32_t)cpu->gpr[30];
    const int32_t top = (int32_t)cpu->gpr[22], bottom = (int32_t)cpu->gpr[20], x = c->x, y = c->y, z = c->z;
    point(cpu, 0, empty ? x : x + dx, empty ? y : y + high, empty ? z : z + dz);
    psx_hle_gte_execute(cpu, RTPS);
    const int32_t depth = (int32_t)cpu->gte_data[19] >> 2;
    if (limit < depth || !depth) return 0;
    if (empty) {
        const int32_t more = depth < 416 ? (448 - depth) >> 1 : 0, mx = sx(cpu, 2), my = sy(cpu, 2);
        return mx <= right + more && mx >= left - more && my <= bottom + more && my >= top - more;
    }
    point(cpu, 1, x - 256, y + high, z - 256);
    point(cpu, 2, x - 256, y + high, z + 256);
    psx_hle_gte_execute(cpu, RTPT);
    const int32_t y0 = sy(cpu, 0), xa = sx(cpu, 1), xb = sx(cpu, 2);
    point(cpu, 0, x + 256, y + high, z - 256);
    point(cpu, 1, x + 256, y + high, z + 256);
    point(cpu, 2, x + dx, y - 256, z + dz);
    psx_hle_gte_execute(cpu, RTPT);
    const int32_t xc = sx(cpu, 0), xd = sx(cpu, 1), y1 = sy(cpu, 2);
    if (least(least(xa, xb), least(xc, xd)) > right || most(most(xa, xb), most(xc, xd)) < left) return 0;
    point(cpu, 0, x - dx, y - 256, z - dz);
    point(cpu, 1, x - dx, y + high, z - dz);
    psx_hle_gte_execute(cpu, RTPT);
    const int32_t y2 = sy(cpu, 0), y3 = sy(cpu, 1);
    return least(least(y0, y1), y2) <= bottom && most(y2, y3) >= top - 12;
}

/* From 0x330B0, when the first cell is drawn and its neighbours come next: draws all other cells. Returns the number of
 * cells with the first, or 0: the game's own loop goes on. The loop's registers hold the limits ($s3 depth, $s4 $s6 $s7 $fp
 * edges). */
uint32_t cb_course_cells(struct CPUState* cpu) {
    if (!s_on || psx_mod_guest_cycle_scale() <= 1u || cpu->gpr[17] != SCRATCH) return 0;
    s_ram = memory_get_ram_ptr();
    const uint32_t grid = w32(G_GRID), mark = psx_mod_read_byte(SCRATCH + 40u), ot = psx_mod_read_word(cpu->gpr[29] + 64u);
    const int32_t columns = (int32_t)w32(grid), in_layer = (int32_t)w32(G_LAYER), all = (int32_t)w32(grid + 8u) * in_layer;
    const int32_t dx = (int32_t)psx_mod_read_word(SCRATCH + 16u), dz = (int32_t)psx_mod_read_word(SCRATCH + 20u);
    const int32_t high = (int32_t)psx_mod_read_word(SCRATCH + 104u);
    const uint32_t pieces = w32(G_PIECES);
    uint32_t n = 1;
    if (w32(G_SPECIAL) == 1u) return 0;
    for (uint32_t i = 0; i < 3u; i++) ((int16_t*)&s_cell[0].x)[i] = (int16_t)psx_mod_read_half(SCRATCH + i * 2u);
    s_cell[0].column = (int16_t)psx_mod_read_half(SCRATCH + 8u);
    s_cell[0].row = (int16_t)psx_mod_read_half(SCRATCH + 10u);
    s_cell[0].layer = (int16_t)psx_mod_read_half(SCRATCH + 12u);
    s_cell[0].at = cpu->gpr[18] & 0x1FFFFFu;
    for (uint32_t i = 0; i < n; i++) {
        const Cell c = s_cell[i];
        if (i) {
            const uint32_t k = s_ram[c.at];
            if (!visible(cpu, &c, k == 255u, dx, dz, high)) continue;
            const uint32_t at = pieces + k * 88u, turn = s_ram[c.at + 1u];
            if (k != 255u && !draw(cpu, at & 0x1FFFFFFFu, ot, turn, (uint16_t)c.x, (uint16_t)c.y, (uint16_t)c.z)) {
                psx_mod_write_half(SCRATCH, (uint16_t)c.x);
                psx_mod_write_half(SCRATCH + 2u, (uint16_t)c.y);
                psx_mod_write_half(SCRATCH + 4u, (uint16_t)c.z);
                (void)psx_mod_call_guest(cpu, DRAW_PIECE, 0x330A4u, at, ot, turn, 0);
            }
        }
        if (n > CELLS || !cb_cells_room(cpu, n, i)) continue;
        const struct { int in; int32_t cells; int16_t x, y, z; int8_t column; int32_t row, layer; } NEXT[6] = {
            {c.row - columns >= 0, -columns, 512, 0, 0, 0, -columns, 0}, {c.row + columns < in_layer, columns, -512, 0, 0, 0, columns, 0},
            {c.column + 1 < columns, 1, 0, 0, -512, 1, 0, 0}, {c.column >= 1, -1, 0, 0, 512, -1, 0, 0},
            {c.layer + in_layer < all, in_layer, 0, -512, 0, 0, 0, in_layer}, {c.layer - in_layer >= 0, -in_layer, 0, 512, 0, 0, 0, -in_layer}};
        for (uint32_t k = 0; k < 6u; k++) {
            const uint32_t at = c.at + (uint32_t)NEXT[k].cells * 4u;
            if (!NEXT[k].in || s_ram[at + 2u] == mark) continue;
            psx_mod_write_byte(at + 2u, (uint8_t)mark);
            s_cell[n++] = (Cell){(int16_t)(c.x + NEXT[k].x), (int16_t)(c.y + NEXT[k].y), (int16_t)(c.z + NEXT[k].z),
                                 c.column + NEXT[k].column, c.row + NEXT[k].row, c.layer + NEXT[k].layer, at};
        }
    }
    return n;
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
