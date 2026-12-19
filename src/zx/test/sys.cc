import zx;

using namespace zx;

// Writes a unique "/tmp/<32 hex digits>" NUL-terminated path into `buf`.
static void make_tmp_path(u8 *buf, u64 buf_len, Backtrace *err_bt) {
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(buf, buf_len));

    bool fmt_overflow = false;

    fmt.push_cstr_unsafe("/tmp/", &fmt_overflow);

    Xoshiro256 rand;
    assert_with_trace(Xoshiro256::InitFromSysStatus::Ok ==
                          Xoshiro256::init_from_sys(err_bt, &rand),
                      err_bt);

    u128 id = 0;
    rand.fill(SliceMut<u8>::init_from_ptr_unsafe<u128>(&id));

    u8 hex_buf[sizeof(u128) * 2];
    u64 hex_len = 0;
    assert_with_trace(
        hex::EncodeStatus::Ok ==
            hex::encode(err_bt, Slice<u8>::init_from_ptr_unsafe<u128>(&id),
                        SliceMut<u8>::init_unsafe(hex_buf, sizeof(hex_buf)),
                        &hex_len),
        err_bt);
    assert(hex_len == sizeof(hex_buf));

    fmt.push_str(Slice<u8>::init_unsafe(hex_buf, hex_len), &fmt_overflow);
    fmt.push_char(0, &fmt_overflow);

    assert(!fmt_overflow);

    u8 const *path = fmt.written().ptr();
    u64 const path_len = __builtin_strlen((char const *)path);
    assert(sub_unsafe_u64(fmt.written().len(), 1) == path_len);
}

