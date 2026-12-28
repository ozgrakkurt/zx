// This file implements the fuzz engine that is used in this codebase.
// It is similar to what you would expect from something like
// honggfuzz/afl++/afl.
//
// The API difference with the standard engines is that standard engines just
// give a byte buffer, but this one exposes an input interface similar to a
// random number generator with a `u8 next(u8 limit)` method that returns a u8
// and takes a u8 as the limit. It is guaranteed to return a number [0,limit)
// and limit has to be greater than 0.
//
// The interface is defined in the module file for zx:fuzz, this file implements
// the interface.
//
// The responsibility of the engine is to mutate the input and collect coverage
// between the runs. Since the whole input space will likely be very large, we
// want to be smart about how we explore that input space.
//
// We call each input byte a "kob". We call each index into the input buffer a
// "level". So input[0] is level 0 and input[5] is level 5 and so on.
//
// We start at level 0 and try to go as low as we can. We also have access to
// the number of knobs that the fuzz target read in the previous run so we don't
// lose time modifying knobs that the input didn't read.
//
// When we start on a level, we want to first group the knob values into groups
// that give roughly the same coverage. We interpret this as "the knob values in
// a group are roughly equivalent". We randomize the deeper knob values before
// calculating the grouping.
//
// Then we can go to the next level per-group by chosing a random value from
// each group.
//
// Whenever we hit a globally interesting coverage point, we track back to the
// previous levels and try the other values in the same group as the value we
// used before we advanced to the next levels. This way we only use more time
// when we are likely to find more interesting values.
//
// We ignore new discoveries while backtracking to avoid wasting too much time.
// We will repeat the whole algorithm with different random seeds so we should
// eventually explore more possibilities that way.
//
// After we are done backtracking all the way to level 0, we can just go back to
// where we were before starting the backtrack and continue the algorithm.
//
// The knob groups are only meaningful with the same knob values on the entire
// input except their own level. So when we reach a max depth and we want to go
// back to modifying the previous knob, we will delete the groups on current
// level, we will set the current knob to a random value and go back a level.
// Then we can advance to the next group on that level and descend again if we
// can.

module zx;

using namespace zx;
using fuzz_::KNOB_GROUP_SCRATCH_BUDGET;
using fuzz_::KnobGroup;
using fuzz_::MAX_KNOB_LEVELS;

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

// This is used to give indices to fuzz instrumentation guard variables.
// For each new discovered guard in __sanitizer_cov_trace_pc_guard_init,
// we will set *guard = NUM_GUARDS and do NUM_GUARDS += 1;
//
// We intentionally start it from 1 because *guard = 0 will disable that guard
// so the callback won't be called with that guard.
static u32 NUM_GUARDS = 1;

static u32 *HIT_COUNTERS = nullptr;
static u32 *GLOBAL_HIT_COUNTERS = nullptr;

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

