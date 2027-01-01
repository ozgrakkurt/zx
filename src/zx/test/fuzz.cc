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

struct TestPersistedStateBacking {
    u8 fuzz_input[fuzz_::FUZZ_INPUT_SIZE];
    u8 current_knob_group[fuzz_::FUZZ_INPUT_SIZE];
    fuzz_::KnobGroup knob_storage[4];
    u32 knob_ends[4];
    u32 global_hit_map[1];
};

static fuzz_::PersistedState
make_test_persisted_state(TestPersistedStateBacking *backing) {
    __builtin_memset(backing, 0, sizeof(*backing));
    fuzz_::KnobGroups const knob_groups = {
        .m_storage =
            SliceMut<fuzz_::KnobGroup>::init_unsafe(backing->knob_storage, 4),
        .m_ends = SliceMut<u32>::init_unsafe(backing->knob_ends, 4),
        .m_offset = 0,
    };
    return fuzz_::PersistedState{
        .fuzz_input = SliceMut<u8>::init_unsafe(backing->fuzz_input,
                                                sizeof(backing->fuzz_input)),
        .current_knob_group = SliceMut<u8>::init_unsafe(
            backing->current_knob_group, sizeof(backing->current_knob_group)),
        .knob_groups = knob_groups,
        .global_hit_map =
            SliceMut<u32>::init_unsafe(backing->global_hit_map, 1),
        .discovery_bitset = 0,
        .n_resets = 0,
        .current_level = 0,
    };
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

static void consume_one_make_input(void *, fuzz::Input *input) {
    (void)input->next(1);
}

static void exit_42_target(void *) { sys::exit_group(42); }

static void panic_target(void *) { panic(); }

static void run_fuzz_entry_child_custom(
    CString fuzz_path, bool trailing_slash, i8_c *secs_env,
    i32 expected_exit_code, void *usr_ctx,
    void (*make_input)(void *, fuzz::Input *), void (*target)(void *)) {
    i8_c fuzz_env[] = "ZX_FUZZ=1";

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
            .usr_ctx = usr_ctx,
            .make_input = make_input,
            .target = target,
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

static void run_fuzz_entry_child(CString fuzz_path, bool trailing_slash,
                                 i32 expected_exit_code) {
    i8_c secs_env[] = "ZX_FUZZ_SECS=0";
    run_fuzz_entry_child_custom(fuzz_path, trailing_slash, secs_env,
                                expected_exit_code, nullptr, unused_make_input,
                                unused_target);
}

static CString seed_state_file(Backtrace *err_bt, CString dir,
                               Slice<u8> serialized, u8 *path_buf,
                               u64 path_buf_len) {
    run_fuzz_entry_child(dir, false, 0);
    u8 state_name[16];
    find_state_file_name(dir, state_name);
    CString const path =
        join_path(path_buf, path_buf_len, dir.as_slice(),
                  Slice<u8>::init_unsafe(state_name, sizeof(state_name)));
    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(err_bt, path, serialized),
                      err_bt);
    return path;
}

int main() {
    Backtrace err_bt = Backtrace::init();

    // Input::next returns successive knob bytes and tracks how many were
    // read.
    u8 knob_buf[4] = {(u8)10, (u8)200, (u8)0, (u8)254};
    u8 knob_limits[4] = {0, 0, 0, 0};
    fuzz::Input knob_input = fuzz::Input::init_(
        Slice<u8>::init_unsafe(knob_buf, sizeof(knob_buf)),
        SliceMut<u8>::init_unsafe(knob_limits, sizeof(knob_limits)));
    for (u64 i = 0; i < 4; i++) {
        assert(knob_input.n_read_() == i);
        assert(knob_input.next(255) == knob_buf[i]);
        assert(knob_limits[i] == 255);
        assert(knob_input.n_read_() == i + 1);
    }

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
    Slice<Slice<u8>> loaded = Slice<Slice<u8>>::init_dangling();
    assert_with_trace(fuzz_::LoadCrashingInputsStatus::Ok ==
                          fuzz_::load_crashing_inputs(&err_bt, &tmp_alloc,
                                                      fuzz_path_cstr, &loaded),
                      &err_bt);
    assert(loaded.len() == 0);
    assert(tmp_alloc.offset() == tmp_initial_offset);

    // Saving creates the missing crash directory.
    assert_with_trace(
        fuzz_::SaveCrashingInputStatus::Ok ==
            fuzz_::save_crashing_input_impl(&err_bt, fuzz_path_cstr, input),
        &err_bt);
    // Saving the same input twice overwrites the same file.
    assert_with_trace(
        fuzz_::SaveCrashingInputStatus::Ok ==
            fuzz_::save_crashing_input_impl(&err_bt, fuzz_path_cstr, input),
        &err_bt);

    SliceMut<u8> saved_contents;
    assert_with_trace(
        io::ReadFileStatus::Ok ==
            io::read_file(&err_bt, valid_path, 16, &alloc, &saved_contents),
        &err_bt);
    assert(saved_contents.len() == INPUT_SIZE);
    assert(saved_contents.as_const().memcmp_unsafe(input) == 0);

    assert_with_trace(fuzz_::LoadCrashingInputsStatus::Ok ==
                          fuzz_::load_crashing_inputs(&err_bt, &tmp_alloc,
                                                      fuzz_path_cstr, &loaded),
                      &err_bt);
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

    assert_with_trace(fuzz_::LoadCrashingInputsStatus::Ok ==
                          fuzz_::load_crashing_inputs(&err_bt, &tmp_alloc,
                                                      fuzz_path_cstr, &loaded),
                      &err_bt);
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
        .make_input_ns = u64{7'900'000},
        .target_ns = u64{89'500'000},
        .process_coverage_ns = u64{11'200'000},
        .grouping_ns = u64{12'900'000},
        .backtracking_ns = u64{13'100'000},
        .exploration_ns = u64{14'800'000},
        .grouping_iters = u64{101},
        .backtracking_iters = u64{202},
        .exploration_iters = u64{303},
    };
    assert_with_trace(fuzz_::WriteStatsStatus::Ok ==
                          fuzz_::write_stats(&err_bt, fuzz_path, &stats, u64{4},
                                             u64{2'000'000'000}),
                      &err_bt);

    char const expected_stats_text[] = "Total iterations = 123456\n"
                                       "Iterations per second = 61728\n"
                                       "Total time (ms) = 2000\n"
                                       "Max knob depth = 42\n"
                                       "Resets = 4\n"
                                       "Make input time (ms) = 7\n"
                                       "Target time (ms) = 89\n"
                                       "Process coverage time (ms) = 11\n"
                                       "Grouping time (ms) = 12\n"
                                       "Grouping iterations = 101\n"
                                       "Backtracking time (ms) = 13\n"
                                       "Backtracking iterations = 202\n"
                                       "Exploration time (ms) = 14\n"
                                       "Exploration iterations = 303\n";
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
    };
    assert_with_trace(
        fuzz_::WriteStatsStatus::Ok ==
            fuzz_::write_stats(&err_bt, fuzz_path, &zero_stats, u64{0}, u64{0}),
        &err_bt);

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

    // write_stats is fallible and reports failures instead of panicking.
    assert(fuzz_::WriteStatsStatus::Nullptr ==
           fuzz_::write_stats(&err_bt, fuzz_path, nullptr, u64{0}, u64{0}));
    assert(fuzz_::WriteStatsStatus::InvalidInput ==
           fuzz_::write_stats(&err_bt, Slice<u8>::init_dangling(), &stats,
                              u64{0}, u64{0}));
    assert(fuzz_::WriteStatsStatus::InvalidInput ==
           fuzz_::write_stats(&err_bt,
                              CString::init_unsafe("relative").as_slice(),
                              &stats, u64{0}, u64{0}));
    {
        u8 long_buf[5000];
        __builtin_memset(long_buf, 'a', sizeof(long_buf));
        long_buf[0] = '/';
        long_buf[sizeof(long_buf) - 1] = 0;
        CString const long_path = CString::init_unsafe((char const *)long_buf);
        assert(fuzz_::WriteStatsStatus::PathTooLong ==
               fuzz_::write_stats(&err_bt, long_path.as_slice(), &stats, u64{0},
                                  u64{0}));
    }
    {
        u8 missing_dir_buf[128];
        CString const missing_dir =
            make_path(missing_dir_buf, sizeof(missing_dir_buf), fuzz_path,
                      "/missing_stats_dir");
        assert(fuzz_::WriteStatsStatus::WriteFail ==
               fuzz_::write_stats(&err_bt, missing_dir.as_slice(), &stats,
                                  u64{0}, u64{0}));
    }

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

    constexpr u64 SERIALIZED_BUF_CAP = 16384;
    u8 serialized_buf[SERIALIZED_BUF_CAP];
    __builtin_memset(serialized_buf, 0, sizeof(serialized_buf));
    TestPersistedStateBacking ser_backing;
    fuzz_::PersistedState ser_state = make_test_persisted_state(&ser_backing);
    ser_state.fuzz_input.memcpy_from_unsafe(input);
    WriteCursor ser_cursor = WriteCursor::init(
        SliceMut<u8>::init_unsafe(serialized_buf, sizeof(serialized_buf)));
    assert_with_trace(
        fuzz_::SerializeStateStatus::Ok ==
            fuzz_::serialize_state(&err_bt, &ser_state, &ser_cursor),
        &err_bt);
    u64 const serialized_len = ser_cursor.offset();
    assert(serialized_len > INPUT_SIZE);
    assert(Slice<u8>::init_unsafe(serialized_buf, INPUT_SIZE)
               .memcmp_unsafe(input) == 0);

    TestPersistedStateBacking deser_backing;
    fuzz_::PersistedState deser_state =
        make_test_persisted_state(&deser_backing);
    Cursor deser_cursor =
        Cursor::init(Slice<u8>::init_unsafe(serialized_buf, serialized_len));
    assert_with_trace(
        fuzz_::DeserializeStateStatus::Ok ==
            fuzz_::deserialize_state(&err_bt, &deser_cursor, &deser_state),
        &err_bt);
    assert(deser_cursor.is_finished());
    assert(deser_state.fuzz_input.as_const().len() == INPUT_SIZE);
    assert(deser_state.fuzz_input.as_const().memcmp_unsafe(input) == 0);

    u8 small_buf[16];
    WriteCursor small_cursor = WriteCursor::init(
        SliceMut<u8>::init_unsafe(small_buf, sizeof(small_buf)));
    assert(fuzz_::SerializeStateStatus::WriteFail ==
           fuzz_::serialize_state(&err_bt, &ser_state, &small_cursor));

    TestPersistedStateBacking short_backing;
    fuzz_::PersistedState short_state =
        make_test_persisted_state(&short_backing);
    short_state.fuzz_input =
        SliceMut<u8>::init_unsafe(short_buf, sizeof(short_buf));
    WriteCursor short_cursor = WriteCursor::init(
        SliceMut<u8>::init_unsafe(serialized_buf, sizeof(serialized_buf)));
    assert(fuzz_::SerializeStateStatus::InvalidState ==
           fuzz_::serialize_state(&err_bt, &short_state, &short_cursor));

    u8 bad_serialized_buf[SERIALIZED_BUF_CAP];
    __builtin_memcpy(bad_serialized_buf, serialized_buf, serialized_len);

    Cursor truncated_cursor = Cursor::init(
        Slice<u8>::init_unsafe(bad_serialized_buf, serialized_len - 1));
    assert(fuzz_::DeserializeStateStatus::InvalidInput ==
           fuzz_::deserialize_state(&err_bt, &truncated_cursor, &deser_state));

    bad_serialized_buf[serialized_len - 1] ^= 0xff;
    Cursor bad_checksum_cursor = Cursor::init(
        Slice<u8>::init_unsafe(bad_serialized_buf, serialized_len));
    assert(
        fuzz_::DeserializeStateStatus::InvalidChecksum ==
        fuzz_::deserialize_state(&err_bt, &bad_checksum_cursor, &deser_state));

    __builtin_memcpy(bad_serialized_buf, serialized_buf, serialized_len);
    bad_serialized_buf[INPUT_SIZE] ^= 1;
    Cursor bad_data_cursor = Cursor::init(
        Slice<u8>::init_unsafe(bad_serialized_buf, serialized_len));
    assert(fuzz_::DeserializeStateStatus::InvalidChecksum ==
           fuzz_::deserialize_state(&err_bt, &bad_data_cursor, &deser_state));

    TestPersistedStateBacking loaded_backing;
    fuzz_::PersistedState loaded_state =
        make_test_persisted_state(&loaded_backing);
    SliceMut<u8> const state_scratch = tmp_alloc.m_mem.slice_unsafe(
        tmp_alloc.offset(), tmp_alloc.capacity_left());
    assert(
        fuzz_::LoadStateStatus::NotFound ==
        fuzz_::load_state(&err_bt, state_scratch, state_path, &loaded_state));
    assert(tmp_alloc.offset() == tmp_initial_offset);

    assert(fuzz_::StoreStateStatus::Ok ==
           fuzz_::store_state(&err_bt, state_scratch, &store_rand, state_path,
                              &ser_state));

    assert(
        fuzz_::LoadStateStatus::Ok ==
        fuzz_::load_state(&err_bt, state_scratch, state_path, &loaded_state));
    assert(loaded_state.fuzz_input.as_const().len() == INPUT_SIZE);
    assert(loaded_state.fuzz_input.as_const().memcmp_unsafe(input) == 0);
    assert(tmp_alloc.offset() == tmp_initial_offset);

    assert(fuzz_::StoreStateStatus::SerializeFail ==
           fuzz_::store_state(&err_bt, state_scratch, &store_rand, state_path,
                              &short_state));

    assert_with_trace(
        io::WriteFileStatus::Ok ==
            io::write_file(
                &err_bt, state_path,
                Slice<u8>::init_unsafe(bad_serialized_buf, serialized_len)),
        &err_bt);
    assert(
        fuzz_::LoadStateStatus::BadFile ==
        fuzz_::load_state(&err_bt, state_scratch, state_path, &loaded_state));
    assert(tmp_alloc.offset() == tmp_initial_offset);

    // Null pointer arguments.
    assert(fuzz_::DeserializeStateStatus::Nullptr ==
           fuzz_::deserialize_state(&err_bt, nullptr, &deser_state));
    assert(fuzz_::SerializeStateStatus::Nullptr ==
           fuzz_::serialize_state(&err_bt, nullptr, &ser_cursor));
    assert(fuzz_::StoreStateStatus::Nullptr ==
           fuzz_::store_state(&err_bt, state_scratch, nullptr, state_path,
                              &ser_state));
    assert(fuzz_::StoreStateStatus::Nullptr ==
           fuzz_::store_state(&err_bt, state_scratch, &store_rand, state_path,
                              nullptr));

    u64 null_hash = 0;
    assert(fuzz_::HashFileStatus::Nullptr ==
           fuzz_::hash_file(&err_bt, &tmp_alloc, hash_path, nullptr));
    assert(fuzz_::HashFileStatus::Nullptr ==
           fuzz_::hash_file(&err_bt, nullptr, hash_path, &null_hash));
    assert(null_hash == U64_MAX);

    assert(fuzz_::LoadStateStatus::Nullptr ==
           fuzz_::load_state(&err_bt, state_scratch, state_path, nullptr));

    // Reading a directory as state fails with ReadFail and restores alloc.
    assert(fuzz_::LoadStateStatus::ReadFail ==
           fuzz_::load_state(&err_bt, state_scratch, base_dir, &loaded_state));
    assert(tmp_alloc.offset() == tmp_initial_offset);

    // serialize_state rejects overlapping input/output without modifying the
    // output buffer.
    u8 overlap_buf[SERIALIZED_BUF_CAP];
    __builtin_memset(overlap_buf, 0x5a, sizeof(overlap_buf));
    TestPersistedStateBacking overlap_backing;
    fuzz_::PersistedState overlap_state =
        make_test_persisted_state(&overlap_backing);
    overlap_state.fuzz_input =
        SliceMut<u8>::init_unsafe(overlap_buf, INPUT_SIZE);
    WriteCursor overlap_cursor = WriteCursor::init(
        SliceMut<u8>::init_unsafe(overlap_buf, sizeof(overlap_buf)));
    assert(fuzz_::SerializeStateStatus::WriteFail ==
           fuzz_::serialize_state(&err_bt, &overlap_state, &overlap_cursor));
    for (u64 i = 0; i < sizeof(overlap_buf); i++) {
        assert(overlap_buf[i] == (u8)0x5a);
    }

    // Exercise the engine state path computation and persistence across two
    // process invocations. ZX_FUZZ_SECS=0 makes each child exit before running
    // any target iteration while still loading and saving state.
    u8 engine_dir_buf[128];
    CString const engine_dir =
        make_engine_dir(&err_bt, engine_dir_buf, sizeof(engine_dir_buf));
    remove_dir_and_files_if_exists(engine_dir);
    mkdir_or_panic(engine_dir);

    // First run has no state file, so it creates a fresh state file with a
    // randomized input and otherwise zeroed fields.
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
    assert(engine_state_contents.len() == serialized_len);
    TestPersistedStateBacking engine_backing;
    fuzz_::PersistedState engine_state =
        make_test_persisted_state(&engine_backing);
    Cursor engine_cursor = Cursor::init(engine_state_contents.as_const());
    assert_with_trace(
        fuzz_::DeserializeStateStatus::Ok ==
            fuzz_::deserialize_state(&err_bt, &engine_cursor, &engine_state),
        &err_bt);
    assert(engine_cursor.is_finished());
    assert(engine_state.fuzz_input.as_const().len() == INPUT_SIZE);
    for (u64 i = 0; i < INPUT_SIZE; i++) {
        assert(engine_state.current_knob_group.as_const().read_unsafe(i) ==
               (u8)0);
    }
    assert(engine_state.knob_groups.len() == 0);
    assert(engine_state.global_hit_map.read_unsafe(0) == 0);
    assert(engine_state.discovery_bitset == 0);
    assert(engine_state.n_resets == 0);
    assert(engine_state.current_level == 0);
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

    // The second run sees the valid nonzero state and writes it back
    // unchanged, even with a trailing slash in ZX_FUZZ_PATH.
    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, engine_state_path,
                                         Slice<u8>::init_unsafe(
                                             serialized_buf, serialized_len)),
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
    assert(engine_state_contents.len() == serialized_len);
    assert(engine_state_contents.as_const().memcmp_unsafe(
               Slice<u8>::init_unsafe(serialized_buf, serialized_len)) == 0);
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

    // A populated persisted state (knob levels, nonzero current_level,
    // discovery bitset and resets) round-trips through the engine's
    // load_state/on_exit path unchanged.
    {
        u8 populated_ser_buf[SERIALIZED_BUF_CAP];
        __builtin_memset(populated_ser_buf, 0, sizeof(populated_ser_buf));
        TestPersistedStateBacking populated_backing;
        fuzz_::PersistedState populated =
            make_test_persisted_state(&populated_backing);
        for (u64 i = 0; i < INPUT_SIZE; i++) {
            populated.fuzz_input.write_unsafe(i, (u8)(i * 3 + 1));
            populated.current_knob_group.write_unsafe(i, (u8)(i * 5 + 2));
        }
        populated.global_hit_map.write_unsafe(0, 0xdeadbeef);
        populated.discovery_bitset = ((u256)1 << 130) | (u256)7;
        populated.n_resets = 7;
        fuzz_::KnobGroup const g0 = {
            .values_bitset = (u256)0b11,
            .backtrack_discovery_bitset = (u256)1,
            .hash = 11,
        };
        fuzz_::KnobGroup const g1 = {
            .values_bitset = (u256)0b101,
            .backtrack_discovery_bitset = (u256)2,
            .hash = 12,
        };
        assert(fuzz_::KnobGroups::PushStatus::Ok ==
               populated.knob_groups.push(
                   &err_bt, Slice<fuzz_::KnobGroup>::init_unsafe(&g0, 1)));
        assert(fuzz_::KnobGroups::PushStatus::Ok ==
               populated.knob_groups.push(
                   &err_bt, Slice<fuzz_::KnobGroup>::init_unsafe(&g1, 1)));
        populated.current_level = populated.knob_groups.len();
        assert(populated.current_level == 2);

        WriteCursor populated_wc = WriteCursor::init(SliceMut<u8>::init_unsafe(
            populated_ser_buf, sizeof(populated_ser_buf)));
        assert_with_trace(
            fuzz_::SerializeStateStatus::Ok ==
                fuzz_::serialize_state(&err_bt, &populated, &populated_wc),
            &err_bt);
        u64 const populated_len = populated_wc.offset();
        assert(populated_len > serialized_len);

        assert_with_trace(
            io::WriteFileStatus::Ok ==
                io::write_file(
                    &err_bt, engine_state_path,
                    Slice<u8>::init_unsafe(populated_ser_buf, populated_len)),
            &err_bt);
        run_fuzz_entry_child(engine_dir, false, 0);

        assert_with_trace(io::ReadFileStatus::Ok ==
                              io::read_file(&err_bt, engine_state_path, 16,
                                            &tmp_alloc, &engine_state_contents),
                          &err_bt);
        assert(engine_state_contents.len() == populated_len);
        assert(engine_state_contents.as_const().memcmp_unsafe(
                   Slice<u8>::init_unsafe(populated_ser_buf, populated_len)) ==
               0);
        assert_with_trace(AllocResizeStatus::Ok ==
                              tmp_alloc.resize(&err_bt, tmp_initial_offset),
                          &err_bt);
    }

    // Crashing inputs are re-run through the engine before the main loop.
    {
        u8 rerun_dir_buf[128];
        CString const rerun_dir =
            make_engine_dir(&err_bt, rerun_dir_buf, sizeof(rerun_dir_buf));
        remove_dir_and_files_if_exists(rerun_dir);
        mkdir_or_panic(rerun_dir);
        assert_with_trace(
            fuzz_::SaveCrashingInputStatus::Ok ==
                fuzz_::save_crashing_input_impl(&err_bt, rerun_dir, input),
            &err_bt);
        i8_c secs_zero[] = "ZX_FUZZ_SECS=0";
        run_fuzz_entry_child_custom(rerun_dir, false, secs_zero, 42, nullptr,
                                    consume_one_make_input, exit_42_target);
        remove_dir_and_files_if_exists(rerun_dir);
    }

    // The engine zeroes the knob at the current level before running the
    // target while grouping, so the saved crashing input is the loaded input
    // with its first byte zeroed.
    u8 panic_expected_buf[INPUT_SIZE];
    __builtin_memcpy(panic_expected_buf, input_buf, sizeof(panic_expected_buf));
    panic_expected_buf[0] = 0;
    Slice<u8> const panic_expected_input =
        Slice<u8>::init_unsafe(panic_expected_buf, sizeof(panic_expected_buf));

    // A panic inside the fuzz target saves the current fuzz input through
    // save_crashing_input_ and exits.
    {
        u8 panic_dir_buf[128];
        CString const panic_dir =
            make_engine_dir(&err_bt, panic_dir_buf, sizeof(panic_dir_buf));
        remove_dir_and_files_if_exists(panic_dir);
        mkdir_or_panic(panic_dir);
        u8 panic_state_path_buf[512];
        seed_state_file(&err_bt, panic_dir,
                        Slice<u8>::init_unsafe(serialized_buf, serialized_len),
                        panic_state_path_buf, sizeof(panic_state_path_buf));
        i8_c secs_one[] = "ZX_FUZZ_SECS=1";
        run_fuzz_entry_child_custom(panic_dir, false, secs_one, 1, nullptr,
                                    consume_one_make_input, panic_target);

        Slice<Slice<u8>> panic_loaded = Slice<Slice<u8>>::init_dangling();
        assert_with_trace(fuzz_::LoadCrashingInputsStatus::Ok ==
                              fuzz_::load_crashing_inputs(&err_bt, &tmp_alloc,
                                                          panic_dir,
                                                          &panic_loaded),
                          &err_bt);
        assert(panic_loaded.len() == 1);
        assert(panic_loaded.read_unsafe(0).len() == INPUT_SIZE);
        assert(panic_loaded.read_unsafe(0).memcmp_unsafe(
                   panic_expected_input) == 0);
        assert_with_trace(AllocResizeStatus::Ok ==
                              tmp_alloc.resize(&err_bt, tmp_initial_offset),
                          &err_bt);
        remove_dir_and_files_if_exists(panic_dir);
    }

    // A failed crash-save (the hash path is a directory) still exits cleanly
    // and goes through the panic warning path.
    {
        u8 panic_fail_dir_buf[128];
        CString const panic_fail_dir = make_engine_dir(
            &err_bt, panic_fail_dir_buf, sizeof(panic_fail_dir_buf));
        remove_dir_and_files_if_exists(panic_fail_dir);
        mkdir_or_panic(panic_fail_dir);
        u8 panic_fail_state_path_buf[512];
        seed_state_file(&err_bt, panic_fail_dir,
                        Slice<u8>::init_unsafe(serialized_buf, serialized_len),
                        panic_fail_state_path_buf,
                        sizeof(panic_fail_state_path_buf));

        u8 panic_fail_crash_buf[256];
        CString const panic_fail_crash =
            make_path(panic_fail_crash_buf, sizeof(panic_fail_crash_buf),
                      panic_fail_dir.as_slice(), "/crash");
        mkdir_or_panic(panic_fail_crash);
        u8 panic_fail_crash_slash_buf[258];
        CString const panic_fail_crash_slash = make_path(
            panic_fail_crash_slash_buf, sizeof(panic_fail_crash_slash_buf),
            panic_fail_dir.as_slice(), "/crash/");

        u64 const expected_hash = rapidhash_v3::hash(panic_expected_input, 0);
        u8 hash_dir_buf[512];
        CString const hash_dir = make_crash_file_path(
            hash_dir_buf, sizeof(hash_dir_buf),
            panic_fail_crash_slash.as_slice(), expected_hash);
        mkdir_or_panic(hash_dir);

        i8_c secs_one[] = "ZX_FUZZ_SECS=1";
        run_fuzz_entry_child_custom(panic_fail_dir, false, secs_one, 1, nullptr,
                                    consume_one_make_input, panic_target);

        Slice<Slice<u8>> panic_loaded = Slice<Slice<u8>>::init_dangling();
        assert_with_trace(fuzz_::LoadCrashingInputsStatus::Ok ==
                              fuzz_::load_crashing_inputs(&err_bt, &tmp_alloc,
                                                          panic_fail_dir,
                                                          &panic_loaded),
                          &err_bt);
        assert(panic_loaded.len() == 0);
        assert_with_trace(AllocResizeStatus::Ok ==
                              tmp_alloc.resize(&err_bt, tmp_initial_offset),
                          &err_bt);
        remove_dir_and_files_if_exists(panic_fail_dir);
    }

    // A broken state file is a hard error; atomic writes mean it should never
    // be produced normally.
    assert_with_trace(
        io::WriteFileStatus::Ok ==
            io::write_file(
                &err_bt, engine_state_path,
                Slice<u8>::init_unsafe(bad_serialized_buf, serialized_len)),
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
