module zx;

namespace zx {

u64 *FUZZ_INPUT_ = nullptr;
u64 FUZZ_INPUT_LEN_ = 0;
u64 FUZZ_INPUT_CONSUMED_ = 0;
char const *FUZZ_PATH_ = nullptr;

// config {
static constexpr u64 FUZZ_INPUT_CAP = u64{1} << 12;
static constexpr u64 FUZZ_MUTATION_MAP_CAP_ = u64{1} << 12;
// Full-input snapshots that can be restored when the current branch stalls.
static constexpr u64 FUZZ_N_SNAPSHOTS_ = 16;
static constexpr u64 FUZZ_SNAPSHOT_U64_CAP_ =
    FUZZ_N_SNAPSHOTS_ * FUZZ_INPUT_CAP;
static constexpr u64 FUZZ_N_MUTATIONS_ = 32;
static constexpr u64 FUZZ_MAGIC_[] = {U64_MAX, 0};
static constexpr u64 FUZZ_N_MAGIC_ =
    sizeof(FUZZ_MAGIC_) / sizeof(FUZZ_MAGIC_[0]);
static constexpr u64 FUZZ_STALL_NANOS =
    u64{1} * 1000__wbu * 1000__wbu * 1000__wbu;
static constexpr u64 FUZZ_TIME_LIMIT_NANOS =
    u64{20} * 1000__wbu * 1000__wbu * 1000__wbu;
// } config

static u32 *FUZZ_SAN_COV_ = nullptr;
static u64 FUZZ_SAN_COV_LEN_ = 0;

extern "C" void __sanitizer_cov_trace_pc_guard_init(u32_c *start, u32_c *stop) {
    assert(start != nullptr);
    assert(stop != nullptr);

    static_assert(sizeof(void *) == sizeof(u64));

    u64 const start_addr = (u64)start;
    u64 const stop_addr = (u64)stop;

    assert(stop_addr >= start_addr);

    u64 const n_bytes = sub_unsafe_u64(stop_addr, start_addr);

    assert(n_bytes % sizeof(u32) == 0);
    u64 const n_slots = div_unsafe_u64(n_bytes, sizeof(u32));

    assert(FUZZ_SAN_COV_ == nullptr);
    assert(FUZZ_SAN_COV_LEN_ == 0);

    FUZZ_SAN_COV_ = (u32 *)start;
    FUZZ_SAN_COV_LEN_ = n_slots;
}

extern "C" __attribute__((no_builtin, no_sanitize("coverage"))) void
__sanitizer_cov_trace_pc_guard(u32_c *guard_variable) {
    *guard_variable = *guard_variable + u32_c{1};
}

// AFL-style hit count classes. The class values are powers of two so that a
// larger class always contains the lower ones.
struct FuzzCountClass_ {
    u8 m_values[256];

