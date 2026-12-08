#include "system/power.h"

#include <windows.h>
#include <powrprof.h>
#include <strsafe.h>
#include <stdlib.h>

/* Standard Windows power scheme GUIDs. These are fixed across locales, so
 * matching by GUID avoids depending on the (localized) friendly name. */
static const GUID WT_GUID_BALANCED =
    {0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}};
static const GUID WT_GUID_HIGH_PERF =
    {0x8c5e7fda, 0xe8bf, 0x4a96, {0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c}};
static const GUID WT_GUID_POWER_SAVER =
    {0xa1841308, 0x3541, 0x4fab, {0xbc, 0x81, 0xf7, 0x15, 0x56, 0xf2, 0x0b, 0x4a}};
static const GUID WT_GUID_ULTIMATE =
    {0xe9a42b02, 0xd5df, 0x448d, {0xaa, 0x00, 0x03, 0xf1, 0x47, 0x49, 0xeb, 0x61}};

/* Official processor settings GUIDs — read-only plan caps (Phase 29). */
static const GUID WT_GUID_PROCESSOR_SETTINGS =
    {0x54533251, 0x82be, 0x4824, {0x96, 0xc1, 0x47, 0xb6, 0x0b, 0x74, 0x0d, 0x00}};
static const GUID WT_GUID_PROCTHROTTLEMAX =
    {0xbc5038f7, 0x23e0, 0x4960, {0x96, 0xda, 0x33, 0xab, 0xaf, 0x59, 0x35, 0xec}};

/* Windows 11 power-mode overlay GUIDs (winnt.h). Not power-plan GUIDs. */
static const GUID WT_GUID_MODE_BEST_EFFICIENCY =
    {0x961cc777, 0x2547, 0x4f9d, {0x81, 0x74, 0x7d, 0x86, 0x18, 0x1b, 0x8a, 0x7a}};
static const GUID WT_GUID_MODE_BALANCED =
    {0x00000000, 0x0000, 0x0000, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};
static const GUID WT_GUID_MODE_BETTER_PERFORMANCE =
    {0x3af9b8d9, 0x7c97, 0x431d, {0xad, 0x78, 0x34, 0xa8, 0xbf, 0xea, 0x43, 0x9f}};
static const GUID WT_GUID_MODE_BEST_PERFORMANCE =
    {0xded574b5, 0x45a0, 0x4f42, {0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38}};

typedef DWORD (WINAPI *WT_PowerGetModeFn)(GUID *mode);
typedef DWORD (WINAPI *WT_PowerSetModeFn)(const GUID *mode);

static const GUID *wt_power_scheme_guid(WT_PowerScheme scheme)
{
    switch (scheme) {
    case WT_POWER_BALANCED:    return &WT_GUID_BALANCED;
    case WT_POWER_HIGH_PERF:   return &WT_GUID_HIGH_PERF;
    case WT_POWER_POWER_SAVER: return &WT_GUID_POWER_SAVER;
    case WT_POWER_ULTIMATE:    return &WT_GUID_ULTIMATE;
    default:                   return NULL;
    }
}

const char *wt_power_mode_token(WT_PowerMode mode)
{
    switch (mode) {
    case WT_POWER_MODE_BEST_EFFICIENCY:    return "best_efficiency";
    case WT_POWER_MODE_BALANCED:           return "balanced";
    case WT_POWER_MODE_BETTER_PERFORMANCE: return "better_performance";
    case WT_POWER_MODE_BEST_PERFORMANCE:   return "best_performance";
    default:                               return "unknown";
    }
}

const char *wt_power_mode_label(WT_PowerMode mode)
{
    switch (mode) {
    case WT_POWER_MODE_BEST_EFFICIENCY:    return "Best power efficiency";
    case WT_POWER_MODE_BALANCED:           return "Balanced";
    case WT_POWER_MODE_BETTER_PERFORMANCE: return "Better performance";
    case WT_POWER_MODE_BEST_PERFORMANCE:   return "Best performance";
    default:                               return "Unknown";
    }
}

WT_PowerMode wt_power_active_mode(const WT_PowerInfo *info, int *ok)
{
    int have = 0;
    WT_PowerMode mode = WT_POWER_MODE_UNKNOWN;
    if (info != NULL) {
        if (info->on_ac == 0 && info->mode_dc_ok) {
            have = 1;
            mode = info->mode_dc;
        } else if (info->on_ac == 1 && info->mode_ac_ok) {
            have = 1;
            mode = info->mode_ac;
        }
    }
    if (ok != NULL) {
        *ok = have;
    }
    return mode;
}

