// This file implements the fuzz engine that is used in this codebase.
//
// Fuzz engine:
// The engine is the part that drives the fuzzing process. It modifies the fuzz
// input, runs the fuzz target and collects coverage.
//
// Fuzz target:
// Target is the piece of code that implements the test, it is written per test
// case like a unit test. The main difference is it is supposed to execute
// different code based on the given fuzz input.
//
// Fuzz input:
// A data structure that has a `u8 next(u8 limit)` method for the fuzz target to
// read from. The limit has to be greater than zero and the next method is
// guaranteed to return an integer in the range [0, limit). The limit
// functionality intended to be useful for specifying the input space precisely
// by the target. For example if the target is using the u8 as a boolean, then
// it can pass limit = 1 and the fuzz engine doesn't have to run this input byte
// through the full [0, 255] range. Each u8 in the input is called a knob. And
// each position in the input is called a level. So the first u8 (knob) in the
// input is at level 0 and the second at level 1 and so on.
//
// Coverage:
// We collect the coverage into hit buckets. Each control flow edge in the
// program increments a counter in the coverage map. To derive the global
// coverage, we apply log2 to each counter and OR it with the corresponding
// global coverage hitmap slot. This makes the coverage be insensitive to
// hitting an edge similar number of times. But it is still sensitive to hitting
// an edge considerable number of times.
//
// Discovery:
// Each time we do a run, we will collect the coverage of the run and update the
// global coverage as described. While doing this, if we realise the global
// coverage actually changed, then we say we have made a discovery. This means
// we have found a new path through the program.
//
// Exploration:
// The input space of the fuzz target is expected to be very large. The engine
// can't just blindly try all combinations of all values. In order to make the
// exploration of the input space more efficient, we use a group and backtrack
// algorithm.
//
// Grouping:
// When we arrive at a level, we will run the knob at this level through its
// full range [0, limit). While doing this we will collect coverage. If we have
// a discovery we will record this in the discovery_bitmap. For each run
// coverage we will calculate a hash. Using these hashes we will group the knob
// values into groups. After grouping is done, for each value in the
// discovery_bitmap, we will backtrack. Backtracking will be explained later.
// After we are done with the backtracking, we will select a random value from
// the first group and we will set current levels knob to that value. Then we
// will go to the next level. After we exhaust a level we will go to the
// previous level and go to the next group, if we don't have more groups to
// cover then we have exhausted the level.
//
// Backtracking:
// Backtracking is triggered every time we make a discovery. It means we will go
// back through the levels all the way to level 0 and for each level, we will
// cycle the level knob through all values that are in the same group as the
// current value on that level.
//
// Backtracking discovery:
// If we make a discovery at level x while backtracking, this will be recorded
// in that groups metadata. After we exhaust the lower levels and we arrive at
// level x again, instead of going to the next gruop, we will explore all the
// values that caused a discovery while backtracking on this level. After we
// descend for all those values, we will move to the next group.
//
// Finish:
// When level 0 is exhausted, a fresh pass starts with a newly randomized input.
// So the fuzzing process never really finishes. Randomization means we will use
// different random values from each group every time so we will potentially
// make more discoveries and hopefully find more bugs.
//
// Persistence:
// If we discover a crash, the panic handler will save the input that caused it
// as a "crashing input". When we first start the fuzzing, we run through all
// previous crashing inputs to check if the target still crashes on one.
//
// If we hit the time limit while fuzzing, then we will save the current state
// to disk and start from where we left off when the binary is re-run.
//
// To implement this cleanly we must chose the places that are potential exits
// carefully and we must carefully persist the data we need to continue the next
// time the binary runs.

module zx;

using namespace zx;

#define FN_ATTR __attribute__((no_sanitize("coverage")))

// We use atomics for reading/writing the globals because some of them are
// accessed inside signal handlers.

// This heartbeat global is set to true on every fuzz iteration. Set to false by
// the timeout_handler_ which is invoked by kernel every second.
//
// If the timeout_handler sees this was already false while setting it to false,
// this means that something took more time than it should. This
// probably indicates something very wrong with the fuzz engine or the fuzz
// target or something else. So we panic if we find that this is the case.
static bool TIMEOUT_HEARTBEAT = false;

