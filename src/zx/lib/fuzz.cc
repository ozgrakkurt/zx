module zx;

using namespace zx;

constexpr u64 INPUT_SIZE = u64{1} << 12;

// We define the globals as `extern "C"` so compiler definitely can't prove we
// aren't reading/writing globals when we use
// __asm__ volatile ("" ::: "memory") clobber. This will make it unable to
// reorder/remove the loads and stores of these variables when we use the asm
// clobber.
//
// We also use atomics for reading/writing the globals because they are accessed
// inside signal handlers and also because we want to be paranoid when using
// mutable globals.

// This heartbeat global is set to true on every fuzz iteration. Set to false by
// the timeout_handler_ which is invoked by kernel every second.
//
// If the timeout_handler sees this was already false while setting it to false,
// this means the fuzz iteration took more than one second. We never want this
// to happen because we ideally want to do > 100k iterations per second. This
// probably indicates something very wrong with the fuzz engine or the fuzz
// target or something else. So we panic if we find that this is the case.
extern "C" bool ZX_FUZZ_TIMEOUT_HEARTBEAT_ = false;

extern "C" zx::u8 const *_Nullable ZX_FUZZ_INPUT_ = nullptr;
extern "C" zx::u8 const *_Nullable ZX_FUZZ_PATH_ = nullptr;

// Set to true only while the fuzz target is executing.
extern "C" bool ZX_FUZZ_ENABLE_COVERAGE_ = false;

// Used by panic_handler to save a crashing input to disk so it can be retried
// on next fuzz runs.
void zx::fuzz::save_crashing_input_() {
    u8 const *fuzz_input_ptr =
        __atomic_load_n(&ZX_FUZZ_INPUT_, __ATOMIC_ACQUIRE);
    u8 const *fuzz_path_ptr = __atomic_load_n(&ZX_FUZZ_PATH_, __ATOMIC_ACQUIRE);

    if (fuzz_input_ptr == nullptr) {
        return;
    }

    assert(fuzz_path_ptr != nullptr);

    Backtrace err_bt = Backtrace::init();

    u8 fmt_buf[4096];
    __builtin_memset(fmt_buf, 0, sizeof(fmt_buf));

    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(fmt_buf, sizeof(fmt_buf)));

    bool path_overflow = false;

    Slice<u8> fuzz_path =
        CString::init_unsafe((char const *)fuzz_path_ptr).as_slice();

    path_builder.push_str(fuzz_path, &path_overflow);

    assert(fuzz_path.len() > 0);
    // Has to be an absolute path.
    assert(fuzz_path.read_unsafe(0) == '/');
    u8 const last = fuzz_path.read_last_unsafe();
    if (last != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("crash/", &path_overflow);

    Slice<u8> const fuzz_input =
        Slice<u8>::init_unsafe(fuzz_input_ptr, INPUT_SIZE);
    u64 const hash = rapidhash_v3::hash(fuzz_input, 0);
    path_builder.push_u64_hex(hash, &path_overflow);

    path_builder.push_char('\0', &path_overflow);

    assert(!path_overflow);

    CString const path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    assert(add_unsafe_u64(path.len(), 1) == path_builder.n_written());

    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, path, fuzz_input),
                      &err_bt);
}

#define FN_ATTR __attribute__((no_builtin, no_sanitize("coverage")))

// Used by the fuzz engine impl to load previous crashing inputs and re-run
// them.
FN_ATTR static Slice<Slice<u8>> load_crashing_inputs() {
    // TODO:
    panic();
}

