/* Test of src/cb_env.h, the CB_VIEW and CB_GPU_SCALE overrides. Standalone, no game or runtime needed:
 *   clang -std=c11 -Wall -Wextra -Werror -Isrc tests/cb_env_test.c -o cb_env_test && ./cb_env_test */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "cb_env.h"

static int s_fail;
static void check(int ok, const char* what) {
    if (!ok) { printf("FAIL %s\n", what); s_fail++; }
}
static void set(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : ""); /* "" removes the variable on Windows */
#else
    if (value) setenv(name, value, 1); else unsetenv(name);
#endif
}

/* One parse: expected result and, for 1, the value. */
static void parse(const char* s, uint32_t lo, uint32_t hi, int want, uint32_t want_v) {
    uint32_t v = 12345u;
    const int r = cb_parse_uint(s, lo, hi, &v);
    char what[96];
    snprintf(what, sizeof what, "parse \"%s\" in [%u,%u]: got %d/%u", s ? s : "(null)", (unsigned)lo, (unsigned)hi, r,
             (unsigned)v);
    check(r == want && v == (want == 1 ? want_v : 12345u), what);
}

int main(void) {
    /* CB_VIEW: 0 to 800 (FAR in cb_distance.c), 0 = original view */
    parse(NULL, 0, 800, 0, 0);          /* missing */
    parse("", 0, 800, 0, 0);            /* empty */
    parse("0", 0, 800, 1, 0);           /* documented: original */
    parse("800", 0, 800, 1, 800);       /* documented: far */
    parse("1", 0, 800, 1, 1);
    parse("799", 0, 800, 1, 799);
    parse("801", 0, 800, -1, 0);        /* above the range */
    parse("3000", 0, 800, -1, 0);
    parse("-1", 0, 800, -1, 0);         /* atoi made this 4294967295, then 800 */
    parse("-0", 0, 800, 1, 0);
    parse("+5", 0, 800, 1, 5);
    parse(" 400 ", 0, 800, 1, 400);     /* a cmd "set X=400 " keeps the space */
    parse("400\t", 0, 800, 1, 400);
    parse("far", 0, 800, -1, 0);        /* atoi made this 0: the view turned off */
    parse("8x", 0, 800, -1, 0);
    parse("80 0", 0, 800, -1, 0);
    parse("0x10", 0, 800, -1, 0);
    parse("   ", 0, 800, -1, 0);
    parse("1.5", 0, 800, -1, 0);
    parse("99999999999999999999", 0, 800, -1, 0);  /* overflow */
    parse("-99999999999999999999", 0, 800, -1, 0);
    parse("2147483647", 0, 800, -1, 0);
    parse("4294967295", 0, 800, -1, 0);
    /* CB_GPU_SCALE: 1 to 64, the range of psx_mod_set_gpu_time_scale; 1 = hardware */
    parse("1", 1, 64, 1, 1);
    parse("64", 1, 64, 1, 64);
    parse("8", 1, 64, 1, 8);
    parse("0", 1, 64, -1, 0);
    parse("65", 1, 64, -1, 0);
    parse("-1", 1, 64, -1, 0);          /* atoi made this 4294967295 */
    parse("4294967295", 1, 64, -1, 0);

    /* Through the environment: the caller's value stays unless the variable is valid; one report per variable. */
    int warned = 0;
    uint32_t v = 800;
    set("CB_ENV_TEST", NULL);
    check(!cb_env_uint("CB_ENV_TEST", 0, 800, &v, &warned) && v == 800 && !warned, "env missing");
    set("CB_ENV_TEST", "0");
    check(cb_env_uint("CB_ENV_TEST", 0, 800, &v, &warned) && v == 0 && !warned, "env 0");
    v = 800;
    set("CB_ENV_TEST", "-1");
    check(!cb_env_uint("CB_ENV_TEST", 0, 800, &v, &warned) && v == 800 && warned, "env -1 reported");
    check(!cb_env_uint("CB_ENV_TEST", 0, 800, &v, &warned) && v == 800 && warned, "env -1 again (no second report)");
    set("CB_ENV_TEST", "250");
    check(cb_env_uint("CB_ENV_TEST", 0, 800, &v, &warned) && v == 250, "env 250");
    set("CB_ENV_TEST", NULL);

    printf("%s (%d failed)\n", s_fail ? "FAILED" : "all passed", s_fail);
    return s_fail != 0;
}
