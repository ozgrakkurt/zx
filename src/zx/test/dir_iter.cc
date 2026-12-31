import zx;

using namespace zx;

static void make_unique_path(Backtrace *err_bt, u8 *buf, u64 buf_len,
                             char const *prefix) {
    Xoshiro256 rand;
    assert_with_trace(Xoshiro256::InitFromSysStatus::Ok ==
                          Xoshiro256::init_from_sys(err_bt, &rand),
                      err_bt);
    u64 const val = rand.next();

    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(buf, buf_len));
    bool overflow = false;
    fmt.push_cstr_unsafe("/tmp/", &overflow);
    fmt.push_cstr_unsafe(prefix, &overflow);
    fmt.push_hex_bytes(Slice<u8>::init_from_ptr_unsafe<u64>(&val), &overflow);
    fmt.push_char('\0', &overflow);
    assert(!overflow);
}

static CString join_path(u8 *buf, u64 buf_len, CString dir, char const *name) {
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(buf, buf_len));
    bool overflow = false;
    fmt.push_str(dir.as_slice(), &overflow);
    if (dir.len() == 0 || dir.as_slice().read_last_unsafe() != '/') {
        fmt.push_char('/', &overflow);
    }
    fmt.push_cstr_unsafe(name, &overflow);
    fmt.push_char('\0', &overflow);
    assert(!overflow);
    return CString::init_unsafe((char const *)fmt.written().ptr());
}

static void expect_entry(io::DirEntry const *entry, char const *name,
                         io::DirEntryType type) {
    Slice<u8> const name_slice = CString::init_unsafe(name).as_slice();
    assert(entry->name_len == name_slice.len());
    assert(entry->type == type);
    assert(Slice<u8>::init_unsafe(entry->name, entry->name_len)
               .memcmp_unsafe(name_slice) == 0);
}

static bool entry_name_equals(io::DirEntry const *entry, char const *name) {
    Slice<u8> const name_slice = CString::init_unsafe(name).as_slice();
    return entry->name_len == name_slice.len() &&
           Slice<u8>::init_unsafe(entry->name, entry->name_len)
                   .memcmp_unsafe(name_slice) == 0;
}

static void write_dirent(u8 *buf, u64 off, u16 reclen, u8 d_type,
                         char const *name, u64 name_bytes) {
    __builtin_memset(buf + off, 0, reclen);
    sys::LinuxDirent64Header *header = (sys::LinuxDirent64Header *)(buf + off);
    header->d_ino = 1;
    header->d_off = 0;
    header->d_reclen = reclen;
    header->d_type = d_type;
    __builtin_memcpy(buf + off + sys::LINUX_DIRENT64_HEADER_SIZE, name,
                     name_bytes);
}

static io::DirIter make_crafted_iter(u8 *raw, u64 raw_len) {
    return io::DirIter{
        .m_fd = 0,
        .m_buf = SliceMut<u8>::init_unsafe(raw, raw_len),
        .m_cursor = Cursor::init(Slice<u8>::init_unsafe(raw, raw_len)),
        .m_is_finished = false,
        .m_is_failed = false,
    };
}

static void test_type_mapping() {
    assert(io::dir_entry_type_from_raw_(sys::DT_UNKNOWN) ==
           io::DirEntryType::Unknown);
    assert(io::dir_entry_type_from_raw_(sys::DT_REG) ==
           io::DirEntryType::Regular);
    assert(io::dir_entry_type_from_raw_(sys::DT_DIR) ==
           io::DirEntryType::Directory);
    assert(io::dir_entry_type_from_raw_(sys::DT_LNK) ==
           io::DirEntryType::Symlink);
    assert(io::dir_entry_type_from_raw_(sys::DT_FIFO) ==
           io::DirEntryType::Other);
    assert(io::dir_entry_type_from_raw_(sys::DT_CHR) ==
           io::DirEntryType::Other);
    assert(io::dir_entry_type_from_raw_(255) == io::DirEntryType::Other);
}

