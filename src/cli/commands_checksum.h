#ifndef WINTUNE_COMMANDS_CHECKSUM_H
#define WINTUNE_COMMANDS_CHECKSUM_H

#include "cli/cli.h"

/* Phase 152: verify a downloaded zip against its .sha256 sidecar. */
int wt_cmd_checksum(const WT_CliOptions *opts);

#endif /* WINTUNE_COMMANDS_CHECKSUM_H */
