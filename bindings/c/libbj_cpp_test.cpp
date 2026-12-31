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

int main() {
    if (bj_abi_version() != BJ_ABI_VERSION) {
        std::fprintf(stderr, "abi version mismatch\n");
        return 1;
    }
    bj_eval_options opts;
    if (bj_eval_options_init(&opts) != BJ_OK || opts.struct_size != 16 ||
        opts.flags != 0 || opts.indent != 2) {
        std::fprintf(stderr, "options init mismatch\n");
        return 2;
    }
    bj_program_t prog = 0;
    uint64_t elen = 0;
    uint8_t err[512];
    const char *filter = ".a + .b";
    int rc = bj_program_compile(reinterpret_cast<const uint8_t *>(filter),
                                std::strlen(filter), nullptr, 0, nullptr, 0,
                                &prog, err, sizeof err, &elen);
    if (rc != BJ_OK || prog == 0 || elen != 0) {
        std::fprintf(stderr, "compile failed rc=%d\n", rc);
        return 3;
    }
    opts.flags = BJ_EVAL_COMPACT;
    const char *input = "{\"a\":2,\"b\":3}\n";
    uint8_t out[64];
    bj_eval_info info;
    rc = bj_program_eval(prog, reinterpret_cast<const uint8_t *>(input),
                         std::strlen(input), &opts, out, sizeof out, err,
                         sizeof err, &info);
    if (rc != BJ_OK || info.out_len != 2 || info.err_len != 0 ||
        info.exit_code != 0 || out[0] != '5' || out[1] != '\n') {
        std::fprintf(stderr, "eval failed rc=%d out_len=%llu\n", rc,
                     static_cast<unsigned long long>(info.out_len));
        bj_program_free(prog);
        return 4;
    }
    if (bj_program_free(prog) != BJ_OK) {
        std::fprintf(stderr, "free failed\n");
        return 5;
    }
    std::printf("libbj_cpp_test: OK\n");
    return 0;
}
