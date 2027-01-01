/*
 * Minimal Blood FFI glue over the vendored decNumber library for bj's
 * literal-preserving number layer. decNumber structs are variable-sized
 * (header plus ceil(digits / DECDPUN) base-1000 units), so Blood passes
 * caller-owned aligned uint32_t buffers sized for the input literal.
 */
#if !defined(__APPLE__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <locale.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#include <xlocale.h>
#endif

#include "decContext.h"
#include "decNumber.h"

/*
 * Cached C numeric locale for locale-independent decimal conversion.
 * `newlocale` returns a fresh handle per call; the atomic publish/compare-
 * exchange makes first use race-free (losing threads free their handle) without
 * depending on pthread_once. On failure we fall back to C-locale `strtod`.
 */
static _Atomic(locale_t) bj_c_locale = ATOMIC_VAR_INIT((locale_t)0);

static locale_t bj_get_c_locale(void) {
  locale_t lok = atomic_load_explicit(&bj_c_locale, memory_order_acquire);
  if (lok != (locale_t)0) return lok;
  locale_t fresh = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
  if (fresh == (locale_t)0) return (locale_t)0;
  locale_t expected = (locale_t)0;
  if (atomic_compare_exchange_strong_explicit(&bj_c_locale, &expected, fresh,
                                              memory_order_acq_rel,
                                              memory_order_acquire)) {
    return fresh;
  }
  freelocale(fresh);
  return expected;
}

/* Matches jq 1.8.2's thread-local DEC_CONTEXT() setup. */
static void bj_dec_context(decContext *ctx) {
  decContextDefault(ctx, DEC_INIT_BASE);
  int64_t limit = (int64_t)INT32_MAX - (DECDPUN - 1) -
                  ((int64_t)ctx->emax - (int64_t)ctx->emin - 1);
  if (limit > DEC_MAX_DIGITS) limit = DEC_MAX_DIGITS;
  ctx->digits = (int32_t)limit;
  ctx->traps = 0;
  ctx->status = 0;
}

/*
 * Parses a decimal literal into `out` (a decNumber followed by enough base-1000
 * units). Returns:
 *   > 0 : number of uint32_t words used by the stored decNumber
 *     0 : invalid numeric literal (or embedded NUL)
 *    -1 : valid NaN with no payload; jq normalizes this to a native NaN
 *    -2 : output buffer too small
 *    -3 : temporary allocation failed
 */
int64_t bj_dec_parse_literal(const uint8_t *literal, size_t literal_len,
                             uint32_t *out, size_t out_words) {
  if (literal_len > (size_t)DEC_MAX_DIGITS) return 0;
  if (literal_len == 0) return 0;
  if (memchr(literal, '\0', literal_len) != NULL) return 0;

  size_t max_units = (literal_len + DECDPUN - 1) / DECDPUN;
  if (max_units < 1) max_units = 1;
  size_t need_bytes = offsetof(decNumber, lsu) +
                      max_units * sizeof(decNumberUnit);
  size_t need_words = (need_bytes + sizeof(uint32_t) - 1) / sizeof(uint32_t);
  if (out_words < need_words) return -2;

  // decNumberFromString writes the fields and coefficient units it uses; clear
  // the 12-byte header word span so struct padding stays deterministic without
  // zeroing the caller's whole (often oversized) literal buffer.
  out[0] = 0;
  out[1] = 0;
  out[2] = 0;
  decNumber *n = (decNumber *)out;

  char stack_buf[512];
  char *buf = stack_buf;
  int allocated = 0;
  if (literal_len + 1 > sizeof(stack_buf)) {
    buf = (char *)malloc(literal_len + 1);
    if (buf == NULL) return -3;
    allocated = 1;
  }
  memcpy(buf, literal, literal_len);
  buf[literal_len] = '\0';

  decContext ctx;
  bj_dec_context(&ctx);
  decNumberFromString(n, buf, &ctx);
  if (allocated) free(buf);

  if (ctx.status & DEC_Conversion_syntax) return 0;
  if (decNumberIsNaN(n)) {
    if (n->digits > 1 || n->lsu[0] != 0) return 0;
    return -1;
  }

  size_t units = 1;
  if (n->digits > 0) {
    units = ((size_t)n->digits + DECDPUN - 1) / DECDPUN;
  }
  size_t used_bytes =
      offsetof(decNumber, lsu) + units * sizeof(decNumberUnit);
  size_t used_words = (used_bytes + sizeof(uint32_t) - 1) / sizeof(uint32_t);
  // An even unit count leaves two unused high bytes in the final word.
  if ((used_bytes & (sizeof(uint32_t) - 1)) != 0) {
    out[used_words - 1] &= 0xFFFFu;
  }
  return (int64_t)used_words;
}

/* Exact decNumberCompare sign for two stored literal numbers. */
int32_t bj_dec_compare(const uint32_t *a, size_t a_words, const uint32_t *b,
                       size_t b_words) {
  (void)a_words;
  (void)b_words;
  decContext ctx;
  bj_dec_context(&ctx);
  struct {
    decNumber number;
    decNumberUnit extra[2];
  } res;
  memset(&res, 0, sizeof(res));
  decNumberCompare(&res.number, (const decNumber *)a, (const decNumber *)b,
                   &ctx);
  if (decNumberIsZero(&res.number)) return 0;
  if (decNumberIsNegative(&res.number)) return -1;
  return 1;
}

