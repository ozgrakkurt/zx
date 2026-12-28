import zx;

using namespace zx;

static CString make_path(u8 *buf, u64 buf_len, Slice<u8> base,
                         char const *suffix) {
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(buf, buf_len));
    bool overflow = false;

    fmt.push_str(base, &overflow);
    fmt.push_cstr_unsafe(suffix, &overflow);
    fmt.push_char('\0', &overflow);

    assert(!overflow);
    return CString::init_unsafe((char const *)fmt.written().ptr());
}

static CString make_crash_file_path(u8 *buf, u64 buf_len,
                                    Slice<u8> crash_dir_with_slash,
                                    u64 name_val) {
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(buf, buf_len));
    bool overflow = false;

    fmt.push_str(crash_dir_with_slash, &overflow);
    fmt.push_hex_bytes(Slice<u8>::init_from_ptr_unsafe<u64>(&name_val),
                       &overflow);
    fmt.push_char('\0', &overflow);

    assert(!overflow);
    return CString::init_unsafe((char const *)fmt.written().ptr());
}

static CString join_path(u8 *buf, u64 buf_len, Slice<u8> dir, Slice<u8> name) {
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(buf, buf_len));
    bool overflow = false;

    fmt.push_str(dir, &overflow);
    if (dir.len() == 0 || dir.read_last_unsafe() != '/') {
        fmt.push_char('/', &overflow);
    }
    fmt.push_str(name, &overflow);
    fmt.push_char('\0', &overflow);

    assert(!overflow);
    return CString::init_unsafe((char const *)fmt.written().ptr());
}

static CString make_engine_dir(Backtrace *err_bt, u8 *buf, u64 buf_len) {
    Xoshiro256 rand;
    assert_with_trace(Xoshiro256::InitFromSysStatus::Ok ==
                          Xoshiro256::init_from_sys(err_bt, &rand),
                      err_bt);

    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(buf, buf_len));
    bool overflow = false;
    fmt.push_cstr_unsafe("/tmp/zx_fuzz_state_engine_test_", &overflow);
    u64 const rand_val = rand.next();
    fmt.push_hex_bytes(Slice<u8>::init_from_ptr_unsafe<u64>(&rand_val),
                       &overflow);
    fmt.push_char('\0', &overflow);
    assert(!overflow);
    return CString::init_unsafe((char const *)fmt.written().ptr());
}

static void unlink_if_exists(Backtrace *err_bt, CString path) {
    sys::UnlinkAtStatus const status =
        sys::unlinkat(err_bt, sys::AT_FDCWD, path.ptr(), 0);
    assert(status == sys::UnlinkAtStatus::Ok ||
           status == sys::UnlinkAtStatus::ENoEnt);
}

static void rmdir_if_exists(CString path) {
    sys::UnlinkAtStatus const status =
        sys::unlinkat(nullptr, sys::AT_FDCWD, path.ptr(), sys::AT_REMOVEDIR);
    assert(status == sys::UnlinkAtStatus::Ok ||
           status == sys::UnlinkAtStatus::ENoEnt);
}

static void mkdir_or_panic(CString path) {
    assert(sys::MkdirAtStatus::Ok ==
           sys::mkdirat(nullptr, sys::AT_FDCWD, path.ptr(), sys::S_IRWXU));
}

static void rmdir_or_panic(CString path) {
    assert(sys::UnlinkAtStatus::Ok == sys::unlinkat(nullptr, sys::AT_FDCWD,
                                                    path.ptr(),
                                                    sys::AT_REMOVEDIR));
}

static u64 dirent_name_len(u8 const *name, u64 max_len) {
    u64 len = 0;
    while (len < max_len && name[len] != (u8)0) {
        len++;
    }
    return len;
}

static bool is_lower_hex_digit(u8 ch) {
    return (ch >= (u8)'0' && ch <= (u8)'9') || (ch >= (u8)'a' && ch <= (u8)'f');
}

static i32 open_dir_or_panic(CString path) {
    i32 fd = -1;
    sys::OpenStatus const status = sys::open(
        nullptr, path.ptr(), sys::O_RDONLY | sys::O_DIRECTORY, 0, &fd);
    assert(status == sys::OpenStatus::Ok);
    assert(fd != -1);
    return fd;
}

static void find_state_file_name(CString dir_path, u8 *name_out) {
    i32 const fd = open_dir_or_panic(dir_path);
    constexpr u64 DIR_BUF_LEN = 4096;
    alignas(alignof(sys::LinuxDirent64Header)) u8 dir_buf[DIR_BUF_LEN];

    u64 found = 0;
    while (true) {
        u64 n_read = 0;
        assert(sys::GetDents64Status::Ok ==
               sys::getdents64(nullptr, fd, dir_buf, DIR_BUF_LEN, &n_read));
        if (n_read == 0) {
            break;
        }
        assert(n_read <= DIR_BUF_LEN);

        u64 off = 0;
        while (off < n_read) {
            assert(off < DIR_BUF_LEN);
            sys::LinuxDirent64Header const *header =
                (sys::LinuxDirent64Header const *)(dir_buf + off);
            u64 const reclen = (u64)header->d_reclen;
            assert(reclen >= sys::LINUX_DIRENT64_HEADER_SIZE);
            assert(reclen <= sub_unsafe_u64(n_read, off));

            u64 const name_offset =
                add_unsafe_u64(off, sys::LINUX_DIRENT64_HEADER_SIZE);
            assert(name_offset < DIR_BUF_LEN);
            u8 const *name = &dir_buf[name_offset];
            u64 const name_max =
                sub_unsafe_u64(reclen, sys::LINUX_DIRENT64_HEADER_SIZE);
            u64 const name_len = dirent_name_len(name, name_max);
            assert(name_len < name_max);

            off = add_unsafe_u64(off, reclen);

            if (header->d_type != sys::DT_REG) {
                continue;
            }
            if (name_len == 5 &&
                Slice<u8>::init_unsafe(name, name_len)
                        .memcmp_unsafe(
                            CString::init_unsafe("stats").as_slice()) == 0) {
                continue;
            }
            if (name_len == 4 &&
                Slice<u8>::init_unsafe(name, name_len)
                        .memcmp_unsafe(
                            CString::init_unsafe("lock").as_slice()) == 0) {
                continue;
            }

            assert(name_len == 16);
            for (u64 i = 0; i < 16; i++) {
                assert(is_lower_hex_digit(name[i]));
            }
            assert(found == 0);
            for (u64 i = 0; i < 16; i++) {
                name_out[i] = name[i];
            }
            found = 1;
        }
    }

    assert(sys::CloseStatus::Ok == sys::close(nullptr, fd));
    assert(found == 1);
}

