import zx;

using namespace zx;

struct StateBacking {
    u8 fuzz_input[fuzz_::FUZZ_INPUT_SIZE];
    u8 current_knob_group[fuzz_::FUZZ_INPUT_SIZE];
    fuzz_::KnobGroup knob_storage[4];
    u32 knob_ends[4];
    u32 global_hit_map[4];
};

static fuzz_::PersistedState make_state(StateBacking *backing) {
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
            SliceMut<u32>::init_unsafe(backing->global_hit_map, 4),
        .discovery_bitset = 0,
        .n_resets = 0,
        .current_level = 0,
    };
}

static fuzz_::KnobGroup make_group(u64 values_low, u64 backtrack_low) {
    return fuzz_::KnobGroup{
        .values_bitset = (u256)values_low,
        .backtrack_discovery_bitset = (u256)backtrack_low,
    };
}

static bool groups_equal(fuzz_::KnobGroup const &a, fuzz_::KnobGroup const &b) {
    return a.values_bitset == b.values_bitset &&
           a.backtrack_discovery_bitset == b.backtrack_discovery_bitset;
}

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

static CString join_path_slice(u8 *buf, u64 buf_len, CString dir,
                               Slice<u8> name) {
    Fmt fmt = Fmt::init(SliceMut<u8>::init_unsafe(buf, buf_len));
    bool overflow = false;
    fmt.push_str(dir.as_slice(), &overflow);
    if (dir.len() == 0 || dir.as_slice().read_last_unsafe() != '/') {
        fmt.push_char('/', &overflow);
    }
    fmt.push_str(name, &overflow);
    fmt.push_char('\0', &overflow);
    assert(!overflow);
    return CString::init_unsafe((char const *)fmt.written().ptr());
}

static void set_entry_name(io::DirEntry *entry, Slice<u8> input) {
    u64 const hash = rapidhash_v3::hash(input, 0);
    Fmt fmt =
        Fmt::init(SliceMut<u8>::init_unsafe(entry->name, sizeof(entry->name)));
    bool overflow = false;
    fmt.push_hex_bytes(Slice<u8>::init_from_ptr_unsafe<u64>(&hash), &overflow);
    assert(!overflow);
    assert(fmt.n_written() == 16);
    entry->name_len = 16;
    entry->type = io::DirEntryType::Regular;
}

static void test_input() {
    u8 knobs[6] = {0, 1, 5, 255, 254, 128};
    u8 limits[6];
    __builtin_memset(limits, 0xaa, sizeof(limits));

    fuzz::Input input =
        fuzz::Input::init_(Slice<u8>::init_unsafe(knobs, sizeof(knobs)),
                           SliceMut<u8>::init_unsafe(limits, sizeof(limits)));

    assert(input.n_read_() == 0);
    assert(input.limits_().len() == 6);
    assert(input.limits_().read_unsafe(0) == 0xaa);

    assert(input.next(5) == 0);
    assert(input.n_read_() == 1);
    assert(input.limits_().read_unsafe(0) == 5);

    assert(input.next(10) == 1);
    assert(input.limits_().read_unsafe(1) == 10);

    assert(input.next(5) == 0);
    assert(input.limits_().read_unsafe(2) == 5);

    assert(input.next(255) == 0);
    assert(input.limits_().read_unsafe(3) == 255);

    assert(input.next(127) == 0);
    assert(input.limits_().read_unsafe(4) == 127);

    assert(input.next(200) == 128);
    assert(input.limits_().read_unsafe(5) == 200);
    assert(input.n_read_() == 6);

    u8 knobs2[3] = {255, 254, 0};
    u8 limits2[3];
    __builtin_memset(limits2, 0xaa, sizeof(limits2));
    fuzz::Input input2 =
        fuzz::Input::init_(Slice<u8>::init_unsafe(knobs2, sizeof(knobs2)),
                           SliceMut<u8>::init_unsafe(limits2, sizeof(limits2)));
    assert(input2.next(1) == 0);
    assert(input2.limits_().read_unsafe(0) == 1);
    assert(input2.next(10) == 4);
    assert(input2.limits_().read_unsafe(1) == 10);
    assert(input2.next(3) == 0);
    assert(input2.limits_().read_unsafe(2) == 3);
}

