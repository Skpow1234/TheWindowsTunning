#include "tui/tui.h"
#include "tui/tui_screen.h"
#include "tui/tui_theme.h"
#include "core/history.h"
#include "tui/tui_widgets.h"
#include "tui/tui_input.h"
#include "tui/tui_compare.h"

#include "cli/cli.h"
#include "platform/console.h"
#include "platform/paths.h"
#include "common/units.h"
#include "metrics/memory.h"
#include "metrics/disk.h"
#include "metrics/process.h"
#include "metrics/network.h"
#include "metrics/gpu.h"
#include "system/os_info.h"
#include "system/power.h"
#include "system/services.h"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strsafe.h>

#define WT_TUI_DEFAULT_INTERVAL_MS 1000
#define WT_TUI_POLL_STEP_MS 40
#define WT_TUI_TOP_PROC 64
#define WT_TUI_PROC_SAMPLE_MS 250
#define WT_TUI_HIST_LEN 24
#define WT_TUI_MIN_COLS 48
#define WT_TUI_MIN_ROWS 14
#define WT_TUI_SAFE_MIN_COLS 36
#define WT_TUI_SAFE_MIN_ROWS 12
#define WT_TUI_MAX_WIDTH 140

typedef enum WT_TuiView {
    WT_VIEW_OVERVIEW = 0,
    WT_VIEW_DISK,
    WT_VIEW_MEMORY,
    WT_VIEW_NETWORK,
    WT_VIEW_GPU,
    WT_VIEW_POWER,
    WT_VIEW_SERVICES,
    WT_VIEW_COMPARE,
    WT_VIEW_RECS, /* Phase 109 */
    WT_VIEW_HELP
} WT_TuiView;

typedef struct WT_TuiHistory {
    double cpu[WT_TUI_HIST_LEN];
    double mem[WT_TUI_HIST_LEN];
    double disk[WT_TUI_HIST_LEN];
    double net_rx[WT_TUI_HIST_LEN]; /* bytes/sec */
    double net_tx[WT_TUI_HIST_LEN]; /* bytes/sec */
    size_t count;
    size_t next;
} WT_TuiHistory;

typedef struct WT_TuiState {
    WT_TuiView view;
    WT_ProcessSort sort;
    size_t proc_scroll;
    size_t svc_scroll;
    int paused;
    int include_network; /* opt-in per-process TCP rates */
    int low_update;      /* Phase 111: slower refresh */
    int filter_active;
    wchar_t filter[48];  /* Phase 107 substring filter */
    int last_rows;
    int last_cols;
    char status[160];
    ULONGLONG status_until_ms;
    WT_TuiHistory hist;
    WT_TuiComparePair compare;
} WT_TuiState;

static volatile int g_tui_stop = 0;

static BOOL WINAPI wt_tui_ctrl_handler(DWORD ctrl_type)
{
    switch (ctrl_type) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
        g_tui_stop = 1;
        return TRUE;
    default:
        return FALSE;
    }
}

typedef struct WT_TuiPdh {
    PDH_HQUERY query;
    PDH_HCOUNTER cpu;
    PDH_HCOUNTER disk;
    int ok;
} WT_TuiPdh;

static void wt_tui_pdh_open(WT_TuiPdh *p)
{
    p->query = NULL;
    p->cpu = NULL;
    p->disk = NULL;
    p->ok = 0;

    if (PdhOpenQueryW(NULL, 0, &p->query) != ERROR_SUCCESS) {
        return;
    }
    PdhAddEnglishCounterW(p->query, L"\\Processor(_Total)\\% Processor Time",
                          0, &p->cpu);
    PdhAddEnglishCounterW(p->query, L"\\PhysicalDisk(_Total)\\% Disk Time",
                          0, &p->disk);
    PdhCollectQueryData(p->query);
    p->ok = 1;
}

static double wt_tui_pdh_value(PDH_HCOUNTER counter)
{
    if (counter == NULL) {
        return -1.0;
    }
    PDH_FMT_COUNTERVALUE value;
    DWORD type = 0;
    if (PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, &type, &value)
            == ERROR_SUCCESS && value.CStatus == PDH_CSTATUS_VALID_DATA) {
        return value.doubleValue;
    }
    return -1.0;
}

static void wt_tui_pdh_read(WT_TuiPdh *p, double *cpu, double *disk)
{
    *cpu = -1.0;
    *disk = -1.0;
    if (!p->ok) {
        return;
    }
    if (PdhCollectQueryData(p->query) != ERROR_SUCCESS) {
        return;
    }
    *cpu = wt_tui_pdh_value(p->cpu);
    *disk = wt_tui_pdh_value(p->disk);
}

static void wt_tui_pdh_close(WT_TuiPdh *p)
{
    if (p->query != NULL) {
        PdhCloseQuery(p->query);
        p->query = NULL;
    }
    p->ok = 0;
}

static void wt_tui_human(unsigned long long bytes, char *out, size_t cap)
{
    wchar_t w[32];
    if (wt_format_bytes(bytes, w, 32) != WT_OK) {
        w[0] = L'\0';
    }
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
}

static void wt_tui_rate(double bytes_per_sec, char *out, size_t cap)
{
    const char *unit = "B/s";
    double v = bytes_per_sec;
    if (v >= 1024.0 * 1024.0) {
        v /= 1024.0 * 1024.0;
        unit = "MB/s";
    } else if (v >= 1024.0) {
        v /= 1024.0;
        unit = "KB/s";
    }
    snprintf(out, cap, "%.1f %s", v, unit);
}

static void wt_tui_hist_push(WT_TuiHistory *h, double cpu, double mem,
                             double disk, double net_rx, double net_tx)
{
    if (h == NULL) {
        return;
    }
    h->cpu[h->next] = cpu < 0.0 ? 0.0 : cpu;
    h->mem[h->next] = mem < 0.0 ? 0.0 : mem;
    h->disk[h->next] = disk < 0.0 ? 0.0 : disk;
    h->net_rx[h->next] = net_rx < 0.0 ? 0.0 : net_rx;
    h->net_tx[h->next] = net_tx < 0.0 ? 0.0 : net_tx;
    h->next = (h->next + 1) % WT_TUI_HIST_LEN;
    if (h->count < WT_TUI_HIST_LEN) {
        h->count++;
    }
}

static void wt_tui_hist_copy(const WT_TuiHistory *h, const double *src,
                             double *out, size_t *out_count)
{
    size_t n = h->count;
    *out_count = n;
    if (n == 0) {
        return;
    }
    size_t start = (h->next + WT_TUI_HIST_LEN - n) % WT_TUI_HIST_LEN;
    for (size_t i = 0; i < n; ++i) {
        out[i] = src[(start + i) % WT_TUI_HIST_LEN];
    }
}

/* Scales absolute samples into 0..100 relative to the window max (for net). */
static void wt_tui_hist_normalize(const double *src, size_t n, double *out)
{
    double max = 0.0;
    for (size_t i = 0; i < n; ++i) {
        if (src[i] > max) {
            max = src[i];
        }
    }
    if (max <= 0.0) {
        for (size_t i = 0; i < n; ++i) {
            out[i] = 0.0;
        }
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        out[i] = (src[i] / max) * 100.0;
    }
}

static void wt_tui_set_status(WT_TuiState *st, const char *msg, unsigned hold_ms)
{
    if (st == NULL) {
        return;
    }
    if (msg == NULL) {
        st->status[0] = '\0';
        st->status_until_ms = 0;
        return;
    }
    StringCchCopyA(st->status, ARRAYSIZE(st->status), msg);
    st->status_until_ms = GetTickCount64() + hold_ms;
}

static const char *wt_tui_il(WT_IntegrityLevel level)
{
    switch (level) {
    case WT_INTEGRITY_UNTRUSTED:   return "untr";
    case WT_INTEGRITY_LOW:         return "low";
    case WT_INTEGRITY_MEDIUM:      return "med";
    case WT_INTEGRITY_MEDIUM_PLUS: return "med+";
    case WT_INTEGRITY_HIGH:        return "high";
    case WT_INTEGRITY_SYSTEM:      return "sys";
    case WT_INTEGRITY_PROTECTED:   return "prot";
    case WT_INTEGRITY_UNKNOWN:
    default:                       return "-";
    }
}

static void wt_tui_session(const WT_ProcessInfo *p, char *out, size_t cap)
{
    if (p != NULL && p->session_ok) {
        snprintf(out, cap, "%lu", p->session_id);
    } else if (out != NULL && cap > 0) {
        snprintf(out, cap, "-");
    }
}

static const char *wt_tui_sort_name(WT_ProcessSort sort)
{
    switch (sort) {
    case WT_PROCESS_SORT_CPU: return "cpu";
    case WT_PROCESS_SORT_DISK: return "disk";
    case WT_PROCESS_SORT_NETWORK: return "net";
    case WT_PROCESS_SORT_NAME: return "name";
    default: return "memory";
    }
}

static void wt_tui_write_error_log(const char *reason)
{
    wchar_t dir[MAX_PATH];
    wchar_t path[MAX_PATH];
    FILE *f = NULL;
    SYSTEMTIME ut;
    if (reason == NULL) {
        reason = "unknown";
    }
    if (wt_paths_user_data_dir(dir, ARRAYSIZE(dir)) != WT_OK) {
        return;
    }
    (void)wt_paths_ensure_dir(dir);
    GetSystemTime(&ut);
    if (FAILED(StringCchPrintfW(path, ARRAYSIZE(path),
                                L"%s\\tui-error-%04u%02u%02u-%02u%02u%02u.log",
                                dir, ut.wYear, ut.wMonth, ut.wDay, ut.wHour,
                                ut.wMinute, ut.wSecond))) {
        return;
    }
    if (_wfopen_s(&f, path, L"wb") != 0 || f == NULL) {
        return;
    }
    fprintf(f, "WinTune TUI session error\n");
    fprintf(f, "utc=%04u-%02u-%02uT%02u:%02u:%02uZ\n", ut.wYear, ut.wMonth,
            ut.wDay, ut.wHour, ut.wMinute, ut.wSecond);
    fprintf(f, "reason=%s\n", reason);
    fclose(f);
}

static int wt_tui_clipboard_set_text(const wchar_t *text)
{
    size_t bytes;
    HGLOBAL mem;
    wchar_t *locked;
    if (text == NULL) {
        return 0;
    }
    bytes = (wcslen(text) + 1) * sizeof(wchar_t);
    if (!OpenClipboard(NULL)) {
        return 0;
    }
    EmptyClipboard();
    mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem == NULL) {
        CloseClipboard();
        return 0;
    }
    locked = (wchar_t *)GlobalLock(mem);
    if (locked == NULL) {
        GlobalFree(mem);
        CloseClipboard();
        return 0;
    }
    memcpy(locked, text, bytes);
    GlobalUnlock(mem);
    if (SetClipboardData(CF_UNICODETEXT, mem) == NULL) {
        GlobalFree(mem);
        CloseClipboard();
        return 0;
    }
    CloseClipboard();
    return 1;
}

