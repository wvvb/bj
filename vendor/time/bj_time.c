/*
 * Thin libc date/time FFI boundary for bj's jq 1.8.2 date/time builtins.
 *
 * Platform `struct tm` stays hidden from Blood: callers pass eight int32
 * fields in tm order (year-1900, mon, mday, hour, min, sec, wday, yday).
 * The shim wraps locale setup, gettimeofday, gmtime_r/localtime_r, UTC/local
 * mktime (timegm) and strftime/strptime with jq's macOS wday/yday adjustment.
 *
 * `bj_time_format_utc` never mutates process-global TZ/tzset state. It
 * normalizes the broken-down time with timegm()/gmtime_r() and expands the
 * timezone-dependent strftime conversions (%z/%Z/%s) to their UTC text before
 * formatting, so concurrent getenv("TZ")/locale reads cannot race with it.
 * The shim mutex still serializes locale-sensitive calls (setlocale,
 * strftime, strptime) and local-time conversion.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif

#include <ctype.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#if defined(__APPLE__) || defined(__linux__) || defined(__FreeBSD__) || \
    defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__)
#define BJ_TIME_HAVE_TIMEGM 1
#endif

/* Serializes locale-sensitive shim calls (setlocale/strftime/strptime and
   local-time conversion). TZ env is never written. */
static pthread_mutex_t bj_time_lock = PTHREAD_MUTEX_INITIALIZER;

#ifndef BJ_TIME_HAVE_TIMEGM
/* Howard Hinnant's civil-date days count, valid for all int64 years. */
static int64_t bj_days_from_civil(int64_t y, int64_t m, int64_t d) {
  y -= m <= 2 ? 1 : 0;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int64_t yoe = y - era * 400;
  int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}
#endif

/* Caller must hold bj_time_lock. Never writes process-global TZ. */
static time_t bj_timegm(struct tm *tm) {
#ifdef BJ_TIME_HAVE_TIMEGM
  return timegm(tm);
#else
  /* Portable fallback: civil conversion plus gmtime_r normalization. */
  int64_t mon = (int64_t)tm->tm_mon;
  int64_t year = (int64_t)tm->tm_year + 1900;
  int64_t q = mon / 12;
  if (mon % 12 < 0) q -= 1;
  year += q;
  mon -= q * 12;
  int64_t days = bj_days_from_civil(year, mon + 1, 1) +
                 ((int64_t)tm->tm_mday - 1);
  int64_t secs = days * 86400 + (int64_t)tm->tm_hour * 3600 +
                 (int64_t)tm->tm_min * 60 + (int64_t)tm->tm_sec;
  time_t t = (time_t)secs;
  struct tm norm;
  memset(&norm, 0, sizeof(norm));
  if (gmtime_r(&t, &norm) == NULL) {
    return (time_t)-1;
  }
  *tm = norm;
  return t;
#endif
}

/* Appends bytes to an expanded format string. In dry-run mode (dst == NULL)
   it only accumulates the required length. */
static int bj_fmt_append(char *dst, size_t cap, size_t *len, const char *s,
                         size_t n) {
  if (dst != NULL) {
    if (*len > cap || n > cap - *len) return -1;
    memcpy(dst + *len, s, n);
  } else if (n > SIZE_MAX - *len) {
    return -1;
  }
  *len += n;
  return 0;
}

/* Expands strftime conversions whose output depends on process TZ (%z, %Z,
   %s) to their fixed UTC text. Returns 1 when a conversion was replaced, 0
   when the format is unchanged, or -1 on failure. Timezone-dependent
   conversions in this table: %z -> +0000 (flags '_' -> "+   0", '-' ->
   "+0"), %Z -> UTC, %s -> normalized UTC epoch. Width-bearing or unsupported
   flag forms are passed to libc unchanged (preserving libc's literal-output
   behavior for unknown specifiers). */
