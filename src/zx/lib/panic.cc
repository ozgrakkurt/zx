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

[[noreturn]] void panic_handler(i32 exit_code,
                                Backtrace const *_Nullable err_trace,
                                Backtrace const *panic_trace) {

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

    if (exit_code == 0) {
        exit_code = 1;
    }
    sys::exit_group(exit_code);
}

} // namespace zx
