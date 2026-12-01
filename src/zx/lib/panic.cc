module zx;

namespace zx {

namespace panic {

[[noreturn]] void handler(Backtrace const *__nullable err_trace,
                          Backtrace const *panic_trace) {
    // read self binary
    // parse debug_line

    if (err_trace != nullptr) {
        // print err_trace
    }

    // print panic_trace
}

} // namespace panic

} // namespace zx
