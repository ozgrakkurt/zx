export module zx:panic;
import :backtrace;

export namespace zx {

[[noreturn]] inline void panic() { __builtin_trap(); }

// Prints the given traces and exits the program.
//
// It is NOT guaranteed that this function won't panic. Calling this to handle a
// panic can potentially cause an endless panic loop.
[[noreturn]] void panic_handler(i32 exit_code,
                                Backtrace const *_Nullable err_trace,
                                Backtrace const *panic_trace);

} // namespace zx
