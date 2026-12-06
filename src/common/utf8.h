#ifndef WINTUNE_UTF8_H
#define WINTUNE_UTF8_H

#include <stddef.h>
#include <wchar.h>

/* Convert wide text to UTF-8 into a caller buffer.
 * Always NUL-terminates when cap > 0.
 * Returns 1 when the full string fit; 0 on truncate, empty cap, or conversion
 * failure (out still holds a best-effort truncated/empty string). */
int wt_utf8_from_wide(const wchar_t *ws, char *out, size_t cap);

/* Heap-allocate a UTF-8 copy of ws. NULL/empty ws yields "". Caller frees.
 * Returns NULL only on out-of-memory. */
char *wt_utf8_dup_wide(const wchar_t *ws);

#endif /* WINTUNE_UTF8_H */
