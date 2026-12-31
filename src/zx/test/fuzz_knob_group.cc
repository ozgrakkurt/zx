import zx;

using namespace zx;

static fuzz_::KnobGroup make_group(u64 hash, u64 values_low,
                                   u64 backtrack_low) {
    return fuzz_::KnobGroup{
        .values_bitset = (u256)values_low,
        .backtrack_discovery_bitset = (u256)backtrack_low,
        .hash = hash,
    };
}

static bool groups_equal(fuzz_::KnobGroup const &a, fuzz_::KnobGroup const &b) {
    return a.values_bitset == b.values_bitset &&
           a.backtrack_discovery_bitset == b.backtrack_discovery_bitset &&
           a.hash == b.hash;
}

static void test_init(Backtrace *err_bt) {
    alignas(64) u8 mem[2048];
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, sizeof(mem)));

    fuzz_::KnobGroups kg;
    assert(fuzz_::KnobGroups::InitStatus::Nullptr ==
           fuzz_::KnobGroups::init(err_bt, nullptr, 1, 1, &kg));
    assert(fuzz_::KnobGroups::InitStatus::Nullptr ==
           fuzz_::KnobGroups::init(err_bt, &alloc, 1, 1, nullptr));

    // Not enough space for the storage array.
    {
        alignas(64) u8 small_mem[16];
        Alloc small = Alloc::init(
            SliceMut<u8>::init_unsafe(small_mem, sizeof(small_mem)));
        assert(fuzz_::KnobGroups::InitStatus::OutOfMemory ==
               fuzz_::KnobGroups::init(err_bt, &small, 1, 1, &kg));
        assert(small.offset() == 0);
    }

    // Storage allocation fits, ends allocation fails; offset is rolled back.
    {
        alignas(64) u8 exact_mem[sizeof(fuzz_::KnobGroup)];
        Alloc exact = Alloc::init(
            SliceMut<u8>::init_unsafe(exact_mem, sizeof(exact_mem)));
        assert(fuzz_::KnobGroups::InitStatus::OutOfMemory ==
               fuzz_::KnobGroups::init(err_bt, &exact, 1, 1, &kg));
        assert(exact.offset() == 0);
    }

    // Successful initialization.
    assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                          fuzz_::KnobGroups::init(err_bt, &alloc, 8, 4, &kg),
                      err_bt);
    assert(kg.m_storage.len() == 8);
    assert(kg.m_ends.len() == 4);
    assert(kg.m_n_levels == 0);
    assert(!kg.has_unfinalized_level());
    assert(alloc.offset() > 0);

    // Finishing an empty level fails.
    assert(fuzz_::KnobGroups::FinishLevelStatus::EmptyLevel ==
           kg.finish_level(err_bt));

    // Zero capacity/levels is allowed.
    {
        u8 empty_mem[1];
        Alloc empty = Alloc::init(
            SliceMut<u8>::init_unsafe(empty_mem, sizeof(empty_mem)));
        fuzz_::KnobGroups empty_kg;
        assert_with_trace(
            fuzz_::KnobGroups::InitStatus::Ok ==
                fuzz_::KnobGroups::init(err_bt, &empty, 0, 0, &empty_kg),
            err_bt);
        assert(empty_kg.m_storage.len() == 0);
        assert(empty_kg.m_ends.len() == 0);
        assert(!empty_kg.has_unfinalized_level());
        assert(fuzz_::KnobGroups::FinishLevelStatus::EmptyLevel ==
               empty_kg.finish_level(err_bt));
        assert(fuzz_::KnobGroups::PushGroupStatus::OutOfCapacity ==
               empty_kg.push_group(err_bt, make_group(1, 2, 3)));
        assert(fuzz_::KnobGroups::PopLevelStatus::Empty ==
               empty_kg.pop_level(err_bt));
    }
}

