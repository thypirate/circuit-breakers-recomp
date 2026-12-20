/* Circuit Breakers: car detail (cb.enhancement.detail).
 *
 * The car drawing (0x1F60C) gives every car but player 1's a simpler model without separate wheels when its depth is over
 * 256 - 8 * n ($v1). Reporting a depth of 0 there keeps the full model and the wheels at any distance. Only this choice
 * sees the 0: the car's place, its drawing order and the far limit stay as they were. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu_state.h"
#include "mod_plugins.h"

#define ID "cb.detail"

static int s_full;

/* Each of the two draw buffers holds 142,500 bytes and the game does not check for a full one. The course is in it before
 * the cars. With little room left a car keeps the original choice. Measured on all 64 courses at 21:9: at most 128,256
 * bytes with every car full, one car up to 5,724, all that follows the cars up to 9,536. So this is a safety net only. */
#define DRAW_BUFFER_BYTES 142500u
#define FULL_MODEL_LIMIT 124000u
static int room(void) {
    uint32_t used = psx_mod_read_word(0xA6984u) - psx_mod_read_word(0xA71FCu);
    if (used >= DRAW_BUFFER_BYTES) used -= DRAW_BUFFER_BYTES;
    return used < FULL_MODEL_LIMIT;
}
static uint32_t s_kept; /* test aid: cars that kept the original choice for lack of room */
static void model_choice(struct CPUState* cpu, uint32_t a) { /* 0x2021C slt v1,v1,v0: $v0 = depth */
    (void)a;
    if (!s_full) return;
    if (room()) cpu->gpr[2] = 0;
    else s_kept++;
}
/* Full models cost more modelled GPU time; without this a heavy course misses steps at the original 30 fps.
 * cb_smooth.c asks once per pass. */
uint32_t cb_detail_gpu_scale(void) { return s_full ? 2u : 1u; }
static int command(const char* args, char* reply, int cap) {
    (void)args;
    return snprintf(reply, (size_t)cap, "{\"full\":%d,\"kept\":%u}", s_full, s_kept);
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
}
