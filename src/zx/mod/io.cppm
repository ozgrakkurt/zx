export module zx:io;
import :def;
import :arith;
import :backtrace;
import :sys;
import :slice;
import :alloc;
import :assert;
import :statx;
import :checked_strlen;
import :cursor;

export namespace zx {

namespace io {

inline void eprint_lossy(char const *message) {
    if (message == nullptr) {
        return;
    }

    u64 const len = __builtin_strlen(message);
    u64 n_written = 0;
    (void)sys::write(nullptr, sys::STDERR, (u8 const *)message, len,
                     &n_written);
    (void)n_written;
}

enum class [[nodiscard]] WriteAllStatus : u8_c {
    Ok = 0,
    UnexpectedErr,
    ShortWrite,
    EAgain,
    EBadF,
    EDestAddrReq,
    EDQuot,
    EFault,
    EFBig,
    EIntr,
    EInval,
    EIo,
    ENoSpc,
    EPerm,
    EPipe,
};

inline WriteAllStatus write_all(Backtrace *_Nullable err_bt, i32 fd,
                                Slice<u8> buf) {
    u64 n_written = 0;
    while (n_written < buf.len()) {
        u8 const *p = buf.offset_unsafe(n_written);
        u64 const to_write = sub_unsafe_u64(buf.len(), n_written);
        assert_dev(to_write > 0);

        u64 nw = 0;
        sys::WriteStatus const status =
            sys::write(err_bt, fd, p, to_write, &nw);
        if (sys::WriteStatus::Ok != status) [[unlikely]] {
            switch (status) {
            case sys::WriteStatus::EAgain: {
                return WriteAllStatus::EAgain;
            }
            case sys::WriteStatus::EBadF: {
                return WriteAllStatus::EBadF;
            }
            case sys::WriteStatus::EDestAddrReq: {
                return WriteAllStatus::EDestAddrReq;
            }
            case sys::WriteStatus::EDQuot: {
                return WriteAllStatus::EDQuot;
            }
            case sys::WriteStatus::EFault: {
                return WriteAllStatus::EFault;
            }
            case sys::WriteStatus::EFBig: {
                return WriteAllStatus::EFBig;
            }
            case sys::WriteStatus::EIntr: {
                return WriteAllStatus::EIntr;
            }
            case sys::WriteStatus::EInval: {
                return WriteAllStatus::EInval;
            }
            case sys::WriteStatus::EIo: {
                return WriteAllStatus::EIo;
            }
            case sys::WriteStatus::ENoSpc: {
                return WriteAllStatus::ENoSpc;
            }
            case sys::WriteStatus::EPerm: {
                return WriteAllStatus::EPerm;
            }
            case sys::WriteStatus::EPipe: {
                return WriteAllStatus::EPipe;
            }
            default: {
                return WriteAllStatus::UnexpectedErr;
            }
            }
        }

        if (nw == 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return WriteAllStatus::ShortWrite;
        }

        bool overflow = false;
        n_written = add_u64(nw, n_written, &overflow);

        if (overflow || n_written > buf.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return WriteAllStatus::UnexpectedErr;
        }
    }

    return WriteAllStatus::Ok;
}

enum class [[nodiscard]] ReadAllStatus : u8_c {
    Ok = 0,
    UnexpectedErr,
    ShortRead,
    EAgain,
    EBadF,
    EFault,
    EIntr,
    EInval,
    EIo,
    EIsDir,
};

inline ReadAllStatus read_all(Backtrace *_Nullable err_bt, i32 fd,
                              SliceMut<u8> buf) {
    u64 n_read = 0;
    while (n_read < buf.len()) {
        u8 *p = buf.offset_mut_unsafe(n_read);
        u64 to_read = sub_unsafe_u64(buf.len(), n_read);
        assert_dev(to_read > 0);

        u64 nr = 0;
        sys::ReadStatus const status = sys::read(err_bt, fd, p, to_read, &nr);
        if (sys::ReadStatus::Ok != status) [[unlikely]] {
            switch (status) {
            case sys::ReadStatus::EAgain: {
                return ReadAllStatus::EAgain;
            }
            case sys::ReadStatus::EBadF: {
                return ReadAllStatus::EBadF;
            }
            case sys::ReadStatus::EFault: {
                return ReadAllStatus::EFault;
            }
            case sys::ReadStatus::EIntr: {
                return ReadAllStatus::EIntr;
            }
            case sys::ReadStatus::EInval: {
                return ReadAllStatus::EInval;
            }
            case sys::ReadStatus::EIo: {
                return ReadAllStatus::EIo;
            }
            case sys::ReadStatus::EIsDir: {
                return ReadAllStatus::EIsDir;
            }
            default: {
                return ReadAllStatus::UnexpectedErr;
            }
            }
        }

        if (nr == 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return ReadAllStatus::ShortRead;
        }

        bool overflow = false;
        n_read = add_u64(nr, n_read, &overflow);

        if (overflow || n_read > buf.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return ReadAllStatus::UnexpectedErr;
        }
    }

    return ReadAllStatus::Ok;
}

inline void cleanup_file_(i32 fd) {
    if (fd != -1) {
        sys::CloseStatus const status = sys::close(nullptr, fd);
        assert_dev(sys::CloseStatus::Ok == status);
    }
}

enum class [[nodiscard]] LockFileStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    OpenFail,
    WouldBlock,
    LockFail,
};

// Opens `path` (creating it if needed) and takes an exclusive, non-blocking
// `flock` on it. The caller owns the returned descriptor and keeps it open for
// as long as the lock must be held.
inline LockFileStatus lock_file(Backtrace *_Nullable err_bt, CString path,
                                i32 *fd) {
    if (path.ptr() == nullptr || fd == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LockFileStatus::Nullptr;
    }

    *fd = -1;

    i32 opened_fd = -1;
    sys::OpenStatus const open_status =
        sys::open(err_bt, path.ptr(),
                  sys::O_RDWR | sys::O_CREAT | sys::O_CLOEXEC | sys::O_NOFOLLOW,
                  0666, &opened_fd);
    if (open_status != sys::OpenStatus::Ok) [[unlikely]] {
        return LockFileStatus::OpenFail;
    }
    if (opened_fd == -1) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LockFileStatus::UnexpectedErr;
    }

