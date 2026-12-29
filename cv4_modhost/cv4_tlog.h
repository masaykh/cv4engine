/* cv4_tlog.h - prefix every fprintf(stderr,...) with a local wall-clock
 * timestamp [HH:MM:SS.mmm], so log timing is visible (boot phases, the
 * map-gen gap, per-tick cadence). modhost redirects stderr to cv4_modhost.log,
 * so this timestamps the whole log incl. the bounced DLL logMsg lines.
 *
 * INCLUDE THIS LAST in a .cpp (after <stdio.h> and <windows.h>).
 *
 * IMPLEMENTATION NOTE: we do NOT forward varargs through a wrapper function -
 * doing so corrupted the arg passing (crash: %s read garbage -> AV). Instead a
 * comma-expression macro emits the timestamp via cv4_ts(), then calls the REAL
 * fprintf. The inner `fprintf` token is NOT re-expanded while the fprintf macro
 * is itself being expanded (C preprocessor "blue paint" / no-recursion rule), so
 * it resolves to the real libc fprintf with the ORIGINAL, untouched varargs.
 */
#ifndef CV4_TLOG_H
#define CV4_TLOG_H

static void cv4_ts(FILE* f)
{
    if (f == stderr) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        char p[24];
        int n = _snprintf(p, sizeof p, "[%02d:%02d:%02d.%03d] ",
                          st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        if (n > 0) fwrite(p, 1, (size_t)n, f);
    }
}

#define fprintf(f, ...) (cv4_ts(f), fprintf(f, __VA_ARGS__))

#endif /* CV4_TLOG_H */