static i32 open_temporary_file(Backtrace *err_bt) {
    u8 fmt_buf[64];
    make_tmp_path(fmt_buf, sizeof(fmt_buf), err_bt);
    u8 const *path = fmt_buf;

    i32 fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, path, sys::O_RDWR | sys::O_CREAT,
                                    sys::S_IWUSR | sys::S_IRUSR, &fd),
                      err_bt);
    assert(fd != -1);

    assert_with_trace(sys::UnlinkAtStatus::Ok ==
                          sys::unlinkat(err_bt, sys::AT_FDCWD, path, 0),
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

static void test_mkdirat(Backtrace *err_bt) {
    u8 dir_buf[64];
    make_tmp_path(dir_buf, sizeof(dir_buf), err_bt);
    u8 const *dir = dir_buf;

    u8 child_buf[128];
    Fmt child_fmt =
        Fmt::init(SliceMut<u8>::init_unsafe(child_buf, sizeof(child_buf)));
    bool overflow = false;
    child_fmt.push_cstr_unsafe((char const *)dir, &overflow);
    child_fmt.push_cstr_unsafe("/child", &overflow);
    child_fmt.push_char('\0', &overflow);
    assert(!overflow);
    u8 const *child = child_fmt.written().ptr();

    assert_with_trace(
        sys::MkdirAtStatus::ENoEnt ==
            sys::mkdirat(err_bt, sys::AT_FDCWD, child, sys::S_IRWXU),
        err_bt);
    assert_with_trace(
        sys::MkdirAtStatus::Nullptr ==
            sys::mkdirat(err_bt, sys::AT_FDCWD, nullptr, sys::S_IRWXU),
        err_bt);
    assert_with_trace(sys::MkdirAtStatus::EBadF ==
                          sys::mkdirat(err_bt, -1, (u8 const *)"relative_child",
                                       sys::S_IRWXU),
                      err_bt);
    assert_with_trace(sys::MkdirAtStatus::Ok == sys::mkdirat(err_bt,
                                                             sys::AT_FDCWD, dir,
                                                             sys::S_IRWXU),
                      err_bt);
    assert_with_trace(
        sys::MkdirAtStatus::EExist ==
            sys::mkdirat(err_bt, sys::AT_FDCWD, dir, sys::S_IRWXU),
        err_bt);
    assert_with_trace(
        sys::UnlinkAtStatus::Ok ==
            sys::unlinkat(err_bt, sys::AT_FDCWD, dir, sys::AT_REMOVEDIR),
        err_bt);
}

static void test_unlinkat_dir(Backtrace *err_bt) {
    u8 dir_buf[64];
    make_tmp_path(dir_buf, sizeof(dir_buf), err_bt);
    u8 const *dir = dir_buf;

    u8 child_buf[128];
    Fmt child_fmt =
        Fmt::init(SliceMut<u8>::init_unsafe(child_buf, sizeof(child_buf)));
    bool overflow = false;
    child_fmt.push_cstr_unsafe((char const *)dir, &overflow);
    child_fmt.push_cstr_unsafe("/child", &overflow);
    child_fmt.push_char('\0', &overflow);
    assert(!overflow);
    u8 const *child = child_fmt.written().ptr();

    assert_with_trace(
        sys::UnlinkAtStatus::Nullptr ==
            sys::unlinkat(err_bt, sys::AT_FDCWD, nullptr, sys::AT_REMOVEDIR),
        err_bt);
    assert_with_trace(sys::UnlinkAtStatus::EInval ==
                          sys::unlinkat(err_bt, sys::AT_FDCWD, (u8 const *)".",
                                        sys::AT_REMOVEDIR),
                      err_bt);
    assert_with_trace(
        sys::UnlinkAtStatus::ENoEnt ==
            sys::unlinkat(err_bt, sys::AT_FDCWD, dir, sys::AT_REMOVEDIR),
        err_bt);

    assert_with_trace(sys::MkdirAtStatus::Ok == sys::mkdirat(err_bt,
                                                             sys::AT_FDCWD, dir,
                                                             sys::S_IRWXU),
                      err_bt);

    i32 fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, child, sys::O_WRONLY | sys::O_CREAT,
                                    sys::S_IRWXU, &fd),
                      err_bt);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, fd), err_bt);

    assert_with_trace(
        sys::UnlinkAtStatus::ENotEmpty ==
            sys::unlinkat(err_bt, sys::AT_FDCWD, dir, sys::AT_REMOVEDIR),
        err_bt);
    assert_with_trace(
        sys::UnlinkAtStatus::ENotDir ==
            sys::unlinkat(err_bt, sys::AT_FDCWD, child, sys::AT_REMOVEDIR),
        err_bt);

    assert_with_trace(sys::UnlinkAtStatus::Ok ==
                          sys::unlinkat(err_bt, sys::AT_FDCWD, child, 0),
                      err_bt);
    assert_with_trace(
        sys::UnlinkAtStatus::Ok ==
            sys::unlinkat(err_bt, sys::AT_FDCWD, dir, sys::AT_REMOVEDIR),
        err_bt);
    assert_with_trace(
        sys::UnlinkAtStatus::ENoEnt ==
            sys::unlinkat(err_bt, sys::AT_FDCWD, dir, sys::AT_REMOVEDIR),
        err_bt);
}