static void test_serialize_deserialize(Backtrace *err_bt) {
    StateBacking backing;
    fuzz_::PersistedState state = make_state(&backing);
    for (u64 i = 0; i < fuzz_::FUZZ_INPUT_SIZE; i++) {
        state.fuzz_input.write_unsafe(i, (u8)(i * 3 + 1));
        state.current_knob_group.write_unsafe(i, (u8)(i * 5 + 2));
    }
    state.global_hit_map.write_unsafe(0, 11);
    state.global_hit_map.write_unsafe(1, 22);
    state.global_hit_map.write_unsafe(2, 33);
    state.global_hit_map.write_unsafe(3, 44);
    state.discovery_bitset = ((u256)1 << 130) | (u256)7;
    state.n_resets = 0x123456789abcdef0;

    fuzz_::KnobGroup const g0a = make_group(0b11, 0b1);
    fuzz_::KnobGroup const g0b = make_group(0b100, 0b10);
    fuzz_::KnobGroup const g1 = make_group(0b1010, 0b111);
    fuzz_::KnobGroup const level0[2] = {g0a, g0b};
    assert(fuzz_::KnobGroups::PushStatus::Ok ==
           state.knob_groups.push(
               err_bt, Slice<fuzz_::KnobGroup>::init_unsafe(level0, 2)));
    assert(fuzz_::KnobGroups::PushStatus::Ok ==
           state.knob_groups.push(
               err_bt, Slice<fuzz_::KnobGroup>::init_unsafe(&g1, 1)));

    // The engine requires current_level to equal the number of levels;
    // serialize/deserialize themselves do not check this invariant.
    state.current_level = state.knob_groups.len();
    assert(state.current_level == 2);

    alignas(64) u8 ser_buf[16384];
    __builtin_memset(ser_buf, 0, sizeof(ser_buf));
    WriteCursor wc =
        WriteCursor::init(SliceMut<u8>::init_unsafe(ser_buf, sizeof(ser_buf)));
    assert_with_trace(fuzz_::SerializeStateStatus::Ok ==
                          fuzz_::serialize_state(err_bt, &state, &wc),
                      err_bt);
    u64 const serialized_len = wc.offset();
    assert(serialized_len > 2 * fuzz_::FUZZ_INPUT_SIZE);
    assert(Slice<u8>::init_unsafe(ser_buf, fuzz_::FUZZ_INPUT_SIZE)
               .memcmp_unsafe(state.fuzz_input.as_const()) == 0);

    StateBacking out_backing;
    fuzz_::PersistedState out = make_state(&out_backing);
    Cursor reader =
        Cursor::init(Slice<u8>::init_unsafe(ser_buf, serialized_len));
    assert_with_trace(fuzz_::DeserializeStateStatus::Ok ==
                          fuzz_::deserialize_state(err_bt, &reader, &out),
                      err_bt);
    assert(reader.is_finished());
    assert(out.fuzz_input.as_const().memcmp_unsafe(
               state.fuzz_input.as_const()) == 0);
    assert(out.current_knob_group.as_const().memcmp_unsafe(
               state.current_knob_group.as_const()) == 0);
    assert(out.global_hit_map.len() == 4);
    assert(out.global_hit_map.read_unsafe(0) == 11);
    assert(out.global_hit_map.read_unsafe(1) == 22);
    assert(out.global_hit_map.read_unsafe(2) == 33);
    assert(out.global_hit_map.read_unsafe(3) == 44);
    assert(out.discovery_bitset == state.discovery_bitset);
    assert(out.n_resets == state.n_resets);
    assert(out.current_level == state.current_level);

    SliceMut<fuzz_::KnobGroup> level;
    assert(fuzz_::KnobGroups::GetMutStatus::Ok ==
           out.knob_groups.get_mut(err_bt, 0, &level));
    assert(level.len() == 2);
    assert(groups_equal(level.read_unsafe(0), g0a));
    assert(groups_equal(level.read_unsafe(1), g0b));
    assert(fuzz_::KnobGroups::GetMutStatus::Ok ==
           out.knob_groups.get_mut(err_bt, 1, &level));
    assert(level.len() == 1);
    assert(groups_equal(level.read_unsafe(0), g1));
    assert(fuzz_::KnobGroups::GetMutStatus::OutOfBounds ==
           out.knob_groups.get_mut(err_bt, 2, &level));

    // Null pointer arguments.
    assert(fuzz_::SerializeStateStatus::Nullptr ==
           fuzz_::serialize_state(err_bt, nullptr, &wc));
    assert(fuzz_::SerializeStateStatus::Nullptr ==
           fuzz_::serialize_state(err_bt, &state, nullptr));
    assert(fuzz_::DeserializeStateStatus::Nullptr ==
           fuzz_::deserialize_state(err_bt, nullptr, &out));
    assert(fuzz_::DeserializeStateStatus::Nullptr ==
           fuzz_::deserialize_state(err_bt, &reader, nullptr));

    // Serialize invalid state checks.
    {
        StateBacking bad_backing;
        fuzz_::PersistedState bad = make_state(&bad_backing);

        bad.fuzz_input = SliceMut<u8>::init_unsafe(bad_backing.fuzz_input, 10);
        WriteCursor bad_wc = WriteCursor::init(
            SliceMut<u8>::init_unsafe(ser_buf, sizeof(ser_buf)));
        assert(fuzz_::SerializeStateStatus::InvalidState ==
               fuzz_::serialize_state(err_bt, &bad, &bad_wc));

        bad = make_state(&bad_backing);
        bad.current_knob_group =
            SliceMut<u8>::init_unsafe(bad_backing.current_knob_group, 10);
        bad_wc = WriteCursor::init(
            SliceMut<u8>::init_unsafe(ser_buf, sizeof(ser_buf)));
        assert(fuzz_::SerializeStateStatus::InvalidState ==
               fuzz_::serialize_state(err_bt, &bad, &bad_wc));

        bad = make_state(&bad_backing);
        bad.current_level = (u32)fuzz_::FUZZ_INPUT_SIZE;
        bad_wc = WriteCursor::init(
            SliceMut<u8>::init_unsafe(ser_buf, sizeof(ser_buf)));
        assert(fuzz_::SerializeStateStatus::InvalidState ==
               fuzz_::serialize_state(err_bt, &bad, &bad_wc));

        bad = make_state(&bad_backing);
        bad.global_hit_map = SliceMut<u32>::init_unsafe(
            &bad_backing.global_hit_map[0], (u64)U32_MAX + 1);
        bad_wc = WriteCursor::init(
            SliceMut<u8>::init_unsafe(ser_buf, sizeof(ser_buf)));
        assert(fuzz_::SerializeStateStatus::InvalidState ==
               fuzz_::serialize_state(err_bt, &bad, &bad_wc));
    }

    // Write failures.
    {
        u8 small[16];
        WriteCursor small_wc =
            WriteCursor::init(SliceMut<u8>::init_unsafe(small, sizeof(small)));
        assert(fuzz_::SerializeStateStatus::WriteFail ==
               fuzz_::serialize_state(err_bt, &state, &small_wc));
    }
    {
        WriteCursor short_wc = WriteCursor::init(
            SliceMut<u8>::init_unsafe(ser_buf, serialized_len - 8));
        assert(fuzz_::SerializeStateStatus::WriteFail ==
               fuzz_::serialize_state(err_bt, &state, &short_wc));
    }

    // Deserialize invalid output buffer sizes.
    {
        StateBacking bad_out_backing;
        fuzz_::PersistedState bad_out = make_state(&bad_out_backing);
        bad_out.fuzz_input =
            SliceMut<u8>::init_unsafe(bad_out_backing.fuzz_input, 10);
        Cursor c =
            Cursor::init(Slice<u8>::init_unsafe(ser_buf, serialized_len));
        assert(fuzz_::DeserializeStateStatus::InvalidInput ==
               fuzz_::deserialize_state(err_bt, &c, &bad_out));

        bad_out = make_state(&bad_out_backing);
        bad_out.current_knob_group =
            SliceMut<u8>::init_unsafe(bad_out_backing.current_knob_group, 10);
        c = Cursor::init(Slice<u8>::init_unsafe(ser_buf, serialized_len));
        assert(fuzz_::DeserializeStateStatus::InvalidInput ==
               fuzz_::deserialize_state(err_bt, &c, &bad_out));
    }

    // Truncated input at several boundaries, including each field transition.
    {
        u64 const S = fuzz_::FUZZ_INPUT_SIZE;
        u64 const knob_groups_size =
            sizeof(u32) + 2 * sizeof(u32) + 3 * sizeof(fuzz_::KnobGroup);
        u64 const after_knob_groups = 2 * S + knob_groups_size;
        u64 const hit_map_len = 4;
        u64 const after_hit_map =
            after_knob_groups + sizeof(u32) + hit_map_len * sizeof(u32);
        u64 const after_bitset = after_hit_map + sizeof(u256);
        u64 const after_resets = after_bitset + sizeof(u64);
        u64 const after_level = after_resets + sizeof(u32);
        assert(after_level + sizeof(u64) == serialized_len);
        u64 const offsets[] = {
            0,
            1,
            S - 1,
            S,
            S + 1,
            2 * S - 1,
            2 * S,
            2 * S + sizeof(u32),
            2 * S + sizeof(u32) + 2 * sizeof(u32),
            after_knob_groups - 1,
            after_knob_groups,
            after_knob_groups + sizeof(u32),
            after_hit_map - 1,
            after_hit_map,
            after_bitset - 1,
            after_bitset,
            after_resets - 1,
            after_resets,
            after_level - 1,
            after_level,
            serialized_len - 1,
        };
        for (u64 i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
            StateBacking trunc_backing;
            fuzz_::PersistedState trunc_out = make_state(&trunc_backing);
            Cursor c =
                Cursor::init(Slice<u8>::init_unsafe(ser_buf, offsets[i]));
            assert(fuzz_::DeserializeStateStatus::InvalidInput ==
                   fuzz_::deserialize_state(err_bt, &c, &trunc_out));
        }
    }

    // Global hit map length mismatch.
    {
        StateBacking mismatch_backing;
        fuzz_::PersistedState mismatch_out = make_state(&mismatch_backing);
        mismatch_out.global_hit_map =
            SliceMut<u32>::init_unsafe(mismatch_backing.global_hit_map, 2);
        Cursor c =
            Cursor::init(Slice<u8>::init_unsafe(ser_buf, serialized_len));
        assert(fuzz_::DeserializeStateStatus::InvalidInput ==
               fuzz_::deserialize_state(err_bt, &c, &mismatch_out));
    }

    // Crafted invalid fields and checksum corruption.
    {
        alignas(64) u8 bad_buf[16384];
        StateBacking bad_backing;
        fuzz_::PersistedState bad_out = make_state(&bad_backing);

        // Invalid current_level.
        __builtin_memcpy(bad_buf, ser_buf, serialized_len);
        u64 const knob_groups_size =
            sizeof(u32) + 2 * sizeof(u32) + 3 * sizeof(fuzz_::KnobGroup);
        u64 const current_level_offset =
            2 * fuzz_::FUZZ_INPUT_SIZE + knob_groups_size + sizeof(u32) +
            4 * sizeof(u32) + sizeof(u256) + sizeof(u64);
        u32 const bad_level = (u32)fuzz_::FUZZ_INPUT_SIZE;
        __builtin_memcpy(bad_buf + current_level_offset, &bad_level,
                         sizeof(bad_level));
        Cursor c =
            Cursor::init(Slice<u8>::init_unsafe(bad_buf, serialized_len));
        assert(fuzz_::DeserializeStateStatus::InvalidInput ==
               fuzz_::deserialize_state(err_bt, &c, &bad_out));

        // Invalid knob group level count.
        __builtin_memcpy(bad_buf, ser_buf, serialized_len);
        u32 const bad_n_levels = 100;
        __builtin_memcpy(bad_buf + 2 * fuzz_::FUZZ_INPUT_SIZE, &bad_n_levels,
                         sizeof(bad_n_levels));
        c = Cursor::init(Slice<u8>::init_unsafe(bad_buf, serialized_len));
        assert(fuzz_::DeserializeStateStatus::InvalidInput ==
               fuzz_::deserialize_state(err_bt, &c, &bad_out));

        // Corrupt content / checksum.
        __builtin_memcpy(bad_buf, ser_buf, serialized_len);
        bad_buf[fuzz_::FUZZ_INPUT_SIZE] ^= 0xff;
        c = Cursor::init(Slice<u8>::init_unsafe(bad_buf, serialized_len));
        assert(fuzz_::DeserializeStateStatus::InvalidChecksum ==
               fuzz_::deserialize_state(err_bt, &c, &bad_out));

        __builtin_memcpy(bad_buf, ser_buf, serialized_len);
        bad_buf[serialized_len - 1] ^= 0xff;
        c = Cursor::init(Slice<u8>::init_unsafe(bad_buf, serialized_len));
        assert(fuzz_::DeserializeStateStatus::InvalidChecksum ==
               fuzz_::deserialize_state(err_bt, &c, &bad_out));
    }

    // UnexpectedErr from overlapping destination buffers.
    {
        alignas(64) u8 overlap_buf[16384];
        __builtin_memcpy(overlap_buf, ser_buf, serialized_len);
        StateBacking overlap_backing;
        fuzz_::PersistedState overlap_out = make_state(&overlap_backing);
        overlap_out.fuzz_input =
            SliceMut<u8>::init_unsafe(overlap_buf, fuzz_::FUZZ_INPUT_SIZE);
        Cursor c =
            Cursor::init(Slice<u8>::init_unsafe(overlap_buf, serialized_len));
        assert(fuzz_::DeserializeStateStatus::UnexpectedErr ==
               fuzz_::deserialize_state(err_bt, &c, &overlap_out));
    }

    // UnexpectedErr from overlapping KnobGroups storage.
    {
        alignas(64) u8 overlap_buf[16384];
        __builtin_memcpy(overlap_buf, ser_buf, serialized_len);
        StateBacking overlap_backing;
        __builtin_memset(&overlap_backing, 0, sizeof(overlap_backing));
        u32 ends[4] = {0, 0, 0, 0};
        fuzz_::PersistedState overlap_out = {
            .fuzz_input = SliceMut<u8>::init_unsafe(
                overlap_backing.fuzz_input, sizeof(overlap_backing.fuzz_input)),
            .current_knob_group = SliceMut<u8>::init_unsafe(
                overlap_backing.current_knob_group,
                sizeof(overlap_backing.current_knob_group)),
            .knob_groups =
                {
                    .m_storage = SliceMut<fuzz_::KnobGroup>::init_unsafe(
                        (fuzz_::KnobGroup *)(overlap_buf +
                                             2 * fuzz_::FUZZ_INPUT_SIZE),
                        4),
                    .m_ends = SliceMut<u32>::init_unsafe(ends, 4),
                    .m_offset = 0,
                },
            .global_hit_map = SliceMut<u32>::init_unsafe(
                overlap_backing.global_hit_map,
                sizeof(overlap_backing.global_hit_map) / sizeof(u32)),
            .discovery_bitset = 0,
            .n_resets = 0,
            .current_level = 0,
        };
        Cursor c =
            Cursor::init(Slice<u8>::init_unsafe(overlap_buf, serialized_len));
        assert(fuzz_::DeserializeStateStatus::UnexpectedErr ==
               fuzz_::deserialize_state(err_bt, &c, &overlap_out));
    }
}

