module zx;

namespace zx {

namespace stack_trace {

ReadSelfExeStatus read_self_exe(Backtrace *err_bt, Alloc *alloc,
                                SliceMut<u8> *out) {
    if (alloc == nullptr || out == nullptr) [[unlikely]] {
        err_bt->collect();
        return ReadSelfExeStatus::Fail;
    }

    i32 fd = -1;
    sys::OpenStatus const open_status =
        sys::open(err_bt, (u8 const *)"/proc/self/exe", sys::O_RDONLY, 0, &fd);
    if (sys::OpenStatus::Ok != open_status) [[unlikely]] {
        return ReadSelfExeStatus::Fail;
    }
    if (fd == -1) [[unlikely]] {
        err_bt->collect();
        return ReadSelfExeStatus::Fail;
    }

    statx::StatX statx;
    __builtin_memset(&statx, 0, sizeof(statx));
    sys::StatXStatus const statx_status = sys::statx(err_bt, fd, (u8 const *)"",
                                              sys::AT_EMPTY_PATH,
                                              statx::STATX_SIZE, &statx));
    if (sys::StatXStatus::Ok != statx_status) [[unlikely]] {
        return ReadSelfExeStatus::Fail;
    }

    if ((statx.stx_mask & statx::STATX_SIZE) == 0) [[unlikely]] {
        err_bt->collect();
        return ReadSelfExeStatus::Fail;
    }

    u64 const file_size = statx.stx_size;

    // Need the explicit alignment since we cast pointers into this buffer to
    // struct pointers while parsing the ELF format.
    AllocStatus const alloc_status =
        alloc->aligned_alloc<u8>(err_bt, 8, file_size, out);
    if (AllocStatus::Ok != alloc_status) [[unlikely]] {
        return ReadSelfExeStatus::Fail;
    }

    u64 n_read = 0;
    sys::ReadStatus const read_status =
        sys::read(err_bt, fd, out->ptr(), out->len(), &n_read);
    if (sys::ReadStatus::Ok != read_status) [[unlikely]] {
        return ReadSelfExeStatus::Fail;
    }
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

inline void assert_with_trace(bool cond, Backtrace const *bt) {
    (void)bt;

    if (!cond) [[unlikely]] {
        print_lossy_unsafe(
            "Testing error assertion failed. Can't print stack trace "
            "because debug info is disabled.");
        panic();
    }
}

} // namespace stack_trace

} // namespace zx
