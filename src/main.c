/* main.c -- ShellCraft PS5 Shell Customizer (FW 14.00-14.42 / ElNino). */
#include "config/config.h"
#include "config/web.h"
#include "ps5/log.h"
#include "ps5/pt_inject.h"
#include "ps5/tile.h"
#include "ps5/shell_overlay.h"
#include "ps5/shell_accent.h"

#include <signal.h>
#include <stdio.h>
#include <unistd.h>

#ifndef HOST_TEST
#include <arpa/inet.h>
#include <netinet/in.h>
#include <ps5/kernel.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include "gen_ui_mod_blob.h"

static void request_previous_quit(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa;
    static const char req[] = "POST /api/quit HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    if (fd < 0)
        return;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons(port);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
        send(fd, req, sizeof(req) - 1u, 0);
        usleep(250000);
    }
    close(fd);
}

static void kill_previous_instance(uint16_t port) {
    int mib[3] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC };
    size_t len = 0;
    uint8_t *buf, *p;
    pid_t self = getpid();

    request_previous_quit(port);

    if (sysctl(mib, 3, NULL, &len, NULL, 0) != 0 || len == 0u)
        return;
    len += len / 4u + 4096u;
    buf = (uint8_t *)malloc(len);
    if (!buf)
        return;
    if (sysctl(mib, 3, buf, &len, NULL, 0) == 0) {
        for (p = buf; p + sizeof(struct kinfo_proc) <= buf + len;) {
            const struct kinfo_proc *ki = (const struct kinfo_proc *)p;
            if (ki->ki_structsize < (int)sizeof(struct kinfo_proc))
                break;
            if (ki->ki_pid > 0 && ki->ki_pid != self &&
                strncmp(ki->ki_comm, "ShellCraft", 10) == 0) {
                kill(ki->ki_pid, SIGTERM);
                usleep(200000);
            }
            p += (size_t)ki->ki_structsize;
        }
    }
    free(buf);
}

static uint32_t read_ui_mod_pid(void) {
    FILE *f = fopen(SC_UI_PID_PATH, "r");
    uint32_t p = 0u;
    if (f) {
        unsigned long v = 0ul;
        if (fscanf(f, "%lu", &v) == 1)
            p = (uint32_t)v;
        fclose(f);
    }
    return p;
}

static void unload_old_ui_mod(void) {
    FILE *f;
    int wait_i;
    if (read_ui_mod_pid() == 0u)
        return;
    f = fopen(SC_DATA_DIR "/ui_quit", "w");
    if (f) fclose(f);
    for (wait_i = 0; wait_i < 20; wait_i++) {
        usleep(100000);
        if (read_ui_mod_pid() == 0u)
            break;
    }
    unlink(SC_DATA_DIR "/ui_quit");
}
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
    uint32_t injected_pid = 0u;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    sc_config_load(&cfg);

#ifndef HOST_TEST
    kill_previous_instance((uint16_t)cfg.web_port);
#endif
    sc_log_init();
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

    /* Ensure config.cfg exists on disk for ui_mod */
    sc_config_save(&cfg);
    sc_overlay_tick(&ov, &cfg);
    sc_accent_tick(&ac, &cfg, ov.shellui_pid);

#ifndef HOST_TEST
    if (ov.shellui_pid != 0u) {
        unload_old_ui_mod();
        if (sc_pt_inject_elf(ov.shellui_pid, SC_UI_MOD_ELF, sizeof(SC_UI_MOD_ELF)) == 0)
            injected_pid = ov.shellui_pid;
    }
#else
    (void)injected_pid;
#endif

    while (!g_quit && !sc_web_quit_requested()) {
        sc_web_poll(&cfg, &ov, &ac);
        if ((tick % 10u) == 0u) {
            sc_overlay_tick(&ov, &cfg);
            sc_accent_tick(&ac, &cfg, ov.shellui_pid);
#ifndef HOST_TEST
            if (ov.shellui_pid != 0u && ov.shellui_pid != injected_pid) {
                unload_old_ui_mod();
                if (sc_pt_inject_elf(ov.shellui_pid, SC_UI_MOD_ELF, sizeof(SC_UI_MOD_ELF)) == 0)
                    injected_pid = ov.shellui_pid;
            }
#endif
        }
        tick++;
        usleep(50000); /* 50 ms */
    }

#ifndef HOST_TEST
    unload_old_ui_mod();
#endif
    sc_overlay_unmount_all(&ov);
    sc_web_shutdown();
    sc_log("INFO", "ShellCraft exiting cleanly");
    return 0;
}