static void remove_dir_and_files_if_exists(CString dir_path) {
    i32 fd = -1;
    sys::OpenStatus const open_status = sys::open(
        nullptr, dir_path.ptr(), sys::O_RDONLY | sys::O_DIRECTORY, 0, &fd);
    if (open_status == sys::OpenStatus::ENoEnt) {
        return;
    }
    assert(open_status == sys::OpenStatus::Ok);

    constexpr u64 DIR_BUF_LEN = 4096;
    alignas(alignof(sys::LinuxDirent64Header)) u8 dir_buf[DIR_BUF_LEN];
    while (true) {
        u64 n_read = 0;
        assert(sys::GetDents64Status::Ok ==
               sys::getdents64(nullptr, fd, dir_buf, DIR_BUF_LEN, &n_read));
        if (n_read == 0) {
            break;
        }
        assert(n_read <= DIR_BUF_LEN);

        u64 off = 0;
        while (off < n_read) {
            assert(off < DIR_BUF_LEN);
            sys::LinuxDirent64Header const *header =
                (sys::LinuxDirent64Header const *)(dir_buf + off);
            u64 const reclen = (u64)header->d_reclen;
            assert(reclen >= sys::LINUX_DIRENT64_HEADER_SIZE);
            assert(reclen <= sub_unsafe_u64(n_read, off));

            u64 const name_offset =
                add_unsafe_u64(off, sys::LINUX_DIRENT64_HEADER_SIZE);
            assert(name_offset < DIR_BUF_LEN);
            u8 const *name = &dir_buf[name_offset];
            u64 const name_max =
                sub_unsafe_u64(reclen, sys::LINUX_DIRENT64_HEADER_SIZE);
            u64 const name_len = dirent_name_len(name, name_max);
            assert(name_len < name_max);

            off = add_unsafe_u64(off, reclen);

            if ((name_len == 1 && name[0] == '.') ||
                (name_len == 2 && name[0] == '.' && name[1] == '.')) {
                continue;
            }

            u8 path_buf[1024];
            CString const file_path =
                join_path(path_buf, sizeof(path_buf), dir_path.as_slice(),
                          Slice<u8>::init_unsafe(name, name_len));
            if (header->d_type == sys::DT_DIR) {
                remove_dir_and_files_if_exists(file_path);
                continue;
            }

            sys::UnlinkAtStatus const unlink_status =
                sys::unlinkat(nullptr, sys::AT_FDCWD, file_path.ptr(), 0);
            if (unlink_status == sys::UnlinkAtStatus::EIsDir) {
                remove_dir_and_files_if_exists(file_path);
                continue;
            }
            assert(unlink_status == sys::UnlinkAtStatus::Ok ||
                   unlink_status == sys::UnlinkAtStatus::ENoEnt);
        }
    }

    assert(sys::CloseStatus::Ok == sys::close(nullptr, fd));
    assert(sys::UnlinkAtStatus::Ok == sys::unlinkat(nullptr, sys::AT_FDCWD,
                                                    dir_path.ptr(),
                                                    sys::AT_REMOVEDIR));
}

static void unused_make_input(void *, fuzz::Input *) { panic(); }

static void unused_target(void *) { panic(); }

static void run_fuzz_entry_child(CString fuzz_path, bool trailing_slash,
                                 i32 expected_exit_code) {
    i8_c fuzz_env[] = "ZX_FUZZ=1";
    i8_c secs_env[] = "ZX_FUZZ_SECS=0";

    u8 fuzz_path_env_buf[512];
    __builtin_memset(fuzz_path_env_buf, 0, sizeof(fuzz_path_env_buf));
    Fmt env_fmt = Fmt::init(SliceMut<u8>::init_unsafe(
        fuzz_path_env_buf, sizeof(fuzz_path_env_buf)));
    bool overflow = false;
    env_fmt.push_cstr_unsafe("ZX_FUZZ_PATH=", &overflow);
    env_fmt.push_str(fuzz_path.as_slice(), &overflow);
    if (trailing_slash) {
        env_fmt.push_char('/', &overflow);
    }
    env_fmt.push_char('\0', &overflow);
    assert(!overflow);

    i8_c *envp[] = {
        fuzz_env,
        (i8_c *)fuzz_path_env_buf,
        secs_env,
        nullptr,
    };

    // x86_64 Linux syscall numbers.
    constexpr u64_c NR_FORK = 57;
    constexpr u64_c NR_WAIT4 = 61;

    i64_c const pid = (i64_c)syscall0(NR_FORK);
    assert(pid >= 0);
    if (pid == 0) {
        fuzz::Params const params = {
            .argc = 0,
            .argv = nullptr,
            .envp = envp,
            .usr_ctx = nullptr,
            .make_input = unused_make_input,
            .target = unused_target,
        };
        fuzz::entry(params);
        sys::exit_group(99);
    }

    i32 status = 0;
    u64_c const wait_res = syscall4(NR_WAIT4, (u64_c)pid, (u64)&status, 0, 0);
    assert((i64_c)wait_res == pid);
    assert((status & 0x7f) == 0);
    assert(((status >> 8) & 0xff) == expected_exit_code);
}