    constexpr FuzzCountClass_() {
        for (u32 i = 0; i < 256; i++) {
            if (i == 0) {
                this->m_values[i] = u8{0};
            } else if (i == 1) {
                this->m_values[i] = u8{1};
            } else if (i == 2) {
                this->m_values[i] = u8{2};
            } else if (i == 3) {
                this->m_values[i] = u8{4};
            } else if (i < 8) {
                this->m_values[i] = u8{8};
            } else if (i < 16) {
                this->m_values[i] = u8{16};
            } else if (i < 32) {
                this->m_values[i] = u8{32};
            } else if (i < 128) {
                this->m_values[i] = u8{64};
            } else {
                this->m_values[i] = u8{128};
            }
        }
    }
};

static constexpr FuzzCountClass_ FUZZ_COUNT_CLASS_ = FuzzCountClass_{};

static u8 fuzz_count_class_(u32 count) {
    if (count < 256) {
        return FUZZ_COUNT_CLASS_.m_values[count];
    }
    return u8{128};
}

__attribute__((no_builtin, no_sanitize("coverage"))) static void
fuzz_reset_coverage() {
    u32 *cov = FUZZ_SAN_COV_;
    u64 len = FUZZ_SAN_COV_LEN_;
    for (u64 i = 0; i < len; i++) {
        cov[i] = 0;
    }
}

__attribute__((no_builtin, no_sanitize("coverage"))) static void
fuzz_load_coverage(u8 *dst, u64 dst_len) {
    u32 const *src = FUZZ_SAN_COV_;
    u64 src_len = FUZZ_SAN_COV_LEN_;
    assert(src_len == dst_len);
    for (u64 i = 0; i < dst_len; i++) {
        dst[i] = fuzz_count_class_(src[i]);
    }
}

struct FuzzCtx {
    // `mutation_map[hash(value) % cap]` holds `value`. A slot of 0 is empty;
    // magic values are never stored, so 0 is unambiguous.
    SliceMut<u64> mutation_map;
    // Indices of occupied `mutation_map` slots.
    SliceMut<u32> mutation_indices;
    u64 n_mutation_indices;
    // `FUZZ_N_SNAPSHOTS_` full copies of the input, packed back to back.
    SliceMut<u64> snapshots;
    u64 n_snapshots;
    u64 n_snapshot_restores;
    SliceMut<u64> fuzz_input;
    // Hit-count class of every edge for the current run.
    SliceMut<u8> coverage;
    // Highest hit-count class seen so far for every edge.
    SliceMut<u8> best_coverage;
    // Number of target executions (each `fuzz_wrapper` call).
    u64 n_runs;
};

static FuzzCtx fuzz_ctx_init(Backtrace *err_bt, Alloc *alloc) {
    SliceMut<u8> coverage;
    assert_with_trace(AllocStatus::Ok == alloc->alloc<u8>(err_bt,
                                                          FUZZ_SAN_COV_LEN_,
                                                          &coverage),
                      err_bt);
    coverage.memset(0);

    SliceMut<u8> best_coverage;
    assert_with_trace(AllocStatus::Ok == alloc->alloc<u8>(err_bt,
                                                          FUZZ_SAN_COV_LEN_,
                                                          &best_coverage),
                      err_bt);
    best_coverage.memset(0);

    SliceMut<u64> fuzz_input;
    assert_with_trace(AllocStatus::Ok == alloc->alloc<u64>(err_bt,
                                                           FUZZ_INPUT_CAP,
                                                           &fuzz_input),
                      err_bt);
    fuzz_input.memset(0);

    SliceMut<u64> mutation_map;
    assert_with_trace(
        AllocStatus::Ok ==
            alloc->alloc<u64>(err_bt, FUZZ_MUTATION_MAP_CAP_, &mutation_map),
        err_bt);
    mutation_map.memset(0);

    SliceMut<u32> mutation_indices;
    assert_with_trace(AllocStatus::Ok ==
                          alloc->alloc<u32>(err_bt, FUZZ_MUTATION_MAP_CAP_,
                                            &mutation_indices),
                      err_bt);
    mutation_indices.memset(0);

    SliceMut<u64> snapshots;
    assert_with_trace(
        AllocStatus::Ok ==
            alloc->alloc<u64>(err_bt, FUZZ_SNAPSHOT_U64_CAP_, &snapshots),
        err_bt);

    return FuzzCtx{
        .mutation_map = mutation_map,
        .mutation_indices = mutation_indices,
        .n_mutation_indices = 0,
        .snapshots = snapshots,
        .n_snapshots = 0,
        .n_snapshot_restores = 0,
        .fuzz_input = fuzz_input,
        .coverage = coverage,
        .best_coverage = best_coverage,
        .n_runs = 0,
    };
}

static bool fuzz_is_magic_(u64 value) { return value == 0 || value == U64_MAX; }

static u64 fuzz_mutation_index_(u64 value) {
    return mod_unsafe_u64(murmur2_64::hash_u64_with_seed(value, 0),
                          FUZZ_MUTATION_MAP_CAP_);
}

static void fuzz_mutation_insert(FuzzCtx *ctx, u64 value) {
    assert_dev(!fuzz_is_magic_(value));

    u64 const index = fuzz_mutation_index_(value);
    if (ctx->mutation_map.read_unsafe(index) == 0) {
        assert_dev(ctx->n_mutation_indices < FUZZ_MUTATION_MAP_CAP_);
        ctx->mutation_indices.write_unsafe(ctx->n_mutation_indices,
                                           u64_to_u32_unsafe(index));
        ctx->n_mutation_indices = add_unsafe_u64(ctx->n_mutation_indices, 1);
    }
    ctx->mutation_map.write_unsafe(index, value);
}

// Picks a value from the dictionary. Returns false when the dictionary is
// empty or the selected slot is uninitialized, in which case the caller uses a
// random value.
static bool fuzz_mutation_pick(FuzzCtx *ctx, Xoshiro256 *rand, u64 *out) {
    if (ctx->n_mutation_indices == 0) {
        return false;
    }

    u64 const list_index =
        rand_mulshift_mod_u64(rand->next(), ctx->n_mutation_indices);
    u32 const map_index = ctx->mutation_indices.read_unsafe(list_index);
    u64 const value = ctx->mutation_map.read_unsafe((u64)map_index);
    if (value == 0) {
        return false;
    }

    *out = value;
    return true;
}

// Randomly chooses between a dictionary value and a random value, falling back
// to a random value when the dictionary has nothing usable.
static u64 fuzz_mutation_value(FuzzCtx *ctx, Xoshiro256 *rand) {
    bool const use_dictionary = (rand->next() % 2__wbu) == 0;
    u64 value = 0;
    if (use_dictionary && fuzz_mutation_pick(ctx, rand, &value)) {
        return value;
    }
    return rand->next();
}

static u64 fuzz_random_position(Xoshiro256 *rand, u64 consumed_count) {
    if (consumed_count == 0) {
        return 0;
    }
    return rand_mulshift_mod_u64(rand->next(), consumed_count);
}

// An input improves when any edge reaches a higher hit-count class than the
// highest ever seen for that edge. This catches new edges and runs that take a
// hotter loop path.
static bool fuzz_update_best_coverage(SliceMut<u8> best_coverage,
                                      Slice<u8> coverage) {
    assert(best_coverage.len() == coverage.len());

    bool improved = false;
    for (u64 i = 0; i < best_coverage.len(); i++) {
        u8 const bucket = coverage.read_unsafe(i);
        if (bucket > best_coverage.read_unsafe(i)) {
            best_coverage.write_unsafe(i, bucket);
            improved = true;
        }
    }
    return improved;
}

static SliceMut<u64> fuzz_snapshot_at_(FuzzCtx *ctx, u64 index) {
    assert_dev(index < FUZZ_N_SNAPSHOTS_);
    return ctx->snapshots.slice_unsafe(mul_unsafe_u64(index, FUZZ_INPUT_CAP),
                                       FUZZ_INPUT_CAP);
}

static void fuzz_snapshot_save(FuzzCtx *ctx, Xoshiro256 *rand) {
    u64 index = 0;
    if (ctx->n_snapshots < FUZZ_N_SNAPSHOTS_) {
        index = ctx->n_snapshots;
        ctx->n_snapshots = add_unsafe_u64(ctx->n_snapshots, 1);
    } else {
        // Keep the set bounded by replacing a random old snapshot.
        index = mod_unsafe_u64(rand->next(), FUZZ_N_SNAPSHOTS_);
    }

    fuzz_snapshot_at_(ctx, index)
        .memcpy_from_unsafe(ctx->fuzz_input.as_const());
}

static bool fuzz_snapshot_restore(FuzzCtx *ctx, Xoshiro256 *rand) {
    if (ctx->n_snapshots == 0) {
        return false;
    }

    u64 const index = mod_unsafe_u64(rand->next(), ctx->n_snapshots);
    ctx->fuzz_input.memcpy_from_unsafe(
        fuzz_snapshot_at_(ctx, index).as_const());

    // Remove the restored snapshot by moving the last one into its slot.
    u64 const last = sub_unsafe_u64(ctx->n_snapshots, 1);
    if (index != last) {
        fuzz_snapshot_at_(ctx, index)
            .memcpy_from_unsafe(fuzz_snapshot_at_(ctx, last).as_const());
    }
    ctx->n_snapshots = last;

    ctx->n_snapshot_restores = add_unsafe_u64(ctx->n_snapshot_restores, 1);
    return true;
}

struct FuzzResult {
    u64 consumed_count;
    bool improved;
};

static FuzzResult fuzz_wrapper(FuzzCtx *ctx, void *usr_ctx,
                               fuzz_one_fn fuzz_one) {
    ctx->n_runs = add_unsafe_u64(ctx->n_runs, 1);

    u8 *coverage = ctx->coverage.ptr();
    u64 coverage_len = ctx->coverage.len();
    // don't break these up
    fuzz_reset_coverage();
    FUZZ_INPUT_CONSUMED_ = 0;
    fuzz_one(usr_ctx);
    fuzz_load_coverage(coverage, coverage_len);
    // don't break these up

    bool const improved =
        fuzz_update_best_coverage(ctx->best_coverage, ctx->coverage.as_const());

    return FuzzResult{
        .consumed_count = FUZZ_INPUT_CONSUMED_,
        .improved = improved,
    };
}

static void fuzz_push_metric_(Fmt *fmt, char const *name, u64 value,
                              bool *overflow) {
    fmt->push_cstr_unsafe(name, overflow);
    fmt->push_cstr_unsafe(": ", overflow);
    fmt->push_u64(value, overflow);
    fmt->push_char('\n', overflow);
}

// Writes a human-readable effectiveness/speed report to
// `$ZX_FUZZ_PATH/output` so that runs of different targets can be compared.
static void fuzz_write_output_(FuzzCtx const *ctx, u64 elapsed_nanos,
                               perf_record::Measurements const *measurements,
                               bool perf_ok) {
    if (FUZZ_PATH_ == nullptr) {
        return;
    }

    constexpr u64 PATH_CAP = u64{1} << 12;
    u8 path_mem[PATH_CAP];
    Fmt path_fmt = Fmt::init(SliceMut<u8>::init_unsafe(path_mem, PATH_CAP - 1));

    bool path_overflow = false;
    path_fmt.push_cstr_unsafe(FUZZ_PATH_, &path_overflow);
    path_fmt.push_cstr_unsafe("/output", &path_overflow);
    if (path_overflow) [[unlikely]] {
        return;
    }
    path_mem[path_fmt.n_written()] = 0;

    u64 n_covered = 0;
    u64 const n_slots = ctx->best_coverage.len();
    for (u64 i = 0; i < n_slots; i++) {
        if (ctx->best_coverage.read_unsafe(i) > 0) {
            n_covered = add_unsafe_u64(n_covered, 1);
        }
    }
    u64 const coverage_pct_x100 =
        n_slots == 0
            ? 0
            : div_unsafe_u64(mul_unsafe_u64(n_covered, 10000), n_slots);

    u64 iterations_per_sec = 0;
    u64 const elapsed_secs = div_unsafe_u64(elapsed_nanos, 1000000000__wbu);
    if (elapsed_secs > 0) {
        iterations_per_sec = div_unsafe_u64(ctx->n_runs, elapsed_secs);
    }

    constexpr u64 OUT_CAP = u64{1} << 12;
    u8 out_mem[OUT_CAP];
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(out_mem, OUT_CAP));