FN_ATTR static bool is_coverage_enabled() {
    return __atomic_load_n(&ZX_FUZZ_ENABLE_COVERAGE_, __ATOMIC_ACQUIRE);
}

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_guard_init(u32_c *start,
                                                            u32_c *stop) {
    (void)start;
    (void)stop;
}

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_guard(u32_c *guard_variable) {
    (void)guard_variable;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_cmp1(u8_c arg1, u8_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_cmp2(u16_c arg1, u16_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_cmp4(u32_c arg1, u32_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_cmp8(u64_c arg1, u64_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_const_cmp1(u8_c arg1, u8_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_const_cmp2(u16_c arg1,
                                                         u16_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_const_cmp4(u32_c arg1,
                                                         u32_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_const_cmp8(u64_c arg1,
                                                         u64_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_switch(u64_c val, u64_c *cases) {
    (void)val;
    (void)cases;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_div4(u32_c val) {
    (void)val;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_div8(u64_c val) {
    (void)val;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_indir(u64_c callee) {
    (void)callee;

    if (!is_coverage_enabled()) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_stack_depth(void) {}

FN_ATTR static void compiler_barrier() { __asm__ volatile("" ::: "memory"); }

FN_ATTR static void heartbeat() {
    compiler_barrier();
    __atomic_store_n(&ZX_FUZZ_TIMEOUT_HEARTBEAT_, true, __ATOMIC_RELEASE);
    compiler_barrier();
}

FN_ATTR static void timeout_handler(i32_c signum, signal::SigInfo *info,
                                    void *ucontext) {
    (void)info;

    if (!__atomic_exchange_n(&ZX_FUZZ_TIMEOUT_HEARTBEAT_, false,
                             __ATOMIC_ACQ_REL)) {
        io::print_lossy(
            "Fuzz iteration is expected to take less than 1 second, this "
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

FN_ATTR static void setup_timeout(Backtrace *_Nullable err_bt) {
    signal::SigAction act = signal::SigAction{
        .sigaction = timeout_handler,
        .flags = signal::SA_SIGINFO,
        .mask = signal::SigSet::init(),
    };
    assert_with_trace(
        sys::SigActionStatus::Ok ==
            sys::sigaction(err_bt, signal::SIG::VTALRM, &act, nullptr),
        err_bt);

    // This is a decent limit, we want to ideally be doing > 100k iterations a
    // second so an iteration taking more than a second is unacceptable.
    i64 const one_second = 1'000'000;

    // ITIMER_VIRTUAL counts user CPU time, so the limit is on how much work the
    // fuzz target does rather than how long it waits.
    sys::ITimerVal const timeout = {
        .it_interval = {.tv_sec = 0, .tv_usec = one_second},
        .it_value = {.tv_sec = 0, .tv_usec = one_second},
    };
    assert_with_trace(
        sys::SetITimerStatus::Ok ==
            sys::setitimer(err_bt, sys::ITIMER_VIRTUAL, &timeout, nullptr),
        err_bt);
}

FN_ATTR static i32 entry_impl(i8_c const *const *envp) {
    // These aren't really necessary since we expect the globals to be zero
    // initialized, but do it anyway to make it clear.
    __atomic_store_n(&ZX_FUZZ_INPUT_, nullptr, __ATOMIC_RELEASE);
    __atomic_store_n(&ZX_FUZZ_ENABLE_COVERAGE_, false, __ATOMIC_RELEASE);
    compiler_barrier();

    // Setup config and resources for the fuzz loop:
    Backtrace err_bt = Backtrace::init();

    constexpr u64 SECONDS_TO_NANOS = 1'000'000'000;

    CString time_limit_str;
    env::GetStatus const env_status = env::get_unsafe(
        &err_bt, envp, CString::init_unsafe("ZX_FUZZ_SECS").as_slice(),
        &time_limit_str);

    if (env::GetStatus::Ok != env_status) [[unlikely]] {
        io::print_lossy("Expected ZX_FUZZ_SECS environment variable to be "
                        "defined while fuzzing. Panicking.\n");
        panic_with_trace(&err_bt);
    }

    u64 time_limit_secs = 0;
    parse_int::Status const parse_status = parse_int::parse_u64(
        &err_bt, time_limit_str.as_slice(), &time_limit_secs);
    if (parse_int::Status::Ok != parse_status) [[unlikely]] {
        io::print_lossy("Failed to parse ZX_FUZZ_SECS environment variable. "
                        "Expected it to be an integer indicating the number of "
                        "seconds that the fuzzing should run for.\n");
        panic_with_trace(&err_bt);
    }
    if (time_limit_secs == 0) {
        return 0;
    }

    bool overflow = false;
    u64 const time_limit_nanos =
        mul_u64(time_limit_secs, SECONDS_TO_NANOS, &overflow);
    assert(!overflow);
    assert(time_limit_nanos >= mul_unsafe_u64(1, SECONDS_TO_NANOS));

    // Allocate memory.
    constexpr u64 MEMORY_BUDGET = u64{1} << 20;
    u8 *mem = nullptr;
    assert_with_trace(page_alloc::AllocStatus::Ok ==
                          page_alloc::alloc_4kb(&err_bt, MEMORY_BUDGET, &mem),
                      &err_bt);
    assert(mem != nullptr);

    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, MEMORY_BUDGET));

    SliceMut<u8> fuzz_input_bytes;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(&err_bt, INPUT_SIZE,
                                                         &fuzz_input_bytes),
                      &err_bt);
    fuzz_input_bytes.memset(0);

    SliceMut<u8> limits;
    assert_with_trace(AllocStatus::Ok ==
                          alloc.alloc<u8>(&err_bt, INPUT_SIZE, &limits),
                      &err_bt);
    limits.memset(0);

    Slice<Slice<u8>> const crashing_inputs = load_crashing_inputs();

    // TODO: Re-load the previous state if exists. We should save/restore state
    // based on hash of self binary bytes.

    void *const usr_ctx = fuzz::target_setup(&err_bt);

    TimeInfo time_info;
    assert_with_trace(TimeInfo::InitStatus::Ok ==
                          TimeInfo::init(&err_bt, &time_info),
                      &err_bt);

    heartbeat();

    setup_timeout(&err_bt);

    // Iterate the previous crashing inputs and run them one-by-one.
    //
    // We don't need to update the state or collect coverage for this. We will
    // just do a basic run to check if running one of these crashes or hangs the
    // target again.
    for (u64 i = 0; i < crashing_inputs.len(); i++) {
        heartbeat();

        Slice<u8> input_bytes = crashing_inputs.read_unsafe(i);
        assert(input_bytes.len() == INPUT_SIZE);
        fuzz::Input input = fuzz::Input::init_(input_bytes, limits, true);
        void *const usr_input =
            fuzz::target_make_input(&err_bt, usr_ctx, &input);
        fuzz::target(&err_bt, usr_ctx, usr_input);
    }

    // Set this so the panic_handler can save crashing input
    assert(fuzz_input_bytes.len() == INPUT_SIZE);

    compiler_barrier();
    __atomic_store_n(&ZX_FUZZ_INPUT_, fuzz_input_bytes.ptr(), __ATOMIC_RELEASE);
    compiler_barrier();

    Timer timer = Timer::init(time_info);
    // Main loop
    while (timer.elapsed() < time_limit_nanos) {
        heartbeat();

        fuzz::Input input =
            fuzz::Input::init_(fuzz_input_bytes.as_const(), limits, false);
        void *const usr_input =
            fuzz::target_make_input(&err_bt, usr_ctx, &input);

        compiler_barrier();
        __atomic_store_n(&ZX_FUZZ_ENABLE_COVERAGE_, true, __ATOMIC_RELEASE);
        compiler_barrier();
        fuzz::target(&err_bt, usr_ctx, usr_input);
        compiler_barrier();
        __atomic_store_n(&ZX_FUZZ_ENABLE_COVERAGE_, false, __ATOMIC_RELEASE);
        compiler_barrier();

        // TODO: Read/Clear coverage and check how many knobs the fuzz target
        // used.
        // TODO: update input
    }

    // TODO: write metrics. iterations/sec. perf_record. max knob depth. num pc
    // edges covered.
    // TODO: Save state and exit.

    return 0;
}

FN_ATTR static void setup_env_vars(i8_c const *const *envp) {
    CString fuzz_str;
    env::GetStatus const status = env::get_unsafe(
        nullptr, envp, CString::init_unsafe("ZX_FUZZ").as_slice(), &fuzz_str);

    if (env::GetStatus::Ok != status || fuzz_str.len() != 1 ||
        fuzz_str.as_slice().read_unsafe(0) != (u8)'1') [[unlikely]] {
        io::print_lossy("Expected $ZX_FUZZ=1 when running a fuzz target "
                        "binary. Panicking.\n");
        panic();
    }
}

FN_ATTR static void entry(fuzz::Params params) { setup_env_vars(params.envp); }

[[noreturn]] void fuzz::entry(fuzz::Params params) {
    entry(params);
    sys::exit_group(0);
}
