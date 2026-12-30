// gow3: GPU-side assertion failures stop the port with exit code 23.
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include "common/assert.h"
#include "common/assert_scope.h"
#include "common/logging/log.h"
#include "gow3_gpu_trace.h"

thread_local int AssertThrowScope::depth = 0;

void assert_fail_impl() {
    if (AssertThrowScope::Active()) {
        throw std::runtime_error("assertion failed, see the GPU line above");
    }
    std::fflush(stdout);
    Gow3GpuTrace::Dump("a GPU check failed"); // Mali test build
    std::fputs("STOP: GPU library assertion failed (see GPU log above)\n", stderr);
    std::_Exit(23);
}

[[noreturn]] void unreachable_impl() {
    assert_fail_impl();
    throw std::runtime_error("Unreachable code");
}

void assert_fail_debug_msg(const char* msg) {
    LOG_CRITICAL(Debug, "Assertion Failed!\n{}", msg);
    assert_fail_impl();
}
