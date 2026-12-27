/* shell_overlay.h -- SceShellUI (NPXS40087) sandbox nullfs font overlay & crash guard. */
#ifndef SC_SHELL_OVERLAY_H
#define SC_SHELL_OVERLAY_H

#include "../config/config.h"
#include <stdint.h>

#define SC_MAX_FONT_MOUNTS 8u

struct sc_overlay_state {
    uint32_t shellui_pid;
    int      font_mounted;
    uint32_t mount_count;
    char     sandbox_font_dirs[SC_MAX_FONT_MOUNTS][256];
};

void sc_overlay_init(struct sc_overlay_state *st);
int  sc_overlay_stage_font(const char *font_path);
void sc_overlay_tick(struct sc_overlay_state *st, struct sc_config *cfg);
void sc_overlay_unmount_all(struct sc_overlay_state *st);

#endif /* SC_SHELL_OVERLAY_H */