static void wt_tui_render_header(WT_TuiScreen *s, const WT_TuiTheme *t, int width,
                                 const WT_OsInfo *os, int os_ok,
                                 const WT_TuiState *st)
{
    (void)width;
    char host[80] = "unknown";
    char uptime[40] = "?";
    if (os_ok) {
        WideCharToMultiByte(CP_UTF8, 0, os->hostname, -1, host, sizeof(host), NULL, NULL);
        wchar_t up[32];
        if (wt_format_duration_ms(os->uptime_ms, up, 32) == WT_OK) {
            WideCharToMultiByte(CP_UTF8, 0, up, -1, uptime, sizeof(uptime), NULL, NULL);
        }
    }

    WT_PowerInfo power;
    char power_str[64] = "unknown";
    if (wt_collect_power_info(&power) == WT_OK) {
        const char *src = power.on_ac == 1 ? " (AC)"
                        : power.on_ac == 0 ? " (battery)" : "";
        snprintf(power_str, sizeof(power_str), "%s%s",
                 wt_power_scheme_name(power.scheme), src);
    }

    const char *pause = (st != NULL && st->paused) ? "  [PAUSED]" : "";
    const char *safe_tag = (t != NULL && t->safe_layout) ? "  [SAFE]" : "";
    if (t != NULL && t->a11y_labels) {
        wt_tui_screen_line(
            s,
            "%s%sWinTune Live dashboard%s%s%s   Host name: %s   Uptime: %s   "
            "Power plan: %s",
            wt_tui_bold(t), wt_tui_cyan(t), wt_tui_reset(t), pause, safe_tag,
            host, uptime, power_str);
    } else {
        wt_tui_screen_line(
            s, "%s%sWinTune Live%s%s%s   Host: %s   Up: %s   Power: %s",
            wt_tui_bold(t), wt_tui_cyan(t), wt_tui_reset(t), pause, safe_tag,
            host, uptime, power_str);
    }
    wt_tui_rule_line(s, t, width);
}

static void wt_tui_render_gauges(WT_TuiScreen *s, const WT_TuiTheme *t,
                                 double cpu, double mem_pct, double disk,
                                 const WT_MemoryMetrics *mem, int mem_ok,
                                 double rx, double tx, int net_ok,
                                 const WT_TuiHistory *hist)
{
    char mem_suffix[64] = "";
    if (mem_ok) {
        char used[32], total[32];
        wt_tui_human(mem->used_physical_bytes, used, sizeof(used));
        wt_tui_human(mem->total_physical_bytes, total, sizeof(total));
        snprintf(mem_suffix, sizeof(mem_suffix), "%s / %s", used, total);
    }

    int bar_w = t->gauge_width;
    const char *cpu_l = (t->a11y_labels) ? "CPU usage" : "CPU";
    const char *ram_l = (t->a11y_labels) ? "Memory" : "RAM";
    const char *dsk_l = (t->a11y_labels) ? "Disk act." : "DISK";
    wt_tui_gauge_line(s, t, cpu_l, cpu < 0 ? 0.0 : cpu, bar_w,
                      cpu < 0 ? "(sampling)" : "");
    wt_tui_gauge_line(s, t, ram_l, mem_ok ? mem_pct : 0.0, bar_w, mem_suffix);
    wt_tui_gauge_line(s, t, dsk_l, disk < 0 ? 0.0 : disk, bar_w,
                      disk < 0 ? "(sampling)" : "active");

    if (hist != NULL && hist->count > 1 && !t->skip_sparklines) {
        double cpu_s[WT_TUI_HIST_LEN], mem_s[WT_TUI_HIST_LEN], disk_s[WT_TUI_HIST_LEN];
        size_t n = 0;
        wt_tui_hist_copy(hist, hist->cpu, cpu_s, &n);
        wt_tui_sparkline_line(s, t, t->a11y_labels ? "CPU trend" : "cpu~",
                              cpu_s, n);
        wt_tui_hist_copy(hist, hist->mem, mem_s, &n);
        wt_tui_sparkline_line(s, t, t->a11y_labels ? "Mem trend" : "ram~",
                              mem_s, n);
        wt_tui_hist_copy(hist, hist->disk, disk_s, &n);
        wt_tui_sparkline_line(s, t, t->a11y_labels ? "Disk trend" : "dsk~",
                              disk_s, n);
    }

    char rxs[24] = "n/a", txs[24] = "n/a";
    if (net_ok) {
        wt_tui_rate(rx, rxs, sizeof(rxs));
        wt_tui_rate(tx, txs, sizeof(txs));
    }
    if (t->a11y_labels) {
        wt_tui_screen_line(s, "Network  down %-12s  up %-12s", rxs, txs);
    } else {
        wt_tui_screen_line(s, "NET   down %-12s  up %-12s", rxs, txs);
    }

    if (hist != NULL && hist->count > 1 && !t->skip_sparklines) {
        double rx_s[WT_TUI_HIST_LEN], tx_s[WT_TUI_HIST_LEN];
        double rx_n[WT_TUI_HIST_LEN], tx_n[WT_TUI_HIST_LEN];
        size_t n = 0;
        wt_tui_hist_copy(hist, hist->net_rx, rx_s, &n);
        wt_tui_hist_normalize(rx_s, n, rx_n);
        wt_tui_sparkline_line(s, t, t->a11y_labels ? "Net down" : "dn~", rx_n,
                              n);
        wt_tui_hist_copy(hist, hist->net_tx, tx_s, &n);
        wt_tui_hist_normalize(tx_s, n, tx_n);
        wt_tui_sparkline_line(s, t, t->a11y_labels ? "Net up" : "up~", tx_n, n);
    }
}

static void wt_tui_render_processes(WT_TuiScreen *s, const WT_TuiTheme *t,
                                    const WT_ProcessInfo *procs, size_t count,
                                    size_t scroll, int max_rows,
                                    WT_ProcessSort sort)
{
    if (count == 0) {
        wt_tui_empty_line(s, t, "(no process data — press r to refresh)");
        return;
    }

    int show_cpu = 0;
    int show_net = 0;
    for (size_t i = 0; i < count; ++i) {
        if (procs[i].cpu_percent >= 0.0) {
            show_cpu = 1;
        }
        if (procs[i].net_recv_bytes_per_sec >= 0.0 ||
            procs[i].net_send_bytes_per_sec >= 0.0 ||
            procs[i].udp_recv_bytes_per_sec >= 0.0 ||
            procs[i].udp_send_bytes_per_sec >= 0.0) {
            show_net = 1;
        }
    }

    wt_tui_screen_line(s, "%ssort:%s %-6s  %sscroll:%s %zu/%zu%s",
                       wt_tui_dim(t), wt_tui_reset(t), wt_tui_sort_name(sort),
                       wt_tui_dim(t), wt_tui_reset(t),
                       scroll + 1 > count ? count : scroll + 1, count,
                       show_net ? "  net:on" : "");

    if (show_cpu && show_net) {
        wt_tui_screen_line(
            s, "%s%-6s %-6s %-4s %-4s %-12s %6s %8s %7s %7s %5s %4s%s",
            wt_tui_dim(t),
            "PID", "PPID", "Sess", "IL",
            t->a11y_labels ? "Process name" : "Process",
            t->a11y_labels ? "CPU%" : "CPU%",
            t->a11y_labels ? "Memory" : "Memory",
            t->a11y_labels ? "Disk/s" : "Disk",
            t->a11y_labels ? "Net/s" : "Net", "Hnd", "GDI", wt_tui_reset(t));
    } else if (show_cpu) {
        wt_tui_screen_line(
            s, "%s%-6s %-6s %-4s %-4s %-14s %6s %8s %8s %5s %4s%s",
            wt_tui_dim(t),
            "PID", "PPID", "Sess", "IL",
            t->a11y_labels ? "Process name" : "Process", "CPU%", "Memory",
            t->a11y_labels ? "Disk I/O" : "Disk", "Hnd", "GDI", wt_tui_reset(t));
    } else {
        wt_tui_screen_line(
            s, "%s%-6s %-6s %-4s %-4s %-16s %10s %10s %5s %4s%s", wt_tui_dim(t),
            "PID", "PPID", "Sess", "IL",
            t->a11y_labels ? "Process name" : "Process", "Memory",
            t->a11y_labels ? "Private bytes" : "Private", "Hnd", "GDI",
            wt_tui_reset(t));
    }

    if (scroll >= count) {
        scroll = count > 0 ? count - 1 : 0;
    }

    int shown = 0;
    for (size_t i = scroll; i < count && shown < max_rows; ++i, ++shown) {
        char name[64];
        int name_cols;
        WideCharToMultiByte(CP_UTF8, 0, procs[i].name, -1, name, sizeof(name),
                            NULL, NULL);
        /* %-.*s precision is bytes; keep ASCII/UTF-8 names within column
         * width without splitting a multibyte sequence. */
        name_cols = (show_cpu && show_net) ? 12 : (show_cpu ? 14 : 16);
        {
            int nbytes = 0;
            int cols = 0;
            while (name[nbytes] != '\0' && cols < name_cols) {
                unsigned char c = (unsigned char)name[nbytes];
                int clen = 1;
                if (c >= 0xF0) {
                    clen = 4;
                } else if (c >= 0xE0) {
                    clen = 3;
                } else if (c >= 0xC0) {
                    clen = 2;
                }
                if (name[nbytes + clen - 1] == '\0') {
                    break;
                }
                nbytes += clen;
                cols++;
            }
            name[nbytes] = '\0';
        }
        char ws[32], pv[32], sess[8], handles[16], gdi[16];
        wt_tui_human(procs[i].working_set_bytes, ws, sizeof(ws));
        wt_tui_human(procs[i].private_bytes, pv, sizeof(pv));
        wt_tui_session(&procs[i], sess, sizeof(sess));
        if (procs[i].handle_ok) {
            snprintf(handles, sizeof(handles), "%lu", procs[i].handle_count);
        } else {
            snprintf(handles, sizeof(handles), "-");
        }
        if (procs[i].gdi_ok) {
            snprintf(gdi, sizeof(gdi), "%lu", procs[i].gdi_count);
        } else {
            snprintf(gdi, sizeof(gdi), "-");
        }
        const char *il = wt_tui_il(procs[i].integrity);

        if (wt_tui_screen_remaining(s) <= 0) {
            break;
        }

        if (show_cpu && show_net) {
            double disk_rate = 0.0;
            if (procs[i].disk_read_bytes_per_sec >= 0.0) {
                disk_rate += procs[i].disk_read_bytes_per_sec;
            }
            if (procs[i].disk_write_bytes_per_sec >= 0.0) {
                disk_rate += procs[i].disk_write_bytes_per_sec;
            }
            double net_rate = 0.0;
            if (procs[i].net_recv_bytes_per_sec >= 0.0) {
                net_rate += procs[i].net_recv_bytes_per_sec;
            }
            if (procs[i].net_send_bytes_per_sec >= 0.0) {
                net_rate += procs[i].net_send_bytes_per_sec;
            }
            if (procs[i].udp_recv_bytes_per_sec >= 0.0) {
                net_rate += procs[i].udp_recv_bytes_per_sec;
            }
            if (procs[i].udp_send_bytes_per_sec >= 0.0) {
                net_rate += procs[i].udp_send_bytes_per_sec;
            }
            char disk[32], net[32];
            wt_tui_rate(disk_rate, disk, sizeof(disk));
            wt_tui_rate(net_rate, net, sizeof(net));
            if (procs[i].cpu_percent >= 0.0) {
                wt_tui_screen_line(
                    s, "%-6lu %-6lu %-4s %-4s %-12s %5.1f%% %8s %7s %7s %5s %4s",
                    procs[i].pid, procs[i].parent_pid, sess, il, name,
                    procs[i].cpu_percent, ws, disk, net, handles, gdi);
            } else {
                wt_tui_screen_line(
                    s, "%-6lu %-6lu %-4s %-4s %-12s %6s %8s %7s %7s %5s %4s",
                    procs[i].pid, procs[i].parent_pid, sess, il, name, "-", ws,
                    disk, net, handles, gdi);
            }
        } else if (show_cpu) {
            double disk_rate = 0.0;
            if (procs[i].disk_read_bytes_per_sec >= 0.0) {
                disk_rate += procs[i].disk_read_bytes_per_sec;
            }
            if (procs[i].disk_write_bytes_per_sec >= 0.0) {
                disk_rate += procs[i].disk_write_bytes_per_sec;
            }
            char disk[32];
            wt_tui_rate(disk_rate, disk, sizeof(disk));
            if (procs[i].cpu_percent >= 0.0) {
                wt_tui_screen_line(
                    s, "%-6lu %-6lu %-4s %-4s %-14s %5.1f%% %8s %8s %5s %4s",
                    procs[i].pid, procs[i].parent_pid, sess, il, name,
                    procs[i].cpu_percent, ws, disk, handles, gdi);
            } else {
                wt_tui_screen_line(
                    s, "%-6lu %-6lu %-4s %-4s %-14s %6s %8s %8s %5s %4s",
                    procs[i].pid, procs[i].parent_pid, sess, il, name, "-", ws,
                    disk, handles, gdi);
            }
        } else {
            wt_tui_screen_line(
                s, "%-6lu %-6lu %-4s %-4s %-16s %10s %10s %5s %4s",
                procs[i].pid, procs[i].parent_pid, sess, il, name, ws, pv,
                handles, gdi);
        }
    }

    if (scroll + (size_t)shown < count) {
        wt_tui_empty_line(s, t, "... more (j/k or arrows to scroll)");
    }
    size_t hung_n = 0;
    size_t cycle_n = 0;
    for (size_t i = 0; i < count; ++i) {
        if (procs[i].hung) {
            hung_n++;
        }
        if (procs[i].wait_cycle) {
            cycle_n++;
        }
    }
    if (hung_n > 0) {
        wt_tui_screen_line(s, "%swait-chain:%s %zu hung, %zu deadlock (read-only)%s",
                           wt_tui_dim(t), wt_tui_reset(t), hung_n, cycle_n,
                           wt_tui_reset(t));
    }
}

