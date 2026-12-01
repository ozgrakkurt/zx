export module zx:stack_trace;
import :def;
import :assert;
import :elf;
import :panic;
import :backtrace;
import :sys;

export namespace zx {

namespace stack_trace {

// Some utility functions for reading a binary file, parsing elf debug_line info
// and printing stack traces.

// `message` must be a non-null, zero-terminated C string.
inline void print_lossy_unsafe(char const *message) {
    assert_dev(message != nullptr);

    u64 const len = __builtin_strlen(message);
    u64 n_written = 0;
    (void)sys::write(nullptr, sys::STDERR, (u8 const *)message, len, &n_written));
    (void)n_written;
}

enum class [[nodiscard]] ReadSelfExeStatus : u8_c {
    Ok = 0,
    Fail,
};

ReadSelfExeStatus read_self_exe(Backtrace *err_bt, Alloc *alloc,
                                SliceMut<u8> *out);

} // namespace stack_trace

} // namespace zx