static WT_PowerMode wt_power_mode_from_guid(const GUID *guid)
{
    if (guid == NULL) {
        return WT_POWER_MODE_UNKNOWN;
    }
    if (IsEqualGUID(guid, &WT_GUID_MODE_BEST_EFFICIENCY)) {
        return WT_POWER_MODE_BEST_EFFICIENCY;
    }
    if (IsEqualGUID(guid, &WT_GUID_MODE_BALANCED)) {
        return WT_POWER_MODE_BALANCED;
    }
    if (IsEqualGUID(guid, &WT_GUID_MODE_BETTER_PERFORMANCE)) {
        return WT_POWER_MODE_BETTER_PERFORMANCE;
    }
    if (IsEqualGUID(guid, &WT_GUID_MODE_BEST_PERFORMANCE)) {
        return WT_POWER_MODE_BEST_PERFORMANCE;
    }
    return WT_POWER_MODE_UNKNOWN;
}

/* Resolved once. NULL when this Windows build has no power-mode export
 * (Windows 10). The calls are read-only. */
static void wt_power_read_modes(WT_PowerInfo *out)
{
    HMODULE mod = GetModuleHandleW(L"powrprof.dll");
    WT_PowerGetModeFn get_ac;
    WT_PowerGetModeFn get_dc;
    GUID guid;

    if (mod == NULL) {
        return;
    }
    get_ac = (WT_PowerGetModeFn)GetProcAddress(mod, "PowerGetUserConfiguredACPowerMode");
    get_dc = (WT_PowerGetModeFn)GetProcAddress(mod, "PowerGetUserConfiguredDCPowerMode");
    if (get_ac != NULL && get_ac(&guid) == ERROR_SUCCESS) {
        out->mode_ac = wt_power_mode_from_guid(&guid);
        out->mode_ac_ok = 1;
    }
    if (get_dc != NULL && get_dc(&guid) == ERROR_SUCCESS) {
        out->mode_dc = wt_power_mode_from_guid(&guid);
        out->mode_dc_ok = 1;
    }
}

const char *wt_power_scheme_name(WT_PowerScheme scheme)
{
    switch (scheme) {
    case WT_POWER_BALANCED:     return "Balanced";
    case WT_POWER_HIGH_PERF:    return "High performance";
    case WT_POWER_POWER_SAVER: return "Power saver";
    case WT_POWER_ULTIMATE:     return "Ultimate performance";
    default:                    return "Unknown";
    }
}

static void wt_power_read_friendly_name(const GUID *scheme, wchar_t *out, size_t count)
{
    DWORD bytes = 0;
    if (PowerReadFriendlyName(NULL, scheme, NULL, NULL, NULL, &bytes) != ERROR_SUCCESS
            || bytes == 0) {
        return;
    }

    BYTE *buffer = (BYTE *)malloc(bytes);
    if (buffer == NULL) {
        return;
    }
    if (PowerReadFriendlyName(NULL, scheme, NULL, NULL, buffer, &bytes) == ERROR_SUCCESS) {
        StringCchCopyW(out, count, (const wchar_t *)buffer);
    }
    free(buffer);
}

static int wt_power_read_throttle_max(const GUID *scheme, int ac)
{
    if (scheme == NULL) {
        return -1;
    }
    DWORD value = 0;
    DWORD rc;
    if (ac) {
        rc = PowerReadACValueIndex(NULL, scheme, &WT_GUID_PROCESSOR_SETTINGS,
                                   &WT_GUID_PROCTHROTTLEMAX, &value);
    } else {
        rc = PowerReadDCValueIndex(NULL, scheme, &WT_GUID_PROCESSOR_SETTINGS,
                                   &WT_GUID_PROCTHROTTLEMAX, &value);
    }
    if (rc != ERROR_SUCCESS) {
        return -1;
    }
    if (value > 100) {
        value = 100;
    }
    return (int)value;
}

