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
// We call each input byte a "knob". We call each index into the input buffer a
// "level". So input[0] is level 0 and input[5] is level 5 and so on.
//
// The engine starts at level 0 and works its way deeper one level at a time.
// On a fresh state fuzz_input is randomized once. Because Input::next reduces
// knobs modulo their limit, any random byte is acceptable.
//
// To process level k, we run the target with every knob value in [0, limit)
// while keeping the rest of the input fixed. Runs are grouped by their coverage
// hash mixed with n_read, using a List<KnobGroup> and a hash table that maps
// group hashes to group indexes. Values in the same group are considered
// equivalent. Values whose run produced a new global discovery are tracked in
// a temporary discovery bitmap and processed after grouping finishes.
//
// After grouping, the groups of a level are visited in order. For each group a
// random representative value is written to fuzz_input[k] and we descend to
// level k + 1. If the target does not read knob k + 1, there is nothing deeper
// to explore for this group, so we move to the next group. Once all groups of a
// level are exhausted, its groups are deleted and its allocation is rolled
// back before moving back to the parent level and advancing its group.
//
// Backtracking is triggered by discoveries from grouping and normal runs. For
// each discovered value, it walks back to previous levels and, at each level,
// tries the other values in the same group as the currently selected value,
// keeping the rest of the input fixed. It works on temporary copies and does
// not modify persistent state. New discoveries during backtracking still
// update global coverage but are not processed recursively.
//
// When level 0 is exhausted, a fresh pass starts with a newly randomized input.
// The time budget is checked before grouping a level and before every
// backtracking run. If it expires during backtracking, the current discovery
// bit is abandoned and cleared before exiting, and the remaining bitmap is
// persisted so resuming does not recompute the level or repeat abandoned work.

module zx;

using namespace zx;
using fuzz_::KNOB_GROUP_SCRATCH_BUDGET;
using fuzz_::KnobGroup;
using fuzz_::LevelPhase;
using fuzz_::MAX_KNOB_GROUPS_PER_LEVEL;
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

// FUZZ_INPUT is non-null only while user callbacks (make_input/target) are
// running. A panic outside those callbacks is an engine failure, so
// save_crashing_input_ ignores it.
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
FN_ATTR static void compiler_barrier() { __asm__ volatile("" ::: "memory"); }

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

FN_ATTR [[noreturn]] static void coverage_guard_fail_() {
    // Disable coverage before panicking so the panic path's instrumented code
    // does not re-enter the coverage callback.
    __atomic_store_n(&ENABLE_COVERAGE, false, __ATOMIC_RELEASE);
    panic();
}