    sys::FlockStatus const lock_status =
        sys::flock(err_bt, opened_fd, sys::LOCK_EX | sys::LOCK_NB);
    if (lock_status != sys::FlockStatus::Ok) [[unlikely]] {
        cleanup_file_(opened_fd);
        if (lock_status == sys::FlockStatus::EWouldBlock) {
            return LockFileStatus::WouldBlock;
        }
        return LockFileStatus::LockFail;
    }

    *fd = opened_fd;
    return LockFileStatus::Ok;
}

enum class [[nodiscard]] WriteFileStatus : u8_c {
    Ok = 0,
    UnexpectedErr,
    OpenFail,
    WriteFail,
    PermissionDenied,
    CloseFail,
};

inline WriteFileStatus write_file(Backtrace *_Nullable err_bt, CString path,
                                  Slice<u8> buf) {
    i32 fd = -1;
    sys::OpenStatus const open_status =
        sys::open(err_bt, path.ptr(),
                  sys::O_WRONLY | sys::O_CREAT | sys::O_TRUNC, 0666, &fd);
    if (sys::OpenStatus::Ok != open_status) [[unlikely]] {
        if (open_status == sys::OpenStatus::EAcces) {
            return WriteFileStatus::PermissionDenied;
        } else {
            return WriteFileStatus::OpenFail;
        }
    }

    if (fd == -1) [[unlikely]] {
        Backtrace::collect(err_bt);
        return WriteFileStatus::UnexpectedErr;
    }

    WriteAllStatus const write_all_status = write_all(err_bt, fd, buf);
    if (WriteAllStatus::Ok != write_all_status) [[unlikely]] {
        cleanup_file_(fd);
        return WriteFileStatus::WriteFail;
    }

    sys::CloseStatus const close_status = sys::close(err_bt, fd);
    if (sys::CloseStatus::Ok != close_status) [[unlikely]] {
        return WriteFileStatus::CloseFail;
    }

    return WriteFileStatus::Ok;
}