static void test_levels(Backtrace *err_bt) {
    alignas(64) u8 mem[4096];
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, sizeof(mem)));
    fuzz_::KnobGroups kg;
    assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                          fuzz_::KnobGroups::init(err_bt, &alloc, 8, 4, &kg),
                      err_bt);
    assert(kg.n_level_capacity() == 4);
    assert(kg.n_finalized_levels() == 0);

    fuzz_::KnobGroup const g0 = make_group(10, 0b101, 0b110);
    fuzz_::KnobGroup const g1a = make_group(20, 0b1, 0b10);
    fuzz_::KnobGroup const g1b = make_group(30, 0b100, 0b1000);
    fuzz_::KnobGroup const g2 = make_group(40, 0b111, 0);
    fuzz_::KnobGroup const g3 = make_group(50, 0b10, 0b11);
    fuzz_::KnobGroup const g3b = make_group(60, 0b100, 0b101);

    // Level 0: one group.
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g0),
                      err_bt);
    assert(kg.has_unfinalized_level());
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);
    assert(!kg.has_unfinalized_level());
    assert(kg.n_level_capacity() == 4);
    assert(kg.n_finalized_levels() == 1);

    SliceMut<fuzz_::KnobGroup> level;
    assert(fuzz_::KnobGroups::GetLevelStatus::Nullptr ==
           kg.get_level_mut(err_bt, 0, nullptr));
    assert_with_trace(fuzz_::KnobGroups::GetLevelStatus::Ok ==
                          kg.get_level_mut(err_bt, 0, &level),
                      err_bt);
    assert(level.len() == 1);
    assert(groups_equal(level.read_unsafe(0), g0));
    assert(fuzz_::KnobGroups::GetLevelStatus::NotFound ==
           kg.get_level_mut(err_bt, 1, &level));

    // Level 1: two groups.
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g1a),
                      err_bt);
    assert(kg.has_unfinalized_level());
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g1b),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);
    assert(!kg.has_unfinalized_level());
    assert(kg.n_finalized_levels() == 2);
    assert_with_trace(fuzz_::KnobGroups::GetLevelStatus::Ok ==
                          kg.get_level_mut(err_bt, 1, &level),
                      err_bt);
    assert(level.len() == 2);
    assert(groups_equal(level.read_unsafe(0), g1a));
    assert(groups_equal(level.read_unsafe(1), g1b));

    // Finishing a level with no groups fails and leaves state unchanged.
    assert(fuzz_::KnobGroups::FinishLevelStatus::EmptyLevel ==
           kg.finish_level(err_bt));

    // Level 2 and 3.
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g2),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g3),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);

    // All configured levels are full.
    assert(fuzz_::KnobGroups::PushGroupStatus::OutOfCapacity ==
           kg.push_group(err_bt, g3b));

    // Pop level 3 and replace it.
    assert_with_trace(
        fuzz_::KnobGroups::PopLevelStatus::Ok == kg.pop_level(err_bt), err_bt);
    assert(kg.n_level_capacity() == 4);
    assert(kg.n_finalized_levels() == 3);
    assert(fuzz_::KnobGroups::GetLevelStatus::NotFound ==
           kg.get_level_mut(err_bt, 3, &level));
    assert_with_trace(fuzz_::KnobGroups::GetLevelStatus::Ok ==
                          kg.get_level_mut(err_bt, 2, &level),
                      err_bt);
    assert(groups_equal(level.read_unsafe(0), g2));
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g3b),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::GetLevelStatus::Ok ==
                          kg.get_level_mut(err_bt, 3, &level),
                      err_bt);
    assert(level.len() == 1);
    assert(groups_equal(level.read_unsafe(0), g3b));
}

static void test_pop_and_capacity(Backtrace *err_bt) {
    alignas(64) u8 mem[2048];
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, sizeof(mem)));
    fuzz_::KnobGroups kg;
    assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                          fuzz_::KnobGroups::init(err_bt, &alloc, 4, 2, &kg),
                      err_bt);

    assert(fuzz_::KnobGroups::PopLevelStatus::Empty == kg.pop_level(err_bt));

    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, make_group(1, 2, 3)),
                      err_bt);
    assert(kg.has_unfinalized_level());

    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);
    assert(!kg.has_unfinalized_level());
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, make_group(4, 5, 6)),
                      err_bt);
    assert(kg.has_unfinalized_level());
    assert(fuzz_::KnobGroups::PopLevelStatus::UnfinalizedLevel ==
           kg.pop_level(err_bt));

    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);
    assert(!kg.has_unfinalized_level());
    assert_with_trace(
        fuzz_::KnobGroups::PopLevelStatus::Ok == kg.pop_level(err_bt), err_bt);
    assert_with_trace(
        fuzz_::KnobGroups::PopLevelStatus::Ok == kg.pop_level(err_bt), err_bt);
    assert(fuzz_::KnobGroups::PopLevelStatus::Empty == kg.pop_level(err_bt));

    // Storage capacity exhaustion.
    fuzz_::KnobGroups full;
    assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                          fuzz_::KnobGroups::init(err_bt, &alloc, 2, 4, &full),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          full.push_group(err_bt, make_group(1, 1, 1)),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          full.push_group(err_bt, make_group(2, 2, 2)),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          full.finish_level(err_bt),
                      err_bt);
    assert(fuzz_::KnobGroups::PushGroupStatus::OutOfCapacity ==
           full.push_group(err_bt, make_group(3, 3, 3)));
}

