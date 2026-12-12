import zx;

using namespace zx;

static i32 open_temporary_file(Backtrace *err_bt) {
    u8 fmt_buf[64];
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(fmt_buf, sizeof(fmt_buf)));

    bool fmt_overflow = false;

    fmt.push_cstr_unsafe("/tmp/", &fmt_overflow);

    u64 seed = 0;
    u64 n_read = 0;
    assert_with_trace(
        sys::GetRandomStatus::Ok ==
            sys::getrandom(err_bt, (u8 *)&seed, sizeof(seed), 0, &n_read),
        err_bt);
    assert(n_read == sizeof(seed));
    Xoshiro256 rand = Xoshiro256::init(seed);
    u128 uuid = uuid_v4::generate(&rand);

    uuid_v4::print(uuid, false, &fmt, &fmt_overflow);
    fmt.push_char(0, &fmt_overflow);

    assert(!fmt_overflow);

    u8 const *path = fmt.written().ptr();
    u64 const path_len = __builtin_strlen((char const *)path);
    assert(sub_unsafe_u64(fmt.written().len(), 1) == path_len);

    i32 fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, path, sys::O_RDWR | sys::O_CREAT,
                                    sys::S_IWUSR | sys::S_IRUSR, &fd),
                      err_bt);
    assert(fd != -1);

    assert_with_trace(sys::UnlinkAtStatus::Ok ==
                          sys::unlink_at(err_bt, sys::AT_FDCWD, path, 0),
                      err_bt);

    return fd;
}

static void test_mmap(Backtrace *err_bt) {
    i32 const fd = open_temporary_file(err_bt);

    u64 const len = 4096;

    assert_with_trace(
        sys::FTruncateStatus::Ok == sys::ftruncate(err_bt, fd, len), err_bt);

    u8 *addr = nullptr;
    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::mmap(err_bt, nullptr, len, sys::PROT_NONE,
                                    sys::MAP_SHARED, fd, 0, &addr),
                      err_bt);
    assert(addr != nullptr);

    assert_with_trace(
        sys::MProtectStatus::Ok ==
            sys::mprotect(err_bt, addr, len, sys::PROT_READ | sys::PROT_WRITE),
        err_bt);

    SliceMut<u8> slice = SliceMut<u8>::init_unsafe(addr, len);
    slice.write_unsafe(3069, 69);

    assert(slice.read_unsafe(3069) == 69);

    assert_with_trace(sys::MMapStatus::Ok == sys::munmap(err_bt, addr, len),
                      err_bt);
}