enum class [[nodiscard]] ReadFileStatus : u8_c {
    Ok = 0,
    Nullptr,
    NotFound,
    UnexpectedErr,
    OpenFail,
    StatXFail,
    ReadFail,
    CloseFail,
    OutOfMemory,
    AllocFail,
};

inline ReadFileStatus read_file(Backtrace *_Nullable err_bt, CString path,
                                u16 align, Alloc *alloc, SliceMut<u8> *out) {
    if (alloc == nullptr || out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return ReadFileStatus::Nullptr;
    }

    i32 fd = -1;
    sys::OpenStatus const open_status =
        sys::open(err_bt, path.ptr(), sys::O_RDONLY, 0, &fd);
    if (sys::OpenStatus::Ok != open_status) [[unlikely]] {
        if (open_status == sys::OpenStatus::ENoEnt) {
            return ReadFileStatus::NotFound;
        }
        return ReadFileStatus::OpenFail;
    }
    if (fd == -1) [[unlikely]] {
        Backtrace::collect(err_bt);
        return ReadFileStatus::UnexpectedErr;
    }

    statx::StatX statx;
    __builtin_memset(&statx, 0, sizeof(statx));
    sys::StatXStatus const statx_status =
        sys::statx(err_bt, fd, (u8 const *)"", sys::AT_EMPTY_PATH,
                   statx::STATX_SIZE, &statx);
    if (sys::StatXStatus::Ok != statx_status) [[unlikely]] {
        cleanup_file_(fd);
        return ReadFileStatus::StatXFail;
    }

    if ((statx.stx_mask & statx::STATX_SIZE) == 0) [[unlikely]] {
        cleanup_file_(fd);
        Backtrace::collect(err_bt);
        return ReadFileStatus::UnexpectedErr;
    }

    u64 const file_size = statx.stx_size;
    u64 const initial_offset = alloc->offset();

    SliceMut<u8> buf;
    AllocStatus const alloc_status =
        alloc->aligned_alloc<u8>(err_bt, align, file_size, &buf);
    if (AllocStatus::Ok != alloc_status) [[unlikely]] {
        cleanup_file_(fd);

        switch (alloc_status) {
        case AllocStatus::OutOfMemory: {
            return ReadFileStatus::OutOfMemory;
        }
        default: {
            return ReadFileStatus::AllocFail;
        }
        }
    }

    if (file_size != buf.len()) [[unlikely]] {
        cleanup_file_(fd);
        assert_dev(AllocResizeStatus::Ok ==
                   alloc->resize(err_bt, initial_offset));
        Backtrace::collect(err_bt);
        return ReadFileStatus::UnexpectedErr;
    }

    ReadAllStatus const read_all_status = read_all(err_bt, fd, buf);
    if (ReadAllStatus::Ok != read_all_status) [[unlikely]] {
        cleanup_file_(fd);
        assert_dev(AllocResizeStatus::Ok ==
                   alloc->resize(err_bt, initial_offset));
        return ReadFileStatus::ReadFail;
    }

    sys::CloseStatus const close_status = sys::close(err_bt, fd);
    if (sys::CloseStatus::Ok != close_status) [[unlikely]] {
        assert_dev(AllocResizeStatus::Ok ==
                   alloc->resize(err_bt, initial_offset));
        return ReadFileStatus::CloseFail;
    }

    *out = buf;
    return ReadFileStatus::Ok;
}

enum class [[nodiscard]] DirEntryType : u8_c {
    Unknown = 0,
    Regular,
    Directory,
    Symlink,
    Other,
};

