/* shell_overlay.c -- SceShellUI (NPXS40087) sandbox nullfs font overlay & crash guard. */
#include "shell_overlay.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HOST_TEST

void sc_overlay_init(struct sc_overlay_state *st) {
    if (st) memset(st, 0, sizeof(*st));
}
int sc_overlay_stage_font(const char *font_path) {
    (void)font_path;
    return 0;
}
void sc_overlay_tick(struct sc_overlay_state *st, struct sc_config *cfg) {
    (void)st; (void)cfg;
}
void sc_overlay_unmount_all(struct sc_overlay_state *st) {
    if (st) st->font_mounted = 0;
}

#else

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>

extern int sceKernelGetAppInfo(pid_t pid, void *info);

static unsigned long now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0ul;
    return (unsigned long)ts.tv_sec * 1000ul + (unsigned long)(ts.tv_nsec / 1000000l);
}

static uint32_t find_shellui_pid(int *out_closing) {
    int mib[3] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC };
    size_t len = 0;
    uint8_t *buf, *p;
    uint32_t found = 0u;

    if (out_closing) *out_closing = 0;
    if (sysctl(mib, 3, NULL, &len, NULL, 0) != 0 || len == 0u)
        return 0u;
    len += len / 4u + 4096u;
    buf = (uint8_t *)malloc(len);
    if (!buf)
        return 0u;
    if (sysctl(mib, 3, buf, &len, NULL, 0) != 0) {
        free(buf);
        return 0u;
    }

    for (p = buf; p + sizeof(struct kinfo_proc) <= buf + len;) {
        const struct kinfo_proc *ki = (const struct kinfo_proc *)p;
        if (ki->ki_structsize < (int)sizeof(struct kinfo_proc))
            break;
        if (ki->ki_pid > 0 && strcmp(ki->ki_comm, "SceShellUI") == 0) {
            found = (uint32_t)ki->ki_pid;
            if (out_closing)
                *out_closing = (ki->ki_stat == SZOMB || (ki->ki_flag & P_WEXIT) != 0) ? 1 : 0;
            break;
        }
        p += (size_t)ki->ki_structsize;
    }
    free(buf);
    return found;
}

static int ends_with_str(const char *s, const char *tail) {
    size_t sl = strlen(s), tl = strlen(tail);
    return (sl >= tl && strcmp(s + sl - tl, tail) == 0);
}

static uint32_t find_shellui_sandbox_fonts(char out[][256], uint32_t max_out) {
    struct statfs *sf = NULL;
    int n = getmntinfo(&sf, MNT_NOWAIT);
    int i;
    uint32_t count = 0u;

    if (n > 0 && sf) {
        for (i = 0; i < n && count < max_out; i++) {
            if (strncmp(sf[i].f_mntonname, "/mnt/sandbox/NPXS40087_", 23) == 0 &&
                (strcmp(sf[i].f_mntfromname, "/preinst/common/font") == 0 ||
                 ends_with_str(sf[i].f_mntonname, "/common/font"))) {
                uint32_t j;
                int dup = 0;
                for (j = 0u; j < count; j++) {
                    if (strcmp(out[j], sf[i].f_mntonname) == 0) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup) {
                    snprintf(out[count], 256, "%s", sf[i].f_mntonname);
                    count++;
                }
            }
        }
    }

    if (count == 0u)
        sc_log("WARN", "overlay: could not find NPXS40087 /common/font sandbox mounts");
    return count;
}

static int copy_file(const char *src, const char *dst) {
    int in_fd = open(src, O_RDONLY);
    int out_fd;
    uint8_t buf[16384];
    ssize_t r;

    if (in_fd < 0)
        return -1;
    out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        close(in_fd);
        return -1;
    }
    while ((r = read(in_fd, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < r) {
            ssize_t w = write(out_fd, buf + off, (size_t)(r - off));
            if (w <= 0) {
                close(in_fd);
                close(out_fd);
                return -1;
            }
            off += w;
        }
    }
    close(in_fd);
    close(out_fd);
    return (r < 0) ? -1 : 0;
}

int sc_overlay_stage_font(const char *font_path) {
    DIR *d;
    struct dirent *ent;
    static const char *const k_replace[] = {
        "SST-Light.otf",
        "SST-Bold.otf",
        "SST-Roman.otf",
        "SST-Medium.otf",
        NULL
    };
    size_t i;

    if (!font_path || !font_path[0])
        return -1;

    mkdir(SC_DATA_DIR, 0755);
    mkdir(SC_ACTIVE_FONT_DIR, 0755);

    /* Symlink stock /preinst/common/font entries so non-Latin fonts stay intact */
    d = opendir("/preinst/common/font");
    if (d) {
        while ((ent = readdir(d)) != NULL) {
            char src[300], dst[300];
            if (ent->d_name[0] == '.')
                continue;
            snprintf(src, sizeof(src), "/preinst/common/font/%s", ent->d_name);
            snprintf(dst, sizeof(dst), "%s/%s", SC_ACTIVE_FONT_DIR, ent->d_name);
            unlink(dst);
            symlink(src, dst);
        }
        closedir(d);
    }

    /* Place user's validated font onto the Latin SST weights ShellUI maps */
    for (i = 0u; k_replace[i] != NULL; i++) {
        char dst[300];
        snprintf(dst, sizeof(dst), "%s/%s", SC_ACTIVE_FONT_DIR, k_replace[i]);
        unlink(dst);
        if (copy_file(font_path, dst) != 0) {
            sc_log("WARN", "overlay: failed copying font to %s", dst);
            return -1;
        }
    }
    sc_log("OK", "overlay: staged font %s into %s", font_path, SC_ACTIVE_FONT_DIR);
    return 0;
}