static void test_file(Backtrace *err_bt) {
    i32 const fd = open_temporary_file(err_bt);

    u64 const file_size = 5000;

    assert_with_trace(sys::FTruncateStatus::Ok ==
                          sys::ftruncate(err_bt, fd, file_size),
                      err_bt);

    constexpr u64 data_len = 1020;

    u8 data_buf[data_len];
    SliceMut<u8> data = SliceMut<u8>::init_unsafe(data_buf, sizeof(data_buf));

    Xoshiro256 rand = Xoshiro256::init(1131);
    rand.fill(data);

    i64 offset = 0;
    assert_with_trace(sys::LSeekStatus::Ok ==
                          sys::lseek(err_bt, fd, 2000, sys::SEEK_SET, &offset),
                      err_bt);
    assert(offset == 2000);

    u64 n = 0;
    assert_with_trace(sys::WriteStatus::Ok ==
                          sys::write(err_bt, fd, data.ptr(), data.len(), &n),
                      err_bt);
    assert(n == data.len());

    u8 out_buf[data_len];
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));

    // read from improper position, the cursor on the file is pointing to 2000 +
    // out.len() since we just did a write that advanced the cursor.
    n = 0;
    assert_with_trace(sys::ReadStatus::Ok ==
                          sys::read(err_bt, fd, out.ptr(), out.len(), &n),
                      err_bt);
    assert(n == out.len());

    assert(out.memcmp_unsafe(data) != 0);

    // seek to proper position
    assert_with_trace(sys::LSeekStatus::Ok ==
                          sys::lseek(err_bt, fd, 2000, sys::SEEK_SET, &offset),
                      err_bt);
    assert(offset == 2000);

    n = 0;
    assert_with_trace(sys::ReadStatus::Ok ==
                          sys::read(err_bt, fd, out.ptr(), out.len(), &n),
                      err_bt);
    assert(n == out.len());

    assert(out.memcmp_unsafe(data) == 0);

    statx::StatX statx;
    __builtin_memset(&statx, 0, sizeof(statx));
    assert_with_trace(sys::StatXStatus::Ok ==
                          sys::statx(err_bt, fd, (u8 const *)"",
                                     sys::AT_EMPTY_PATH, statx::STATX_MODE,
                                     &statx),
                      err_bt);
    assert(statx.stx_size == file_size);
    assert((statx.stx_mask & statx::STATX_MODE) != 0);

    rand.fill(data);
    rand.fill(out);

    u64 const p_offset = 1269;

    n = 0;
    assert_with_trace(
        sys::PWriteStatus::Ok ==
            sys::pwrite(err_bt, fd, data.ptr(), data.len(), p_offset, &n),
        err_bt);
    assert(n == data.len());

    // read from wrong offset
    n = 0;
    assert_with_trace(sys::PReadStatus::Ok == sys::pread(err_bt, fd, out.ptr(),
                                                         out.len(),
                                                         p_offset + 3, &n),
                      err_bt);
    assert(n == out.len());

    assert(out.memcmp_unsafe(data) != 0);

    // read from right offset
    n = 0;
    assert_with_trace(sys::PReadStatus::Ok == sys::pread(err_bt, fd, out.ptr(),
                                                         out.len(), p_offset,
                                                         &n),
                      err_bt);
    assert(n == out.len());

    assert(out.memcmp_unsafe(data) == 0);
}

static void test_getdents64(Backtrace *err_bt) {
    i32 dir_fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, (u8 const *)"/tmp",
                                    sys::O_RDONLY | sys::O_DIRECTORY, 0,
                                    &dir_fd),
                      err_bt);

    constexpr u64 BUF_SIZE = 4096;
    alignas(8) u8 buf[BUF_SIZE];

    // A buffer smaller than a single entry is rejected while entries are still
    // pending. At end of directory the kernel reports zero instead.
    u64 n_read = 0;
    assert_with_trace(sys::GetDents64Status::EInval ==
                          sys::getdents64(err_bt, dir_fd, buf, 16, &n_read),
                      err_bt);
    assert(n_read == U64_MAX);

    bool saw_dot = false;
    bool saw_dotdot = false;

    while (true) {
        n_read = 0;
        assert_with_trace(
            sys::GetDents64Status::Ok ==
                sys::getdents64(err_bt, dir_fd, buf, (u32)sizeof(buf), &n_read),
            err_bt);
        assert(n_read <= sizeof(buf));

        // Zero only signals end of directory.
        if (n_read == 0) {
            break;
        }

        // The kernel fills the buffer with records whose d_reclen keeps every
        // entry 8-byte aligned and covers its own d_name.
        u64 offset = 0;
        while (offset < n_read) {
            assert(n_read - offset >= sizeof(sys::LinuxDirent64));

            sys::LinuxDirent64 const *entry =
                (sys::LinuxDirent64 const *)(buf + offset);
            assert(entry->d_reclen >= sizeof(sys::LinuxDirent64));
            assert(entry->d_reclen % 8 == 0);
            assert(offset + entry->d_reclen <= n_read);

            u64 const name_cap = (u64)entry->d_reclen -
                                 __builtin_offsetof(sys::LinuxDirent64, d_name);
            u64 name_len = 0;
            while (name_len < name_cap && entry->d_name[name_len] != 0) {
                name_len++;
            }
            assert(name_len < name_cap);

            if (name_len == 1 && entry->d_name[0] == '.') {
                saw_dot = true;
            } else if (name_len == 2 && entry->d_name[0] == '.' &&
                       entry->d_name[1] == '.') {
                saw_dotdot = true;
            }

            switch (entry->d_type) {
            case sys::DT_UNKNOWN:
            case sys::DT_FIFO:
            case sys::DT_CHR:
            case sys::DT_DIR:
            case sys::DT_BLK:
            case sys::DT_REG:
            case sys::DT_LNK:
            case sys::DT_SOCK:
            case sys::DT_WHT: {
                break;
            }
            default: {
                assert(false);
            }
            }

            offset += entry->d_reclen;
        }
        assert(offset == n_read);
    }

    assert(saw_dot);
    assert(saw_dotdot);

    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, dir_fd),
                      err_bt);

    // A regular file is not a directory.
    i32 const file_fd = open_temporary_file(err_bt);
    n_read = 0;
    assert_with_trace(
        sys::GetDents64Status::ENotDir ==
            sys::getdents64(err_bt, file_fd, buf, (u32)sizeof(buf), &n_read),
        err_bt);
    assert(n_read == U64_MAX);

    // An invalid fd is rejected.
    n_read = 0;
    assert_with_trace(
        sys::GetDents64Status::EBadF ==
            sys::getdents64(err_bt, -1, buf, (u32)sizeof(buf), &n_read),
        err_bt);
    assert(n_read == U64_MAX);

    // Null required arguments are reported.
    assert(sys::GetDents64Status::Nullptr ==
           sys::getdents64(err_bt, -1, nullptr, (u32)sizeof(buf), &n_read));
    assert(sys::GetDents64Status::Nullptr ==
           sys::getdents64(err_bt, -1, buf, (u32)sizeof(buf), nullptr));
}

