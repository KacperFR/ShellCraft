/* test_shellcraft.c -- Host ASan/UBSan tests for ShellCraft core logic. */
#include "../core/font_check.h"
#include "../config/config.h"
#include "../ps5/log.h"
#include "../ps5/shell_accent.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void build_minimal_valid_ttf(uint8_t *buf, size_t *out_len) {
    /* Minimal valid SFNT TTF with 9 required tables + format-4 cmap covering 0x20..0x7E */
    static const char *const tags[10] = {
        "CFF ", "OS/2", "cmap", "head", "hhea", "hmtx", "maxp", "name", "post", NULL
    };
    uint32_t off = 12u + 9u * 16u;
    size_t i;

    memset(buf, 0, 512);
    /* SFNT 0x00010000, numTables = 9 */
    buf[0] = 0x00; buf[1] = 0x01; buf[2] = 0x00; buf[3] = 0x00;
    buf[4] = 0x00; buf[5] = 0x09;

    for (i = 0u; i < 9u; i++) {
        uint8_t *rec = buf + 12u + i * 16u;
        uint32_t tlen = (strcmp(tags[i], "cmap") == 0) ? 36u : 4u;
        memcpy(rec, tags[i], 4u);
        rec[8]  = (uint8_t)(off >> 24);
        rec[9]  = (uint8_t)(off >> 16);
        rec[10] = (uint8_t)(off >> 8);
        rec[11] = (uint8_t)(off);
        rec[12] = (uint8_t)(tlen >> 24);
        rec[13] = (uint8_t)(tlen >> 16);
        rec[14] = (uint8_t)(tlen >> 8);
        rec[15] = (uint8_t)(tlen);

        if (strcmp(tags[i], "cmap") == 0) {
            uint8_t *cm = buf + off;
            /* version 0, numTables = 1, subtable offset = 12 */
            cm[3] = 1;
            cm[11] = 12;
            /* format 4 subtable at cm + 12 (len 24 bytes -> 1 segment) */
            cm[12] = 0; cm[13] = 4;      /* format 4 */
            cm[14] = 0; cm[15] = 24;     /* length */
            cm[18] = 0; cm[19] = 2;      /* segCountX2 = 2 (1 segment) */
            /* endCode[0] = 0x007E at +14 from subtable */
            cm[26] = 0x00; cm[27] = 0x7E;
            /* startCode[0] = 0x0020 at +18 from subtable */
            cm[30] = 0x00; cm[31] = 0x20;
        }
        off += tlen;
    }
    *out_len = off;
}

int main(void) {
    struct sc_config cfg;
    uint8_t ttf[512];
    size_t ttf_len = 0u;
    uint8_t r = 0, g = 0, b = 0;
    char err[128];

    sc_log_init();
    sc_log("INFO", "host test start");

    sc_config_defaults(&cfg);
    assert(cfg.web_port == SC_WEB_PORT);
    assert(sc_parse_hex_rgb("#00D4FF", &r, &g, &b) == 0);
    assert(r == 0x00 && g == 0xD4 && b == 0xFF);
    assert(sc_parse_hex_rgb("bad", &r, &g, &b) != 0);

    /* Reject garbage, WOFF, TTC */
    assert(sc_font_validate((const uint8_t *)"wOFF1234567890", 14u, err, sizeof(err)) != 0);
    assert(sc_font_validate((const uint8_t *)"ttcf1234567890", 14u, err, sizeof(err)) != 0);

    /* Accept valid minimal SFNT font with ASCII cmap */
    build_minimal_valid_ttf(ttf, &ttf_len);
    assert(sc_font_validate(ttf, ttf_len, err, sizeof(err)) == 0);

    /* Reject when ASCII coverage is broken */
    ttf[12u + 2u * 16u + 15u] = 0; /* corrupt endCode */
    /* Find cmap endCode byte (0x7E) and shrink to 0x50 */
    for (size_t k = 0; k < ttf_len; k++) {
        if (ttf[k] == 0x7E) ttf[k] = 0x50;
    }
    assert(sc_font_validate(ttf, ttf_len, err, sizeof(err)) != 0);

    printf("ALL SHELLCRAFT HOST TESTS PASSED\n");
    return 0;
}
