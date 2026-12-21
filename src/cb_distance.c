/* Circuit Breakers: view distance (cb.enhancement.distance).
 *
 * The course is drawn cell by cell up to a depth limit ($s3 at 0x326C0, in quarter units, about 550 to 850 with the
 * camera's height and tilt). In the last 120 steps before it the pieces fade into the sky. Both come from that one value,
 * so adding to it moves the end of the view and its fade together. Cars, movable objects and lamps have a fixed limit
 * of their own (768), which moves by the same amount.
 * A longer view needs more room than the game has, so these live in memory added for it:
 *   - the two draw buffers (142,500 bytes each in the original, and the game never checks for a full one);
 *   - a second ordering table for depths past the end of the game's own, linked in at that end;
 *   - the list of cells to draw (300 in the original); cb_widescreen.c hooks that list and asks here.
 * The memory is there with the option off too, so savestates load either way. Only drawing is changed, in races only. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cb_distance.h"
#include "cb_env.h"
#include "cpu_state.h"
#include "mod_plugins.h"

#define ID "cb.distance"
#define FAR 800u              /* added depth: the furthest pieces seen on any course were within it */
#define G_PACKET 0xA6984u     /* next free byte of the draw buffer */
#define G_PACKETS 0xA71FCu    /* start of the game's own draw buffers */
#define G_BUFFER 0xA6E1Cu     /* number of the buffer being filled */
#define G_FRONT_END 0xA6B24u
#define G_TUNNEL 0xA7318u
#define PACKET_BYTES 400000u
#define PACKET_RESERVE 90000u /* for what follows the course: eight full cars up to 46,000, the rest up to 9,600 */
#define OWN_PACKET_BYTES 142500u
#define OT(b) (0x1FA8E8u + (b) * 4352u) /* 1,088 entries */
#define OT_SPLIT 1060u        /* entries from here on are in the second table */
#define OT2_ENTRIES 1024u
#define CELLS 2048u
#define OWN_CELLS 290u        /* cells that stay in the game's list; a batch writes up to six more */

static uint32_t s_far;                        /* the player's choice: 0 or FAR */
static uint32_t s_packets, s_ot2, s_cells;    /* addresses of the added memory, 0 = none */
static uint32_t s_offset[CELLS + 8u];         /* place of a cell, counted from the game's list */
static uint32_t s_peak, s_most_cells, s_full; /* test aid */

static uint32_t used(void) { /* bytes in the current added draw buffer; ~0 right after a load, until the next swap */
    const uint32_t d = psx_mod_read_word(G_PACKET) - s_packets;
    return s_packets && d < 2u * PACKET_BYTES ? d % PACKET_BYTES : ~0u;
}
uint32_t cb_packet_room(void) {
    const uint32_t u = used(), d = psx_mod_read_word(G_PACKET) - psx_mod_read_word(G_PACKETS);
    if (u != ~0u) return PACKET_BYTES - u;
    return d < 2u * OWN_PACKET_BYTES ? OWN_PACKET_BYTES - d % OWN_PACKET_BYTES : 0;
}
int cb_distance_active(void) { return s_far && s_packets && !psx_mod_read_word(G_FRONT_END) && !psx_mod_read_word(G_TUNNEL); }
/* A picture can have three times the pieces. The console's modelled CPU and GPU need that much longer, which slows the
 * race down, so cb_smooth.c opens the CPU scale ([timing]) and takes this GPU scale while the longer view is drawn. */
uint32_t cb_distance_gpu_scale(void) { return cb_distance_active() ? 64u : 1u; }
static uint32_t added(void) { return cb_distance_active() && used() != ~0u ? s_far : 0; }

