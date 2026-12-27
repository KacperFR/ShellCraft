/* config.h -- ShellCraft runtime configuration & persistence (FW 14.00-14.42). */
#ifndef SC_CONFIG_H
#define SC_CONFIG_H

#include <stdint.h>

#define SC_VERSION   "0.2.0"
#define SC_TILE_ID   "SHLC00001"
#define SC_DATA_DIR  "/data/shellcraft"
#define SC_FONT_DIR  "/data/shellcraft/fonts"
#define SC_ACTIVE_FONT_DIR "/data/shellcraft/active_font"
#define SC_CFG_PATH  "/data/shellcraft/config.cfg"
#define SC_UI_PID_PATH "/data/shellcraft/ui_mod.pid"
#define SC_WEB_PORT  6280u

struct sc_config {
    uint32_t web_port;
    uint32_t font_enabled;      /* 0 = stock, 1 = custom font active */
    char     font_name[128];    /* filename inside SC_FONT_DIR */
    uint32_t accent_enabled;    /* 0 = stock, 1 = custom accent color active */
    char     accent_hex[16];    /* "#RRGGBB" */
    uint32_t accent_glow;       /* 0..100 focus ring glow intensity */
    uint32_t crash_guard_count; /* consecutive fast ShellUI exits */
    uint32_t gen;               /* monotonic save counter for live UI reload */
};

void sc_config_defaults(struct sc_config *cfg);
int  sc_config_load(struct sc_config *cfg);
int  sc_config_save(struct sc_config *cfg);
int  sc_parse_hex_rgb(const char *hex, uint8_t *r, uint8_t *g, uint8_t *b);

#endif /* SC_CONFIG_H */
