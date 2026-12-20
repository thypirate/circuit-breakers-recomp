/* Circuit Breakers: analog controls for a modern gamepad (cb.enhancement.controls).
 *
 * The game plays with a DualShock in analog mode, but nothing turns that mode on, so a gamepad arrives as a digital pad:
 * the stick steers fully or not at all, and the triggers are the weapon buttons. This presents every gamepad as the
 * analog pad the game knows (read at 0x32144, turned into steps at 0x39D7C):
 *   - steering: left stick, a dead zone of 40 of 128, then 6 steps; the last one steers as far as the D-pad does;
 *   - right stick up 7 steps of throttle, down 7 steps of brake, far left or right both at once (a tighter turn).
 * The triggers are written as that right stick: right = throttle, left = brake. The cars get nothing the game could not
 * read before. That also keeps time trial ghosts right: the game records these steps and drives the ghost with them.
 * Weapons: R1 uses one, R2 changes it. The right trigger sends R2 on a gamepad, so L1 (free in a race) changes it.
 * On an analog pad the game ignores the D-pad for steering. A hook after the pad reader (0x31324) treats such a pad as
 * digital while only the D-pad steers, so the D-pad feels as it always did.
 * Vibration: the game has its own effects. It sends them over the cable, which the framework's multitap does not carry, so
 * players 2 to 4 got none. The same hook marks their pads as able to vibrate, and passes the game's motor values on.
 * A keyboard stays a digital pad. "Original" registers nothing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu_state.h"
#include "mod_plugins.h"
#include "sio.h"

#define ID "cb.controls"
#define G_FRONT_END 0xA6B24u
#define G_TUNNEL 0xA7318u
#define G_PAGE 0xA6674u     /* byte: pause menu, result page; 0 = driving */
#define G_BUTTONS 0xA7120u  /* the game's button bits: 8 pads, a halfword each */
#define G_ANALOG 0xA6F5Cu   /* 1 = analog pad, 8 halfwords */
#define G_STICKS 0xBC860u   /* left x, left y, right x, right y, a word each, 8 pads */
#define G_SEATS 0xA6F7Cu    /* 1 = this place had a pad when the race was set up: port 1, three unused, four on the multitap */
#define G_STATE 0xA72ACu    /* 8 halfwords: 0 = no pad, 0x40 = pad, 0x80 = can vibrate, low bits = place on the cable */
#define G_VIBRATION 0xA6CFCu /* the game's option */
#define G_MOTORS 0xBF778u   /* 12 bytes a pad: small motor on/off, large motor 0 to 255, ... */
#define BIT_LEFT_RIGHT 0xC00u

/* PlayStation pad bits, 0 = pressed */
#define PAD_LEFT 0x0080u
#define PAD_RIGHT 0x0020u
#define PAD_L2 0x0100u
#define PAD_R2 0x0200u
#define PAD_L1 0x0400u
#define PAD_TRIANGLE 0x1000u
#define PAD_CIRCLE 0x2000u
#define PAD_CROSS 0x4000u
#define PAD_SQUARE 0x8000u

#define DEAD_LOW 88   /* the game's own dead zone of the left stick: 88 to 168 */
#define DEAD_HIGH 168
#define SMALL_DEAD 14 /* of 128, for the option "small" */
#define TRIGGER_DEAD 20u
#define FULL 7u

static int s_modern = 1, s_small;
static uint64_t s_frames;

static uint32_t trigger_steps(uint32_t v) { /* 0 to 255: 0 to 7 steps, full a little before the end of the travel */
    if (v < TRIGGER_DEAD) return 0;
    const uint32_t k = 1u + (v - TRIGGER_DEAD) / 34u;
    return k > FULL ? FULL : k;
}
static uint32_t stick_x(uint32_t x) { /* "small": the same 6 steps, spread over the whole travel */
    if (!s_small) return x;
    const int d = (int)x - 128, a = d < 0 ? -d : d;
    if (a < SMALL_DEAD) return 128;
    int k = 1 + (a - SMALL_DEAD) / 18;
    if (k > 6) k = 6;
    return (uint32_t)(d < 0 ? DEAD_LOW - 14 * k : DEAD_HIGH + 14 * k);
}
static int racing(void) { return !psx_mod_read_word(G_FRONT_END) && !psx_mod_read_word(G_TUNNEL) && !psx_mod_read_byte(G_PAGE); }

