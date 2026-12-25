// Self-contained .zip bug report packager with path/key redaction.
#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Redacts home_dir (both slash styles) to "~" and drops lines containing 32+ hex digits after key-like labels.
// Always NUL-terminates out when out_cap > 0. Returns bytes written (excluding trailing NUL).
size_t bug_report_redact(const char *in, size_t in_len, const char *home_dir, char *out, size_t out_cap);

// Writes <log_folder>/totk-report-YYYYMMDD-HHMMSS.zip containing only summary.txt, totk.log, and totk.ini (all
// redacted). Never reads saves, keys, RomFS, or dumps. Returns 1 on success (out_path populated), 0 on failure.
int bug_report_create(const char *crash_head, const char *crash_why, char *out_path, size_t out_cap);

#ifdef __cplusplus
}
#endif