static void test_init_statuses(Backtrace *err_bt, i32 dir_fd) {
    alignas(alignof(sys::LinuxDirent64Header)) u8 scratch[256];
    SliceMut<u8> const aligned =
        SliceMut<u8>::init_unsafe(scratch, sizeof(scratch));

    io::DirIter iter;
    assert(io::DirIterStatus::Nullptr ==
           io::DirIter::init(err_bt, dir_fd, aligned, nullptr));
    assert(io::DirIterStatus::InvalidInput ==
           io::DirIter::init(err_bt, -1, aligned, &iter));
    assert(io::DirIterStatus::InvalidInput ==
           io::DirIter::init(err_bt, -100, aligned, &iter));

    SliceMut<u8> const unaligned =
        SliceMut<u8>::init_unsafe(&scratch[1], sizeof(scratch) - 1);
    assert(io::DirIterStatus::UnalignedBuffer ==
           io::DirIter::init(err_bt, dir_fd, unaligned, &iter));
}

static void test_real_directory(Backtrace *err_bt) {
    u8 base_buf[256];
    make_unique_path(err_bt, base_buf, sizeof(base_buf), "zx_dir_iter_");
    CString const base = CString::init_unsafe((char const *)base_buf);

    u8 alpha_buf[512];
    CString const alpha =
        join_path(alpha_buf, sizeof(alpha_buf), base, "alpha");
    u8 beta_buf[512];
    CString const beta = join_path(beta_buf, sizeof(beta_buf), base, "beta");
    u8 sub_buf[512];
    CString const sub = join_path(sub_buf, sizeof(sub_buf), base, "sub");

    assert(sys::MkdirAtStatus::Ok ==
           sys::mkdirat(err_bt, sys::AT_FDCWD, base.ptr(), sys::S_IRWXU));

    u8 const alpha_data[] = {'a', 'l', 'p'};
    u8 const beta_data[] = {'b'};
    assert(
        io::WriteFileStatus::Ok ==
        io::write_file(err_bt, alpha,
                       Slice<u8>::init_unsafe(alpha_data, sizeof(alpha_data))));
    assert(
        io::WriteFileStatus::Ok ==
        io::write_file(err_bt, beta,
                       Slice<u8>::init_unsafe(beta_data, sizeof(beta_data))));
    assert(sys::MkdirAtStatus::Ok ==
           sys::mkdirat(err_bt, sys::AT_FDCWD, sub.ptr(), sys::S_IRWXU));

    i32 dir_fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, base.ptr(),
                                    sys::O_RDONLY | sys::O_DIRECTORY, 0,
                                    &dir_fd),
                      err_bt);
    assert(dir_fd != -1);

    test_init_statuses(err_bt, dir_fd);

    // Small scratch buffer forces multiple getdents64 calls.
    alignas(alignof(sys::LinuxDirent64Header)) u8 scratch[64];
    SliceMut<u8> const scratch_slice =
        SliceMut<u8>::init_unsafe(scratch, sizeof(scratch));

    io::DirIter iter;
    assert_with_trace(io::DirIterStatus::Ok == io::DirIter::init(err_bt, dir_fd,
                                                                 scratch_slice,
                                                                 &iter),
                      err_bt);

    io::DirEntry entries[8];
    u64 n_entries = 0;
    while (true) {
        assert(n_entries < 8);
        io::DirIterStatus const status = iter.next(err_bt, &entries[n_entries]);
        if (status == io::DirIterStatus::Finished) {
            break;
        }
        assert_with_trace(io::DirIterStatus::Ok == status, err_bt);
        n_entries++;
    }
    assert(n_entries == 3);

    bool saw_alpha = false;
    bool saw_beta = false;
    bool saw_sub = false;
    for (u64 i = 0; i < n_entries; i++) {
        io::DirEntry const *entry = &entries[i];
        if (entry_name_equals(entry, "alpha")) {
            expect_entry(entry, "alpha", io::DirEntryType::Regular);
            saw_alpha = true;
        } else if (entry_name_equals(entry, "beta")) {
            expect_entry(entry, "beta", io::DirEntryType::Regular);
            saw_beta = true;
        } else if (entry_name_equals(entry, "sub")) {
            expect_entry(entry, "sub", io::DirEntryType::Directory);
            saw_sub = true;
        } else {
            panic();
        }
    }
    assert(saw_alpha);
    assert(saw_beta);
    assert(saw_sub);

    io::DirEntry extra;
    assert(io::DirIterStatus::Finished == iter.next(err_bt, &extra));
    assert(io::DirIterStatus::Finished == iter.next(err_bt, &extra));

    // Nullptr out poisons the iterator.
    io::DirIter null_iter;
    assert_with_trace(io::DirIterStatus::Ok == io::DirIter::init(err_bt, dir_fd,
                                                                 scratch_slice,
                                                                 &null_iter),
                      err_bt);
    assert(io::DirIterStatus::Nullptr == null_iter.next(err_bt, nullptr));
    assert(io::DirIterStatus::AlreadyFailed == null_iter.next(err_bt, &extra));

    // A closed fd produces ReadFail and then stays failed.
    i32 closed_fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, base.ptr(),
                                    sys::O_RDONLY | sys::O_DIRECTORY, 0,
                                    &closed_fd),
                      err_bt);
    assert(sys::CloseStatus::Ok == sys::close(err_bt, closed_fd));
    io::DirIter failed_iter;
    assert_with_trace(
        io::DirIterStatus::Ok ==
            io::DirIter::init(err_bt, closed_fd, scratch_slice, &failed_iter),
        err_bt);
    assert(io::DirIterStatus::ReadFail == failed_iter.next(err_bt, &extra));
    assert(io::DirIterStatus::AlreadyFailed ==
           failed_iter.next(err_bt, &extra));

    assert(sys::CloseStatus::Ok == sys::close(err_bt, dir_fd));

    assert(sys::UnlinkAtStatus::Ok ==
           sys::unlinkat(err_bt, sys::AT_FDCWD, alpha.ptr(), 0));
    assert(sys::UnlinkAtStatus::Ok ==
           sys::unlinkat(err_bt, sys::AT_FDCWD, beta.ptr(), 0));
    assert(sys::UnlinkAtStatus::Ok ==
           sys::unlinkat(err_bt, sys::AT_FDCWD, sub.ptr(), sys::AT_REMOVEDIR));
    assert(sys::UnlinkAtStatus::Ok ==
           sys::unlinkat(err_bt, sys::AT_FDCWD, base.ptr(), sys::AT_REMOVEDIR));
}

