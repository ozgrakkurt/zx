module zx;

namespace zx {

[[noreturn]] void panic_handler(Backtrace const *_Nullable err_trace,
                                Backtrace const *panic_trace) {
    // read self binary
    // parse debug_line

    if (err_trace != nullptr) {
        // print err_trace
    }

    // print panic_trace
}

} // namespace zx
