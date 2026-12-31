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
fuzz::SaveCrashingInputStatus
fuzz::save_crashing_input_(Backtrace *_Nullable err_bt) {
    u8 const *fuzz_input_ptr = __atomic_load_n(&FUZZ_INPUT, __ATOMIC_ACQUIRE);
    u8 const *fuzz_path_ptr = __atomic_load_n(&FUZZ_PATH, __ATOMIC_ACQUIRE);

    if (fuzz_input_ptr == nullptr) {
        return fuzz::SaveCrashingInputStatus::Ok;
    }

    assert(fuzz_path_ptr != nullptr);

    Slice<u8> const fuzz_input =
        Slice<u8>::init_unsafe(fuzz_input_ptr, fuzz_::FUZZ_INPUT_SIZE);
    CString const fuzz_path = CString::init_unsafe((char const *)fuzz_path_ptr);

    if (fuzz_::SaveCrashingInputStatus::Ok !=
        fuzz_::save_crashing_input_impl(err_bt, fuzz_path, fuzz_input))
        [[unlikely]] {
        return fuzz::SaveCrashingInputStatus::Fail;
    }

    return fuzz::SaveCrashingInputStatus::Ok;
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
        io::eprint_lossy(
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

FN_ATTR static void init_heartbeat_timeout(Backtrace *_Nullable err_bt) {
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

FN_ATTR static void deinit_heartbeat_timeout(Backtrace *_Nullable err_bt) {
    sys::ITimerVal const zero_timer = {
        .it_interval = {.tv_sec = 0, .tv_usec = 0},
        .it_value = {.tv_sec = 0, .tv_usec = 0},
    };
    assert_with_trace(
        sys::SetITimerStatus::Ok ==
            sys::setitimer(err_bt, sys::ITIMER_VIRTUAL, &zero_timer, nullptr),
        err_bt);
}

// Locks `<fuzz_path>/lock`. The descriptor is intentionally left open so the
// lock is held until process exit and released by the kernel.
FN_ATTR static void lock_fuzz_path(Backtrace *_Nullable err_bt,
                                   Slice<u8> fuzz_path) {
    assert(fuzz_path.len() > 0);
    // Has to be an absolute path.
    assert(fuzz_path.read_unsafe(0) == '/');

    u8 path_buf[4096];
    __builtin_memset(path_buf, 0, sizeof(path_buf));
    Fmt path_fmt =
        Fmt::init(SliceMut<u8>::init_unsafe(path_buf, sizeof(path_buf)));
    bool overflow = false;
    path_fmt.push_str(fuzz_path, &overflow);
    if (fuzz_path.read_last_unsafe() != '/') {
        path_fmt.push_char('/', &overflow);
    }
    path_fmt.push_cstr_unsafe("lock", &overflow);
    path_fmt.push_char('\0', &overflow);
    assert(!overflow);

    CString const lock_path =
        CString::init_unsafe((char const *)path_fmt.written().ptr());
    assert(add_unsafe_u64(lock_path.len(), 1) == path_fmt.n_written());

    i32 fd = -1;
    assert_with_trace(io::LockFileStatus::Ok ==
                          io::lock_file(err_bt, lock_path, &fd),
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

// State file is read into this, it should be ok to give it a decent limit.
constexpr u64 SCRATCH_BUF_CAP = u64{1} << 20;

struct State {
    SliceMut<u8> fuzz_input;
    SliceMut<u8> fuzz_input_limits;
    fuzz_::PersistedState persisted;
    Timer timer;
    Alloc alloc;
    CString state_path;
};

FN_ATTR static CString make_state_path(Backtrace *_Nullable err_bt,
                                       Alloc *alloc, Slice<u8> fuzz_path,
                                       u64 self_exe_hash) {
    assert(fuzz_path.len() > 0);
    // Has to be an absolute path.
    assert(fuzz_path.read_unsafe(0) == '/');

    bool const needs_slash = fuzz_path.read_last_unsafe() != '/';
    constexpr u64 HASH_HEX_LEN = 16;

    bool overflow = false;
    u64 len =
        add_u64(fuzz_path.len(), needs_slash ? u64{1} : u64{0}, &overflow);
    len = add_u64(len, HASH_HEX_LEN, &overflow);
    // Null terminator.
    len = add_u64(len, u64{1}, &overflow);
    assert(!overflow);

    SliceMut<u8> path_mem;
    assert_with_trace(
        AllocStatus::Ok == alloc->alloc<u8>(err_bt, len, &path_mem), err_bt);

    Fmt fmt = Fmt::init(path_mem);
    bool fmt_overflow = false;
    fmt.push_str(fuzz_path, &fmt_overflow);
    if (needs_slash) {
        fmt.push_char('/', &fmt_overflow);
    }
    fmt.push_hex_bytes(Slice<u8>::init_from_ptr_unsafe<u64>(&self_exe_hash),
                       &fmt_overflow);
    fmt.push_char('\0', &fmt_overflow);
    assert(!fmt_overflow);
    assert(fmt.n_written() == len);

    CString const out = CString::init_unsafe((char const *)fmt.written().ptr());
    assert(out.len() == sub_unsafe_u64(len, 1));

    return out;
}

FN_ATTR static State load_state(Backtrace *_Nullable err_bt, Env const env) {
    constexpr u64 MEMORY_BUDGET = u64{1} << 24;

    u8 *mem = nullptr;
    assert_with_trace(page_alloc::AllocStatus::Ok ==
                          page_alloc::alloc_4kb(err_bt, MEMORY_BUDGET, &mem),
                      err_bt);
    assert(mem != nullptr);

    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, MEMORY_BUDGET));

    u64 self_exe_hash = 0;
    assert_with_trace(
        fuzz_::HashFileStatus::Ok ==
            fuzz_::hash_file(err_bt, &alloc,
                             CString::init_unsafe("/proc/self/exe"),
                             &self_exe_hash),
        err_bt);

    SliceMut<u8> fuzz_input;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(err_bt,
                                                         fuzz_::FUZZ_INPUT_SIZE,
                                                         &fuzz_input),
                      err_bt);
    fuzz_input.memset(0);

    SliceMut<u8> fuzz_input_limits;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(err_bt,
                                                         fuzz_::FUZZ_INPUT_SIZE,
                                                         &fuzz_input_limits),
                      err_bt);
    fuzz_input_limits.memset(0);

    SliceMut<u8> current_knob_group;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(err_bt,
                                                         fuzz_::FUZZ_INPUT_SIZE,
                                                         &current_knob_group),
                      err_bt);
    current_knob_group.memset(0);

    // Calculate by memory size and convert to length by dividing.
    constexpr u64 KNOB_GROUP_STORAGE_LEN =
        (u64{1} << 20) / sizeof(fuzz_::KnobGroup);

    fuzz_::KnobGroups knob_groups;
    assert_with_trace(
        fuzz_::KnobGroups::InitStatus::Ok ==
            fuzz_::KnobGroups::init(err_bt, &alloc, KNOB_GROUP_STORAGE_LEN,
                                    fuzz_::FUZZ_INPUT_SIZE, &knob_groups),
        err_bt);

    SliceMut<u32> global_hit_map;
    assert_with_trace(AllocStatus::Ok ==
                          alloc.alloc<u32>(err_bt, 1, &global_hit_map),
                      err_bt);
    global_hit_map.memset(0);

    TimeInfo time_info;
    assert_with_trace(
        TimeInfo::InitStatus::Ok == TimeInfo::init(err_bt, &time_info), err_bt);
    Timer timer = Timer::init(time_info);

    // Try to load previous state.
    //
    CString const state_path = make_state_path(
        err_bt, &alloc, env.fuzz_path.as_slice(), self_exe_hash);

    fuzz_::PersistedState persisted = {
        .fuzz_input = fuzz_input,
        .current_knob_group = current_knob_group,
        .knob_groups = knob_groups,
        .global_hit_map = global_hit_map,
        .discovery_bitset = 0,
        .n_resets = 0,
        .current_level = 0,
    };

    u64 const alloc_offset = alloc.offset();

    SliceMut<u8> scratch_buf;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(err_bt,
                                                         SCRATCH_BUF_CAP,
                                                         &scratch_buf),
                      err_bt);

    fuzz_::LoadStateStatus const load_status =
        fuzz_::load_state(err_bt, scratch_buf, state_path, &persisted);
    switch (load_status) {
    case fuzz_::LoadStateStatus::Ok: {

        assert(persisted.fuzz_input.len() == fuzz_::FUZZ_INPUT_SIZE);
        assert(persisted.current_knob_group.len() == fuzz_::FUZZ_INPUT_SIZE);
        assert(persisted.knob_groups.n_level_capacity() ==
               fuzz_::FUZZ_INPUT_SIZE);
        assert(persisted.knob_groups.n_finalized_levels() ==
               persisted.current_level);

        // TODO: check this equals real hit map size
        // assert(persisted.global_hit_map.len() == );
        //

        assert(persisted.current_level < fuzz_::FUZZ_INPUT_SIZE);

        break;
    }
    case fuzz_::LoadStateStatus::NotFound: {
        fuzz_input.memset(0);
        current_knob_group.memset(0);
        global_hit_map.memset(0);
        persisted.discovery_bitset = 0;
        persisted.n_resets = 0;
        persisted.current_level = 0;
        persisted.knob_groups.reset();
        break;
    }
    default: {
        // Any existing but unreadable or invalid state is a hard error; writes
        // are atomic so a broken state file should never be accepted.
        panic_with_trace(err_bt);
    }
    }

    // Roll alloc back since we don't need scratch_buf anymore.
    assert_with_trace(
        AllocResizeStatus::Ok == alloc.resize(err_bt, alloc_offset), err_bt);

    return State{
        .fuzz_input = fuzz_input,
        .fuzz_input_limits = fuzz_input_limits,
        .persisted = persisted,
        .timer = timer,
        .alloc = alloc,
        .state_path = state_path,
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
        fuzz::Input input = fuzz::Input::init_(input_bytes, dummy_limits);
        params.make_input(params.usr_ctx, &input);
        params.target(params.usr_ctx);
    }
    __atomic_store_n(&TIMEOUT_HEARTBEAT, true, __ATOMIC_RELEASE);
}

