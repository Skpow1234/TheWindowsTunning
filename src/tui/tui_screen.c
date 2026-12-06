#include "tui/tui_screen.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define WT_TUI_SCREEN_INITIAL_CAP 8192

static int wt_tui_screen_reserve(WT_TuiScreen *s, size_t extra)
{
    if (s->len + extra + 1 <= s->cap) {
        return 1;
    }
    size_t new_cap = s->cap ? s->cap : WT_TUI_SCREEN_INITIAL_CAP;
    while (s->len + extra + 1 > new_cap) {
        new_cap *= 2;
    }
    char *grown = (char *)realloc(s->buf, new_cap);
    if (grown == NULL) {
        return 0;
    }
    s->buf = grown;
    s->cap = new_cap;
    return 1;
}

WT_Result wt_tui_screen_init(WT_TuiScreen *s)
{
    if (s == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    s->buf = (char *)malloc(WT_TUI_SCREEN_INITIAL_CAP);
    if (s->buf == NULL) {
        return WT_ERR_OUT_OF_MEMORY;
    }
    s->cap = WT_TUI_SCREEN_INITIAL_CAP;
    s->len = 0;
    s->buf[0] = '\0';
    s->lines = 0;
    s->max_lines = 0;
    return WT_OK;
}

void wt_tui_screen_free(WT_TuiScreen *s)
{
    if (s != NULL && s->buf != NULL) {
        free(s->buf);
        s->buf = NULL;
        s->cap = 0;
        s->len = 0;
        s->lines = 0;
        s->max_lines = 0;
    }
}

void wt_tui_screen_reset(WT_TuiScreen *s)
{
    s->len = 0;
    s->lines = 0;
    if (s->buf != NULL) {
        s->buf[0] = '\0';
    }
}

void wt_tui_screen_set_max_lines(WT_TuiScreen *s, int max_lines)
{
    if (s == NULL) {
        return;
    }
    s->max_lines = max_lines > 0 ? max_lines : 0;
}

int wt_tui_screen_lines(const WT_TuiScreen *s)
{
    return s != NULL ? s->lines : 0;
}

int wt_tui_screen_remaining(const WT_TuiScreen *s)
{
    if (s == NULL || s->max_lines <= 0) {
        return 9999;
    }
    if (s->lines >= s->max_lines) {
        return 0;
    }
    return s->max_lines - s->lines;
}

void wt_tui_screen_append(WT_TuiScreen *s, const char *text)
{
    if (text == NULL) {
        return;
    }
    size_t n = strlen(text);
    if (!wt_tui_screen_reserve(s, n)) {
        return;
    }
    memcpy(s->buf + s->len, text, n);
    s->len += n;
    s->buf[s->len] = '\0';
}

void wt_tui_screen_line(WT_TuiScreen *s, const char *fmt, ...)
{
    char line[1024];
    va_list args;

    if (s == NULL) {
        return;
    }
    if (s->max_lines > 0 && s->lines >= s->max_lines) {
        return;
    }

    va_start(args, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if (n < 0) {
        line[0] = '\0';
    }

    wt_tui_screen_append(s, line);
    wt_tui_screen_append(s, "\x1b[K\r\n"); /* erase to EOL, then newline */
    s->lines++;
}

void wt_tui_screen_flush(WT_TuiScreen *s, FILE *out)
{
    if (out == NULL) {
        return;
    }
    /* Synchronized update (CSI ? 2026): Windows Terminal / modern hosts paint
     * the whole frame atomically so mid-refresh tears are not visible. */
    fputs("\x1b[?2026h", out);
    fputs("\x1b[H", out); /* cursor home */
    if (s != NULL && s->len > 0) {
        fwrite(s->buf, 1, s->len, out);
    }
    fputs("\x1b[J", out); /* erase from cursor to end of display */
    fputs("\x1b[?2026l", out);
    fflush(out);
}
