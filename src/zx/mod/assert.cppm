export module zx:assert;
import :panic;
import :backtrace;

export namespace zx {

inline void assert(bool condition) {
    if (!condition) [[unlikely]] {
        panic();
    }
}

#ifdef ZX_DEV
inline void assert_dev(bool condition) {
    if (!condition) [[unlikely]] {
        panic();
    }
}
#else
inline void assert_dev(bool condition) { (void)condition; }
#endif

inline void assert_with_trace(bool condition, Backtrace *_Nullable err_bt) {
    if (!condition) [[unlikely]] {
        // IMPORTANT: make sure code before this call can't panic or raise a
        // signal because it might cause infinite looping.
        panic_handler(PanicExitReason::ASSERT_FAIL, nullptr, err_bt);
    }
}

} // namespace zx