static void test_openat2(Backtrace *err_bt) {
    u8 file_buf[64];
    make_tmp_path(file_buf, sizeof(file_buf), err_bt);
    u8 const *file = file_buf;

    sys::OpenHow create_how = {
        .flags = (u64)sys::O_RDWR | (u64)sys::O_CREAT | (u64)sys::O_EXCL,
        .mode = (u64)(sys::S_IWUSR | sys::S_IRUSR),
        .resolve = 0,
    };

    i32 fd = -1;
    assert_with_trace(sys::OpenAt2Status::Nullptr ==
                          sys::openat2(err_bt, sys::AT_FDCWD, nullptr,
                                       &create_how, sizeof(create_how), &fd),
                      err_bt);
    assert_with_trace(sys::OpenAt2Status::Nullptr ==
                          sys::openat2(err_bt, sys::AT_FDCWD, file, nullptr,
                                       sizeof(create_how), &fd),
                      err_bt);
    assert_with_trace(sys::OpenAt2Status::Nullptr ==
                          sys::openat2(err_bt, sys::AT_FDCWD, file, &create_how,
                                       sizeof(create_how), nullptr),
                      err_bt);

    assert_with_trace(sys::OpenAt2Status::Ok ==
                          sys::openat2(err_bt, sys::AT_FDCWD, file, &create_how,
                                       sizeof(create_how), &fd),
                      err_bt);
    assert(fd != -1);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, fd), err_bt);

    sys::OpenHow read_how = {
        .flags = (u64)sys::O_RDONLY,
        .mode = 0,
        .resolve = 0,
    };

    // A size smaller than any known open_how version is rejected.
    fd = -1;
    assert_with_trace(sys::OpenAt2Status::EInval ==
                          sys::openat2(err_bt, sys::AT_FDCWD, file, &read_how,
                                       sizeof(read_how) - 1, &fd),
                      err_bt);
    assert(fd == -1);

    // Unknown flags are rejected instead of being ignored like in open(2).
    sys::OpenHow unknown_flag_how = {
        .flags = u64{1} << 62,
        .mode = 0,
        .resolve = 0,
    };
    fd = -1;
    assert_with_trace(sys::OpenAt2Status::EInval ==
                          sys::openat2(err_bt, sys::AT_FDCWD, file,
                                       &unknown_flag_how,
                                       sizeof(unknown_flag_how), &fd),
                      err_bt);
    assert(fd == -1);

    // A nonzero mode requires O_CREAT or O_TMPFILE.
    sys::OpenHow bad_mode_how = {
        .flags = (u64)sys::O_RDONLY,
        .mode = (u64)sys::S_IRUSR,
        .resolve = 0,
    };
    fd = -1;
    assert_with_trace(sys::OpenAt2Status::EInval ==
                          sys::openat2(err_bt, sys::AT_FDCWD, file,
                                       &bad_mode_how, sizeof(bad_mode_how),
                                       &fd),
                      err_bt);
    assert(fd == -1);

    // A nonzero extension beyond the known open_how version yields E2BIG.
    struct OpenHowWithExtension {
        sys::OpenHow how;
        u64 extension;
    };
    OpenHowWithExtension extended = {
        .how = {.flags = (u64)sys::O_RDONLY, .mode = 0, .resolve = 0},
        .extension = 1,
    };
    fd = -1;
    assert_with_trace(sys::OpenAt2Status::E2Big ==
                          sys::openat2(err_bt, sys::AT_FDCWD, file,
                                       &extended.how, sizeof(extended), &fd),
                      err_bt);
    assert(fd == -1);

    // Missing paths still report ENOENT.
    u8 missing_buf[64];
    make_tmp_path(missing_buf, sizeof(missing_buf), err_bt);
    fd = -1;
    assert_with_trace(sys::OpenAt2Status::ENoEnt ==
                          sys::openat2(err_bt, sys::AT_FDCWD, missing_buf,
                                       &read_how, sizeof(read_how), &fd),
                      err_bt);
    assert(fd == -1);

    // RESOLVE_NO_MAGICLINKS rejects proc magic links.
    sys::OpenHow no_magic_how = {
        .flags = (u64)sys::O_RDONLY,
        .mode = 0,
        .resolve = sys::RESOLVE_NO_MAGICLINKS,
    };
    fd = -1;
    assert_with_trace(
        sys::OpenAt2Status::ELoop ==
            sys::openat2(err_bt, sys::AT_FDCWD, (u8 const *)"/proc/self/exe",
                         &no_magic_how, sizeof(no_magic_how), &fd),
        err_bt);
    assert(fd == -1);

    // RESOLVE_BENEATH rejects an absolute path.
    sys::OpenHow beneath_how = {
        .flags = (u64)sys::O_RDONLY,
        .mode = 0,
        .resolve = sys::RESOLVE_BENEATH,
    };
    fd = -1;
    assert_with_trace(sys::OpenAt2Status::EXDev ==
                          sys::openat2(err_bt, sys::AT_FDCWD, file,
                                       &beneath_how, sizeof(beneath_how), &fd),
                      err_bt);
    assert(fd == -1);

    // OPENAT2_REGULAR rejects a directory.
    sys::OpenHow regular_how = {
        .flags = (u64)sys::O_RDONLY | sys::OPENAT2_REGULAR,
        .mode = 0,
        .resolve = 0,
    };
    fd = -1;
    assert_with_trace(sys::OpenAt2Status::EFType ==
                          sys::openat2(err_bt, sys::AT_FDCWD,
                                       (u8 const *)"/tmp", &regular_how,
                                       sizeof(regular_how), &fd),
                      err_bt);
    assert(fd == -1);

    // A relative path is resolved against dirfd.
    i32 dir_fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, (u8 const *)"/tmp",
                                    sys::O_RDONLY | sys::O_DIRECTORY, 0,
                                    &dir_fd),
                      err_bt);
    u8 const *file_name = file + 5;
    fd = -1;
    assert_with_trace(sys::OpenAt2Status::Ok ==
                          sys::openat2(err_bt, dir_fd, file_name, &beneath_how,
                                       sizeof(beneath_how), &fd),
                      err_bt);
    assert(fd != -1);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, fd), err_bt);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, dir_fd),
                      err_bt);

    // O_TMPFILE works through openat2.
    sys::OpenHow tmpfile_how = {
        .flags = (u64)sys::O_TMPFILE | (u64)sys::O_RDWR,
        .mode = (u64)(sys::S_IWUSR | sys::S_IRUSR),
        .resolve = 0,
    };
    fd = -1;
    assert_with_trace(sys::OpenAt2Status::Ok ==
                          sys::openat2(err_bt, sys::AT_FDCWD,
                                       (u8 const *)"/tmp", &tmpfile_how,
                                       sizeof(tmpfile_how), &fd),
                      err_bt);
    assert(fd != -1);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, fd), err_bt);

    assert_with_trace(sys::UnlinkAtStatus::Ok ==
                          sys::unlinkat(err_bt, sys::AT_FDCWD, file, 0),
                      err_bt);
}

