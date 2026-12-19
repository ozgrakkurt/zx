module zx;

using namespace zx;

// We use atomics for reading/writing the globals because they are accessed
// inside signal handlers.

// This heartbeat global is set to true on every fuzz iteration. Set to false by
// the timeout_handler_ which is invoked by kernel every second.
//
// If the timeout_handler sees this was already false while setting it to false,
// this means the fuzz iteration took more than one second. We never want this
// to happen because we ideally want to do > 100k iterations per second. This
// probably indicates something very wrong with the fuzz engine or the fuzz
// target or something else. So we panic if we find that this is the case.
static bool TIMEOUT_HEARTBEAT = false;

// FUZZ_INPUT = nullptr means the input won't be saved by the panic_handler
// (save_crashing_input_) in case of a panic.
static u8 const *_Nullable FUZZ_INPUT = nullptr;

// Expected to be != nullptr when a fuzz binary is running. Corresponds to the
// environment variable $ZX_FUZZ_PATH
static u8 const *_Nullable FUZZ_PATH = nullptr;

// Set to true only while the fuzz target function is executing.
static bool ENABLE_COVERAGE = false;

// Used by panic_handler to save a crashing input to disk so it can be retried
// on next fuzz runs.
void fuzz::save_crashing_input_() {
    u8 const *fuzz_input_ptr = __atomic_load_n(&FUZZ_INPUT, __ATOMIC_ACQUIRE);
    u8 const *fuzz_path_ptr = __atomic_load_n(&FUZZ_PATH, __ATOMIC_ACQUIRE);

    if (fuzz_input_ptr == nullptr) {
        return;
    }

    assert(fuzz_path_ptr != nullptr);

    Backtrace err_bt = Backtrace::init();

    Slice<u8> const fuzz_input =
        Slice<u8>::init_unsafe(fuzz_input_ptr, fuzz_::FUZZ_INPUT_SIZE);
    Slice<u8> const fuzz_path =
        CString::init_unsafe((char const *)fuzz_path_ptr).as_slice();

    fuzz_::save_crashing_input_impl(&err_bt, fuzz_path, fuzz_input);
}

#define FN_ATTR __attribute__((no_builtin, no_sanitize("coverage")))

