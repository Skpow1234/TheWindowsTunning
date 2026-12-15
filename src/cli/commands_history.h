#ifndef WINTUNE_COMMANDS_HISTORY_H
#define WINTUNE_COMMANDS_HISTORY_H

#include "cli/cli.h"

/* Phase 98–103: history / baseline / diff / retention / new findings. */
int wt_cmd_history(const WT_CliOptions *opts);
int wt_cmd_baseline(const WT_CliOptions *opts);
int wt_cmd_diff(const WT_CliOptions *opts);
int wt_cmd_retention(const WT_CliOptions *opts);

#endif /* WINTUNE_COMMANDS_HISTORY_H */