static void wt_tui_render_disk(WT_TuiScreen *s, const WT_TuiTheme *t, double active)
{
    WT_DiskVolumeMetrics vols[32];
    size_t n = 0;
    wt_tui_screen_line(s, "%s%-8s %16s %16s %10s%s",
                       wt_tui_dim(t), "Volume", "Free", "Total", "Free %",
                       wt_tui_reset(t));
    if (wt_collect_disk_volumes(vols, 32, &n) == WT_OK && n > 0) {
        for (size_t i = 0; i < n; ++i) {
            char root[16], freeb[32], totalb[32];
            WideCharToMultiByte(CP_UTF8, 0, vols[i].root_path, -1, root,
                                sizeof(root), NULL, NULL);
            wt_tui_human(vols[i].free_bytes, freeb, sizeof(freeb));
            wt_tui_human(vols[i].total_bytes, totalb, sizeof(totalb));
            wt_tui_screen_line(s, "%-8s %16s %16s %9.1f%%",
                               root, freeb, totalb, vols[i].free_percent);
        }
    } else {
        wt_tui_empty_line(s, t, "(disk volume metrics unavailable)");
    }
    wt_tui_screen_line(s, "");
    if (active < 0.0) {
        wt_tui_empty_line(s, t, "Disk active time: (sampling)");
    } else {
        wt_tui_screen_line(s, "Disk active time: %s%.0f%%%s",
                           wt_tui_color_for_pct(t, active), active,
                           wt_tui_reset(t));
    }
}

static void wt_tui_render_memory(WT_TuiScreen *s, const WT_TuiTheme *t,
                                 const WT_MemoryMetrics *mem, int mem_ok,
                                 const WT_ProcessInfo *procs, size_t count,
                                 size_t scroll, int max_rows,
                                 WT_ProcessSort sort)
{
    if (mem_ok) {
        char total[32], used[32], avail[32];
        wt_tui_human(mem->total_physical_bytes, total, sizeof(total));
        wt_tui_human(mem->used_physical_bytes, used, sizeof(used));
        wt_tui_human(mem->available_physical_bytes, avail, sizeof(avail));
        wt_tui_screen_line(s, "Total: %-12s  Used: %-12s  Available: %-12s  (%.1f%% used)",
                           total, used, avail, mem->used_percent);
        if (mem->standby_ok || mem->modified_ok || mem->compression_ok) {
            char standby[32] = "n/a";
            char modified[32] = "n/a";
            char compressed[32] = "n/a";
            if (mem->standby_ok) {
                wt_tui_human(mem->standby_bytes, standby, sizeof(standby));
            }
            if (mem->modified_ok) {
                wt_tui_human(mem->modified_bytes, modified, sizeof(modified));
            }
            if (mem->compression_ok) {
                wt_tui_human(mem->compression_bytes, compressed, sizeof(compressed));
            }
            wt_tui_screen_line(s, "Standby: %-10s  Modified: %-10s  Compression: %-10s",
                               standby, modified, compressed);
        }
    } else {
        wt_tui_empty_line(s, t, "(memory metrics unavailable)");
    }
    wt_tui_screen_line(s, "");
    wt_tui_render_processes(s, t, procs, count, scroll, max_rows, sort);
}

static void wt_tui_render_network(WT_TuiScreen *s, const WT_TuiTheme *t,
                                  const WT_NetTotals *now, int net_ok,
                                  double rx, double tx)
{
    if (!net_ok) {
        wt_tui_empty_line(s, t, "(network metrics unavailable)");
        return;
    }
    char rxs[24], txs[24], inb[32], outb[32];
    wt_tui_rate(rx, rxs, sizeof(rxs));
    wt_tui_rate(tx, txs, sizeof(txs));
    wt_tui_human(now->in_bytes, inb, sizeof(inb));
    wt_tui_human(now->out_bytes, outb, sizeof(outb));
    wt_tui_screen_line(s, "Active interfaces: %u", now->interface_count);
    wt_tui_screen_line(s, "");
    wt_tui_screen_line(s, "Throughput   down %-14s  up %-14s", rxs, txs);
    wt_tui_screen_line(s, "Cumulative   in   %-14s  out %-14s", inb, outb);
    if (now->adapter_count > 0) {
        unsigned int shown = 0;
        wt_tui_screen_line(s, "");
        for (unsigned int i = 0; i < now->adapter_count && shown < 6; ++i) {
            const WT_NetAdapter *adapter = &now->adapters[i];
            char name[48];
            char down[24];
            char up[24];
            WideCharToMultiByte(CP_UTF8, 0,
                                adapter->name[0] != L'\0' ? adapter->name
                                                          : L"(adapter)",
                                -1, name, sizeof(name), NULL, NULL);
            if (adapter->recv_bytes_per_sec >= 0.0) {
                wt_tui_rate(adapter->recv_bytes_per_sec, down, sizeof(down));
            } else {
                snprintf(down, sizeof(down), "n/a");
            }
            if (adapter->send_bytes_per_sec >= 0.0) {
                wt_tui_rate(adapter->send_bytes_per_sec, up, sizeof(up));
            } else {
                snprintf(up, sizeof(up), "n/a");
            }
            wt_tui_screen_line(s, "%-16s %-8s  down %-10s  up %-10s", name,
                               wt_net_adapter_kind_token(adapter->kind), down, up);
            shown++;
        }
    }
    wt_tui_screen_line(s, "");
    wt_tui_empty_line(s, t,
                      "Per-process TCP rates: press w (or --include-network).");
    wt_tui_empty_line(s, t,
                      "Uses IP Helper Extended Stats; no payload capture.");
}

static void wt_tui_render_gpu(WT_TuiScreen *s, const WT_TuiTheme *t)
{
    WT_GpuMetrics gpu;
    if (wt_collect_gpu_metrics(250, &gpu) != WT_OK) {
        wt_tui_empty_line(s, t, "(GPU / display metrics unavailable)");
        return;
    }

    if (gpu.display.available) {
        wt_tui_screen_line(s, "Displays: %u active   primary %ux%u",
                           gpu.display.display_count, gpu.display.primary_width,
                           gpu.display.primary_height);
        for (unsigned int mi = 0; mi < gpu.display.monitor_count && mi < 4; ++mi) {
            const WT_DisplayMonitor *mon = &gpu.display.monitors[mi];
            char name[64];
            WideCharToMultiByte(CP_UTF8, 0,
                                mon->name[0] != L'\0' ? mon->name : L"(monitor)",
                                -1, name, sizeof(name), NULL, NULL);
            {
                char hz[16];
                if (mon->refresh_hz >= 0.0) {
                    snprintf(hz, sizeof(hz), "%.0f Hz", mon->refresh_hz);
                } else {
                    snprintf(hz, sizeof(hz), "n/a");
                }
                if (mon->hdr_ok) {
                    wt_tui_screen_line(s, "  %-24.24s %4ux%-4u %6s  HDR %s%s",
                                       name, mon->width, mon->height, hz,
                                       mon->hdr_enabled ? "on" : "off",
                                       mon->primary ? "  primary" : "");
                } else {
                    wt_tui_screen_line(s, "  %-24.24s %4ux%-4u %6s%s",
                                       name, mon->width, mon->height, hz,
                                       mon->primary ? "  primary" : "");
                }
            }
        }
        wt_tui_screen_line(s, "");
    }

    if (!gpu.adapters_ok || gpu.adapter_count == 0) {
        wt_tui_empty_line(s, t, "(no hardware GPU adapters found)");
        return;
    }

    wt_tui_screen_line(s, "%s%-36s %10s %8s%s", wt_tui_dim(t), "Adapter",
                       "Dedicated", "Busy", wt_tui_reset(t));
    for (size_t i = 0; i < gpu.adapter_count; ++i) {
        char name[96], ded[32];
        WideCharToMultiByte(CP_UTF8, 0, gpu.adapters[i].name, -1, name,
                            sizeof(name), NULL, NULL);
        wt_tui_human(gpu.adapters[i].dedicated_bytes, ded, sizeof(ded));
        if (gpu.adapters[i].utilization_ok) {
            wt_tui_screen_line(s, "%-36.36s %10s %6.0f%%", name, ded,
                               gpu.adapters[i].utilization_percent);
        } else {
            wt_tui_screen_line(s, "%-36.36s %10s %8s", name, ded, "n/a");
        }
        size_t shown = 0;
        for (size_t p = 0; p < gpu.adapters[i].process_count && shown < 4; ++p) {
            const WT_GpuProcessUse *use = &gpu.adapters[i].processes[p];
            if (use->engine_percent < 0.5) {
                continue;
            }
            char pname[64];
            if (use->name[0] != L'\0') {
                WideCharToMultiByte(CP_UTF8, 0, use->name, -1, pname,
                                    sizeof(pname), NULL, NULL);
            } else {
                snprintf(pname, sizeof(pname), "pid %lu", use->pid);
            }
            wt_tui_screen_line(s, "  %sengine%s %-22.22s %6.0f%%",
                               wt_tui_dim(t), wt_tui_reset(t), pname,
                               use->engine_percent);
            shown++;
        }
    }
    wt_tui_screen_line(s, "");
    wt_tui_empty_line(s, t, "Busy = max GPU Engine utilization (PDH). Read-only.");
    wt_tui_empty_line(s, t, "Engine lines are per-process GPU time on that adapter.");
    wt_tui_empty_line(s, t, "WinTune never changes drivers, clocks, or FPS settings.");
}

