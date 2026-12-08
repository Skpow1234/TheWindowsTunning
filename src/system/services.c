#include "system/services.h"
#include "system/file_identity.h"

#include <windows.h>
#include <winsvc.h>
#include <strsafe.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *wt_service_state_name(WT_ServiceState state)
{
    switch (state) {
    case WT_SVC_STATE_STOPPED:          return "stopped";
    case WT_SVC_STATE_START_PENDING:    return "start-pending";
    case WT_SVC_STATE_STOP_PENDING:     return "stop-pending";
    case WT_SVC_STATE_RUNNING:          return "running";
    case WT_SVC_STATE_CONTINUE_PENDING: return "continue-pending";
    case WT_SVC_STATE_PAUSE_PENDING:    return "pause-pending";
    case WT_SVC_STATE_PAUSED:           return "paused";
    default:                            return "unknown";
    }
}

const char *wt_service_start_type_name(WT_ServiceStartType type)
{
    switch (type) {
    case WT_SVC_START_BOOT:     return "boot";
    case WT_SVC_START_SYSTEM:   return "system";
    case WT_SVC_START_AUTO:     return "auto";
    case WT_SVC_START_DEMAND:   return "manual";
    case WT_SVC_START_DISABLED: return "disabled";
    default:                    return "unknown";
    }
}

static WT_ServiceState wt_map_state(DWORD s)
{
    switch (s) {
    case SERVICE_STOPPED:          return WT_SVC_STATE_STOPPED;
    case SERVICE_START_PENDING:    return WT_SVC_STATE_START_PENDING;
    case SERVICE_STOP_PENDING:     return WT_SVC_STATE_STOP_PENDING;
    case SERVICE_RUNNING:          return WT_SVC_STATE_RUNNING;
    case SERVICE_CONTINUE_PENDING: return WT_SVC_STATE_CONTINUE_PENDING;
    case SERVICE_PAUSE_PENDING:    return WT_SVC_STATE_PAUSE_PENDING;
    case SERVICE_PAUSED:           return WT_SVC_STATE_PAUSED;
    default:                       return WT_SVC_STATE_UNKNOWN;
    }
}

static WT_ServiceStartType wt_map_start_type(DWORD t)
{
    switch (t) {
    case SERVICE_BOOT_START:   return WT_SVC_START_BOOT;
    case SERVICE_SYSTEM_START: return WT_SVC_START_SYSTEM;
    case SERVICE_AUTO_START:   return WT_SVC_START_AUTO;
    case SERVICE_DEMAND_START: return WT_SVC_START_DEMAND;
    case SERVICE_DISABLED:     return WT_SVC_START_DISABLED;
    default:                   return WT_SVC_START_UNKNOWN;
    }
}

/* Reads start type and ImagePath. Failure is non-fatal. */
static void wt_query_service_config(SC_HANDLE scm, const wchar_t *name,
                                    WT_ServiceStartType *out_start,
                                    wchar_t *image_path, size_t image_path_count)
{
    *out_start = WT_SVC_START_UNKNOWN;
    if (image_path != NULL && image_path_count > 0) {
        image_path[0] = L'\0';
    }

    SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_QUERY_CONFIG);
    if (svc == NULL) {
        return;
    }

    DWORD needed = 0;
    QueryServiceConfigW(svc, NULL, 0, &needed);
    if (needed > 0) {
        QUERY_SERVICE_CONFIGW *cfg = (QUERY_SERVICE_CONFIGW *)malloc(needed);
        if (cfg != NULL) {
            if (QueryServiceConfigW(svc, cfg, needed, &needed)) {
                *out_start = wt_map_start_type(cfg->dwStartType);
                if (image_path != NULL && image_path_count > 0 &&
                    cfg->lpBinaryPathName != NULL) {
                    StringCchCopyW(image_path, image_path_count,
                                   cfg->lpBinaryPathName);
                }
            }
            free(cfg);
        }
    }
    CloseServiceHandle(svc);
}

WT_Result wt_collect_services(WT_ServiceInfo *out,
                              size_t capacity,
                              size_t *out_count)
{
    if (out == NULL || out_count == NULL || capacity == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    *out_count = 0;

    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    if (scm == NULL) {
        return WT_ERR_ACCESS_DENIED;
    }

    DWORD bytes_needed = 0;
    DWORD returned = 0;
    DWORD resume = 0;
    /* First call sizes the buffer for all matching services. */
    EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32,
                          SERVICE_STATE_ALL, NULL, 0, &bytes_needed, &returned,
                          &resume, NULL);
    if (bytes_needed == 0) {
        CloseServiceHandle(scm);
        return WT_OK; /* no services (unexpected, but not an error) */
    }

    BYTE *buffer = (BYTE *)malloc(bytes_needed);
    if (buffer == NULL) {
        CloseServiceHandle(scm);
        return WT_ERR_OUT_OF_MEMORY;
    }

    WT_Result result = WT_OK;
    if (!EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32,
                               SERVICE_STATE_ALL, buffer, bytes_needed,
                               &bytes_needed, &returned, &resume, NULL)) {
        result = WT_ERR_WIN32;
        goto cleanup;
    }

    ENUM_SERVICE_STATUS_PROCESSW *services =
        (ENUM_SERVICE_STATUS_PROCESSW *)buffer;
    for (DWORD i = 0; i < returned && *out_count < capacity; ++i) {
        const ENUM_SERVICE_STATUS_PROCESSW *s = &services[i];
        WT_ServiceInfo *info = &out[*out_count];
        ZeroMemory(info, sizeof(*info));

        StringCchCopyW(info->name, ARRAYSIZE(info->name),
                       s->lpServiceName ? s->lpServiceName : L"");
        StringCchCopyW(info->display_name, ARRAYSIZE(info->display_name),
                       s->lpDisplayName ? s->lpDisplayName : L"");
        info->state = wt_map_state(s->ServiceStatusProcess.dwCurrentState);
        info->pid = s->ServiceStatusProcess.dwProcessId;
        wt_query_service_config(scm, info->name, &info->start_type,
                                info->image_path, ARRAYSIZE(info->image_path));

        /* Identity is best-effort. Prefer ImagePath; fall back to PID image. */
        if (info->image_path[0] != L'\0') {
            if (wt_identity_from_command(info->image_path, &info->identity) != WT_OK) {
                ZeroMemory(&info->identity, sizeof(info->identity));
                info->identity.signature = WT_SIG_UNAVAILABLE;
            }
        } else if (info->pid != 0) {
            if (wt_identity_from_pid(info->pid, &info->identity) != WT_OK) {
                ZeroMemory(&info->identity, sizeof(info->identity));
                info->identity.signature = WT_SIG_UNAVAILABLE;
            }
        } else {
            ZeroMemory(&info->identity, sizeof(info->identity));
            info->identity.signature = WT_SIG_UNAVAILABLE;
        }

        (*out_count)++;
    }

