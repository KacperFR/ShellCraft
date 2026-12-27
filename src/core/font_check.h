/* font_check.h -- Strict SFNT (TTF/OTF) validator so bad fonts never crash SceShellUI. */
#ifndef SC_FONT_CHECK_H
#define SC_FONT_CHECK_H

#include <stddef.h>
#include <stdint.h>

/* Returns 0 if valid TTF/OTF with printable ASCII coverage; -1 otherwise (writes reason). */
int sc_font_validate(const uint8_t *data, size_t len, char *err_buf, size_t err_sz);

#endif /* SC_FONT_CHECK_H */