extern "C" FN_ATTR void __sanitizer_cov_trace_pc_guard(u32_c *guard) {
    if (!__atomic_load_n(&ENABLE_COVERAGE, __ATOMIC_ACQUIRE)) {
        return;
    }

    // Do not call instrumented functions (including assert) here while
    // coverage is enabled: their coverage guards would recursively re-enter
    // this callback.
    if (HIT_COUNTERS == nullptr) [[unlikely]] {
        coverage_guard_fail_();
    }

    u64 const idx = *guard;
    if (idx == 0 || idx >= NUM_GUARDS) [[unlikely]] {
        coverage_guard_fail_();
    }

    u32 count;
    bool const overflow =
        __builtin_add_overflow(HIT_COUNTERS[idx], u32{1}, &count);

    // Doing this makes us "skip zero" on the counter. So a counter that has
    // been hit once won't ever be zero again. This mechanism is better than
    // doing `count |= 1` because that makes us waste one bit of information
    // always.
    if (overflow) [[unlikely]] {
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
FN_ATTR static CoverageResult process_coverage() {
    assert(!ENABLE_COVERAGE);

    static constexpr u32_c C31 = 31;
    static constexpr u32_c C1 = 1;

    bool discovery = false;
    u64 hash = 0;

    u64 i = 1;
    for (; i + 16 <= (u64)NUM_GUARDS; i += 16) {
        u32_c hit_mask_c = 0;
        __asm__ volatile("vmovdqu32 (%[hit]), %%zmm0\n\t"
                         "vptestmd %%zmm0, %%zmm0, %%k1\n\t"
                         "kmovd %%k1, %[hit_mask]\n\t"
                         : [hit_mask] "=r"(hit_mask_c)
                         : [hit] "r"(&HIT_COUNTERS[i])
                         : "zmm0", "k1", "memory");
        if (hit_mask_c == 0) {
            continue;
        }
        u32 mask = (u32)hit_mask_c;

        u32_c discovery_mask_c = 0;
        __asm__ volatile(
            "vmovdqu32 (%[hit]), %%zmm0\n\t"
            "vpxord %%zmm6, %%zmm6, %%zmm6\n\t"
            "vptestmd %%zmm0, %%zmm0, %%k1\n\t"
            "vplzcntd %%zmm0, %%zmm1\n\t"
            "vpbroadcastd %[c31], %%zmm2\n\t"
            "vpsubd %%zmm1, %%zmm2, %%zmm1\n\t"
            "vpbroadcastd %[c1], %%zmm2\n\t"
            "vpsllvd %%zmm1, %%zmm2, %%zmm3 %{%%k1%}%{z%}\n\t"
            "vmovdqu32 (%[glob]), %%zmm4\n\t"
            "vpandd %%zmm4, %%zmm3, %%zmm5\n\t"
            "vptestmd %%zmm5, %%zmm5, %%k2\n\t"
            "vpord %%zmm4, %%zmm3, %%zmm4\n\t"
            "vmovdqu32 %%zmm4, (%[glob])\n\t"
            "vmovdqu32 %%zmm6, (%[hit])\n\t"
            "kmovd %%k2, %[discovery_mask]\n\t"
            : [discovery_mask] "=r"(discovery_mask_c)
            : [hit] "r"(&HIT_COUNTERS[i]), [glob] "r"(&GLOBAL_HIT_COUNTERS[i]),
              [c31] "m"(C31), [c1] "m"(C1)
            : "zmm0", "zmm1", "zmm2", "zmm3", "zmm4", "zmm5", "zmm6", "k1",
              "k2", "memory");

        discovery |= (discovery_mask_c != 0);
        while (mask != 0) {
            u32 const pos = ctz_u32(mask);
            mask &= mask - 1;
            u64 const idx = i + pos;
            hash = murmur2_64::hash_u64_with_seed(idx, hash);
        }
    }

    for (; i < (u64)NUM_GUARDS; i++) {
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
    // Input knobs and current_knob_group are indexed by level and have
    // MAX_KNOB_LEVELS entries. The selected knob value for level k lives in
    // fuzz_input[k].
    SliceMut<u8> fuzz_input;
    // Current group index within each level's group range, in [0, 254].
    SliceMut<u8> current_knob_group;
    // Current level index, in [0, MAX_KNOB_LEVELS]. Depending on level_phase
    // this is either the next level to group or the grouped level whose
    // discovery bitmap is still being processed.
    u32 current_level;
    // Pending discovery values whose backtracking has not been abandoned yet.
    // Only non-zero while level_phase is Backtracking.
    u256 discovery_bitmap;
    LevelPhase level_phase;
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

FN_ATTR static State load_state(Backtrace *_Nullable err_bt, Env const env,
                                Xoshiro256 *rand) {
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

    SliceMut<u32> hit_counters;
    assert_with_trace(AllocStatus::Ok ==
                          alloc.alloc<u32>(err_bt, NUM_GUARDS, &hit_counters),
                      err_bt);
    hit_counters.memset(0);
    SliceMut<u32> global_hit_counters;
    assert_with_trace(AllocStatus::Ok == alloc.alloc<u32>(err_bt, NUM_GUARDS,
                                                          &global_hit_counters),
                      err_bt);
    global_hit_counters.memset(0);
    HIT_COUNTERS = hit_counters.ptr();
    GLOBAL_HIT_COUNTERS = global_hit_counters.ptr();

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
        .current_level = 0,
        .global_hit_counters = Slice<u32>::init_dangling(),
        .discovery_bitmap = 0,
        .level_phase = fuzz_::LevelPhase::Grouping,
    };
    fuzz_::LoadStateStatus const load_status = fuzz_::load_state(
        err_bt, &alloc, state_path, knob_group_levels, &deserialized);
    u32 current_level = 0;
    u256 discovery_bitmap = 0;
    fuzz_::LevelPhase level_phase = fuzz_::LevelPhase::Grouping;
    switch (load_status) {
    case fuzz_::LoadStateStatus::Ok: {
        fuzz_input.memcpy_from_unsafe(deserialized.fuzz_input);
        current_knob_group.memcpy_from_unsafe(deserialized.current_knob_group);
        current_level = deserialized.current_level;
        discovery_bitmap = deserialized.discovery_bitmap;
        level_phase = deserialized.level_phase;
        u64 const n_global =
            min_u64(deserialized.global_hit_counters.len(), (u64)NUM_GUARDS);
        if (n_global > 0) {
            global_hit_counters.slice_unsafe(0, n_global)
                .memcpy_from_unsafe(
                    deserialized.global_hit_counters.slice_unsafe(0, n_global));
        }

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
        rand->fill(fuzz_input);
        current_knob_group.memset(0);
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
        .current_level = current_level,
        .discovery_bitmap = discovery_bitmap,
        .level_phase = level_phase,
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
        fuzz::Input input = fuzz::Input::init_(input_bytes, dummy_limits);
        compiler_barrier();
        __atomic_store_n(&FUZZ_INPUT, input_bytes.ptr(), __ATOMIC_RELEASE);
        compiler_barrier();
        params.make_input(params.usr_ctx, &input);
        compiler_barrier();
        __atomic_store_n(&FUZZ_INPUT, nullptr, __ATOMIC_RELEASE);
        compiler_barrier();
        __atomic_store_n(&FUZZ_INPUT, input_bytes.ptr(), __ATOMIC_RELEASE);
        compiler_barrier();
        params.target(params.usr_ctx);
        compiler_barrier();
        __atomic_store_n(&FUZZ_INPUT, nullptr, __ATOMIC_RELEASE);
        compiler_barrier();
    }
}

enum class FuzzPhase : u8_c {
    Exploration = 0,
    Grouping,
    Backtracking,
};

struct RunResult {
    CoverageResult coverage;
    u64 n_read;
};

FN_ATTR static RunResult run_target(fuzz::Params params, Slice<u8> fuzz_input,
                                    SliceMut<u8> limits,
                                    Timer const *global_timer,
                                    u64 time_limit_nanos,
                                    TimeInfo const *time_info,
                                    fuzz_::Stats *stats, FuzzPhase phase) {
    assert(fuzz_input.len() == fuzz_::FUZZ_INPUT_SIZE);
    assert(limits.len() == fuzz_::FUZZ_INPUT_SIZE);

    __atomic_store_n(&TIMEOUT_HEARTBEAT, true, __ATOMIC_RELEASE);

    Timer lap_timer = Timer::init(*time_info);
    fuzz::Input input = fuzz::Input::init_(fuzz_input, limits);

    compiler_barrier();
    __atomic_store_n(&FUZZ_INPUT, fuzz_input.ptr(), __ATOMIC_RELEASE);
    compiler_barrier();
    params.make_input(params.usr_ctx, &input);
    compiler_barrier();
    __atomic_store_n(&FUZZ_INPUT, nullptr, __ATOMIC_RELEASE);
    compiler_barrier();
    u64 const make_input_ns = lap_timer.lap();
    stats->make_input_ns =
        saturating_add_u64(stats->make_input_ns, make_input_ns);

    compiler_barrier();
    __atomic_store_n(&ENABLE_COVERAGE, true, __ATOMIC_RELEASE);
    compiler_barrier();
    __atomic_store_n(&FUZZ_INPUT, fuzz_input.ptr(), __ATOMIC_RELEASE);
    compiler_barrier();
    params.target(params.usr_ctx);
    compiler_barrier();
    __atomic_store_n(&FUZZ_INPUT, nullptr, __ATOMIC_RELEASE);
    compiler_barrier();
    __atomic_store_n(&ENABLE_COVERAGE, false, __ATOMIC_RELEASE);
    compiler_barrier();

    u64 const elapsed_ns = global_timer->elapsed();
    if (elapsed_ns > time_limit_nanos &&
        sub_unsafe_u64(elapsed_ns, time_limit_nanos) > time_limit_nanos)
        [[unlikely]] {
        io::eprint_lossy(
            "Fuzz target overshot the time limit by too much time. "
            "It should be designed so it runs faster.\n");
        panic();
    }

    u64 const target_ns = lap_timer.lap();
    stats->target_ns = saturating_add_u64(stats->target_ns, target_ns);

    CoverageResult const coverage = process_coverage();
    u64 const coverage_ns = lap_timer.lap();
    stats->process_coverage_ns =
        saturating_add_u64(stats->process_coverage_ns, coverage_ns);

    u64 const total_ns =
        add_unsafe_u64(add_unsafe_u64(make_input_ns, target_ns), coverage_ns);
    switch (phase) {
    case FuzzPhase::Exploration: {
        stats->exploration_ns =
            saturating_add_u64(stats->exploration_ns, total_ns);
        stats->exploration_iters =
            saturating_add_u64(stats->exploration_iters, 1);
        break;
    }
    case FuzzPhase::Grouping: {
        stats->grouping_ns = saturating_add_u64(stats->grouping_ns, total_ns);
        stats->grouping_iters = saturating_add_u64(stats->grouping_iters, 1);
        break;
    }
    case FuzzPhase::Backtracking: {
        stats->backtracking_ns =
            saturating_add_u64(stats->backtracking_ns, total_ns);
        stats->backtracking_iters =
            saturating_add_u64(stats->backtracking_iters, 1);
        break;
    }
    default: {
        panic();
    }
    }

    u64 const n_read = input.n_read_();
    stats->num_iters = saturating_add_u64(stats->num_iters, 1);
    stats->max_knob_depth = max_u64(stats->max_knob_depth, n_read);

    return RunResult{
        .coverage = coverage,
        .n_read = n_read,
    };
}

struct GroupMapEntry {
    u64 hash;
    u32 group_index;
};

FN_ATTR static bool group_map_eq_(void const *ctx, GroupMapEntry const *a,
                                  GroupMapEntry const *b) {
    (void)ctx;
    return a->hash == b->hash;
}

using GroupHashtable = Hashtable<GroupMapEntry, void const *, group_map_eq_>;

struct GroupingResult {
    bool reachable;
    u256 discovery_bitmap;
};

FN_ATTR static void add_group_for_run_(List<KnobGroup> *groups,
                                       GroupHashtable *table, u32 value,
                                       RunResult const *result,
                                       u256 *discovery_bitmap) {
    u64 const group_hash =
        murmur2_64::hash_u64_with_seed(result->n_read, result->coverage.hash);
    GroupMapEntry const probe = {
        .hash = group_hash,
        .group_index = (u32)groups->n_written(),
    };
    GroupMapEntry const *found = nullptr;
    HashtableGetOrInsertStatus const status =
        table->get_or_insert(group_hash, &probe, nullptr, &found);
    u256 const bit = u256{1} << value;
    switch (status) {
    case HashtableGetOrInsertStatus::CreatedNewEntry: {
        KnobGroup const group = {
            .hash = group_hash,
            .values_bitset = bit,
        };
        assert(ListPushStatus::Ok == groups->push(nullptr, group));
        break;
    }
    case HashtableGetOrInsertStatus::FoundExistingEntry: {
        assert(found != nullptr);
        u32 const idx = found->group_index;
        assert(idx < groups->n_written());
        KnobGroup group = groups->slice().read_unsafe(idx);
        group.values_bitset |= bit;
        groups->slice().write_unsafe(idx, group);
        break;
    }
    case HashtableGetOrInsertStatus::OutOfCapacity:
    case HashtableGetOrInsertStatus::Nullptr: {
        panic();
    }
    default: {
        panic();
    }
    }

    if (result->coverage.discovery) {
        *discovery_bitmap |= bit;
    }
}

FN_ATTR static GroupingResult group_level(fuzz::Params params, State *state,
                                          u32 level, u64 time_limit_nanos,
                                          TimeInfo const *time_info,
                                          fuzz_::Stats *stats) {
    assert(level < MAX_KNOB_LEVELS);
    assert(state->knob_groups.by_level.read_unsafe(level).len() == 0);

    // Run value 0 first to discover the limit for this level.
    state->fuzz_input.write_unsafe(level, 0);
    RunResult first = run_target(
        params, state->fuzz_input.as_const(), state->fuzz_input_limits,
        &state->timer, time_limit_nanos, time_info, stats,
        FuzzPhase::Grouping);
    if (first.n_read <= (u64)level) [[unlikely]] {
        return GroupingResult{
            .reachable = false,
            .discovery_bitmap = u256{0},
        };
    }

    u8 const limit = state->fuzz_input_limits.read_unsafe(level);
    assert(limit > 0);

    Alloc *scratch = &state->knob_group_scratch_alloc;
    scratch->reset();

    SliceMut<KnobGroup> list_mem;
    assert(AllocStatus::Ok ==
           scratch->alloc<KnobGroup>(nullptr, MAX_KNOB_GROUPS_PER_LEVEL,
                                     &list_mem));
    List<KnobGroup> groups = List<KnobGroup>::init(list_mem);

    GroupHashtable table;
    assert(HashtableInitStatus::Ok ==
           GroupHashtable::init(nullptr, scratch,
                                (u32)MAX_KNOB_GROUPS_PER_LEVEL, &table));

    u256 discovery_bitmap = 0;
    add_group_for_run_(&groups, &table, 0, &first, &discovery_bitmap);

    for (u32 v = 1; v < (u32)limit; v++) {
        state->fuzz_input.write_unsafe(level, (u8)v);
        RunResult result = run_target(
            params, state->fuzz_input.as_const(), state->fuzz_input_limits,
            &state->timer, time_limit_nanos, time_info, stats,
            FuzzPhase::Grouping);
        add_group_for_run_(&groups, &table, v, &result, &discovery_bitmap);
    }

    u32 const n_groups = (u32)groups.n_written();
    assert(n_groups > 0);

    state->knob_groups.level_alloc_offsets.write_unsafe(level,
                                                        state->alloc.offset());
    SliceMut<KnobGroup> stored;
    assert(AllocStatus::Ok ==
           state->alloc.alloc<KnobGroup>(nullptr, n_groups, &stored));
    stored.memcpy_from_unsafe(groups.written());
    state->knob_groups.by_level.write_unsafe(level, stored);

    scratch->reset();

    return GroupingResult{
        .reachable = true,
        .discovery_bitmap = discovery_bitmap,
    };
}

enum class [[nodiscard]] BacktrackStatus : u8_c {
    Completed = 0,
    TimedOut,
};

FN_ATTR static BacktrackStatus
backtrack(fuzz::Params params, State const *state, u32 current_level,
          u8 discovered_val, u64 time_limit_nanos, TimeInfo const *time_info,
          fuzz_::Stats *stats) {
    if (current_level == 0) {
        return BacktrackStatus::Completed;
    }

    u8 temp_input[fuzz_::FUZZ_INPUT_SIZE];
    u8 temp_limits[fuzz_::FUZZ_INPUT_SIZE];
    __builtin_memset(temp_limits, 0, sizeof(temp_limits));

    SliceMut<u8> const temp_input_mut =
        SliceMut<u8>::init_unsafe(temp_input, sizeof(temp_input));
    temp_input_mut.memcpy_from_unsafe(state->fuzz_input.as_const());
    temp_input_mut.write_unsafe(current_level, discovered_val);
    SliceMut<u8> const temp_limits_mut =
        SliceMut<u8>::init_unsafe(temp_limits, sizeof(temp_limits));

    for (u32 j = current_level; j > 0; j--) {
        u32 const parent = sub_unsafe_u32(j, 1);
        SliceMut<KnobGroup> const parent_groups =
            state->knob_groups.by_level.read_unsafe(parent);
        assert(parent_groups.len() > 0);
        u32 const group_idx = state->current_knob_group.read_unsafe(parent);
        assert(group_idx < parent_groups.len());
        KnobGroup const group = parent_groups.read_unsafe(group_idx);

        u8 const current_val = temp_input[parent];
        assert((group.values_bitset & (u256{1} << current_val)) != 0);

        for (u64 v = 0; v < MAX_KNOB_GROUPS_PER_LEVEL; v++) {
            if (v == current_val) {
                continue;
            }
            if ((group.values_bitset & (u256{1} << v)) == 0) {
                continue;
            }
            if (state->timer.elapsed() >= time_limit_nanos) [[unlikely]] {
                return BacktrackStatus::TimedOut;
            }
            temp_input[parent] = (u8)v;
            run_target(params, temp_input_mut.as_const(), temp_limits_mut,
                       &state->timer, time_limit_nanos, time_info, stats,
                       FuzzPhase::Backtracking);
            temp_input[parent] = current_val;
        }
    }
    return BacktrackStatus::Completed;
}

// Processes pending discovery bits. Returns true if the time budget expired
// with work still pending, in which case the current bit has been abandoned and
// cleared so the saved state resumes with the next pending bit.
FN_ATTR static bool process_discovery_bitmap(fuzz::Params params, State *state,
                                             u32 current_level,
                                             u64 time_limit_nanos,
                                             TimeInfo const *time_info,
                                             fuzz_::Stats *stats) {
    for (u64 v = 0; v < MAX_KNOB_GROUPS_PER_LEVEL; v++) {
        u256 const bit = u256{1} << v;
        if ((state->discovery_bitmap & bit) == 0) {
            continue;
        }
        if (state->timer.elapsed() >= time_limit_nanos) [[unlikely]] {
            return true;
        }
        BacktrackStatus const status =
            backtrack(params, state, current_level, (u8)v, time_limit_nanos,
                      time_info, stats);
        // Dropping the remainder of a timed-out bit is intentional: keeping a
        // partial backtrack cursor would need more persisted state, and these
        // sibling probes are only a heuristic. Clearing the bit guarantees
        // forward progress across time-budget exits.
        state->discovery_bitmap &= ~bit;
        if (state->discovery_bitmap != 0) {
            if (status != BacktrackStatus::Completed ||
                state->timer.elapsed() >= time_limit_nanos) [[unlikely]] {
                return true;
            }
        }
    }
    return false;
}

FN_ATTR static u8 pick_random_value_(KnobGroup const *group, Xoshiro256 *rand) {
    u8 values[MAX_KNOB_GROUPS_PER_LEVEL];
    u64 n_values = 0;
    for (u64 v = 0; v < MAX_KNOB_GROUPS_PER_LEVEL; v++) {
        if ((group->values_bitset & (u256{1} << v)) != 0) {
            values[n_values] = (u8)v;
            n_values = add_unsafe_u64(n_values, 1);
        }
    }
    assert(n_values > 0);
    return values[rand_mulshift_mod_u64(rand->next(), n_values)];
}

FN_ATTR static void cleanup_level(State *state, u32 level) {
    u64 const offset =
        state->knob_groups.level_alloc_offsets.read_unsafe(level);
    assert(offset > 0);
    assert(AllocResizeStatus::Ok == state->alloc.resize(nullptr, offset));
    state->knob_groups.by_level.write_unsafe(
        level, SliceMut<KnobGroup>::init_dangling());
    state->knob_groups.level_alloc_offsets.write_unsafe(level, 0);
    state->current_knob_group.write_unsafe(level, 0);
}

FN_ATTR static void start_fresh_pass(State *state, Xoshiro256 *rand) {
    rand->fill(state->fuzz_input);
    state->fuzz_input_limits.memset(0);
    state->current_knob_group.memset(0);
    state->current_level = 0;
    state->discovery_bitmap = 0;
    state->level_phase = LevelPhase::Grouping;
}

FN_ATTR static void advance_parent_or_restart(State *state, i32 level,
                                              Xoshiro256 *rand) {
    while (level >= 0) {
        u32 const l = (u32)level;
        SliceMut<KnobGroup> const groups =
            state->knob_groups.by_level.read_unsafe(l);
        assert(groups.len() > 0);
        u32 const current = state->current_knob_group.read_unsafe(l);
        u32 const next = add_unsafe_u32(current, 1);
        if (next < (u32)groups.len()) {
            state->current_knob_group.write_unsafe(l, (u8)next);
            KnobGroup const group = groups.read_unsafe(next);
            state->fuzz_input.write_unsafe(l, pick_random_value_(&group, rand));
            state->current_level = l + 1;
            return;
        }
        cleanup_level(state, l);
        if (l == 0) {
            start_fresh_pass(state, rand);
            return;
        }
        level = (i32)sub_unsafe_u32(l, 1);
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
        .current_level = state->current_level,
        .groups_by_level = state->knob_groups.by_level.as_const(),
        .global_hit_counters =
            Slice<u32>::init_unsafe(GLOBAL_HIT_COUNTERS, (u64)NUM_GUARDS),
        .discovery_bitmap = state->discovery_bitmap,
        .level_phase = state->level_phase,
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
    State state = load_state(&err_bt, env, &rand);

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

    assert(state.fuzz_input.len() == fuzz_::FUZZ_INPUT_SIZE);

    fuzz_::Stats stats;
    __builtin_memset(&stats, 0, sizeof(stats));

    TimeInfo const time_info = state.timer.info();

    // Reset the timer since the budget only applies to new fuzz runs.
    state.timer.lap();

    while (true) {
        if (state.timer.elapsed() >= env.time_limit_nanos) {
            break;
        }

        u32 const level = state.current_level;
        assert(level < MAX_KNOB_LEVELS);

        if (state.level_phase == fuzz_::LevelPhase::Grouping) {
            assert(state.discovery_bitmap == 0);
            assert(state.knob_groups.by_level.read_unsafe(level).len() == 0);

            GroupingResult const grouping =
                group_level(params, &state, level, env.time_limit_nanos,
                            &time_info, &stats);

            if (!grouping.reachable) [[unlikely]] {
                if (level == 0) {
                    panic();
                }
                advance_parent_or_restart(&state, (i32)level - 1, &rand);
                continue;
            }

            state.discovery_bitmap = grouping.discovery_bitmap;
            state.level_phase = fuzz_::LevelPhase::Backtracking;
        } else {
            assert(state.level_phase == fuzz_::LevelPhase::Backtracking);
            assert(state.knob_groups.by_level.read_unsafe(level).len() > 0);
        }

        bool const time_exceeded = process_discovery_bitmap(
            params, &state, level, env.time_limit_nanos, &time_info, &stats);
        if (time_exceeded) [[unlikely]] {
            break;
        }

        assert(state.discovery_bitmap == 0);
        state.level_phase = fuzz_::LevelPhase::Grouping;

        if (level + 1 < MAX_KNOB_LEVELS) {
            SliceMut<KnobGroup> const groups =
                state.knob_groups.by_level.read_unsafe(level);
            assert(groups.len() > 0);
            state.current_knob_group.write_unsafe(level, 0);
            KnobGroup const group = groups.read_unsafe(0);
            state.fuzz_input.write_unsafe(level,
                                          pick_random_value_(&group, &rand));
            state.current_level = add_unsafe_u32(level, 1);
        } else {
            cleanup_level(&state, level);
            if (level == 0) {
                start_fresh_pass(&state, &rand);
            } else {
                advance_parent_or_restart(&state, (i32)level - 1, &rand);
            }
        }
    }

    on_exit(env, &state, &stats, &rand);
}

[[noreturn]] void fuzz::entry(fuzz::Params params) {
    entry_impl(params);
    sys::exit_group(0);
}
