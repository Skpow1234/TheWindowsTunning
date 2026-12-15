#include "actions/safe_actions.h"
#include "actions/rollback.h"
#include "system/power.h"
#include "system/privilege.h"
#include "system/services.h"
#include "system/startup.h"
#include "system/tasks.h"
#include "platform/console.h"
#include "common/log.h"

#include <windows.h>
#include <winsvc.h>
#include <strsafe.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- confirmation -------------------------------------------------------- */

/* Phase 96: outer --yes vs interactive; batch skips must not overwrite. */
static const char *g_confirm_source = "interactive";
static int g_confirm_source_locked = 0;

void wt_action_begin_confirm_source(int assume_yes)
{
    if (g_confirm_source_locked) {
        return;
    }
    g_confirm_source = assume_yes ? "--yes" : "interactive";
}

void wt_action_lock_confirm_source(void)
{
    g_confirm_source_locked = 1;
}

void wt_action_unlock_confirm_source(void)
{
    g_confirm_source_locked = 0;
}

const char *wt_action_confirm_source(void)
{
    return g_confirm_source;
}

int wt_action_confirm(const char *prompt, int assume_yes)
{
    if (assume_yes) {
        return 1;
    }
    if (!wt_session_is_interactive()) {
        fprintf(stderr,
                "%s\nRefusing to proceed without confirmation in a "
                "non-interactive session. Re-run with --yes to confirm.",
                prompt);
        if (wt_session_is_remote()) {
            fputs("\nOver SSH one-shot commands, pass --yes explicitly "
                  "(e.g. ssh user@host \"wintune apply WT-POWER-001 --yes\").\n",
                  stderr);
        } else {
            fputc('\n', stderr);
        }
        return 0;
    }

    printf("%s [y/N]: ", prompt);
    fflush(stdout);

    char line[16] = {0};
    if (fgets(line, sizeof(line), stdin) == NULL) {
        return 0;
    }
    for (char *p = line; *p != '\0'; ++p) {
        if (*p == ' ' || *p == '\t') {
            continue;
        }
        return (*p == 'y' || *p == 'Y') ? 1 : 0;
    }
    return 0;
}

/* ---- power plan ---------------------------------------------------------- */

WT_Result wt_action_set_power_plan(WT_PowerScheme target,
                                   int assume_yes,
                                   char *msg, size_t msg_cap)
{
    if (msg != NULL && msg_cap > 0) {
        msg[0] = '\0';
    }
    if (target == WT_POWER_UNKNOWN) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    wt_action_begin_confirm_source(assume_yes);

    WT_PowerInfo cur;
    if (wt_collect_power_info(&cur) != WT_OK) {
        StringCchPrintfA(msg, msg_cap, "Could not read the current power plan.");
        return WT_ERR_WIN32;
    }

    if (cur.scheme == target) {
        StringCchPrintfA(msg, msg_cap,
                         "Power plan is already '%s'. No change made.",
                         wt_power_scheme_name(target));
        return WT_OK;
    }

    wchar_t prev_guid[64] = {0};
    (void)wt_power_get_active_guid_string(prev_guid, ARRAYSIZE(prev_guid));

    char prompt[256];
    StringCchPrintfA(prompt, sizeof(prompt),
                     "Switch power plan from '%s' to '%s'?",
                     wt_power_scheme_name(cur.scheme),
                     wt_power_scheme_name(target));
    if (!wt_action_confirm(prompt, assume_yes)) {
        StringCchPrintfA(msg, msg_cap, "Cancelled. Power plan unchanged.");
        return WT_ERR_CANCELLED;
    }

    WT_Result r = wt_power_set_active_scheme(target);
    if (r == WT_ERR_NOT_FOUND) {
        StringCchPrintfA(msg, msg_cap,
                         "The '%s' power plan does not exist on this system.",
                         wt_power_scheme_name(target));
        return r;
    }
    if (r != WT_OK) {
        StringCchPrintfA(msg, msg_cap, "Failed to switch power plan (%s).",
                         wt_result_to_string(r));
        return r;
    }

    wchar_t new_guid[64] = {0};
    (void)wt_power_get_active_guid_string(new_guid, ARRAYSIZE(new_guid));

    WT_RollbackRecord rec;
    ZeroMemory(&rec, sizeof(rec));
    StringCchCopyW(rec.action_type, ARRAYSIZE(rec.action_type),
                   WT_ROLLBACK_TYPE_POWER);
    if (target == WT_POWER_BALANCED || target == WT_POWER_POWER_SAVER) {
        StringCchCopyW(rec.action_id, ARRAYSIZE(rec.action_id), L"WT-POWER-002");
    } else {
        StringCchCopyW(rec.action_id, ARRAYSIZE(rec.action_id), L"WT-POWER-001");
    }
    StringCchPrintfW(rec.description, ARRAYSIZE(rec.description),
                     L"Power plan: %hs -> %hs",
                     wt_power_scheme_name(cur.scheme),
                     wt_power_scheme_name(target));
    StringCchCopyW(rec.previous_value, ARRAYSIZE(rec.previous_value), prev_guid);
    StringCchCopyW(rec.new_value, ARRAYSIZE(rec.new_value), new_guid);

    WT_Result rr = wt_rollback_write(&rec);
    if (rr == WT_OK) {
        StringCchPrintfA(msg, msg_cap,
                         "Switched power plan to '%s'. Rollback id: %ls",
                         wt_power_scheme_name(target), rec.id);
    } else {
        WT_LOGW("could not write rollback record (%s)", wt_result_to_string(rr));
        StringCchPrintfA(msg, msg_cap,
                         "Switched power plan to '%s'. (rollback record not saved)",
                         wt_power_scheme_name(target));
    }
    return WT_OK;
}