static void wt_power_read_battery_budget(WT_PowerInfo *out)
{
    SYSTEM_BATTERY_STATE bat;
    ZeroMemory(&bat, sizeof(bat));
    LONG st = (LONG)CallNtPowerInformation(SystemBatteryState, NULL, 0, &bat,
                                           sizeof(bat));
    if (st != 0) {
        return;
    }

    out->battery_present = bat.BatteryPresent ? 1 : 0;
    if (!bat.BatteryPresent) {
        return;
    }

    out->charging = bat.Charging ? 1 : 0;
    out->discharging = bat.Discharging ? 1 : 0;
    out->rate_mw = (int)bat.Rate;
    out->rate_ok = 1;
    if (bat.EstimatedTime != (ULONG)-1 && bat.EstimatedTime != 0) {
        out->estimated_seconds = (int)bat.EstimatedTime;
    }
    if (bat.RemainingCapacity != 0) {
        out->remaining_mwh = (int)bat.RemainingCapacity;
    }
    if (bat.MaxCapacity != 0) {
        out->full_mwh = (int)bat.MaxCapacity;
    }

    if (bat.AcOnLine) {
        out->on_ac = 1;
    } else {
        out->on_ac = 0;
    }
}

WT_Result wt_collect_power_info(WT_PowerInfo *out)
{
    if (out == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    ZeroMemory(out, sizeof(*out));
    out->scheme = WT_POWER_UNKNOWN;
    out->on_ac = -1;
    out->battery_percent = -1;
    out->battery_present = -1;
    out->charging = -1;
    out->discharging = -1;
    out->estimated_seconds = -1;
    out->remaining_mwh = -1;
    out->full_mwh = -1;
    out->processor_max_pct_ac = -1;
    out->processor_max_pct_dc = -1;
    out->processor_capped = 0;
    StringCchCopyW(out->active_name, ARRAYSIZE(out->active_name), L"Unknown");

    GUID *active = NULL;
    if (PowerGetActiveScheme(NULL, &active) == ERROR_SUCCESS && active != NULL) {
        if (IsEqualGUID(active, &WT_GUID_BALANCED)) {
            out->scheme = WT_POWER_BALANCED;
        } else if (IsEqualGUID(active, &WT_GUID_HIGH_PERF)) {
            out->scheme = WT_POWER_HIGH_PERF;
        } else if (IsEqualGUID(active, &WT_GUID_POWER_SAVER)) {
            out->scheme = WT_POWER_POWER_SAVER;
        } else if (IsEqualGUID(active, &WT_GUID_ULTIMATE)) {
            out->scheme = WT_POWER_ULTIMATE;
        }

        wt_power_read_friendly_name(active, out->active_name,
                                    ARRAYSIZE(out->active_name));
        out->processor_max_pct_ac = wt_power_read_throttle_max(active, 1);
        out->processor_max_pct_dc = wt_power_read_throttle_max(active, 0);
        LocalFree(active);
    }

    SYSTEM_POWER_STATUS status;
    if (GetSystemPowerStatus(&status)) {
        if (status.ACLineStatus == 0) {
            out->on_ac = 0;
        } else if (status.ACLineStatus == 1) {
            out->on_ac = 1;
        }
        if (status.BatteryLifePercent <= 100) {
            out->battery_percent = status.BatteryLifePercent;
        }
        if (status.BatteryFlag == 128) {
            out->battery_present = 0;
        } else if ((status.BatteryFlag & 0x80) == 0 &&
                   status.BatteryLifePercent <= 100) {
            if (out->battery_present < 0) {
                out->battery_present = 1;
            }
        }
        if ((status.BatteryFlag & 8) != 0) {
            out->charging = 1;
        }
    }

    wt_power_read_battery_budget(out);
    wt_power_read_modes(out);

    if (out->on_ac == 1 && out->processor_max_pct_ac >= 0 &&
        out->processor_max_pct_ac < 100) {
        out->processor_capped = 1;
    } else if (out->on_ac == 0 && out->processor_max_pct_dc >= 0 &&
               out->processor_max_pct_dc < 100) {
        out->processor_capped = 1;
    }

    return WT_OK;
}

WT_PowerScheme wt_power_scheme_from_token(const wchar_t *token)
{
    if (token == NULL) {
        return WT_POWER_UNKNOWN;
    }
    if (_wcsicmp(token, L"balanced") == 0) {
        return WT_POWER_BALANCED;
    }
    if (_wcsicmp(token, L"performance") == 0 ||
        _wcsicmp(token, L"high") == 0 ||
        _wcsicmp(token, L"high-performance") == 0) {
        return WT_POWER_HIGH_PERF;
    }
    if (_wcsicmp(token, L"saver") == 0 ||
        _wcsicmp(token, L"powersaver") == 0 ||
        _wcsicmp(token, L"power-saver") == 0) {
        return WT_POWER_POWER_SAVER;
    }
    if (_wcsicmp(token, L"ultimate") == 0) {
        return WT_POWER_ULTIMATE;
    }
    return WT_POWER_UNKNOWN;
}

static WT_Result wt_guid_to_string(const GUID *g, wchar_t *out, size_t count)
{
    HRESULT hr = StringCchPrintfW(
        out, count,
        L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
        (unsigned long)g->Data1,
        (unsigned int)g->Data2,
        (unsigned int)g->Data3,
        (unsigned int)g->Data4[0], (unsigned int)g->Data4[1],
        (unsigned int)g->Data4[2], (unsigned int)g->Data4[3],
        (unsigned int)g->Data4[4], (unsigned int)g->Data4[5],
        (unsigned int)g->Data4[6], (unsigned int)g->Data4[7]);
    return SUCCEEDED(hr) ? WT_OK : WT_ERR_BUFFER_TOO_SMALL;
}

static WT_Result wt_guid_from_string(const wchar_t *s, GUID *out)
{
    unsigned long d1 = 0;
    unsigned int d2 = 0, d3 = 0;
    unsigned int b[8] = {0};
    int n = swscanf_s(
        s,
        L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
        &d1, &d2, &d3,
        &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &b[6], &b[7]);
    if (n != 11) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    out->Data1 = (DWORD)d1;
    out->Data2 = (WORD)d2;
    out->Data3 = (WORD)d3;
    for (int i = 0; i < 8; ++i) {
        out->Data4[i] = (BYTE)b[i];
    }
    return WT_OK;
}

WT_Result wt_power_scheme_guid_string(WT_PowerScheme scheme,
                                      wchar_t *out, size_t count)
{
    if (out == NULL || count == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    const GUID *g = wt_power_scheme_guid(scheme);
    if (g == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    return wt_guid_to_string(g, out, count);
}

WT_Result wt_power_get_active_guid_string(wchar_t *out, size_t count)
{
    if (out == NULL || count == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    GUID *active = NULL;
    if (PowerGetActiveScheme(NULL, &active) != ERROR_SUCCESS || active == NULL) {
        return WT_ERR_WIN32;
    }
    WT_Result r = wt_guid_to_string(active, out, count);
    LocalFree(active);
    return r;
}

WT_Result wt_power_set_active_scheme(WT_PowerScheme scheme)
{
    const GUID *g = wt_power_scheme_guid(scheme);
    if (g == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    DWORD bytes = 0;
    if (PowerReadFriendlyName(NULL, g, NULL, NULL, NULL, &bytes) != ERROR_SUCCESS) {
        return WT_ERR_NOT_FOUND;
    }

    GUID local = *g;
    DWORD rc = PowerSetActiveScheme(NULL, &local);
    if (rc == ERROR_FILE_NOT_FOUND) {
        return WT_ERR_NOT_FOUND;
    }
    if (rc == ERROR_ACCESS_DENIED) {
        return WT_ERR_ACCESS_DENIED;
    }
    return (rc == ERROR_SUCCESS) ? WT_OK : WT_ERR_WIN32;
}

WT_Result wt_power_set_active_guid_string(const wchar_t *guid_str)
{
    if (guid_str == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    GUID g;
    WT_Result r = wt_guid_from_string(guid_str, &g);
    if (r != WT_OK) {
        return r;
    }
    DWORD rc = PowerSetActiveScheme(NULL, &g);
    if (rc == ERROR_FILE_NOT_FOUND) {
        return WT_ERR_NOT_FOUND;
    }
    if (rc == ERROR_ACCESS_DENIED) {
        return WT_ERR_ACCESS_DENIED;
    }
    return (rc == ERROR_SUCCESS) ? WT_OK : WT_ERR_WIN32;
}

static const GUID *wt_power_mode_guid(WT_PowerMode mode)
{
    switch (mode) {
    case WT_POWER_MODE_BEST_EFFICIENCY:    return &WT_GUID_MODE_BEST_EFFICIENCY;
    case WT_POWER_MODE_BALANCED:           return &WT_GUID_MODE_BALANCED;
    case WT_POWER_MODE_BETTER_PERFORMANCE: return &WT_GUID_MODE_BETTER_PERFORMANCE;
    case WT_POWER_MODE_BEST_PERFORMANCE:   return &WT_GUID_MODE_BEST_PERFORMANCE;
    default:                               return NULL;
    }
}

WT_PowerMode wt_power_mode_from_token(const wchar_t *token)
{
    if (token == NULL || token[0] == L'\0') {
        return WT_POWER_MODE_UNKNOWN;
    }
    if (_wcsicmp(token, L"best_efficiency") == 0 ||
        _wcsicmp(token, L"efficiency") == 0 ||
        _wcsicmp(token, L"better_battery") == 0) {
        return WT_POWER_MODE_BEST_EFFICIENCY;
    }
    if (_wcsicmp(token, L"balanced") == 0) {
        return WT_POWER_MODE_BALANCED;
    }
    if (_wcsicmp(token, L"better_performance") == 0 ||
        _wcsicmp(token, L"better") == 0) {
        return WT_POWER_MODE_BETTER_PERFORMANCE;
    }
    if (_wcsicmp(token, L"best_performance") == 0 ||
        _wcsicmp(token, L"performance") == 0 ||
        _wcsicmp(token, L"best") == 0) {
        return WT_POWER_MODE_BEST_PERFORMANCE;
    }
    return WT_POWER_MODE_UNKNOWN;
}

int wt_power_mode_set_available(void)
{
    HMODULE mod = GetModuleHandleW(L"powrprof.dll");
    if (mod == NULL) {
        mod = LoadLibraryW(L"powrprof.dll");
    }
    if (mod == NULL) {
        return 0;
    }
    return GetProcAddress(mod, "PowerSetUserConfiguredACPowerMode") != NULL &&
           GetProcAddress(mod, "PowerSetUserConfiguredDCPowerMode") != NULL;
}

WT_Result wt_power_mode_guid_string(WT_PowerMode mode, wchar_t *out, size_t count)
{
    const GUID *g = wt_power_mode_guid(mode);
    if (out == NULL || count == 0 || g == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    return wt_guid_to_string(g, out, count);
}

WT_Result wt_power_set_user_mode(WT_PowerMode mode, int on_ac)
{
    const GUID *g = wt_power_mode_guid(mode);
    HMODULE mod;
    WT_PowerSetModeFn set_fn;
    GUID local;
    DWORD rc;

    if (g == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    mod = GetModuleHandleW(L"powrprof.dll");
    if (mod == NULL) {
        mod = LoadLibraryW(L"powrprof.dll");
    }
    if (mod == NULL) {
        return WT_ERR_NOT_SUPPORTED;
    }
    set_fn = (WT_PowerSetModeFn)GetProcAddress(
        mod, on_ac ? "PowerSetUserConfiguredACPowerMode"
                   : "PowerSetUserConfiguredDCPowerMode");
    if (set_fn == NULL) {
        return WT_ERR_NOT_SUPPORTED;
    }
    local = *g;
    rc = set_fn(&local);
    if (rc == ERROR_ACCESS_DENIED) {
        return WT_ERR_ACCESS_DENIED;
    }
    if (rc == ERROR_INVALID_PARAMETER || rc == ERROR_NOT_SUPPORTED) {
        return WT_ERR_NOT_SUPPORTED;
    }
    return (rc == ERROR_SUCCESS) ? WT_OK : WT_ERR_WIN32;
}

WT_Result wt_power_set_user_mode_guid_string(const wchar_t *guid_str, int on_ac)
{
    GUID g;
    WT_Result r;
    if (guid_str == NULL || guid_str[0] == L'\0') {
        return WT_ERR_INVALID_ARGUMENT;
    }
    r = wt_guid_from_string(guid_str, &g);
    if (r != WT_OK) {
        return r;
    }
    {
        WT_PowerMode mode = wt_power_mode_from_guid(&g);
        if (mode == WT_POWER_MODE_UNKNOWN &&
            !IsEqualGUID(&g, &WT_GUID_MODE_BALANCED)) {
            /* Still try raw GUID restore for forward compatibility. */
        }
        (void)mode;
    }
    {
        HMODULE mod = GetModuleHandleW(L"powrprof.dll");
        WT_PowerSetModeFn set_fn;
        DWORD rc;
        if (mod == NULL) {
            mod = LoadLibraryW(L"powrprof.dll");
        }
        if (mod == NULL) {
            return WT_ERR_NOT_SUPPORTED;
        }
        set_fn = (WT_PowerSetModeFn)GetProcAddress(
            mod, on_ac ? "PowerSetUserConfiguredACPowerMode"
                       : "PowerSetUserConfiguredDCPowerMode");
        if (set_fn == NULL) {
            return WT_ERR_NOT_SUPPORTED;
        }
        rc = set_fn(&g);
        if (rc == ERROR_ACCESS_DENIED) {
            return WT_ERR_ACCESS_DENIED;
        }
        return (rc == ERROR_SUCCESS) ? WT_OK : WT_ERR_WIN32;
    }
}
