#ifndef WINTUNE_COMMANDS_DOCTOR_H
#define WINTUNE_COMMANDS_DOCTOR_H

#include "cli/cli.h"

/* `wintune doctor` - scan + recommendations + summary + guided plan.
 * Read-only by default. --plan focuses the checklist; --plan --next applies
 * only the first reversible step (confirm / --yes / --dry-run). */
int wt_cmd_doctor(const WT_CliOptions *opts);

#endif /* WINTUNE_COMMANDS_DOCTOR_H */
