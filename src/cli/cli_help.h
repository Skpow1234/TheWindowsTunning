#ifndef WINTUNE_CLI_HELP_H
#define WINTUNE_CLI_HELP_H

#include <stdio.h>
#include <wchar.h>

/* Phase 81: per-command help with flags, exit codes, and mutate status. */

/* Prints detailed help for `topic` (e.g. L"scan"). Returns 0 on success,
 * 2 when the topic is unknown. */
int wt_cli_help_print_command(FILE *out, const wchar_t *topic);

/* 1 when `topic` is a known help topic (implemented command, help, or version). */
int wt_cli_help_topic_known(const wchar_t *topic);

#endif /* WINTUNE_CLI_HELP_H */