static int mount_nullfs(const char *target_dir, const char *mount_point) {
    struct iovec iov[6];
    char fstype[] = "nullfs";
    char k_fstype[] = "fstype";
    char k_fspath[] = "fspath";
    char k_from[]   = "from";

    iov[0].iov_base = k_fstype;             iov[0].iov_len = sizeof(k_fstype);
    iov[1].iov_base = fstype;               iov[1].iov_len = sizeof(fstype);
    iov[2].iov_base = k_fspath;             iov[2].iov_len = sizeof(k_fspath);
    iov[3].iov_base = (void *)mount_point;  iov[3].iov_len = strlen(mount_point) + 1u;
    iov[4].iov_base = k_from;               iov[4].iov_len = sizeof(k_from);
    iov[5].iov_base = (void *)target_dir;   iov[5].iov_len = strlen(target_dir) + 1u;

    return nmount(iov, 6, MNT_RDONLY | MNT_NOSUID);
}

void sc_overlay_init(struct sc_overlay_state *st) {
    if (st)
        memset(st, 0, sizeof(*st));
}

void sc_overlay_unmount_all(struct sc_overlay_state *st) {
    uint32_t i;
    if (!st)
        return;
    for (i = 0u; i < st->mount_count && i < SC_MAX_FONT_MOUNTS; i++) {
        if (st->sandbox_font_dirs[i][0] && unmount(st->sandbox_font_dirs[i], MNT_FORCE) == 0)
            sc_log("INFO", "overlay: unmounted %s", st->sandbox_font_dirs[i]);
        st->sandbox_font_dirs[i][0] = '\0';
    }
    st->mount_count = 0u;
    st->font_mounted = 0;
}

void sc_overlay_tick(struct sc_overlay_state *st, struct sc_config *cfg) {
    static unsigned long s_mount_t0_ms = 0ul;
    static uint32_t s_tried_pid = 0u;
    int closing = 0;
    uint32_t pid;

    if (!st || !cfg)
        return;

    pid = find_shellui_pid(&closing);
    if (pid == 0u || closing) {
        if (st->font_mounted) {
            unsigned long up = now_ms() - s_mount_t0_ms;
            sc_overlay_unmount_all(st);
            if (cfg->font_enabled && up > 0ul && up < 20000ul) {
                cfg->crash_guard_count++;
                if (cfg->crash_guard_count >= 2u) {
                    cfg->font_enabled = 0u;
                    sc_log("WARN", "crash_guard: ShellUI exited twice in <20s; disabled custom font");
                }
                sc_config_save(cfg);
            }
        }
        st->shellui_pid = 0u;
        s_tried_pid = 0u;
        return;
    }

    if (pid != st->shellui_pid) {
        if (st->font_mounted)
            sc_overlay_unmount_all(st);
        st->shellui_pid = pid;
        s_tried_pid = 0u;
        sc_log("INFO", "overlay: attached to SceShellUI pid=%u", (unsigned)pid);
    }

    if (!cfg->font_enabled) {
        if (st->font_mounted)
            sc_overlay_unmount_all(st);
        s_tried_pid = 0u;
        return;
    }

    if (!st->font_mounted) {
        char dirs[SC_MAX_FONT_MOUNTS][256];
        uint32_t n, i, ok = 0u;
        if (s_tried_pid == st->shellui_pid)
            return;
        s_tried_pid = st->shellui_pid;

        memset(dirs, 0, sizeof(dirs));
        n = find_shellui_sandbox_fonts(dirs, SC_MAX_FONT_MOUNTS);
        for (i = 0u; i < n; i++) {
            if (mount_nullfs(SC_ACTIVE_FONT_DIR, dirs[i]) == 0) {
                snprintf(st->sandbox_font_dirs[ok], 256, "%s", dirs[i]);
                ok++;
                sc_log("OK", "overlay: mounted custom font onto %s", dirs[i]);
            } else {
                sc_log("WARN", "overlay: nmount nullfs failed on %s (%s)",
                       dirs[i], strerror(errno));
            }
        }
        st->mount_count = ok;
        if (ok > 0u) {
            st->font_mounted = 1;
            s_mount_t0_ms = now_ms();
        }
    }
}

#endif