static void test_reset(Backtrace *err_bt) {
    alignas(64) u8 mem[4096];
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, sizeof(mem)));
    fuzz_::KnobGroups kg;
    assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                          fuzz_::KnobGroups::init(err_bt, &alloc, 4, 3, &kg),
                      err_bt);

    fuzz_::KnobGroup const g0 = make_group(1, 0b11, 0b1);
    fuzz_::KnobGroup const g1 = make_group(2, 0b101, 0b10);
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g0),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g1),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);
    assert(kg.n_finalized_levels() == 2);
    assert(kg.has_unfinalized_level() == false);

    kg.reset();
    assert(kg.n_level_capacity() == 3);
    assert(kg.n_finalized_levels() == 0);
    assert(!kg.has_unfinalized_level());
    assert(kg.m_ends.read_unsafe(0) == 0);

    // New groups start from level 0 again.
    fuzz_::KnobGroup const g2 = make_group(3, 0b111, 0b11);
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g2),
                      err_bt);
    assert(kg.has_unfinalized_level());
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);
    assert(kg.n_finalized_levels() == 1);

    SliceMut<fuzz_::KnobGroup> level;
    assert_with_trace(fuzz_::KnobGroups::GetLevelStatus::Ok ==
                          kg.get_level_mut(err_bt, 0, &level),
                      err_bt);
    assert(level.len() == 1);
    assert(groups_equal(level.read_unsafe(0), g2));
}