WT_Result wt_action_set_power_mode(WT_PowerMode target,
                                   int assume_yes,
                                   char *msg, size_t msg_cap)
{
    WT_PowerInfo cur;
    WT_PowerMode cur_mode;
    int cur_ok = 0;
    int on_ac;
    wchar_t prev_guid[64];
    wchar_t new_guid[64];
    char prompt[320];
    WT_Result r;
    WT_RollbackRecord rec;

    if (msg != NULL && msg_cap > 0) {
        msg[0] = '\0';
    }
    if (target == WT_POWER_MODE_UNKNOWN) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    wt_action_begin_confirm_source(assume_yes);
    if (!wt_power_mode_set_available()) {
        StringCchPrintfA(msg, msg_cap,
                         "Power mode changes require Windows 11 "
                         "(PowerSetUserConfigured*PowerMode).");
        return WT_ERR_NOT_SUPPORTED;
    }

    if (wt_collect_power_info(&cur) != WT_OK) {
        StringCchPrintfA(msg, msg_cap, "Could not read the current power mode.");
        return WT_ERR_WIN32;
    }

    on_ac = (cur.on_ac == 0) ? 0 : 1;
    cur_mode = wt_power_active_mode(&cur, &cur_ok);
    if (cur_ok && cur_mode == target) {
        StringCchPrintfA(msg, msg_cap,
                         "Power mode is already '%s' (%s). No change made.",
                         wt_power_mode_label(target),
                         on_ac ? "AC" : "battery");
        return WT_OK;
    }

    prev_guid[0] = L'\0';
    if (cur_ok) {
        (void)wt_power_mode_guid_string(cur_mode, prev_guid, ARRAYSIZE(prev_guid));
    } else if (on_ac && cur.mode_ac_ok) {
        (void)wt_power_mode_guid_string(cur.mode_ac, prev_guid, ARRAYSIZE(prev_guid));
        cur_mode = cur.mode_ac;
    } else if (!on_ac && cur.mode_dc_ok) {
        (void)wt_power_mode_guid_string(cur.mode_dc, prev_guid, ARRAYSIZE(prev_guid));
        cur_mode = cur.mode_dc;
    }
    if (prev_guid[0] == L'\0') {
        (void)wt_power_mode_guid_string(WT_POWER_MODE_BALANCED, prev_guid,
                                        ARRAYSIZE(prev_guid));
        cur_mode = WT_POWER_MODE_BALANCED;
    }
    if (wt_power_mode_guid_string(target, new_guid, ARRAYSIZE(new_guid)) != WT_OK) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    StringCchPrintfA(prompt, sizeof(prompt),
                     "Switch %s power mode from '%s' to '%s'?\n"
                     "  (This is the Windows 11 slider — not the power plan.)",
                     on_ac ? "AC" : "battery",
                     wt_power_mode_label(cur_mode),
                     wt_power_mode_label(target));
    if (!wt_action_confirm(prompt, assume_yes)) {
        StringCchPrintfA(msg, msg_cap, "Cancelled. Power mode unchanged.");
        return WT_ERR_CANCELLED;
    }

    r = wt_power_set_user_mode(target, on_ac);
    if (r != WT_OK) {
        StringCchPrintfA(msg, msg_cap, "Failed to set power mode (%s).",
                         wt_result_to_string(r));
        return r;
    }

    ZeroMemory(&rec, sizeof(rec));
    StringCchCopyW(rec.action_type, ARRAYSIZE(rec.action_type),
                   WT_ROLLBACK_TYPE_POWER_MODE);
    if (target == WT_POWER_MODE_BEST_EFFICIENCY ||
        target == WT_POWER_MODE_BALANCED) {
        StringCchCopyW(rec.action_id, ARRAYSIZE(rec.action_id),
                       L"WT-POWER-MODE-002");
    } else {
        StringCchCopyW(rec.action_id, ARRAYSIZE(rec.action_id),
                       L"WT-POWER-MODE-001");
    }
    StringCchPrintfW(rec.description, ARRAYSIZE(rec.description),
                     L"Power mode (%ls): %hs -> %hs",
                     on_ac ? L"AC" : L"DC",
                     wt_power_mode_label(cur_mode),
                     wt_power_mode_label(target));
    /* previous_value: "AC|guid" or "DC|guid" for rollback. */
    StringCchPrintfW(rec.previous_value, ARRAYSIZE(rec.previous_value),
                     L"%s|%s", on_ac ? L"AC" : L"DC", prev_guid);
    StringCchPrintfW(rec.new_value, ARRAYSIZE(rec.new_value),
                     L"%s|%s", on_ac ? L"AC" : L"DC", new_guid);

    if (wt_rollback_write(&rec) == WT_OK) {
        StringCchPrintfA(msg, msg_cap,
                         "Switched %s power mode to '%s'. Rollback id: %ls",
                         on_ac ? "AC" : "battery",
                         wt_power_mode_label(target), rec.id);
    } else {
        StringCchPrintfA(msg, msg_cap,
                         "Switched %s power mode to '%s'. (rollback not saved)",
                         on_ac ? "AC" : "battery",
                         wt_power_mode_label(target));
    }
    return WT_OK;
}

