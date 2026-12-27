/* shell_accent.h -- SceShellUI accent color token generator & 14.xx applicator. */
#ifndef SC_SHELL_ACCENT_H
#define SC_SHELL_ACCENT_H

#include "../config/config.h"
#include <stdint.h>

struct sc_accent_state {
    uint32_t shellui_pid;
    int      applied;
    char     last_hex[16];
    uint32_t last_glow;
};

void sc_accent_init(struct sc_accent_state *st);
int  sc_accent_write_tokens(const struct sc_config *cfg);
void sc_accent_tick(struct sc_accent_state *st, const struct sc_config *cfg, uint32_t shellui_pid);

#endif /* SC_SHELL_ACCENT_H */