struct ValidateStateBacking {
    u8 fuzz_input[fuzz_::FUZZ_INPUT_SIZE];
    u8 current_knob_group[fuzz_::FUZZ_INPUT_SIZE];
    fuzz_::KnobGroup knob_storage[256];
    u32 knob_ends[fuzz_::FUZZ_INPUT_SIZE];
    u32 global_hit_map[4];
};

static fuzz_::PersistedState
make_validate_state(ValidateStateBacking *backing) {
    __builtin_memset(backing, 0, sizeof(*backing));
    fuzz_::KnobGroups const knob_groups = {
        .m_storage = SliceMut<fuzz_::KnobGroup>::init_unsafe(
            backing->knob_storage,
            sizeof(backing->knob_storage) / sizeof(fuzz_::KnobGroup)),
        .m_ends = SliceMut<u32>::init_unsafe(
            backing->knob_ends,
            sizeof(backing->knob_ends) / sizeof(u32)),
        .m_offset = 0,
    };
    return fuzz_::PersistedState{
        .fuzz_input = SliceMut<u8>::init_unsafe(backing->fuzz_input,
                                                sizeof(backing->fuzz_input)),
        .current_knob_group = SliceMut<u8>::init_unsafe(
            backing->current_knob_group, sizeof(backing->current_knob_group)),
        .knob_groups = knob_groups,
        .global_hit_map = SliceMut<u32>::init_unsafe(
            backing->global_hit_map, sizeof(backing->global_hit_map) /
                                         sizeof(u32)),
        .discovery_bitset = 0,
        .n_resets = 0,
        .current_level = 0,
    };
}