static void wt_tui_render_power(WT_TuiScreen *s, const WT_TuiTheme *t)
{
    WT_PowerInfo p;
    if (wt_collect_power_info(&p) != WT_OK) {
        wt_tui_empty_line(s, t, "(power information unavailable)");
        return;
    }
    char plan_name[128];
    WideCharToMultiByte(CP_UTF8, 0, p.active_name, -1, plan_name,
                        sizeof(plan_name), NULL, NULL);
    wt_tui_screen_line(s, "Active plan : %s (%s)", plan_name,
                       wt_power_scheme_name(p.scheme));
    wt_tui_screen_line(s, "Power source: %s",
                       p.on_ac == 1 ? "AC (plugged in)"
                       : p.on_ac == 0 ? "Battery" : "unknown");
    if (p.battery_percent >= 0) {
        wt_tui_screen_line(s, "Battery     : %d%%%s%s", p.battery_percent,
                           p.charging == 1 ? " charging" : "",
                           p.discharging == 1 ? " discharging" : "");
    }
    if (p.rate_ok && p.rate_mw < 0) {
        wt_tui_screen_line(s, "Discharge   : %.1f W",
                           (-(double)p.rate_mw) / 1000.0);
        if (p.on_ac == 0 && p.estimated_seconds > 0) {
            wt_tui_screen_line(s, "Est. remain : ~%d min",
                               p.estimated_seconds / 60);
        }
    } else if (p.rate_ok && p.rate_mw > 0) {
        wt_tui_screen_line(s, "Charge      : %.1f W",
                           ((double)p.rate_mw) / 1000.0);
    }
    if (p.mode_ac_ok) {
        wt_tui_screen_line(s, "Mode (AC)   : %s", wt_power_mode_label(p.mode_ac));
    }
    if (p.mode_dc_ok) {
        wt_tui_screen_line(s, "Mode (batt.): %s", wt_power_mode_label(p.mode_dc));
    }
    if (p.processor_max_pct_ac >= 0 || p.processor_max_pct_dc >= 0) {
        char acbuf[16], dcbuf[16];
        if (p.processor_max_pct_ac >= 0) {
            snprintf(acbuf, sizeof(acbuf), "%d%%", p.processor_max_pct_ac);
        } else {
            snprintf(acbuf, sizeof(acbuf), "n/a");
        }
        if (p.processor_max_pct_dc >= 0) {
            snprintf(dcbuf, sizeof(dcbuf), "%d%%", p.processor_max_pct_dc);
        } else {
            snprintf(dcbuf, sizeof(dcbuf), "n/a");
        }
        wt_tui_screen_line(s, "CPU max AC/DC: %s / %s%s", acbuf, dcbuf,
                           p.processor_capped ? " (capped)" : "");
    }
    wt_tui_screen_line(s, "");
    wt_tui_empty_line(s, t,
                      "Use 'wintune power --set <plan>' to change the plan.");
    wt_tui_empty_line(s, t, "Power mode is recorded only and is not changed.");
    wt_tui_empty_line(s, t,
                      "Read-only budget hints — no fan or firmware changes.");
}

static void wt_tui_render_services(WT_TuiScreen *s, const WT_TuiTheme *t,
                                   const WT_ServiceInfo *svcs, size_t count,
                                   int loaded, size_t scroll, int max_rows)
{
    if (!loaded) {
        wt_tui_empty_line(s, t, "(collecting services...)");
        return;
    }
    if (count == 0) {
        wt_tui_empty_line(s, t, "(no services found — access denied?)");
        return;
    }

    size_t running = 0, stopped = 0, autostart = 0;
    size_t run_idx[WT_MAX_SERVICES];
    size_t run_n = 0;
    for (size_t i = 0; i < count; ++i) {
        if (svcs[i].state == WT_SVC_STATE_RUNNING) {
            running++;
            if (run_n < WT_MAX_SERVICES) {
                run_idx[run_n++] = i;
            }
        }
        if (svcs[i].state == WT_SVC_STATE_STOPPED) stopped++;
        if (svcs[i].start_type == WT_SVC_START_AUTO) autostart++;
    }
    wt_tui_screen_line(s, "Total: %zu   running: %zu   stopped: %zu   auto-start: %zu",
                       count, running, stopped, autostart);
    wt_tui_screen_line(s, "");
    wt_tui_screen_line(s, "%s%-34s %-9s %-9s %-7s%s",
                       wt_tui_dim(t), "Name", "State", "Start", "PID",
                       wt_tui_reset(t));

    if (run_n == 0) {
        wt_tui_empty_line(s, t, "(no running services in list)");
        return;
    }
    if (scroll >= run_n) {
        scroll = run_n - 1;
    }

    int shown = 0;
    for (size_t i = scroll; i < run_n && shown < max_rows; ++i, ++shown) {
        const WT_ServiceInfo *svc = &svcs[run_idx[i]];
        char name[48];
        WideCharToMultiByte(CP_UTF8, 0, svc->name, -1, name, sizeof(name),
                            NULL, NULL);
        if (svc->pid == 0) {
            wt_tui_screen_line(s, "%-34.34s %-9s %-9s %-7s", name,
                               wt_service_state_name(svc->state),
                               wt_service_start_type_name(svc->start_type), "-");
        } else {
            wt_tui_screen_line(s, "%-34.34s %-9s %-9s %-7lu", name,
                               wt_service_state_name(svc->state),
                               wt_service_start_type_name(svc->start_type),
                               svc->pid);
        }
    }
    if (scroll + (size_t)shown < run_n) {
        wt_tui_empty_line(s, t, "... more (j/k or arrows to scroll)");
    }
}

static void wt_tui_render_help(WT_TuiScreen *s, const WT_TuiTheme *t)
{
    wt_tui_screen_line(s, "%sKeyboard%s", wt_tui_bold(t), wt_tui_reset(t));
    wt_tui_screen_line(s, "");
    wt_tui_screen_line(s, "  o       Overview (CPU/RAM/disk/net + top processes)");
    wt_tui_screen_line(s, "  d/m/n/g Disk / Memory / Network / GPU views");
    wt_tui_screen_line(s, "  p/s     Power / Services views");
    wt_tui_screen_line(s, "  f       Recommendations panel (read-only)");
    wt_tui_screen_line(s, "  c       Before/after compare view");
    wt_tui_screen_line(s, "  t       Cycle sort: cpu → mem → disk → net → name");
    wt_tui_screen_line(s, "  1..5    Sort CPU / Memory / Disk / Network / Name");
    wt_tui_screen_line(s, "  /       Filter processes by name substring");
    wt_tui_screen_line(s, "  w       Toggle per-process net columns");
    wt_tui_screen_line(s, "  u       Low-update mode (slower refresh; SSH-friendly)");
    wt_tui_screen_line(s, "  v       Cycle theme (saved locally)");
    wt_tui_screen_line(s, "  y       Copy selected/top process row to clipboard");
    wt_tui_screen_line(s, "  j/k     Scroll (arrows / PgUp / PgDn)");
    wt_tui_screen_line(s, "  Space   Pause / resume refresh");
    wt_tui_screen_line(s, "  e       Export snapshot");
    wt_tui_screen_line(s, "  b/a     Mark before / after snapshot");
    wt_tui_screen_line(s, "  r       Refresh now");
    wt_tui_screen_line(s, "  ?/h     Toggle this help");
    wt_tui_screen_line(s, "  q       Quit (Esc / Ctrl+C also quit)");
    wt_tui_screen_line(s, "");
    wt_tui_empty_line(s, t,
                      "Themes: default|compact|mono|high-contrast|ssh (v cycles; --theme sets)");
    wt_tui_empty_line(s, t, "SSH: wintune tui --safe-terminal  (or --theme ssh / u low-update)");
    wt_tui_empty_line(s, t, "Compare deltas are sample differences — not lasting gains.");
    wt_tui_empty_line(s, t, "WinTune never changes the system from the dashboard.");
    wt_tui_empty_line(s, t, "Apply from CLI: wintune apply <ID>  (TUI stays read-only)");
}

static void wt_tui_render_recs(WT_TuiScreen *s, const WT_TuiTheme *t)
{
    wchar_t latest[MAX_PATH];
    FILE *f = NULL;
    char line[512];
    int shown = 0;
    wt_tui_screen_line(s, "%sRecommendations%s (read-only)", wt_tui_bold(t),
                       wt_tui_reset(t));
    wt_tui_empty_line(s, t, "Apply from CLI only: wintune apply <ID> [--dry-run]");
    wt_tui_screen_line(s, "");
    if (wt_history_latest_path(latest, ARRAYSIZE(latest)) != WT_OK ||
        _wfopen_s(&f, latest, L"rb") != 0 || f == NULL) {
        wt_tui_empty_line(s, t, "No history yet. Run: wintune scan");
        wt_tui_empty_line(s, t, "Or: wintune recommend");
        return;
    }
    while (fgets(line, sizeof(line), f) != NULL && shown < 12) {
        char *id = strstr(line, "\"id\":");
        char *title = strstr(line, "\"title\":");
        char idbuf[64];
        char titlebuf[120];
        char *p;
        size_t i;
        if (id == NULL || title == NULL) {
            continue;
        }
        p = strchr(id, '"');
        if (p == NULL) {
            continue;
        }
        p = strchr(p + 1, '"');
        if (p == NULL) {
            continue;
        }
        ++p;
        i = 0;
        while (*p && *p != '"' && i + 1 < sizeof(idbuf)) {
            idbuf[i++] = *p++;
        }
        idbuf[i] = '\0';
        if (strncmp(idbuf, "WT-", 3) != 0) {
            continue;
        }
        p = strchr(title, '"');
        if (p == NULL) {
            continue;
        }
        p = strchr(p + 1, '"');
        if (p == NULL) {
            continue;
        }
        ++p;
        i = 0;
        while (*p && *p != '"' && i + 1 < sizeof(titlebuf)) {
            titlebuf[i++] = *p++;
        }
        titlebuf[i] = '\0';
        wt_tui_screen_line(s, "  %-16s %s", idbuf, titlebuf);
        shown++;
    }
    fclose(f);
    if (shown == 0) {
        wt_tui_empty_line(s, t, "(no recommendation ids in latest history)");
    }
}