FN_ATTR static bool is_coverage_enabled() {
    return __atomic_load_n(&ENABLE_COVERAGE, __ATOMIC_ACQUIRE);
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

FN_ATTR static void timeout_handler(i32_c signum, signal::SigInfo *info,
                                    void *ucontext) {
    (void)info;

    if (!__atomic_exchange_n(&TIMEOUT_HEARTBEAT, false, __ATOMIC_ACQ_REL)) {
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
    // ITIMER_VIRTUAL counts user CPU time, so the limit is on how much work the
    // fuzz target does rather than how long it waits.
    sys::ITimerVal const timeout = {
        .it_interval = {.tv_sec = 1, .tv_usec = 0},
        .it_value = {.tv_sec = 1, .tv_usec = 0},
    };

    __atomic_store_n(&TIMEOUT_HEARTBEAT, true, __ATOMIC_RELEASE);

    assert_with_trace(
        sys::SetITimerStatus::Ok ==
            sys::setitimer(err_bt, sys::ITIMER_VIRTUAL, &timeout, nullptr),
        err_bt);
}

struct Env {
    u64 time_limit_nanos;
    CString fuzz_path;
};

FN_ATTR static Env load_env(Backtrace *_Nullable err_bt,
                            i8_c const *const *envp) {
    CString fuzz_str;
    assert_with_trace(
        env::GetStatus::Ok ==
            env::get_unsafe(err_bt, envp,
                            CString::init_unsafe("ZX_FUZZ").as_slice(),
                            &fuzz_str),
        err_bt);
    assert(fuzz_str.len() == 1);
    assert(fuzz_str.as_slice().read_unsafe(0) == '1');

    CString fuzz_path;
    assert_with_trace(
        env::GetStatus::Ok ==
            env::get_unsafe(err_bt, envp,
                            CString::init_unsafe("ZX_FUZZ_PATH").as_slice(),
                            &fuzz_path),
        err_bt);
    assert(fuzz_path.len() > 0);
    assert(fuzz_path.as_slice().read_unsafe(0) == '/');

    CString time_limit_str;
    assert_with_trace(
        env::GetStatus::Ok ==
            env::get_unsafe(err_bt, envp,
                            CString::init_unsafe("ZX_FUZZ_SECS").as_slice(),
                            &time_limit_str),
        err_bt);
    assert(time_limit_str.len() > 0);

    u64 time_limit_secs = 0;
    assert_with_trace(parse_int::Status::Ok ==
                          parse_int::parse_u64(err_bt,
                                               time_limit_str.as_slice(),
                                               &time_limit_secs),
                      err_bt);

    constexpr u64 SECONDS_TO_NANOS = 1'000'000'000;
    bool overflow = false;
    u64 const time_limit_nanos =
        mul_u64(time_limit_secs, SECONDS_TO_NANOS, &overflow);
    assert(!overflow);

    return Env{
        .time_limit_nanos = time_limit_nanos,
        .fuzz_path = fuzz_path,
    };
}

struct State {
    SliceMut<u8> fuzz_input;
    SliceMut<u8> fuzz_input_limits;
    Timer timer;
    Alloc alloc;
    Alloc tmp_alloc;
};

// FN_ATTR static u64 hash_self_exe(Backtrace *_Nullable err_bt,
//                                                    Alloc *tmp_alloc) {
//     u64 const initial_offset = tmp_alloc->offset();

//     SliceMut<u8> self_exe;
//     assert_with_trace(io::ReadFileStatus::Ok ==
//                           io::read_file(err_bt,
//                                         CString::init_unsafe("/proc/self/exe"),
//                                         16, tmp_alloc, &self_exe),
//                       err_bt);

//     u64 const hash = rapidhash_v3::hash(self_exe.as_const(), 0);

//     assert_with_trace(
//         AllocResizeStatus::Ok == tmp_alloc->resize(err_bt, initial_offset),
//         err_bt);

//     return hash;
// }

FN_ATTR static State load_state(Backtrace *_Nullable err_bt, Env const _env) {
    (void)_env;
    // TODO: Re-load the previous state if exists. We should save/restore state
    // based on hash of self binary bytes.

    constexpr u64 MEMORY_BUDGET = u64{32} << 20;
    constexpr u64 TMP_MEMORY_BUDGET = u64{2} << 20;
    constexpr u64 ALLOC_MEMORY_BUDGET = MEMORY_BUDGET - TMP_MEMORY_BUDGET;

    u8 *mem = nullptr;
    assert_with_trace(page_alloc::AllocStatus::Ok ==
                          page_alloc::alloc_4kb(err_bt, MEMORY_BUDGET, &mem),
                      err_bt);
    assert(mem != nullptr);

    Alloc alloc =
        Alloc::init(SliceMut<u8>::init_unsafe(mem, ALLOC_MEMORY_BUDGET));
    Alloc tmp_alloc = Alloc::init(SliceMut<u8>::init_unsafe(
        &mem[ALLOC_MEMORY_BUDGET], TMP_MEMORY_BUDGET));

    SliceMut<u8> fuzz_input;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(err_bt,
                                                         fuzz_::FUZZ_INPUT_SIZE,
                                                         &fuzz_input),
                      err_bt);
    fuzz_input.memset(0);

    SliceMut<u8> limits;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(err_bt,
                                                         fuzz_::FUZZ_INPUT_SIZE,
                                                         &limits),
                      err_bt);
    limits.memset(0);

    TimeInfo time_info;
    assert_with_trace(
        TimeInfo::InitStatus::Ok == TimeInfo::init(err_bt, &time_info), err_bt);
    Timer timer = Timer::init(time_info);

    return State{
        .fuzz_input = fuzz_input,
        .fuzz_input_limits = limits,
        .timer = timer,
        .alloc = alloc,
        .tmp_alloc = tmp_alloc,
    };
}

FN_ATTR static void re_run_crashing_inputs(fuzz::Params params,
                                           SliceMut<u8> dummy_limits,
                                           Slice<Slice<u8>> crashing_inputs) {
    // Iterate the previous crashing inputs and run them one-by-one.
    //
    // We don't need to update the state or collect coverage for this. We will
    // just do a basic run to check if running one of these crashes or hangs the
    // target again.
    for (u64 i = 0; i < crashing_inputs.len(); i++) {
        __atomic_store_n(&TIMEOUT_HEARTBEAT, true, __ATOMIC_RELEASE);

        Slice<u8> input_bytes = crashing_inputs.read_unsafe(i);
        assert(input_bytes.len() == fuzz_::FUZZ_INPUT_SIZE);
        fuzz::Input input = fuzz::Input::init_(input_bytes, dummy_limits, true);
        params.make_input(params.usr_ctx, &input);
        params.target(params.usr_ctx);
    }
}

struct Stats {
    u64 num_iters;
    u64 max_knob_depth;
    u64 make_input_ms;
    u64 target_ms;
};

