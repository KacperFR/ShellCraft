/* web.h -- Non-blocking HTTP server for ShellCraft Web UI (port 6280). */
#ifndef SC_WEB_H
#define SC_WEB_H

#include "config.h"
#include "../ps5/shell_overlay.h"
#include "../ps5/shell_accent.h"

int  sc_web_init(uint16_t port);
void sc_web_poll(struct sc_config *cfg,
                 struct sc_overlay_state *ov,
                 struct sc_accent_state *ac);
int  sc_web_quit_requested(void);
void sc_web_shutdown(void);

#endif /* SC_WEB_H */
