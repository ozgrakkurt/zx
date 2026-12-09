module zx;

namespace zx {

extern "C" void __sanitizer_cov_trace_pc_guard_init(u32_c *start, u32_c *stop) {
    (void)start;
    (void)stop;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_pc_guard(u32_c *guard_variable) {
    (void)guard_variable;
}

} // namespace zx