static void test_bad_entries(Backtrace *err_bt) {
    alignas(alignof(sys::LinuxDirent64Header)) u8 raw[512];
    io::DirEntry entry;

    // reclen smaller than the header.
    __builtin_memset(raw, 0, sizeof(raw));
    sys::LinuxDirent64Header *header = (sys::LinuxDirent64Header *)raw;
    header->d_reclen = sys::LINUX_DIRENT64_HEADER_SIZE - 1;
    header->d_type = sys::DT_REG;
    {
        io::DirIter iter = make_crafted_iter(raw, sizeof(raw));
        assert(io::DirIterStatus::BadEntry == iter.next(err_bt, &entry));
        assert(io::DirIterStatus::AlreadyFailed == iter.next(err_bt, &entry));
    }

    // reclen not aligned to LinuxDirent64Header alignment.
    __builtin_memset(raw, 0, sizeof(raw));
    header = (sys::LinuxDirent64Header *)raw;
    header->d_reclen = 20;
    header->d_type = sys::DT_REG;
    {
        io::DirIter iter = make_crafted_iter(raw, sizeof(raw));
        assert(io::DirIterStatus::BadEntry == iter.next(err_bt, &entry));
        assert(io::DirIterStatus::AlreadyFailed == iter.next(err_bt, &entry));
    }

    // Name is not NUL-terminated within the record.
    __builtin_memset(raw, 0, sizeof(raw));
    header = (sys::LinuxDirent64Header *)raw;
    header->d_reclen = 24;
    header->d_type = sys::DT_REG;
    __builtin_memset(raw + sys::LINUX_DIRENT64_HEADER_SIZE, 'a', 5);
    {
        io::DirIter iter = make_crafted_iter(raw, sizeof(raw));
        assert(io::DirIterStatus::BadEntry == iter.next(err_bt, &entry));
        assert(io::DirIterStatus::AlreadyFailed == iter.next(err_bt, &entry));
    }

    // Empty name.
    __builtin_memset(raw, 0, sizeof(raw));
    header = (sys::LinuxDirent64Header *)raw;
    header->d_reclen = 24;
    header->d_type = sys::DT_REG;
    raw[sys::LINUX_DIRENT64_HEADER_SIZE] = 0;
    {
        io::DirIter iter = make_crafted_iter(raw, sizeof(raw));
        assert(io::DirIterStatus::BadEntry == iter.next(err_bt, &entry));
        assert(io::DirIterStatus::AlreadyFailed == iter.next(err_bt, &entry));
    }

    // Truncated record: header claims a larger reclen than the buffer holds.
    __builtin_memset(raw, 0, sizeof(raw));
    header = (sys::LinuxDirent64Header *)raw;
    header->d_reclen = 24;
    header->d_type = sys::DT_REG;
    {
        io::DirIter iter =
            make_crafted_iter(raw, sys::LINUX_DIRENT64_HEADER_SIZE + 4);
        assert(io::DirIterStatus::BadEntry == iter.next(err_bt, &entry));
        assert(io::DirIterStatus::AlreadyFailed == iter.next(err_bt, &entry));
    }

    // Name longer than DIR_ENTRY_NAME_LIMIT.
    __builtin_memset(raw, 0, sizeof(raw));
    header = (sys::LinuxDirent64Header *)raw;
    header->d_reclen = 280;
    header->d_type = sys::DT_REG;
    __builtin_memset(raw + sys::LINUX_DIRENT64_HEADER_SIZE, 'a', 256);
    raw[sys::LINUX_DIRENT64_HEADER_SIZE + 256] = 0;
    {
        io::DirIter iter = make_crafted_iter(raw, sizeof(raw));
        assert(io::DirIterStatus::BadEntry == iter.next(err_bt, &entry));
        assert(io::DirIterStatus::AlreadyFailed == iter.next(err_bt, &entry));
    }

    // A name exactly at DIR_ENTRY_NAME_LIMIT is accepted.
    __builtin_memset(raw, 0, sizeof(raw));
    header = (sys::LinuxDirent64Header *)raw;
    header->d_reclen = 280;
    header->d_type = sys::DT_REG;
    __builtin_memset(raw + sys::LINUX_DIRENT64_HEADER_SIZE, 'a',
                     io::DIR_ENTRY_NAME_LIMIT);
    raw[sys::LINUX_DIRENT64_HEADER_SIZE + io::DIR_ENTRY_NAME_LIMIT] = 0;
    {
        io::DirIter iter = make_crafted_iter(raw, sizeof(raw));
        assert_with_trace(io::DirIterStatus::Ok == iter.next(err_bt, &entry),
                          err_bt);
        assert(entry.name_len == io::DIR_ENTRY_NAME_LIMIT);
        assert(entry.type == io::DirEntryType::Regular);
        for (u64 i = 0; i < io::DIR_ENTRY_NAME_LIMIT; i++) {
            assert(entry.name[i] == (u8)'a');
        }
    }

    // "." and ".." are skipped while following entries are returned.
    __builtin_memset(raw, 0, sizeof(raw));
    write_dirent(raw, 0, 24, sys::DT_DIR, ".\0", 2);
    write_dirent(raw, 24, 24, sys::DT_DIR, "..\0", 3);
    write_dirent(raw, 48, 24, sys::DT_REG, "x\0", 2);
    write_dirent(raw, 72, 24, sys::DT_DIR, "y\0", 2);
    {
        io::DirIter iter = make_crafted_iter(raw, 96);
        assert_with_trace(io::DirIterStatus::Ok == iter.next(err_bt, &entry),
                          err_bt);
        expect_entry(&entry, "x", io::DirEntryType::Regular);

        io::DirEntry second;
        assert_with_trace(io::DirIterStatus::Ok == iter.next(err_bt, &second),
                          err_bt);
        expect_entry(&second, "y", io::DirEntryType::Directory);
        // The first entry's inline name buffer is independent.
        expect_entry(&entry, "x", io::DirEntryType::Regular);
    }
}

int main() {
    Backtrace err_bt = Backtrace::init();

    test_type_mapping();
    test_real_directory(&err_bt);
    test_bad_entries(&err_bt);
    return 0;
}