static void test_linkat(Backtrace *err_bt) {
    u8 src_buf[64];
    make_tmp_path(src_buf, sizeof(src_buf), err_bt);
    u8 const *src = src_buf;

    u8 link_buf[64];
    make_tmp_path(link_buf, sizeof(link_buf), err_bt);
    u8 const *link = link_buf;

    // Create the source file and write some data to it.
    i32 fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, src, sys::O_RDWR | sys::O_CREAT,
                                    sys::S_IWUSR | sys::S_IRUSR, &fd),
                      err_bt);
    assert(fd != -1);

    u8 data_buf[5] = {1, 2, 3, 4, 5};
    Slice<u8> const data = Slice<u8>::init_unsafe(data_buf, sizeof(data_buf));

    u64 n = 0;
    assert_with_trace(sys::WriteStatus::Ok ==
                          sys::write(err_bt, fd, data.ptr(), data.len(), &n),
                      err_bt);
    assert(n == data.len());
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, fd), err_bt);

    // A hard link makes both names refer to the same inode.
    assert_with_trace(sys::LinkAtStatus::Ok == sys::linkat(err_bt, src,
                                                           sys::AT_FDCWD, link,
                                                           sys::AT_FDCWD, 0),
                      err_bt);

    i32 link_fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, link, sys::O_RDONLY, 0, &link_fd),
                      err_bt);
    assert(link_fd != -1);

    u8 out_buf[5];
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));
    n = 0;
    assert_with_trace(sys::ReadStatus::Ok ==
                          sys::read(err_bt, link_fd, out.ptr(), out.len(), &n),
                      err_bt);
    assert(n == data.len());
    assert(__builtin_memcmp(out.ptr(), data.ptr(), data.len()) == 0);

    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, link_fd),
                      err_bt);

    // Both names report two hard links to the same inode.
    statx::StatX statx_src;
    __builtin_memset(&statx_src, 0, sizeof(statx_src));
    assert_with_trace(sys::StatXStatus::Ok ==
                          sys::statx(err_bt, sys::AT_FDCWD, src, 0,
                                     statx::STATX_NLINK, &statx_src),
                      err_bt);
    assert(statx_src.stx_nlink == 2);
    assert((statx_src.stx_mask & statx::STATX_NLINK) != 0);

    statx::StatX statx_link;
    __builtin_memset(&statx_link, 0, sizeof(statx_link));
    assert_with_trace(sys::StatXStatus::Ok ==
                          sys::statx(err_bt, sys::AT_FDCWD, link, 0,
                                     statx::STATX_NLINK, &statx_link),
                      err_bt);
    assert(statx_link.stx_nlink == 2);
    assert(statx_link.stx_ino == statx_src.stx_ino);

    // The new name already exists.
    assert_with_trace(
        sys::LinkAtStatus::EExist ==
            sys::linkat(err_bt, src, sys::AT_FDCWD, link, sys::AT_FDCWD, 0),
        err_bt);

    // The source does not exist.
    u8 missing_buf[64];
    make_tmp_path(missing_buf, sizeof(missing_buf), err_bt);
    u8 const *missing = missing_buf;
    assert_with_trace(
        sys::LinkAtStatus::ENoEnt ==
            sys::linkat(err_bt, missing, sys::AT_FDCWD, link, sys::AT_FDCWD, 0),
        err_bt);

    // A directory cannot be linked. Linking /tmp (a directory) to a fresh
    // name under /tmp keeps both on the same device, so the kernel rejects it
    // with EPERM rather than EXDEV.
    u8 dir_link_buf[64];
    make_tmp_path(dir_link_buf, sizeof(dir_link_buf), err_bt);
    u8 const *dir_link = dir_link_buf;
    assert_with_trace(sys::LinkAtStatus::EPerm ==
                          sys::linkat(err_bt, (u8 const *)"/tmp", sys::AT_FDCWD,
                                      dir_link, sys::AT_FDCWD, 0),
                      err_bt);

    // An unknown flag is rejected; no AT_ flag defines bit 30.
    constexpr i32 UNKNOWN_FLAG = 0x40000000;
    assert_with_trace(sys::LinkAtStatus::EInval ==
                          sys::linkat(err_bt, src, sys::AT_FDCWD, dir_link,
                                      sys::AT_FDCWD, UNKNOWN_FLAG),
                      err_bt);

    // Null arguments are rejected before reaching the kernel.
    assert_with_trace(
        sys::LinkAtStatus::Nullptr ==
            sys::linkat(err_bt, nullptr, sys::AT_FDCWD, link, sys::AT_FDCWD, 0),
        err_bt);
    assert_with_trace(
        sys::LinkAtStatus::Nullptr ==
            sys::linkat(err_bt, src, sys::AT_FDCWD, nullptr, sys::AT_FDCWD, 0),
        err_bt);

    assert_with_trace(sys::UnlinkAtStatus::Ok ==
                          sys::unlinkat(err_bt, sys::AT_FDCWD, src, 0),
                      err_bt);
    assert_with_trace(sys::UnlinkAtStatus::Ok ==
                          sys::unlinkat(err_bt, sys::AT_FDCWD, link, 0),
                      err_bt);
}

