/* config.c -- ShellCraft key=value config persistence & hex color validation. */
#include "config.h"
#include "../ps5/log.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef HOST_TEST
#include <sys/stat.h>
#endif

void sc_config_defaults(struct sc_config *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->web_port       = SC_WEB_PORT;
    cfg->font_enabled   = 0u;
    cfg->accent_enabled = 0u;
    snprintf(cfg->accent_hex, sizeof(cfg->accent_hex), "#00D4FF");
    cfg->accent_glow    = 75u;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

int sc_parse_hex_rgb(const char *hex, uint8_t *r, uint8_t *g, uint8_t *b) {
    int hi, lo;
    uint8_t vals[3];
    size_t i;

    if (!hex)
        return -1;
    if (hex[0] == '#')
        hex++;
    if (strlen(hex) != 6u)
        return -1;
    for (i = 0; i < 3u; i++) {
        hi = hex_nibble(hex[i * 2u]);
        lo = hex_nibble(hex[i * 2u + 1u]);
        if (hi < 0 || lo < 0)
            return -1;
        vals[i] = (uint8_t)((hi << 4) | lo);
    }
    if (r) *r = vals[0];
    if (g) *g = vals[1];
    if (b) *b = vals[2];
    return 0;
}

int sc_config_load(struct sc_config *cfg) {
    FILE *f;
    char line[256];

    sc_config_defaults(cfg);
    f = fopen(SC_CFG_PATH, "r");
    if (!f)
        return 0;

    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        char *val;
        size_t len;
        if (!eq)
            continue;
        *eq = '\0';
        val = eq + 1;
        len = strlen(val);
        while (len > 0u && (val[len - 1u] == '\n' || val[len - 1u] == '\r'))
            val[--len] = '\0';

        if (strcmp(line, "web_port") == 0) {
            unsigned long p = strtoul(val, NULL, 10);
            if (p >= 1024ul && p <= 65535ul)
                cfg->web_port = (uint32_t)p;
        } else if (strcmp(line, "font_enabled") == 0) {
            cfg->font_enabled = strtoul(val, NULL, 10) ? 1u : 0u;
        } else if (strcmp(line, "font_name") == 0) {
            snprintf(cfg->font_name, sizeof(cfg->font_name), "%s", val);
        } else if (strcmp(line, "accent_enabled") == 0) {
            cfg->accent_enabled = strtoul(val, NULL, 10) ? 1u : 0u;
        } else if (strcmp(line, "accent_hex") == 0) {
            uint8_t r, g, b;
            if (sc_parse_hex_rgb(val, &r, &g, &b) == 0)
                snprintf(cfg->accent_hex, sizeof(cfg->accent_hex), "#%02X%02X%02X", r, g, b);
        } else if (strcmp(line, "accent_glow") == 0) {
            unsigned long g = strtoul(val, NULL, 10);
            cfg->accent_glow = (g <= 100ul) ? (uint32_t)g : 100u;
        } else if (strcmp(line, "crash_guard_count") == 0) {
            cfg->crash_guard_count = (uint32_t)strtoul(val, NULL, 10);
        } else if (strcmp(line, "gen") == 0) {
            cfg->gen = (uint32_t)strtoul(val, NULL, 10);
        }
    }
    fclose(f);
    return 1;
}

int sc_config_save(struct sc_config *cfg) {
    FILE *f;
#ifndef HOST_TEST
    mkdir(SC_DATA_DIR, 0755);
    mkdir(SC_FONT_DIR, 0755);
#endif
    cfg->gen++;
    f = fopen(SC_CFG_PATH, "w");
    if (!f) {
        sc_log("WARN", "config: failed writing %s", SC_CFG_PATH);
        return -1;
    }
    fprintf(f, "web_port=%u\n", (unsigned)cfg->web_port);
    fprintf(f, "font_enabled=%u\n", (unsigned)cfg->font_enabled);
    fprintf(f, "font_name=%s\n", cfg->font_name);
    fprintf(f, "accent_enabled=%u\n", (unsigned)cfg->accent_enabled);
    fprintf(f, "accent_hex=%s\n", cfg->accent_hex);
    fprintf(f, "accent_glow=%u\n", (unsigned)cfg->accent_glow);
    fprintf(f, "crash_guard_count=%u\n", (unsigned)cfg->crash_guard_count);
    fprintf(f, "gen=%u\n", (unsigned)cfg->gen);
    fclose(f);
    return 0;
}