static void test_getrusage(Backtrace *err_bt) {
    sys::RUsage usage;
    assert_with_trace(sys::GetRUsageStatus::Ok ==
                          sys::getrusage(err_bt, sys::RUSAGE_SELF, &usage),
                      err_bt);

    // The process has been running long enough to have a non-zero resident
    // set, and microsecond fields must be normalized.
    assert(usage.ru_maxrss > 0);
    assert(usage.ru_utime.tv_usec >= 0);
    assert(usage.ru_utime.tv_usec < 1000000);
    assert(usage.ru_stime.tv_usec >= 0);
    assert(usage.ru_stime.tv_usec < 1000000);

    assert_with_trace(sys::GetRUsageStatus::Ok ==
                          sys::getrusage(err_bt, sys::RUSAGE_THREAD, &usage),
                      err_bt);

    // An invalid `who` is rejected and the output is left zeroed.
    assert_with_trace(sys::GetRUsageStatus::EInval ==
                          sys::getrusage(err_bt, 2, &usage),
                      err_bt);
    assert(usage.ru_maxrss == 0);
    assert(usage.ru_utime.tv_sec == 0);
    assert(usage.ru_utime.tv_usec == 0);
}

static void test_ioctl(Backtrace *err_bt) {
    i32 const fd = open_temporary_file(err_bt);

    // FIOCLEX is handled by the VFS for every file type, so it succeeds
    // regardless of the underlying filesystem. The request code comes from
    // <sys/ioctl.h>.
    constexpr u64 FIOCLEX = 0x5451;
    i64 ret = -1;
    assert_with_trace(sys::IoCtlStatus::Ok ==
                          sys::ioctl(err_bt, fd, FIOCLEX, 0, &ret),
                      err_bt);
    assert(ret == 0);

    // ENOTTY means the request does not apply to this fd's object kind; it
    // does not mean the fd is invalid.
    ret = 0;
    assert_with_trace(sys::IoCtlStatus::ENotTy ==
                          sys::ioctl(err_bt, fd, 0xDEADBEEF, 0, &ret),
                      err_bt);
    assert(ret == -1);

    ret = 0;
    assert_with_trace(sys::IoCtlStatus::EBadF ==
                          sys::ioctl(err_bt, -1, FIOCLEX, 0, &ret),
                      err_bt);
    assert(ret == -1);

    assert_with_trace(sys::IoCtlStatus::Nullptr ==
                          sys::ioctl(err_bt, fd, FIOCLEX, 0, nullptr),
                      err_bt);
}

int main() {
    Backtrace err_bt = Backtrace::init();

    test_mmap(&err_bt);
    test_file(&err_bt);
    test_getdents64(&err_bt);
    test_getrusage(&err_bt);
    test_ioctl(&err_bt);
}
