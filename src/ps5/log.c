/* log.c -- Ring-buffered logger + /data/shellcraft/shellcraft.log. */
#include "log.h"
#include "../config/config.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifndef HOST_TEST
#include <sys/stat.h>
#endif

#define SC_LOG_RING_CAP 8192u

static char   g_ring[SC_LOG_RING_CAP];
static size_t g_ring_len = 0u;
static FILE  *g_log_fp = NULL;

void sc_log_init(void) {
#ifndef HOST_TEST
    mkdir(SC_DATA_DIR, 0755);
    g_log_fp = fopen(SC_DATA_DIR "/shellcraft.log", "w");
#endif
    g_ring_len = 0u;
    g_ring[0] = '\0';
}

void sc_log(const char *lvl, const char *fmt, ...) {
    char msg[512];
    char line[576];
    va_list ap;
    int n;
    struct timespec ts;
    unsigned long ms = 0ul;

    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        ms = (unsigned long)ts.tv_sec * 1000ul + (unsigned long)(ts.tv_nsec / 1000000l);

    n = snprintf(line, sizeof(line), "[%6lu.%03lu] %-4s %s\n", ms / 1000ul, ms % 1000ul, lvl ? lvl : "INFO", msg);
    if (n <= 0)
        return;
    if ((size_t)n >= sizeof(line))
        n = (int)sizeof(line) - 1;

    if (g_log_fp) {
        fwrite(line, 1u, (size_t)n, g_log_fp);
        fflush(g_log_fp);
    }

    if ((size_t)n >= SC_LOG_RING_CAP - 1u) {
        memcpy(g_ring, line + n - (SC_LOG_RING_CAP - 1u), SC_LOG_RING_CAP - 1u);
        g_ring_len = SC_LOG_RING_CAP - 1u;
    } else {
        if (g_ring_len + (size_t)n >= SC_LOG_RING_CAP) {
            size_t drop = (g_ring_len + (size_t)n) - (SC_LOG_RING_CAP - 1u);
            memmove(g_ring, g_ring + drop, g_ring_len - drop);
            g_ring_len -= drop;
        }
        memcpy(g_ring + g_ring_len, line, (size_t)n);
        g_ring_len += (size_t)n;
    }
    g_ring[g_ring_len] = '\0';
}

void sc_log_copy(char *dst, size_t dst_sz) {
    size_t copy_n;
    if (!dst || dst_sz == 0u)
        return;
    copy_n = (g_ring_len < dst_sz - 1u) ? g_ring_len : (dst_sz - 1u);
    memcpy(dst, g_ring, copy_n);
    dst[copy_n] = '\0';
}
