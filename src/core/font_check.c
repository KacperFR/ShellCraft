/* font_check.c -- Strict SFNT (TTF/OTF) validator so bad fonts never crash SceShellUI. */
#include "font_check.h"

#include <stdio.h>
#include <string.h>

static uint16_t be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static uint32_t tag4(const char s[4]) {
    return ((uint32_t)(uint8_t)s[0] << 24) | ((uint32_t)(uint8_t)s[1] << 16) |
           ((uint32_t)(uint8_t)s[2] << 8)  | (uint32_t)(uint8_t)s[3];
}

static int cmap_fmt4_covers_ascii(const uint8_t *sub, size_t sub_len) {
    uint16_t seg_count_x2, seg_count, i;
    const uint8_t *end_codes, *start_codes;
    uint32_t cp;

    if (sub_len < 16u)
        return 0;
    seg_count_x2 = be16(sub + 6u);
    if ((seg_count_x2 & 1u) != 0u || seg_count_x2 == 0u)
        return 0;
    seg_count = (uint16_t)(seg_count_x2 / 2u);
    if (16u + (size_t)seg_count * 8u > sub_len)
        return 0;

    end_codes   = sub + 14u;
    start_codes = sub + 16u + (size_t)seg_count * 2u;

    for (cp = 0x20u; cp <= 0x7Eu; cp++) {
        int covered = 0;
        for (i = 0; i < seg_count; i++) {
            uint16_t ec = be16(end_codes + (size_t)i * 2u);
            uint16_t sc = be16(start_codes + (size_t)i * 2u);
            if (cp >= sc && cp <= ec) {
                covered = 1;
                break;
            }
        }
        if (!covered)
            return 0;
    }
    return 1;
}

static int cmap_fmt12_covers_ascii(const uint8_t *sub, size_t sub_len) {
    uint32_t num_groups, i, cp;
    if (sub_len < 16u)
        return 0;
    num_groups = be32(sub + 12u);
    if (num_groups > 65536u || 16u + (size_t)num_groups * 12u > sub_len)
        return 0;

    for (cp = 0x20u; cp <= 0x7Eu; cp++) {
        int covered = 0;
        for (i = 0; i < num_groups; i++) {
            const uint8_t *g = sub + 16u + (size_t)i * 12u;
            uint32_t sc = be32(g);
            uint32_t ec = be32(g + 4u);
            if (cp >= sc && cp <= ec) {
                covered = 1;
                break;
            }
        }
        if (!covered)
            return 0;
    }
    return 1;
}

int sc_font_validate(const uint8_t *data, size_t len, char *err_buf, size_t err_sz) {
    uint32_t sfnt, num_tables, i, j;
    uint32_t cmap_off = 0u, cmap_len = 0u;
    int has_cmap = 0, has_head = 0, has_hhea = 0, has_hmtx = 0;
    int has_maxp = 0, has_name = 0, has_os2  = 0, has_post = 0;
    int has_glyf = 0, has_loca = 0, has_cff  = 0;
    uint32_t seen_tags[128];

    if (err_buf && err_sz > 0u)
        err_buf[0] = '\0';

    if (!data || len < 12u || len > 32u * 1024u * 1024u) {
        if (err_buf) snprintf(err_buf, err_sz, "invalid font size");
        return -1;
    }

    sfnt = be32(data);
    if (sfnt == tag4("ttcf")) {
        if (err_buf) snprintf(err_buf, err_sz, "font collections (.ttc) are not supported");
        return -1;
    }
    if (sfnt == tag4("wOFF") || sfnt == tag4("wOF2")) {
        if (err_buf) snprintf(err_buf, err_sz, "WOFF/WOFF2 fonts are not supported; upload .ttf or .otf");
        return -1;
    }
    if (sfnt != 0x00010000u && sfnt != tag4("OTTO")) {
        if (err_buf) snprintf(err_buf, err_sz, "not a valid TrueType or OpenType font");
        return -1;
    }

    num_tables = be16(data + 4u);
    if (num_tables == 0u || num_tables > 128u || 12u + (size_t)num_tables * 16u > len) {
        if (err_buf) snprintf(err_buf, err_sz, "corrupt SFNT table directory");
        return -1;
    }

    for (i = 0u; i < num_tables; i++) {
        const uint8_t *rec = data + 12u + (size_t)i * 16u;
        uint32_t t   = be32(rec);
        uint32_t off = be32(rec + 8u);
        uint32_t tlen = be32(rec + 12u);

        if ((uint64_t)off + (uint64_t)tlen > (uint64_t)len) {
            if (err_buf) snprintf(err_buf, err_sz, "SFNT table out of bounds");
            return -1;
        }
        for (j = 0u; j < i; j++) {
            if (seen_tags[j] == t) {
                if (err_buf) snprintf(err_buf, err_sz, "duplicate SFNT table");
                return -1;
            }
        }
        seen_tags[i] = t;

        if (t == tag4("cmap"))      { has_cmap = 1; cmap_off = off; cmap_len = tlen; }
        else if (t == tag4("head")) { has_head = 1; }
        else if (t == tag4("hhea")) { has_hhea = 1; }
        else if (t == tag4("hmtx")) { has_hmtx = 1; }
        else if (t == tag4("maxp")) { has_maxp = 1; }
        else if (t == tag4("name")) { has_name = 1; }
        else if (t == tag4("OS/2")) { has_os2  = 1; }
        else if (t == tag4("post")) { has_post = 1; }
        else if (t == tag4("glyf")) { has_glyf = 1; }
        else if (t == tag4("loca")) { has_loca = 1; }
        else if (t == tag4("CFF ")) { has_cff  = 1; }
    }

    if (!has_cmap || !has_head || !has_hhea || !has_hmtx ||
        !has_maxp || !has_name || !has_os2 || !has_post) {
        if (err_buf) snprintf(err_buf, err_sz, "missing required SFNT table");
        return -1;
    }
    if (!((has_glyf && has_loca) || has_cff)) {
        if (err_buf) snprintf(err_buf, err_sz, "missing glyf/loca or CFF outlines");
        return -1;
    }

    /* Verify cmap covers printable ASCII (0x20..0x7E) */
    if (cmap_len < 4u) {
        if (err_buf) snprintf(err_buf, err_sz, "invalid cmap table");
        return -1;
    }
    {
        const uint8_t *cmap = data + cmap_off;
        uint16_t nsub = be16(cmap + 2u);
        int ascii_ok = 0;
        if (4u + (size_t)nsub * 8u > cmap_len) {
            if (err_buf) snprintf(err_buf, err_sz, "corrupt cmap subtable list");
            return -1;
        }
        for (i = 0u; i < nsub; i++) {
            uint32_t sub_off = be32(cmap + 4u + (size_t)i * 8u + 4u);
            if (sub_off + 2u <= cmap_len) {
                const uint8_t *sub = cmap + sub_off;
                size_t rem = cmap_len - sub_off;
                uint16_t fmt = be16(sub);
                if (fmt == 4u && cmap_fmt4_covers_ascii(sub, rem)) {
                    ascii_ok = 1;
                    break;
                }
                if (fmt == 12u && cmap_fmt12_covers_ascii(sub, rem)) {
                    ascii_ok = 1;
                    break;
                }
            }
        }
        if (!ascii_ok) {
            if (err_buf) snprintf(err_buf, err_sz, "font cmap does not cover printable ASCII");
            return -1;
        }
    }

    return 0;
}
