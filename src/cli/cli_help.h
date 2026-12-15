#ifndef WINTUNE_CLI_HELP_H
#define WINTUNE_CLI_HELP_H

#include <stdio.h>
#include <wchar.h>

/* Phase 81: per-command help with flags, exit codes, and mutate status.
 * Phase 82: overview splits read-only vs mutating commands. */

/* Prints detailed help for `topic` (e.g. L"scan"). Returns 0 on success,
 * 2 when the topic is unknown. */
int wt_cli_help_print_command(FILE *out, const wchar_t *topic);

/* Phase 82: print read-only vs mutating command lists for `wintune help`. */
void wt_cli_help_print_overview(FILE *out);

/* Phase 124: JSON inventory of commands (name, mutates, admin). Returns 0. */
int wt_cli_help_print_commands_json(FILE *out);

/* 1 when `topic` is a known help topic (implemented command, help, or version). */
int wt_cli_help_topic_known(const wchar_t *topic);

#endif /* WINTUNE_CLI_HELP_H */
