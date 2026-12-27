/* shell_accent.c -- SceShellUI accent color token generator & 14.xx applicator. */
#include "shell_accent.h"
#include "log.h"

#include <stdio.h>
#include <string.h>

#ifndef HOST_TEST
#include <sys/stat.h>
#endif

void sc_accent_init(struct sc_accent_state *st) {
    if (st)
        memset(st, 0, sizeof(*st));
}

int sc_accent_write_tokens(const struct sc_config *cfg) {
    uint8_t r = 0x00u, g = 0xD4u, b = 0xFFu;
    FILE *fp_css, *fp_json;
    double alpha;

    if (!cfg)
        return -1;
    if (sc_parse_hex_rgb(cfg->accent_hex, &r, &g, &b) != 0)
        return -1;

    alpha = (double)cfg->accent_glow / 100.0;

#ifndef HOST_TEST
    mkdir(SC_DATA_DIR, 0755);
#endif

    fp_css = fopen(SC_DATA_DIR "/active_accent.css", "w");
    if (!fp_css)
        return -1;
    fprintf(fp_css,
        ":root {\n"
        "  --sc-accent: #%02X%02X%02X;\n"
        "  --sc-accent-rgb: %u, %u, %u;\n"
        "  --sc-accent-glow: rgba(%u, %u, %u, %.2f);\n"
        "  --focus-ring-color: #%02X%02X%02X;\n"
        "}\n",
        r, g, b, r, g, b, r, g, b, alpha, r, g, b);
    fclose(fp_css);

    fp_json = fopen(SC_DATA_DIR "/active_accent.json", "w");
    if (!fp_json)
        return -1;
    fprintf(fp_json,
        "{\"enabled\":%u,\"hex\":\"#%02X%02X%02X\",\"r\":%u,\"g\":%u,\"b\":%u,\"glow\":%u}\n",
        cfg->accent_enabled ? 1u : 0u, r, g, b, r, g, b, (unsigned)cfg->accent_glow);
    fclose(fp_json);
    return 0;
}

void sc_accent_tick(struct sc_accent_state *st, const struct sc_config *cfg, uint32_t shellui_pid) {
    if (!st || !cfg)
        return;

    if (shellui_pid == 0u) {
        st->shellui_pid = 0u;
        st->applied = 0;
        return;
    }

    if (!cfg->accent_enabled) {
        if (st->applied) {
            st->applied = 0;
            sc_log("INFO", "accent: reverted custom accent color");
        }
        return;
    }

    if (!st->applied ||
        st->shellui_pid != shellui_pid ||
        strcmp(st->last_hex, cfg->accent_hex) != 0 ||
        st->last_glow != cfg->accent_glow) {
        if (sc_accent_write_tokens(cfg) == 0) {
            st->shellui_pid = shellui_pid;
            st->applied = 1;
            snprintf(st->last_hex, sizeof(st->last_hex), "%s", cfg->accent_hex);
            st->last_glow = cfg->accent_glow;
            sc_log("OK", "accent: updated tokens %s (glow=%u%%) for SceShellUI pid=%u",
                   cfg->accent_hex, (unsigned)cfg->accent_glow, (unsigned)shellui_pid);
        }
    }
}
