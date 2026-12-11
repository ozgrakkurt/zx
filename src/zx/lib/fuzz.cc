module zx;

#ifdef ZX_FUZZ

namespace zx {

extern "C" void __sanitizer_cov_trace_pc_guard_init(u32_c *start, u32_c *stop) {
    (void)start;
    (void)stop;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_pc_guard(u32_c *guard_variable) {
    (void)guard_variable;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_cmp1(u8_c arg1, u8_c arg2) {
    (void)arg1;
    (void)arg2;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_cmp2(u16_c arg1, u16_c arg2) {
    (void)arg1;
    (void)arg2;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_cmp4(u32_c arg1, u32_c arg2) {
    (void)arg1;
    (void)arg2;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_cmp8(u64_c arg1, u64_c arg2) {
    (void)arg1;
    (void)arg2;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_const_cmp1(u8_c arg1, u8_c arg2) {
    (void)arg1;
    (void)arg2;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_const_cmp2(u16_c arg1, u16_c arg2) {
    (void)arg1;
    (void)arg2;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_const_cmp4(u32_c arg1, u32_c arg2) {
    (void)arg1;
    (void)arg2;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_const_cmp8(u64_c arg1, u64_c arg2) {
    (void)arg1;
    (void)arg2;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_switch(u64_c val, u64_c *cases) {
    (void)val;
    (void)cases;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_div4(u32_c val) {
    (void)val;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_div8(u64_c val) {
    (void)val;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_pc_indir(u64_c callee) {
    (void)callee;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_stack_depth(void) {}

} // namespace zx

#endif // ifdef ZX_FUZZ