    bool overflow = false;

    fmt.push_cstr_unsafe("coverage: ", &overflow);
    fmt.push_u64(div_unsafe_u64(coverage_pct_x100, 100), &overflow);
    fmt.push_char('.', &overflow);
    u64 const coverage_pct_frac = mod_unsafe_u64(coverage_pct_x100, 100);
    if (coverage_pct_frac < 10) {
        fmt.push_char('0', &overflow);
    }
    fmt.push_u64(coverage_pct_frac, &overflow);
    fmt.push_cstr_unsafe("% (", &overflow);
    fmt.push_u64(n_covered, &overflow);
    fmt.push_char('/', &overflow);
    fmt.push_u64(n_slots, &overflow);
    fmt.push_cstr_unsafe(")\n", &overflow);

    fuzz_push_metric_(&fmt, "iterations", ctx->n_runs, &overflow);
    fuzz_push_metric_(&fmt, "elapsed_ns", elapsed_nanos, &overflow);
    fuzz_push_metric_(&fmt, "iterations_per_sec", iterations_per_sec,
                      &overflow);
    fuzz_push_metric_(&fmt, "snapshot_restores", ctx->n_snapshot_restores,
                      &overflow);
    fuzz_push_metric_(&fmt, "perf_ok", (u64)perf_ok, &overflow);
    fuzz_push_metric_(&fmt, "cycles", measurements->cycles, &overflow);
    fuzz_push_metric_(&fmt, "instructions", measurements->instructions,
                      &overflow);
    fuzz_push_metric_(&fmt, "branch_instructions",
                      measurements->branch_instructions, &overflow);
    fuzz_push_metric_(&fmt, "branch_misses", measurements->branch_misses,
                      &overflow);
    fuzz_push_metric_(&fmt, "cache_misses", measurements->cache_misses,
                      &overflow);
    fuzz_push_metric_(&fmt, "context_switches", measurements->context_switches,
                      &overflow);
    fuzz_push_metric_(&fmt, "page_faults", measurements->page_faults,
                      &overflow);