// This is used to prevent compiler from reordering code.
//
// This is important because compiler does optimization before the trace guard
// calls are generated, which means it might mess up our reads/writes to
// globals.
//
// We have to use globals to communicate with sanitizer coverage trace
// callbacks.
FN_ATTR [[maybe_unused]] static void compiler_barrier() {
    __asm__ volatile("" ::: "memory");
}

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_guard_init(u32_c *start,
                                                            u32_c *stop) {
    assert(HIT_COUNTERS == nullptr);

    assert(start != nullptr);
    assert(stop != nullptr);

    for (u32_c *ptr = start; ptr < stop; ptr++) {
        assert(*ptr == 0);
        assert(NUM_GUARDS > 0);
        *ptr = NUM_GUARDS;
        NUM_GUARDS = add_unsafe_u32(NUM_GUARDS, 1);
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_guard(u32_c *guard) {
    if (!ENABLE_COVERAGE) {
        return;
    }

    assert(HIT_COUNTERS != nullptr);

    u64 const idx = *guard;

    assert(idx > 0);
    assert(idx < NUM_GUARDS);

    u32 count;
    bool const overflow =
        __builtin_add_overflow(HIT_COUNTERS[idx], u32{1}, &count);

    // Doing this makes us "skip zero" on the counter. So a counter that has
    // been hit once won't ever be zero again. This mechanism is better than
    // doing `count |= 1` because that makes us waste one bit of information
    // always.
    if (overflow) [[unlikely]] {
        assert(count == 0);
        count = u32{1};
    }

    HIT_COUNTERS[idx] = count;
}

struct CoverageResult {
    // Kind-of-unique hash per run, used to deduplicate and group runs on a
    // level.
    u64 hash;
    // Indicates a new global coverage discovery. Means we hit something we
    // never hit before.
    bool discovery;
};

// Updates coverage state and reaps the results from it.
//
// Intended to be called after every fuzz target run.
FN_ATTR [[maybe_unused]] static CoverageResult process_coverage() {
    assert(!ENABLE_COVERAGE);

    bool discovery = false;
    u64 hash = 0;
    for (u64 i = 1; i < NUM_GUARDS; i++) {
        u32 const count = HIT_COUNTERS[i];

        if (count == 0) {
            continue;
        }

        // Doing this implements log2 bucketing on number of hits.
        // So hitting an edge 200 or 220 times means the same thing, but hitting
        // it 200 or 100 times are different.
        //
        // This is safe because we know count > 0.
        u32 const mask = shl_unsafe_u32(1, log2_u32(count));

        u32 const global = GLOBAL_HIT_COUNTERS[i];
        discovery |= ((global & mask) == 0);
        GLOBAL_HIT_COUNTERS[i] |= mask;

        // We update hash using the index of hit counter slot. This means this
        // hash isn't sensitive to different hit counts, it is only sensitive to
        // HIT/NO_HIT condition.
        //
        // We don't just mix in a 0/1 value because that would ignore the 0
        // counters in-between the non-zero ones. Mixing in the index makes the
        // hash more reliable.
        //
        // We could mix the mask in here in some way but that seems like it
        // would make the grouping of knob values more sensitive
        //   than we would like.
        hash = murmur2_64::hash_u64_with_seed(i, hash);

        // clear the counter for the next run
        HIT_COUNTERS[i] = 0;
    }

    return CoverageResult{
        .hash = hash,
        .discovery = discovery,
    };
}

FN_ATTR static void
heartbeat_timeout_handler(i32_c signum, signal::SigInfo *info, void *ucontext) {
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
        .sigaction = heartbeat_timeout_handler,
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

struct KnobGroups {
    // Top-level array is fixed state: one inner slice per level. Inner slices
    // are allocated from State::alloc as levels are explored. The groups for
    // level i are stored in by_level[i]; an empty slice means no groups have
    // been allocated for that level.
    SliceMut<SliceMut<KnobGroup>> by_level;
    // Allocator offset at the start of each level's group allocation. Zero
    // means no groups have been allocated for that level. Resize State::alloc
    // back to this offset as we go back a level.
    SliceMut<u64> level_alloc_offsets;
};

struct State {
    // Persistent state
    // Input knobs, current_knob_group/current_knob_val are indexed by level and
    // have MAX_KNOB_LEVELS entries.
    SliceMut<u8> fuzz_input;
    // Current group index within each level's group range, in [0, 254].
    SliceMut<u8> current_knob_group;
    // Current knob value selected for each level, in [0, 254].
    SliceMut<u8> current_knob_val;
    // Current level index, in [0, MAX_KNOB_LEVELS].
    u32 current_level;
    KnobGroups knob_groups;
    // Runtime state
    // Limits for each knob read by the most recent make_input call. Filled by
    // Input::next(), so it is derived state and not persisted.
    SliceMut<u8> fuzz_input_limits;
    Timer timer;
    // Linear allocator for per-level knob group arrays. Knob groups are the
    // only allocations after fixed state and crash-input temporary space are
    // rolled back.
    Alloc alloc;
    // Reusable scratch allocator used to construct one level's groups in a List
    // before copying them into State::alloc. Reset after each level.
    Alloc knob_group_scratch_alloc;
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
    constexpr u64 MEMORY_BUDGET = u64{8} << 20;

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

    SliceMut<u8> limits;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(err_bt,
                                                         fuzz_::FUZZ_INPUT_SIZE,
                                                         &limits),
                      err_bt);
    limits.memset(0);

    SliceMut<u8> current_knob_group;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(err_bt,
                                                         MAX_KNOB_LEVELS,
                                                         &current_knob_group),
                      err_bt);
    current_knob_group.memset(0);

    SliceMut<u8> current_knob_val;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u8>(err_bt,
                                                         MAX_KNOB_LEVELS,
                                                         &current_knob_val),
                      err_bt);
    current_knob_val.memset(0);

    SliceMut<SliceMut<KnobGroup>> knob_group_levels;
    assert_with_trace(AllocStatus::Ok ==
                          alloc.alloc<SliceMut<KnobGroup>>(
                              err_bt, MAX_KNOB_LEVELS, &knob_group_levels),
                      err_bt);
    for (u64 i = 0; i < MAX_KNOB_LEVELS; i++) {
        knob_group_levels.write_unsafe(i, SliceMut<KnobGroup>::init_dangling());
    }

    SliceMut<u64> level_alloc_offsets;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u64>(err_bt,
                                                          MAX_KNOB_LEVELS,
                                                          &level_alloc_offsets),
                      err_bt);
    level_alloc_offsets.memset(0);

    TimeInfo time_info;
    assert_with_trace(
        TimeInfo::InitStatus::Ok == TimeInfo::init(err_bt, &time_info), err_bt);
    Timer timer = Timer::init(time_info);

    // Try to load previous state.
    //
    CString const state_path = make_state_path(
        err_bt, &alloc, env.fuzz_path.as_slice(), self_exe_hash);

    // The scratch slice must live before the loaded state buffer so rollback
    // offsets inside loaded group data never discard the scratch allocator.
    SliceMut<u8> scratch_mem;
    assert_with_trace(
        AllocStatus::Ok ==
            alloc.alloc<u8>(err_bt, KNOB_GROUP_SCRATCH_BUDGET, &scratch_mem),
        err_bt);
    Alloc knob_group_scratch_alloc = Alloc::init(scratch_mem);

    // All fixed state and scratch are allocated at this point. Loaded state
    // keeps its file buffer in State::alloc when present; missing state leaves
    // the allocator here.
    u64 const fixed_alloc_offset = alloc.offset();
    fuzz_::DeserializedState deserialized = {
        .fuzz_input = Slice<u8>::init_dangling(),
        .current_knob_group = Slice<u8>::init_dangling(),
        .current_knob_val = Slice<u8>::init_dangling(),
        .current_level = 0,
    };
    fuzz_::LoadStateStatus const load_status = fuzz_::load_state(
        err_bt, &alloc, state_path, knob_group_levels, &deserialized);
    u32 current_level = 0;
    switch (load_status) {
    case fuzz_::LoadStateStatus::Ok: {
        fuzz_input.memcpy_from_unsafe(deserialized.fuzz_input);
        current_knob_group.memcpy_from_unsafe(deserialized.current_knob_group);
        current_knob_val.memcpy_from_unsafe(deserialized.current_knob_val);
        current_level = deserialized.current_level;

        u64 const alloc_base = (u64)alloc.m_mem.ptr();
        u64 const file_offset =
            sub_unsafe_u64((u64)deserialized.fuzz_input.ptr(), alloc_base);
        for (u64 i = 0; i < MAX_KNOB_LEVELS; i++) {
            SliceMut<KnobGroup> const groups = knob_group_levels.read_unsafe(i);
            if (groups.len() == 0) {
                continue;
            }
            u64 const group_offset =
                (i == 0) ? file_offset
                         : sub_unsafe_u64((u64)groups.ptr(), alloc_base);
            level_alloc_offsets.write_unsafe(i, group_offset);
        }
        break;
    }
    case fuzz_::LoadStateStatus::NotFound: {
        fuzz_input.memset(0);
        current_knob_group.memset(0);
        current_knob_val.memset(0);
        current_level = 0;
        assert_with_trace(AllocResizeStatus::Ok ==
                              alloc.resize(err_bt, fixed_alloc_offset),
                          err_bt);
        break;
    }
    default: {
        // Any existing but unreadable or invalid state is a hard error; writes
        // are atomic so a broken state file should never be accepted.
        panic_with_trace(err_bt);
    }
    }

    return State{
        .fuzz_input = fuzz_input,
        .current_knob_group = current_knob_group,
        .current_knob_val = current_knob_val,
        .current_level = current_level,
        .knob_groups =
            KnobGroups{
                .by_level = knob_group_levels,
                .level_alloc_offsets = level_alloc_offsets,
            },
        .fuzz_input_limits = limits,
        .timer = timer,
        .alloc = alloc,
        .knob_group_scratch_alloc = knob_group_scratch_alloc,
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
        fuzz::Input input = fuzz::Input::init_(input_bytes, dummy_limits, true);
        params.make_input(params.usr_ctx, &input);
        params.target(params.usr_ctx);
    }
}