int main() {
    Backtrace err_bt = Backtrace::init();

    // Input::next returns successive knob bytes reduced modulo the given
    // limit, records each limit, and tracks how many knobs were read.
    u8 knob_buf[4] = {(u8)10, (u8)200, (u8)0, (u8)254};
    u8 limits_buf[4] = {};
    fuzz::Input knob_input = fuzz::Input::init_(
        Slice<u8>::init_unsafe(knob_buf, sizeof(knob_buf)),
        SliceMut<u8>::init_unsafe(limits_buf, sizeof(limits_buf)));
    u8 const knob_limits[4] = {(u8)11, (u8)201, (u8)1, (u8)255};
    for (u64 i = 0; i < 4; i++) {
        assert(knob_input.n_read_() == i);
        assert(knob_input.next(knob_limits[i]) == knob_buf[i]);
        assert(knob_input.n_read_() == i + 1);
        assert(knob_input.limits_().read_unsafe(i) == knob_limits[i]);
    }

    // Raw knob values above the limit are reduced modulo the limit, including
    // saved crash inputs and arbitrary random knob bytes.
    u8 crash_knob_buf[2] = {(u8)200, (u8)255};
    u8 crash_limits_buf[2] = {};
    fuzz::Input crash_input = fuzz::Input::init_(
        Slice<u8>::init_unsafe(crash_knob_buf, sizeof(crash_knob_buf)),
        SliceMut<u8>::init_unsafe(crash_limits_buf, sizeof(crash_limits_buf)));
    assert(crash_input.next(10) == 0);
    assert(crash_input.n_read_() == 1);
    assert(crash_input.limits_().read_unsafe(0) == 10);
    assert(crash_input.next(255) == 0);
    assert(crash_input.n_read_() == 2);
    assert(crash_input.limits_().read_unsafe(1) == 255);

    u8 modulo_knob_buf[2] = {(u8)25, (u8)7};
    u8 modulo_limits_buf[2] = {};
    fuzz::Input modulo_input = fuzz::Input::init_(
        Slice<u8>::init_unsafe(modulo_knob_buf, sizeof(modulo_knob_buf)),
        SliceMut<u8>::init_unsafe(modulo_limits_buf,
                                  sizeof(modulo_limits_buf)));
    assert(modulo_input.next(10) == 5);
    assert(modulo_input.next(5) == 2);

    constexpr u64 INPUT_SIZE = fuzz_::FUZZ_INPUT_SIZE;

    CString const fuzz_path_cstr =
        CString::init_unsafe("/tmp/zx_fuzz_impl_test");
    Slice<u8> const fuzz_path = fuzz_path_cstr.as_slice();

    u8 base_dir_buf[128];
    CString const base_dir =
        make_path(base_dir_buf, sizeof(base_dir_buf), fuzz_path, "");
    u8 crash_dir_buf[128];
    CString const crash_dir =
        make_path(crash_dir_buf, sizeof(crash_dir_buf), fuzz_path, "/crash");
    u8 crash_dir_slash_buf[128];
    CString const crash_dir_slash = make_path(
        crash_dir_slash_buf, sizeof(crash_dir_slash_buf), fuzz_path, "/crash/");
    Slice<u8> const crash_dir_with_slash = crash_dir_slash.as_slice();

    Xoshiro256 rand = Xoshiro256::init(0x12345678);
    Xoshiro256 store_rand = Xoshiro256::init(0x87654321);

    u8 input_buf[INPUT_SIZE];
    rand.fill(SliceMut<u8>::init_unsafe(input_buf, sizeof(input_buf)));
    Slice<u8> const input =
        Slice<u8>::init_unsafe(input_buf, sizeof(input_buf));
    u64 const input_hash = rapidhash_v3::hash(input, 0);

    u8 short_buf[13] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
    Slice<u8> const short_input =
        Slice<u8>::init_unsafe(short_buf, sizeof(short_buf));
    u64 const short_hash = rapidhash_v3::hash(short_input, 0);

    u8 wrong_hash_buf[INPUT_SIZE];
    rand.fill(
        SliceMut<u8>::init_unsafe(wrong_hash_buf, sizeof(wrong_hash_buf)));
    Slice<u8> const wrong_hash_input =
        Slice<u8>::init_unsafe(wrong_hash_buf, sizeof(wrong_hash_buf));
    u64 const wrong_hash = rapidhash_v3::hash(wrong_hash_input, 0);
    u64 wrong_name_val = wrong_hash ^ 1;
    if (wrong_name_val == input_hash || wrong_name_val == short_hash) {
        wrong_name_val ^= 2;
    }
    assert(wrong_name_val != input_hash);
    assert(wrong_name_val != short_hash);

    u8 valid_path_buf[256];
    CString const valid_path =
        make_crash_file_path(valid_path_buf, sizeof(valid_path_buf),
                             crash_dir_with_slash, input_hash);
    u8 short_path_buf[256];
    CString const short_path =
        make_crash_file_path(short_path_buf, sizeof(short_path_buf),
                             crash_dir_with_slash, short_hash);
    u8 wrong_path_buf[256];
    CString const wrong_path =
        make_crash_file_path(wrong_path_buf, sizeof(wrong_path_buf),
                             crash_dir_with_slash, wrong_name_val);
    u8 invalid_hex_path_buf[256];
    CString const invalid_hex_path =
        make_path(invalid_hex_path_buf, sizeof(invalid_hex_path_buf),
                  crash_dir_with_slash, "gggggggggggggggg");
    u8 short_name_path_buf[256];
    CString const short_name_path =
        make_path(short_name_path_buf, sizeof(short_name_path_buf),
                  crash_dir_with_slash, "abc");
    u8 stats_path_buf[256];
    CString const stats_path =
        make_path(stats_path_buf, sizeof(stats_path_buf), fuzz_path, "/stats");
    u8 state_path_buf[256];
    CString const state_path =
        make_path(state_path_buf, sizeof(state_path_buf), fuzz_path, "/state");
    u8 hash_path_buf[256];
    CString const hash_path = make_path(hash_path_buf, sizeof(hash_path_buf),
                                        fuzz_path, "/hash_target");

    unlink_if_exists(&err_bt, valid_path);
    unlink_if_exists(&err_bt, short_path);
    unlink_if_exists(&err_bt, wrong_path);
    unlink_if_exists(&err_bt, invalid_hex_path);
    unlink_if_exists(&err_bt, short_name_path);
    unlink_if_exists(&err_bt, stats_path);
    unlink_if_exists(&err_bt, state_path);
    unlink_if_exists(&err_bt, hash_path);
    rmdir_if_exists(crash_dir);
    rmdir_if_exists(base_dir);

    constexpr u64 ARENA_CAP = u64{1} << 20;
    u8 *arena = nullptr;
    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::mmap(&err_bt, nullptr, ARENA_CAP,
                                    sys::PROT_READ | sys::PROT_WRITE,
                                    sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1,
                                    0, &arena),
                      &err_bt);

    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(arena, ARENA_CAP / 2));
    Alloc tmp_alloc = Alloc::init(
        SliceMut<u8>::init_unsafe(&arena[ARENA_CAP / 2], ARENA_CAP / 2));

    SliceMut<u8> tmp_sentinel;
    assert_with_trace(AllocStatus::Ok ==
                          tmp_alloc.alloc<u8>(&err_bt, 8, &tmp_sentinel),
                      &err_bt);
    u64 const tmp_initial_offset = tmp_alloc.offset();

    mkdir_or_panic(base_dir);

    // Missing crash directory means no crashing inputs.
    Slice<Slice<u8>> loaded =
        fuzz_::load_crashing_inputs(&err_bt, &tmp_alloc, fuzz_path);
    assert(loaded.len() == 0);
    assert(tmp_alloc.offset() == tmp_initial_offset);

    // Saving creates the missing crash directory.
    fuzz_::save_crashing_input_impl(&err_bt, fuzz_path, input);
    // Saving the same input twice overwrites the same file.
    fuzz_::save_crashing_input_impl(&err_bt, fuzz_path, input);

    SliceMut<u8> saved_contents;
    assert_with_trace(
        io::ReadFileStatus::Ok ==
            io::read_file(&err_bt, valid_path, 16, &alloc, &saved_contents),
        &err_bt);
    assert(saved_contents.len() == INPUT_SIZE);
    assert(saved_contents.as_const().memcmp_unsafe(input) == 0);

    loaded = fuzz_::load_crashing_inputs(&err_bt, &tmp_alloc, fuzz_path);
    assert(loaded.len() == 1);
    assert(loaded.read_unsafe(0).len() == INPUT_SIZE);
    assert(loaded.read_unsafe(0).memcmp_unsafe(input) == 0);
    assert(tmp_alloc.offset() > tmp_initial_offset);
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

    // Files with wrong length, mismatched hash, invalid hex name or wrong name
    // length are skipped.
    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, short_path, short_input),
                      &err_bt);
    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, wrong_path, wrong_hash_input),
                      &err_bt);
    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, invalid_hex_path, input),
                      &err_bt);
    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, short_name_path, input),
                      &err_bt);

    loaded = fuzz_::load_crashing_inputs(&err_bt, &tmp_alloc, fuzz_path);
    assert(loaded.len() == 1);
    assert(loaded.read_unsafe(0).len() == INPUT_SIZE);
    assert(loaded.read_unsafe(0).memcmp_unsafe(input) == 0);
    assert(tmp_alloc.offset() > tmp_initial_offset);
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

    fuzz_::Stats const stats = {
        .num_iters = u64{123456},
        .max_knob_depth = u64{42},
        .make_input_ns = u64{7'000'000},
        .target_ns = u64{89'000'000},
        .process_coverage_ns = u64{13'000'000},
        .grouping_ns = u64{17'000'000},
        .backtracking_ns = u64{19'000'000},
        .exploration_ns = u64{23'000'000},
        .grouping_iters = u64{3},
        .backtracking_iters = u64{5},
        .exploration_iters = u64{101},
        .resets = u64{7},
    };
    fuzz_::write_stats(&err_bt, fuzz_path, &stats, u64{2'000'000'000});

    char const expected_stats_text[] = "Total iterations = 123456\n"
                                       "Iterations per second = 61728\n"
                                       "Total time (ms) = 2000\n"
                                       "Max knob depth = 42\n"
                                       "Resets = 7\n"
                                       "Make input time (ms) = 7\n"
                                       "Target time (ms) = 89\n"
                                       "Process coverage time (ms) = 13\n"
                                       "Grouping time (ms) = 17\n"
                                       "Grouping iterations = 3\n"
                                       "Backtracking time (ms) = 19\n"
                                       "Backtracking iterations = 5\n"
                                       "Exploration time (ms) = 23\n"
                                       "Exploration iterations = 101\n";
    Slice<u8> const expected_stats = Slice<u8>::init_unsafe(
        (u8 const *)expected_stats_text, sizeof(expected_stats_text) - 1);

    SliceMut<u8> stats_contents;
    assert_with_trace(
        io::ReadFileStatus::Ok ==
            io::read_file(&err_bt, stats_path, 16, &tmp_alloc, &stats_contents),
        &err_bt);
    assert(stats_contents.len() == expected_stats.len());
    assert(stats_contents.as_const().memcmp_unsafe(expected_stats) == 0);
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

    fuzz_::Stats const zero_stats = {
        .num_iters = u64{0},
        .max_knob_depth = u64{0},
        .make_input_ns = u64{0},
        .target_ns = u64{0},
        .process_coverage_ns = u64{0},
        .grouping_ns = u64{0},
        .backtracking_ns = u64{0},
        .exploration_ns = u64{0},
        .grouping_iters = u64{0},
        .backtracking_iters = u64{0},
        .exploration_iters = u64{0},
        .resets = u64{0},
    };
    fuzz_::write_stats(&err_bt, fuzz_path, &zero_stats, u64{0});

    char const expected_zero_stats_text[] = "Total iterations = 0\n"
                                            "Iterations per second = 0\n"
                                            "Total time (ms) = 0\n"
                                            "Max knob depth = 0\n"
                                            "Resets = 0\n"
                                            "Make input time (ms) = 0\n"
                                            "Target time (ms) = 0\n"
                                            "Process coverage time (ms) = 0\n"
                                            "Grouping time (ms) = 0\n"
                                            "Grouping iterations = 0\n"
                                            "Backtracking time (ms) = 0\n"
                                            "Backtracking iterations = 0\n"
                                            "Exploration time (ms) = 0\n"
                                            "Exploration iterations = 0\n";
    Slice<u8> const expected_zero_stats =
        Slice<u8>::init_unsafe((u8 const *)expected_zero_stats_text,
                               sizeof(expected_zero_stats_text) - 1);

    assert_with_trace(
        io::ReadFileStatus::Ok ==
            io::read_file(&err_bt, stats_path, 16, &tmp_alloc, &stats_contents),
        &err_bt);
    assert(stats_contents.len() == expected_zero_stats.len());
    assert(stats_contents.as_const().memcmp_unsafe(expected_zero_stats) == 0);
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

    // hash_file hashes arbitrary paths and restores the allocator offset.
    u64 file_hash = 0;
    assert(fuzz_::HashFileStatus::NotFound ==
           fuzz_::hash_file(&err_bt, &tmp_alloc, state_path, &file_hash));
    assert(file_hash == U64_MAX);
    assert(tmp_alloc.offset() == tmp_initial_offset);

    // Reading a directory allocates before the read fails; the allocator must
    // still be restored on error.
    assert(fuzz_::HashFileStatus::ReadFail ==
           fuzz_::hash_file(&err_bt, &tmp_alloc, base_dir, &file_hash));
    assert(file_hash == U64_MAX);
    assert(tmp_alloc.offset() == tmp_initial_offset);

    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, hash_path, short_input),
                      &err_bt);
    assert(fuzz_::HashFileStatus::Ok ==
           fuzz_::hash_file(&err_bt, &tmp_alloc, hash_path, &file_hash));
    assert(file_hash == short_hash);
    assert(tmp_alloc.offset() == tmp_initial_offset);

    constexpr u64 SERIALIZED_GROUP_COUNT = 3;
    constexpr u64 SERIALIZED_GLOBAL_COUNTER_COUNT = 3;
    constexpr u64 SERIALIZED_GLOBAL_BYTES =
        ((SERIALIZED_GLOBAL_COUNTER_COUNT * sizeof(u32) + 7) / 8) * 8;
    constexpr u64 SERIALIZED_SIZE =
        fuzz_::STATE_HEADER_SIZE + SERIALIZED_GLOBAL_BYTES +
        SERIALIZED_GROUP_COUNT * sizeof(fuzz_::KnobGroup) +
        fuzz_::STATE_CHECKSUM_SIZE;

    u32 global_counters_buf[SERIALIZED_GLOBAL_COUNTER_COUNT] = {
        0x11111111__wbu,
        0x22222222__wbu,
        0x33333333__wbu,
    };
    Slice<u32> const global_counters = Slice<u32>::init_unsafe(
        global_counters_buf, SERIALIZED_GLOBAL_COUNTER_COUNT);

    u8 current_group_buf[fuzz_::MAX_KNOB_LEVELS] = {};
    current_group_buf[0] = 1;
    current_group_buf[2] = 0;

    fuzz_::KnobGroup group_data_0[2] = {
        {.hash = u64{0x1111111111111111},
         .values_bitset = u256{0b11},
         .backtrack_discovery_values = u256{0b10}},
        {.hash = u64{0x2222222222222222}, .values_bitset = u256{0b100}},
    };
    fuzz_::KnobGroup group_data_2[1] = {
        {.hash = u64{0x3333333333333333}, .values_bitset = u256{0b10000}},
    };

    SliceMut<fuzz_::KnobGroup> group_levels[fuzz_::MAX_KNOB_LEVELS];
    for (u64 i = 0; i < fuzz_::MAX_KNOB_LEVELS; i++) {
        group_levels[i] = SliceMut<fuzz_::KnobGroup>::init_dangling();
    }
    group_levels[0] = SliceMut<fuzz_::KnobGroup>::init_unsafe(group_data_0, 2);
    group_levels[2] = SliceMut<fuzz_::KnobGroup>::init_unsafe(group_data_2, 1);

    fuzz_::StateSnapshot const snapshot = {
        .fuzz_input = input,
        .current_knob_group = Slice<u8>::init_unsafe(current_group_buf,
                                                     sizeof(current_group_buf)),
        .current_level = u32{2},
        .groups_by_level = Slice<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
            group_levels, fuzz_::MAX_KNOB_LEVELS),
        .global_hit_counters = global_counters,
        .discovery_bitmap = u256{0b10101},
        .level_phase = fuzz_::LevelPhase::Backtracking,
        .resets = u64{0x1234},
    };

    alignas(fuzz_::KnobGroup) u8 serialized_buf[SERIALIZED_SIZE];
    __builtin_memset(serialized_buf, 0, sizeof(serialized_buf));
    assert_with_trace(
        fuzz_::SerializeStateStatus::Ok ==
            fuzz_::serialize_state(&err_bt, snapshot,
                                   SliceMut<u8>::init_unsafe(
                                       serialized_buf, sizeof(serialized_buf))),
        &err_bt);
    assert(Slice<u8>::init_unsafe(serialized_buf, INPUT_SIZE)
               .memcmp_unsafe(input) == 0);
    assert(Slice<u8>::init_unsafe(
               &serialized_buf[fuzz_::STATE_OFF_CURRENT_KNOB_GROUP],
               fuzz_::MAX_KNOB_LEVELS)
               .memcmp_unsafe(Slice<u8>::init_unsafe(
                   current_group_buf, sizeof(current_group_buf))) == 0);
    assert(Slice<u8>::init_unsafe(&serialized_buf[fuzz_::STATE_HEADER_SIZE],
                                  SERIALIZED_GLOBAL_COUNTER_COUNT * sizeof(u32))
               .memcmp_unsafe(global_counters.cast_unsafe<u8>()) == 0);
    assert(Slice<u8>::init_unsafe(
               &serialized_buf[fuzz_::STATE_OFF_DISCOVERY_BITMAP], sizeof(u256))
               .read_unaligned_unsafe<u256>(0) == snapshot.discovery_bitmap);
    assert(Slice<u8>::init_unsafe(&serialized_buf[fuzz_::STATE_OFF_LEVEL_PHASE],
                                  sizeof(u64))
               .read_unaligned_unsafe<u64>(0) ==
           (u64)fuzz_::LevelPhase::Backtracking);
    assert(Slice<u8>::init_unsafe(&serialized_buf[fuzz_::STATE_OFF_RESETS],
                                  sizeof(u64))
               .read_unaligned_unsafe<u64>(0) == snapshot.resets);

    SliceMut<fuzz_::KnobGroup> deserialized_levels[fuzz_::MAX_KNOB_LEVELS];
    for (u64 i = 0; i < fuzz_::MAX_KNOB_LEVELS; i++) {
        deserialized_levels[i] = SliceMut<fuzz_::KnobGroup>::init_dangling();
    }
    fuzz_::DeserializedState deserialized = {
        .fuzz_input = Slice<u8>::init_dangling(),
        .current_knob_group = Slice<u8>::init_dangling(),
        .current_level = 0,
        .global_hit_counters = Slice<u32>::init_dangling(),
        .discovery_bitmap = 0,
        .level_phase = fuzz_::LevelPhase::Grouping,
        .resets = 0,
    };
    assert_with_trace(fuzz_::DeserializeStateStatus::Ok ==
                          fuzz_::deserialize_state(
                              &err_bt,
                              SliceMut<u8>::init_unsafe(serialized_buf,
                                                        sizeof(serialized_buf)),
                              SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                                  deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
                              &deserialized),
                      &err_bt);
    assert(deserialized.fuzz_input.len() == INPUT_SIZE);
    assert(deserialized.fuzz_input.memcmp_unsafe(input) == 0);
    assert(deserialized.current_knob_group.memcmp_unsafe(Slice<u8>::init_unsafe(
               current_group_buf, sizeof(current_group_buf))) == 0);
    assert(deserialized.current_level == u32{2});
    assert(deserialized.global_hit_counters.len() ==
           SERIALIZED_GLOBAL_COUNTER_COUNT);
    assert(deserialized.global_hit_counters.cast_unsafe<u8>().memcmp_unsafe(
               global_counters.cast_unsafe<u8>()) == 0);
    assert(deserialized.discovery_bitmap == snapshot.discovery_bitmap);
    assert(deserialized.level_phase == fuzz_::LevelPhase::Backtracking);
    assert(deserialized.resets == snapshot.resets);
    assert(deserialized_levels[0].len() == 2);
    assert(deserialized_levels[0].as_const().cast_unsafe<u8>().memcmp_unsafe(
               Slice<u8>::init_unsafe((u8 const *)group_data_0,
                                      sizeof(group_data_0))) == 0);
    assert(deserialized_levels[1].len() == 0);
    assert(deserialized_levels[2].len() == 1);
    assert(deserialized_levels[2].as_const().cast_unsafe<u8>().memcmp_unsafe(
               Slice<u8>::init_unsafe((u8 const *)group_data_2,
                                      sizeof(group_data_2))) == 0);

    u8 small_buf[16];
    assert(fuzz_::SerializeStateStatus::InvalidOutputSize ==
           fuzz_::serialize_state(
               &err_bt, snapshot,
               SliceMut<u8>::init_unsafe(small_buf, sizeof(small_buf))));

    u8 large_buf[SERIALIZED_SIZE + 1];
    assert(fuzz_::SerializeStateStatus::InvalidOutputSize ==
           fuzz_::serialize_state(
               &err_bt, snapshot,
               SliceMut<u8>::init_unsafe(large_buf, sizeof(large_buf))));

    fuzz_::StateSnapshot const short_snapshot = {
        .fuzz_input = short_input,
        .current_knob_group = snapshot.current_knob_group,
        .current_level = snapshot.current_level,
        .groups_by_level = snapshot.groups_by_level,
        .global_hit_counters = global_counters,
        .discovery_bitmap = snapshot.discovery_bitmap,
        .level_phase = snapshot.level_phase,
        .resets = snapshot.resets,
    };
    assert(fuzz_::SerializeStateStatus::InvalidInputSize ==
           fuzz_::serialize_state(&err_bt, short_snapshot,
                                  SliceMut<u8>::init_unsafe(
                                      serialized_buf, sizeof(serialized_buf))));

    alignas(fuzz_::KnobGroup) u8 bad_serialized_buf[SERIALIZED_SIZE];
    __builtin_memcpy(bad_serialized_buf, serialized_buf,
                     sizeof(bad_serialized_buf));

    assert(fuzz_::DeserializeStateStatus::InvalidSize ==
           fuzz_::deserialize_state(
               &err_bt,
               SliceMut<u8>::init_unsafe(bad_serialized_buf,
                                         sizeof(bad_serialized_buf) - 1),
               SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                   deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
               &deserialized));

    bad_serialized_buf[0] ^= 0xff;
    assert(fuzz_::DeserializeStateStatus::BadChecksum ==
           fuzz_::deserialize_state(
               &err_bt,
               SliceMut<u8>::init_unsafe(bad_serialized_buf,
                                         sizeof(bad_serialized_buf)),
               SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                   deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
               &deserialized));

    __builtin_memcpy(bad_serialized_buf, serialized_buf,
                     sizeof(bad_serialized_buf));
    bad_serialized_buf[INPUT_SIZE] ^= 1;
    assert(fuzz_::DeserializeStateStatus::BadChecksum ==
           fuzz_::deserialize_state(
               &err_bt,
               SliceMut<u8>::init_unsafe(bad_serialized_buf,
                                         sizeof(bad_serialized_buf)),
               SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                   deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
               &deserialized));

    alignas(fuzz_::KnobGroup) u8 bad_phase_buf[SERIALIZED_SIZE];
    __builtin_memcpy(bad_phase_buf, serialized_buf, sizeof(bad_phase_buf));
    bad_phase_buf[fuzz_::STATE_OFF_LEVEL_PHASE] = 2;
    assert(fuzz_::DeserializeStateStatus::InvalidData ==
           fuzz_::deserialize_state(
               &err_bt,
               SliceMut<u8>::init_unsafe(bad_phase_buf, sizeof(bad_phase_buf)),
               SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                   deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
               &deserialized));

    fuzz_::DeserializedState loaded_file = {
        .fuzz_input = Slice<u8>::init_dangling(),
        .current_knob_group = Slice<u8>::init_dangling(),
        .current_level = 0,
        .global_hit_counters = Slice<u32>::init_dangling(),
        .discovery_bitmap = 0,
        .level_phase = fuzz_::LevelPhase::Grouping,
        .resets = 0,
    };
    assert(fuzz_::LoadStateStatus::NotFound ==
           fuzz_::load_state(&err_bt, &tmp_alloc, state_path,
                             SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                                 deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
                             &loaded_file));
    assert(tmp_alloc.offset() == tmp_initial_offset);

    assert(fuzz_::StoreStateStatus::Ok ==
           fuzz_::store_state(&err_bt, &store_rand, state_path, snapshot));

    assert(fuzz_::LoadStateStatus::Ok ==
           fuzz_::load_state(&err_bt, &tmp_alloc, state_path,
                             SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                                 deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
                             &loaded_file));
    assert(loaded_file.fuzz_input.len() == INPUT_SIZE);
    assert(loaded_file.fuzz_input.memcmp_unsafe(input) == 0);
    assert(loaded_file.current_knob_group.memcmp_unsafe(Slice<u8>::init_unsafe(
               current_group_buf, sizeof(current_group_buf))) == 0);
    assert(loaded_file.current_level == u32{2});
    assert(loaded_file.global_hit_counters.len() ==
           SERIALIZED_GLOBAL_COUNTER_COUNT);
    assert(loaded_file.global_hit_counters.cast_unsafe<u8>().memcmp_unsafe(
               global_counters.cast_unsafe<u8>()) == 0);
    assert(loaded_file.discovery_bitmap == snapshot.discovery_bitmap);
    assert(loaded_file.level_phase == fuzz_::LevelPhase::Backtracking);
    assert(loaded_file.resets == snapshot.resets);
    assert(deserialized_levels[0].len() == 2);
    assert(deserialized_levels[0].as_const().cast_unsafe<u8>().memcmp_unsafe(
               Slice<u8>::init_unsafe((u8 const *)group_data_0,
                                      sizeof(group_data_0))) == 0);
    assert(deserialized_levels[2].len() == 1);
    assert(tmp_alloc.offset() > tmp_initial_offset);
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

    assert(
        fuzz_::StoreStateStatus::SerializeFail ==
        fuzz_::store_state(&err_bt, &store_rand, state_path, short_snapshot));

    assert_with_trace(
        io::WriteFileStatus::Ok ==
            io::write_file(&err_bt, state_path,
                           Slice<u8>::init_unsafe(bad_serialized_buf,
                                                  sizeof(bad_serialized_buf))),
        &err_bt);
    assert(fuzz_::LoadStateStatus::Corrupt ==
           fuzz_::load_state(&err_bt, &tmp_alloc, state_path,
                             SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                                 deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
                             &loaded_file));
    assert(tmp_alloc.offset() == tmp_initial_offset);

    // Null pointer arguments.
    assert(
        fuzz_::DeserializeStateStatus::Nullptr ==
        fuzz_::deserialize_state(
            &err_bt,
            SliceMut<u8>::init_unsafe(serialized_buf, sizeof(serialized_buf)),
            SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
            nullptr));
    assert(fuzz_::StoreStateStatus::Nullptr ==
           fuzz_::store_state(&err_bt, nullptr, state_path, snapshot));

    u64 null_hash = 0;
    assert(fuzz_::HashFileStatus::Nullptr ==
           fuzz_::hash_file(&err_bt, &tmp_alloc, hash_path, nullptr));
    assert(fuzz_::HashFileStatus::Nullptr ==
           fuzz_::hash_file(&err_bt, nullptr, hash_path, &null_hash));
    assert(null_hash == U64_MAX);

    assert(fuzz_::LoadStateStatus::Nullptr ==
           fuzz_::load_state(&err_bt, nullptr, state_path,
                             SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                                 deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
                             &loaded_file));
    assert(fuzz_::LoadStateStatus::Nullptr ==
           fuzz_::load_state(&err_bt, &tmp_alloc, state_path,
                             SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                                 deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
                             nullptr));

    // Reading a directory as state fails with ReadFail and restores alloc.
    assert(fuzz_::LoadStateStatus::ReadFail ==
           fuzz_::load_state(&err_bt, &tmp_alloc, base_dir,
                             SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                                 deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
                             &loaded_file));
    assert(tmp_alloc.offset() == tmp_initial_offset);

    // serialize_state rejects overlapping input/output without modifying the
    // output buffer.
    alignas(fuzz_::KnobGroup) u8 overlap_buf[SERIALIZED_SIZE];
    __builtin_memset(overlap_buf, 0x5a, sizeof(overlap_buf));
    fuzz_::StateSnapshot const overlap_snapshot = {
        .fuzz_input = Slice<u8>::init_unsafe(overlap_buf, INPUT_SIZE),
        .current_knob_group = snapshot.current_knob_group,
        .current_level = snapshot.current_level,
        .groups_by_level = snapshot.groups_by_level,
        .global_hit_counters = global_counters,
        .discovery_bitmap = snapshot.discovery_bitmap,
        .level_phase = snapshot.level_phase,
        .resets = snapshot.resets,
    };
    assert(fuzz_::SerializeStateStatus::InputOutputOverlap ==
           fuzz_::serialize_state(
               &err_bt, overlap_snapshot,
               SliceMut<u8>::init_unsafe(overlap_buf, sizeof(overlap_buf))));
    for (u64 i = 0; i < sizeof(overlap_buf); i++) {
        assert(overlap_buf[i] == (u8)0x5a);
    }

    alignas(fuzz_::KnobGroup) u8 shifted_overlap_buf[SERIALIZED_SIZE + 8];
    __builtin_memset(shifted_overlap_buf, 0x5a, sizeof(shifted_overlap_buf));
    fuzz_::StateSnapshot const shifted_overlap_snapshot = {
        .fuzz_input =
            Slice<u8>::init_unsafe(&shifted_overlap_buf[8], INPUT_SIZE),
        .current_knob_group = snapshot.current_knob_group,
        .current_level = snapshot.current_level,
        .groups_by_level = snapshot.groups_by_level,
        .global_hit_counters = global_counters,
        .discovery_bitmap = snapshot.discovery_bitmap,
        .level_phase = snapshot.level_phase,
        .resets = snapshot.resets,
    };
    assert(fuzz_::SerializeStateStatus::InputOutputOverlap ==
           fuzz_::serialize_state(&err_bt, shifted_overlap_snapshot,
                                  SliceMut<u8>::init_unsafe(shifted_overlap_buf,
                                                            SERIALIZED_SIZE)));
    for (u64 i = 0; i < sizeof(shifted_overlap_buf); i++) {
        assert(shifted_overlap_buf[i] == (u8)0x5a);
    }

    // Exercise the engine state path computation and persistence across two
    // process invocations. ZX_FUZZ_SECS=0 makes each child exit before running
    // any target iteration while still loading and saving state.
    u8 engine_dir_buf[128];
    CString const engine_dir =
        make_engine_dir(&err_bt, engine_dir_buf, sizeof(engine_dir_buf));
    remove_dir_and_files_if_exists(engine_dir);
    mkdir_or_panic(engine_dir);

    // First run has no state file, so it creates a zeroed state file.
    run_fuzz_entry_child(engine_dir, false, 0);

    u8 engine_lock_path_buf[512];
    CString const engine_lock_path = join_path(
        engine_lock_path_buf, sizeof(engine_lock_path_buf),
        engine_dir.as_slice(), CString::init_unsafe("lock").as_slice());
    i32 lock_fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(&err_bt, engine_lock_path.ptr(),
                                    sys::O_RDONLY, 0, &lock_fd),
                      &err_bt);
    assert_with_trace(sys::CloseStatus::Ok == sys::close(&err_bt, lock_fd),
                      &err_bt);

    u8 engine_state_name[16];
    find_state_file_name(engine_dir, engine_state_name);
    u8 engine_state_path_buf[512];
    CString const engine_state_path = join_path(
        engine_state_path_buf, sizeof(engine_state_path_buf),
        engine_dir.as_slice(),
        Slice<u8>::init_unsafe(engine_state_name, sizeof(engine_state_name)));

    SliceMut<u8> engine_state_contents;
    assert_with_trace(io::ReadFileStatus::Ok ==
                          io::read_file(&err_bt, engine_state_path, 16,
                                        &tmp_alloc, &engine_state_contents),
                      &err_bt);
    assert_with_trace(fuzz_::DeserializeStateStatus::Ok ==
                          fuzz_::deserialize_state(
                              &err_bt, engine_state_contents,
                              SliceMut<SliceMut<fuzz_::KnobGroup>>::init_unsafe(
                                  deserialized_levels, fuzz_::MAX_KNOB_LEVELS),
                              &loaded_file),
                      &err_bt);
    u64 const engine_global_n = loaded_file.global_hit_counters.len();
    assert(engine_global_n > 0);
    u64 const engine_global_bytes = engine_global_n * sizeof(u32);
    u64 const engine_global_padded = ((engine_global_bytes + 7) / 8) * 8;
    assert(engine_state_contents.len() == fuzz_::STATE_HEADER_SIZE +
                                              engine_global_padded +
                                              fuzz_::STATE_CHECKSUM_SIZE);
    assert(loaded_file.fuzz_input.len() == INPUT_SIZE);
    assert(loaded_file.current_knob_group.len() == fuzz_::MAX_KNOB_LEVELS);
    for (u64 i = 0; i < fuzz_::MAX_KNOB_LEVELS; i++) {
        assert(loaded_file.current_knob_group.read_unsafe(i) == (u8)0);
    }
    for (u64 i = 0; i < engine_global_n; i++) {
        assert(loaded_file.global_hit_counters.read_unsafe(i) == 0);
    }
    assert(loaded_file.current_level == 0);
    assert(loaded_file.discovery_bitmap == 0);
    assert(loaded_file.level_phase == fuzz_::LevelPhase::Grouping);
    assert(loaded_file.resets == 0);
    for (u64 i = 0; i < fuzz_::MAX_KNOB_LEVELS; i++) {
        assert(deserialized_levels[i].len() == 0);
    }
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

    // Build a state matching this executable's actual guard count, persist
    // nonzero global hit counters, and verify a second run preserves it,
    // even with a trailing slash in ZX_FUZZ_PATH.
    SliceMut<u32> engine_global_counters;
    assert_with_trace(
        AllocStatus::Ok ==
            alloc.alloc<u32>(&err_bt, engine_global_n, &engine_global_counters),
        &err_bt);
    for (u64 i = 0; i < engine_global_n; i++) {
        engine_global_counters.write_unsafe(i, (u32)(i + 1));
    }
    u64 const engine_serialized_size =
        fuzz_::STATE_HEADER_SIZE + engine_global_padded +
        SERIALIZED_GROUP_COUNT * sizeof(fuzz_::KnobGroup) +
        fuzz_::STATE_CHECKSUM_SIZE;
    SliceMut<u8> engine_serialized_buf;
    assert_with_trace(AllocStatus::Ok ==
                          alloc.alloc<u8>(&err_bt, engine_serialized_size,
                                          &engine_serialized_buf),
                      &err_bt);
    fuzz_::StateSnapshot const engine_snapshot = {
        .fuzz_input = input,
        .current_knob_group = snapshot.current_knob_group,
        .current_level = snapshot.current_level,
        .groups_by_level = snapshot.groups_by_level,
        .global_hit_counters = engine_global_counters.as_const(),
        .discovery_bitmap = u256{0b1001},
        .level_phase = fuzz_::LevelPhase::Backtracking,
        .resets = u64{9},
    };
    assert_with_trace(fuzz_::SerializeStateStatus::Ok ==
                          fuzz_::serialize_state(&err_bt, engine_snapshot,
                                                 engine_serialized_buf),
                      &err_bt);
    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, engine_state_path,
                                         engine_serialized_buf.as_const()),
                      &err_bt);
    run_fuzz_entry_child(engine_dir, true, 0);

    u8 engine_state_name_after[16];
    find_state_file_name(engine_dir, engine_state_name_after);
    assert(Slice<u8>::init_unsafe(engine_state_name, sizeof(engine_state_name))
               .memcmp_unsafe(Slice<u8>::init_unsafe(
                   engine_state_name_after, sizeof(engine_state_name_after))) ==
           0);

    assert_with_trace(io::ReadFileStatus::Ok ==
                          io::read_file(&err_bt, engine_state_path, 16,
                                        &tmp_alloc, &engine_state_contents),
                      &err_bt);
    assert(engine_state_contents.len() == engine_serialized_size);
    assert(engine_state_contents.as_const().memcmp_unsafe(
               engine_serialized_buf.as_const()) == 0);
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

    // A broken state file is a hard error; atomic writes mean it should never
    // be produced normally.
    assert_with_trace(
        io::WriteFileStatus::Ok ==
            io::write_file(&err_bt, engine_state_path,
                           Slice<u8>::init_unsafe(bad_serialized_buf,
                                                  sizeof(bad_serialized_buf))),
        &err_bt);
    run_fuzz_entry_child(engine_dir, false, 1);

    // A state path that fails to be read (here it is a directory) is not a
    // corruption case, so the engine panics instead of discarding state.
    unlink_if_exists(&err_bt, engine_state_path);
    mkdir_or_panic(engine_state_path);
    run_fuzz_entry_child(engine_dir, false, 1);
    rmdir_or_panic(engine_state_path);
    remove_dir_and_files_if_exists(engine_dir);

    unlink_if_exists(&err_bt, valid_path);
    unlink_if_exists(&err_bt, short_path);
    unlink_if_exists(&err_bt, wrong_path);
    unlink_if_exists(&err_bt, invalid_hex_path);
    unlink_if_exists(&err_bt, short_name_path);
    unlink_if_exists(&err_bt, stats_path);
    unlink_if_exists(&err_bt, state_path);
    unlink_if_exists(&err_bt, hash_path);
    rmdir_or_panic(crash_dir);
    rmdir_or_panic(base_dir);

    assert_with_trace(
        sys::MMapStatus::Ok == sys::munmap(&err_bt, arena, ARENA_CAP), &err_bt);

    return 0;
}