static fuzz_::PersistedState
make_valid_validate_state(Backtrace *err_bt, ValidateStateBacking *backing) {
    fuzz_::PersistedState state = make_validate_state(backing);

    fuzz_::KnobGroup const level0[2] = {
        make_group(0b11, 0b10),
        make_group(0b1100, 0b0100),
    };
    assert_with_trace(
        fuzz_::KnobGroups::PushStatus::Ok ==
            state.knob_groups.push(
                err_bt,
                Slice<fuzz_::KnobGroup>::init_unsafe(level0, 2)),
        err_bt);

    fuzz_::KnobGroup const level1[1] = {
        make_group(0b1111, 0b0100),
    };
    assert_with_trace(
        fuzz_::KnobGroups::PushStatus::Ok ==
            state.knob_groups.push(
                err_bt,
                Slice<fuzz_::KnobGroup>::init_unsafe(level1, 1)),
        err_bt);

    state.current_level = 1;
    state.current_knob_group.write_unsafe(0, 1);
    state.current_knob_group.write_unsafe(1, 0);
    state.fuzz_input.write_unsafe(0, 2);
    state.fuzz_input.write_unsafe(1, 255);
    state.discovery_bitset = (u256{1} << 2) | (u256{1} << 3);
    return state;
}

static void test_validate_persisted_state(Backtrace *err_bt) {
    using Status = fuzz_::ValidateStateStatus;

    assert(Status::Nullptr ==
           fuzz_::validate_persisted_state(err_bt, nullptr));

    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state = make_validate_state(&backing);
        assert(Status::Ok == fuzz_::validate_persisted_state(err_bt, &state));
    }

    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        assert(Status::Ok == fuzz_::validate_persisted_state(err_bt, &state));
    }

    // Invalid slice lengths and current level.
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state = make_validate_state(&backing);
        state.fuzz_input =
            SliceMut<u8>::init_unsafe(backing.fuzz_input, 10);
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state = make_validate_state(&backing);
        state.current_knob_group =
            SliceMut<u8>::init_unsafe(backing.current_knob_group, 10);
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state = make_validate_state(&backing);
        state.current_level = (u32)fuzz_::FUZZ_INPUT_SIZE;
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state = make_validate_state(&backing);
        state.knob_groups.m_ends =
            SliceMut<u32>::init_unsafe(backing.knob_ends, 4);
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }

    // KnobGroups length must be current_level or current_level + 1.
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        state.current_level = 0;
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }

    // Level layout and group contents.
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state = make_validate_state(&backing);
        state.knob_groups.m_offset = 1;
        state.knob_groups.m_ends.write_unsafe(0, 256);
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        backing.knob_storage[0].values_bitset = 0;
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        backing.knob_storage[0].values_bitset = u256{1} << U8_MAX;
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        backing.knob_storage[0].backtrack_discovery_bitset = u256{1} << 5;
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        backing.knob_storage[0].values_bitset = 0b111;
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        backing.knob_storage[1].values_bitset = 0b1000;
        backing.knob_storage[1].backtrack_discovery_bitset = 0;
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }

    // Current group indices and active ancestor input membership.
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        state.current_knob_group.write_unsafe(0, 2);
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        state.fuzz_input.write_unsafe(0, 0);
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }

    // Discovery bitset constraints.
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state = make_validate_state(&backing);
        state.discovery_bitset = 1;
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        state.discovery_bitset = u256{1} << U8_MAX;
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
    {
        ValidateStateBacking backing;
        fuzz_::PersistedState state =
            make_valid_validate_state(err_bt, &backing);
        state.discovery_bitset = u256{1} << 8;
        assert(Status::InvalidState ==
               fuzz_::validate_persisted_state(err_bt, &state));
    }
}

static u64 count_dir_entries(Backtrace *err_bt, CString dir) {
    i32 fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, dir.ptr(),
                                    sys::O_RDONLY | sys::O_DIRECTORY, 0, &fd),
                      err_bt);
    alignas(alignof(sys::LinuxDirent64Header)) u8 scratch[512];
    io::DirIter iter;
    assert_with_trace(
        io::DirIterStatus::Ok ==
            io::DirIter::init(
                err_bt, fd, SliceMut<u8>::init_unsafe(scratch, sizeof(scratch)),
                &iter),
        err_bt);
    u64 count = 0;
    while (true) {
        io::DirEntry entry;
        io::DirIterStatus const status = iter.next(err_bt, &entry);
        if (status == io::DirIterStatus::Finished) {
            break;
        }
        assert_with_trace(io::DirIterStatus::Ok == status, err_bt);
        count++;
    }
    assert(sys::CloseStatus::Ok == sys::close(err_bt, fd));
    return count;
}

