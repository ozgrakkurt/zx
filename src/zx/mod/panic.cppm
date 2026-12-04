export module zx:panic;
import :backtrace;
import :def;

export namespace zx {

enum class [[nodiscard]] PanicExitReason : u8_c {
    PANIC = 0,
    ASSERT_FAIL,
    SIGSEGV,
    SIGILL,
    UNKNOWN_SIGNAL,
};

// `panic_trace_params` are optionally (if not nullptr) used to collect the
// backtrace for panic. `err_trace` is optionall (if not nullptr) printed
// separately to indicate where a logical error happened that caused the panic.
[[noreturn]] void
panic_handler(PanicExitReason reason,
              Backtrace::CollectFrom const *_Nullable panic_trace_params,
              Backtrace const *_Nullable err_trace);

[[noreturn]] inline void panic() {
    // IMPORTANT: make sure code before this call can't panic or raise a signal
    // because it might cause infinite looping.
    panic_handler(PanicExitReason::PANIC, nullptr, nullptr);
}

} // namespace zx