/* 0x18CC4 in the swap and 0x2824C at the start: $v0 = start of the buffers, $v1 = offset of this one. */
static void buffer(struct CPUState* cpu, uint32_t a) {
    (void)a;
    if (!s_packets) return;
    const uint32_t u = used();
    if (u != ~0u && u > s_peak) s_peak = u;
    cpu->gpr[2] = s_packets;
    cpu->gpr[3] = cpu->gpr[3] ? PACKET_BYTES : 0;
}
/* 0x18E1C: the game has emptied its ordering table. Empty the second one and link it in before entry OT_SPLIT - 1. */
static void table(struct CPUState* cpu, uint32_t a) {
    (void)cpu; (void)a;
    if (!s_ot2) return;
    const uint32_t b = psx_mod_read_word(G_BUFFER) & 1u, split = OT(b) + OT_SPLIT * 4u, t = s_ot2 + b * OT2_ENTRIES * 4u;
    psx_mod_write_word(t, psx_mod_read_word(split) & 0xFFFFFFu);
    for (uint32_t i = 1; i < OT2_ENTRIES; i++) psx_mod_write_word(t + i * 4u, t + i * 4u - 4u);
    psx_mod_write_word(split, t + OT2_ENTRIES * 4u - 4u);
}
/* Where a packet is linked in: an address past the split belongs to the second table. */
static uint32_t entry(uint32_t p) {
    const uint32_t b = psx_mod_read_word(G_BUFFER) & 1u, k = (p - OT(b)) / 4u;
    if (!s_ot2 || p < OT(b) || k < OT_SPLIT || k >= 8192u) return p;
    return s_ot2 + (b * OT2_ENTRIES + (k - OT_SPLIT < OT2_ENTRIES ? k - OT_SPLIT : OT2_ENTRIES - 1u)) * 4u;
}
uint32_t cb_distance_entry(uint32_t p) { return entry(p); }
static void entry_v0(struct CPUState* cpu, uint32_t a) { (void)a; cpu->gpr[2] = entry(cpu->gpr[2]); }
static void entry_a0(struct CPUState* cpu, uint32_t a) { (void)a; cpu->gpr[4] = entry(cpu->gpr[4]); }
static void entry_v0_16(struct CPUState* cpu, uint32_t a) { (void)a; cpu->gpr[2] = entry(cpu->gpr[2] - 16u) + 16u; }
static void entry_a0_40(struct CPUState* cpu, uint32_t a) { (void)a; cpu->gpr[4] = entry(cpu->gpr[4] - 40u) + 40u; }

static void entry_v0_80(struct CPUState* cpu, uint32_t a) { (void)a; cpu->gpr[2] = entry(cpu->gpr[2] + 80u) - 80u; }
static void entry_v1_32(struct CPUState* cpu, uint32_t a) { (void)a; cpu->gpr[3] = entry(cpu->gpr[3] + 32u) - 32u; }

static void course_limit(struct CPUState* cpu, uint32_t a) { (void)a; cpu->gpr[19] += added(); }
/* 0x326EC, SetFogNearFar($a0, $a1 + 64): its result is limited to 16 bits, which a far fog passes. The start that still
 * fits is near * far / (far - near) = 32767. */
static void fog(struct CPUState* cpu, uint32_t a) {
    (void)a;
    const int64_t far_end = (int64_t)(int32_t)cpu->gpr[5] + 64;
    if (!added() || far_end <= 0) return;
    const int32_t near_min = (int32_t)(32700 * far_end / (32700 + far_end));
    if ((int32_t)cpu->gpr[4] > near_min) cpu->gpr[4] = (uint32_t)near_min;
}
/* sltiu v0,v0,about 768: $v0 = depth minus a little, below 0 = too near */
static void thing_limit(struct CPUState* cpu, uint32_t a) {
    (void)a;
    const int32_t depth = (int32_t)cpu->gpr[2], more = (int32_t)added();
    if (depth >= 0) cpu->gpr[2] = (uint32_t)(depth > more ? depth - more : 0);
}
/* the branch after slti v0,v1,768, where $v1 is still needed */
static void part_limit(struct CPUState* cpu, uint32_t a) { (void)a; cpu->gpr[2] = (int32_t)cpu->gpr[3] < 768 + (int32_t)added(); }

/* The list of cells, for cb_widescreen.c. Cells come in from near to far, so when the draw buffer gets full the rest of
 * the list is further away: a limit of 0 in $s3 leaves it out. */
int cb_cells_more(struct CPUState* cpu, uint32_t queued) {
    if (queued > s_most_cells) s_most_cells = queued;
    if (used() != ~0u && PACKET_BYTES - used() < PACKET_RESERVE) { cpu->gpr[19] = 0; s_full++; return 0; }
    return queued < CELLS - 8u;
}
uint32_t cb_cells_place(uint32_t queued, uint32_t list) {
    if (queued > CELLS) return 0;
    const uint32_t at = queued * 20u + (queued < OWN_CELLS ? 0 : s_cells - list);
    for (uint32_t i = 0; i < 6u; i++) s_offset[queued + i] = at + i * 20u;
    return at;
}
uint32_t cb_cells_offset(uint32_t i) { return i && i < CELLS ? s_offset[i] : 0; }

