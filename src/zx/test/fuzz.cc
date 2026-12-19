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
    fmt.push_u64_hex(name_val, &overflow);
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

int main() {
    Backtrace err_bt = Backtrace::init();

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
        .make_input_ms = u64{7},
        .target_ms = u64{89},
    };
    fuzz_::write_stats(&err_bt, fuzz_path, &stats, u64{2'000'000'000});

    char const expected_stats_text[] = "Total iterations = 123456\n"
                                       "Iterations per second = 61728\n"
                                       "Total time (ms) = 2000\n"
                                       "Max knob depth = 42\n"
                                       "Make input time (ms) = 7\n"
                                       "Target time (ms) = 89\n";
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
        .make_input_ms = u64{0},
        .target_ms = u64{0},
    };
    fuzz_::write_stats(&err_bt, fuzz_path, &zero_stats, u64{0});

    char const expected_zero_stats_text[] = "Total iterations = 0\n"
                                            "Iterations per second = 0\n"
                                            "Total time (ms) = 0\n"
                                            "Max knob depth = 0\n"
                                            "Make input time (ms) = 0\n"
                                            "Target time (ms) = 0\n";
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

    u8 serialized_buf[fuzz_::STATE_SERIALIZED_SIZE];
    __builtin_memset(serialized_buf, 0, sizeof(serialized_buf));
    assert_with_trace(
        fuzz_::SerializeStateStatus::Ok ==
            fuzz_::serialize_state(&err_bt, input,
                                   SliceMut<u8>::init_unsafe(
                                       serialized_buf, sizeof(serialized_buf))),
        &err_bt);
    assert(Slice<u8>::init_unsafe(serialized_buf, INPUT_SIZE)
               .memcmp_unsafe(input) == 0);
    u64 serialized_hash = 0;
    __builtin_memcpy(&serialized_hash, &serialized_buf[INPUT_SIZE],
                     sizeof(serialized_hash));
    assert(serialized_hash == input_hash);

    Slice<u8> deserialized_input = Slice<u8>::init_dangling();
    assert_with_trace(
        fuzz_::DeserializeStateStatus::Ok ==
            fuzz_::deserialize_state(
                &err_bt,
                Slice<u8>::init_unsafe(serialized_buf, sizeof(serialized_buf)),
                &deserialized_input),
        &err_bt);
    assert(deserialized_input.len() == INPUT_SIZE);
    assert(deserialized_input.memcmp_unsafe(input) == 0);

    u8 small_buf[16];
    assert(fuzz_::SerializeStateStatus::InvalidOutputSize ==
           fuzz_::serialize_state(
               &err_bt, input,
               SliceMut<u8>::init_unsafe(small_buf, sizeof(small_buf))));

    u8 large_buf[fuzz_::STATE_SERIALIZED_SIZE + 1];
    assert(fuzz_::SerializeStateStatus::InvalidOutputSize ==
           fuzz_::serialize_state(
               &err_bt, input,
               SliceMut<u8>::init_unsafe(large_buf, sizeof(large_buf))));

    assert(fuzz_::SerializeStateStatus::InvalidInputSize ==
           fuzz_::serialize_state(&err_bt, short_input,
                                  SliceMut<u8>::init_unsafe(
                                      serialized_buf, sizeof(serialized_buf))));

    u8 bad_serialized_buf[fuzz_::STATE_SERIALIZED_SIZE];
    __builtin_memcpy(bad_serialized_buf, serialized_buf,
                     sizeof(bad_serialized_buf));

    assert(fuzz_::DeserializeStateStatus::InvalidSize ==
           fuzz_::deserialize_state(
               &err_bt,
               Slice<u8>::init_unsafe(bad_serialized_buf,
                                      sizeof(bad_serialized_buf) - 1),
               &deserialized_input));

    bad_serialized_buf[0] ^= 0xff;
    assert(fuzz_::DeserializeStateStatus::BadChecksum ==
           fuzz_::deserialize_state(
               &err_bt,
               Slice<u8>::init_unsafe(bad_serialized_buf,
                                      sizeof(bad_serialized_buf)),
               &deserialized_input));

    __builtin_memcpy(bad_serialized_buf, serialized_buf,
                     sizeof(bad_serialized_buf));
    bad_serialized_buf[INPUT_SIZE] ^= 1;
    assert(fuzz_::DeserializeStateStatus::BadChecksum ==
           fuzz_::deserialize_state(
               &err_bt,
               Slice<u8>::init_unsafe(bad_serialized_buf,
                                      sizeof(bad_serialized_buf)),
               &deserialized_input));

    Slice<u8> loaded_file_input = Slice<u8>::init_dangling();
    assert(
        fuzz_::LoadStateStatus::NotFound ==
        fuzz_::load_state(&err_bt, &tmp_alloc, state_path, &loaded_file_input));
    assert(tmp_alloc.offset() == tmp_initial_offset);

    assert(fuzz_::StoreStateStatus::Ok ==
           fuzz_::store_state(&err_bt, state_path, input));

    assert(fuzz_::LoadStateStatus::Ok == fuzz_::load_state(&err_bt, &tmp_alloc,
                                                           state_path,
                                                           &loaded_file_input));
    assert(loaded_file_input.len() == INPUT_SIZE);
    assert(loaded_file_input.memcmp_unsafe(input) == 0);
    assert(tmp_alloc.offset() > tmp_initial_offset);
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

    assert(fuzz_::StoreStateStatus::SerializeFail ==
           fuzz_::store_state(&err_bt, state_path, short_input));

    assert_with_trace(
        io::WriteFileStatus::Ok ==
            io::write_file(&err_bt, state_path,
                           Slice<u8>::init_unsafe(bad_serialized_buf,
                                                  sizeof(bad_serialized_buf))),
        &err_bt);
    assert(
        fuzz_::LoadStateStatus::Corrupt ==
        fuzz_::load_state(&err_bt, &tmp_alloc, state_path, &loaded_file_input));
    assert(tmp_alloc.offset() > tmp_initial_offset);
    assert_with_trace(AllocResizeStatus::Ok ==
                          tmp_alloc.resize(&err_bt, tmp_initial_offset),
                      &err_bt);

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
