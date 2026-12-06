#include <stdio.h>
#include <stddef.h>
#include "core/report_model.h"
#include "core/recommendations.h"
#include "system/startup.h"
#include "system/tasks.h"
#include "system/services.h"
#include "system/uninstall.h"
#include "system/boot.h"
#include "system/blockers.h"
#include "system/file_identity.h"
#include "metrics/process.h"
#include "actions/delay_plan.h"
#include "core/doctor_plan.h"
int main(void) {
  printf("WT_FileIdentity=%zu\n", sizeof(WT_FileIdentity));
  printf("WT_ProcessInfo=%zu\n", sizeof(WT_ProcessInfo));
  printf("WT_StartupEntry=%zu\n", sizeof(WT_StartupEntry));
  printf("WT_ScheduledTask=%zu\n", sizeof(WT_ScheduledTask));
  printf("WT_ServiceInfo=%zu\n", sizeof(WT_ServiceInfo));
  printf("WT_ScanReport=%zu\n", sizeof(WT_ScanReport));
  printf("WT_RecommendationList=%zu\n", sizeof(WT_RecommendationList));
  printf("WT_Recommendation=%zu\n", sizeof(WT_Recommendation));
  printf("startup[256]=%zu\n", sizeof(WT_StartupEntry)*WT_MAX_STARTUP_ENTRIES);
  printf("tasks[256]=%zu\n", sizeof(WT_ScheduledTask)*WT_MAX_SCHEDULED_TASKS);
  printf("services[1024]=%zu\n", sizeof(WT_ServiceInfo)*WT_MAX_SERVICES);
  printf("apps[512]=%zu\n", sizeof(WT_InstalledApp)*WT_MAX_INSTALLED_APPS);
  printf("identity_cache=%zu\n", sizeof(WT_FileIdentity)*256 + 260*2*256);
  printf("WT_BootReport=%zu\n", sizeof(WT_BootReport));
  printf("WT_BlockerReport=%zu\n", sizeof(WT_BlockerReport));
  printf("WT_DelayPlan=%zu\n", sizeof(WT_DelayPlan));
  printf("WT_DoctorPlan=%zu\n", sizeof(WT_DoctorPlan));
  return 0;
}
