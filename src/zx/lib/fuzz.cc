import zx;

#ifdef ZX_FUZZ

namespace zx {

namespace fuzz {

// Set to true only while the fuzz target is executing.
static bool IN_TARGET;

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_pc_guard_init(u32_c *start, u32_c *stop) {
    (void)start;
    (void)stop;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_pc_guard(u32_c *guard_variable) {
    (void)guard_variable;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_cmp1(u8_c arg1, u8_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_cmp2(u16_c arg1, u16_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_cmp4(u32_c arg1, u32_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_cmp8(u64_c arg1, u64_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_const_cmp1(u8_c arg1, u8_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_const_cmp2(u16_c arg1, u16_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_const_cmp4(u32_c arg1, u32_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_const_cmp8(u64_c arg1, u64_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_switch(u64_c val, u64_c *cases) {
    (void)val;
    (void)cases;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_div4(u32_c val) {
    (void)val;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_div8(u64_c val) {
    (void)val;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_pc_indir(u64_c callee) {
    (void)callee;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_stack_depth(void) {}

// Set to true if the timeout_handler_ was entered in the current run of the
// fuzz target. This is reset to false every time before entering the fuzz
// target.
static bool TIMEOUT_IS_HIT;

__attribute__((no_builtin, no_sanitize("coverage"))) static void
timeout_handler_(i32_c signum, signal::SigInfo *info, void *ucontext) {
    (void)info;

    if (!__atomic_load_n(&IN_TARGET, __ATOMIC_ACQUIRE)) {
        return;
    }

    if (__atomic_exchange_n(&TIMEOUT_IS_HIT, true, __ATOMIC_ACQ_REL)) {
        io::print_lossy("Fuzz target is expected to take less than 0.5, this "
                        "one took more. "
                        "This might indicate infinite looping. "
                        "Exiting with failure.\n");

        ucontext::UContext const *uctx = (ucontext::UContext const *)ucontext;
        Backtrace::CollectFrom const panic_trace_params =
            Backtrace::CollectFrom{
                .frame_pointer = uctx->uc_mcontext.rbp,
                .program_counter = uctx->uc_mcontext.rip,
        };
        i32 const signum_ = signum;
        panic_handler(&signum_, &panic_trace_params, nullptr);
    }
}

static void setup_timeout() {
    signal::SigAction act = signal::SigAction{
        .sigaction = timeout_handler_,
        .flags = signal::SA_SIGINFO,
        .mask = signal::SigSet::init(),
    };
    assert(sys::SigActionStatus::Ok ==
           sys::sigaction(nullptr, signal::SIG::VTALRM, &act, nullptr));

    // ITIMER_VIRTUAL counts user CPU time, so the limit is on how much work the
    // fuzz target does rather than how long it waits.
    sys::ITimerVal const timeout = {
        .it_interval = {.tv_sec = 0, .tv_usec = 500000},
        .it_value = {.tv_sec = 0, .tv_usec = 500000},
    };
    assert(sys::SetITimerStatus::Ok ==
           sys::setitimer(nullptr, sys::ITIMER_VIRTUAL, &timeout, nullptr));
}

static int main_impl() {
    // Not necessary since we expect the globals to start 0 initialized but do
    // it anyway.
    __atomic_store_n(&IN_TARGET, false, __ATOMIC_RELEASE);
    __atomic_store_n(&TIMEOUT_IS_HIT, false, __ATOMIC_RELEASE);
    __atomic_store_n(&INPUT_, nullptr, __ATOMIC_RELEASE);

    setup_timeout();

    // Re-load the fuzz crashing inputs and run them.
    //
    // Re-load the previous state if exists. We should save/restore state based
    // on hash of self binary bytes.

    // Continue running until we reach time limit.

    // Save state and exit.

    return 0;
}

} // namespace fuzz

} // namespace zx

__attribute__((weak)) int main() { return zx::fuzz::main_impl(); }

#endif // ifdef ZX_FUZZ