static int transform(const PSXModPadFrame* in, PSXModPadOutput* out) {
    if (!(in->host_flags & PSX_MOD_PAD_HOST_GAMEPAD)) return 0;
    s_frames++;
    uint32_t b = in->buttons & 0xFFFFu, x = stick_x(in->lx), rx = in->rx, ry = in->ry;
    const uint32_t l = in->host_flags & PSX_MOD_PAD_HOST_LT ? trigger_steps(in->host_lt) : 0;
    const uint32_t r = in->host_flags & PSX_MOD_PAD_HOST_RT ? trigger_steps(in->host_rt) : 0;
    const int dpad_steers = !(b & PAD_LEFT) || !(b & PAD_RIGHT);
    if (racing()) {
        if (l) b |= PAD_L2; /* the pedals are not the buttons the triggers send as well */
        if (r) b |= PAD_R2;
        if (!(b & PAD_L1)) b &= ~PAD_R2;
        uint32_t throttle = r, brake = l;
        if (ry <= DEAD_LOW && (DEAD_LOW - ry) / 12u > throttle) throttle = (DEAD_LOW - ry) / 12u;
        if (ry >= DEAD_HIGH && (ry - DEAD_HIGH) / 12u > brake) brake = (ry - DEAD_HIGH) / 12u;
        if (rx < 8u || rx > 248u) throttle = brake = FULL;
        if (!(b & PAD_CROSS) || !(b & PAD_TRIANGLE)) throttle = FULL;
        if (!(b & PAD_SQUARE) || !(b & PAD_CIRCLE)) brake = FULL;
        /* The recording holds one pedal, or both at full. So half of both is both, else the stronger one counts. */
        if (throttle && brake) {
            if (throttle >= 4u && brake >= 4u) throttle = brake = FULL;
            else if (throttle > brake) brake = 0;
            else throttle = 0;
        }
        rx = throttle && brake ? 0 : 128;
        ry = throttle && brake ? 128 : throttle ? DEAD_LOW - 12u * throttle : brake ? DEAD_HIGH + 12u * brake : 128;
        if (dpad_steers) {
            if (throttle % FULL == 0 && brake % FULL == 0) { /* what a digital pad can say: see pads_read() */
                x = 128;
                if (throttle) b &= ~PAD_CROSS;
                if (brake) b &= ~PAD_SQUARE;
            } else x = b & PAD_LEFT ? 255u : 0u;
        }
    } else if (l || r) { /* the main menu is driven like a race, but buttons choose things there: the stick only */
        ry = r > l ? DEAD_LOW - 12u * r : DEAD_HIGH + 12u * l;
        if (dpad_steers) x = b & PAD_LEFT ? 255u : 0u;
    }
    out->type = PSX_MOD_PAD_DUALSHOCK;
    out->buttons = b;
    out->lx = x;
    out->ly = in->ly;
    out->rx = rx;
    out->ry = ry;
    return 1;
}
/* The pads of a race are numbered without gaps: pad n is the n-th place that had one. */
static void vibration(void) {
    for (uint32_t place = 0, pad = 0; place < 8u; place++) {
        if (psx_mod_read_word(G_SEATS + place * 4u) != 1u) continue;
        const uint32_t state = G_STATE + pad * 2u, motors = G_MOTORS + pad * 12u, v = psx_mod_read_half(state);
        pad++;
        if (place < 4u || place > 6u || !(v & 0x40u) || v & 0x80u) continue;
        psx_mod_write_half(state, (uint16_t)(v | 0x80u | (16u + place - 4u)));
        if (psx_mod_read_word(G_VIBRATION))
            (void)psx_mod_set_host_rumble(place - 3u, psx_mod_read_byte(motors), psx_mod_read_byte(motors + 1u));
    }
}
/* The pads are read. One that only steers with the D-pad is a digital pad for this step. */
static void pads_read(struct CPUState* cpu, uint32_t a) {
    (void)cpu; (void)a;
    if (!s_modern) return;
    vibration();
    for (uint32_t i = 0; i < 8u; i++) {
        const uint32_t x = psx_mod_read_word(G_STICKS + i * 16u);
        if (psx_mod_read_half(G_ANALOG + i * 2u) && psx_mod_read_half(G_BUTTONS + i * 2u) & BIT_LEFT_RIGHT && x >= DEAD_LOW && x <= DEAD_HIGH)
            psx_mod_write_half(G_ANALOG + i * 2u, 0);
    }
}

static void apply(void) {
    static const PSXModPadTransform T = {sizeof T, PSX_MOD_PAD_TYPE_BIT(PSX_MOD_PAD_DIGITAL) | PSX_MOD_PAD_TYPE_BIT(PSX_MOD_PAD_DUALSHOCK),
                                         PSX_MOD_PAD_DUALSHOCK, transform};
    char v[16];
    const char* e = getenv("CB_CONTROLS");
    s_modern = !(psx_mod_current_option_value("controls", v, sizeof v) && !strcmp(v, "original"));
    s_small = psx_mod_current_option_value("stick", v, sizeof v) && !strcmp(v, "small");
    if (e && *e) { s_modern = *e != '0'; s_small = *e == '2'; }
    for (uint32_t p = 0; p < 4u; p++) (void)psx_mod_set_pad_transform(p, s_modern ? &T : NULL);
    sio_set_multitap_analog(s_modern); /* players 2 to 4 are on the multitap; the game reads analog pads there too */
}
static void activate(void) {
    apply();
    fprintf(stdout, "cb: controls %s%s\n", s_modern ? "modern" : "original", s_modern && s_small ? ", small dead zone" : "");
    fflush(stdout);
}
static int option_changed(const char* option_id, const char* value) {
    (void)option_id; (void)value;
    apply();
    return 1;
}
static int command(const char* args, char* reply, int cap) { /* test aid */
    (void)args;
    return snprintf(reply, (size_t)cap, "{\"modern\":%d,\"small\":%d,\"frames\":%llu}", s_modern, s_small, (unsigned long long)s_frames);
}

PSX_MOD_CONSTRUCTOR(cb_register_controls) {
    (void)psx_mod_register_command("cb_controls", command);
    (void)psx_mod_register_activation_plugin(ID, activate);
    (void)psx_mod_register_option_changed_plugin(ID, option_changed);
    (void)psx_mod_register_instruction_plugin(ID, 0x31324u, 0x3C02000Au, pads_read);
}
