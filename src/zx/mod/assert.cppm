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
        // This is to see where the failing assertion happened.
        // err_bt will show where the logical error happened.
        Backtrace panic_trace = Backtrace::init();
        Backtrace::collect(&panic_trace);

        // Call panic handler directly so we are able to get both of the traces
        // printed. Panicing doesn't let us transmit the error trace (err_bt).
        // And the effect of calling the handler directly is same as panicking
        // here, it just prints some stuff and exits the program.
        panic_handler(1, err_bt, &panic_trace);
    }
}

} // namespace zx
