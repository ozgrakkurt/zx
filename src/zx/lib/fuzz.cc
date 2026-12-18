module zx;

using namespace zx;

// Allocation size of the buff input buffer.
constexpr u64 FUZZ_INPUT_SIZE = u64{1} << 12;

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
        Slice<u8>::init_unsafe(fuzz_input_ptr, FUZZ_INPUT_SIZE);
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
FN_ATTR static Slice<Slice<u8>>
load_crashing_inputs(Backtrace *_Nullable err_bt, Alloc *alloc,
                     Alloc *tmp_alloc, Slice<u8> fuzz_path) {
    assert(alloc != nullptr);
    assert(tmp_alloc != nullptr);
    assert(alloc != tmp_alloc);

    u8 fmt_buf[4096];
    __builtin_memset(fmt_buf, 0, sizeof(fmt_buf));

    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(fmt_buf, sizeof(fmt_buf)));

    bool path_overflow = false;

    path_builder.push_str(fuzz_path, &path_overflow);

    assert(fuzz_path.len() > 0);
    // Has to be an absolute path.
    assert(fuzz_path.read_unsafe(0) == '/');
    u8 const last = fuzz_path.read_last_unsafe();
    if (last != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("crash/", &path_overflow);
    assert(!path_overflow);

    Slice<u8> const crash_dir_path = path_builder.written();

    path_builder.push_char('\0', &path_overflow);
    assert(!path_overflow);

    i32 dir_fd = -1;
    sys::OpenStatus const open_status =
        sys::open(err_bt, crash_dir_path.ptr(),
                  sys::O_RDONLY | sys::O_DIRECTORY, 0, &dir_fd);
    if (sys::OpenStatus::ENoEnt == open_status) {
        // Nothing has crashed yet.
        return Slice<Slice<u8>>::init_dangling();
    }
    assert_with_trace(sys::OpenStatus::Ok == open_status, err_bt);

    constexpr u64 MAX_CRASHING_INPUTS = 1024;

    u64 const tmp_alloc_initial_offset = tmp_alloc->offset();

    SliceMut<Slice<u8>> list_mem;
    assert_with_trace(
        AllocStatus::Ok ==
            tmp_alloc->alloc<Slice<u8>>(err_bt, MAX_CRASHING_INPUTS, &list_mem),
        err_bt);
    List<Slice<u8>> crashing_inputs = List<Slice<u8>>::init(list_mem);

    constexpr u64 DIR_BUF_LEN = 4096;
    alignas(alignof(sys::LinuxDirent64Header)) u8 dir_buf[DIR_BUF_LEN];

    while (true) {
        u64 n_read = 0;
        assert_with_trace(
            sys::GetDents64Status::Ok ==
                sys::getdents64(err_bt, dir_fd, dir_buf, DIR_BUF_LEN, &n_read),
            err_bt);
        if (n_read == 0) {
            break;
        }

        assert(n_read <= DIR_BUF_LEN);

        u64 off = 0;
        while (off < n_read) {
            if (crashing_inputs.n_written() == MAX_CRASHING_INPUTS)
                [[unlikely]] {
                io::print_lossy("The persistent fuzz directory has too many "
                                "files. Run `zxbs clean`.\n");
                panic();
            }

            assert(off < DIR_BUF_LEN);
            sys::LinuxDirent64Header const *header =
                (sys::LinuxDirent64Header const *)(dir_buf + off);

            u64 const reclen = header->d_reclen;
            assert(reclen >= sys::LINUX_DIRENT64_HEADER_SIZE);
            assert(reclen <= sub_unsafe_u64(n_read, off));

            u64 name_offset =
                add_unsafe_u64(off, sys::LINUX_DIRENT64_HEADER_SIZE);

            assert(name_offset < DIR_BUF_LEN);
            u8 const *name = &dir_buf[name_offset];

            u64 const name_max =
                sub_unsafe_u64(reclen, sys::LINUX_DIRENT64_HEADER_SIZE);
            u64 name_len = 0;
            assert_with_trace(
                CheckedStrlenStatus::Ok ==
                    checked_strlen(err_bt, name, name_max, &name_len),
                err_bt);

            off = add_unsafe_u64(off, reclen);

            if (header->d_type != sys::DT_REG) {
                continue;
            }

            u64 const crash_path_len =
                sub_unsafe_u64(path_builder.n_written(), 1);
            path_builder.resize(crash_path_len, &path_overflow);
            assert(!path_overflow);
            u64 const path_offset = path_builder.n_written();

            path_builder.push_str(Slice<u8>::init_unsafe(name, name_len),
                                  &path_overflow);
            path_builder.push_char('\0', &path_overflow);
            assert(!path_overflow);

            CString const file_path = CString::init_unsafe(
                (char const *)path_builder.written().ptr());

            SliceMut<u8> file_contents;
            assert_with_trace(
                io::ReadFileStatus::Ok ==
                    io::read_file(err_bt, file_path, 1, alloc, &file_contents),
                err_bt);

            path_builder.resize(path_offset, &path_overflow);
            assert(!path_overflow);
            path_builder.push_char('\0', &path_overflow);
            assert(!path_overflow);

            if (file_contents.len() != FUZZ_INPUT_SIZE) {
                continue;
            }

            // The saved filename is the lowercase hex encoding of the hash.
            if (name_len != 16) {
                continue;
            }

            u64 decoded_hash = 0;
            u64 hash_decode_offset = 0;
            if (hex::DecodeStatus::Ok !=
                hex::decode(nullptr, Slice<u8>::init_unsafe(name, name_len),
                            SliceMut<u8>::init_from_ptr_unsafe(&decoded_hash),
                            &hash_decode_offset)) {
                continue;
            }
            assert(hash_decode_offset == 8);

            u64 const hash = rapidhash_v3::hash(file_contents.as_const(), 0);
            if (hash != decoded_hash) {
                continue;
            }

            assert_with_trace(
                ListPushStatus::Ok ==
                    crashing_inputs.push(err_bt, file_contents.as_const()),
                err_bt);
        }
    }

    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, dir_fd),
                      err_bt);

    SliceMut<Slice<u8>> crashing_inputs_out;
    assert_with_trace(AllocStatus::Ok == alloc->copy_from<Slice<u8>>(
                                             err_bt, crashing_inputs.written(),
                                             &crashing_inputs_out),
                      err_bt);

    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc->resize(err_bt, tmp_alloc_initial_offset),
                      err_bt);

    return crashing_inputs_out.as_const();
}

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
    i64 const one_second = 1'000'000;

    // ITIMER_VIRTUAL counts user CPU time, so the limit is on how much work the
    // fuzz target does rather than how long it waits.
    sys::ITimerVal const timeout = {
        .it_interval = {.tv_sec = 0, .tv_usec = one_second},
        .it_value = {.tv_sec = 0, .tv_usec = one_second},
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
    assert_with_trace(AllocStatus::Ok ==
                          alloc.alloc<u8>(err_bt, FUZZ_INPUT_SIZE, &fuzz_input),
                      err_bt);
    fuzz_input.memset(0);

    SliceMut<u8> limits;
    assert_with_trace(AllocStatus::Ok ==
                          alloc.alloc<u8>(err_bt, FUZZ_INPUT_SIZE, &limits),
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
        assert(input_bytes.len() == FUZZ_INPUT_SIZE);
        fuzz::Input input = fuzz::Input::init_(input_bytes, dummy_limits, true);
        void *const usr_input = params.make_input(params.usr_ctx, &input);
        params.target(params.usr_ctx, usr_input);
    }
}