// FUZZ_INPUT = nullptr means the input won't be saved by the panic_handler
// (save_crashing_input_) in case of a panic.
//
// Should point to the fuzz input buffer otherwise.
static u8 const *_Nullable FUZZ_INPUT = nullptr;

// Expected to be != nullptr when a fuzz binary is running. Corresponds to the
// environment variable $ZX_FUZZ_PATH
//
// Points to the folder where the persistent state and crashing fuzz inputs are
// stored.
static u8 const *_Nullable FUZZ_PATH = nullptr;

// Set to true only while the fuzz target function is executing.
// This signals the clang sanitizer coverage callbacks to collect the coverage
// information. They won't collect coverage while this is false.
//
// It is crucial to keep it set to false while we are not running the target so
// we don't pollute the coverage with unrelated information.
//
// Is NOT set to true while the target make_input function is running. This is
// because we only care about the coverage of the actual target test function.
// And we assume that any change in the input will cause a change in coverage of
// make_input so it will be too sensitive.
static bool ENABLE_COVERAGE = false;

// This is used to give indices to fuzz instrumentation guard variables.
// For each new discovered guard in __sanitizer_cov_trace_pc_guard_init,
// we will set *guard = NUM_GUARDS and do NUM_GUARDS += 1;
//
// We intentionally start it from 1 because *guard = 0 will disable that (as
// defined in SanitizerCoverage docs) guard so the callback won't be called with
// that guard.
static u32 NUM_GUARDS = 1;

// These are parallel arrays that are initialized by the fuzz engine.
// They are NOT pointing to the same place or pointing to the compiler provided
// trace_pc_guard array.
//
// We specifically don't want to use trace_pc_guard array itself since it gets
// messy to use because of the guard mechanism it implements (0 means don't call
// the callback).
static u32 *HIT_MAP = nullptr;
static u32 *GLOBAL_HIT_MAP = nullptr;

// This is used to prevent compiler from reordering code.
//
// We have to use globals to communicate with sanitizer coverage trace
// callbacks.
//
// This barrier is important because compiler does optimization before the trace
// guard calls are generated, which means it might mess up our reads/writes to
// globals. So we wrap access to those globals with this barrier to avoid such
// issues.
__attribute__((always_inline)) FN_ATTR static void compiler_barrier() {
    __asm__ volatile("" ::: "memory");
}

__attribute__((always_inline)) FN_ATTR static void enable_coverage() {
    compiler_barrier();
    __atomic_store_n(&ENABLE_COVERAGE, true, __ATOMIC_RELEASE);
    compiler_barrier();
}

__attribute__((always_inline)) FN_ATTR static void disable_coverage() {
    compiler_barrier();
    __atomic_store_n(&ENABLE_COVERAGE, false, __ATOMIC_RELEASE);
    compiler_barrier();
}

__attribute__((always_inline)) FN_ATTR static bool is_coverage_enabled() {
    compiler_barrier();
    bool const ret = __atomic_load_n(&ENABLE_COVERAGE, __ATOMIC_ACQUIRE);
    compiler_barrier();

    return ret;
}

// Here we define the SanitizerCoverage instrumentation callbacks. They are
// documented in the clang documentation. Compiler generates calls to these
// functions.