/* ---- service restart ----------------------------------------------------- */

/* Services we refuse to restart: stopping these mid-session can destabilize
 * the OS or disrupt security. Conservative and case-insensitive. */
static int wt_service_is_protected(const wchar_t *name)
{
    static const wchar_t *protected_names[] = {
        L"RpcSs", L"DcomLaunch", L"RpcEptMapper", L"LSM", L"Power",
        L"WinDefend", L"WdNisSvc", L"Sense", L"MpsSvc", L"BFE",
        L"SecurityHealthService", L"wscsvc", L"CryptSvc",
        L"gpsvc", L"Schedule", L"ProfSvc", L"Themes", L"Winmgmt",
        L"EventLog", L"PlugPlay",
        /* Windows Update / servicing — never restart via WinTune */
        L"wuauserv", L"UsoSvc", L"WaaSMedicSvc", L"TrustedInstaller",
        L"msiserver"
    };
    for (size_t i = 0; i < ARRAYSIZE(protected_names); ++i) {
        if (_wcsicmp(name, protected_names[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

static const char *wt_service_dw_state_name(DWORD state)
{
    switch (state) {
    case SERVICE_STOPPED:          return "Stopped";
    case SERVICE_START_PENDING:    return "StartPending";
    case SERVICE_STOP_PENDING:     return "StopPending";
    case SERVICE_RUNNING:          return "Running";
    case SERVICE_CONTINUE_PENDING: return "ContinuePending";
    case SERVICE_PAUSE_PENDING:    return "PausePending";
    case SERVICE_PAUSED:           return "Paused";
    default:                       return "Unknown";
    }
}

static int wt_service_query_snapshot(SC_HANDLE svc, DWORD *state_out,
                                     DWORD *pid_out)
{
    SERVICE_STATUS_PROCESS ssp;
    DWORD needed = 0;
    if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                              (LPBYTE)&ssp, sizeof(ssp), &needed)) {
        return 0;
    }
    if (state_out != NULL) {
        *state_out = ssp.dwCurrentState;
    }
    if (pid_out != NULL) {
        *pid_out = ssp.dwProcessId;
    }
    return 1;
}

static int wt_service_wait_state(SC_HANDLE svc, DWORD desired, DWORD timeout_ms)
{
    DWORD waited = 0;
    while (waited < timeout_ms) {
        DWORD state = 0;
        if (!wt_service_query_snapshot(svc, &state, NULL)) {
            return 0;
        }
        if (state == desired) {
            return 1;
        }
        Sleep(200);
        waited += 200;
    }
    return 0;
}

WT_Result wt_action_restart_service(const wchar_t *name,
                                    int assume_yes,
                                    char *msg, size_t msg_cap)
{
    if (msg != NULL && msg_cap > 0) {
        msg[0] = '\0';
    }
    if (name == NULL || name[0] == L'\0') {
        return WT_ERR_INVALID_ARGUMENT;
    }
    wt_action_begin_confirm_source(assume_yes);

    if (wt_service_is_protected(name)) {
        StringCchPrintfA(msg, msg_cap,
                         "Refusing to restart '%ls': it is a critical/security "
                         "service and restarting it could destabilize Windows.",
                         name);
        return WT_ERR_NOT_SUPPORTED;
    }

    if (!wt_is_process_elevated()) {
        wt_print_admin_required_message(stderr);
        StringCchPrintfA(msg, msg_cap,
                         "Restarting a service requires administrator privileges.");
        return WT_ERR_ACCESS_DENIED;
    }

    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (scm == NULL) {
        StringCchPrintfA(msg, msg_cap, "Could not open the Service Control Manager.");
        return WT_ERR_WIN32;
    }

    SC_HANDLE svc = OpenServiceW(scm, name,
                                 SERVICE_QUERY_STATUS | SERVICE_STOP |
                                     SERVICE_START | SERVICE_ENUMERATE_DEPENDENTS);
    if (svc == NULL) {
        DWORD err = GetLastError();
        StringCchPrintfA(msg, msg_cap,
                         (err == ERROR_SERVICE_DOES_NOT_EXIST)
                             ? "No service named '%ls' exists."
                             : "Could not open service '%ls'.",
                         name);
        CloseServiceHandle(scm);
        return (err == ERROR_SERVICE_DOES_NOT_EXIST) ? WT_ERR_NOT_FOUND
                                                     : WT_ERR_WIN32;
    }

    DWORD pre_state = 0;
    DWORD pre_pid = 0;
    if (!wt_service_query_snapshot(svc, &pre_state, &pre_pid)) {
        StringCchPrintfA(msg, msg_cap,
                         "Could not query status for service '%ls'.", name);
        CloseServiceHandle(svc);
        CloseServiceHandle(scm);
        return WT_ERR_WIN32;
    }

    /* Phase 89: refuse restart when stop would cascade to active dependents. */
    if (pre_state != SERVICE_STOPPED) {
        size_t dep_count = 0;
        char dep_sample[192];
        WT_Result dep_r = wt_service_query_active_dependents(name, &dep_count,
                                                             dep_sample,
                                                             sizeof(dep_sample));
        if (dep_r == WT_OK && dep_count > 0) {
            if (dep_sample[0] != '\0') {
                StringCchPrintfA(msg, msg_cap,
                                 "Refusing to restart '%ls': %zu active dependent "
                                 "service(s) would also stop (%s). Stop or restart "
                                 "dependents deliberately first.",
                                 name, dep_count, dep_sample);
            } else {
                StringCchPrintfA(msg, msg_cap,
                                 "Refusing to restart '%ls': %zu active dependent "
                                 "service(s) would also stop. Stop or restart "
                                 "dependents deliberately first.",
                                 name, dep_count);
            }
            CloseServiceHandle(svc);
            CloseServiceHandle(scm);
            return WT_ERR_NOT_SUPPORTED;
        }
    }

    char prompt[256];
    StringCchPrintfA(prompt, sizeof(prompt), "Restart service '%ls'?", name);
    if (!wt_action_confirm(prompt, assume_yes)) {
        StringCchPrintfA(msg, msg_cap, "Cancelled. Service '%ls' not restarted.", name);
        CloseServiceHandle(svc);
        CloseServiceHandle(scm);
        return WT_ERR_CANCELLED;
    }

    WT_Result result = WT_OK;
    if (pre_state != SERVICE_STOPPED) {
        SERVICE_STATUS st;
        if (!ControlService(svc, SERVICE_CONTROL_STOP, &st)) {
            StringCchPrintfA(msg, msg_cap, "Failed to stop service '%ls'.", name);
            result = WT_ERR_WIN32;
        } else if (!wt_service_wait_state(svc, SERVICE_STOPPED, 15000)) {
            StringCchPrintfA(msg, msg_cap,
                             "Service '%ls' did not stop within the timeout.", name);
            result = WT_ERR_TIMEOUT;
        }
    }

    if (result == WT_OK) {
        if (!StartServiceW(svc, 0, NULL)) {
            StringCchPrintfA(msg, msg_cap, "Failed to start service '%ls'.", name);
            result = WT_ERR_WIN32;
        } else if (!wt_service_wait_state(svc, SERVICE_RUNNING, 15000)) {
            StringCchPrintfA(msg, msg_cap,
                             "Service '%ls' was started but is not yet running.", name);
            result = WT_ERR_TIMEOUT;
        } else {
            DWORD post_state = 0;
            DWORD post_pid = 0;
            (void)wt_service_query_snapshot(svc, &post_state, &post_pid);

            WT_RollbackRecord rec;
            ZeroMemory(&rec, sizeof(rec));
            StringCchCopyW(rec.action_type, ARRAYSIZE(rec.action_type),
                           WT_ROLLBACK_TYPE_SERVICE_RESTART);
            StringCchCopyW(rec.action_id, ARRAYSIZE(rec.action_id), name);
            StringCchPrintfW(rec.description, ARRAYSIZE(rec.description),
                             L"Service restart '%s': %hs pid %lu -> %hs pid %lu",
                             name,
                             wt_service_dw_state_name(pre_state),
                             (unsigned long)pre_pid,
                             wt_service_dw_state_name(post_state),
                             (unsigned long)post_pid);
            /* Audit payload: name|state|pid (prior runtime cannot be restored). */
            StringCchPrintfW(rec.previous_value, ARRAYSIZE(rec.previous_value),
                             L"%s|%hs|%lu", name,
                             wt_service_dw_state_name(pre_state),
                             (unsigned long)pre_pid);
            StringCchPrintfW(rec.new_value, ARRAYSIZE(rec.new_value),
                             L"%s|%hs|%lu", name,
                             wt_service_dw_state_name(post_state),
                             (unsigned long)post_pid);

            WT_Result rr = wt_rollback_write(&rec);
            if (rr == WT_OK) {
                StringCchPrintfA(msg, msg_cap,
                                 "Service '%ls' restarted. Audit/rollback id: %ls "
                                 "(restart is not reversible to the prior process).",
                                 name, rec.id);
            } else {
                WT_LOGW("could not write service restart audit record (%s)",
                        wt_result_to_string(rr));
                StringCchPrintfA(msg, msg_cap,
                                 "Service '%ls' restarted. (audit record not saved)",
                                 name);
            }
        }
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return result;
}

/* ---- startup enable/disable (StartupApproved) ---------------------------- */

#define WT_APPROVED_RUN \
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run"
#define WT_APPROVED_FOLDER \
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder"

static HKEY wt_hive_from_tag(const wchar_t *tag)
{
    return (_wcsicmp(tag, L"HKLM") == 0) ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
}

WT_Result wt_startup_write_approved(const wchar_t *hive_tag,
                                    const wchar_t *subkey,
                                    const wchar_t *value_name,
                                    int enabled)
{
    HKEY root = wt_hive_from_tag(hive_tag);
    HKEY key = NULL;
    LONG rc = RegCreateKeyExW(root, subkey, 0, NULL, 0,
                              KEY_SET_VALUE | KEY_QUERY_VALUE, NULL, &key, NULL);
    if (rc == ERROR_ACCESS_DENIED) {
        return WT_ERR_ACCESS_DENIED;
    }
    if (rc != ERROR_SUCCESS) {
        return WT_ERR_WIN32;
    }

    BYTE blob[12] = {0};
    blob[0] = enabled ? 0x02 : 0x03;
    rc = RegSetValueExW(key, value_name, 0, REG_BINARY, blob, sizeof(blob));
    RegCloseKey(key);

    if (rc == ERROR_ACCESS_DENIED) {
        return WT_ERR_ACCESS_DENIED;
    }
    return (rc == ERROR_SUCCESS) ? WT_OK : WT_ERR_WIN32;
}

/* Maps a startup entry to its StartupApproved location. Returns WT_OK and fills
 * hive_tag/subkey for supported sources, WT_ERR_NOT_SUPPORTED otherwise. */
static WT_Result wt_startup_approved_location(WT_StartupSource src,
                                              const wchar_t **hive_tag,
                                              const wchar_t **subkey)
{
    switch (src) {
    case WT_STARTUP_SRC_HKCU_RUN:
        *hive_tag = L"HKCU"; *subkey = WT_APPROVED_RUN; return WT_OK;
    case WT_STARTUP_SRC_HKLM_RUN:
        *hive_tag = L"HKLM"; *subkey = WT_APPROVED_RUN; return WT_OK;
    case WT_STARTUP_SRC_USER_FOLDER:
        *hive_tag = L"HKCU"; *subkey = WT_APPROVED_FOLDER; return WT_OK;
    case WT_STARTUP_SRC_COMMON_FOLDER:
        *hive_tag = L"HKLM"; *subkey = WT_APPROVED_FOLDER; return WT_OK;
    default:
        return WT_ERR_NOT_SUPPORTED;
    }
}

static int wt_startup_read_enabled(const wchar_t *hive_tag,
                                   const wchar_t *subkey,
                                   const wchar_t *value_name)
{
    HKEY root = wt_hive_from_tag(hive_tag);
    HKEY key = NULL;
    if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return 1; /* no approved key yet => entry is enabled */
    }
    BYTE blob[12] = {0};
    DWORD size = sizeof(blob);
    DWORD type = 0;
    int enabled = 1;
    if (RegQueryValueExW(key, value_name, NULL, &type, blob, &size) == ERROR_SUCCESS
            && size >= 1) {
        enabled = ((blob[0] & 1) == 0); /* even => enabled, odd => disabled */
    }
    RegCloseKey(key);
    return enabled;
}

WT_Result wt_action_set_startup_enabled(const wchar_t *id,
                                        int enable,
                                        int assume_yes,
                                        char *msg, size_t msg_cap)
{
    if (msg != NULL && msg_cap > 0) {
        msg[0] = '\0';
    }
    if (id == NULL || id[0] == L'\0') {
        return WT_ERR_INVALID_ARGUMENT;
    }
    wt_action_begin_confirm_source(assume_yes);

    WT_StartupEntry *entries =
        (WT_StartupEntry *)malloc(sizeof(WT_StartupEntry) * WT_MAX_STARTUP_ENTRIES);
    if (entries == NULL) {
        return WT_ERR_OUT_OF_MEMORY;
    }
    size_t count = 0;
    if (wt_collect_startup_entries(entries, WT_MAX_STARTUP_ENTRIES, &count) != WT_OK) {
        free(entries);
        StringCchPrintfA(msg, msg_cap, "Could not read startup entries.");
        return WT_ERR_WIN32;
    }

    WT_StartupEntry *entry = NULL;
    for (size_t i = 0; i < count; ++i) {
        if (_wcsicmp(entries[i].id, id) == 0) {
            entry = &entries[i];
            break;
        }
    }
    if (entry == NULL) {
        StringCchPrintfA(msg, msg_cap,
                         "No startup entry with id '%ls'. "
                         "List ids with 'wintune startup'.", id);
        free(entries);
        return WT_ERR_NOT_FOUND;
    }

    const wchar_t *hive_tag = NULL;
    const wchar_t *subkey = NULL;
    WT_Result loc = wt_startup_approved_location(entry->source, &hive_tag, &subkey);
    if (loc != WT_OK) {
        StringCchPrintfA(msg, msg_cap,
                         "This startup entry's source is not supported for "
                         "enable/disable in v1.");
        free(entries);
        return loc;
    }

    wchar_t value_name[256];
    StringCchCopyW(value_name, ARRAYSIZE(value_name), entry->name);

    if (_wcsicmp(hive_tag, L"HKLM") == 0 && !wt_is_process_elevated()) {
        wt_print_admin_required_message(stderr);
        StringCchPrintfA(msg, msg_cap,
                         "Changing this machine-wide startup entry requires "
                         "administrator privileges.");
        free(entries);
        return WT_ERR_ACCESS_DENIED;
    }

    int prev_enabled = wt_startup_read_enabled(hive_tag, subkey, value_name);
    if ((enable && prev_enabled) || (!enable && !prev_enabled)) {
        StringCchPrintfA(msg, msg_cap, "Startup entry '%ls' is already %s.",
                         entry->name, enable ? "enabled" : "disabled");
        free(entries);
        return WT_OK;
    }

    /* Phase 88: publisher, path, and measured impact in the confirm. */
    {
        char detail[768];
        char prompt[960];
        wt_startup_enrich_confirm_context(entry);
        wt_startup_format_confirm_detail(entry, detail, sizeof(detail));
        StringCchPrintfA(prompt, sizeof(prompt),
                         "%s startup entry '%ls'?\n%s",
                         enable ? "Enable" : "Disable", entry->name, detail);
        if (!wt_action_confirm(prompt, assume_yes)) {
            StringCchPrintfA(msg, msg_cap, "Cancelled. Startup entry unchanged.");
            free(entries);
            return WT_ERR_CANCELLED;
        }
    }

    WT_Result wr = wt_startup_write_approved(hive_tag, subkey, value_name, enable);
    if (wr != WT_OK) {
        StringCchPrintfA(msg, msg_cap, "Failed to update startup entry (%s).",
                         wt_result_to_string(wr));
        free(entries);
        return wr;
    }

    WT_RollbackRecord rec;
    ZeroMemory(&rec, sizeof(rec));
    StringCchCopyW(rec.action_type, ARRAYSIZE(rec.action_type), L"startup_approved");
    StringCchCopyW(rec.action_id, ARRAYSIZE(rec.action_id), id);
    StringCchPrintfW(rec.description, ARRAYSIZE(rec.description),
                     L"Startup '%s': %s -> %s", entry->name,
                     prev_enabled ? L"enabled" : L"disabled",
                     enable ? L"enabled" : L"disabled");
    /* previous_value encodes how to restore: hive|subkey|name|prevbyte */
    StringCchPrintfW(rec.previous_value, ARRAYSIZE(rec.previous_value),
                     L"%s|%s|%s|%s", hive_tag, subkey, value_name,
                     prev_enabled ? L"02" : L"03");
    StringCchPrintfW(rec.new_value, ARRAYSIZE(rec.new_value),
                     L"%s|%s|%s|%s", hive_tag, subkey, value_name,
                     enable ? L"02" : L"03");

    WT_Result rr = wt_rollback_write(&rec);
    if (rr == WT_OK) {
        StringCchPrintfA(msg, msg_cap, "Startup entry '%ls' %s. Rollback id: %ls",
                         entry->name, enable ? "enabled" : "disabled", rec.id);
    } else {
        WT_LOGW("could not write rollback record (%s)", wt_result_to_string(rr));
        StringCchPrintfA(msg, msg_cap, "Startup entry '%ls' %s. (rollback not saved)",
                         entry->name, enable ? "enabled" : "disabled");
    }

    free(entries);
    return WT_OK;
}

WT_Result wt_startup_write_delayed(const wchar_t *hive_tag,
                                   const wchar_t *subkey,
                                   const wchar_t *value_name,
                                   unsigned long delay_seconds)
{
    HKEY root = wt_hive_from_tag(hive_tag);
    HKEY key = NULL;
    LONG rc = RegCreateKeyExW(root, subkey, 0, NULL, 0,
                              KEY_SET_VALUE | KEY_QUERY_VALUE, NULL, &key, NULL);
    if (rc == ERROR_ACCESS_DENIED) {
        return WT_ERR_ACCESS_DENIED;
    }
    if (rc != ERROR_SUCCESS) {
        return WT_ERR_WIN32;
    }

    BYTE blob[12] = {0};
    blob[0] = 0x06;
    DWORD ms = delay_seconds * 1000u;
    memcpy(&blob[4], &ms, sizeof(ms));
    rc = RegSetValueExW(key, value_name, 0, REG_BINARY, blob, sizeof(blob));
    RegCloseKey(key);

    if (rc == ERROR_ACCESS_DENIED) {
        return WT_ERR_ACCESS_DENIED;
    }
    return (rc == ERROR_SUCCESS) ? WT_OK : WT_ERR_WIN32;
}

static const WT_StartupEntry *wt_startup_find_entry(const wchar_t *id,
                                                    WT_StartupEntry *entries,
                                                    size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (_wcsicmp(entries[i].id, id) == 0) {
            return &entries[i];
        }
    }
    return NULL;
}

/* Copies the matching task into `out`. Returns 1 on success. */
static int wt_task_find_entry(const wchar_t *id, WT_ScheduledTask *out)
{
    WT_ScheduledTask *tasks;
    size_t count = 0;
    size_t i;

    if (out == NULL) {
        return 0;
    }
    tasks = (WT_ScheduledTask *)malloc(sizeof(WT_ScheduledTask) *
                                       WT_MAX_SCHEDULED_TASKS);
    if (tasks == NULL) {
        return 0;
    }
    if (wt_collect_scheduled_tasks(tasks, WT_MAX_SCHEDULED_TASKS, &count,
                                   WT_TASK_FILTER_ALL) != WT_OK) {
        free(tasks);
        return 0;
    }
    for (i = 0; i < count; ++i) {
        if (_wcsicmp(tasks[i].id, id) == 0) {
            *out = tasks[i];
            free(tasks);
            return 1;
        }
    }
    free(tasks);
    return 0;
}

WT_Result wt_action_set_startup_delay(const wchar_t *id,
                                      unsigned long delay_seconds,
                                      int assume_yes,
                                      char *msg, size_t msg_cap)
{
    if (msg != NULL && msg_cap > 0) {
        msg[0] = '\0';
    }
    if (id == NULL || id[0] == L'\0' || delay_seconds == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    wt_action_begin_confirm_source(assume_yes);

    WT_StartupEntry *entries =
        (WT_StartupEntry *)malloc(sizeof(WT_StartupEntry) * WT_MAX_STARTUP_ENTRIES);
    if (entries == NULL) {
        return WT_ERR_OUT_OF_MEMORY;
    }
    size_t count = 0;
    if (wt_collect_startup_entries(entries, WT_MAX_STARTUP_ENTRIES, &count) != WT_OK) {
        free(entries);
        StringCchPrintfA(msg, msg_cap, "Could not read startup entries.");
        return WT_ERR_WIN32;
    }

    WT_StartupEntry *entry = NULL;
    for (size_t i = 0; i < count; ++i) {
        if (_wcsicmp(entries[i].id, id) == 0) {
            entry = &entries[i];
            break;
        }
    }
    if (entry == NULL) {
        StringCchPrintfA(msg, msg_cap,
                         "No startup entry with id '%ls'. "
                         "List ids with 'wintune startup'.", id);
        free(entries);
        return WT_ERR_NOT_FOUND;
    }

    const wchar_t *hive_tag = NULL;
    const wchar_t *subkey = NULL;
    WT_Result loc = wt_startup_approved_location(entry->source, &hive_tag, &subkey);
    if (loc != WT_OK) {
        StringCchPrintfA(msg, msg_cap,
                         "Delayed start is not supported for this startup source.");
        free(entries);
        return loc;
    }

    if (_wcsicmp(hive_tag, L"HKLM") == 0 && !wt_is_process_elevated()) {
        wt_print_admin_required_message(stderr);
        free(entries);
        return WT_ERR_ACCESS_DENIED;
    }

    /* Phase 88: publisher, path, and measured impact in the confirm. */
    {
        char detail[768];
        char prompt[960];
        wt_startup_enrich_confirm_context(entry);
        wt_startup_format_confirm_detail(entry, detail, sizeof(detail));
        StringCchPrintfA(prompt, sizeof(prompt),
                         "Delay startup entry '%ls' by %lu seconds?\n%s",
                         entry->name, delay_seconds, detail);
        if (!wt_action_confirm(prompt, assume_yes)) {
            StringCchPrintfA(msg, msg_cap, "Cancelled. Startup entry unchanged.");
            free(entries);
            return WT_ERR_CANCELLED;
        }
    }

    WT_Result wr = wt_startup_write_delayed(hive_tag, subkey, entry->name,
                                              delay_seconds);
    if (wr != WT_OK) {
        StringCchPrintfA(msg, msg_cap, "Failed to set startup delay (%s).",
                         wt_result_to_string(wr));
        free(entries);
        return wr;
    }

    WT_RollbackRecord rec;
    ZeroMemory(&rec, sizeof(rec));
    StringCchCopyW(rec.action_type, ARRAYSIZE(rec.action_type), L"startup_delay");
    StringCchCopyW(rec.action_id, ARRAYSIZE(rec.action_id), id);
    StringCchPrintfW(rec.description, ARRAYSIZE(rec.description),
                     L"Startup delay '%s': %lu s", entry->name, delay_seconds);
    StringCchPrintfW(rec.previous_value, ARRAYSIZE(rec.previous_value),
                     L"%s|%s|%s|immediate", hive_tag, subkey, entry->name);
    StringCchPrintfW(rec.new_value, ARRAYSIZE(rec.new_value),
                     L"%s|%s|%s|delay:%lu", hive_tag, subkey, entry->name,
                     delay_seconds);

    WT_Result rr = wt_rollback_write(&rec);
    if (rr == WT_OK) {
        StringCchPrintfA(msg, msg_cap,
                         "Startup entry '%ls' delayed by %lu s. Rollback id: %ls",
                         entry->name, delay_seconds, rec.id);
    } else {
        StringCchPrintfA(msg, msg_cap,
                         "Startup entry '%ls' delayed by %lu s. (rollback not saved)",
                         entry->name, delay_seconds);
    }

    free(entries);
    return WT_OK;
}

WT_Result wt_action_set_task_enabled(const wchar_t *id,
                                     int enable,
                                     int assume_yes,
                                     char *msg, size_t msg_cap)
{
    if (msg != NULL && msg_cap > 0) {
        msg[0] = '\0';
    }
    if (id == NULL || id[0] == L'\0') {
        return WT_ERR_INVALID_ARGUMENT;
    }
    wt_action_begin_confirm_source(assume_yes);

    WT_ScheduledTask task;
    if (!wt_task_find_entry(id, &task)) {
        StringCchPrintfA(msg, msg_cap,
                         "No scheduled task with id '%ls'. "
                         "List ids with 'wintune tasks list'.", id);
        return WT_ERR_NOT_FOUND;
    }
    if (wt_task_is_protected(&task)) {
        StringCchPrintfA(msg, msg_cap,
                         "Refusing to change a protected Microsoft/security task.");
        return WT_ERR_NOT_SUPPORTED;
    }

    wchar_t path[256];
    if (wt_task_path_from_id(id, path, ARRAYSIZE(path)) != WT_OK) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    if ((enable && task.enabled) || (!enable && !task.enabled)) {
        StringCchPrintfA(msg, msg_cap, "Task '%ls' is already %s.",
                         task.name, enable ? "enabled" : "disabled");
        return WT_OK;
    }

    char prompt[320];
    StringCchPrintfA(prompt, sizeof(prompt), "%s scheduled task '%ls'?",
                     enable ? "Enable" : "Disable", task.name);
    if (!wt_action_confirm(prompt, assume_yes)) {
        StringCchPrintfA(msg, msg_cap, "Cancelled. Task unchanged.");
        return WT_ERR_CANCELLED;
    }

    WT_Result wr = wt_task_set_enabled(path, enable);
    if (wr != WT_OK) {
        StringCchPrintfA(msg, msg_cap, "Failed to update task (%s).",
                         wt_result_to_string(wr));
        return wr;
    }

    WT_RollbackRecord rec;
    ZeroMemory(&rec, sizeof(rec));
    StringCchCopyW(rec.action_type, ARRAYSIZE(rec.action_type), L"task_enabled");
    StringCchCopyW(rec.action_id, ARRAYSIZE(rec.action_id), id);
    StringCchPrintfW(rec.description, ARRAYSIZE(rec.description),
                     L"Task '%s': %s -> %s", task.name,
                     task.enabled ? L"enabled" : L"disabled",
                     enable ? L"enabled" : L"disabled");
    StringCchPrintfW(rec.previous_value, ARRAYSIZE(rec.previous_value),
                     L"%s|%s", path, task.enabled ? L"1" : L"0");
    StringCchPrintfW(rec.new_value, ARRAYSIZE(rec.new_value),
                     L"%s|%s", path, enable ? L"1" : L"0");

    WT_Result rr = wt_rollback_write(&rec);
    if (rr == WT_OK) {
        StringCchPrintfA(msg, msg_cap, "Task '%ls' %s. Rollback id: %ls",
                         task.name, enable ? "enabled" : "disabled", rec.id);
    } else {
        StringCchPrintfA(msg, msg_cap, "Task '%ls' %s. (rollback not saved)",
                         task.name, enable ? "enabled" : "disabled");
    }
    return WT_OK;
}

WT_Result wt_action_set_task_delay(const wchar_t *id,
                                   unsigned long delay_seconds,
                                   int assume_yes,
                                   char *msg, size_t msg_cap)
{
    if (msg != NULL && msg_cap > 0) {
        msg[0] = '\0';
    }
    if (id == NULL || id[0] == L'\0' || delay_seconds == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    wt_action_begin_confirm_source(assume_yes);

    WT_ScheduledTask task;
    if (!wt_task_find_entry(id, &task)) {
        StringCchPrintfA(msg, msg_cap,
                         "No scheduled task with id '%ls'. "
                         "List ids with 'wintune tasks list'.", id);
        return WT_ERR_NOT_FOUND;
    }
    if (wt_task_is_protected(&task)) {
        StringCchPrintfA(msg, msg_cap,
                         "Refusing to change a protected Microsoft/security task.");
        return WT_ERR_NOT_SUPPORTED;
    }
    if (task.trigger_kind != WT_TASK_TRIGGER_LOGON) {
        StringCchPrintfA(msg, msg_cap,
                         "Task '%ls' has no logon trigger; delay applies to "
                         "logon-triggered tasks only.", task.name);
        return WT_ERR_NOT_SUPPORTED;
    }

    wchar_t path[256];
    if (wt_task_path_from_id(id, path, ARRAYSIZE(path)) != WT_OK) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    char prompt[384];
    StringCchPrintfA(prompt, sizeof(prompt),
                     "Delay logon task '%ls' by %lu seconds?",
                     task.name, delay_seconds);
    if (!wt_action_confirm(prompt, assume_yes)) {
        StringCchPrintfA(msg, msg_cap, "Cancelled. Task unchanged.");
        return WT_ERR_CANCELLED;
    }

    WT_Result wr = wt_task_set_logon_delay(path, delay_seconds);
    if (wr != WT_OK) {
        StringCchPrintfA(msg, msg_cap, "Failed to set task delay (%s).",
                         wt_result_to_string(wr));
        return wr;
    }

    WT_RollbackRecord rec;
    ZeroMemory(&rec, sizeof(rec));
    StringCchCopyW(rec.action_type, ARRAYSIZE(rec.action_type), L"task_delay");
    StringCchCopyW(rec.action_id, ARRAYSIZE(rec.action_id), id);
    StringCchPrintfW(rec.description, ARRAYSIZE(rec.description),
                     L"Task delay '%s': %lu s", task.name, delay_seconds);
    StringCchPrintfW(rec.previous_value, ARRAYSIZE(rec.previous_value),
                     L"%s|delay:%lu", path, task.delay_seconds);
    StringCchPrintfW(rec.new_value, ARRAYSIZE(rec.new_value),
                     L"%s|delay:%lu", path, delay_seconds);

    WT_Result rr = wt_rollback_write(&rec);
    if (rr == WT_OK) {
        StringCchPrintfA(msg, msg_cap,
                         "Task '%ls' logon delay set to %lu s. Rollback id: %ls",
                         task.name, delay_seconds, rec.id);
    } else {
        StringCchPrintfA(msg, msg_cap,
                         "Task '%ls' logon delay set to %lu s. (rollback not saved)",
                         task.name, delay_seconds);
    }
    return WT_OK;
}
