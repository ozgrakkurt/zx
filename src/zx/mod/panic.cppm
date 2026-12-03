export module zx:panic;
import :backtrace;
import :def;

export namespace zx {

// Prints the given traces and exits the program.
//
// It is NOT guaranteed that this function won't panic. Calling this to handle a
// panic can potentially cause an endless panic loop.
[[noreturn]] void panic_handler(i32 exit_code,
                                Backtrace const *_Nullable err_trace,
                                Backtrace const *panic_trace);

[[noreturn]] inline void panic() {
    Backtrace panic_trace = Backtrace::init();
    Backtrace::collect(&panic_trace);
    panic_handler(1, nullptr, &panic_trace);
}

} // namespace zx