FN_ATTR static void write_stats(Env const env, Stats const *stats,
                                u64 elapsed_nanos) {
    Backtrace err_bt = Backtrace::init();

    u8 path_buf[4096];
    __builtin_memset(path_buf, 0, sizeof(path_buf));
    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(path_buf, sizeof(path_buf)));
    bool path_overflow = false;

    Slice<u8> const fuzz_path = env.fuzz_path.as_slice();
    path_builder.push_str(fuzz_path, &path_overflow);

    assert(fuzz_path.len() > 0);
    // Has to be an absolute path.
    assert(fuzz_path.read_unsafe(0) == '/');
    if (fuzz_path.read_last_unsafe() != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("stats", &path_overflow);
    path_builder.push_char('\0', &path_overflow);
    assert(!path_overflow);

    CString const path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    assert(path.len() == sub_unsafe_u64(path_builder.n_written(), 1));

    u64 iterations_per_second = 0;
    if (elapsed_nanos > 0) {
        constexpr u64 NANOS_PER_SECOND = 1'000'000'000;
        bool overflow = false;
        u64 const numerator =
            mul_u64(stats->num_iters, NANOS_PER_SECOND, &overflow);
        iterations_per_second =
            overflow ? U64_MAX : div_unsafe_u64(numerator, elapsed_nanos);
    }

    u8 stats_buf[1024];
    __builtin_memset(stats_buf, 0, sizeof(stats_buf));
    Fmt stats_fmt =
        Fmt::init(SliceMut<u8>::init_unsafe(stats_buf, sizeof(stats_buf)));
    bool stats_overflow = false;

    stats_fmt.push_cstr_unsafe("Total iterations = ", &stats_overflow);
    stats_fmt.push_u64(stats->num_iters, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Iterations per second = ", &stats_overflow);
    stats_fmt.push_u64(iterations_per_second, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Total time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(elapsed_nanos / 1'000'000, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Max knob depth = ", &stats_overflow);
    stats_fmt.push_u64(stats->max_knob_depth, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Make input time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(stats->make_input_ms, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Target time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(stats->target_ms, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);
    assert(!stats_overflow);

    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, path, stats_fmt.written()),
                      &err_bt);
}

FN_ATTR static void on_exit(Env const env, State const *state,
                            Stats const *stats) {
    write_stats(env, stats, state->timer.elapsed());
}

FN_ATTR static void entry_impl(fuzz::Params params) {
    Backtrace err_bt = Backtrace::init();

    Env const env = load_env(&err_bt, params.envp);
    __atomic_store_n(&FUZZ_PATH, (u8 const *)env.fuzz_path.as_cstr(),
                     __ATOMIC_RELEASE);

    State state = load_state(&err_bt, env);

    u64 const tmp_alloc_initial_offset = state.tmp_alloc.offset();
    Slice<Slice<u8>> const crashing_inputs = fuzz_::load_crashing_inputs(
        &err_bt, &state.tmp_alloc, env.fuzz_path.as_slice());

    setup_timeout(&err_bt);

    re_run_crashing_inputs(params, state.fuzz_input_limits, crashing_inputs);
    assert_with_trace(
        AllocResizeStatus::Ok ==
            state.tmp_alloc.resize(&err_bt, tmp_alloc_initial_offset),
        &err_bt);
    state.fuzz_input_limits.memset(0);

    // Set this so the panic_handler can save crashing input past this point.
    // We don't set it before since any potential crashing isn't related to this
    // input before this point.
    assert(state.fuzz_input.len() == fuzz_::FUZZ_INPUT_SIZE);
    __atomic_store_n(&FUZZ_INPUT, state.fuzz_input.as_const().ptr(),
                     __ATOMIC_RELEASE);

    Stats stats;
    __builtin_memset(&stats, 0, sizeof(stats));

    Timer lap_timer = Timer::init(state.timer.info());

    // Reset the timer since the budget only applies to new fuzz runs.
    state.timer.lap();
    // Main loop
    while (state.timer.elapsed() < env.time_limit_nanos) {
        __atomic_store_n(&TIMEOUT_HEARTBEAT, true, __ATOMIC_RELEASE);

        fuzz::Input input = fuzz::Input::init_(state.fuzz_input.as_const(),
                                               state.fuzz_input_limits, false);
        lap_timer.lap();
        params.make_input(params.usr_ctx, &input);
        stats.make_input_ms = saturating_add_u64(stats.make_input_ms,
                                                 lap_timer.lap() / 1'000'000);

        __atomic_store_n(&ENABLE_COVERAGE, true, __ATOMIC_RELEASE);
        params.target(params.usr_ctx);
        __atomic_store_n(&ENABLE_COVERAGE, false, __ATOMIC_RELEASE);

        stats.target_ms =
            saturating_add_u64(stats.target_ms, lap_timer.lap() / 1'000'000);

        assert(input.n_read_() > 0);

        stats.max_knob_depth = max_u64(stats.max_knob_depth, input.n_read_());

        u64 mut_index = sub_unsafe_u64(input.n_read_(), 1);

        // TODO: Read/Clear coverage and do power scheduling.

        while (true) {
            // Check if current mut_index value reached the limit and go back to
            // the previous knob if it did.

            u8 const val = state.fuzz_input.read_unsafe(mut_index);
            u8 const limit = state.fuzz_input_limits.read_unsafe(mut_index);

            assert(limit > 0);
            assert(val < limit);

            u8 const new_val = mod_unsafe_u8(add_unsafe_u8(val, 1), limit);
            state.fuzz_input.write_unsafe(mut_index, new_val);

            if (new_val != 0) {
                break;
            }

            if (mut_index == 0) {
                on_exit(env, &state, &stats);
                return;
            }

            // Move to the the previous knob.
            state.fuzz_input_limits.write_unsafe(mut_index, 0);
            mut_index--;
        }

        stats.num_iters = saturating_add_u64(stats.num_iters, 1);
    }

    on_exit(env, &state, &stats);
}

[[noreturn]] void fuzz::entry(fuzz::Params params) {
    entry_impl(params);
    sys::exit_group(0);
}
