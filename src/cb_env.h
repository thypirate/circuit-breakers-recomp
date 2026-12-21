/* Circuit Breakers: whole-number overrides from the environment, for test runs (CB_VIEW, CB_GPU_SCALE). */
#ifndef CB_ENV_H
#define CB_ENV_H

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* S as a whole decimal number from LO to HI: 1 = valid (*out set), 0 = no value (NULL or empty), -1 = anything else
 * (no digits, other text after them, a number outside the range or too large for strtol). Spaces around the number
 * are allowed. */
static inline int cb_parse_uint(const char* s, uint32_t lo, uint32_t hi, uint32_t* out) {
    if (!s || !*s) return 0;
    char* end;
    errno = 0;
    const long v = strtol(s, &end, 10);
    const int digits = end != s;
    while (*end == ' ' || *end == '\t') end++;
    if (!digits || *end || errno == ERANGE || v < (long)lo || (unsigned long)v > hi) return -1;
    *out = (uint32_t)v;
    return 1;
}

/* Variable NAME through cb_parse_uint: 1 with *out set for a valid value, else 0 and *out unchanged, so the caller's
 * own choice stays. An invalid value is reported once per *warned. */
static inline int cb_env_uint(const char* name, uint32_t lo, uint32_t hi, uint32_t* out, int* warned) {
    const char* e = getenv(name);
    const int r = cb_parse_uint(e, lo, hi, out);
    if (r < 0 && !*warned) {
        *warned = 1;
        fprintf(stdout, "cb: %s=\"%s\" ignored: not a whole number from %u to %u\n", name, e, (unsigned)lo,
                (unsigned)hi);
        fflush(stdout);
    }
    return r > 0;
}

#endif
