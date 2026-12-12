import zx;

using namespace zx;

typedef void (*init_fn_t)(void);

extern init_fn_t __init_array_start[] __attribute__((weak));
extern init_fn_t __init_array_end[] __attribute__((weak));

// We do this to just get the global coverage hook functions to run for fuzz.cc.
// We shouldn't need it otherwise since we don't use any global variables and we
// don't use C++ constructors or destructors.
//
// Using assert before registering the signal handler is not ideal, but it is ok
// since it will just abort the process and developer can debug using a debugger
// like gdb and they will get a trace there.
static void run_init_array_() {
    init_fn_t const *start = __init_array_start;
    init_fn_t const *end = __init_array_end;

    if (start == nullptr) {
        assert(end == nullptr);
        return;
    } else {
        assert(end != nullptr);
    }

    assert(start <= end);

    for (init_fn_t const *p = start; p < end; ++p) {
        if (*p != nullptr)
            (*p)();
    }
}

static void set_deathsig_(i8_c **envp) {
    // Added this to avoid having zombie fuzz tests running if the parent build
    // system process is aborted because of some other test failing. zxbs sets
    // ZX_PARENT_PID on every test and binary it runs; a missing or malformed
    // value is an error.
    CString parent_pid_str;
    env::GetStatus const env_status = env::get_unsafe(
        nullptr, envp, CString::init_unsafe("ZX_PARENT_PID").as_slice(),
        &parent_pid_str);

    if (env_status == env::GetStatus::NotFound) {
        // Don't do it if we are not running under `zxbs` or something else that
        // explicitly sets ZX_PARENT_PID.
        return;
    }

    assert(env_status == env::GetStatus::Ok);

    u64 parent_pid_u64 = 0;
    assert(parse_int::Status::Ok ==
           parse_int::parse_u64(nullptr, parent_pid_str.as_slice(),
                                &parent_pid_u64));
    assert(parent_pid_u64 > 0);
    bool overflow = false;
    i32 const parent_pid = u64_to_i32(parent_pid_u64, &overflow);
    assert(!overflow);

    u64 prctl_ret = 0;
    assert(sys::PrctlStatus::Ok == sys::prctl(nullptr, sys::PR_SET_PDEATHSIG,
                                              (u64)signal::SIG::KILL, 0, 0, 0,
                                              &prctl_ret));
    (void)prctl_ret;

    // The kernel doesn't send the death signal if the parent is already dead
    // when PR_SET_PDEATHSIG is set. It only sends it for a parent death that
    // happens after the prctl call. ZX_PARENT_PID is the zxbs process that
    // spawned us; if getppid() no longer matches it, we were reparented and
    // the death signal would never arrive.
    if (sys::getppid() != parent_pid) [[unlikely]] {
        // there is no meaningful exit status to return here since the parent
        // is already dead.
        sys::exit_group(1);
    }
}

#ifdef ZX_DEBUG_INFO

static void signal_handler(i32_c signum, signal::SigInfo *info,
                           void *ucontext) {
    (void)info;

    ucontext::UContext const *uctx = (ucontext::UContext const *)ucontext;
    Backtrace::CollectFrom const panic_trace_params = Backtrace::CollectFrom{
        .frame_pointer = uctx->uc_mcontext.rbp,
        .program_counter = uctx->uc_mcontext.rip,
    };

    i32 const signum_ = signum;
    // IMPORTANT: Make sure the code before this can't panic or raise a signal,
    // it might cause infinite looping.
    panic_handler(&signum_, &panic_trace_params, nullptr);
}

static void setup_panic_signal_handlers_() {
    u8 *signal_stack_mem = nullptr;
    u8 *signal_stack_ptr = nullptr;
    assert(thread::SetupStackStatus::Ok ==
           thread::setup_stack(nullptr, &signal_stack_mem, &signal_stack_ptr));
    (void)signal_stack_mem;

    signal::Stack const signal_stack = signal::Stack{
        .ss_sp =
            (void *)sub_unsafe_u64((u64)signal_stack_ptr, thread::STACK_SIZE),
        .ss_flags = 0,
        .ss_size = thread::STACK_SIZE,
    };
    assert(sys::SigAltStackStatus::Ok ==
           sys::sigaltstack(nullptr, &signal_stack, nullptr));

    signal::SigAction act = signal::SigAction{
        .sigaction = signal_handler,
        .flags = signal::SA_SIGINFO | signal::SA_NODEFER | signal::SA_ONSTACK,
        .mask = signal::SigSet::init(),
    };

    constexpr signal::SIG signals[] = {signal::SIG::ILL, signal::SIG::SEGV,
                                       signal::SIG::BUS, signal::SIG::FPE};
    constexpr u64 n_signals = sizeof(signals) / sizeof(signals[0]);

    for (u64 i = 0; i < n_signals; i++) {
        assert(sys::SigActionStatus::Ok ==
               sys::sigaction(nullptr, signals[i], &act, nullptr));
    }
}

#endif // ifdef ZX_DEBUG_INFO

static void test_timeout_handler_(i32_c signum, signal::SigInfo *info,
                                  void *ucontext) {
    (void)info;

    io::print_lossy("Tests are expected to take less than half a second, this "
                    "test took more. "
                    "This might indicate infinite looping. "
                    "Exiting with failure.\n");

    ucontext::UContext const *uctx = (ucontext::UContext const *)ucontext;
    Backtrace::CollectFrom const panic_trace_params = Backtrace::CollectFrom{
        .frame_pointer = uctx->uc_mcontext.rbp,
        .program_counter = uctx->uc_mcontext.rip,
    };
    i32 const signum_ = signum;
    panic_handler(&signum_, &panic_trace_params, nullptr);
}

static void setup_test_timeout_(i8_c **envp) {
    // zxbs sets ZX_TEST only for regular test executables (fuzz targets use
    // ZX_FUZZ instead), so the timeout is a no-op for binaries and fuzzing.
    CString value;
    env::GetStatus const status = env::get_unsafe(
        nullptr, envp, CString::init_unsafe("ZX_TEST").as_slice(), &value);

    if (status == env::GetStatus::NotFound) {
        return;
    }

    assert(status == env::GetStatus::Ok);

    if (value.len() != 1 || value.as_slice().read_unsafe(0) != (u8)'1') {
        io::print_lossy(
            "ZX_TEST env variable was set to something other than `1`\n");
        panic();
    }

    signal::SigAction act = signal::SigAction{
        .sigaction = test_timeout_handler_,
        .flags = signal::SA_SIGINFO,
        .mask = signal::SigSet::init(),
    };
    assert(sys::SigActionStatus::Ok ==
           sys::sigaction(nullptr, signal::SIG::VTALRM, &act, nullptr));

    // ITIMER_VIRTUAL counts user CPU time, so the limit is on how much work the
    // test does rather than how long it waits.
    sys::ITimerVal const timeout = {
        .it_interval = {.tv_sec = 0, .tv_usec = 0},
        .it_value = {.tv_sec = 0, .tv_usec = 500000},
    };
    assert(sys::SetITimerStatus::Ok ==
           sys::setitimer(nullptr, sys::ITIMER_VIRTUAL, &timeout, nullptr));
}

extern "C" void zx_start_setup_(i32_c argc, i8_c **argv, i8_c **envp) {
    (void)argc;
    (void)argv;

    run_init_array_();
    set_deathsig_(envp);

#ifdef ZX_DEBUG_INFO
    setup_panic_signal_handlers_();
#endif

    setup_test_timeout_(envp);
}