FN_ATTR static void on_exit(Backtrace *_Nullable err_bt, Env const env,
                            State *state, fuzz_::Stats const *stats,
                            Xoshiro256 *rand) {
    // Don't save crashing input past this point since a crash after this point
    // is not related to the fuzz target.
    //
    // Setting this to nullptr signals the panic_handler to not save the input.
    __atomic_store_n(&FUZZ_INPUT, nullptr, __ATOMIC_RELEASE);

    deinit_heartbeat_timeout(err_bt);

    assert_with_trace(fuzz_::WriteStatsStatus::Ok ==
                          fuzz_::write_stats(err_bt, env.fuzz_path.as_slice(),
                                             stats, state->persisted.n_resets,
                                             state->timer.elapsed()),
                      err_bt);

    u64 const alloc_offset = state->alloc.offset();
    SliceMut<u8> scratch_buf;
    assert_with_trace(AllocStatus::Ok == state->alloc.alloc<u8>(err_bt,
                                                                SCRATCH_BUF_CAP,
                                                                &scratch_buf),
                      err_bt);

    assert_with_trace(fuzz_::StoreStateStatus::Ok ==
                          fuzz_::store_state(err_bt, scratch_buf, rand,
                                             state->state_path,
                                             &state->persisted),
                      err_bt);

    // Discard scratch_buf
    assert_with_trace(AllocResizeStatus::Ok ==
                          state->alloc.resize(err_bt, alloc_offset),
                      err_bt);
}

