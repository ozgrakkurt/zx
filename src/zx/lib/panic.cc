module zx;

namespace zx {

static void print_fmt_lossy_(Fmt const *fmt, bool overflow) {
    if (fmt == nullptr || fmt->n_written() == 0) {
        return;
    }

    if (overflow) {
        io::eprint_lossy(
            "Warning: This output was truncated because the formatter "
            "overflowed.\n");
    }

    Slice<u8> buf = fmt->written();
    u64 n_written = 0;
    (void)sys::write(nullptr, sys::STDERR, buf.ptr(), buf.len(), &n_written);
    (void)n_written;
}

static void print_signum_message_(i32 signum) {
    constexpr u64 FMT_SIZE = u64{1} << 14;
    u8 fmt_mem[FMT_SIZE];
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(fmt_mem, FMT_SIZE));

    bool overflow = false;
    fmt.push_cstr_unsafe("Panicking because of signal: ", &overflow);
    fmt.push_str(signal::signum_to_name(signum).as_slice(), &overflow);
    fmt.push_char('\n', &overflow);

    print_fmt_lossy_(&fmt, overflow);
}

#ifdef ZX_DEBUG_INFO

static void print_raw_trace_(Backtrace const *trace) {
    if (trace == nullptr) {
        return;
    }

    constexpr u64 FMT_SIZE = u64{1} << 14;
    u8 fmt_mem[FMT_SIZE];
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(fmt_mem, FMT_SIZE));

    bool overflow = false;

    if (trace->truncated) {
        fmt.push_cstr_unsafe("Warning: This trace was truncated.\n", &overflow);
    }

    if (trace->program_counters[0] == 0) {
        fmt.push_cstr_unsafe("Warning: This trace is empty.\n", &overflow);
    }

    for (u64 i = 0; i < Backtrace::LEN; i++) {
        u64 const pc = trace->program_counters[i];

        if (pc == 0) {
            break;
        }

        fmt.push_char('-', &overflow);
        fmt.push_u64_hex(pc, &overflow);
        fmt.push_char('\n', &overflow);
    }

    print_fmt_lossy_(&fmt, overflow);
}

static void
print_trace_with_line_info_(Backtrace const *trace,
                            elf_debug_line::DebugLine const *debug_line) {
    if (trace == nullptr || debug_line == nullptr) {
        return;
    }

    constexpr u64 FMT_SIZE = u64{1} << 14;
    u8 fmt_mem[FMT_SIZE];
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(fmt_mem, FMT_SIZE));

    bool overflow = false;

    if (trace->truncated) {
        fmt.push_cstr_unsafe("Warning: This trace was truncated.\n", &overflow);
    }

    if (trace->program_counters[0] == 0) {
        fmt.push_cstr_unsafe("Warning: This trace is empty.\n", &overflow);
    }

    for (u64 i = 0; i < Backtrace::LEN; i++) {
        u64 const pc = trace->program_counters[i];

        if (pc == 0) {
            break;
        }

        fmt.push_char('-', &overflow);
        fmt.push_u64_hex(pc, &overflow);
        fmt.push_char('-', &overflow);

        elf_debug_line::DebugLine::LineInfo line_info;
        if (elf_debug_line::Status::Ok ==
            debug_line->get_line_info(nullptr, pc, &line_info)) {
            fmt.push_str(line_info.file_path.as_slice(), &overflow);
            fmt.push_char(':', &overflow);
            fmt.push_u64(line_info.line_no, &overflow);
            fmt.push_char(':', &overflow);
            fmt.push_u64(line_info.column_no, &overflow);
        } else {
            fmt.push_cstr_unsafe("??", &overflow);
        }
        fmt.push_char('\n', &overflow);
    }

    print_fmt_lossy_(&fmt, overflow);
}

enum class [[nodiscard]] Status : u8_c {
    Ok = 0,
    Fail,
};

static Status load_debug_line_(Backtrace *err_bt, Alloc *alloc,
                               Alloc *tmp_alloc,
                               elf_debug_line::DebugLine *out) {
    SliceMut<u8> self_exe;
    if (io::ReadFileStatus::Ok !=
        io::read_file(err_bt, CString::init_unsafe("/proc/self/exe"), 16, alloc,
                      &self_exe)) [[unlikely]] {
        return Status::Fail;
    }

    elf::File file;
    if (elf::Status::Ok != elf::File::init(err_bt, alloc, self_exe.as_const(),
                                           &file)) [[unlikely]] {
        return Status::Fail;
    }

    elf::Section debug_line_section;
    if (elf::Status::Ok !=
        file.get_section(err_bt, CString::init_unsafe(".debug_line").as_slice(),
                         &debug_line_section)) [[unlikely]] {
        return Status::Fail;
    }

    elf::Section debug_line_str_section;
    if (elf::Status::Ok !=
        file.get_section(err_bt,
                         CString::init_unsafe(".debug_line_str").as_slice(),
                         &debug_line_str_section)) [[unlikely]] {
        return Status::Fail;
    }

    if (elf_debug_line::Status::Ok !=
        elf_debug_line::DebugLine::init(
            err_bt, alloc, tmp_alloc, debug_line_section.body,
            debug_line_str_section.body, out)) [[unlikely]] {
        return Status::Fail;
    }

    return Status::Ok;
}

