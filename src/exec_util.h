#ifndef CP_EXEC_UTIL_H
#define CP_EXEC_UTIL_H

#include <stddef.h>

#define CP_EXEC_DEFAULT_TIMEOUT_MS 2500

/*
 * Direct fork+exec helpers avoiding glibc popen()/system() dependency on /bin/sh.
 * Searches /system/bin/<prog> first, then /vendor/bin/<prog>, then PATH via execvp.
 * All helpers enforce a wall-clock timeout and kill/reap stalled children cleanly.
 */
int cp_exec_capture(const char *const argv[], char *out_buf, size_t out_sz);
int cp_exec_capture_timeout(const char *const argv[], char *out_buf, size_t out_sz, int timeout_ms);
int cp_exec_capture_match(const char *const argv[], const char *needle1, const char *needle2,
                          char *line_buf, size_t line_sz);

/*
 * Line callback returns:
 *   0 -> continue scanning
 *   1 -> match found, stop scanning and terminate child immediately
 */
typedef int (*cp_line_cb_t)(const char *line, void *ctx);

/*
 * Returns:
 *   1  -> callback requested stop (match found)
 *   0  -> command completed with exit code 0 without early stop
 *  -1  -> command failed, timed out, or non-zero exit code
 */
int cp_exec_scan_lines(const char *const argv[], cp_line_cb_t cb, void *ctx, int timeout_ms);

int cp_exec_status(const char *const argv[]);
int cp_exec_status_timeout(const char *const argv[], int timeout_ms);

#endif /* CP_EXEC_UTIL_H */
