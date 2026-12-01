export module zx:io;
import :def;
import :arith;
import :backtrace;
import :sys;
import :slice;

export namespace zx {

namespace io {

enum class [[nodiscard]] WriteAllStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    ShortWrite,
    WriteFail,
};

inline WriteAllStatus write_all(Backtrace *err_bt, i32 fd, Slice<u8> buf) {
    if (err_bt == nullptr) [[unlikely]] {
        return WriteAllStatus::Nullptr;
    }

    u64 n_written = 0;
    while (n_written < buf.len()) {
        u64 nw = 0;
        sys::WriteStatus const status =
            sys::write(err_bt, fd, buf.ptr(), buf.len(), &nw);
        if (sys::WriteStatus::Ok != status) [[unlikely]] {
            return WriteAllStatus::WriteFail;
        }

        if (nw == 0) [[unlikely]] {
            err_bt->collect();
            return WriteAllStatus::ShortWrite;
        }

        bool overflow = false;
        n_written = add_u64(nw, n_written, &overflow);

        if (overflow || n_written > buf.len()) [[unlikely]] {
            err_bt->collect();
            return WriteAllStatus::UnexpectedErr;
        }
    }

    return WriteAllStatus::Ok;
}

enum class [[nodiscard]] ReadAllStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    ShortRead,
    ReadFail,
};

inline ReadAllStatus read_all(Backtrace *err_bt, i32 fd, SliceMut<u8> buf) {
    if (err_bt == nullptr) [[unlikely]] {
        return ReadAllStatus::Nullptr;
    }

    u64 n_read = 0;
    while (n_read < buf.len()) {
        u64 nr = 0;
        sys::ReadStatus const status =
            sys::read(err_bt, fd, buf.ptr(), buf.len(), &nr);
        if (sys::ReadStatus::Ok != status) [[unlikely]] {
            return ReadAllStatus::ReadFail;
        }

        if (nr == 0) [[unlikely]] {
            err_bt->collect();
            return ReadAllStatus::ShortRead;
        }

        bool overflow = false;
        n_read = add_u64(nr, n_read, &overflow);

        if (overflow || n_read > buf.len()) [[unlikely]] {
            err_bt->collect();
            return ReadAllStatus::UnexpectedErr;
        }
    }

    return ReadAllStatus::Ok;
}

enum class [[nodiscard]] WriteFileStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpecedErr,
    OpenFail,
    WriteFail,
    ShortWrite,
    CloseFail,
};

enum class [[nodiscard]] ReadFileStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    OpenFail,
    StatXFail,
    ReadFail,
    ShortRead,
    CloseFail,
    OutOfMemory,
    AllocFail,
};

inline ReadFileStatus read_file(Backtrace *err_bt, CString path, u16 align,
                                Alloc *alloc, SliceMut<u8> *out) {
    if (err_bt == nullptr) [[unlikely]] {
        return ReadFileStatus::Nullptr;
    }

    if (alloc == nullptr || out == nullptr) [[unlikely]] {
        err_bt->collect();
        return ReadFileStatus::Nullptr;
    }

    i32 fd = -1;
    sys::OpenStatus const open_status =
        sys::open(err_bt, path.ptr(), sys::O_RDONLY, 0, &fd);
    if (sys::OpenStatus::Ok != open_status) [[unlikely]] {
        return ReadFileStatus::OpenFail;
    }
    if (fd == -1) [[unlikely]] {
        err_bt->collect();
        return ReadFileStatus::UnexpectedErr;
    }

    statx::StatX statx;
    __builtin_memset(&statx, 0, sizeof(statx));
    sys::StatXStatus const statx_status = sys::statx(err_bt, fd, (u8 const *)"",
                                              sys::AT_EMPTY_PATH,
                                              statx::STATX_SIZE, &statx));
    if (sys::StatXStatus::Ok != statx_status) [[unlikely]] {
        (void)sys::close(nullptr, fd);
        return ReadFileStatus::StatXFail;
    }

    if ((statx.stx_mask & statx::STATX_SIZE) == 0) [[unlikely]] {
        (void)sys::close(nullptr, fd);
        err_bt->collect();
        return ReadFileStatus::UnexpectedErr;
    }

    u64 const file_size = statx.stx_size;

    AllocStatus const alloc_status =
        alloc->aligned_alloc<u8>(err_bt, align, file_size, out);
    if (AllocStatus::Ok != alloc_status) [[unlikely]] {
        (void)sys::close(nullptr, fd);

        switch (alloc_status) {
        case AllocStatus::OutOfMemory: {
            return ReadFileStatus::OutOfMemory;
        }
        default: {
            return ReadFileStatus::AllocFail;
        }
        }
    }

    if (file_size != out.len()) [[unlikely]] {
        (void)sys::close(nullptr, fd);
        err_bt->collect();
        return ReadFileStatus::UnexpectedErr;
    }

    u64 n_read = 0;
    while (n_read < file_size) {
        u64 nr = 0;
        sys::ReadStatus const read_status =
            sys::read(err_bt, fd, out->ptr(), file_size, &nr);
        if (sys::ReadStatus::Ok != read_status) [[unlikely]] {
            (void)sys::close(nullptr, fd);
            return ReadFileStatus::ReadFail;
        }

        if (nr == 0) {
            (void)sys::close(nullptr, fd);
            err_bt->collect();
            return ReadFileStatus::ShortRead;
        }

        bool overflow = false;
        n_read = add_u64(n_read, nr, &overflow);
        if (overflow || n_read > file_size) [[unlikely]] {
            (void)sys::close(nullptr, fd);
            err_bt->collect();
            return ReadFileStatus::UnexpectedErr;
        }
    }

    sys::CloseStatus const close_status = sys::close(err_bt, fd);
    if (sys::CloseStatus::Ok != close_status) [[unlikely]] {
        return ReadFileStatus::CloseFail;
    }

    return ReadFileStatus::Ok;
}

} // namespace io

} // namespace zx