static const char BJ_DIGITS2[201] =
    "0001020304050607080910111213141516171819"
    "2021222324252627282930313233343536373839"
    "4041424344454647484950515253545556575859"
    "6061626364656667686970717273747576777879"
    "8081828384858687888990919293949596979899";

/*
 * Formats a stored literal exactly like decNumberToString (preserving
 * precision and exponent), but writes base-1000 units with constant-divisor
 * digit extraction instead of decToString's per-digit power division.
 * Returns the byte length written on success, or -needed when the output
 * buffer must be at least `needed` bytes (digits + 15, as in jq).
 */
int64_t bj_dec_format(const uint32_t *blob, size_t words, uint8_t *out,
                      size_t out_cap) {
  (void)words;
  const decNumber *n = (const decNumber *)blob;
  size_t digits = (size_t)n->digits;
  size_t needed = digits + 15;
  if (out_cap < needed) return -(int64_t)needed;
  if ((n->bits & DECSPECIAL) != 0) {
    decNumberToString(n, (char *)out);
    return (int64_t)strlen((const char *)out);
  }

  char *base = (char *)out;
  char *p = base;
  if ((n->bits & DECNEG) != 0) *p++ = '-';
  char *digits_start = p;
  size_t units = (digits + DECDPUN - 1) / DECDPUN;
  size_t top = digits - (units - 1) * DECDPUN;
  for (size_t ui = units; ui-- > 0;) {
    unsigned u = n->lsu[ui];
    size_t width = (ui == units - 1) ? top : DECDPUN;
    if (width == 3) {
      unsigned h = u / 100;
      unsigned r = u - h * 100;
      *p++ = (char)('0' + h);
      *p++ = BJ_DIGITS2[r * 2];
      *p++ = BJ_DIGITS2[r * 2 + 1];
    } else if (width == 2) {
      unsigned t = u / 10;
      *p++ = (char)('0' + t);
      *p++ = (char)('0' + (u - t * 10));
    } else {
      *p++ = (char)('0' + u);
    }
  }

  int64_t exp = (int64_t)n->exponent;
  if (exp == 0) {
    *p = '\0';
    return (int64_t)(p - base);
  }
  int64_t pre = (int64_t)digits + exp;
  if (exp > 0 || pre < -5) {
    if (digits > 1) {
      memmove(digits_start + 2, digits_start + 1, digits - 1);
      digits_start[1] = '.';
      p++;
    }
    *p++ = 'E';
    int64_t e = exp + (int64_t)digits - 1;
    if (e < 0) {
      *p++ = '-';
      e = -e;
    } else {
      *p++ = '+';
    }
    char tmp[20];
    int k = 0;
    do {
      tmp[k++] = (char)('0' + (int)(e % 10));
      e /= 10;
    } while (e != 0);
    while (k > 0) *p++ = tmp[--k];
    *p = '\0';
    return (int64_t)(p - base);
  }
  if (pre > 0) {
    if ((size_t)pre < digits) {
      memmove(digits_start + pre + 1, digits_start + pre,
              digits - (size_t)pre);
      digits_start[pre] = '.';
      p++;
    }
    *p = '\0';
    return (int64_t)(p - base);
  }
  size_t zeros = (size_t)(-pre);
  size_t shift = 2 + zeros;
  memmove(digits_start + shift, digits_start, digits);
  digits_start[0] = '0';
  digits_start[1] = '.';
  if (zeros != 0) memset(digits_start + 2, '0', zeros);
  p = digits_start + shift + digits;
  *p = '\0';
  return (int64_t)(p - base);
}

/*
 * Reduces a literal to 17 significant digits with the same decimal64 context
 * jq uses, then parses that string as a binary64. `strtod_l` with a cached C
 * numeric locale is correctly rounded and independent of the process locale
 * (which jq's startup setlocale(LC_ALL, "") may set to a comma-decimal one).
 */
double bj_dec_to_f64(const uint32_t *blob, size_t words) {
  (void)words;
  const decNumber *n = (const decNumber *)blob;
  decContext dbl;
  decContextDefault(&dbl, DEC_INIT_DECIMAL64);
  dbl.digits = 17;
  struct {
    decNumber number;
    decNumberUnit extra[6];
  } reduced;
  memset(&reduced, 0, sizeof(reduced));
  decNumberReduce(&reduced.number, n, &dbl);

  char literal[17 + 14 + 1];
  decNumberToString(&reduced.number, literal);
  char *end = NULL;
  locale_t c_locale = bj_get_c_locale();
  if (c_locale != (locale_t)0) {
    return strtod_l(literal, &end, c_locale);
  }
  return strtod(literal, &end);
}

/* abs/negate on stored literals only adjust the decNumber sign flag. */
void bj_dec_adjust_sign(uint32_t *blob, size_t words, int32_t mode) {
  (void)words;
  decNumber *n = (decNumber *)blob;
  if (mode == 0) {
    n->bits &= (uint8_t)~DECNEG;
  } else if (mode == 1) {
    n->bits ^= (uint8_t)DECNEG;
  }
}

int32_t bj_dec_header_bits(const uint32_t *blob, size_t words) {
  (void)words;
  return (int32_t)(((const decNumber *)blob)->bits);
}
