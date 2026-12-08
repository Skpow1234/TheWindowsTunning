#ifndef WINTUNE_COMMANDS_SNOOZE_H
#define WINTUNE_COMMANDS_SNOOZE_H

#include "cli/cli.h"

/* Phase 92: local snooze of recommendation ids (no system mutation).
 * `wintune snooze <id> [--days N]`  -> hide id from recommend/doctor
 * `wintune snooze list`             -> show active snoozes
 * `wintune snooze clear [id]`       -> clear one id, or all when omitted */
int wt_cmd_snooze(const WT_CliOptions *opts);

#endif /* WINTUNE_COMMANDS_SNOOZE_H */