constexpr u8 DIR_ENTRY_NAME_LIMIT = U8_MAX;

struct DirEntry {
    // We use an inline buffer here because we don't want to complicate
    // lifetimes. Seems like, if we use a Slice here we will have to take an
    // Alloc param or we will have to
    //   invalidate the slice every time next is called. This seems dangerous
    //   since the caller might miss this detail and call next after they have
    //   passed this name to some other part of the program that doesn't expect
    //   it to get invalidated.
    u8 name[DIR_ENTRY_NAME_LIMIT];
    u32 name_len;
    DirEntryType type;
};

inline DirEntryType dir_entry_type_from_raw_(u8 d_type) {
    switch (d_type) {
    case sys::DT_UNKNOWN: {
        return DirEntryType::Unknown;
    }
    case sys::DT_REG: {
        return DirEntryType::Regular;
    }
    case sys::DT_DIR: {
        return DirEntryType::Directory;
    }
    case sys::DT_LNK: {
        return DirEntryType::Symlink;
    }
    default: {
        return DirEntryType::Other;
    }
    }
}

enum class [[nodiscard]] DirIterStatus : u8_c {
    Ok = 0,
    Nullptr,
    Finished,
    ReadFail,
    BadEntry,
    InvalidInput,
    UnexpectedErr,
    UnalignedBuffer,
    AlreadyFailed,
};

// Reads directory entries one at a time from a caller-provided fd using a
// caller-provided scratch buffer.
struct DirIter {
    i32 m_fd;
    SliceMut<u8> m_buf;
    Cursor m_cursor;
    bool m_is_finished;
    bool m_is_failed;

    inline static DirIterStatus init(Backtrace *_Nullable err_bt, i32 fd,
                                     SliceMut<u8> scratch_buffer,
                                     DirIter *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return DirIterStatus::Nullptr;
        }
        if (fd <= -1) [[unlikely]] {
            Backtrace::collect(err_bt);
            return DirIterStatus::InvalidInput;
        }
        if (!__builtin_is_aligned(scratch_buffer.ptr(),
                                  alignof(sys::LinuxDirent64Header)))
            [[unlikely]] {
            Backtrace::collect(err_bt);
            return DirIterStatus::UnalignedBuffer;
        }