static Status print_stack_traces_(Backtrace *err_bt,
                                  Backtrace const *_Nullable err_trace,
                                  Backtrace const *_Nullable save_err_trace,
                                  Backtrace const *panic_trace) {
    constexpr u64 MEM_CAP = u64{1} << 25;
    u8 *mem = nullptr;
    if (page_alloc::AllocStatus::Ok !=
        page_alloc::alloc_4kb(err_bt, MEM_CAP, &mem)) [[unlikely]] {
        return Status::Fail;
    }

    constexpr u64 ALLOC_SIZE = MEM_CAP / 2__wbu;

    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, ALLOC_SIZE));
    Alloc tmp_alloc =
        Alloc::init(SliceMut<u8>::init_unsafe(&mem[ALLOC_SIZE], ALLOC_SIZE));

    elf_debug_line::DebugLine dbg;
    if (Status::Ok != load_debug_line_(err_bt, &alloc, &tmp_alloc, &dbg))
        [[unlikely]] {
        return Status::Fail;
    }

    if (save_err_trace != nullptr) {
        io::eprint_lossy("Warning: Failed to save fuzz crashing input to crash "
                         "directory.\nTrace:\n");
        print_trace_with_line_info_(save_err_trace, &dbg);
    }

    if (err_trace != nullptr) {
        io::eprint_lossy("Trace for error:\n");
        print_trace_with_line_info_(err_trace, &dbg);
    }

    io::eprint_lossy("Trace for panic:\n");
    print_trace_with_line_info_(panic_trace, &dbg);

    return Status::Ok;
}

#endif // ifdef ZX_DEBUG_INFO

static i32_c global_owner_tid_ = 0;

static void guard_() {
    i32_c const tid = sys::gettid();

    if (tid <= 0) {
        io::eprint_lossy("Error: gettid returned an unexpected value in "
                         "panic_handler, this "
                         "should never "
                         "happen. Exiting "
                         "program.\n");
        sys::exit_group(1);
    }

    i32_c owner_tid = 0;
    if (!__atomic_compare_exchange_n(&global_owner_tid_, &owner_tid, tid, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        if (owner_tid == tid) {
            io::eprint_lossy("Error: Same thread tried to re-enter the "
                             "panic_handler. Exiting process.\n");
            sys::exit_group(1);
        } else {
            io::eprint_lossy(
                "Warning: another thread already acquired panic_handler guard. "
                "This thread will just exit.\n");
            sys::exit(1);
        }
    }
}

static i32 signum_to_exit_code_(i32 signum) {
    return (i32)wrapping_add_u64(128, (u64)signum);
}

[[noreturn]] void
panic_handler(i32 const *_Nullable signum,
              Backtrace::CollectFrom const *_Nullable panic_trace_params,
              Backtrace const *_Nullable err_trace) {
    guard_();

    // Clear timers so they don't fire while we are trying to execute the panic
    // handling logic here. The timer might be set because we are running with
    // $ZX_TEST=1 (in start.cc) or $ZX_FUZZ=1 (fuzz.cc)
    sys::ITimerVal const zero_timer = {
        .it_interval = {.tv_sec = 0, .tv_usec = 0},
        .it_value = {.tv_sec = 0, .tv_usec = 0},
    };
    if (sys::SetITimerStatus::Ok !=
        sys::setitimer(nullptr, sys::ITIMER_VIRTUAL, &zero_timer, nullptr)) {
        io::eprint_lossy("Warning: Failed to clear the timer in panic_handler. "
                         "This shouldn't happen.\n");
    }

    Backtrace save_err_trace = Backtrace::init();
    fuzz::SaveCrashingInputStatus const save_status =
        fuzz::save_crashing_input_(&save_err_trace);
    Backtrace const *_Nullable save_err_trace_ptr =
        save_status == fuzz::SaveCrashingInputStatus::Ok ? nullptr
                                                         : &save_err_trace;

    i32 exit_code = 1;
    if (nullptr != signum) {
        i32 const sig = *signum;
        exit_code = signum_to_exit_code_(sig);
        print_signum_message_(sig);
    } else {
        io::eprint_lossy("Panicking.\n");
    }

    Backtrace panic_trace = Backtrace::init();
    if (nullptr != panic_trace_params) {
        Backtrace::collect_from(&panic_trace, *panic_trace_params);
    } else {
        Backtrace::collect(&panic_trace);
    }

#ifdef ZX_DEBUG_INFO

    Backtrace trace = Backtrace::init();
    if (Status::Ok != print_stack_traces_(&trace, err_trace, save_err_trace_ptr,
                                          &panic_trace)) [[unlikely]] {
        io::eprint_lossy(
            "Failed to print proper stack traces. Will print raw "
            "traces instead. These addresses in these traces can be "
            "resolved using llvm-symbolizer.\n");

        io::eprint_lossy("Trace for printing failure:\n");
        print_raw_trace_(&trace);

        if (save_err_trace_ptr != nullptr) {
            io::eprint_lossy("Warning: Failed to save fuzz crashing input to "
                             "crash directory.\nTrace:\n");
            print_raw_trace_(save_err_trace_ptr);
        }

        if (err_trace != nullptr) {
            io::eprint_lossy("Trace for error:\n");
            print_raw_trace_(err_trace);
        }

        io::eprint_lossy("Trace for panic:\n");
        print_raw_trace_(&panic_trace);
    }

#else // ifdef ZX_DEBUG_INFO

    (void)err_trace;
    (void)save_err_trace_ptr;
    (void)panic_trace;

    if (save_err_trace_ptr != nullptr) {
        io::eprint_lossy("Warning: Failed to save fuzz crashing input to the "
                         "crash directory.\n");
    }

    io::eprint_lossy(
        "ZX_DEBUG_INFO is disabled, can't print any stack traces. Exiting.\n");

#endif // ifdef ZX_DEBUG_INFO

    sys::exit_group(exit_code);
}

} // namespace zx