FN_ATTR static void entry_impl(fuzz::Params params) {
    Backtrace err_bt = Backtrace::init();

    Env const env = load_env(&err_bt, params.envp);
    __atomic_store_n(&FUZZ_PATH, (u8 const *)env.fuzz_path.as_cstr(),
                     __ATOMIC_RELEASE);

    State state = load_state(&err_bt, env);

    Slice<Slice<u8>> const crashing_inputs = load_crashing_inputs(
        &err_bt, &state.alloc, &state.tmp_alloc, env.fuzz_path.as_slice());

    setup_timeout(&err_bt);

    re_run_crashing_inputs(params, state.fuzz_input_limits, crashing_inputs);
    state.fuzz_input_limits.memset(0);

    // Set this so the panic_handler can save crashing input past this point.
    // We don't set it before since any potential crashing isn't related to this
    // input before this point.
    assert(state.fuzz_input.len() == FUZZ_INPUT_SIZE);
    __atomic_store_n(&FUZZ_INPUT, state.fuzz_input.as_const().ptr(),
                     __ATOMIC_RELEASE);

    // Main loop
    while (state.timer.elapsed() < env.time_limit_nanos) {
        __atomic_store_n(&TIMEOUT_HEARTBEAT, true, __ATOMIC_RELEASE);

        fuzz::Input input = fuzz::Input::init_(state.fuzz_input.as_const(),
                                               state.fuzz_input_limits, false);
        void *const usr_input = params.make_input(params.usr_ctx, &input);

        __atomic_store_n(&ENABLE_COVERAGE, true, __ATOMIC_RELEASE);
        params.target(params.usr_ctx, usr_input);
        __atomic_store_n(&ENABLE_COVERAGE, false, __ATOMIC_RELEASE);

        // TODO: Read/Clear coverage and check how many knobs the fuzz target
        // used.
        // TODO: update input
    }

    // TODO: write metrics. iterations/sec. perf_record. max knob depth. num pc
    // edges covered.
    // TODO: Save state and exit.
}

[[noreturn]] void fuzz::entry(fuzz::Params params) {
    entry_impl(params);
    sys::exit_group(0);
}
