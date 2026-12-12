import zx;

using namespace zx;

#define FN_ATTR __attribute__((no_builtin, no_sanitize("coverage")))

// Set to true only while the fuzz target is executing.
static bool IN_TARGET;

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_guard_init(u32_c *start,
                                                            u32_c *stop) {
    (void)start;
    (void)stop;
}

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_guard(u32_c *guard_variable) {
    (void)guard_variable;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_cmp1(u8_c arg1, u8_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_cmp2(u16_c arg1, u16_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_cmp4(u32_c arg1, u32_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_cmp8(u64_c arg1, u64_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_const_cmp1(u8_c arg1, u8_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_const_cmp2(u16_c arg1,
                                                         u16_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_const_cmp4(u32_c arg1,
                                                         u32_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_const_cmp8(u64_c arg1,
                                                         u64_c arg2) {
    (void)arg1;
    (void)arg2;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_switch(u64_c val, u64_c *cases) {
    (void)val;
    (void)cases;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_div4(u32_c val) {
    (void)val;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_div8(u64_c val) {
    (void)val;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_indir(u64_c callee) {
    (void)callee;

    if (!IN_TARGET) {
        return;
    }
}

extern "C" FN_ATTR void __sanitizer_cov_stack_depth(void) {}

// Set to true on every fuzz iteration. Set to false by the timeout_handler_
// which is invoked by kernel every second.
//
// If the timeout_handler sees this was already false while setting it to false,
// this means the fuzz iteration took more than one second. We never want this
// to happen because we ideally want to do > 100k iterations per second. This
// probably indicates something very wrong with the fuzz engine or the fuzz
// target or something else. So we panic if we find that this is the case.
static bool TIMEOUT_HEARTBEAT;

FN_ATTR static void timeout_handler_(i32_c signum, signal::SigInfo *info,
                                     void *ucontext) {
    (void)info;

    if (!TIMEOUT_HEARTBEAT) {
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

    TIMEOUT_HEARTBEAT = false;
}

FN_ATTR static void setup_timeout(Backtrace *_Nullable err_bt) {
    signal::SigAction act = signal::SigAction{
        .sigaction = timeout_handler_,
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

FN_ATTR static int main_(i8_c const *const *envp) {
    // Not necessary since we expect the globals to start 0 initialized but do
    // it anyway.
    IN_TARGET = false;
    fuzz::INPUT_ = nullptr;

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
        assert_with_trace(false, &err_bt);
    }

    u64 time_limit_secs = 0;
    parse_int::Status const parse_status = parse_int::parse_u64(
        &err_bt, time_limit_str.as_slice(), &time_limit_secs);
    if (parse_int::Status::Ok != parse_status) [[unlikely]] {
        io::print_lossy("Failed to parse ZX_FUZZ_SECS environment variable. "
                        "Expected it to be an integer indicating the number of "
                        "seconds that the fuzzing should run for.\n");
        assert_with_trace(false, &err_bt);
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
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(&err_bt,
                                                         fuzz::INPUT_SIZE_,
                                                         &fuzz_input_bytes),
                      &err_bt);
    fuzz_input_bytes.memset(0);

    SliceMut<u8> limits;
    assert_with_trace(AllocStatus::Ok ==
                          alloc.alloc<u8>(&err_bt, fuzz::INPUT_SIZE_, &limits),
                      &err_bt);
    limits.memset(0);

    Slice<Slice<u8>> const crashing_inputs = fuzz::load_crashing_inputs_();

    // TODO: Re-load the previous state if exists. We should save/restore state
    // based on hash of self binary bytes.

    void *const usr_ctx = fuzz::target_setup(&err_bt);

    TimeInfo time_info;
    assert_with_trace(TimeInfo::InitStatus::Ok ==
                          TimeInfo::init(&err_bt, &time_info),
                      &err_bt);

    TIMEOUT_HEARTBEAT = true;
    setup_timeout(&err_bt);

    // Iterate the previous crashing inputs and run them one-by-one.
    //
    // We don't need to update the state or collect coverage for this. We will
    // just do a basic run to check if running one of these crashes or hangs the
    // target again.
    for (u64 i = 0; i < crashing_inputs.len(); i++) {
        Slice<u8> input_bytes = crashing_inputs.read_unsafe(i);
        assert(input_bytes.len() == fuzz::INPUT_SIZE_);
        fuzz::Input input = fuzz::Input::init_(input_bytes, limits, true);
        void *const usr_input =
            fuzz::target_make_input(&err_bt, usr_ctx, &input);
        fuzz::target(&err_bt, usr_ctx, usr_input);
    }

    // set this so the panic_handler can save crashing input ifdef ZX_FUZZ
    assert(fuzz_input_bytes.len() == fuzz::INPUT_SIZE_);
    fuzz::INPUT_ = fuzz_input_bytes.ptr();

    Timer timer = Timer::init(time_info);
    // Main loop
    while (timer.elapsed() < time_limit_nanos) {
        // Set this to true on every fuzz iteration. The timeout sighandler runs
        // every second and it will set it to false every time it runs. If
        // sighandler sees that the value is already false before it sets it to
        // false then it will panic because we overshot our Iiteration budget.
        //
        // This mechanism is used to make sure we are not infinite looping or
        // something is taking an unexpected amount of time.
        TIMEOUT_HEARTBEAT = true;

        fuzz::Input input =
            fuzz::Input::init_(fuzz_input_bytes.as_const(), limits, false);
        void *const usr_input =
            fuzz::target_make_input(&err_bt, usr_ctx, &input);
        IN_TARGET = true;
        fuzz::target(&err_bt, usr_ctx, usr_input);
        IN_TARGET = false;

        // TODO: Read/Clear coverage and check how many knobs the fuzz target
        // used.
        // TODO: update input
    }

    // TODO: write metrics. iterations/sec. perf_record. max knob depth. num pc
    // edges covered.
    // TODO: Save state and exit.

    return 0;
}

// We don't want this to be linked to the binary/test executables so we mark it
// `weak`. We only want it to be linked to the fuzz executables so they
// shouldn't provide a `main` implementation.
__attribute__((weak)) int main(i32_c argc, i8_c **argv, i8_c **envp) {
    (void)argc;
    (void)argv;
    return main_(envp);
}
