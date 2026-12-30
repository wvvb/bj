/*
 * Blood FFI glue for vendored Oniguruma (jq-1.8.2 submodule commit
 * 4ef89209a239c1aea328cf13c05a2807e5c146d1).
 *
 * Blood's `extern service` cannot reference C global data symbols
 * (OnigEncodingUTF8, OnigSyntaxPerl_NG) and maps `[u8]` parameters to
 * (pointer, length) pairs. These wrappers pin jq's fixed UTF-8 /
 * Perl_NG choice and adapt the byte-slice ABI; all matching logic
 * remains in the vendored Oniguruma sources.
 */

#include <pthread.h>
#include <stddef.h>
#include <string.h>
#include "oniguruma.h"

static pthread_once_t bj_onig_once = PTHREAD_ONCE_INIT;
static char bj_onig_version_buf[16];

static void bj_onig_init_once(void) {
  OnigEncoding encs[1] = { ONIG_ENCODING_UTF8 };
  onig_initialize(encs, 1);
  /* jq main.c lowers the parser depth limit to protect against stack
     exhaustion (GHSA-f946-j5j2-4w5m); set once before any compile. */
  onig_set_parse_depth_limit(1024);
  /* Oniguruma's onig_version() rewrites a function-static buffer on every
     call; snapshot it once during single-threaded init. */
  const char* v = onig_version();
  size_t n = strlen(v);
  if (n >= sizeof(bj_onig_version_buf)) n = sizeof(bj_onig_version_buf) - 1;
  memcpy(bj_onig_version_buf, v, n);
  bj_onig_version_buf[n] = '\0';
}

static void bj_onig_ensure_init(void) {
  pthread_once(&bj_onig_once, bj_onig_init_once);
}

const char* bj_onig_version(void) {
  bj_onig_ensure_init();
  return bj_onig_version_buf;
}

OnigRegex bj_onig_compile(const unsigned char* pattern, size_t len,
                          unsigned int options, int* err,
                          OnigErrorInfo* einfo) {
  bj_onig_ensure_init();
  OnigRegex reg = NULL;
  int rc = onig_new(&reg, pattern, pattern + len, (OnigOptionType)options,
                    ONIG_ENCODING_UTF8, ONIG_SYNTAX_PERL_NG, einfo);
  if (err) *err = rc;
  return rc == ONIG_NORMAL ? reg : NULL;
}

int bj_onig_search(OnigRegex reg, const unsigned char* subject, size_t len,
                   size_t start, OnigRegion* region) {
  const OnigUChar* s = (const OnigUChar*)subject;
  if (start > len) return ONIG_MISMATCH;
  return onig_search(reg, s, s + len, s + start, s + len, region,
                     ONIG_OPTION_NONE);
}

/* Test-only search: NULL region skips capture recording/resizing. */
int bj_onig_search_test(OnigRegex reg, const unsigned char* subject,
                        size_t len, size_t start) {
  const OnigUChar* s = (const OnigUChar*)subject;
  if (start > len) return ONIG_MISMATCH;
  return onig_search(reg, s, s + len, s + start, s + len, 0, ONIG_OPTION_NONE);
}

void bj_onig_region_init(OnigRegion* region) { onig_region_init(region); }

void bj_onig_region_free(OnigRegion* region) { onig_region_free(region, 0); }

int bj_onig_error_message(int code, const OnigErrorInfo* einfo,
                          char* buf, size_t len) {
  (void)len;
  if (onig_is_error_code_needs_param(code)) {
    return onig_error_code_to_str((OnigUChar*)buf, code, einfo);
  }
  return onig_error_code_to_str((OnigUChar*)buf, code);
}

int bj_onig_num_captures(OnigRegex reg) {
  return reg ? onig_number_of_captures(reg) : 0;
}

int bj_onig_region_num_regs(const OnigRegion* region) {
  return region ? region->num_regs : 0;
}

int bj_onig_region_beg(const OnigRegion* region, int index) {
  if (!region || !region->beg || index < 0 || index >= region->num_regs)
    return -1;
  return region->beg[index];
}

int bj_onig_region_end(const OnigRegion* region, int index) {
  if (!region || !region->end || index < 0 || index >= region->num_regs)
    return -1;
  return region->end[index];
}

typedef struct {
  unsigned char* out;
  size_t cap;
  size_t total;
  size_t written;
  int overflow;
} BjNameBuf;

static int bj_name_cb(const OnigUChar* name, const OnigUChar* name_end,
                      int ngroups, int* groups, OnigRegex reg, void* arg) {
  (void)reg;
  BjNameBuf* b = (BjNameBuf*)arg;
  size_t nlen = (size_t)(name_end - name);
  for (int i = 0; i < ngroups; ++i) {
    size_t rec = 8 + nlen;
    if (b->out && !b->overflow) {
      if (b->written + rec > b->cap) {
        b->overflow = 1;
      } else {
        unsigned char* p = b->out + b->written;
        unsigned int g = (unsigned int)groups[i];
        unsigned int l = (unsigned int)nlen;
        p[0] = (unsigned char)(g & 0xFF);
        p[1] = (unsigned char)((g >> 8) & 0xFF);
        p[2] = (unsigned char)((g >> 16) & 0xFF);
        p[3] = (unsigned char)((g >> 24) & 0xFF);
        p[4] = (unsigned char)(l & 0xFF);
        p[5] = (unsigned char)((l >> 8) & 0xFF);
        p[6] = (unsigned char)((l >> 16) & 0xFF);
        p[7] = (unsigned char)((l >> 24) & 0xFF);
        if (nlen > 0) memcpy(p + 8, name, nlen);
        b->written += rec;
      }
    }
    b->total += rec;
  }
  return 0;
}

/* Encodes each (group, name) pair as little-endian u32 group, u32 name_len,
   name bytes; one record per group when names are shared. */
size_t bj_onig_names_size(OnigRegex reg) {
  BjNameBuf b;
  b.out = NULL;
  b.cap = 0;
  b.total = 0;
  b.written = 0;
  b.overflow = 0;
  if (reg) onig_foreach_name(reg, bj_name_cb, &b);
  return b.total;
}

size_t bj_onig_names_fill(OnigRegex reg, unsigned char* out, size_t cap) {
  BjNameBuf b;
  b.out = out;
  b.cap = cap;
  b.total = 0;
  b.written = 0;
  b.overflow = 0;
  if (reg) onig_foreach_name(reg, bj_name_cb, &b);
  return b.overflow ? 0 : b.written;
}
