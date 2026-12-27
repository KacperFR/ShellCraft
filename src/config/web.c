/* web.c -- Non-blocking HTTP server for ShellCraft Web UI (static buffers for PS5 safety). */
#include "web.h"
#include "../core/font_check.h"
#include "../ps5/log.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#ifdef HOST_TEST
int  sc_web_init(uint16_t port) { (void)port; return 0; }
void sc_web_poll(struct sc_config *cfg, struct sc_overlay_state *ov, struct sc_accent_state *ac) {
    (void)cfg; (void)ov; (void)ac;
}
int  sc_web_quit_requested(void) { return 0; }
void sc_web_shutdown(void) {}
#else

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include "../gen_ui_blob.h"

#define SC_MAX_FONT_UPLOAD (8u * 1024u * 1024u)

static int g_listen_fd = -1;
static int g_quit_req = 0;
static char g_hdr_buf[4096];
static char g_resp_buf[32768];
static char g_log_tmp[8192];

static int send_all(int fd, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0u;
    while (off < len) {
        ssize_t w = send(fd, p + off, len - off, 0);
        if (w < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                usleep(1000);
                continue;
            }
            return -1;
        }
        if (w == 0)
            return -1;
        off += (size_t)w;
    }
    return 0;
}

static void send_http(int fd, int code, const char *ctype, const void *body, size_t len) {
    char hdr[256];
    const char *status = (code == 200) ? "OK" : (code == 400) ? "Bad Request" : "Not Found";
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n",
        code, status, ctype, len);
    if (hn > 0)
        send_all(fd, hdr, (size_t)hn);
    if (body && len > 0u)
        send_all(fd, body, len);
}

static void json_escape(const char *src, char *dst, size_t dst_sz) {
    size_t di = 0u;
    if (!dst || dst_sz == 0u)
        return;
    while (src && *src && di + 3u < dst_sz) {
        unsigned char c = (unsigned char)*src++;
        if (c == '"' || c == '\\') {
            dst[di++] = '\\';
            dst[di++] = (char)c;
        } else if (c == '\n') {
            dst[di++] = '\\';
            dst[di++] = 'n';
        } else if (c == '\r') {
            continue;
        } else if (c >= 0x20u) {
            dst[di++] = (char)c;
        }
    }
    dst[di] = '\0';
}

static void sanitize_filename(const char *in, char *out, size_t out_sz) {
    size_t i = 0u;
    while (in && *in && *in != '&' && *in != ' ' && i + 1u < out_sz) {
        unsigned char c = (unsigned char)*in++;
        if (isalnum(c) || c == '.' || c == '-' || c == '_')
            out[i++] = (char)c;
    }
    out[i] = '\0';
    if (i == 0u)
        snprintf(out, out_sz, "custom.ttf");
}