        *out = DirIter{
            .m_fd = fd,
            .m_buf = scratch_buffer,
            .m_cursor = Cursor::init(Slice<u8>::init_dangling()),
            .m_is_finished = false,
            .m_is_failed = false,
        };
        return DirIterStatus::Ok;
    }

    inline DirIterStatus next(Backtrace *_Nullable err_bt, DirEntry *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            this->m_is_failed = true;
            return DirIterStatus::Nullptr;
        }

        if (this->m_is_failed) {
            return DirIterStatus::AlreadyFailed;
        }

        if (this->m_is_finished) {
            return DirIterStatus::Finished;
        }

        while (true) {
            if (this->m_cursor.is_finished()) {
                // Get more data from the syscall.
                u64 n_read_bytes = 0;
                sys::GetDents64Status const getdents_status =
                    sys::getdents64(err_bt, this->m_fd, this->m_buf.ptr(),
                                    this->m_buf.len(), &n_read_bytes);
                if (sys::GetDents64Status::Ok != getdents_status) [[unlikely]] {
                    this->m_is_failed = true;
                    return DirIterStatus::ReadFail;
                }
                if (n_read_bytes == 0) {
                    this->m_cursor = Cursor::init(Slice<u8>::init_dangling());
                    this->m_is_finished = true;
                    return DirIterStatus::Finished;
                }
                if (n_read_bytes > this->m_buf.len()) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    this->m_is_failed = true;
                    return DirIterStatus::UnexpectedErr;
                }

                Slice<u8> raw;
                if (SliceStatus::Ok !=
                    this->m_buf.as_const().slice(err_bt, 0, n_read_bytes, &raw))
                    [[unlikely]] {
                    this->m_is_failed = true;
                    return DirIterStatus::BadEntry;
                }
                this->m_cursor = Cursor::init(raw);
            }

            sys::LinuxDirent64Header header;
            SliceMut<u8> const header_buf = SliceMut<u8>::init_unsafe(
                (u8 *)&header, sys::LINUX_DIRENT64_HEADER_SIZE);
            if (Cursor::Status::Ok !=
                this->m_cursor.read_buf_into(err_bt, header_buf)) [[unlikely]] {
                this->m_is_failed = true;
                return DirIterStatus::BadEntry;
            }

            u64 const reclen = header.d_reclen;
            u8 const d_type = header.d_type;

            if (reclen < sys::LINUX_DIRENT64_HEADER_SIZE) [[unlikely]] {
                Backtrace::collect(err_bt);
                this->m_is_failed = true;
                return DirIterStatus::BadEntry;
            }

            if (!__builtin_is_aligned(
                    reclen, alignof(sys::LinuxDirent64Header))) [[unlikely]] {
                Backtrace::collect(err_bt);
                this->m_is_failed = true;
                return DirIterStatus::BadEntry;
            }

            u64 const name_max =
                sub_unsafe_u64(reclen, sys::LINUX_DIRENT64_HEADER_SIZE);
            Slice<u8> name_slice;
            if (Cursor::Status::Ok !=
                this->m_cursor.read_buf(err_bt, name_max, &name_slice))
                [[unlikely]] {
                this->m_is_failed = true;
                return DirIterStatus::BadEntry;
            }

            u64 name_len = 0;
            if (CheckedStrlenStatus::Ok !=
                checked_strlen(err_bt, name_slice.ptr(), name_slice.len(),
                               &name_len)) [[unlikely]] {
                this->m_is_failed = true;
                return DirIterStatus::BadEntry;
            }

            if (name_len == 0) [[unlikely]] {
                Backtrace::collect(err_bt);
                return DirIterStatus::BadEntry;
            }

            u8 first_char = 0;
            if (SliceStatus::Ok != name_slice.read(err_bt, 0, &first_char))
                [[unlikely]] {
                this->m_is_failed = true;
                return DirIterStatus::BadEntry;
            }
            if (first_char == '.') {
                if (name_len == 1) {
                    continue;
                }
                if (name_len == 2) {
                    u8 second_char = 0;
                    if (SliceStatus::Ok !=
                        name_slice.read(err_bt, 1, &second_char)) [[unlikely]] {
                        this->m_is_failed = true;
                        return DirIterStatus::BadEntry;
                    }
                    if (second_char == '.') {
                        continue;
                    }
                }
            }

            if (name_len > DIR_ENTRY_NAME_LIMIT) [[unlikely]] {
                Backtrace::collect(err_bt);
                this->m_is_failed = true;
                return DirIterStatus::BadEntry;
            }

            __builtin_memset(out, 0, sizeof(*out));

            // safe because we checked it is <= DIR_ENTRY_NAME_LIMIT
            static_assert(U32_MAX > DIR_ENTRY_NAME_LIMIT);
            out->name_len = u64_to_u32_unsafe(name_len);
            out->type = dir_entry_type_from_raw_(d_type);
            static_assert(sizeof(out->name) == DIR_ENTRY_NAME_LIMIT);

            SliceMut<u8> entry_name_dst =
                SliceMut<u8>::init_unsafe(out->name, name_len);

            Slice<u8> name_src;
            if (SliceStatus::Ok !=
                name_slice.slice(err_bt, 0, name_len, &name_src)) [[unlikely]] {
                this->m_is_failed = true;
                return DirIterStatus::BadEntry;
            }

            if (SliceMemcpyStatus::Ok !=
                entry_name_dst.memcpy_from(err_bt, name_src)) [[unlikely]] {
                this->m_is_failed = true;
                return DirIterStatus::UnexpectedErr;
            }

            return DirIterStatus::Ok;
        }
    }
};

} // namespace io

} // namespace zx