static void test_renameat2(Backtrace *err_bt) {
    u8 src_buf[64];
    make_tmp_path(src_buf, sizeof(src_buf), err_bt);
    u8 const *src = src_buf;

    u8 dst_buf[64];
    make_tmp_path(dst_buf, sizeof(dst_buf), err_bt);
    u8 const *dst = dst_buf;

    assert_with_trace(sys::RenameAt2Status::Nullptr ==
                          sys::renameat2(err_bt, sys::AT_FDCWD, nullptr,
                                         sys::AT_FDCWD, dst, 0),
                      err_bt);
    assert_with_trace(sys::RenameAt2Status::Nullptr ==
                          sys::renameat2(err_bt, sys::AT_FDCWD, src,
                                         sys::AT_FDCWD, nullptr, 0),
                      err_bt);
    assert_with_trace(
        sys::RenameAt2Status::ENoEnt ==
            sys::renameat2(err_bt, sys::AT_FDCWD, src, sys::AT_FDCWD, dst, 0),
        err_bt);

    i32 fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, src,
                                    sys::O_RDWR | sys::O_CREAT | sys::O_TRUNC,
                                    sys::S_IWUSR | sys::S_IRUSR, &fd),
                      err_bt);
    u8 const data[] = {1, 2, 3, 4, 5};
    u64 n_written = 0;
    assert_with_trace(sys::WriteStatus::Ok == sys::write(err_bt, fd, data,
                                                         sizeof(data),
                                                         &n_written),
                      err_bt);
    assert(n_written == sizeof(data));
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, fd), err_bt);

    // An unknown flag is rejected without renaming.
    assert_with_trace(sys::RenameAt2Status::EInval ==
                          sys::renameat2(err_bt, sys::AT_FDCWD, src,
                                         sys::AT_FDCWD, dst, 0x40000000),
                      err_bt);

    assert_with_trace(sys::RenameAt2Status::Ok ==
                          sys::renameat2(err_bt, sys::AT_FDCWD, src,
                                         sys::AT_FDCWD, dst,
                                         sys::RENAME_NOREPLACE),
                      err_bt);

    fd = -1;
    assert_with_trace(sys::OpenStatus::ENoEnt ==
                          sys::open(err_bt, src, sys::O_RDONLY, 0, &fd),
                      err_bt);
    fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, dst, sys::O_RDONLY, 0, &fd),
                      err_bt);
    u8 read_buf[sizeof(data)];
    u64 n_read = 0;
    assert_with_trace(sys::ReadStatus::Ok == sys::read(err_bt, fd, read_buf,
                                                       sizeof(read_buf),
                                                       &n_read),
                      err_bt);
    assert(n_read == sizeof(data));
    assert(Slice<u8>::init_unsafe(read_buf, sizeof(read_buf))
               .memcmp_unsafe(Slice<u8>::init_unsafe(data, sizeof(data))) == 0);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, fd), err_bt);

    // RENAME_NOREPLACE fails when the destination exists.
    fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, src,
                                    sys::O_WRONLY | sys::O_CREAT | sys::O_TRUNC,
                                    sys::S_IWUSR | sys::S_IRUSR, &fd),
                      err_bt);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, fd), err_bt);

    assert_with_trace(sys::RenameAt2Status::EExist ==
                          sys::renameat2(err_bt, sys::AT_FDCWD, src,
                                         sys::AT_FDCWD, dst,
                                         sys::RENAME_NOREPLACE),
                      err_bt);

    // Flags of 0 atomically replaces the existing destination.
    assert_with_trace(
        sys::RenameAt2Status::Ok ==
            sys::renameat2(err_bt, sys::AT_FDCWD, src, sys::AT_FDCWD, dst, 0),
        err_bt);

    assert_with_trace(sys::UnlinkAtStatus::Ok ==
                          sys::unlinkat(err_bt, sys::AT_FDCWD, dst, 0),
                      err_bt);
}

int main() {
    Backtrace err_bt = Backtrace::init();

    test_mmap(&err_bt);
    test_file(&err_bt);
    test_getdents64(&err_bt);
    test_getrusage(&err_bt);
    test_ioctl(&err_bt);
    test_mkdirat(&err_bt);
    test_unlinkat_dir(&err_bt);
    test_openat2(&err_bt);
    test_linkat(&err_bt);
    test_renameat2(&err_bt);
}