static void wt_tui_render_compare(WT_TuiScreen *s, const WT_TuiTheme *t,
                                  const WT_TuiComparePair *pair)
{
    char bcpu[16] = "(none)", acpu[16] = "(none)";
    char bmem[16] = "(none)", amem[16] = "(none)";
    char bdsk[16] = "(none)", adsk[16] = "(none)";

    if (pair == NULL || (!pair->before.valid && !pair->after.valid)) {
        wt_tui_empty_line(s, t,
                          "No snapshots yet. Press b (before), then a (after).");
        wt_tui_empty_line(s, t,
                          "Deltas are sample differences only - not lasting gains.");
        return;
    }

    wt_tui_screen_line(s, "            %-14s  %-14s", "Before", "After");
    wt_tui_screen_line(s, "  Captured  %-14.14s  %-14.14s",
                       pair->before.valid ? pair->before.captured_utc : "(none)",
                       pair->after.valid ? pair->after.captured_utc : "(none)");

    if (pair->before.valid) {
        if (pair->before.cpu_percent >= 0.0)
            StringCchPrintfA(bcpu, sizeof(bcpu), "%.1f%%",
                             pair->before.cpu_percent);
        else
            StringCchCopyA(bcpu, sizeof(bcpu), "n/a");
        if (pair->before.mem_percent >= 0.0)
            StringCchPrintfA(bmem, sizeof(bmem), "%.1f%%",
                             pair->before.mem_percent);
        else
            StringCchCopyA(bmem, sizeof(bmem), "n/a");
        if (pair->before.disk_percent >= 0.0)
            StringCchPrintfA(bdsk, sizeof(bdsk), "%.1f%%",
                             pair->before.disk_percent);
        else
            StringCchCopyA(bdsk, sizeof(bdsk), "n/a");
    }
    if (pair->after.valid) {
        if (pair->after.cpu_percent >= 0.0)
            StringCchPrintfA(acpu, sizeof(acpu), "%.1f%%",
                             pair->after.cpu_percent);
        else
            StringCchCopyA(acpu, sizeof(acpu), "n/a");
        if (pair->after.mem_percent >= 0.0)
            StringCchPrintfA(amem, sizeof(amem), "%.1f%%",
                             pair->after.mem_percent);
        else
            StringCchCopyA(amem, sizeof(amem), "n/a");
        if (pair->after.disk_percent >= 0.0)
            StringCchPrintfA(adsk, sizeof(adsk), "%.1f%%",
                             pair->after.disk_percent);
        else
            StringCchCopyA(adsk, sizeof(adsk), "n/a");
    }
    wt_tui_screen_line(s, "  CPU       %-14s  %-14s", bcpu, acpu);
    wt_tui_screen_line(s, "  Memory    %-14s  %-14s", bmem, amem);
    wt_tui_screen_line(s, "  Disk      %-14s  %-14s", bdsk, adsk);

    WT_TuiCompareDelta d;
    wt_tui_compare_delta(pair, &d);
    if (d.both_valid) {
        wt_tui_screen_line(s, "");
        wt_tui_screen_line(s, "  Delta (after - before):");
        if (pair->before.cpu_percent >= 0.0 && pair->after.cpu_percent >= 0.0) {
            wt_tui_screen_line(s, "  CPU       %+.1f pp", d.cpu_pp);
        }
        if (pair->before.mem_percent >= 0.0 && pair->after.mem_percent >= 0.0) {
            wt_tui_screen_line(s, "  Memory    %+.1f pp", d.mem_pp);
        }
        if (pair->before.disk_percent >= 0.0 && pair->after.disk_percent >= 0.0) {
            wt_tui_screen_line(s, "  Disk      %+.1f pp", d.disk_pp);
        }
        if (pair->before.net_rx_bps >= 0.0 && pair->after.net_rx_bps >= 0.0) {
            wt_tui_screen_line(s, "  Net down  %+.0f B/s", d.net_rx_bps);
            wt_tui_screen_line(s, "  Net up    %+.0f B/s", d.net_tx_bps);
        }
        wt_tui_screen_line(s, "");
        wt_tui_empty_line(s, t,
                          "Sample-window deltas only - not lasting gains.");
    } else {
        wt_tui_screen_line(s, "");
        wt_tui_empty_line(s, t, "Capture both b and a to see deltas.");
    }
}

static const char *wt_tui_view_title(WT_TuiView view)
{
    switch (view) {
    case WT_VIEW_DISK:     return "Disk";
    case WT_VIEW_MEMORY:   return "Memory";
    case WT_VIEW_NETWORK:  return "Network";
    case WT_VIEW_GPU:      return "GPU";
    case WT_VIEW_POWER:    return "Power";
    case WT_VIEW_SERVICES: return "Services";
    case WT_VIEW_COMPARE:  return "Before / After";
    case WT_VIEW_RECS:     return "Recommendations";
    case WT_VIEW_HELP:     return "Help";
    default:
        return "Top Processes";
    }
}

static const char *wt_tui_view_title_a11y(WT_TuiView view)
{
    switch (view) {
    case WT_VIEW_DISK:     return "Disk activity view";
    case WT_VIEW_MEMORY:   return "Memory view";
    case WT_VIEW_NETWORK:  return "Network view";
    case WT_VIEW_GPU:      return "GPU view";
    case WT_VIEW_POWER:    return "Power plan view";
    case WT_VIEW_SERVICES: return "Services view";
    case WT_VIEW_COMPARE:  return "Before and after compare";
    case WT_VIEW_RECS:     return "Recommendations (read-only)";
    case WT_VIEW_HELP:     return "Keyboard help";
    default:               return "Top processes by resource use";
    }
}

static void wt_tui_clamp_scroll(size_t *scroll, size_t count, int page)
{
    if (count == 0) {
        *scroll = 0;
        return;
    }
    if (*scroll >= count) {
        *scroll = count - 1;
    }
    if (page > 0 && *scroll + (size_t)page > count) {
        /* keep scroll valid for visible window */
        size_t max_start = count > (size_t)page ? count - (size_t)page : 0;
        if (*scroll > max_start) {
            *scroll = max_start;
        }
    }
}

static int wt_tui_export_snapshot(const WT_TuiState *st,
                                  double cpu, double disk,
                                  const WT_MemoryMetrics *mem, int mem_ok,
                                  double rx, double tx, int net_ok,
                                  const WT_ProcessInfo *procs, size_t proc_count,
                                  char *msg, size_t msg_cap)
{
    wchar_t dir[MAX_PATH];
    if (wt_paths_reports_dir(dir, ARRAYSIZE(dir)) != WT_OK) {
        StringCchCopyA(msg, msg_cap, "export failed: reports path");
        return 0;
    }
    (void)wt_paths_ensure_dir(dir);

    SYSTEMTIME stime;
    GetLocalTime(&stime);
    wchar_t stem[MAX_PATH];
    if (FAILED(StringCchPrintfW(
            stem, ARRAYSIZE(stem),
            L"%s\\wintune-tui-%04u%02u%02u-%02u%02u%02u", dir,
            stime.wYear, stime.wMonth, stime.wDay, stime.wHour, stime.wMinute,
            stime.wSecond))) {
        StringCchCopyA(msg, msg_cap, "export failed: path too long");
        return 0;
    }

    double cpu_h[WT_TUI_HIST_LEN], mem_h[WT_TUI_HIST_LEN], disk_h[WT_TUI_HIST_LEN];
    double rx_h[WT_TUI_HIST_LEN], tx_h[WT_TUI_HIST_LEN];
    size_t hist_n = 0;
    wt_tui_hist_copy(&st->hist, st->hist.cpu, cpu_h, &hist_n);
    wt_tui_hist_copy(&st->hist, st->hist.mem, mem_h, &hist_n);
    wt_tui_hist_copy(&st->hist, st->hist.disk, disk_h, &hist_n);
    wt_tui_hist_copy(&st->hist, st->hist.net_rx, rx_h, &hist_n);
    wt_tui_hist_copy(&st->hist, st->hist.net_tx, tx_h, &hist_n);

    wchar_t path_txt[MAX_PATH], path_json[MAX_PATH], path_csv[MAX_PATH];
    StringCchPrintfW(path_txt, ARRAYSIZE(path_txt), L"%s.txt", stem);
    StringCchPrintfW(path_json, ARRAYSIZE(path_json), L"%s.json", stem);
    StringCchPrintfW(path_csv, ARRAYSIZE(path_csv), L"%s.csv", stem);

    FILE *f = NULL;
    if (_wfopen_s(&f, path_txt, L"wb") != 0 || f == NULL) {
        StringCchCopyA(msg, msg_cap, "export failed: open .txt");
        return 0;
    }

    fprintf(f, "WinTune TUI snapshot\n");
    fprintf(f, "sort=%s paused=%s history_samples=%zu\n",
            wt_tui_sort_name(st->sort), st->paused ? "yes" : "no", hist_n);
    fprintf(f, "CPU: %s%.1f%%\n", cpu < 0 ? "n/a " : "", cpu < 0 ? 0.0 : cpu);
    if (mem_ok) {
        fprintf(f, "Memory: %.1f%% used\n", mem->used_percent);
    }
    fprintf(f, "Disk active: %s%.0f%%\n", disk < 0 ? "n/a " : "",
            disk < 0 ? 0.0 : disk);
    if (net_ok) {
        char rxs[24], txs[24];
        wt_tui_rate(rx, rxs, sizeof(rxs));
        wt_tui_rate(tx, txs, sizeof(txs));
        fprintf(f, "Net: down %s  up %s\n", rxs, txs);
    }
    if (hist_n > 0) {
        fprintf(f, "\nHistory (oldest -> newest):\n");
        fprintf(f, "idx  cpu%%   mem%%   disk%%     rx_Bps     tx_Bps\n");
        for (size_t i = 0; i < hist_n; ++i) {
            fprintf(f, "%3zu %6.1f %6.1f %7.1f %10.0f %10.0f\n", i, cpu_h[i],
                    mem_h[i], disk_h[i], rx_h[i], tx_h[i]);
        }
    }
    fprintf(f, "\nPID      PPID     Sess IL   Process              CPU%%     Memory      Disk       Hnd   GDI\n");
    for (size_t i = 0; i < proc_count; ++i) {
        char name[64];
        WideCharToMultiByte(CP_UTF8, 0, procs[i].name, -1, name, sizeof(name),
                            NULL, NULL);
        char ws[32];
        wt_tui_human(procs[i].working_set_bytes, ws, sizeof(ws));
        double disk_rate = 0.0;
        if (procs[i].disk_read_bytes_per_sec >= 0.0) {
            disk_rate += procs[i].disk_read_bytes_per_sec;
        }
        if (procs[i].disk_write_bytes_per_sec >= 0.0) {
            disk_rate += procs[i].disk_write_bytes_per_sec;
        }
        char dr[32];
        char sess[8];
        wt_tui_rate(disk_rate, dr, sizeof(dr));
        wt_tui_session(&procs[i], sess, sizeof(sess));
        {
            char handles[16];
            char gdi[16];
            if (procs[i].handle_ok) {
                snprintf(handles, sizeof(handles), "%lu", procs[i].handle_count);
            } else {
                snprintf(handles, sizeof(handles), "-");
            }
            if (procs[i].gdi_ok) {
                snprintf(gdi, sizeof(gdi), "%lu", procs[i].gdi_count);
            } else {
                snprintf(gdi, sizeof(gdi), "-");
            }
            if (procs[i].cpu_percent >= 0.0) {
                fprintf(f, "%-8lu %-8lu %-4s %-4s %-16.16s %6.1f  %-10s %-10s %5s %5s\n",
                        procs[i].pid, procs[i].parent_pid, sess,
                        wt_tui_il(procs[i].integrity), name, procs[i].cpu_percent,
                        ws, dr, handles, gdi);
            } else {
                fprintf(f, "%-8lu %-8lu %-4s %-4s %-16.16s %6s  %-10s %-10s %5s %5s\n",
                        procs[i].pid, procs[i].parent_pid, sess,
                        wt_tui_il(procs[i].integrity), name, "-", ws, dr,
                        handles, gdi);
            }
        }
    }
    fclose(f);

    /* CSV history */
    if (_wfopen_s(&f, path_csv, L"wb") == 0 && f != NULL) {
        fputs("index,cpu_percent,mem_percent,disk_percent,net_rx_bps,net_tx_bps\n",
              f);
        for (size_t i = 0; i < hist_n; ++i) {
            fprintf(f, "%zu,%.3f,%.3f,%.3f,%.3f,%.3f\n", i, cpu_h[i], mem_h[i],
                    disk_h[i], rx_h[i], tx_h[i]);
        }
        fclose(f);
    }

    /* JSON snapshot + history */
    if (_wfopen_s(&f, path_json, L"wb") == 0 && f != NULL) {
        fputs("{\n", f);
        fputs("  \"command\": \"tui\",\n", f);
        fprintf(f, "  \"sort\": \"%s\",\n", wt_tui_sort_name(st->sort));
        fprintf(f, "  \"paused\": %s,\n", st->paused ? "true" : "false");
        fputs("  \"current\": {\n", f);
        if (cpu >= 0.0) {
            fprintf(f, "    \"cpu_percent\": %.2f,\n", cpu);
        } else {
            fputs("    \"cpu_percent\": null,\n", f);
        }
        if (mem_ok) {
            fprintf(f, "    \"mem_percent\": %.2f,\n", mem->used_percent);
        } else {
            fputs("    \"mem_percent\": null,\n", f);
        }
        if (disk >= 0.0) {
            fprintf(f, "    \"disk_percent\": %.2f,\n", disk);
        } else {
            fputs("    \"disk_percent\": null,\n", f);
        }
        if (net_ok) {
            fprintf(f, "    \"net_rx_bps\": %.2f,\n", rx);
            fprintf(f, "    \"net_tx_bps\": %.2f\n", tx);
        } else {
            fputs("    \"net_rx_bps\": null,\n", f);
            fputs("    \"net_tx_bps\": null\n", f);
        }
        fputs("  },\n", f);
        fputs("  \"history\": [\n", f);
        for (size_t i = 0; i < hist_n; ++i) {
            fprintf(f,
                    "    {\"index\":%zu,\"cpu_percent\":%.3f,"
                    "\"mem_percent\":%.3f,\"disk_percent\":%.3f,"
                    "\"net_rx_bps\":%.3f,\"net_tx_bps\":%.3f}%s\n",
                    i, cpu_h[i], mem_h[i], disk_h[i], rx_h[i], tx_h[i],
                    (i + 1 < hist_n) ? "," : "");
        }
        fputs("  ],\n", f);
        fprintf(f, "  \"process_count\": %zu\n", proc_count);
        fputs("}\n", f);
        fclose(f);
    }

    char path_utf8[MAX_PATH];
    WideCharToMultiByte(CP_UTF8, 0, stem, -1, path_utf8, sizeof(path_utf8),
                        NULL, NULL);
    snprintf(msg, msg_cap, "exported: %s.{txt,json,csv}", path_utf8);
    return 1;
}