FN_ATTR static void on_exit(Env const env, State const *state,
                            fuzz_::Stats const *stats, Xoshiro256 *rand) {
    // Don't save crashing input past this point since a crash after this point
    // is not related to the fuzz target.
    //
    // Setting this to nullptr signals the panic_handler to not save the input.
    Backtrace err_bt = Backtrace::init();
    __atomic_store_n(&FUZZ_INPUT, nullptr, __ATOMIC_RELEASE);
    deinit_heartbeat_timeout(&err_bt);

    fuzz_::write_stats(&err_bt, env.fuzz_path.as_slice(), stats,
                       state->timer.elapsed());

    fuzz_::StateSnapshot const snapshot = {
        .fuzz_input = state->fuzz_input.as_const(),
        .current_knob_group = state->current_knob_group.as_const(),
        .current_knob_val = state->current_knob_val.as_const(),
        .current_level = state->current_level,
        .groups_by_level = state->knob_groups.by_level.as_const(),
    };
    assert_with_trace(
        fuzz_::StoreStateStatus::Ok ==
            fuzz_::store_state(&err_bt, rand, state->state_path, snapshot),
        &err_bt);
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

    // Fixed state is already allocated; use the allocator temporarily for
    // crashing inputs, then roll it back before knob group allocations begin.
    u64 const fixed_alloc_offset = state.alloc.offset();
    Slice<Slice<u8>> const crashing_inputs = fuzz_::load_crashing_inputs(
        &err_bt, &state.alloc, env.fuzz_path.as_slice());

    init_heartbeat_timeout(&err_bt);

    re_run_crashing_inputs(params, state.fuzz_input_limits, crashing_inputs);
    assert_with_trace(AllocResizeStatus::Ok ==
                          state.alloc.resize(&err_bt, fixed_alloc_offset),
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

        u64 const mut_idx = rand_mulshift_mod_u64(rand.next(), input.n_read_());
        u8 const mut_val = (u8)rand.next();

        state.fuzz_input.write_unsafe(mut_idx, mut_val);

        stats.num_iters = saturating_add_u64(stats.num_iters, 1);
    }

    on_exit(env, &state, &stats, &rand);
}

[[noreturn]] void fuzz::entry(fuzz::Params params) {
    entry_impl(params);
    sys::exit_group(0);
}