    assert_dev(!overflow);

    io::WriteFileStatus const status = io::write_file(
        nullptr, CString::init_unsafe((char const *)path_mem), fmt.written());
    assert_dev(io::WriteFileStatus::Ok == status);
}

void fuzz(FuzzParams params) {
#ifndef ZX_FUZZ
    // don't do anything if fuzzing isn't enabled.
    // we still want to compile the code so it doesn't rot while fuzz
    // tests aren't explicitly run.
    return;
#endif

    assert(FUZZ_SAN_COV_LEN_ != 0);
    assert(FUZZ_SAN_COV_ != nullptr);

    Backtrace err_bt = Backtrace::init();

    u8 *mem = nullptr;
    assert_with_trace(page_alloc::AllocStatus::Ok ==
                          page_alloc::alloc_4kb(&err_bt, FUZZ_MEM_CAP, &mem),
                      &err_bt);
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, FUZZ_MEM_CAP));

    FuzzCtx ctx = fuzz_ctx_init(&err_bt, &alloc);

    FUZZ_INPUT_ = ctx.fuzz_input.ptr();
    FUZZ_INPUT_LEN_ = ctx.fuzz_input.len();

    Xoshiro256 rand = Xoshiro256::init(0);
    rand.fill(ctx.fuzz_input.cast_static<u8>());

    TimeInfo time_info;
    assert_with_trace(TimeInfo::InitStatus::Ok ==
                          TimeInfo::init(&err_bt, &time_info),
                      &err_bt);

    Timer const timer = Timer::init(time_info);

    perf_record::Recorder recorder;
    perf_record::Recorder::InitStatus const perf_init_status =
        perf_record::Recorder::init(&err_bt, &recorder);
    bool const perf_initialized =
        perf_init_status == perf_record::Recorder::InitStatus::Ok;

    // Learn how much of the input the target reads before mutating it.
    FuzzResult result = fuzz_wrapper(&ctx, params.usr_ctx, params.fuzz_one);
    u64 consumed_count = result.consumed_count;
    u64 last_improvement_nanos = timer.elapsed();
    if (result.improved) {
        fuzz_snapshot_save(&ctx, &rand);
        last_improvement_nanos = timer.elapsed();
    }

    while (true) {
        u64 const now_nanos = timer.elapsed();
#ifndef ZX_FUZZ_UNLIMITED
        if (now_nanos >= FUZZ_TIME_LIMIT_NANOS) {
            break;
        }
#else
        (void)FUZZ_TIME_LIMIT_NANOS;
#endif

        if (sub_unsafe_u64(now_nanos, last_improvement_nanos) >=
            FUZZ_STALL_NANOS) {
            if (fuzz_snapshot_restore(&ctx, &rand)) {
                // The restored input was already seen; just use this run to
                // learn how much it consumes before mutating it.
                result = fuzz_wrapper(&ctx, params.usr_ctx, params.fuzz_one);
                consumed_count = result.consumed_count;
                last_improvement_nanos = timer.elapsed();
                continue;
            }
            // Nothing to restore; give the current branch another second.
            last_improvement_nanos = now_nanos;
        }

        u64 const position = fuzz_random_position(&rand, consumed_count);

        // Magic values are never added to the dictionary, but an input that
        // raises a hit-count bucket is still a good snapshot.
        for (u64 i = 0; i < FUZZ_N_MAGIC_; i++) {
            ctx.fuzz_input.write_unsafe(position, FUZZ_MAGIC_[i]);
            result = fuzz_wrapper(&ctx, params.usr_ctx, params.fuzz_one);
            consumed_count = result.consumed_count;
            if (result.improved) {
                last_improvement_nanos = timer.elapsed();
                fuzz_snapshot_save(&ctx, &rand);
            }
        }

        for (u64 i = 0; i < FUZZ_N_MUTATIONS_; i++) {
            u64 const value = fuzz_mutation_value(&ctx, &rand);
            ctx.fuzz_input.write_unsafe(position, value);
            result = fuzz_wrapper(&ctx, params.usr_ctx, params.fuzz_one);
            consumed_count = result.consumed_count;

            if (result.improved) {
                last_improvement_nanos = timer.elapsed();
                fuzz_snapshot_save(&ctx, &rand);
                if (!fuzz_is_magic_(value)) {
                    fuzz_mutation_insert(&ctx, value);
                }
            }
        }
    }

    u64 const elapsed_nanos = timer.elapsed();

    perf_record::Measurements measurements = perf_record::Measurements{
        .cycles = 0,
        .instructions = 0,
        .branch_instructions = 0,
        .branch_misses = 0,
        .cache_misses = 0,
        .context_switches = 0,
        .page_faults = 0,
    };
    bool perf_ok = false;
    if (perf_initialized) {
        perf_record::Recorder::LapStatus const lap_status =
            recorder.lap(&err_bt, &measurements);
        perf_ok = lap_status == perf_record::Recorder::LapStatus::Ok;
        recorder.deinit();
    }

    fuzz_write_output_(&ctx, elapsed_nanos, &measurements, perf_ok);
}

} // namespace zx
