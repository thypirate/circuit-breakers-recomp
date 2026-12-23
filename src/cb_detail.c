/* Circuit Breakers: car detail (cb.enhancement.detail).
 *
 * The car drawing (0x1F60C) gives every car but player 1's a simpler model without separate wheels when its depth is over
 * 256 - 8 * n ($v1). Reporting a depth of 0 there keeps the full model and the wheels at any distance. Only this choice
 * sees the 0: the car's place, its drawing order and the far limit stay as they were.
 * In the room where players choose a car, the turning car (0x6BA84) always has the simple model. It gets the full one, and
 * its wheels from the routine that draws them in a race (0x22EC8). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cb_distance.h"
#include "cpu_state.h"
#include "mod_plugins.h"

#define ID "cb.detail"

int32_t cb_smooth_turn_part(void); /* cb_smooth.c: in an in-between picture, the part of a step the car has turned */

static int s_full;

/* Each of the two draw buffers holds 142,500 bytes and the game does not check for a full one. The course is in it before
 * the cars. With little room left a car keeps the original choice. Measured on all 64 courses at 21:9: at most 128,256
 * bytes with every car full, one car up to 5,724, all that follows the cars up to 9,536. So this is a safety net only. */
#define DRAW_BUFFER_BYTES 142500u
#define FULL_MODEL_LIMIT 124000u
static int room(void) {
    return cb_packet_room() > DRAW_BUFFER_BYTES - FULL_MODEL_LIMIT;
}
static uint32_t s_kept; /* test aid: cars that kept the original choice for lack of room */
static void model_choice(struct CPUState* cpu, uint32_t a) { /* 0x2021C slt v1,v1,v0: $v0 = depth */
    (void)a;
    if (!s_full) return;
    if (room()) cpu->gpr[2] = 0;
    else s_kept++;
}
/* The turning car. The wheel routine takes place and angle from a car record, so it borrows the last one. */
#define G_MODELS 0xA6A8Cu      /* model of each car type; +8 height of the body, which the wheel routine takes off */
#define G_CLOCK 0xA692Cu
#define G_COURSE_KIND 0xA6D34u /* 1 and 2: cars bob or hover */
#define DRAW_WHEELS 0x22EC8u
#define LAST_CAR 7u
#define CAR_BYTES 528u
#define LAST_CAR_RECORD (0x1F75C0u + LAST_CAR * CAR_BYTES)
static int s_wheels;        /* the body of this turning car gets its full model */
static uint32_t s_turning;  /* test aid */
static void turning_body(struct CPUState* cpu, uint32_t a) { /* 0x6BDB0 lw a0,96(v0): +96 simple model, +0 full */
    (void)a;
    s_wheels = s_full && room();
    if (s_wheels) cpu->gpr[2] -= 96u;
}
static void turning_wheels(struct CPUState* cpu, uint32_t a) { /* 0x6BDBC: the body is drawn, or was out of view */
    if (!s_wheels) return;
    s_wheels = 0;
    const uint32_t sp = cpu->gpr[29], type = cpu->gpr[22], list = cpu->gpr[19], car = LAST_CAR_RECORD;
    const uint32_t height = psx_mod_read_word(psx_mod_read_word(G_MODELS + type * 4u) + 8u);
    const uint32_t kind = psx_mod_read_word(G_COURSE_KIND);
    uint32_t record[CAR_BYTES / 4u], data[32], ctrl[32];
    for (uint32_t i = 0; i < CAR_BYTES / 4u; i++) {
        record[i] = psx_mod_read_word(car + i * 4u);
        psx_mod_write_word(car + i * 4u, 0);
    }
    memcpy(data, cpu->gte_data, sizeof data); /* the function goes on with the car's place in the GTE */
    memcpy(ctrl, cpu->gte_ctrl, sizeof ctrl);
    psx_mod_write_word(car + 20u, cpu->gpr[18]);
    psx_mod_write_word(car + 24u, cpu->gpr[20]);
    psx_mod_write_word(car + 28u, cpu->gpr[21] + ((cpu->gpr[23] - height) << 12));
    /* the body's angle (0x6BAE8), also in an in-between picture */
    psx_mod_write_half(car + 158u, (uint16_t)(((psx_mod_read_word(G_CLOCK) << 3) + (uint32_t)cb_smooth_turn_part()) & 4095u));
    psx_mod_write_word(G_COURSE_KIND, 0);
    cpu->gpr[29] = sp - 32u;
    psx_mod_write_word(sp - 32u + 16u, type); /* fifth argument */
    (void)psx_mod_call_guest(cpu, DRAW_WHEELS, a, LAST_CAR, list, cpu->gpr[6], cpu->gpr[7]);
    cpu->gpr[29] = sp;
    psx_mod_write_word(G_COURSE_KIND, kind);
    memcpy(cpu->gte_data, data, sizeof data);
    memcpy(cpu->gte_ctrl, ctrl, sizeof ctrl);
    for (uint32_t i = 0; i < CAR_BYTES / 4u; i++) psx_mod_write_word(car + i * 4u, record[i]);
    s_turning++;
}
/* Full models cost more modelled GPU time; without this a heavy course misses steps at the original 30 fps.
 * cb_smooth.c asks once per pass. */
uint32_t cb_detail_gpu_scale(void) { return s_full ? 2u : 1u; }
static int command(const char* args, char* reply, int cap) {
    (void)args;
    return snprintf(reply, (size_t)cap, "{\"full\":%d,\"kept\":%u,\"turning\":%u}", s_full, s_kept, s_turning);
}
static void apply(void) {
    char v[16];
    const char* e = getenv("CB_CAR_DETAIL");
    s_full = !(psx_mod_current_option_value("car_detail", v, sizeof v) && !strcmp(v, "original"));
    if (e && *e) s_full = *e != '0';
}
static void activate(void) {
    apply();
    fprintf(stdout, "cb: car models %s\n", s_full ? "full at any distance" : "original");
    fflush(stdout);
}
static int option_changed(const char* option_id, const char* value) {
    (void)option_id; (void)value;
    apply();
    return 1;
}

PSX_MOD_CONSTRUCTOR(cb_register_detail) {
    (void)psx_mod_register_command("cb_detail", command);
    (void)psx_mod_register_activation_plugin(ID, activate);
    (void)psx_mod_register_option_changed_plugin(ID, option_changed);
    (void)psx_mod_register_instruction_plugin(ID, 0x2021Cu, 0x0062182Au, model_choice);
    (void)psx_mod_register_instruction_plugin(ID, 0x6BDB0u, 0x8C440060u, turning_body);
    (void)psx_mod_register_instruction_plugin(ID, 0x6BDBCu, 0xA7A00094u, turning_wheels);
}