static int bj_expand_utc_format(const char *fmt, size_t flen, int64_t epoch,
                                char *dst, size_t cap, size_t *out_len) {
  size_t i = 0;
  size_t o = 0;
  int replaced = 0;
  while (i < flen) {
    size_t start = i;
    if (fmt[i] != '%') {
      if (bj_fmt_append(dst, cap, &o, fmt + i, 1) != 0) return -1;
      i++;
      continue;
    }
    i++;
    if (i >= flen) {
      if (bj_fmt_append(dst, cap, &o, fmt + start, flen - start) != 0)
        return -1;
      break;
    }
    if (fmt[i] == '%') {
      if (bj_fmt_append(dst, cap, &o, fmt + start, 2) != 0) return -1;
      i++;
      continue;
    }
#if !defined(__APPLE__)
    if (fmt[i] == ':') {
      size_t j = i;
      size_t colons = 0;
      while (j < flen && fmt[j] == ':' && colons < 4) {
        j++;
        colons++;
      }
      if (colons <= 3 && j < flen && fmt[j] == 'z') {
        const char *rep = colons == 1 ? "+00:00"
                          : colons == 2 ? "+00:00:00"
                                        : "+00";
        if (bj_fmt_append(dst, cap, &o, rep, strlen(rep)) != 0) return -1;
        replaced = 1;
        i = j + 1;
        continue;
      }
    }
#endif
    int flag_under = 0;
    int flag_minus = 0;
    int flag_other = 0;
    while (i < flen && (fmt[i] == '_' || fmt[i] == '-' || fmt[i] == '0' ||
                        fmt[i] == '^' || fmt[i] == '#')) {
      if (fmt[i] == '_') flag_under = 1;
      else if (fmt[i] == '-') flag_minus = 1;
      else if (fmt[i] == '^' || fmt[i] == '#') flag_other = 1;
      i++;
    }
    int has_width = 0;
    while (i < flen && fmt[i] >= '0' && fmt[i] <= '9') {
      has_width = 1;
      i++;
    }
    if (i < flen && (fmt[i] == 'E' || fmt[i] == 'O')) i++;
    if (i >= flen) {
      if (bj_fmt_append(dst, cap, &o, fmt + start, flen - start) != 0)
        return -1;
      break;
    }
    char conv = fmt[i];
    size_t end = i + 1;
    int handled = 0;
    if (!has_width && !flag_other) {
      if (conv == 'z') {
        const char *rep = "+0000";
        if (flag_minus) rep = "+0";
        else if (flag_under) rep = "+   0";
        if (bj_fmt_append(dst, cap, &o, rep, strlen(rep)) != 0) return -1;
        handled = 1;
      } else if (conv == 'Z') {
        if (bj_fmt_append(dst, cap, &o, "UTC", 3) != 0) return -1;
        handled = 1;
      } else if (conv == 's') {
        char numbuf[32];
        int n = snprintf(numbuf, sizeof(numbuf), "%lld", (long long)epoch);
        if (n < 0 || (size_t)n >= sizeof(numbuf)) return -1;
        if (bj_fmt_append(dst, cap, &o, numbuf, (size_t)n) != 0) return -1;
        handled = 1;
      }
    }
    if (handled) {
      replaced = 1;
    } else if (bj_fmt_append(dst, cap, &o, fmt + start, end - start) != 0) {
      return -1;
    }
    i = end;
  }
  *out_len = o;
  return replaced;
}

static void bj_fill_tm(const int32_t *fields, size_t len, struct tm *tm) {
  memset(tm, 0, sizeof(*tm));
  if (fields == NULL) {
    return;
  }
  if (len > 0) tm->tm_year = (int)fields[0];
  if (len > 1) tm->tm_mon = (int)fields[1];
  if (len > 2) tm->tm_mday = (int)fields[2];
  if (len > 3) tm->tm_hour = (int)fields[3];
  if (len > 4) tm->tm_min = (int)fields[4];
  if (len > 5) tm->tm_sec = (int)fields[5];
  if (len > 6) tm->tm_wday = (int)fields[6];
  if (len > 7) tm->tm_yday = (int)fields[7];
}

