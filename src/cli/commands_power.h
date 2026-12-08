#ifndef WINTUNE_COMMANDS_POWER_H
#define WINTUNE_COMMANDS_POWER_H

#include "cli/cli.h"

/* `wintune power`                 -> show current plan, source, mode.
 * `wintune power --set <p>`       -> classic power plan switch + rollback.
 * `wintune power --set-mode <m>`  -> Windows 11 power-mode slider + rollback. */
int wt_cmd_power(const WT_CliOptions *opts);

#endif /* WINTUNE_COMMANDS_POWER_H */
