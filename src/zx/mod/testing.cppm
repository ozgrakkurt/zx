export module zx:testing;
import :def;
import :assert;
import :elf;
import :panic;
import :backtrace;
import :sys;

export namespace zx {

namespace testing {

// `message` must be a non-null, zero-terminated C string.
inline void print_lossy_unsafe(char const *message) {
    assert_dev(message != nullptr);

    u64 const len = __builtin_strlen(message);
    u64 n_written = 0;
    (void)sys::write(nullptr, sys::STDERR,
                                              (u8 const *)message, len,
                                              &n_written));
    (void)n_written;
}

bool assert_with_trace();

#ifdef ZX_DEBUG_INFO

enum class [[nodiscard]] ReadSelfExeStatus : u8_c {
    Ok = 0,
};

inline ReadSelfExeStatus read_self_exe(Alloc *alloc) {
    i32 fd = -1;
    assert(sys::OpenStatus::Ok == sys::open(nullptr,
                                            (u8 const *)"/proc/self/exe",
                                            sys::O_RDONLY, 0, &fd));
    assert(fd != -1);

    statx::StatX statx;
    __builtin_memset(&statx, 0, sizeof(statx));
    assert(sys::StatXStatus::Ok == sys::statx(nullptr, fd, (u8 const *)"",
                                              sys::AT_EMPTY_PATH,
                                              statx::STATX_SIZE, &statx));
    assert((statx.stx_mask & statx::STATX_SIZE) != 0);

    u64 const file_size = statx.stx_size;

    SliceMut<u8> buf;
    // Need the explicit alignment since we cast pointers into this buffer into
    // struct pointers while parsing the ELF format.
    assert(AllocStatus::Ok ==
           alloc->aligned_alloc<u8>(nullptr, 8, file_size, &buf));

    u64 n_read = 0;
    assert(sys::ReadStatus::Ok ==
           sys::read(nullptr, fd, buf.ptr(), buf.len(), &n_read));
    assert(n_read == file_size);

    assert(sys::CloseStatus::Ok == sys::close(nullptr, fd));

    return buf.as_const();
}

inline void assert_with_trace(bool cond, Backtrace const *bt) {
    if (!cond) [[unlikely]] {
        print_lossy_unsafe(
            "Printing stack trace because testing error assertion failed.\n");

        switch (elf_debug_line::parse()) {
        case elf_debug_line::ParseStatus::Ok: {
        }
        default: {
        }
        }

        elf::print_stack_trace_panic(bt);
        panic();
    }
}

#else // ifdef ZX_DEBUG_INFO

inline void assert_with_trace(bool cond, Backtrace const *bt) {
    (void)bt;

    if (!cond) [[unlikely]] {
        print_lossy_unsafe(
            "Testing error assertion failed. Can't print stack trace "
            "because debug info is disabled.");
        panic();
    }
}

#endif // ifdef ZX_DEBUG_INFO

} // namespace testing

} // namespace zx