static void bj_write_fields(const struct tm *tm, int32_t *out, size_t len) {
  if (len > 0) out[0] = (int32_t)tm->tm_year;
  if (len > 1) out[1] = (int32_t)tm->tm_mon;
  if (len > 2) out[2] = (int32_t)tm->tm_mday;
  if (len > 3) out[3] = (int32_t)tm->tm_hour;
  if (len > 4) out[4] = (int32_t)tm->tm_min;
  if (len > 5) out[5] = (int32_t)tm->tm_sec;
  if (len > 6) out[6] = (int32_t)tm->tm_wday;
  if (len > 7) out[7] = (int32_t)tm->tm_yday;
}

/* jq builtin.c set_tm_wday (without the debug assert). */
static void bj_set_tm_wday(struct tm *tm) {
  int64_t full_year = (int64_t)tm->tm_year + 1900;
  int64_t century = full_year / 100;
  int64_t year = full_year % 100;
  if (tm->tm_mon < 2) year--;
  int mon = tm->tm_mon - 1;
  if (mon < 1) mon += 12;
  int64_t wday =
      (int64_t)tm->tm_mday + (int64_t)floor(2.6 * (double)mon - 0.2) +
      year + (int64_t)floor((double)year / 4.0) +
      (int64_t)floor((double)century / 4.0) - 2 * century;
  int64_t r = wday % 7;
  if (r < 0) r += 7;
  tm->tm_wday = (int)r;
}

/* jq builtin.c set_tm_yday (without the debug assert). */
static void bj_set_tm_yday(struct tm *tm) {
  static const int d[] = {0, 31, 59, 90, 120, 151,
                          181, 212, 243, 273, 304, 334};
  int mon = tm->tm_mon;
  int64_t year = (int64_t)tm->tm_year + 1900;
  int leap_day = 0;
  if (tm->tm_mon > 1 &&
      ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0))) {
    leap_day = 1;
  }
  if (mon < 0) mon = -mon;
  if (mon > 11) mon %= 12;
  int yday = d[mon] + leap_day + tm->tm_mday - 1;
  tm->tm_yday = yday;
}

/* jq main.c startup locale setup (also makes LC_ALL month/day names work). */
void bj_time_setlocale(void) {
  pthread_mutex_lock(&bj_time_lock);
  (void)setlocale(LC_ALL, "");
  pthread_mutex_unlock(&bj_time_lock);
}

/* jq f_now: gettimeofday seconds with microsecond fraction. */
double bj_time_now(void) {
  struct timeval tv;
  if (gettimeofday(&tv, NULL) == -1) {
    return (double)time(NULL);
  }
  return (double)tv.tv_sec + (double)tv.tv_usec / 1000000.0;
}

int32_t bj_time_gmtime(int64_t secs, int32_t *out, size_t out_len) {
  if (out == NULL || out_len < 8) return 0;
  time_t t = (time_t)secs;
  struct tm tm;
  memset(&tm, 0, sizeof(tm));
  if (gmtime_r(&t, &tm) == NULL) return 0;
  bj_write_fields(&tm, out, out_len);
  return 1;
}

int32_t bj_time_localtime(int64_t secs, int32_t *out, size_t out_len) {
  if (out == NULL || out_len < 8) return 0;
  time_t t = (time_t)secs;
  struct tm tm;
  memset(&tm, 0, sizeof(tm));
  pthread_mutex_lock(&bj_time_lock);
  int ok = localtime_r(&t, &tm) != NULL;
  pthread_mutex_unlock(&bj_time_lock);
  if (!ok) return 0;
  bj_write_fields(&tm, out, out_len);
  return 1;
}

int64_t bj_time_mktime_utc(const int32_t *fields, size_t len) {
  struct tm tm;
  bj_fill_tm(fields, len, &tm);
  /* jv2tm(..., localtime=0) normalizes tm via timegm; my_mktime calls it
     again. */
  pthread_mutex_lock(&bj_time_lock);
  (void)bj_timegm(&tm);
  time_t t = bj_timegm(&tm);
  pthread_mutex_unlock(&bj_time_lock);
  return (int64_t)t;
}

