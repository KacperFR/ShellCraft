#pragma once
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif
void sc_ui_log(const char *lvl, const char *fmt, ...);
#ifdef __cplusplus
}
#endif
#define LOG_DEBUG(fmt, ...) sc_ui_log("DBG", fmt, ##__VA_ARGS__)
#define LOG_ERROR(fmt, ...) sc_ui_log("ERR", fmt, ##__VA_ARGS__)