FN_ATTR static void entry_impl(fuzz::Params params) {
    Backtrace err_bt = Backtrace::init();

    Env const env = load_env(&err_bt, params.envp);

    lock_fuzz_path(&err_bt, env.fuzz_path.as_slice());

    __atomic_store_n(&FUZZ_PATH, (u8 const *)env.fuzz_path.as_cstr(),
                     __ATOMIC_RELEASE);

    Xoshiro256 rand;
    assert_with_trace(Xoshiro256::InitFromSysStatus::Ok ==
                          Xoshiro256::init_from_sys(&err_bt, &rand),
                      &err_bt);
    State state = load_state(&err_bt, env);

    u64 const alloc_offset = state.alloc.offset();
    Slice<Slice<u8>> crashing_inputs = Slice<Slice<u8>>::init_dangling();
    fuzz_::LoadCrashingInputsStatus const load_crashing_status =
        fuzz_::load_crashing_inputs(&err_bt, &state.alloc, env.fuzz_path,
                                    &crashing_inputs);
    if (fuzz_::LoadCrashingInputsStatus::Ok != load_crashing_status)
        [[unlikely]] {
        if (fuzz_::LoadCrashingInputsStatus::TooManyFiles ==
            load_crashing_status) {
            io::eprint_lossy("The crash directory of the fuzz target has too "
                             "many files, run `zxbs clean`.\n");
        }
        panic_with_trace(&err_bt);
    }

    init_heartbeat_timeout(&err_bt);

    re_run_crashing_inputs(params, state.fuzz_input_limits, crashing_inputs);
    assert_with_trace(AllocResizeStatus::Ok ==
                          state.alloc.resize(&err_bt, alloc_offset),
                      &err_bt);
    state.fuzz_input_limits.memset(0);

    // Set this so the panic_handler can save crashing input past this point.
    // We don't set it before since any potential crashing isn't related to this
    // input before this point.
    assert(state.fuzz_input.len() == fuzz_::FUZZ_INPUT_SIZE);
    __atomic_store_n(&FUZZ_INPUT, state.fuzz_input.as_const().ptr(),
                     __ATOMIC_RELEASE);

    fuzz_::Stats stats;
    __builtin_memset(&stats, 0, sizeof(stats));

    Timer lap_timer = Timer::init(state.timer.info());

    // Reset the timer since the budget only applies to new fuzz runs.
    state.timer.lap();
    // Main loop
    while (state.timer.elapsed() < env.time_limit_nanos) {
        __atomic_store_n(&TIMEOUT_HEARTBEAT, true, __ATOMIC_RELEASE);

        fuzz::Input input = fuzz::Input::init_(state.fuzz_input.as_const(),
                                               state.fuzz_input_limits);
        lap_timer.lap();
        params.make_input(params.usr_ctx, &input);
        stats.make_input_ns =
            saturating_add_u64(stats.make_input_ns, lap_timer.lap());

        __atomic_store_n(&ENABLE_COVERAGE, true, __ATOMIC_RELEASE);
        params.target(params.usr_ctx);
        __atomic_store_n(&ENABLE_COVERAGE, false, __ATOMIC_RELEASE);

        stats.target_ns = saturating_add_u64(stats.target_ns, lap_timer.lap());

        assert(input.n_read_() > 0);

        stats.max_knob_depth = max_u64(stats.max_knob_depth, input.n_read_());

        u64 const mut_idx = rand_mulshift_mod_u64(rand.next(), input.n_read_());
        u8 const mut_val = (u8)rand.next();

        state.fuzz_input.write_unsafe(mut_idx, mut_val);

        stats.num_iters = saturating_add_u64(stats.num_iters, 1);
    }

    on_exit(&err_bt, env, &state, &stats, &rand);
}

[[noreturn]] void fuzz::entry(fuzz::Params params) {
    entry_impl(params);
    sys::exit_group(0);
}
