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

// Length of the NUL-terminated name within `max_len` bytes, or U64_MAX when the
// record does not contain a terminator.
static u64 dirent_name_len(u8 const *name, u64 max_len) {
    for (u64 i = 0; i < max_len; ++i) {
        if (name[i] == 0) {
            return i;
        }
    }
    return U64_MAX;
}

static bool dirent_name_equals(u8 const *name, u64 name_len,
                               char const *expected) {
    u64 const expected_len = (u64)__builtin_strlen(expected);
    if (name_len != expected_len) {
        return false;
    }
    for (u64 i = 0; i < name_len; ++i) {
        if (name[i] != (u8)expected[i]) {
            return false;
        }
    }
    return true;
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
    // The wrapper requires alignof(LinuxDirent64Header) so records can be cast
    // in place; a plain u8 array is only byte aligned.
    constexpr u64 BUF_LEN = 4096;
    alignas(alignof(sys::LinuxDirent64Header)) u8 buf[BUF_LEN];
    u64 n = 0;

    // A regular file is not a directory.
    i32 const file_fd = open_temporary_file(err_bt);
    n = 0;
    assert_with_trace(sys::GetDents64Status::ENotDir ==
                          sys::getdents64(err_bt, file_fd, buf, BUF_LEN, &n),
                      err_bt);
    assert(n == U64_MAX);

    // A closed file descriptor is rejected.
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, file_fd),
                      err_bt);
    n = 0;
    assert_with_trace(sys::GetDents64Status::EBadF ==
                          sys::getdents64(err_bt, file_fd, buf, BUF_LEN, &n),
                      err_bt);
    assert(n == U64_MAX);

    // Null arguments are rejected before reaching the kernel.
    assert_with_trace(sys::GetDents64Status::Nullptr ==
                          sys::getdents64(err_bt, -1, nullptr, BUF_LEN, &n),
                      err_bt);
    assert_with_trace(sys::GetDents64Status::Nullptr ==
                          sys::getdents64(err_bt, -1, buf, BUF_LEN, nullptr),
                      err_bt);

    // An unaligned buffer cannot be cast to the header type.
    assert_with_trace(sys::GetDents64Status::UnalignedBuf ==
                          sys::getdents64(err_bt, -1, buf + 1, BUF_LEN - 1, &n),
                      err_bt);

    i32 dir_fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, (u8 const *)".",
                                    sys::O_RDONLY | sys::O_DIRECTORY, 0,
                                    &dir_fd),
                      err_bt);

    // A count smaller than the smallest possible record (24 bytes) makes the
    // kernel return EINVAL. Use a separate descriptor: a failing getdents64 is
    // not guaranteed to leave the directory position untouched.
    i32 small_fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, (u8 const *)".",
                                    sys::O_RDONLY | sys::O_DIRECTORY, 0,
                                    &small_fd),
                      err_bt);
    n = 0;
    assert_with_trace(sys::GetDents64Status::EInval ==
                          sys::getdents64(err_bt, small_fd, buf, 8, &n),
                      err_bt);
    assert(n == U64_MAX);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, small_fd),
                      err_bt);

    // d_name starts right after the fixed 19-byte header even though sizeof()
    // reports 24 because of tail padding; d_reclen skips to the next record.
    constexpr u64 NAME_OFFSET =
        (u64) __builtin_offsetof(sys::LinuxDirent64Header, d_type) + 1;
    static_assert(NAME_OFFSET == 19);
    static_assert(NAME_OFFSET == sys::LINUX_DIRENT64_HEADER_SIZE);

    bool saw_dot = false;
    bool saw_dotdot = false;
    bool reached_eof = false;

    // The test runs from the repository root, a normal directory where "."
    // and ".." are always returned. Cap the scan so a broken kernel cannot
    // hang the test.
    for (u64 iter = 0; iter < 1024; ++iter) {
        n = 0;
        assert_with_trace(sys::GetDents64Status::Ok ==
                              sys::getdents64(err_bt, dir_fd, buf, BUF_LEN, &n),
                          err_bt);
        assert(n <= BUF_LEN);
        assert(n % 8 == 0);

        u64 off = 0;
        while (off < n) {
            sys::LinuxDirent64Header const *header =
                (sys::LinuxDirent64Header const *)(buf + off);
            u64 const reclen = (u64)header->d_reclen;

            // Smallest record: the 19-byte header, a one byte name and its
            // NUL, rounded up to 8 bytes.
            assert(reclen >= 24);
            assert(reclen % 8 == 0);
            assert(reclen <= n - off);

            u64 const name_max = reclen - NAME_OFFSET;
            u8 const *name = buf + off + NAME_OFFSET;
            u64 const name_len = dirent_name_len(name, name_max);
            assert(name_len != U64_MAX);

            if (dirent_name_equals(name, name_len, ".")) {
                saw_dot = true;
            } else if (dirent_name_equals(name, name_len, "..")) {
                saw_dotdot = true;
            }

            off += reclen;
        }

        assert(off == n);

        if (n == 0) {
            reached_eof = true;
            break;
        }
    }

    assert(reached_eof);
    assert(saw_dot);
    assert(saw_dotdot);

    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, dir_fd),
                      err_bt);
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