static void test_serialize_deserialize(Backtrace *err_bt) {
    alignas(64) u8 mem[4096];
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, sizeof(mem)));
    fuzz_::KnobGroups kg;
    assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                          fuzz_::KnobGroups::init(err_bt, &alloc, 4, 3, &kg),
                      err_bt);

    fuzz_::KnobGroup const g0a = make_group(1, 0b11, 0b1);
    fuzz_::KnobGroup const g0b = make_group(2, 0b100, 0b10);
    fuzz_::KnobGroup const g1 = make_group(3, 0b10101, 0b1001);
    fuzz_::KnobGroup const g2 = make_group(4, 0b111, 0b11);

    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g0a),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g0b),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          kg.push_group(err_bt, g1),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          kg.finish_level(err_bt),
                      err_bt);

    // Unfinalized level cannot be serialized.
    fuzz_::KnobGroups unfinalized;
    assert_with_trace(
        fuzz_::KnobGroups::InitStatus::Ok ==
            fuzz_::KnobGroups::init(err_bt, &alloc, 4, 2, &unfinalized),
        err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          unfinalized.push_group(err_bt, g0a),
                      err_bt);
    alignas(16) u8 unfin_buf[128];
    WriteCursor unfin_cursor = WriteCursor::init(
        SliceMut<u8>::init_unsafe(unfin_buf, sizeof(unfin_buf)));
    assert(fuzz_::KnobGroups::SerializeStatus::UnfinalizedLevel ==
           unfinalized.serialize(err_bt, &unfin_cursor));

    // Nullptr output.
    assert(fuzz_::KnobGroups::SerializeStatus::Nullptr ==
           kg.serialize(err_bt, nullptr));

    alignas(16) u8 ser_buf[1024];
    __builtin_memset(ser_buf, 0, sizeof(ser_buf));
    WriteCursor wc =
        WriteCursor::init(SliceMut<u8>::init_unsafe(ser_buf, sizeof(ser_buf)));
    assert_with_trace(fuzz_::KnobGroups::SerializeStatus::Ok ==
                          kg.serialize(err_bt, &wc),
                      err_bt);
    Slice<u8> const serialized = wc.written();
    assert(serialized.len() > 0);

    // Small buffers fail with WriteFail.
    u8 small_buf[3];
    WriteCursor small_cursor = WriteCursor::init(
        SliceMut<u8>::init_unsafe(small_buf, sizeof(small_buf)));
    assert(fuzz_::KnobGroups::SerializeStatus::WriteFail ==
           kg.serialize(err_bt, &small_cursor));

    alignas(16) u8 exact_buf[1024];
    WriteCursor exact_cursor = WriteCursor::init(
        SliceMut<u8>::init_unsafe(exact_buf, serialized.len() - 1));
    assert(fuzz_::KnobGroups::SerializeStatus::WriteFail ==
           kg.serialize(err_bt, &exact_cursor));

    // Roundtrip into a fresh KnobGroups with an extra level.
    alignas(64) u8 mem2[4096];
    Alloc alloc2 = Alloc::init(SliceMut<u8>::init_unsafe(mem2, sizeof(mem2)));
    fuzz_::KnobGroups out;
    assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                          fuzz_::KnobGroups::init(err_bt, &alloc2, 4, 3, &out),
                      err_bt);
    Cursor reader = Cursor::init(serialized);
    assert_with_trace(fuzz_::KnobGroups::DeserializeStatus::Ok ==
                          fuzz_::KnobGroups::deserialize(err_bt, &reader, &out),
                      err_bt);
    assert(reader.is_finished());
    assert(out.m_n_levels == 2);
    assert(out.n_finalized_levels() == 2);
    assert(out.n_level_capacity() == 3);
    assert(out.has_unfinalized_level() == false);

    SliceMut<fuzz_::KnobGroup> level;
    assert_with_trace(fuzz_::KnobGroups::GetLevelStatus::Ok ==
                          out.get_level_mut(err_bt, 0, &level),
                      err_bt);
    assert(level.len() == 2);
    assert(groups_equal(level.read_unsafe(0), g0a));
    assert(groups_equal(level.read_unsafe(1), g0b));
    assert_with_trace(fuzz_::KnobGroups::GetLevelStatus::Ok ==
                          out.get_level_mut(err_bt, 1, &level),
                      err_bt);
    assert(level.len() == 1);
    assert(groups_equal(level.read_unsafe(0), g1));
    assert(fuzz_::KnobGroups::GetLevelStatus::NotFound ==
           out.get_level_mut(err_bt, 2, &level));

    // Deserialization sets up the next level's end so new groups append.
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          out.push_group(err_bt, g2),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          out.finish_level(err_bt),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::GetLevelStatus::Ok ==
                          out.get_level_mut(err_bt, 2, &level),
                      err_bt);
    assert(level.len() == 1);
    assert(groups_equal(level.read_unsafe(0), g2));

    // Empty level list roundtrip.
    alignas(64) u8 mem_empty[512];
    Alloc alloc_empty =
        Alloc::init(SliceMut<u8>::init_unsafe(mem_empty, sizeof(mem_empty)));
    fuzz_::KnobGroups empty;
    assert_with_trace(
        fuzz_::KnobGroups::InitStatus::Ok ==
            fuzz_::KnobGroups::init(err_bt, &alloc_empty, 1, 1, &empty),
        err_bt);
    u8 empty_ser_buf[16];
    WriteCursor empty_wc = WriteCursor::init(
        SliceMut<u8>::init_unsafe(empty_ser_buf, sizeof(empty_ser_buf)));
    assert_with_trace(fuzz_::KnobGroups::SerializeStatus::Ok ==
                          empty.serialize(err_bt, &empty_wc),
                      err_bt);
    Cursor empty_reader = Cursor::init(empty_wc.written());
    assert_with_trace(
        fuzz_::KnobGroups::DeserializeStatus::Ok ==
            fuzz_::KnobGroups::deserialize(err_bt, &empty_reader, &out),
        err_bt);
    assert(empty_reader.is_finished());
    assert(out.m_n_levels == 0);
    assert(out.n_finalized_levels() == 0);
    assert(!out.has_unfinalized_level());
    assert(out.m_ends.read_unsafe(0) == 0);

    // Nullptr arguments.
    assert(fuzz_::KnobGroups::DeserializeStatus::Nullptr ==
           fuzz_::KnobGroups::deserialize(err_bt, nullptr, &out));
    assert(fuzz_::KnobGroups::DeserializeStatus::Nullptr ==
           fuzz_::KnobGroups::deserialize(err_bt, &reader, nullptr));

    // Invalid inputs.
    alignas(16) u8 bad_buf[64];

    // n_levels larger than output capacity.
    WriteCursor bad_wc =
        WriteCursor::init(SliceMut<u8>::init_unsafe(bad_buf, sizeof(bad_buf)));
    assert(WriteCursor::Status::Ok == bad_wc.write<u32>(err_bt, 2));
    Cursor bad_reader = Cursor::init(bad_wc.written());
    assert(fuzz_::KnobGroups::DeserializeStatus::InvalidInput ==
           fuzz_::KnobGroups::deserialize(err_bt, &bad_reader, &empty));

    // First level ends at 0 (empty level).
    bad_wc =
        WriteCursor::init(SliceMut<u8>::init_unsafe(bad_buf, sizeof(bad_buf)));
    assert(WriteCursor::Status::Ok == bad_wc.write<u32>(err_bt, 1));
    assert(WriteCursor::Status::Ok == bad_wc.write<u32>(err_bt, 0));
    bad_reader = Cursor::init(bad_wc.written());
    assert(fuzz_::KnobGroups::DeserializeStatus::InvalidInput ==
           fuzz_::KnobGroups::deserialize(err_bt, &bad_reader, &empty));

    // Non-increasing level ends.
    fuzz_::KnobGroups two_levels;
    assert_with_trace(
        fuzz_::KnobGroups::InitStatus::Ok ==
            fuzz_::KnobGroups::init(err_bt, &alloc_empty, 2, 2, &two_levels),
        err_bt);
    bad_wc =
        WriteCursor::init(SliceMut<u8>::init_unsafe(bad_buf, sizeof(bad_buf)));
    assert(WriteCursor::Status::Ok == bad_wc.write<u32>(err_bt, 2));
    assert(WriteCursor::Status::Ok == bad_wc.write<u32>(err_bt, 2));
    assert(WriteCursor::Status::Ok == bad_wc.write<u32>(err_bt, 1));
    bad_reader = Cursor::init(bad_wc.written());
    assert(fuzz_::KnobGroups::DeserializeStatus::InvalidInput ==
           fuzz_::KnobGroups::deserialize(err_bt, &bad_reader, &two_levels));

    // n_groups larger than storage capacity.
    bad_wc =
        WriteCursor::init(SliceMut<u8>::init_unsafe(bad_buf, sizeof(bad_buf)));
    assert(WriteCursor::Status::Ok == bad_wc.write<u32>(err_bt, 1));
    assert(WriteCursor::Status::Ok == bad_wc.write<u32>(err_bt, 2));
    bad_reader = Cursor::init(bad_wc.written());
    assert(fuzz_::KnobGroups::DeserializeStatus::InvalidInput ==
           fuzz_::KnobGroups::deserialize(err_bt, &bad_reader, &empty));

    // Truncated serialized data.
    Cursor truncated_reader =
        Cursor::init(serialized.slice_unsafe(0, serialized.len() - 1));
    assert(fuzz_::KnobGroups::DeserializeStatus::InvalidInput ==
           fuzz_::KnobGroups::deserialize(err_bt, &truncated_reader, &out));

    // Overlapping input and output storage yields UnexpectedErr.
    alignas(64) u8 overlap_mem[4096];
    Alloc overlap_alloc = Alloc::init(
        SliceMut<u8>::init_unsafe(overlap_mem, sizeof(overlap_mem)));
    fuzz_::KnobGroups overlap_out;
    assert_with_trace(
        fuzz_::KnobGroups::InitStatus::Ok ==
            fuzz_::KnobGroups::init(err_bt, &overlap_alloc, 2, 1, &overlap_out),
        err_bt);
    SliceMut<u8> overlap_storage = overlap_out.m_storage.cast_static<u8>();
    WriteCursor overlap_wc = WriteCursor::init(overlap_storage);
    // Serialize a single-level, single-group state into overlap storage.
    alignas(64) u8 tiny_mem[512];
    Alloc tiny_alloc =
        Alloc::init(SliceMut<u8>::init_unsafe(tiny_mem, sizeof(tiny_mem)));
    fuzz_::KnobGroups tiny;
    assert_with_trace(
        fuzz_::KnobGroups::InitStatus::Ok ==
            fuzz_::KnobGroups::init(err_bt, &tiny_alloc, 1, 1, &tiny),
        err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushGroupStatus::Ok ==
                          tiny.push_group(err_bt, g0a),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::FinishLevelStatus::Ok ==
                          tiny.finish_level(err_bt),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::SerializeStatus::Ok ==
                          tiny.serialize(err_bt, &overlap_wc),
                      err_bt);
    Cursor overlap_reader = Cursor::init(
        overlap_storage.as_const().slice_unsafe(0, overlap_wc.offset()));
    assert(
        fuzz_::KnobGroups::DeserializeStatus::UnexpectedErr ==
        fuzz_::KnobGroups::deserialize(err_bt, &overlap_reader, &overlap_out));

    // Deserializing exactly into a container with no spare levels succeeds,
    // but further pushes fail because all levels are already finalized.
    {
        alignas(64) u8 full_mem[4096];
        Alloc full_alloc =
            Alloc::init(SliceMut<u8>::init_unsafe(full_mem, sizeof(full_mem)));
        fuzz_::KnobGroups full;
        assert_with_trace(
            fuzz_::KnobGroups::InitStatus::Ok ==
                fuzz_::KnobGroups::init(err_bt, &full_alloc, 4, 2, &full),
            err_bt);
        Cursor full_reader = Cursor::init(serialized);
        assert_with_trace(
            fuzz_::KnobGroups::DeserializeStatus::Ok ==
                fuzz_::KnobGroups::deserialize(err_bt, &full_reader, &full),
            err_bt);
        assert(full_reader.is_finished());
        assert(full.n_level_capacity() == 2);
        assert(full.n_finalized_levels() == 2);
        assert(!full.has_unfinalized_level());
        assert(fuzz_::KnobGroups::PushGroupStatus::OutOfCapacity ==
               full.push_group(err_bt, g2));
        SliceMut<fuzz_::KnobGroup> full_level;
        assert_with_trace(fuzz_::KnobGroups::GetLevelStatus::Ok ==
                              full.get_level_mut(err_bt, 1, &full_level),
                          err_bt);
        assert(full_level.len() == 1);
        assert(groups_equal(full_level.read_unsafe(0), g1));
    }

    // Overlapping input and m_ends destination yields UnexpectedErr.
    {
        alignas(64) u8 ends_overlap_buf[4096];
        __builtin_memset(ends_overlap_buf, 0, sizeof(ends_overlap_buf));
        fuzz_::KnobGroup storage[4];
        // Point m_ends at the serialized ends array so the ends copy overlaps.
        u32 *ends = (u32 *)(ends_overlap_buf + sizeof(u32));
        fuzz_::KnobGroups ends_overlap_out = {
            .m_storage = SliceMut<fuzz_::KnobGroup>::init_unsafe(storage, 4),
            .m_ends = SliceMut<u32>::init_unsafe(ends, 1),
            .m_n_levels = 0,
        };
        WriteCursor ends_wc = WriteCursor::init(SliceMut<u8>::init_unsafe(
            ends_overlap_buf, sizeof(ends_overlap_buf)));
        assert_with_trace(fuzz_::KnobGroups::SerializeStatus::Ok ==
                              tiny.serialize(err_bt, &ends_wc),
                          err_bt);
        Cursor ends_reader = Cursor::init(
            Slice<u8>::init_unsafe(ends_overlap_buf, ends_wc.offset()));
        assert(fuzz_::KnobGroups::DeserializeStatus::UnexpectedErr ==
               fuzz_::KnobGroups::deserialize(err_bt, &ends_reader,
                                              &ends_overlap_out));
    }

    // Empty input fails immediately.
    {
        alignas(64) u8 empty_input_mem[512];
        Alloc empty_input_alloc = Alloc::init(SliceMut<u8>::init_unsafe(
            empty_input_mem, sizeof(empty_input_mem)));
        fuzz_::KnobGroups empty_input_out;
        assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                              fuzz_::KnobGroups::init(err_bt,
                                                      &empty_input_alloc, 1, 1,
                                                      &empty_input_out),
                          err_bt);
        Cursor zero_reader = Cursor::init(Slice<u8>::init_dangling());
        assert(fuzz_::KnobGroups::DeserializeStatus::InvalidInput ==
               fuzz_::KnobGroups::deserialize(err_bt, &zero_reader,
                                              &empty_input_out));
    }
}

int main() {
    Backtrace err_bt = Backtrace::init();

    test_init(&err_bt);
    test_levels(&err_bt);
    test_pop_and_capacity(&err_bt);
    test_reset(&err_bt);
    test_serialize_deserialize(&err_bt);
    return 0;
}
