#ifndef WINTUNE_COMMANDS_CHECK_UPDATE_H
#define WINTUNE_COMMANDS_CHECK_UPDATE_H

#include "cli/cli.h"

/* Phase 157: opt-in GitHub release check. Never called by scan/doctor/service. */
int wt_cmd_check_update(const WT_CliOptions *opts);

#endif /* WINTUNE_COMMANDS_CHECK_UPDATE_H */