static void test_store_load(Backtrace *err_bt) {
    u8 root_buf[128];
    make_unique_path(err_bt, root_buf, sizeof(root_buf), "zx_fuzz_state_");
    CString const root = CString::init_unsafe((char const *)root_buf);
    assert(sys::MkdirAtStatus::Ok ==
           sys::mkdirat(err_bt, sys::AT_FDCWD, root.ptr(), sys::S_IRWXU));

    u8 state_buf[256];
    CString const state_path =
        join_path(state_buf, sizeof(state_buf), root, "state");
    u8 missing_buf[256];
    CString const missing_path =
        join_path(missing_buf, sizeof(missing_buf), root, "missing/state");
    u8 target_dir_buf[256];
    CString const target_dir = join_path(target_dir_buf, sizeof(target_dir_buf),
                                         root, "rename_target");
    assert(sys::MkdirAtStatus::Ok ==
           sys::mkdirat(err_bt, sys::AT_FDCWD, target_dir.ptr(), sys::S_IRWXU));
    u8 bad_path_buf[256];
    CString const bad_path =
        join_path(bad_path_buf, sizeof(bad_path_buf), root, "bad_state");

    alignas(64) u8 scratch_mem[16384];
    SliceMut<u8> const scratch =
        SliceMut<u8>::init_unsafe(scratch_mem, sizeof(scratch_mem));
    Xoshiro256 rand = Xoshiro256::init(0x12345678);

    StateBacking backing;
    fuzz_::PersistedState state = make_state(&backing);
    for (u64 i = 0; i < fuzz_::FUZZ_INPUT_SIZE; i++) {
        state.fuzz_input.write_unsafe(i, (u8)(i * 7 + 3));
        state.current_knob_group.write_unsafe(i, (u8)(i * 11 + 5));
    }
    state.global_hit_map.write_unsafe(0, 111);
    state.global_hit_map.write_unsafe(1, 222);
    state.global_hit_map.write_unsafe(2, 333);
    state.global_hit_map.write_unsafe(3, 444);
    state.discovery_bitset = ((u256)1 << 200) | (u256)123;
    state.n_resets = 9;

    // Keep the engine invariant: current_level == number of levels.
    fuzz_::KnobGroup const g = make_group(0b11, 0b1);
    assert(fuzz_::KnobGroups::PushStatus::Ok ==
           state.knob_groups.push(err_bt,
                                  Slice<fuzz_::KnobGroup>::init_unsafe(&g, 1)));
    state.current_level = state.knob_groups.len();
    assert(state.current_level == 1);

    // Nullptr arguments.
    assert(fuzz_::StoreStateStatus::Nullptr ==
           fuzz_::store_state(err_bt, scratch, nullptr, state_path, &state));
    assert(fuzz_::StoreStateStatus::Nullptr ==
           fuzz_::store_state(err_bt, scratch, &rand, state_path, nullptr));

    // Serialize failure from too small scratch.
    {
        u8 tiny[16];
        assert(fuzz_::StoreStateStatus::SerializeFail ==
               fuzz_::store_state(err_bt,
                                  SliceMut<u8>::init_unsafe(tiny, sizeof(tiny)),
                                  &rand, state_path, &state));
    }

    // Path too long.
    {
        u8 long_buf[5000];
        __builtin_memset(long_buf, 'a', sizeof(long_buf));
        long_buf[0] = '/';
        long_buf[sizeof(long_buf) - 1] = 0;
        CString const long_path = CString::init_unsafe((char const *)long_buf);
        assert(fuzz_::StoreStateStatus::PathTooLong ==
               fuzz_::store_state(err_bt, scratch, &rand, long_path, &state));
    }

    // Write failure because parent directory does not exist.
    assert(fuzz_::StoreStateStatus::WriteFail ==
           fuzz_::store_state(err_bt, scratch, &rand, missing_path, &state));

    // Rename failure leaves no temporary file behind.
    {
        u8 rename_root_buf[128];
        make_unique_path(err_bt, rename_root_buf, sizeof(rename_root_buf),
                         "zx_fuzz_rename_");
        CString const rename_root =
            CString::init_unsafe((char const *)rename_root_buf);
        assert(sys::MkdirAtStatus::Ok == sys::mkdirat(err_bt, sys::AT_FDCWD,
                                                      rename_root.ptr(),
                                                      sys::S_IRWXU));
        u8 rename_target_buf[256];
        CString const rename_target =
            join_path(rename_target_buf, sizeof(rename_target_buf), rename_root,
                      "target");
        assert(sys::MkdirAtStatus::Ok == sys::mkdirat(err_bt, sys::AT_FDCWD,
                                                      rename_target.ptr(),
                                                      sys::S_IRWXU));
        assert(
            fuzz_::StoreStateStatus::WriteFail ==
            fuzz_::store_state(err_bt, scratch, &rand, rename_target, &state));
        assert(count_dir_entries(err_bt, rename_root) == 1);
        assert(sys::UnlinkAtStatus::Ok == sys::unlinkat(err_bt, sys::AT_FDCWD,
                                                        rename_target.ptr(),
                                                        sys::AT_REMOVEDIR));
        assert(sys::UnlinkAtStatus::Ok == sys::unlinkat(err_bt, sys::AT_FDCWD,
                                                        rename_root.ptr(),
                                                        sys::AT_REMOVEDIR));
    }

    // Successful store and load roundtrip.
    assert_with_trace(
        fuzz_::StoreStateStatus::Ok ==
            fuzz_::store_state(err_bt, scratch, &rand, state_path, &state),
        err_bt);

    StateBacking loaded_backing;
    fuzz_::PersistedState loaded = make_state(&loaded_backing);
    assert_with_trace(
        fuzz_::LoadStateStatus::Ok ==
            fuzz_::load_state(err_bt, scratch, state_path, &loaded),
        err_bt);
    assert(loaded.fuzz_input.as_const().memcmp_unsafe(
               state.fuzz_input.as_const()) == 0);
    assert(loaded.current_knob_group.as_const().memcmp_unsafe(
               state.current_knob_group.as_const()) == 0);
    assert(loaded.global_hit_map.len() == 4);
    assert(loaded.global_hit_map.read_unsafe(0) == 111);
    assert(loaded.global_hit_map.read_unsafe(3) == 444);
    assert(loaded.discovery_bitset == state.discovery_bitset);
    assert(loaded.n_resets == state.n_resets);
    assert(loaded.current_level == state.current_level);

    // Overwriting an existing state works.
    state.n_resets = 10;
    assert_with_trace(
        fuzz_::StoreStateStatus::Ok ==
            fuzz_::store_state(err_bt, scratch, &rand, state_path, &state),
        err_bt);
    assert_with_trace(
        fuzz_::LoadStateStatus::Ok ==
            fuzz_::load_state(err_bt, scratch, state_path, &loaded),
        err_bt);
    assert(loaded.n_resets == 10);

    // Nullptr output.
    assert(fuzz_::LoadStateStatus::Nullptr ==
           fuzz_::load_state(err_bt, scratch, state_path, nullptr));

    // Not found.
    u8 not_found_buf[256];
    CString const not_found_path =
        join_path(not_found_buf, sizeof(not_found_buf), root, "not_found");
    assert(fuzz_::LoadStateStatus::NotFound ==
           fuzz_::load_state(err_bt, scratch, not_found_path, &loaded));

    // Reading a directory fails with ReadFail.
    assert(fuzz_::LoadStateStatus::ReadFail ==
           fuzz_::load_state(err_bt, scratch, root, &loaded));

    // Scratch too small for the file produces OutOfMemory.
    {
        u8 tiny[16];
        assert(fuzz_::LoadStateStatus::OutOfMemory ==
               fuzz_::load_state(err_bt,
                                 SliceMut<u8>::init_unsafe(tiny, sizeof(tiny)),
                                 state_path, &loaded));
    }

    // Invalid state files are rejected as BadFile.
    {
        alignas(16) u8 ser_buf[16384];
        WriteCursor wc = WriteCursor::init(
            SliceMut<u8>::init_unsafe(ser_buf, sizeof(ser_buf)));
        assert(fuzz_::SerializeStateStatus::Ok ==
               fuzz_::serialize_state(err_bt, &state, &wc));
        Slice<u8> const bytes = wc.written();

        assert(io::WriteFileStatus::Ok ==
               io::write_file(
                   err_bt, bad_path,
                   Slice<u8>::init_unsafe(bytes.ptr(), bytes.len() - 1)));
        assert(fuzz_::LoadStateStatus::BadFile ==
               fuzz_::load_state(err_bt, scratch, bad_path, &loaded));

        u8 corrupted[16384];
        __builtin_memcpy(corrupted, bytes.ptr(), bytes.len());
        corrupted[bytes.len() - 1] ^= 1;
        assert(io::WriteFileStatus::Ok ==
               io::write_file(err_bt, bad_path,
                              Slice<u8>::init_unsafe(corrupted, bytes.len())));
        assert(fuzz_::LoadStateStatus::BadFile ==
               fuzz_::load_state(err_bt, scratch, bad_path, &loaded));

        u8 trailing[16384];
        __builtin_memcpy(trailing, bytes.ptr(), bytes.len());
        trailing[bytes.len()] = 0xaa;
        assert(
            io::WriteFileStatus::Ok ==
            io::write_file(err_bt, bad_path,
                           Slice<u8>::init_unsafe(trailing, bytes.len() + 1)));
        assert(fuzz_::LoadStateStatus::BadFile ==
               fuzz_::load_state(err_bt, scratch, bad_path, &loaded));

        assert(io::WriteFileStatus::Ok ==
               io::write_file(err_bt, bad_path, Slice<u8>::init_dangling()));
        assert(fuzz_::LoadStateStatus::BadFile ==
               fuzz_::load_state(err_bt, scratch, bad_path, &loaded));
    }

    assert(sys::UnlinkAtStatus::Ok ==
           sys::unlinkat(err_bt, sys::AT_FDCWD, state_path.ptr(), 0));
    assert(sys::UnlinkAtStatus::Ok ==
           sys::unlinkat(err_bt, sys::AT_FDCWD, bad_path.ptr(), 0));
    assert(sys::UnlinkAtStatus::Ok == sys::unlinkat(err_bt, sys::AT_FDCWD,
                                                    target_dir.ptr(),
                                                    sys::AT_REMOVEDIR));
    assert(sys::UnlinkAtStatus::Ok ==
           sys::unlinkat(err_bt, sys::AT_FDCWD, root.ptr(), sys::AT_REMOVEDIR));
}