WT_Result wt_tui_run(const WT_CliOptions *opts)
{
    const long frame_limit = (opts != NULL && opts->frames > 0) ? opts->frames : 0;
    long frames_drawn = 0;

    if (frame_limit <= 0 && !wt_session_is_interactive()) {
        fprintf(stderr,
                "wintune: 'tui' needs an interactive terminal (stdin and stdout).\n"
                "For remote one-shot use: wintune scan --json\n"
                "For a live view over SSH: ssh -t user@host \"wintune tui --safe-terminal\"\n"
                "For automated smoke: wintune tui --frames 2 --interval 200\n");
        wt_tui_write_error_log("not_interactive");
        return WT_ERR_NOT_SUPPORTED;
    }

    const int safe = (opts != NULL && opts->safe_terminal) || wt_session_is_remote() ||
                     (frame_limit > 0);
    int color = (opts == NULL || !opts->no_color) && !safe;
    const int unicode = (opts == NULL || !opts->no_unicode) && !safe;
    unsigned int interval = WT_TUI_DEFAULT_INTERVAL_MS;
    if (opts != NULL && opts->interval_ms > 0) {
        interval = (unsigned int)opts->interval_ms;
    } else if (frame_limit > 0) {
        interval = 200u; /* fast default for --frames smoke */
    }

    WT_TuiTheme theme;
    int gauge_width_base;
    wchar_t saved_theme[64];
    wt_tui_theme_init(&theme, color, unicode);
    /* Phase 110: remember last theme when --theme not given. */
    if ((opts == NULL || opts->theme == NULL) &&
        wt_settings_load_theme(saved_theme, ARRAYSIZE(saved_theme)) == WT_OK) {
        wt_tui_theme_apply_preset(&theme, saved_theme);
    }
    if (opts != NULL && opts->theme != NULL) {
        wt_tui_theme_apply_preset(&theme, opts->theme);
        (void)wt_settings_save_theme(opts->theme);
        /* Explicit high-contrast may keep color even on SSH / safe-terminal. */
        if (theme.preset == WT_TUI_THEME_HIGH_CONTRAST &&
            (opts == NULL || !opts->no_color)) {
            theme.color = 1;
        }
        if (theme.preset == WT_TUI_THEME_MONO ||
            (opts != NULL && opts->no_color)) {
            theme.color = 0;
        }
    }
    gauge_width_base = theme.gauge_width;
    if (safe) {
        wt_tui_theme_apply_safe_layout(&theme);
        if (opts != NULL && opts->theme != NULL &&
            (_wcsicmp(opts->theme, L"high-contrast") == 0 ||
             _wcsicmp(opts->theme, L"highcontrast") == 0 ||
             _wcsicmp(opts->theme, L"hc") == 0) &&
            (opts == NULL || !opts->no_color)) {
            theme.color = 1;
            theme.preset = WT_TUI_THEME_HIGH_CONTRAST;
            theme.bar_full = "=";
            theme.bar_empty = " ";
        }
    }

    const int min_cols = theme.safe_layout ? WT_TUI_SAFE_MIN_COLS : WT_TUI_MIN_COLS;
    const int min_rows = theme.safe_layout ? WT_TUI_SAFE_MIN_ROWS : WT_TUI_MIN_ROWS;

    WT_TuiScreen screen;
    if (wt_tui_screen_init(&screen) != WT_OK) {
        wt_tui_write_error_log("screen_init_oom");
        return WT_ERR_OUT_OF_MEMORY;
    }

    WT_ProcessInfo *procs =
        (WT_ProcessInfo *)malloc(WT_TUI_TOP_PROC * sizeof(WT_ProcessInfo));
    WT_ServiceInfo *svcs =
        (WT_ServiceInfo *)malloc(WT_MAX_SERVICES * sizeof(WT_ServiceInfo));
    if (procs == NULL || svcs == NULL) {
        free(procs);
        free(svcs);
        wt_tui_screen_free(&screen);
        wt_tui_write_error_log("process_buffer_oom");
        return WT_ERR_OUT_OF_MEMORY;
    }
    size_t svc_count = 0;
    int svc_loaded = 0;
    size_t proc_count = 0;
    int procs_ok = 0;

    WT_OsInfo os;
    int os_ok = (wt_collect_os_info(&os) == WT_OK);

    WT_TuiPdh pdh;
    wt_tui_pdh_open(&pdh);

    WT_NetTotals net_prev;
    int net_prev_ok = (wt_collect_net_totals(&net_prev) == WT_OK);
    ULONGLONG t_prev = GetTickCount64();

    WT_TuiState state;
    ZeroMemory(&state, sizeof(state));
    state.view = WT_VIEW_OVERVIEW;
    state.sort = WT_PROCESS_SORT_CPU;
    state.include_network = (opts != NULL && opts->include_network);
    (void)wt_tui_compare_load_pair(&state.compare);
    if (opts != NULL && opts->sort != NULL) {
        if (_wcsicmp(opts->sort, L"memory") == 0 ||
            _wcsicmp(opts->sort, L"mem") == 0) {
            state.sort = WT_PROCESS_SORT_MEMORY;
        } else if (_wcsicmp(opts->sort, L"disk") == 0) {
            state.sort = WT_PROCESS_SORT_DISK;
        } else if (_wcsicmp(opts->sort, L"network") == 0 ||
                   _wcsicmp(opts->sort, L"net") == 0) {
            state.sort = WT_PROCESS_SORT_NETWORK;
        } else if (_wcsicmp(opts->sort, L"name") == 0) {
            state.sort = WT_PROCESS_SORT_NAME;
            state.include_network = 1;
        } else {
            state.sort = WT_PROCESS_SORT_CPU;
        }
    }

    double frozen_cpu = -1.0, frozen_disk = -1.0;
    WT_MemoryMetrics frozen_mem;
    ZeroMemory(&frozen_mem, sizeof(frozen_mem));
    int frozen_mem_ok = 0;
    WT_NetTotals frozen_net;
    ZeroMemory(&frozen_net, sizeof(frozen_net));
    int frozen_net_ok = 0;
    double frozen_rx = 0.0, frozen_tx = 0.0;

    (void)wt_console_enable_vt();
    SetConsoleCtrlHandler(wt_tui_ctrl_handler, TRUE);
    g_tui_stop = 0;

    fputs("\x1b[?1049h", stdout);
    fputs("\x1b[?25l", stdout);
    fputs("\x1b[2J", stdout);
    fflush(stdout);

    while (!g_tui_stop) {
        int rows = 24, cols = 80;
        if (wt_console_get_size(&rows, &cols) != WT_OK) {
            rows = 24;
            cols = 80;
        }

        int resized = (rows != state.last_rows || cols != state.last_cols);
        state.last_rows = rows;
        state.last_cols = cols;

        int too_small = (cols < min_cols || rows < min_rows);
        int width = cols - 1;
        if (width < min_cols) {
            width = cols > 2 ? cols - 1 : min_cols;
        }
        if (width > WT_TUI_MAX_WIDTH) {
            width = WT_TUI_MAX_WIDTH;
        }

        double cpu = frozen_cpu, disk = frozen_disk;
        WT_MemoryMetrics mem = frozen_mem;
        int mem_ok = frozen_mem_ok;
        WT_NetTotals net_now = frozen_net;
        int net_ok = frozen_net_ok;
        double rx = frozen_rx, tx = frozen_tx;

        if (!state.paused) {
            wt_tui_pdh_read(&pdh, &cpu, &disk);
            mem_ok = (wt_collect_memory_metrics(&mem) == WT_OK);

            net_ok = (wt_collect_net_totals(&net_now) == WT_OK);
            ULONGLONG t_now = GetTickCount64();
            unsigned int elapsed = (unsigned int)(t_now - t_prev);
            rx = 0.0;
            tx = 0.0;
            if (net_ok && net_prev_ok) {
                WT_NetTotals rated;
                wt_net_apply_rates(&net_prev, &net_now, elapsed, &rated);
                if (rated.recv_bytes_per_sec >= 0.0) {
                    rx = rated.recv_bytes_per_sec;
                }
                if (rated.send_bytes_per_sec >= 0.0) {
                    tx = rated.send_bytes_per_sec;
                }
                net_now = rated;
            }
            net_prev = net_now;
            net_prev_ok = net_ok;
            t_prev = t_now;

            wt_tui_hist_push(&state.hist, cpu, mem_ok ? mem.used_percent : 0.0,
                             disk, rx, tx);

            if (state.view == WT_VIEW_OVERVIEW || state.view == WT_VIEW_MEMORY) {
                /* Short sample keeps TUI responsive (was blocking a full interval). */
                if (wt_collect_top_processes(procs, WT_TUI_TOP_PROC, state.sort,
                                             WT_TUI_PROC_SAMPLE_MS,
                                             state.include_network,
                                             &proc_count, NULL, NULL, NULL, 0,
                                             NULL) == WT_OK) {
                    procs_ok = 1;
                    if (state.filter_active && state.filter[0] != L'\0') {
                        size_t w = 0;
                        size_t i;
                        for (i = 0; i < proc_count; ++i) {
                            wchar_t name_l[WT_PROCESS_NAME_MAX];
                            wchar_t filt_l[48];
                            StringCchCopyW(name_l, ARRAYSIZE(name_l),
                                           procs[i].name);
                            StringCchCopyW(filt_l, ARRAYSIZE(filt_l),
                                           state.filter);
                            CharLowerW(name_l);
                            CharLowerW(filt_l);
                            if (wcsstr(name_l, filt_l) != NULL) {
                                if (w != i) {
                                    procs[w] = procs[i];
                                }
                                w++;
                            }
                        }
                        proc_count = w;
                    }
                    wt_tui_clamp_scroll(&state.proc_scroll, proc_count, 1);
                } else {
                    proc_count = 0;
                    procs_ok = 0;
                }
            }

            frozen_cpu = cpu;
            frozen_disk = disk;
            frozen_mem = mem;
            frozen_mem_ok = mem_ok;
            frozen_net = net_now;
            frozen_net_ok = net_ok;
            frozen_rx = rx;
            frozen_tx = tx;
        }

        if (state.view == WT_VIEW_SERVICES && !svc_loaded) {
            if (wt_collect_services(svcs, WT_MAX_SERVICES, &svc_count) == WT_OK) {
                svc_loaded = 1;
                wt_tui_clamp_scroll(&state.svc_scroll, svc_count, 1);
            }
        }

        int header_lines = 2; /* title + rule */
        int gauge_lines = 4;  /* cpu/ram/disk + NET */
        if (state.hist.count > 1 && !theme.skip_sparklines) {
            gauge_lines += 5; /* cpu~/ram~/dsk~ + dn~/up~ */
        }
        /* title + sort/header chrome + bottom rule + keys (+ hung slack) */
        int chrome_below_gauges = 1 + 2 + 2 + 1;
        int max_rows =
            rows - header_lines - gauge_lines - chrome_below_gauges;
        if (max_rows < 2) {
            max_rows = 2;
        }
        if ((theme.preset == WT_TUI_THEME_COMPACT || theme.safe_layout) &&
            max_rows > 8) {
            max_rows = 8;
        }

        /* Keep gauge glyphs from wrapping the terminal (wrap scrolls the
         * alt-screen and looks like a tearing glitch on refresh). */
        {
            int label_w = theme.label_width > 0 ? theme.label_width : 5;
            int suffix_budget = 24; /* "21.3 GB / 31.1 GB" and similar */
            int gauge_budget = width - label_w - 12 - suffix_budget;
            if (gauge_budget < 8) {
                gauge_budget = 8;
            }
            theme.gauge_width = gauge_width_base;
            if (theme.gauge_width > gauge_budget) {
                theme.gauge_width = gauge_budget;
            }
        }

        wt_tui_screen_reset(&screen);
        /* Hard cap: never emit more lines than the console has rows. */
        wt_tui_screen_set_max_lines(&screen, rows > 1 ? rows : 1);

        if (too_small) {
            wt_tui_screen_line(&screen, "%sWinTune TUI%s", wt_tui_bold(&theme),
                               wt_tui_reset(&theme));
            {
                char msg[96];
                snprintf(msg, sizeof(msg),
                         "Terminal too small — enlarge to at least %dx%d.",
                         min_cols, min_rows);
                wt_tui_empty_line(&screen, &theme, msg);
            }
            wt_tui_screen_line(&screen, "Current size: %dx%d", cols, rows);
            if (theme.safe_layout) {
                wt_tui_empty_line(&screen, &theme,
                                  "SSH tip: use a larger pty or --theme ssh.");
            }
            wt_tui_empty_line(&screen, &theme, "Press q to quit.");
            wt_tui_screen_flush(&screen, stdout);
        } else {
            wt_tui_render_header(&screen, &theme, width, &os, os_ok, &state);
            wt_tui_render_gauges(&screen, &theme, cpu,
                                 mem_ok ? mem.used_percent : 0.0, disk, &mem,
                                 mem_ok, rx, tx, net_ok, &state.hist);
            wt_tui_rule_line(&screen, &theme, width);
            {
                const char *title = theme.a11y_labels
                                        ? wt_tui_view_title_a11y(state.view)
                                        : wt_tui_view_title(state.view);
                wt_tui_title_line(&screen, &theme, title, width);
            }

            switch (state.view) {
            case WT_VIEW_DISK:
                wt_tui_render_disk(&screen, &theme, disk);
                break;
            case WT_VIEW_MEMORY:
                wt_tui_render_memory(&screen, &theme, &mem, mem_ok, procs,
                                     procs_ok ? proc_count : 0,
                                     state.proc_scroll, max_rows, state.sort);
                break;
            case WT_VIEW_NETWORK:
                wt_tui_render_network(&screen, &theme, &net_now, net_ok, rx, tx);
                break;
            case WT_VIEW_GPU:
                wt_tui_render_gpu(&screen, &theme);
                break;
            case WT_VIEW_POWER:
                wt_tui_render_power(&screen, &theme);
                break;
            case WT_VIEW_SERVICES:
                wt_tui_render_services(&screen, &theme, svcs, svc_count,
                                       svc_loaded, state.svc_scroll, max_rows);
                break;
            case WT_VIEW_COMPARE:
                wt_tui_render_compare(&screen, &theme, &state.compare);
                break;
            case WT_VIEW_RECS:
                wt_tui_render_recs(&screen, &theme);
                break;
            case WT_VIEW_HELP:
                wt_tui_render_help(&screen, &theme);
                break;
            default:
                if (!procs_ok && proc_count == 0) {
                    wt_tui_empty_line(&screen, &theme,
                                      "(process list unavailable)");
                } else {
                    wt_tui_render_processes(&screen, &theme, procs, proc_count,
                                            state.proc_scroll, max_rows,
                                            state.sort);
                }
                break;
            }

            wt_tui_rule_line(&screen, &theme, width);
            if (state.status[0] != '\0' &&
                GetTickCount64() < state.status_until_ms) {
                wt_tui_screen_line(&screen, "%s%s%s", wt_tui_cyan(&theme),
                                   state.status, wt_tui_reset(&theme));
            } else if (theme.safe_layout || width < 72) {
                wt_tui_screen_line(
                    &screen,
                    "%sKeys:%s q quit | Space pause | ? help | o/d/m/n/p/s views | "
                    "j/k scroll | e export",
                    wt_tui_dim(&theme), wt_tui_reset(&theme));
            } else {
                wt_tui_screen_line(
                    &screen,
                    "%sKeys:%s q quit | Space pause | t sort | w net | j/k scroll | "
                    "e export | b/a mark | c compare | o/d/m/n/g/p/s views | ? help",
                    wt_tui_dim(&theme), wt_tui_reset(&theme));
            }
            wt_tui_screen_flush(&screen, stdout);
        }

        if (frame_limit > 0) {
            frames_drawn++;
            if (frames_drawn >= frame_limit) {
                g_tui_stop = 1;
                break;
            }
        }

        unsigned int waited = 0;
        unsigned int eff_interval = state.low_update ? 3000u : interval;
        int redraw = resized ? 1 : 0;
        while (waited < eff_interval && !g_tui_stop && !redraw) {
            WT_TuiKey key = wt_tui_poll_key();
            switch (key) {
            case WT_TUI_KEY_QUIT:
                g_tui_stop = 1;
                break;
            case WT_TUI_KEY_REFRESH:
                if (state.paused) {
                    state.paused = 0;
                    wt_tui_set_status(&state, "resumed", 1500);
                }
                redraw = 1;
                break;
            case WT_TUI_KEY_PAUSE:
                state.paused = !state.paused;
                wt_tui_set_status(&state,
                                  state.paused ? "paused (Space to resume)"
                                               : "resumed",
                                  2000);
                redraw = 1;
                break;
            case WT_TUI_KEY_HELP:
                state.view = (state.view == WT_VIEW_HELP) ? WT_VIEW_OVERVIEW
                                                          : WT_VIEW_HELP;
                redraw = 1;
                break;
            case WT_TUI_KEY_OVERVIEW:
                state.view = WT_VIEW_OVERVIEW;
                redraw = 1;
                break;
            case WT_TUI_KEY_DISK:
                state.view = WT_VIEW_DISK;
                redraw = 1;
                break;
            case WT_TUI_KEY_MEMORY:
                state.view = WT_VIEW_MEMORY;
                redraw = 1;
                break;
            case WT_TUI_KEY_NETWORK:
                state.view = WT_VIEW_NETWORK;
                redraw = 1;
                break;
            case WT_TUI_KEY_GPU:
                state.view = WT_VIEW_GPU;
                redraw = 1;
                break;
            case WT_TUI_KEY_POWER:
                state.view = WT_VIEW_POWER;
                redraw = 1;
                break;
            case WT_TUI_KEY_SERVICES:
                state.view = WT_VIEW_SERVICES;
                svc_loaded = 0;
                state.svc_scroll = 0;
                redraw = 1;
                break;
            case WT_TUI_KEY_SORT_CYCLE:
                if (state.sort == WT_PROCESS_SORT_CPU) {
                    state.sort = WT_PROCESS_SORT_MEMORY;
                } else if (state.sort == WT_PROCESS_SORT_MEMORY) {
                    state.sort = WT_PROCESS_SORT_DISK;
                } else if (state.sort == WT_PROCESS_SORT_DISK) {
                    state.sort = WT_PROCESS_SORT_NETWORK;
                    state.include_network = 1;
                } else if (state.sort == WT_PROCESS_SORT_NETWORK) {
                    state.sort = WT_PROCESS_SORT_NAME;
                } else {
                    state.sort = WT_PROCESS_SORT_CPU;
                }
                state.proc_scroll = 0;
                state.paused = 0;
                {
                    char buf[64];
                    snprintf(buf, sizeof(buf), "sort: %s",
                             wt_tui_sort_name(state.sort));
                    wt_tui_set_status(&state, buf, 1500);
                }
                redraw = 1;
                break;
            case WT_TUI_KEY_SORT_CPU:
                state.sort = WT_PROCESS_SORT_CPU;
                state.proc_scroll = 0;
                state.paused = 0;
                wt_tui_set_status(&state, "sort: cpu", 1500);
                redraw = 1;
                break;
            case WT_TUI_KEY_SORT_MEMORY:
                state.sort = WT_PROCESS_SORT_MEMORY;
                state.proc_scroll = 0;
                state.paused = 0;
                wt_tui_set_status(&state, "sort: memory", 1500);
                redraw = 1;
                break;
            case WT_TUI_KEY_SORT_DISK:
                state.sort = WT_PROCESS_SORT_DISK;
                state.proc_scroll = 0;
                state.paused = 0;
                wt_tui_set_status(&state, "sort: disk", 1500);
                redraw = 1;
                break;
            case WT_TUI_KEY_SORT_NETWORK:
                state.sort = WT_PROCESS_SORT_NETWORK;
                state.include_network = 1;
                state.proc_scroll = 0;
                state.paused = 0;
                wt_tui_set_status(&state, "sort: net (TCP + UDP byte rates)", 2000);
                redraw = 1;
                break;
            case WT_TUI_KEY_SORT_NAME:
                state.sort = WT_PROCESS_SORT_NAME;
                state.proc_scroll = 0;
                state.paused = 0;
                wt_tui_set_status(&state, "sort: name", 1500);
                redraw = 1;
                break;
            case WT_TUI_KEY_RECS:
                state.view = (state.view == WT_VIEW_RECS) ? WT_VIEW_OVERVIEW
                                                          : WT_VIEW_RECS;
                redraw = 1;
                break;
            case WT_TUI_KEY_LOW_UPDATE:
                state.low_update = !state.low_update;
                wt_tui_set_status(&state,
                                  state.low_update ? "low-update on (3s)"
                                                   : "low-update off",
                                  2000);
                redraw = 1;
                break;
            case WT_TUI_KEY_FILTER: {
                wchar_t buf[48];
                size_t n = 0;
                buf[0] = L'\0';
                wt_tui_set_status(&state, "filter: type + Enter (Esc clears)", 5000);
                for (;;) {
                    if (!_kbhit()) {
                        Sleep(20);
                        continue;
                    }
                    {
                        int ch = _getch();
                        if (ch == 27) {
                            state.filter[0] = L'\0';
                            state.filter_active = 0;
                            wt_tui_set_status(&state, "filter cleared", 1500);
                            break;
                        }
                        if (ch == '\r' || ch == '\n') {
                            buf[n] = L'\0';
                            StringCchCopyW(state.filter, ARRAYSIZE(state.filter),
                                           buf);
                            state.filter_active = (state.filter[0] != L'\0');
                            wt_tui_set_status(&state,
                                              state.filter_active
                                                  ? "filter applied"
                                                  : "filter cleared",
                                              1500);
                            break;
                        }
                        if ((ch == 8 || ch == 127) && n > 0) {
                            buf[--n] = L'\0';
                            continue;
                        }
                        if (ch >= 32 && ch < 127 && n + 1 < ARRAYSIZE(buf)) {
                            buf[n++] = (wchar_t)ch;
                            buf[n] = L'\0';
                        }
                    }
                }
                state.proc_scroll = 0;
                redraw = 1;
                break;
            }
            case WT_TUI_KEY_COPY_ROW:
                if (procs_ok && proc_count > 0) {
                    size_t idx = state.proc_scroll;
                    wchar_t row[256];
                    if (idx >= proc_count) {
                        idx = 0;
                    }
                    StringCchPrintfW(row, ARRAYSIZE(row),
                                     L"%ls pid=%lu cpu=%.1f",
                                     procs[idx].name, procs[idx].pid,
                                     procs[idx].cpu_percent);
                    wt_tui_set_status(&state,
                                      wt_tui_clipboard_set_text(row)
                                          ? "copied row to clipboard"
                                          : "clipboard copy failed",
                                      1500);
                }
                break;
            case WT_TUI_KEY_THEME_CYCLE: {
                static const wchar_t *themes[] = {
                    L"default", L"compact", L"mono", L"high-contrast", L"ssh"};
                size_t cur = 0;
                size_t ti;
                for (ti = 0; ti < ARRAYSIZE(themes); ++ti) {
                    if ((theme.preset == WT_TUI_THEME_DEFAULT &&
                         wcscmp(themes[ti], L"default") == 0) ||
                        (theme.preset == WT_TUI_THEME_COMPACT &&
                         wcscmp(themes[ti], L"compact") == 0) ||
                        (theme.preset == WT_TUI_THEME_MONO &&
                         wcscmp(themes[ti], L"mono") == 0) ||
                        (theme.preset == WT_TUI_THEME_HIGH_CONTRAST &&
                         wcscmp(themes[ti], L"high-contrast") == 0) ||
                        (theme.preset == WT_TUI_THEME_SSH &&
                         wcscmp(themes[ti], L"ssh") == 0)) {
                        cur = ti;
                        break;
                    }
                }
                {
                    const wchar_t *next =
                        themes[(cur + 1) % ARRAYSIZE(themes)];
                    wt_tui_theme_apply_preset(&theme, next);
                    (void)wt_settings_save_theme(next);
                    wt_tui_set_status(&state, "theme saved", 1500);
                }
                redraw = 1;
                break;
            }
            case WT_TUI_KEY_TOGGLE_NETWORK:
                state.include_network = !state.include_network;
                if (!state.include_network &&
                    state.sort == WT_PROCESS_SORT_NETWORK) {
                    state.sort = WT_PROCESS_SORT_CPU;
                }
                state.paused = 0;
                wt_tui_set_status(&state,
                                  state.include_network
                                      ? "per-process net: on (TCP + UDP)"
                                      : "per-process net: off",
                                  2000);
                redraw = 1;
                break;
            case WT_TUI_KEY_SCROLL_UP:
                if (state.view == WT_VIEW_SERVICES) {
                    if (state.svc_scroll > 0) state.svc_scroll--;
                } else if (state.proc_scroll > 0) {
                    state.proc_scroll--;
                }
                redraw = 1;
                break;
            case WT_TUI_KEY_SCROLL_DOWN:
                if (state.view == WT_VIEW_SERVICES) {
                    state.svc_scroll++;
                } else {
                    state.proc_scroll++;
                }
                redraw = 1;
                break;
            case WT_TUI_KEY_PAGE_UP:
                if (state.view == WT_VIEW_SERVICES) {
                    if (state.svc_scroll > (size_t)max_rows) {
                        state.svc_scroll -= (size_t)max_rows;
                    } else {
                        state.svc_scroll = 0;
                    }
                } else if (state.proc_scroll > (size_t)max_rows) {
                    state.proc_scroll -= (size_t)max_rows;
                } else {
                    state.proc_scroll = 0;
                }
                redraw = 1;
                break;
            case WT_TUI_KEY_PAGE_DOWN:
                if (state.view == WT_VIEW_SERVICES) {
                    state.svc_scroll += (size_t)max_rows;
                } else {
                    state.proc_scroll += (size_t)max_rows;
                }
                redraw = 1;
                break;
            case WT_TUI_KEY_EXPORT: {
                char msg[160];
                if (wt_tui_export_snapshot(&state, cpu, disk, &mem, mem_ok,
                                           rx, tx, net_ok, procs, proc_count,
                                           msg, sizeof(msg))) {
                    wt_tui_set_status(&state, msg, 4000);
                } else {
                    wt_tui_set_status(&state, msg, 3000);
                }
                redraw = 1;
                break;
            }
            case WT_TUI_KEY_MARK_BEFORE: {
                wt_tui_compare_capture(
                    &state.compare.before, cpu,
                    mem_ok ? mem.used_percent : -1.0, disk, rx, tx, net_ok,
                    mem_ok ? mem.used_physical_bytes : 0ULL,
                    mem_ok ? mem.total_physical_bytes : 0ULL, mem_ok);
                if (wt_tui_compare_save_slot(L"before",
                                             &state.compare.before) == WT_OK) {
                    wt_tui_set_status(&state,
                                      "marked before (sample window)", 2500);
                } else {
                    wt_tui_set_status(&state,
                                      "before marked in-session (save failed)",
                                      3000);
                }
                redraw = 1;
                break;
            }
            case WT_TUI_KEY_MARK_AFTER: {
                wt_tui_compare_capture(
                    &state.compare.after, cpu,
                    mem_ok ? mem.used_percent : -1.0, disk, rx, tx, net_ok,
                    mem_ok ? mem.used_physical_bytes : 0ULL,
                    mem_ok ? mem.total_physical_bytes : 0ULL, mem_ok);
                if (wt_tui_compare_save_slot(L"after",
                                             &state.compare.after) == WT_OK) {
                    wt_tui_set_status(&state,
                                      "marked after (sample window)", 2500);
                } else {
                    wt_tui_set_status(&state,
                                      "after marked in-session (save failed)",
                                      3000);
                }
                redraw = 1;
                break;
            }
            case WT_TUI_KEY_COMPARE:
                state.view = (state.view == WT_VIEW_COMPARE) ? WT_VIEW_OVERVIEW
                                                             : WT_VIEW_COMPARE;
                redraw = 1;
                break;
            default:
                break;
            }

            /* Detect resize while waiting. */
            int r2 = rows, c2 = cols;
            if (wt_console_get_size(&r2, &c2) == WT_OK) {
                if (r2 != rows || c2 != cols) {
                    redraw = 1;
                }
            }

            if (!redraw && !g_tui_stop) {
                Sleep(WT_TUI_POLL_STEP_MS);
                waited += WT_TUI_POLL_STEP_MS;
            }
        }
    }

    fputs("\x1b[?25h", stdout);
    fputs("\x1b[?1049l", stdout);
    fflush(stdout);

    SetConsoleCtrlHandler(wt_tui_ctrl_handler, FALSE);
    wt_tui_pdh_close(&pdh);
    free(procs);
    free(svcs);
    wt_tui_screen_free(&screen);
    return WT_OK;
}
