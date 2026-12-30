/*
 * Thin libc date/time FFI boundary for bj's jq 1.8.2 date/time builtins.
 *
 * Platform `struct tm` stays hidden from Blood: callers pass eight int32
 * fields in tm order (year-1900, mon, mday, hour, min, sec, wday, yday).
 * The shim wraps locale setup, gettimeofday, gmtime_r/localtime_r, UTC/local
 * mktime (timegm) and strftime/strptime with jq's macOS wday/yday adjustment.
 *
 * `bj_time_format_utc` temporarily overwrites the process-global TZ variable
 * and calls tzset() (jq's macOS strftime workaround), restoring the original
 * value afterwards. Every shim entry point that reads or writes TZ/locale
 * state holds `bj_time_lock`, so concurrent shim calls are safe; unrelated
 * libc time/locale calls outside this shim are still not serialized against
 * the temporary TZ mutation.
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
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#if defined(__APPLE__) || defined(__linux__) || defined(__FreeBSD__) || \
    defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__)
#define BJ_TIME_HAVE_TIMEGM 1
#endif

/* Serializes all shim calls that depend on process-global TZ or locale state. */
static pthread_mutex_t bj_time_lock = PTHREAD_MUTEX_INITIALIZER;

static char *bj_env_copy(const char *name) {
  const char *v = getenv(name);
  if (v == NULL) {
    return NULL;
  }
  size_t n = strlen(v);
  char *p = (char *)malloc(n + 1);
  if (p == NULL) {
    return NULL;
  }
  memcpy(p, v, n + 1);
  return p;
}

/* Saves TZ into *saved and *had. Returns -1 on allocation failure, 0 otherwise
   (*saved NULL / *had 0 mean TZ was unset). */
static int bj_save_tz(char **saved, int *had) {
  *saved = NULL;
  *had = 0;
  const char *v = getenv("TZ");
  if (v == NULL) {
    return 0;
  }
  char *p = bj_env_copy("TZ");
  if (p == NULL) {
    return -1;
  }
  *saved = p;
  *had = 1;
  return 0;
}

static void bj_restore_tz(char *saved, int had) {
  if (had) {
    setenv("TZ", saved, 1);
  } else {
    unsetenv("TZ");
  }
  free(saved);
  tzset();
}

/* Caller must hold bj_time_lock (the fallback mutates TZ). */
static time_t bj_timegm(struct tm *tm) {
#ifdef BJ_TIME_HAVE_TIMEGM
  return timegm(tm);
#else
  /* Portable POSIX fallback: run mktime under UTC. */
  char *saved = NULL;
  int had = 0;
  if (bj_save_tz(&saved, &had) != 0) {
    return (time_t)-1;
  }
  setenv("TZ", "UTC", 1);
  tzset();
  time_t t = mktime(tm);
  bj_restore_tz(saved, had);
  return t;
#endif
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
  (void)bj_timegm(&tm);
  char *saved = NULL;
  int had = 0;
  if (bj_save_tz(&saved, &had) == 0) {
    setenv("TZ", "UTC", 1);
    tzset();
    size_t n = strftime(out, out_len, fmt, &tm);
    bj_restore_tz(saved, had);
    if (n <= (size_t)INT64_MAX) result = (int64_t)n;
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
