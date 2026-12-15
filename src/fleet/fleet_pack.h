#ifndef WINTUNE_FLEET_PACK_H
#define WINTUNE_FLEET_PACK_H

#include <stdio.h>
#include <wchar.h>

#include "common/error.h"

/* Bundle *.json reports from input_dir into a local ZIP with checksums.
 * Never uploads. status_out may be NULL; otherwise receives a short text
 * summary. Optional out_* pointers receive pack metadata on success.
 * include_history (Phase 105): also pack %LOCALAPPDATA%\WinTune\history\*.json
 * under history/ in the ZIP.
 * redact (Phase 144): blank hostname/username in packed report copies.
 * Phases 141–142: each report must be schema major 2; mixed majors rejected. */
WT_Result wt_fleet_pack(const wchar_t *input_dir, const wchar_t *output_zip,
                        FILE *status_out, size_t *out_report_count,
                        char out_zip_sha256_hex[65]);
WT_Result wt_fleet_pack_ex(const wchar_t *input_dir, const wchar_t *output_zip,
                           int include_history, FILE *status_out,
                           size_t *out_report_count,
                           char out_zip_sha256_hex[65]);
WT_Result wt_fleet_pack_ex2(const wchar_t *input_dir, const wchar_t *output_zip,
                            int include_history, int redact, FILE *status_out,
                            size_t *out_report_count,
                            char out_zip_sha256_hex[65],
                            wchar_t out_csv_path[520]);

/* Phase 145: compare two local fleet ZIPs; list hosts whose high findings changed.
 * never uploads. */
WT_Result wt_fleet_pack_diff(const wchar_t *zip_a, const wchar_t *zip_b,
                             FILE *status_out, size_t *out_changed_hosts);

#endif /* WINTUNE_FLEET_PACK_H */
