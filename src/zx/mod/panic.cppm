export module zx:panic;
import :backtrace;
import :def;

export namespace zx {

// `panic_trace_params` are optionally (if not nullptr) used to collect the
// backtrace for panic.
// `err_trace` is optionally (if not nullptr) printed
// separately to indicate where a logical error happened that caused the panic.
[[noreturn]] void
panic_handler(i32 const *_Nullable signum,
              Backtrace::CollectFrom const *_Nullable panic_trace_params,
              Backtrace const *_Nullable err_trace);

[[noreturn]] inline void panic() {
    // IMPORTANT: make sure code before this call can't panic or raise a signal
    // because it might cause infinite looping.
    panic_handler(nullptr, nullptr, nullptr);
}

[[noreturn]] inline void panic_with_trace(Backtrace const *_Nullable err_bt) {
    // IMPORTANT: make sure code before this call can't panic or raise a signal
    // because it might cause infinite looping.
    panic_handler(nullptr, nullptr, err_bt);
}

} // namespace zx