static void handle_status(int fd, const struct sc_config *cfg,
                          const struct sc_overlay_state *ov) {
    static char fonts_json[4096];
    static char logs_esc[16384];
    DIR *d;
    struct dirent *ent;
    size_t foff = 0u;
    int first = 1;
    int n;

    fonts_json[0] = '[';
    foff = 1u;
    d = opendir(SC_FONT_DIR);
    if (d) {
        while ((ent = readdir(d)) != NULL && foff + 160u < sizeof(fonts_json)) {
            char esc[140];
            if (ent->d_name[0] == '.')
                continue;
            json_escape(ent->d_name, esc, sizeof(esc));
            foff += (size_t)snprintf(fonts_json + foff, sizeof(fonts_json) - foff,
                                     "%s\"%s\"", first ? "" : ",", esc);
            first = 0;
        }
        closedir(d);
    }
    snprintf(fonts_json + foff, sizeof(fonts_json) - foff, "]");

    sc_log_copy(g_log_tmp, sizeof(g_log_tmp));
    {
        FILE *uf = fopen(SC_DATA_DIR "/ui_mod.log", "r");
        if (uf) {
            char ubuf[2048];
            size_t un = fread(ubuf, 1u, sizeof(ubuf) - 1u, uf);
            fclose(uf);
            if (un > 0u) {
                size_t cur = strlen(g_log_tmp);
                ubuf[un] = '\0';
                if (cur + un + 16u < sizeof(g_log_tmp))
                    snprintf(g_log_tmp + cur, sizeof(g_log_tmp) - cur, "--- ui_mod ---\n%s", ubuf);
            }
        }
    }
    json_escape(g_log_tmp, logs_esc, sizeof(logs_esc));

    {
        int ui_hooked = 0;
        FILE *pf = fopen(SC_UI_PID_PATH, "r");
        if (pf) {
            unsigned long upid = 0ul;
            if (fscanf(pf, "%lu", &upid) == 1 && upid == (unsigned long)ov->shellui_pid && upid != 0ul)
                ui_hooked = 1;
            fclose(pf);
        }

        n = snprintf(g_resp_buf, sizeof(g_resp_buf),
            "{\"version\":\"%s\","
            "\"shellui_pid\":%u,"
            "\"ui_hooked\":%d,"
            "\"font_mounted\":%d,"
            "\"font_enabled\":%u,"
            "\"font_name\":\"%s\","
            "\"accent_enabled\":%u,"
            "\"accent_hex\":\"%s\","
            "\"accent_glow\":%u,"
            "\"crash_guard_count\":%u,"
            "\"fonts\":%s,"
            "\"logs\":\"%s\"}",
            SC_VERSION,
            (unsigned)ov->shellui_pid,
            ui_hooked,
            ov->font_mounted ? 1 : 0,
            (unsigned)cfg->font_enabled,
            cfg->font_name,
            (unsigned)cfg->accent_enabled,
            cfg->accent_hex,
            (unsigned)cfg->accent_glow,
            (unsigned)cfg->crash_guard_count,
            fonts_json,
            logs_esc);
    }
    if (n > 0)
        send_http(fd, 200, "application/json", g_resp_buf, (size_t)n);
}

static int parse_json_str(const char *body, const char *key, char *out, size_t out_sz) {
    char pat[64];
    const char *p, *q;
    size_t len;
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    p = strstr(body, pat);
    if (!p)
        return -1;
    p += strlen(pat);
    q = strchr(p, '"');
    if (!q)
        return -1;
    len = (size_t)(q - p);
    if (len >= out_sz)
        len = out_sz - 1u;
    memcpy(out, p, len);
    out[len] = '\0';
    return 0;
}

static int parse_json_uint(const char *body, const char *key, uint32_t *out) {
    char pat[64];
    const char *p;
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    p = strstr(body, pat);
    if (!p)
        return -1;
    p += strlen(pat);
    while (*p == ' ') p++;
    if (!isdigit((unsigned char)*p))
        return -1;
    *out = (uint32_t)strtoul(p, NULL, 10);
    return 0;
}

int sc_web_init(uint16_t port) {
    struct sockaddr_in sa;
    int opt = 1;
    int flags;

    g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen_fd < 0)
        return -1;
    setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons(port);
    if (bind(g_listen_fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 ||
        listen(g_listen_fd, 8) != 0) {
        close(g_listen_fd);
        g_listen_fd = -1;
        return -1;
    }
    flags = fcntl(g_listen_fd, F_GETFL, 0);
    if (flags >= 0)
        fcntl(g_listen_fd, F_SETFL, flags | O_NONBLOCK);
    sc_log("OK", "web: listening on port %u", (unsigned)port);
    return 0;
}

