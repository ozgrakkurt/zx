module zx;

namespace zx {

static void print_lossy_(char const *message) {
    assert(message != nullptr);

    u64 const len = __builtin_strlen(message);
    u64 n_written = 0;
    (void)sys::write(nullptr, sys::STDERR, (u8 const *)message, len,
                     &n_written);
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

void print_raw_trace_(Backtrace const *trace) {}

void print_trace_with_line_info_(Backtrace const *trace,
                                 elf_debug_line::DebugLine const *debug_line) {}

[[noreturn]] void panic_handler(i32 exit_code,
                                Backtrace const *_Nullable err_trace,
                                Backtrace const *panic_trace) {
    if (exit_code == 0) {
        exit_code = 1;
    }

    guard_(exit_code);

    Backtrace trace_bt = Backtrace::init();

    // read self binary
    SliceMut<u8> self_exe;
    if (io::ReadFileStatus::Ok !=
        io::read_file(&trace_bt, "/proc/self/exe", 16, &alloc, &self_exe))
        [[unlikely]] {
        print_lossy_(
            "Failed to read self exe. Exiting without printing backtraces.\n");
        sys::exit_group(exit_code);
    }
    // parse debug_line

    if (err_trace != nullptr) {
        // print err_trace
    }

    // print panic_trace

    sys::exit_group(exit_code);
}

} // namespace zx
