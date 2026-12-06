#ifndef WINTUNE_CLI_OUTPUT_H
#define WINTUNE_CLI_OUTPUT_H

#include <stdio.h>
#include <wchar.h>

#include "common/error.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

/* Atomic --output helper: write a sibling temp file, then replace the
 * destination on success. Failed/aborted runs leave the original file
 * untouched and delete the temp. */
typedef struct WT_CliOutput {
    FILE *fp;
    wchar_t dest[MAX_PATH];
    wchar_t temp[MAX_PATH];
    int is_temp;
} WT_CliOutput;

/* path NULL → stdout (not a temp). On failure prints to stderr and returns
 * NULL with *o zeroed. */
FILE *wt_cli_output_begin(WT_CliOutput *o, const wchar_t *path);

/* ok != 0: close temp and replace dest. ok == 0: close and delete temp.
 * No-op for stdout. Always safe after a successful begin. */
WT_Result wt_cli_output_end(WT_CliOutput *o, int ok);

#endif /* WINTUNE_CLI_OUTPUT_H */