__attribute__((always_inline)) FN_ATTR static void
coverage_guard_assert_(bool cond) {
    // Disable coverage before panicking so the panic path's instrumented code
    // does not re-enter a coverage callback.
    if (!cond) [[unlikely]] {
        disable_coverage();
        panic();
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_guard_init(u32_c *start,
                                                            u32_c *stop) {
    coverage_guard_assert_(HIT_MAP == nullptr);

    coverage_guard_assert_(start != nullptr);
    coverage_guard_assert_(stop != nullptr);

    for (u32_c *ptr = start; ptr < stop; ptr++) {
        coverage_guard_assert_(*ptr == 0);
        coverage_guard_assert_(NUM_GUARDS > 0);
        *ptr = NUM_GUARDS;
        NUM_GUARDS = add_unsafe_u32(NUM_GUARDS, 1);
    }
}

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_guard(u32_c *guard) {
    if (!is_coverage_enabled()) {
        return;
    }

    coverage_guard_assert_(HIT_MAP != nullptr);

    u64 const idx = *guard;

    coverage_guard_assert_(idx > 0 && idx < NUM_GUARDS);

    u32 count;
    bool const overflow = __builtin_add_overflow(HIT_MAP[idx], u32{1}, &count);

    // Doing this makes us "skip zero" on the counter. So a counter that has
    // been hit once won't ever be zero again. This mechanism is better than
    // doing `count |= 1` because that makes us waste one bit of information.
    if (overflow) [[unlikely]] {
        count = u32{1};
    }

    HIT_MAP[idx] = count;
}

// Used by panic_handler to save a crashing input to disk so it can be retried
// on next fuzz runs.
FN_ATTR fuzz::SaveCrashingInputStatus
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

__attribute__((always_inline)) FN_ATTR static void set_timeout_heartbeat() {
    compiler_barrier();
    __atomic_store_n(&TIMEOUT_HEARTBEAT, true, __ATOMIC_RELEASE);
    compiler_barrier();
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

    set_timeout_heartbeat();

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
    SliceMut<u8> fuzz_input_limits;
    fuzz_::PersistedState persisted;
    Timer timer;
    Alloc alloc;
    CString state_path;
    fuzz_::Stats stats;
    fuzz_::KnobGroupsBuilder kg_builder;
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

FN_ATTR static State load_state(Backtrace *_Nullable err_bt, Env const env,
                                Xoshiro256 *rand) {
    assert(rand != nullptr);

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

    fuzz_::KnobGroupsBuilder kg_builder;
    assert_with_trace(
        fuzz_::KnobGroupsBuilder::InitStatus::Ok ==
            fuzz_::KnobGroupsBuilder::init(err_bt, &alloc, &kg_builder),
        err_bt);

    SliceMut<u32> global_hit_map;
    assert_with_trace(AllocStatus::Ok ==
                          alloc.alloc<u32>(err_bt, NUM_GUARDS, &global_hit_map),
                      err_bt);
    global_hit_map.memset(0);

    SliceMut<u32> hit_map;
    assert_with_trace(AllocStatus::Ok ==
                          alloc.alloc<u32>(err_bt, NUM_GUARDS, &hit_map),
                      err_bt);
    hit_map.memset(0);

    compiler_barrier();
    GLOBAL_HIT_MAP = global_hit_map.ptr();
    HIT_MAP = hit_map.ptr();
    compiler_barrier();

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
        assert(persisted.knob_groups.level_capacity() ==
               fuzz_::FUZZ_INPUT_SIZE);

        assert(persisted.knob_groups.len() == persisted.current_level ||
               persisted.knob_groups.len() ==
                   add_unsafe_u32(persisted.current_level, 1));

        assert(persisted.current_level < fuzz_::FUZZ_INPUT_SIZE);

        break;
    }
    case fuzz_::LoadStateStatus::NotFound: {
        rand->fill(fuzz_input);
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

    fuzz_::Stats stats;
    __builtin_memset(&stats, 0, sizeof(stats));

    return State{
        .fuzz_input_limits = fuzz_input_limits,
        .persisted = persisted,
        .timer = timer,
        .alloc = alloc,
        .state_path = state_path,
        .stats = stats,
        .kg_builder = kg_builder,
    };
}

FN_ATTR static fuzz_::CoverageResult process_coverage() {
    assert(!is_coverage_enabled());

    return fuzz_::process_coverage_unsafe(
        SliceMut<u32>::init_unsafe(HIT_MAP, NUM_GUARDS),
        SliceMut<u32>::init_unsafe(GLOBAL_HIT_MAP, NUM_GUARDS));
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
        set_timeout_heartbeat();

        Slice<u8> input_bytes = crashing_inputs.read_unsafe(i);
        assert(input_bytes.len() == fuzz_::FUZZ_INPUT_SIZE);
        fuzz::Input input = fuzz::Input::init_(input_bytes, dummy_limits);

        compiler_barrier();
        __atomic_store_n(&FUZZ_INPUT, input_bytes.ptr(), __ATOMIC_RELEASE);
        compiler_barrier();

        params.make_input(params.usr_ctx, &input);
        params.target(params.usr_ctx);

        compiler_barrier();
        __atomic_store_n(&FUZZ_INPUT, nullptr, __ATOMIC_RELEASE);
        compiler_barrier();
    }

    set_timeout_heartbeat();
}

FN_ATTR static void on_exit(Backtrace *_Nullable err_bt, Env const env,
                            State *state, Xoshiro256 *rand) {
    // Don't save crashing input past this point since a crash after this point
    // is not related to the fuzz target.
    //
    // Setting this to nullptr signals the panic_handler to not save the input.
    __atomic_store_n(&FUZZ_INPUT, nullptr, __ATOMIC_RELEASE);

    deinit_heartbeat_timeout(err_bt);

    assert_with_trace(fuzz_::WriteStatsStatus::Ok ==
                          fuzz_::write_stats(err_bt, env.fuzz_path.as_slice(),
                                             &state->stats,
                                             state->persisted.n_resets,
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

struct RunTargetResult {
    u64 n_read;
    u64 hash;
    u64 time_ns;
    bool discovery;
};

FN_ATTR static RunTargetResult
run_target(fuzz::Params params, u64 global_time_limit_ns, State *state) {
    assert(state != nullptr);

    set_timeout_heartbeat();

    fuzz::Input input = fuzz::Input::init_(
        state->persisted.fuzz_input.as_const(), state->fuzz_input_limits);

    u64 const time_start_ns = state->timer.elapsed();
    Timer timer = Timer::init(state->timer.info());
    params.make_input(params.usr_ctx, &input);
    u64 const make_input_time_ns = timer.lap();

    enable_coverage();
    params.target(params.usr_ctx);
    disable_coverage();

    u64 const target_time_ns = timer.lap();

    fuzz_::CoverageResult const cov_res = process_coverage();
    u64 const process_coverage_time_ns = timer.lap();
    u64 const time_ns = sub_unsafe_u64(state->timer.elapsed(), time_start_ns);

    u64 const n_read = input.n_read_();
    assert(n_read > 0);

    state->stats.num_iters = add_unsafe_u64(state->stats.num_iters, 1);
    state->stats.max_knob_depth = max_u64(state->stats.max_knob_depth, n_read);
    state->stats.make_input_ns =
        add_unsafe_u64(state->stats.make_input_ns, make_input_time_ns);
    state->stats.target_ns =
        add_unsafe_u64(state->stats.target_ns, target_time_ns);
    state->stats.process_coverage_ns = add_unsafe_u64(
        state->stats.process_coverage_ns, process_coverage_time_ns);

    u64 const hash = murmur2_64::hash_u64_with_seed(n_read, cov_res.hash);

    u64 const elapsed_ns = state->timer.elapsed();
    if (elapsed_ns > global_time_limit_ns &&
        sub_unsafe_u64(elapsed_ns, global_time_limit_ns) > global_time_limit_ns)
        [[unlikely]] {
        io::eprint_lossy(
            "Fuzz target overshot the time limit by too much time. "
            "It should be designed so it runs faster.\n");
        panic();
    }

    set_timeout_heartbeat();
    return RunTargetResult{
        .n_read = n_read,
        .hash = hash,
        .time_ns = time_ns,
        .discovery = cov_res.discovery,
    };
}

FN_ATTR static void backtrack(Backtrace *_Nullable err_bt, fuzz::Params params,
                              State *state, u64 time_limit_nanos) {
    u32 const current_level = state->persisted.current_level;
    if (current_level == 0) {
        return;
    }

    for (u32 j = current_level; j > 0; j--) {
        u32 const parent = sub_unsafe_u32(j, 1);

        SliceMut<fuzz_::KnobGroup> parent_groups;
        assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                              state->persisted.knob_groups.get_mut(
                                  err_bt, parent, &parent_groups),
                          err_bt);

        u8 const group_idx =
            state->persisted.current_knob_group.read_unsafe(parent);
        assert_dev(group_idx < parent_groups.len());
        fuzz_::KnobGroup *group = parent_groups.offset_mut_unsafe(group_idx);

        u8 const current_val = state->persisted.fuzz_input.read_unsafe(parent);
        u256 const current_val_bit = u256{1} << current_val;
        assert((group->values_bitset & current_val_bit) != 0);

        u256 bitset = group->values_bitset & ~current_val_bit;
        while (bitset > 0) {
            u8 const v = i32_to_u8_unsafe(__builtin_ctzg(bitset));
            assert(v < U8_MAX);
            u256 const bit = u256{1} << v;
            bitset &= bitset - u256{1};

            state->persisted.fuzz_input.write_unsafe(parent, v);
            RunTargetResult const result =
                run_target(params, time_limit_nanos, state);
            state->stats.backtracking_iters =
                add_unsafe_u64(state->stats.backtracking_iters, 1);
            state->stats.backtracking_ns =
                add_unsafe_u64(state->stats.backtracking_ns, result.time_ns);
            // A bit in backtrack_discovery_bitset makes the exploration path
            // descend to parent + 1, so only record it if an additional knob
            // was actually consumed. Whether the target reads knob parent + 1
            // depends only on knobs 0..parent, so this remains true when the
            // deeper suffix is replaced during exploration.
            if (result.discovery && result.n_read > add_unsafe_u32(parent, 1)) {
                group->backtrack_discovery_bitset |= bit;
            }
        }
        state->persisted.fuzz_input.write_unsafe(parent, current_val);
    }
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

    State state = load_state(&err_bt, env, &rand);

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
    // We don't set it before since any potential crashing isn't related to the
    // input before this point.
    assert(state.persisted.fuzz_input.len() == fuzz_::FUZZ_INPUT_SIZE);
    compiler_barrier();
    __atomic_store_n(&FUZZ_INPUT, state.persisted.fuzz_input.as_const().ptr(),
                     __ATOMIC_RELEASE);
    compiler_barrier();

    // Reset the timer since the budget only applies to new fuzz runs.
    state.timer.lap();
    // Main loop
    while (state.timer.elapsed() < env.time_limit_nanos) {
        // This is a state machine. We go back to the start of the loop to
        // re-enter and we chose a branch to execute.

        assert(state.persisted.current_level < fuzz_::FUZZ_INPUT_SIZE);
        assert(state.persisted.knob_groups.len() ==
                   state.persisted.current_level ||
               state.persisted.knob_groups.len() ==
                   add_unsafe_u32(state.persisted.current_level, 1));

        if (state.persisted.knob_groups.len() ==
            state.persisted.current_level) {
            // Do grouping

            assert(state.persisted.discovery_bitset == 0);

            state.kg_builder.reset();

            // do a zero run to discover the limit
            state.persisted.fuzz_input.write_unsafe(
                state.persisted.current_level, 0);
            RunTargetResult const zero_run_result =
                run_target(params, env.time_limit_nanos, &state);
            state.stats.grouping_iters =
                add_unsafe_u64(state.stats.grouping_iters, 1);
            state.stats.grouping_ns = add_unsafe_u64(state.stats.grouping_ns,
                                                     zero_run_result.time_ns);
            assert(zero_run_result.n_read > state.persisted.current_level);

            // handle
            assert_with_trace(
                fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                    state.kg_builder.add(&err_bt, zero_run_result.hash, 0),
                &err_bt);
            if (zero_run_result.discovery) {
                state.persisted.discovery_bitset |= u256{1};
            }

            u8 const limit = state.fuzz_input_limits.read_unsafe(
                state.persisted.current_level);

            // Run the rest of the range.
            for (u8 i = 1; i < limit; i++) {
                state.persisted.fuzz_input.write_unsafe(
                    state.persisted.current_level, i);
                RunTargetResult const run_result =
                    run_target(params, env.time_limit_nanos, &state);
                state.stats.grouping_iters =
                    add_unsafe_u64(state.stats.grouping_iters, 1);
                state.stats.grouping_ns =
                    add_unsafe_u64(state.stats.grouping_ns, run_result.time_ns);
                assert(run_result.n_read > state.persisted.current_level);

                // handle
                assert_with_trace(
                    fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                        state.kg_builder.add(&err_bt, run_result.hash, i),
                    &err_bt);
                if (run_result.discovery) {
                    u256 const bit = u256{1} << i;
                    state.persisted.discovery_bitset |= bit;
                }
            }

            // Failing this likely means the fuzz target is creating too many
            // knob groups. It should probably be fixed to reduce input
            // explosion or maybe the knob group capacity should be raised, or
            // maybe there is some other bug.
            assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                                  state.persisted.knob_groups.push(
                                      &err_bt, state.kg_builder.groups()),
                              &err_bt);

            state.persisted.current_knob_group.write_unsafe(
                state.persisted.current_level, 0);

            continue;
        } else {
            // Grouping is already done.
            assert(state.persisted.knob_groups.len() ==
                   add_unsafe_u32(state.persisted.current_level, 1));
        }

        if (state.persisted.discovery_bitset > 0) {
            // Backtrack

            u256 bitset = state.persisted.discovery_bitset;

            while (bitset > 0 && state.timer.elapsed() < env.time_limit_nanos) {
                // Read value
                // safe since we know the highest bit of the u256 can't be set.
                // We know whis because value < U8_MAX always.
                // limit <= U8_MAX so value < U8_MAX.
                u8 const val = i32_to_u8_unsafe(__builtin_ctzg(bitset));
                assert(val < U8_MAX);

                // Clear the bit
                bitset &= bitset - u256{1};

                // Prep the input and do backtracking
                state.persisted.fuzz_input.write_unsafe(
                    state.persisted.current_level, val);
                backtrack(&err_bt, params, &state, env.time_limit_nanos);
            }

            state.persisted.discovery_bitset = bitset;

            continue;
        }

        // Explore
        assert(state.persisted.knob_groups.len() ==
               add_unsafe_u32(state.persisted.current_level, 1));

        SliceMut<fuzz_::KnobGroup> knob_groups;
        assert_with_trace(
            fuzz_::KnobGroups::GetMutStatus::Ok ==
                state.persisted.knob_groups.get_mut(
                    &err_bt, state.persisted.current_level, &knob_groups),
            &err_bt);

        u8 const current_knob_group_idx =
            state.persisted.current_knob_group.read_unsafe(
                state.persisted.current_level);
        assert(current_knob_group_idx < knob_groups.len());
        fuzz_::KnobGroup *current_knob_group =
            knob_groups.offset_mut_unsafe(current_knob_group_idx);

        if (current_knob_group->backtrack_discovery_bitset > 0) {
            // Explore value from bitset

            u256 *bitset = &current_knob_group->backtrack_discovery_bitset;

            // Read value
            // safe since we know the highest bit of the u256 can't be set.
            // We know whis because value < U8_MAX always.
            // limit <= U8_MAX so value < U8_MAX.
            u8 const val = i32_to_u8_unsafe(__builtin_ctzg(*bitset));
            assert(val < U8_MAX);

            // Clear the bit
            *bitset &= *bitset - u256{1};

            state.persisted.fuzz_input.write_unsafe(
                state.persisted.current_level, val);

            u32 const new_level =
                add_unsafe_u32(state.persisted.current_level, 1);
            // If this is the case then the bitset shouldn't have contained a
            // set bit, these bits are only set when doing backtracking, we
            // couldn't have backtracked to the last level since there are no
            // levels beyond that.
            assert(new_level < fuzz_::FUZZ_INPUT_SIZE);
            state.persisted.current_level = new_level;

            continue;
        }

        {
            // Do a run with a random value from current group.

            assert(current_knob_group->values_bitset > 0);

            u256 const values_bitset = current_knob_group->values_bitset;
            u32 const num_set_bits = (u32)__builtin_popcountg(values_bitset);
            assert(num_set_bits > 0);
            u32 const n = (u32)rand_mulshift_mod_u64(rand.next(), num_set_bits);

            u256 bits = values_bitset;
            for (u32 k = 0; k < n; k++) {
                bits &= bits - u256{1};
            }
            assert(bits > 0);
            u8 const value = i32_to_u8_unsafe(__builtin_ctzg(bits));
            assert(value < U8_MAX);

            state.persisted.fuzz_input.write_unsafe(
                state.persisted.current_level, value);

            RunTargetResult const run_result =
                run_target(params, env.time_limit_nanos, &state);
            state.stats.exploration_iters =
                add_unsafe_u64(state.stats.exploration_iters, 1);
            state.stats.exploration_ns =
                add_unsafe_u64(state.stats.exploration_ns, run_result.time_ns);
            assert(run_result.n_read > state.persisted.current_level);

            if (run_result.discovery) {
                backtrack(&err_bt, params, &state, env.time_limit_nanos);
            }

            // Go to the next level if target consumed more
            if (run_result.n_read >
                add_unsafe_u32(state.persisted.current_level, 1)) {
                state.persisted.current_level++;
                continue;
            }
        }

        // Safe since we can't have more knob groups than the number of
        // knob values. And knob values are always < U8_MAX.
        u8 const next_knob_group_idx = add_unsafe_u8(current_knob_group_idx, 1);

        assert_dev(next_knob_group_idx <= knob_groups.len());
        if (next_knob_group_idx < knob_groups.len()) {
            // Move to next group
            state.persisted.current_knob_group.write_unsafe(
                state.persisted.current_level, next_knob_group_idx);
            continue;
        }

        // We processed all knob groups on the current level. Unwind to
        // the first ancestor with pending backtrack discoveries or more
        // groups to explore.
        while (true) {
            if (state.persisted.current_level == 0) {
                // Randomize input to start a fresh run.
                rand.fill(state.persisted.fuzz_input);
                state.persisted.current_knob_group.memset(0);
                assert(state.persisted.discovery_bitset == 0);
                state.persisted.n_resets =
                    add_unsafe_u64(state.persisted.n_resets, 1);
                state.persisted.current_level = 0;
                state.persisted.knob_groups.reset();
                break;
            }

            // Pop the exhausted level.
            assert_with_trace(fuzz_::KnobGroups::PopStatus::Ok ==
                                  state.persisted.knob_groups.pop(&err_bt),
                              &err_bt);
            state.persisted.current_knob_group.write_unsafe(
                state.persisted.current_level, 0);
            state.persisted.current_level =
                sub_unsafe_u32(state.persisted.current_level, 1);

            assert_with_trace(
                fuzz_::KnobGroups::GetMutStatus::Ok ==
                    state.persisted.knob_groups.get_mut(
                        &err_bt, state.persisted.current_level, &knob_groups),
                &err_bt);

            u8 const parent_knob_group_idx =
                state.persisted.current_knob_group.read_unsafe(
                    state.persisted.current_level);
            assert_dev(parent_knob_group_idx < knob_groups.len());
            fuzz_::KnobGroup const *parent_knob_group =
                knob_groups.offset_unsafe(parent_knob_group_idx);

            if (parent_knob_group->backtrack_discovery_bitset > 0) {
                // Stay on this group so its backtrack discoveries are
                // explored before moving to the next group.
                break;
            }

            u8 const next_parent_knob_group_idx =
                add_unsafe_u8(parent_knob_group_idx, 1);
            assert_dev(knob_groups.len() >= next_parent_knob_group_idx);
            if (next_parent_knob_group_idx < knob_groups.len()) {
                state.persisted.current_knob_group.write_unsafe(
                    state.persisted.current_level, next_parent_knob_group_idx);
                break;
            }
            // Parent level is also exhausted, continue unwinding.
        }
    }

    on_exit(&err_bt, env, &state, &rand);
}

[[noreturn]] void fuzz::entry(fuzz::Params params) {
    entry_impl(params);
    sys::exit_group(0);
}