static void test_save_load_crashing_inputs(Backtrace *err_bt) {
    u8 root_buf[128];
    make_unique_path(err_bt, root_buf, sizeof(root_buf), "zx_fuzz_crash_");
    CString const root = CString::init_unsafe((char const *)root_buf);
    assert(sys::MkdirAtStatus::Ok ==
           sys::mkdirat(err_bt, sys::AT_FDCWD, root.ptr(), sys::S_IRWXU));

    alignas(16) u8 valid_alloc_mem[16];
    Alloc valid_alloc = Alloc::init(
        SliceMut<u8>::init_unsafe(valid_alloc_mem, sizeof(valid_alloc_mem)));

    u8 input_buf[fuzz_::FUZZ_INPUT_SIZE];
    for (u64 i = 0; i < sizeof(input_buf); i++) {
        input_buf[i] = (u8)(i * 13 + 7);
    }
    Slice<u8> const input =
        Slice<u8>::init_unsafe(input_buf, sizeof(input_buf));
    u8 short_buf[10] = {};
    Slice<u8> const short_input =
        Slice<u8>::init_unsafe(short_buf, sizeof(short_buf));

    // Save invalid inputs.
    assert(fuzz_::SaveCrashingInputStatus::InvalidInput ==
           fuzz_::save_crashing_input_impl(err_bt, root, short_input));
    assert(fuzz_::SaveCrashingInputStatus::InvalidInput ==
           fuzz_::save_crashing_input_impl(err_bt, CString::init_unsafe(""),
                                           input));
    assert(fuzz_::SaveCrashingInputStatus::InvalidInput ==
           fuzz_::save_crashing_input_impl(
               err_bt, CString::init_unsafe("relative"), input));

    // Path too long.
    {
        u8 long_buf[5000];
        __builtin_memset(long_buf, 'a', sizeof(long_buf));
        long_buf[0] = '/';
        long_buf[sizeof(long_buf) - 1] = 0;
        CString const long_path = CString::init_unsafe((char const *)long_buf);
        assert(fuzz_::SaveCrashingInputStatus::PathTooLong ==
               fuzz_::save_crashing_input_impl(err_bt, long_path, input));
    }

    // Missing parent directory makes mkdir fail.
    {
        u8 missing_buf[256];
        CString const missing =
            join_path(missing_buf, sizeof(missing_buf), root, "missing");
        assert(fuzz_::SaveCrashingInputStatus::MkdirFail ==
               fuzz_::save_crashing_input_impl(err_bt, missing, input));
    }

    // Writing to a path that is a directory fails.
    {
        u8 fail_root_buf[128];
        make_unique_path(err_bt, fail_root_buf, sizeof(fail_root_buf),
                         "zx_fuzz_crash_fail_");
        CString const fail_root =
            CString::init_unsafe((char const *)fail_root_buf);
        assert(sys::MkdirAtStatus::Ok == sys::mkdirat(err_bt, sys::AT_FDCWD,
                                                      fail_root.ptr(),
                                                      sys::S_IRWXU));
        u8 crash_buf[256];
        CString const crash_dir =
            join_path(crash_buf, sizeof(crash_buf), fail_root, "crash");
        assert(sys::MkdirAtStatus::Ok == sys::mkdirat(err_bt, sys::AT_FDCWD,
                                                      crash_dir.ptr(),
                                                      sys::S_IRWXU));

        u8 name_buf[16];
        u64 const hash = rapidhash_v3::hash(input, 0);
        Fmt name_fmt =
            Fmt::init(SliceMut<u8>::init_unsafe(name_buf, sizeof(name_buf)));
        bool overflow = false;
        name_fmt.push_hex_bytes(Slice<u8>::init_from_ptr_unsafe<u64>(&hash),
                                &overflow);
        assert(!overflow);
        u8 hash_dir_buf[512];
        CString const hash_dir = join_path_slice(
            hash_dir_buf, sizeof(hash_dir_buf), crash_dir, name_fmt.written());
        assert(sys::MkdirAtStatus::Ok == sys::mkdirat(err_bt, sys::AT_FDCWD,
                                                      hash_dir.ptr(),
                                                      sys::S_IRWXU));
        assert(fuzz_::SaveCrashingInputStatus::WriteFail ==
               fuzz_::save_crashing_input_impl(err_bt, fail_root, input));
        assert(sys::UnlinkAtStatus::Ok == sys::unlinkat(err_bt, sys::AT_FDCWD,
                                                        hash_dir.ptr(),
                                                        sys::AT_REMOVEDIR));
        assert(sys::UnlinkAtStatus::Ok == sys::unlinkat(err_bt, sys::AT_FDCWD,
                                                        crash_dir.ptr(),
                                                        sys::AT_REMOVEDIR));
        assert(sys::UnlinkAtStatus::Ok == sys::unlinkat(err_bt, sys::AT_FDCWD,
                                                        fail_root.ptr(),
                                                        sys::AT_REMOVEDIR));
    }

    // Successful save with a trailing slash, and loading it back.
    u8 root_slash_buf[130];
    Fmt slash_fmt = Fmt::init(
        SliceMut<u8>::init_unsafe(root_slash_buf, sizeof(root_slash_buf)));
    bool overflow = false;
    slash_fmt.push_str(root.as_slice(), &overflow);
    slash_fmt.push_char('/', &overflow);
    slash_fmt.push_char('\0', &overflow);
    assert(!overflow);
    CString const root_slash =
        CString::init_unsafe((char const *)slash_fmt.written().ptr());

    assert_with_trace(
        fuzz_::SaveCrashingInputStatus::Ok ==
            fuzz_::save_crashing_input_impl(err_bt, root_slash, input),
        err_bt);

    u8 crash_dir_buf[256];
    CString const crash_dir =
        join_path(crash_dir_buf, sizeof(crash_dir_buf), root, "crash");
    u8 crash_dir_slash_buf[258];
    Fmt cds_fmt = Fmt::init(SliceMut<u8>::init_unsafe(
        crash_dir_slash_buf, sizeof(crash_dir_slash_buf)));
    overflow = false;
    cds_fmt.push_str(crash_dir.as_slice(), &overflow);
    cds_fmt.push_char('/', &overflow);
    cds_fmt.push_char('\0', &overflow);
    assert(!overflow);
    CString const crash_dir_slash =
        CString::init_unsafe((char const *)cds_fmt.written().ptr());

    // Load crashing input statuses.
    Slice<Slice<u8>> loaded = Slice<Slice<u8>>::init_dangling();
    assert(fuzz_::LoadCrashingInputsStatus::Nullptr ==
           fuzz_::load_crashing_inputs(err_bt, nullptr, root, &loaded));
    assert(fuzz_::LoadCrashingInputsStatus::Nullptr ==
           fuzz_::load_crashing_inputs(err_bt, nullptr, root, nullptr));
    assert(fuzz_::LoadCrashingInputsStatus::InvalidInput ==
           fuzz_::load_crashing_inputs(err_bt, &valid_alloc,
                                       CString::init_unsafe(""), &loaded));
    assert(fuzz_::LoadCrashingInputsStatus::InvalidInput ==
           fuzz_::load_crashing_inputs(err_bt, &valid_alloc,
                                       CString::init_unsafe("relative"),
                                       &loaded));

    {
        u8 long_buf[5000];
        __builtin_memset(long_buf, 'a', sizeof(long_buf));
        long_buf[0] = '/';
        long_buf[sizeof(long_buf) - 1] = 0;
        CString const long_path = CString::init_unsafe((char const *)long_buf);
        assert(fuzz_::LoadCrashingInputsStatus::PathTooLong ==
               fuzz_::load_crashing_inputs(err_bt, &valid_alloc, long_path,
                                           &loaded));
    }

    // crash path is an existing regular file -> OpenFail.
    {
        u8 open_fail_root_buf[128];
        make_unique_path(err_bt, open_fail_root_buf, sizeof(open_fail_root_buf),
                         "zx_fuzz_openfail_");
        CString const open_fail_root =
            CString::init_unsafe((char const *)open_fail_root_buf);
        assert(sys::MkdirAtStatus::Ok == sys::mkdirat(err_bt, sys::AT_FDCWD,
                                                      open_fail_root.ptr(),
                                                      sys::S_IRWXU));
        u8 crash_file_buf[256];
        CString const crash_file = join_path(
            crash_file_buf, sizeof(crash_file_buf), open_fail_root, "crash");
        u8 one = 1;
        assert(io::WriteFileStatus::Ok ==
               io::write_file(err_bt, crash_file,
                              Slice<u8>::init_from_ptr_unsafe<u8>(&one)));
        assert(fuzz_::LoadCrashingInputsStatus::OpenFail ==
               fuzz_::load_crashing_inputs(err_bt, &valid_alloc, open_fail_root,
                                           &loaded));
        assert(sys::UnlinkAtStatus::Ok ==
               sys::unlinkat(err_bt, sys::AT_FDCWD, crash_file.ptr(), 0));
        assert(sys::UnlinkAtStatus::Ok == sys::unlinkat(err_bt, sys::AT_FDCWD,
                                                        open_fail_root.ptr(),
                                                        sys::AT_REMOVEDIR));
    }

    // Too small allocator fails with OutOfMemory.
    {
        u8 tiny_mem[16];
        Alloc tiny =
            Alloc::init(SliceMut<u8>::init_unsafe(tiny_mem, sizeof(tiny_mem)));
        assert(fuzz_::LoadCrashingInputsStatus::OutOfMemory ==
               fuzz_::load_crashing_inputs(err_bt, &tiny, root, &loaded));
    }

    // Successful load.
    u8 *arena = nullptr;
    constexpr u64 ARENA_CAP = u64{1} << 20;
    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::mmap(err_bt, nullptr, ARENA_CAP,
                                    sys::PROT_READ | sys::PROT_WRITE,
                                    sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1,
                                    0, &arena),
                      err_bt);
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(arena, ARENA_CAP));

    assert_with_trace(
        fuzz_::LoadCrashingInputsStatus::Ok ==
            fuzz_::load_crashing_inputs(err_bt, &alloc, root, &loaded),
        err_bt);
    assert(loaded.len() == 1);
    assert(loaded.read_unsafe(0).len() == fuzz_::FUZZ_INPUT_SIZE);
    assert(loaded.read_unsafe(0).memcmp_unsafe(input) == 0);

    // Direct load_crashing_input_ statuses.
    {
        SliceMut<Slice<u8>> list_mem;
        assert(AllocStatus::Ok == alloc.alloc<Slice<u8>>(err_bt, 1, &list_mem));
        List<Slice<u8>> full_list = List<Slice<u8>>::init(list_mem);
        assert(ListPushStatus::Ok ==
               full_list.push(err_bt, Slice<u8>::init_dangling()));

        io::DirEntry entry;
        __builtin_memset(&entry, 0, sizeof(entry));
        set_entry_name(&entry, input);

        assert(fuzz_::LoadCrashingInputsStatus::TooManyFiles ==
               fuzz_::load_crashing_input_(err_bt, &alloc, crash_dir_slash,
                                           &entry, &full_list));
    }

    {
        SliceMut<Slice<u8>> list_mem;
        u64 const alloc_before = alloc.offset();
        assert(AllocStatus::Ok == alloc.alloc<Slice<u8>>(err_bt, 4, &list_mem));
        List<Slice<u8>> list = List<Slice<u8>>::init(list_mem);

        io::DirEntry entry;
        __builtin_memset(&entry, 0, sizeof(entry));
        set_entry_name(&entry, input);

        // Non-regular entries are skipped without touching the list or alloc.
        {
            io::DirEntry dir_entry = entry;
            dir_entry.type = io::DirEntryType::Directory;
            u64 const before_dir = alloc.offset();
            u64 const list_before = list.n_written();
            assert(fuzz_::LoadCrashingInputsStatus::Ok ==
                   fuzz_::load_crashing_input_(err_bt, &alloc, crash_dir_slash,
                                               &dir_entry, &list));
            assert(alloc.offset() == before_dir);
            assert(list.n_written() == list_before);
        }

        // Directory path missing leading slash or trailing slash.
        assert(fuzz_::LoadCrashingInputsStatus::BadDirPath ==
               fuzz_::load_crashing_input_(err_bt, &alloc,
                                           CString::init_unsafe("relative/"),
                                           &entry, &list));
        assert(fuzz_::LoadCrashingInputsStatus::BadDirPath ==
               fuzz_::load_crashing_input_(
                   err_bt, &alloc, CString::init_unsafe("/tmp/no_slash"),
                   &entry, &list));

        // Missing file -> ReadFail, allocator unchanged.
        u8 other_buf[fuzz_::FUZZ_INPUT_SIZE];
        __builtin_memset(other_buf, 0x5a, sizeof(other_buf));
        Slice<u8> const other =
            Slice<u8>::init_unsafe(other_buf, sizeof(other_buf));
        io::DirEntry missing_entry;
        __builtin_memset(&missing_entry, 0, sizeof(missing_entry));
        set_entry_name(&missing_entry, other);
        u64 const before_read_fail = alloc.offset();
        assert(fuzz_::LoadCrashingInputsStatus::ReadFail ==
               fuzz_::load_crashing_input_(err_bt, &alloc, crash_dir_slash,
                                           &missing_entry, &list));
        assert(alloc.offset() == before_read_fail);

        // Existing file but too small allocator -> OutOfMemory.
        u8 tiny_mem[16];
        Alloc tiny =
            Alloc::init(SliceMut<u8>::init_unsafe(tiny_mem, sizeof(tiny_mem)));
        assert(fuzz_::LoadCrashingInputsStatus::OutOfMemory ==
               fuzz_::load_crashing_input_(err_bt, &tiny, crash_dir_slash,
                                           &entry, &list));

        // Path too long.
        u8 long_dir_buf[4090];
        __builtin_memset(long_dir_buf, 'a', sizeof(long_dir_buf));
        long_dir_buf[0] = '/';
        long_dir_buf[sizeof(long_dir_buf) - 1] = '/';
        u8 long_dir_cstr_buf[4091];
        __builtin_memcpy(long_dir_cstr_buf, long_dir_buf, sizeof(long_dir_buf));
        long_dir_cstr_buf[sizeof(long_dir_cstr_buf) - 1] = 0;
        CString const long_dir =
            CString::init_unsafe((char const *)long_dir_cstr_buf);
        assert(fuzz_::LoadCrashingInputsStatus::PathTooLong ==
               fuzz_::load_crashing_input_(err_bt, &alloc, long_dir, &entry,
                                           &list));

        assert(alloc.offset() >= alloc_before);
    }

    // More than the supported number of crash files fails with TooManyFiles
    // through the public load_crashing_inputs path.
    {
        u8 *many_arena = nullptr;
        constexpr u64 MANY_ARENA_CAP = u64{8} << 20;
        assert_with_trace(sys::MMapStatus::Ok ==
                              sys::mmap(err_bt, nullptr, MANY_ARENA_CAP,
                                        sys::PROT_READ | sys::PROT_WRITE,
                                        sys::MAP_PRIVATE | sys::MAP_ANONYMOUS,
                                        -1, 0, &many_arena),
                          err_bt);
        Alloc many_alloc =
            Alloc::init(SliceMut<u8>::init_unsafe(many_arena, MANY_ARENA_CAP));

        // crash_dir already has the saved input; add 1024 more valid ones.
        for (u64 i = 0; i < 1024; i++) {
            u8 variant[fuzz_::FUZZ_INPUT_SIZE];
            __builtin_memset(variant, 0, sizeof(variant));
            __builtin_memcpy(variant, &i, sizeof(i));
            u64 const variant_hash = rapidhash_v3::hash(
                Slice<u8>::init_unsafe(variant, sizeof(variant)), 0);
            u8 name_buf[16];
            Fmt name_fmt = Fmt::init(
                SliceMut<u8>::init_unsafe(name_buf, sizeof(name_buf)));
            bool name_overflow = false;
            name_fmt.push_hex_bytes(
                Slice<u8>::init_from_ptr_unsafe<u64>(&variant_hash),
                &name_overflow);
            assert(!name_overflow);
            u8 variant_path_buf[512];
            CString const variant_path =
                join_path_slice(variant_path_buf, sizeof(variant_path_buf),
                                crash_dir_slash, name_fmt.written());
            assert_with_trace(io::WriteFileStatus::Ok ==
                                  io::write_file(err_bt, variant_path,
                                                 Slice<u8>::init_unsafe(
                                                     variant, sizeof(variant))),
                              err_bt);
        }

        Slice<Slice<u8>> many_loaded = Slice<Slice<u8>>::init_dangling();
        assert(fuzz_::LoadCrashingInputsStatus::TooManyFiles ==
               fuzz_::load_crashing_inputs(err_bt, &many_alloc, root,
                                           &many_loaded));
        assert_with_trace(sys::MMapStatus::Ok ==
                              sys::munmap(err_bt, many_arena, MANY_ARENA_CAP),
                          err_bt);
    }

    // Cleanup crash dir and saved crash files.
    i32 fd = -1;
    assert_with_trace(sys::OpenStatus::Ok ==
                          sys::open(err_bt, crash_dir.ptr(),
                                    sys::O_RDONLY | sys::O_DIRECTORY, 0, &fd),
                      err_bt);
    alignas(alignof(sys::LinuxDirent64Header)) u8 scratch[512];
    io::DirIter iter;
    assert(io::DirIterStatus::Ok ==
           io::DirIter::init(
               err_bt, fd, SliceMut<u8>::init_unsafe(scratch, sizeof(scratch)),
               &iter));
    while (true) {
        io::DirEntry entry;
        io::DirIterStatus const status = iter.next(err_bt, &entry);
        if (status == io::DirIterStatus::Finished) {
            break;
        }
        assert(io::DirIterStatus::Ok == status);
        u8 path_buf[512];
        CString const path =
            join_path_slice(path_buf, sizeof(path_buf), crash_dir_slash,
                            Slice<u8>::init_unsafe(entry.name, entry.name_len));
        assert(sys::UnlinkAtStatus::Ok ==
               sys::unlinkat(err_bt, sys::AT_FDCWD, path.ptr(), 0));
    }
    assert(sys::CloseStatus::Ok == sys::close(err_bt, fd));
    assert(sys::UnlinkAtStatus::Ok == sys::unlinkat(err_bt, sys::AT_FDCWD,
                                                    crash_dir.ptr(),
                                                    sys::AT_REMOVEDIR));
    assert(sys::UnlinkAtStatus::Ok ==
           sys::unlinkat(err_bt, sys::AT_FDCWD, root.ptr(), sys::AT_REMOVEDIR));

    assert_with_trace(
        sys::MMapStatus::Ok == sys::munmap(err_bt, arena, ARENA_CAP), err_bt);
}

int main() {
    Backtrace err_bt = Backtrace::init();

    test_input();
    test_serialize_deserialize(&err_bt);
    test_validate_persisted_state(&err_bt);
    test_store_load(&err_bt);
    test_save_load_crashing_inputs(&err_bt);
    return 0;
}
