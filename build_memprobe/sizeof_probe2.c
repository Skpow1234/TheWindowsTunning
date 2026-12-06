#include <stdio.h>
#include "system/uninstall.h"
#include "system/reliability.h"
#include "system/file_identity.h"
#include "metrics/network.h"
typedef struct WT_IdentityCacheEntry {
    wchar_t path[MAX_PATH];
    WT_FileIdentity identity;
    int used;
} WT_IdentityCacheEntry;
int main(void) {
  printf("WT_UninstallAdvice=%zu\n", sizeof(WT_UninstallAdvice));
  printf("WT_ReliabilityReport=%zu\n", sizeof(WT_ReliabilityReport));
  printf("WT_IdentityCacheEntry=%zu total256=%zu\n", sizeof(WT_IdentityCacheEntry), sizeof(WT_IdentityCacheEntry)*256);
  printf("WT_TcpConnSnap need network.h internals - skip\n");
  return 0;
}