void sc_web_poll(struct sc_config *cfg,
                 struct sc_overlay_state *ov,
                 struct sc_accent_state *ac) {
    int cfd;
    ssize_t rn;
    char *hdr_end;
    size_t hdr_len, body_have = 0u, content_len = 0u;
    const char *cl;

    if (g_listen_fd < 0)
        return;

    cfd = accept(g_listen_fd, NULL, NULL);
    if (cfd < 0)
        return;

    /* Clear inherited O_NONBLOCK from g_listen_fd and apply 5s receive timeout */
    {
        int cflags = fcntl(cfd, F_GETFL, 0);
        struct timeval tv = { 5, 0 };
        if (cflags >= 0)
            fcntl(cfd, F_SETFL, cflags & ~O_NONBLOCK);
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    }

    /* Read until full HTTP header (\r\n\r\n) arrives */
    rn = 0;
    while ((size_t)rn < sizeof(g_hdr_buf) - 1u) {
        ssize_t r = recv(cfd, g_hdr_buf + rn, sizeof(g_hdr_buf) - 1u - (size_t)rn, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0)
            break;
        rn += r;
        g_hdr_buf[rn] = '\0';
        if (strstr(g_hdr_buf, "\r\n\r\n") != NULL)
            break;
    }
    if (rn <= 0) {
        close(cfd);
        return;
    }
    g_hdr_buf[rn] = '\0';

    hdr_end = strstr(g_hdr_buf, "\r\n\r\n");
    if (!hdr_end) {
        send_http(cfd, 400, "text/plain", "Bad Request", 11u);
        close(cfd);
        return;
    }
    hdr_len = (size_t)(hdr_end - g_hdr_buf) + 4u;
    body_have = (size_t)rn - hdr_len;

    cl = NULL;
    {
        const char *p = g_hdr_buf;
        while (p < hdr_end) {
            if (strncasecmp(p, "Content-Length:", 15) == 0) {
                cl = p;
                break;
            }
            const char *eol = strstr(p, "\r\n");
            if (!eol) break;
            p = eol + 2;
        }
    }
    if (cl)
        content_len = (size_t)strtoul(cl + 15, NULL, 10);

    if (strncmp(g_hdr_buf, "GET / ", 6) == 0 || strncmp(g_hdr_buf, "GET /index.html", 15) == 0) {
        send_http(cfd, 200, "text/html; charset=utf-8", SC_UI_HTML, sizeof(SC_UI_HTML));
    } else if (strncmp(g_hdr_buf, "GET /api/status", 15) == 0) {
        handle_status(cfd, cfg, ov);
    } else if (strncmp(g_hdr_buf, "POST /api/font/upload", 21) == 0) {
        char fname[128] = "custom.ttf";
        char err[128] = "";
        const char *q = strstr(g_hdr_buf, "name=");
        uint8_t *fbuf;
        size_t got = body_have;

        if (q && q < hdr_end)
            sanitize_filename(q + 5, fname, sizeof(fname));

        if (content_len == 0u || content_len > SC_MAX_FONT_UPLOAD) {
            send_http(cfd, 400, "application/json", "{\"ok\":false,\"err\":\"bad size\"}", 29u);
            close(cfd);
            return;
        }
        fbuf = (uint8_t *)malloc(content_len);
        if (!fbuf) {
            send_http(cfd, 400, "application/json", "{\"ok\":false,\"err\":\"oom\"}", 24u);
            close(cfd);
            return;
        }
        if (got > content_len)
            got = content_len;
        if (got > 0u)
            memcpy(fbuf, g_hdr_buf + hdr_len, got);
        while (got < content_len) {
            ssize_t r = recv(cfd, fbuf + got, content_len - got, 0);
            if (r < 0 && errno == EINTR)
                continue;
            if (r <= 0)
                break;
            got += (size_t)r;
        }

        if (got != content_len || sc_font_validate(fbuf, got, err, sizeof(err)) != 0) {
            int n = snprintf(g_resp_buf, sizeof(g_resp_buf),
                             "{\"ok\":false,\"err\":\"%s\"}", err[0] ? err : "upload failed");
            free(fbuf);
            send_http(cfd, 400, "application/json", g_resp_buf, (size_t)(n > 0 ? n : 0));
            close(cfd);
            return;
        }

        {
            char dst[256];
            FILE *fp;
            mkdir(SC_DATA_DIR, 0755);
            mkdir(SC_FONT_DIR, 0755);
            snprintf(dst, sizeof(dst), "%s/%s", SC_FONT_DIR, fname);
            fp = fopen(dst, "wb");
            if (!fp || fwrite(fbuf, 1u, got, fp) != got) {
                if (fp) fclose(fp);
                free(fbuf);
                send_http(cfd, 400, "application/json", "{\"ok\":false,\"err\":\"write failed\"}", 33u);
                close(cfd);
                return;
            }
            fclose(fp);
            free(fbuf);

            if (sc_overlay_stage_font(dst) == 0) {
                sc_overlay_unmount_all(ov);
                cfg->font_enabled = 1u;
                cfg->crash_guard_count = 0u;
                snprintf(cfg->font_name, sizeof(cfg->font_name), "%s", fname);
                sc_config_save(cfg);
                sc_overlay_tick(ov, cfg);
                send_http(cfd, 200, "application/json", "{\"ok\":true}", 11u);
            } else {
                send_http(cfd, 400, "application/json", "{\"ok\":false,\"err\":\"stage failed\"}", 33u);
            }
        }
    } else if (strncmp(g_hdr_buf, "POST /api/font/apply", 20) == 0) {
        const char *body = g_hdr_buf + hdr_len;
        uint32_t en = 1u;
        char fname[128] = "";
        parse_json_uint(body, "enabled", &en);
        if (en && parse_json_str(body, "name", fname, sizeof(fname)) == 0 && fname[0]) {
            char fpath[256];
            snprintf(fpath, sizeof(fpath), "%s/%s", SC_FONT_DIR, fname);
            sc_overlay_unmount_all(ov);
            if (sc_overlay_stage_font(fpath) == 0) {
                cfg->font_enabled = 1u;
                cfg->crash_guard_count = 0u;
                snprintf(cfg->font_name, sizeof(cfg->font_name), "%s", fname);
                sc_config_save(cfg);
                sc_overlay_tick(ov, cfg);
                send_http(cfd, 200, "application/json", "{\"ok\":true}", 11u);
            } else {
                send_http(cfd, 400, "application/json", "{\"ok\":false,\"err\":\"font missing\"}", 33u);
            }
        } else {
            cfg->font_enabled = 0u;
            sc_config_save(cfg);
            sc_overlay_unmount_all(ov);
            send_http(cfd, 200, "application/json", "{\"ok\":true}", 11u);
        }
    } else if (strncmp(g_hdr_buf, "POST /api/accent", 16) == 0) {
        const char *body = g_hdr_buf + hdr_len;
        uint32_t en = cfg->accent_enabled;
        uint32_t glow = cfg->accent_glow;
        char hex[16] = "";
        uint8_t r, g, b;

        parse_json_uint(body, "enabled", &en);
        parse_json_uint(body, "glow", &glow);
        if (parse_json_str(body, "hex", hex, sizeof(hex)) == 0 &&
            sc_parse_hex_rgb(hex, &r, &g, &b) == 0) {
            snprintf(cfg->accent_hex, sizeof(cfg->accent_hex), "#%02X%02X%02X", r, g, b);
        }
        cfg->accent_enabled = en ? 1u : 0u;
        cfg->accent_glow = (glow <= 100u) ? glow : 100u;
        sc_config_save(cfg);
        sc_accent_tick(ac, cfg, ov->shellui_pid);
        send_http(cfd, 200, "application/json", "{\"ok\":true}", 11u);
    } else if (strncmp(g_hdr_buf, "POST /api/reset", 15) == 0) {
        cfg->font_enabled = 0u;
        cfg->accent_enabled = 0u;
        cfg->crash_guard_count = 0u;
        sc_config_save(cfg);
        sc_overlay_unmount_all(ov);
        sc_accent_tick(ac, cfg, ov->shellui_pid);
        send_http(cfd, 200, "application/json", "{\"ok\":true}", 11u);
    } else if (strncmp(g_hdr_buf, "POST /api/quit", 14) == 0) {
        g_quit_req = 1;
        send_http(cfd, 200, "application/json", "{\"ok\":true}", 11u);
    } else {
        send_http(cfd, 404, "text/plain", "Not Found", 9u);
    }

    close(cfd);
}

int sc_web_quit_requested(void) {
    return g_quit_req;
}

void sc_web_shutdown(void) {
    if (g_listen_fd >= 0) {
        close(g_listen_fd);
        g_listen_fd = -1;
    }
}

#endif
