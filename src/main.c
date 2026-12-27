/* main.c -- ShellCraft PS5 Shell Customizer (FW 14.00-14.42 / ElNino). */
#include "config/config.h"
#include "config/web.h"
#include "ps5/log.h"
#include "ps5/tile.h"
#include "ps5/shell_overlay.h"
#include "ps5/shell_accent.h"

#include <signal.h>
#include <stdio.h>
#include <unistd.h>

#ifndef HOST_TEST
#include <ps5/kernel.h>
#endif

static volatile sig_atomic_t g_quit = 0;

static void on_sig(int sig) {
    (void)sig;
    g_quit = 1;
}

int main(void) {
    struct sc_config cfg;
    struct sc_overlay_state ov;
    struct sc_accent_state ac;
    unsigned int tick = 0u;
    uint32_t fw = 0u;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    sc_log_init();
    sc_config_load(&cfg);
    sc_overlay_init(&ov);
    sc_accent_init(&ac);

#ifndef HOST_TEST
    fw = kernel_get_fw_version();
#endif
    sc_log("OK", "ShellCraft v%s started (FW %x.%02x, web port %u)",
           SC_VERSION, fw >> 24, (fw >> 16) & 0xffu, (unsigned)cfg.web_port);

    if (cfg.font_enabled && cfg.font_name[0]) {
        char fpath[256];
        snprintf(fpath, sizeof(fpath), "%s/%s", SC_FONT_DIR, cfg.font_name);
        sc_overlay_stage_font(fpath);
    }

    sc_tile_register((uint16_t)cfg.web_port);
    if (sc_web_init((uint16_t)cfg.web_port) != 0)
        sc_log("WARN", "web: failed binding port %u", (unsigned)cfg.web_port);

    while (!g_quit) {
        sc_web_poll(&cfg, &ov, &ac);
        if ((tick % 10u) == 0u) {
            sc_overlay_tick(&ov, &cfg);
            sc_accent_tick(&ac, &cfg, ov.shellui_pid);
        }
        tick++;
        usleep(50000); /* 50 ms */
    }

    sc_overlay_unmount_all(&ov);
    sc_web_shutdown();
    sc_log("INFO", "ShellCraft exiting cleanly");
    return 0;
}
