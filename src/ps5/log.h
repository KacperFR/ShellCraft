/* log.h -- Ring-buffered logger + /data/shellcraft/shellcraft.log. */
#ifndef SC_LOG_H
#define SC_LOG_H

#include <stddef.h>

void sc_log_init(void);
void sc_log(const char *lvl, const char *fmt, ...);
void sc_log_copy(char *dst, size_t dst_sz);

#endif /* SC_LOG_H */
