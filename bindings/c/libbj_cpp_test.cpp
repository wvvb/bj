// C++11 include/link/run smoke test for the libbj C ABI header.
#include "libbj.h"

#include <cstddef>
#include <cstdio>
#include <cstring>

static_assert(sizeof(bj_eval_options) == BJ_EVAL_OPTIONS_SIZE,
              "bj_eval_options size mismatch in C++");
static_assert(sizeof(bj_eval_info) == BJ_EVAL_INFO_SIZE,
              "bj_eval_info size mismatch in C++");
static_assert(offsetof(bj_eval_info, out_len) == 0,
              "bj_eval_info.out_len offset");
static_assert(offsetof(bj_eval_info, exit_code) == 16,
              "bj_eval_info.exit_code offset");

