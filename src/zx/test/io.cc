import zx;

using namespace zx;

static bool bytes_equal(Slice<u8> lhs, Slice<u8> rhs) {
    return lhs.len() == rhs.len() && lhs.memcmp_unsafe(rhs) == 0;
}

int main() {
    constexpr u64 MEM_CAP = u64{1} << 22;

    Backtrace err = Backtrace::init();

    // Use an unlocked mapping so this test also works with a low
    // RLIMIT_MEMLOCK.
    u8 *mem = nullptr;
    assert_with_trace(
        sys::MMapStatus::Ok ==
            sys::mmap(&err, nullptr, MEM_CAP, sys::PROT_READ | sys::PROT_WRITE,
                      sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1, 0, &mem),
        &err);
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, MEM_CAP));

    CString const self_exe_path = CString::init_unsafe("/proc/self/exe");

    // io accepts a null err_bt, like the rest of the codebase.
    SliceMut<u8> self_exe;
    assert_with_trace(
        io::ReadFileStatus::Ok ==
            io::read_file(nullptr, self_exe_path, 16, &alloc, &self_exe),
        &err);
    assert(self_exe.len() > 64);
    assert(self_exe.read_unsafe(0) == 0x7f);
    assert(self_exe.read_unsafe(1) == 'E');
    assert(self_exe.read_unsafe(2) == 'L');
    assert(self_exe.read_unsafe(3) == 'F');

    // Null required arguments are still reported.
    assert(io::ReadFileStatus::Nullptr ==
           io::read_file(nullptr, self_exe_path, 16, nullptr, &self_exe));
    assert(io::ReadFileStatus::Nullptr ==
           io::read_file(nullptr, self_exe_path, 16, &alloc, nullptr));

    u64 const alloc_offset_before_missing = alloc.offset();
    SliceMut<u8> missing;
    assert(io::ReadFileStatus::NotFound ==
           io::read_file(&err, CString::init_unsafe("/tmp/zx_io_no_such_file"),
                         16, &alloc, &missing));
    assert(alloc.offset() == alloc_offset_before_missing);

    // Reading a directory allocates its buffer before the read fails. The
    // allocation must be released on error.
    u64 const alloc_offset_before_dir_read = alloc.offset();
    assert(io::ReadFileStatus::ReadFail ==
           io::read_file(&err, CString::init_unsafe("/tmp"), 16, &alloc,
                         &missing));
    assert(alloc.offset() == alloc_offset_before_dir_read);

    u8 const data[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0xaa, 0xbb, 0xcc, 0xdd};
    Slice<u8> const data_slice = Slice<u8>::init_unsafe(data, sizeof(data));

    // write_all / read_all with null err_bt.
    i32 fd = -1;
    assert(tmp_file::OpenStatus::Ok == tmp_file::open(nullptr, &fd));

    assert(io::WriteAllStatus::Ok == io::write_all(nullptr, fd, data_slice));

    i64 offset = -1;
    assert(sys::LSeekStatus::Ok ==
           sys::lseek(nullptr, fd, 0, sys::SEEK_SET, &offset));
    assert(offset == 0);

    u8 out[sizeof(data)] = {};
    SliceMut<u8> const out_slice = SliceMut<u8>::init_unsafe(out, sizeof(out));
    assert(io::ReadAllStatus::Ok == io::read_all(nullptr, fd, out_slice));
    assert(bytes_equal(out_slice.as_const(), data_slice));

    // Empty buffers are a no-op.
    assert(io::WriteAllStatus::Ok ==
           io::write_all(nullptr, fd, Slice<u8>::init_dangling()));
    assert(io::ReadAllStatus::Ok ==
           io::read_all(nullptr, fd, SliceMut<u8>::init_dangling()));

    assert(sys::CloseStatus::Ok == sys::close(&err, fd));

    // write_file / read_file round trip. A second write to the same path
    // truncates and overwrites the existing file.
    u8 path_buf[128];
    Fmt path_fmt =
        Fmt::init(SliceMut<u8>::init_unsafe(path_buf, sizeof(path_buf)));
    bool path_overflow = false;
    path_fmt.push_cstr_unsafe("/tmp/zx_io_test_", &path_overflow);
    path_fmt.push_u64((u64)sys::gettid(), &path_overflow);
    path_fmt.push_char(0, &path_overflow);
    assert(!path_overflow);

    CString const path =
        CString::init_unsafe((char const *)path_fmt.written().ptr());

    (void)sys::unlinkat(nullptr, sys::AT_FDCWD, path.ptr(), 0);

    assert(io::WriteFileStatus::Ok == io::write_file(&err, path, data_slice));

    SliceMut<u8> read_back;
    assert(io::ReadFileStatus::Ok ==
           io::read_file(&err, path, 16, &alloc, &read_back));
    assert(bytes_equal(read_back.as_const(), data_slice));

    Slice<u8> const shorter_slice = Slice<u8>::init_unsafe(data, 5);
    assert(io::WriteFileStatus::Ok ==
           io::write_file(&err, path, shorter_slice));
    assert(io::ReadFileStatus::Ok ==
           io::read_file(&err, path, 16, &alloc, &read_back));
    assert(bytes_equal(read_back.as_const(), shorter_slice));

    assert(sys::UnlinkAtStatus::Ok ==
           sys::unlinkat(&err, sys::AT_FDCWD, path.ptr(), 0));

    // lock_file creates and exclusively locks the file until its descriptor is
    // closed.
    u8 lock_path_buf[128];
    Fmt lock_path_fmt = Fmt::init(
        SliceMut<u8>::init_unsafe(lock_path_buf, sizeof(lock_path_buf)));
    bool lock_path_overflow = false;
    lock_path_fmt.push_cstr_unsafe("/tmp/zx_io_lock_test_",
                                   &lock_path_overflow);
    lock_path_fmt.push_u64((u64)sys::gettid(), &lock_path_overflow);
    lock_path_fmt.push_char(0, &lock_path_overflow);
    assert(!lock_path_overflow);
    CString const lock_path =
        CString::init_unsafe((char const *)lock_path_fmt.written().ptr());

    (void)sys::unlinkat(nullptr, sys::AT_FDCWD, lock_path.ptr(), 0);

    assert(io::LockFileStatus::Nullptr ==
           io::lock_file(nullptr, lock_path, nullptr));

    i32 lock_fd = -1;
    assert_with_trace(io::LockFileStatus::Ok ==
                          io::lock_file(&err, lock_path, &lock_fd),
                      &err);
    assert(lock_fd >= 0);

    // A concurrent attempt fails instead of blocking.
    i32 contended_fd = 123;
    assert_with_trace(io::LockFileStatus::WouldBlock ==
                          io::lock_file(&err, lock_path, &contended_fd),
                      &err);
    assert(contended_fd == -1);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(&err, lock_fd), &err);

    // Once the descriptor is closed the lock can be acquired again.
    assert_with_trace(io::LockFileStatus::Ok ==
                          io::lock_file(&err, lock_path, &lock_fd),
                      &err);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(&err, lock_fd), &err);

    // Opening in a missing directory fails and leaves the output invalid.
    u8 missing_lock_path_buf[128];
    Fmt missing_lock_path_fmt = Fmt::init(SliceMut<u8>::init_unsafe(
        missing_lock_path_buf, sizeof(missing_lock_path_buf)));
    bool missing_lock_path_overflow = false;
    missing_lock_path_fmt.push_cstr_unsafe("/tmp/zx_io_missing_",
                                           &missing_lock_path_overflow);
    missing_lock_path_fmt.push_u64((u64)sys::gettid(),
                                   &missing_lock_path_overflow);
    missing_lock_path_fmt.push_cstr_unsafe("/lock",
                                           &missing_lock_path_overflow);
    missing_lock_path_fmt.push_char(0, &missing_lock_path_overflow);
    assert(!missing_lock_path_overflow);
    CString const missing_lock_path = CString::init_unsafe(
        (char const *)missing_lock_path_fmt.written().ptr());
    i32 missing_lock_fd = 123;
    assert(io::LockFileStatus::OpenFail ==
           io::lock_file(nullptr, missing_lock_path, &missing_lock_fd));
    assert(missing_lock_fd == -1);

    assert(sys::UnlinkAtStatus::Ok ==
           sys::unlinkat(&err, sys::AT_FDCWD, lock_path.ptr(), 0));

    assert_with_trace(sys::MMapStatus::Ok == sys::munmap(&err, mem, MEM_CAP),
                      &err);

    return 0;
}