int64_t bj_time_format_utc(const int32_t *fields, size_t nfields,
                           const char *fmt, size_t fmt_len, char *out,
                           size_t out_len) {
  if (fmt == NULL || fmt_len == 0 || out == NULL || out_len == 0) return -1;
  if (memchr(fmt, '\0', fmt_len) == NULL) return -1;
  struct tm tm;
  bj_fill_tm(fields, nfields, &tm);
  int64_t result = -1;
  pthread_mutex_lock(&bj_time_lock);
  time_t tt = bj_timegm(&tm);
  int64_t epoch = (int64_t)tt;
  size_t flen = strlen(fmt);
  size_t need = 0;
  int replaced = bj_expand_utc_format(fmt, flen, epoch, NULL, 0, &need);
  if (replaced >= 0) {
    char *ufmt = NULL;
    const char *use_fmt = fmt;
    int ok = 1;
    if (replaced > 0) {
      if (need == SIZE_MAX) {
        ok = 0;
      } else {
        ufmt = (char *)malloc(need + 1);
        if (ufmt == NULL) {
          ok = 0;
        } else {
          size_t got = 0;
          if (bj_expand_utc_format(fmt, flen, epoch, ufmt, need + 1, &got) < 0 ||
              got != need) {
            ok = 0;
          } else {
            ufmt[got] = '\0';
            use_fmt = ufmt;
          }
        }
      }
    }
    if (ok) {
      size_t n = strftime(out, out_len, use_fmt, &tm);
      if (n <= (size_t)INT64_MAX) result = (int64_t)n;
    }
    free(ufmt);
  }
  pthread_mutex_unlock(&bj_time_lock);
  return result;
}

int64_t bj_time_format_local(const int32_t *fields, size_t nfields,
                             const char *fmt, size_t fmt_len, char *out,
                             size_t out_len) {
  if (fmt == NULL || fmt_len == 0 || out == NULL || out_len == 0) return -1;
  if (memchr(fmt, '\0', fmt_len) == NULL) return -1;
  struct tm tm;
  bj_fill_tm(fields, nfields, &tm);
  pthread_mutex_lock(&bj_time_lock);
  tm.tm_isdst = -1;
  (void)mktime(&tm);
  size_t n = strftime(out, out_len, fmt, &tm);
  pthread_mutex_unlock(&bj_time_lock);
  if (n > (size_t)INT64_MAX) return -1;
  return (int64_t)n;
}

/* Returns consumed byte offset on success, -1 when the input does not match
   or strptime fails. */
int64_t bj_time_strptime(const char *input, size_t input_len, const char *fmt,
                         size_t fmt_len, int32_t *out, size_t out_len) {
  if (input == NULL || fmt == NULL || out == NULL || out_len < 8) return -1;
  if (memchr(input, '\0', input_len) == NULL) return -1;
  if (memchr(fmt, '\0', fmt_len) == NULL) return -1;
  struct tm tm;
  memset(&tm, 0, sizeof(tm));
  tm.tm_wday = 8;  /* jq sentinel */
  tm.tm_yday = 367;
  pthread_mutex_lock(&bj_time_lock);
  const char *end = strptime(input, fmt, &tm);
  int bad = end == NULL || (*end != '\0' && !isspace((unsigned char)*end));
  pthread_mutex_unlock(&bj_time_lock);
  if (bad) return -1;
#if defined(__APPLE__)
  /* jq always recomputes wday/yday on macOS. */
  bj_set_tm_wday(&tm);
  bj_set_tm_yday(&tm);
#elif defined(_WIN32)
  bj_set_tm_wday(&tm);
#else
  if (tm.tm_wday == 8 && tm.tm_mday != 0 && tm.tm_mon >= 0 &&
      tm.tm_mon <= 11) {
    bj_set_tm_wday(&tm);
  }
  if (tm.tm_yday == 367 && tm.tm_mday != 0 && tm.tm_mon >= 0 &&
      tm.tm_mon <= 11) {
    bj_set_tm_yday(&tm);
  }
#endif
  bj_write_fields(&tm, out, out_len);
  return (int64_t)(end - input);
}