cleanup:
    free(buffer);
    CloseServiceHandle(scm);
    return result;
}

WT_Result wt_service_query_active_dependents(const wchar_t *name,
                                             size_t *count_out,
                                             char *sample_utf8,
                                             size_t sample_cap)
{
    SC_HANDLE scm = NULL;
    SC_HANDLE svc = NULL;
    DWORD bytes_needed = 0;
    DWORD returned = 0;
    BYTE *buffer = NULL;
    WT_Result result = WT_OK;

    if (count_out != NULL) {
        *count_out = 0;
    }
    if (sample_utf8 != NULL && sample_cap > 0) {
        sample_utf8[0] = '\0';
    }
    if (name == NULL || name[0] == L'\0' || count_out == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (scm == NULL) {
        return WT_ERR_WIN32;
    }

    svc = OpenServiceW(scm, name, SERVICE_ENUMERATE_DEPENDENTS | SERVICE_QUERY_STATUS);
    if (svc == NULL) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        if (err == ERROR_SERVICE_DOES_NOT_EXIST) {
            return WT_ERR_NOT_FOUND;
        }
        if (err == ERROR_ACCESS_DENIED) {
            return WT_ERR_ACCESS_DENIED;
        }
        return WT_ERR_WIN32;
    }

    /* First call sizes the buffer. ERROR_MORE_DATA is expected. */
    if (EnumDependentServicesW(svc, SERVICE_ACTIVE, NULL, 0, &bytes_needed,
                               &returned)) {
        /* Zero dependents. */
        CloseServiceHandle(svc);
        CloseServiceHandle(scm);
        return WT_OK;
    }
    if (GetLastError() != ERROR_MORE_DATA || bytes_needed == 0) {
        DWORD err = GetLastError();
        CloseServiceHandle(svc);
        CloseServiceHandle(scm);
        /* No dependents often returns ERROR_SUCCESS with returned=0 on some
         * builds when buffer is NULL — treat other errors as failure. */
        if (err == ERROR_SUCCESS) {
            return WT_OK;
        }
        return WT_ERR_WIN32;
    }

    buffer = (BYTE *)malloc(bytes_needed);
    if (buffer == NULL) {
        CloseServiceHandle(svc);
        CloseServiceHandle(scm);
        return WT_ERR_OUT_OF_MEMORY;
    }

    if (!EnumDependentServicesW(svc, SERVICE_ACTIVE,
                                (LPENUM_SERVICE_STATUSW)buffer, bytes_needed,
                                &bytes_needed, &returned)) {
        result = WT_ERR_WIN32;
        goto done;
    }

    *count_out = (size_t)returned;
    if (sample_utf8 != NULL && sample_cap > 0 && returned > 0) {
        ENUM_SERVICE_STATUSW *deps = (ENUM_SERVICE_STATUSW *)buffer;
        size_t shown = returned > 3u ? 3u : (size_t)returned;
        size_t used = 0;
        sample_utf8[0] = '\0';
        for (size_t i = 0; i < shown; ++i) {
            char name_utf8[128];
            const wchar_t *dep_name =
                deps[i].lpServiceName != NULL ? deps[i].lpServiceName : L"?";
            name_utf8[0] = '\0';
            WideCharToMultiByte(CP_UTF8, 0, dep_name, -1, name_utf8,
                                (int)sizeof(name_utf8), NULL, NULL);
            name_utf8[sizeof(name_utf8) - 1] = '\0';
            if (i > 0) {
                if (used + 2 >= sample_cap) {
                    break;
                }
                sample_utf8[used++] = ',';
                sample_utf8[used++] = ' ';
                sample_utf8[used] = '\0';
            }
            {
                size_t n = strlen(name_utf8);
                if (used + n >= sample_cap) {
                    break;
                }
                memcpy(sample_utf8 + used, name_utf8, n);
                used += n;
                sample_utf8[used] = '\0';
            }
        }
        if (returned > shown && used + 5 < sample_cap) {
            StringCchCatA(sample_utf8, sample_cap, ", ...");
        }
    }

done:
    free(buffer);
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return result;
}
