module zx;

namespace zx {

static void print_lossy_(char const *message) {
    if (message == nullptr) {
        return;
    }

    u64 const len = __builtin_strlen(message);
    u64 n_written = 0;
    (void)sys::write(nullptr, sys::STDERR, (u8 const *)message, len,
                     &n_written);
    (void)n_written;
}

#ifdef ZX_DEBUG_INFO

static void print_fmt_lossy_(Fmt const *fmt, bool overflow) {
    if (fmt == nullptr || fmt->n_written() == 0) {
        return;
    }

    if (overflow) {
        print_lossy_("Warning: This output was truncated because the formatter "
                     "overflowed.\n");
    }

    Slice<u8> buf = fmt->written();
    u64 n_written = 0;
    (void)sys::write(nullptr, sys::STDERR, buf.ptr(), buf.len(), &n_written);
    (void)n_written;
}

// Holds the tid of the thread that is currently printing a stack trace. A
// zero value means that no thread is handling a signal yet.
static i32_c guard_owner_tid_ = 0;

static void guard_(i32 exit_code) {
    // Only one thread should print a stack trace. The other threads that panic
    // at the same time have to wait for this thread to finish and terminate the
    // process, otherwise they could interrupt the stack trace by exiting early.
    i32_c const tid = sys::gettid();

    if (tid <= 0) {
        print_lossy_("gettid returned an unexpected value in panic.cc, this "
                     "should never "
                     "happen. Exiting "
                     "program.\n");
        sys::exit_group(exit_code);
    }

    i32_c owner_tid = 0;
    if (!__atomic_compare_exchange_n(&guard_owner_tid_, &owner_tid, tid, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        if (owner_tid == tid) {
            print_lossy_("Panic inside panic_handler. Exiting the "
                         "process..\n");
            sys::exit_group(exit_code);
        } else {
            // Another thread owns the stack trace printing. Just print a
            // message and exit this thread.
            print_lossy_("Warning: There were multiple panics at the same time "
                         "and another thread is running the panic_handler. "
                         "This thread will just exit.\n");
            sys::exit(exit_code);
        }
    }
}

static void print_raw_trace_(Backtrace const *trace) {
    if (trace == nullptr) {
        return;
    }

    constexpr u64 FMT_SIZE = u64{1} << 14;
    u8 fmt_mem[FMT_SIZE];
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(fmt_mem, FMT_SIZE));

    bool overflow = false;

    if (trace->truncated) {
        fmt.push_str(
            CString::init_unsafe("Warning: This trace was truncated.\n")
                .as_slice(),
            &overflow);
    }

    if (trace->program_counters[0] == 0) {
        fmt.push_str(
            CString::init_unsafe("Warning: This trace is empty.\n").as_slice(),
            &overflow);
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
        fmt.push_str(
            CString::init_unsafe("Warning: This trace was truncated.\n")
                .as_slice(),
            &overflow);
    }

    if (trace->program_counters[0] == 0) {
        fmt.push_str(
            CString::init_unsafe("Warning: This trace is empty.\n").as_slice(),
            &overflow);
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
            fmt.push_str(CString::init_unsafe("??").as_slice(), &overflow);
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

    if (err_trace != nullptr) {
        print_lossy_("Trace for error:\n");
        print_trace_with_line_info_(err_trace, &dbg);
    }

    print_lossy_("Trace for panic:\n");
    print_trace_with_line_info_(panic_trace, &dbg);

    return Status::Ok;
}

#endif // ifdef ZX_DEBUG_INFO

[[noreturn]] void panic_handler(i32 exit_code,
                                Backtrace const *_Nullable err_trace,
                                Backtrace const *panic_trace) {
    if (exit_code == 0) {
        print_lossy_("WARNING: panic_handler was called with a zero exit_code, "
                     "this should never happen. Setting exit_code=1.\n");
        exit_code = 1;
    }

#ifdef ZX_DEBUG_INFO

    guard_(exit_code);

    Backtrace trace = Backtrace::init();
    if (Status::Ok != print_stack_traces_(&trace, err_trace, panic_trace))
        [[unlikely]] {
        print_lossy_("Failed to print proper stack traces. Will print raw "
                     "traces instead. These addresses in these traces can be "
                     "resolved using llvm-symbolizer.\n");

        print_lossy_("Trace for printing failure:\n");
        print_raw_trace_(&trace);

        if (err_trace != nullptr) {
            print_lossy_("Trace for error:\n");
            print_raw_trace_(err_trace);
        }

        print_lossy_("Trace for panic:\n");
        print_raw_trace_(panic_trace);
    }

#else // ifdef ZX_DEBUG_INFO

    (void)err_trace;
    (void)panic_trace;

    print_lossy_(
        "ZX_DEBUG_INFO is disabled, can't print any stack traces. Exiting.\n");

#endif // ifdef ZX_DEBUG_INFO

    sys::exit_group(exit_code);
}

} // namespace zx