static int command(const char* args, char* reply, int cap) { /* test aid */
    const int n = snprintf(reply, (size_t)cap, "{\"active\":%d,\"far\":%u,\"added\":%u,\"peak\":%u,\"cells\":%u,\"full\":%u,\"limit\":%d}",
                           cb_distance_active(), s_far, added(), s_peak, s_most_cells, s_full, (int32_t)psx_mod_read_word(0xA6A54u));
    if (args && !strcmp(args, "reset")) s_peak = s_most_cells = s_full = 0;
    return n;
}
static void apply(void) {
    static int warned;
    char v[16];
    s_far = psx_mod_current_option_value("view_distance", v, sizeof v) && !strcmp(v, "original") ? 0 : FAR;
    (void)cb_env_uint("CB_VIEW", 0, FAR, &s_far, &warned); /* test run: added depth, 0 = original */
}
static void activate(void) {
    const uint32_t tables = 2u * PACKET_BYTES, cells = tables + 2u * OT2_ENTRIES * 4u;
    /* The game uses addresses without a segment, and puts them into 24-bit links as they are. */
    s_packets = psx_mod_alloc_gpu_dma_memory(cells + CELLS * 20u, 16u) & 0xFFFFFFu;
    s_ot2 = s_packets ? s_packets + tables : 0;
    s_cells = s_packets ? s_packets + cells : 0;
    apply();
    fprintf(stdout, "cb: view distance %s\n", s_far && s_packets ? "far" : "original");
    fflush(stdout);
}
static int option_changed(const char* option_id, const char* value) {
    (void)option_id; (void)value;
    apply();
    return 1;
}

PSX_MOD_CONSTRUCTOR(cb_register_distance) {
    static const struct { uint32_t at, word; void (*hook)(struct CPUState*, uint32_t); } HOOKS[] = {
        {0x18CC4u, 0x00621821u, buffer}, {0x2824Cu, 0x00621821u, buffer}, {0x18E1Cu, 0x8FBF0010u, table},
        {0x326C0u, 0x2662FF00u, course_limit}, {0x326ECu, 0x24A50040u, fog},
        /* movable objects, lamps and flares */
        {0x337D4u, 0x2C420300u, thing_limit}, {0x5F344u, 0x2C4202FFu, thing_limit},
        /* cars: the whole car, then shadow, wheels and lights */
        {0x200F0u, 0x2C420300u, thing_limit}, {0x22268u, 0x2C4202F5u, thing_limit}, {0x22940u, 0x2C4202FBu, thing_limit},
        {0x22B5Cu, 0x2C4202F5u, thing_limit}, {0x21DD0u, 0x10400009u, part_limit}, {0x226A8u, 0x1040000Cu, part_limit},
        /* links into the ordering table: course (three drawing routines of four shapes each), */
        {0x1AD20u, 0x8C430000u, entry_v0}, {0x1AEB0u, 0x8C430000u, entry_v0}, {0x1B070u, 0x8C430000u, entry_v0},
        {0x1B24Cu, 0x8C430000u, entry_v0}, {0x1BE0Cu, 0x8C430000u, entry_v0}, {0x1BFA8u, 0x8C430000u, entry_v0},
        {0x1C164u, 0x8C430000u, entry_v0}, {0x1C350u, 0x8C430000u, entry_v0}, {0x1CAC8u, 0x8C820000u, entry_a0},
        {0x1CD14u, 0x8C820000u, entry_a0}, {0x1CF1Cu, 0x8C820000u, entry_a0}, {0x1D16Cu, 0x8C820000u, entry_a0},
        {0x1DA00u, 0x8C430000u, entry_v0}, {0x1DBD4u, 0x8C820000u, entry_a0},
        /* cars and objects, */
        {0x21DE0u, 0x8C430000u, entry_v0}, {0x226C4u, 0x8C820000u, entry_a0}, {0x22B74u, 0x8C430000u, entry_v0},
        {0x24A90u, 0x8C430000u, entry_v0}, {0x22958u, 0x8C43FFF0u, entry_v0_16}, {0x22280u, 0x2484FFD8u, entry_a0_40},
        {0x1F1B0u, 0x8C430050u, entry_v0_80}, {0x1F3B8u, 0x8C430050u, entry_v0_80}, {0x20990u, 0x8C620020u, entry_v1_32},
        {0x209B4u, 0x8C620020u, entry_v1_32}, {0x23DCCu, 0x8C430000u, entry_v0}, {0x23F1Cu, 0x8C430000u, entry_v0},
        {0x24074u, 0x8C430000u, entry_v0}, {0x241DCu, 0x8C430000u, entry_v0}, {0x245CCu, 0x8C430000u, entry_v0},
        {0x24738u, 0x8C430000u, entry_v0}, {0x248A4u, 0x8C430000u, entry_v0},
        /* and effects */
        {0x68FD8u, 0x8C430000u, entry_v0}, {0x69A44u, 0x8C430000u, entry_v0}, {0x6A1CCu, 0x8C820000u, entry_a0},
    };
    (void)psx_mod_register_command("cb_distance", command);
    (void)psx_mod_register_activation_plugin(ID, activate);
    (void)psx_mod_register_option_changed_plugin(ID, option_changed);
    for (size_t i = 0; i < sizeof HOOKS / sizeof HOOKS[0]; i++)
        (void)psx_mod_register_instruction_plugin(ID, HOOKS[i].at, HOOKS[i].word, HOOKS[i].hook);
}
