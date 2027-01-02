import zx;

using namespace zx;

static fuzz_::KnobGroup make_group(u64 values_low, u64 backtrack_low) {
    return fuzz_::KnobGroup{
        .values_bitset = (u256)values_low,
        .backtrack_discovery_bitset = (u256)backtrack_low,
    };
}

static Slice<fuzz_::KnobGroup> make_slice(fuzz_::KnobGroup const *groups,
                                          u64 len) {
    return Slice<fuzz_::KnobGroup>::init_unsafe(groups, len);
}

static bool groups_equal(fuzz_::KnobGroup const &a, fuzz_::KnobGroup const &b) {
    return a.values_bitset == b.values_bitset &&
           a.backtrack_discovery_bitset == b.backtrack_discovery_bitset;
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
    assert(kg.m_offset == 0);
    assert(kg.len() == 0);
    assert(kg.level_capacity() == 4);
    assert(alloc.offset() > 0);

    fuzz_::KnobGroup const g = make_group(2, 3);

    // Pushing an empty level is rejected.
    assert(fuzz_::KnobGroups::PushStatus::EmptyInput ==
           kg.push(err_bt, Slice<fuzz_::KnobGroup>::init_dangling()));
    assert(kg.len() == 0);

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
        assert(empty_kg.len() == 0);
        assert(empty_kg.level_capacity() == 0);
        assert(fuzz_::KnobGroups::PushStatus::EmptyInput ==
               empty_kg.push(err_bt, Slice<fuzz_::KnobGroup>::init_dangling()));
        assert(fuzz_::KnobGroups::PushStatus::OutOfLevelCapacity ==
               empty_kg.push(err_bt, make_slice(&g, 1)));
        assert(fuzz_::KnobGroups::PopStatus::Empty == empty_kg.pop(err_bt));
    }
}

static void test_levels(Backtrace *err_bt) {
    alignas(64) u8 mem[4096];
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, sizeof(mem)));
    fuzz_::KnobGroups kg;
    assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                          fuzz_::KnobGroups::init(err_bt, &alloc, 8, 4, &kg),
                      err_bt);
    assert(kg.level_capacity() == 4);
    assert(kg.len() == 0);

    fuzz_::KnobGroup const g0 = make_group(0b101, 0b110);
    fuzz_::KnobGroup const g1[2] = {
        make_group(0b1, 0b10),
        make_group(0b100, 0b1000),
    };
    fuzz_::KnobGroup const g2 = make_group(0b111, 0);
    fuzz_::KnobGroup const g3 = make_group(0b10, 0b11);
    fuzz_::KnobGroup const g3b = make_group(0b100, 0b101);

    // Level 0: one group.
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(&g0, 1)),
                      err_bt);
    assert(kg.len() == 1);
    assert(kg.level_capacity() == 4);

    SliceMut<fuzz_::KnobGroup> level;
    assert(fuzz_::KnobGroups::GetMutStatus::Nullptr ==
           kg.get_mut(err_bt, 0, nullptr));
    assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                          kg.get_mut(err_bt, 0, &level),
                      err_bt);
    assert(level.len() == 1);
    assert(groups_equal(level.read_unsafe(0), g0));
    assert(fuzz_::KnobGroups::GetMutStatus::OutOfBounds ==
           kg.get_mut(err_bt, 1, &level));

    // Level 1: two groups pushed at once.
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(g1, 2)),
                      err_bt);
    assert(kg.len() == 2);
    assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                          kg.get_mut(err_bt, 0, &level),
                      err_bt);
    assert(level.len() == 1);
    assert(groups_equal(level.read_unsafe(0), g0));
    assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                          kg.get_mut(err_bt, 1, &level),
                      err_bt);
    assert(level.len() == 2);
    assert(groups_equal(level.read_unsafe(0), g1[0]));
    assert(groups_equal(level.read_unsafe(1), g1[1]));

    // Level 2 and 3.
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(&g2, 1)),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(&g3, 1)),
                      err_bt);
    assert(kg.len() == 4);

    // All configured levels are full.
    assert(fuzz_::KnobGroups::PushStatus::OutOfLevelCapacity ==
           kg.push(err_bt, make_slice(&g3b, 1)));
    assert(kg.len() == 4);

    // Pop level 3 and replace it.
    assert_with_trace(fuzz_::KnobGroups::PopStatus::Ok == kg.pop(err_bt),
                      err_bt);
    assert(kg.level_capacity() == 4);
    assert(kg.len() == 3);
    assert(fuzz_::KnobGroups::GetMutStatus::OutOfBounds ==
           kg.get_mut(err_bt, 3, &level));
    assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                          kg.get_mut(err_bt, 2, &level),
                      err_bt);
    assert(groups_equal(level.read_unsafe(0), g2));
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(&g3b, 1)),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                          kg.get_mut(err_bt, 3, &level),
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

    assert(fuzz_::KnobGroups::PopStatus::Empty == kg.pop(err_bt));

    fuzz_::KnobGroup const g1 = make_group(2, 3);
    fuzz_::KnobGroup const g2 = make_group(5, 6);
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(&g1, 1)),
                      err_bt);
    assert(kg.len() == 1);
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(&g2, 1)),
                      err_bt);
    assert(kg.len() == 2);
    assert_with_trace(fuzz_::KnobGroups::PopStatus::Ok == kg.pop(err_bt),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::PopStatus::Ok == kg.pop(err_bt),
                      err_bt);
    assert(fuzz_::KnobGroups::PopStatus::Empty == kg.pop(err_bt));

    // Storage capacity exhaustion.
    {
        fuzz_::KnobGroups full;
        assert_with_trace(
            fuzz_::KnobGroups::InitStatus::Ok ==
                fuzz_::KnobGroups::init(err_bt, &alloc, 2, 4, &full),
            err_bt);
        fuzz_::KnobGroup const level0[2] = {
            make_group(1, 1),
            make_group(2, 2),
        };
        assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                              full.push(err_bt, make_slice(level0, 2)),
                          err_bt);
        assert(full.len() == 1);
        assert(fuzz_::KnobGroups::PushStatus::OutOfStorageCapacity ==
               full.push(err_bt, make_slice(&g2, 1)));
        assert(full.len() == 1);
        SliceMut<fuzz_::KnobGroup> level;
        assert(fuzz_::KnobGroups::GetMutStatus::OutOfBounds ==
               full.get_mut(err_bt, 1, &level));
        assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                              full.get_mut(err_bt, 0, &level),
                          err_bt);
        assert(level.len() == 2);
        assert(groups_equal(level.read_unsafe(0), level0[0]));
        assert(groups_equal(level.read_unsafe(1), level0[1]));
    }

    // Integer overflow when extending the storage end past u32.
    {
        fuzz_::KnobGroups overflow_kg;
        assert_with_trace(
            fuzz_::KnobGroups::InitStatus::Ok ==
                fuzz_::KnobGroups::init(err_bt, &alloc, 4, 2, &overflow_kg),
            err_bt);
        overflow_kg.m_ends.write_unsafe(0, U32_MAX);
        overflow_kg.m_offset = 1;
        assert(fuzz_::KnobGroups::PushStatus::IntegerOverflow ==
               overflow_kg.push(err_bt, make_slice(&g1, 1)));
        assert(overflow_kg.len() == 1);
        assert(overflow_kg.m_ends.read_unsafe(0) == U32_MAX);
    }

    // Reject a source slice overlapping the destination storage.
    {
        fuzz_::KnobGroups overlap_kg;
        assert_with_trace(
            fuzz_::KnobGroups::InitStatus::Ok ==
                fuzz_::KnobGroups::init(err_bt, &alloc, 4, 2, &overlap_kg),
            err_bt);
        fuzz_::KnobGroup const level0[2] = {
            make_group(1, 1),
            make_group(2, 2),
        };
        assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                              overlap_kg.push(err_bt, make_slice(level0, 2)),
                          err_bt);
        Slice<fuzz_::KnobGroup> const source =
            overlap_kg.m_storage.as_const().slice_unsafe(1, 2);
        assert(fuzz_::KnobGroups::PushStatus::Overlapping ==
               overlap_kg.push(err_bt, source));
        assert(overlap_kg.len() == 1);
    }
}

static void test_reset(Backtrace *err_bt) {
    alignas(64) u8 mem[4096];
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, sizeof(mem)));
    fuzz_::KnobGroups kg;
    assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                          fuzz_::KnobGroups::init(err_bt, &alloc, 4, 3, &kg),
                      err_bt);

    fuzz_::KnobGroup const g0 = make_group(0b11, 0b1);
    fuzz_::KnobGroup const g1 = make_group(0b101, 0b10);
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(&g0, 1)),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(&g1, 1)),
                      err_bt);
    assert(kg.len() == 2);

    kg.reset();
    assert(kg.level_capacity() == 3);
    assert(kg.len() == 0);

    // New groups start from level 0 again.
    fuzz_::KnobGroup const g2 = make_group(0b111, 0b11);
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(&g2, 1)),
                      err_bt);
    assert(kg.len() == 1);

    SliceMut<fuzz_::KnobGroup> level;
    assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                          kg.get_mut(err_bt, 0, &level),
                      err_bt);
    assert(level.len() == 1);
    assert(groups_equal(level.read_unsafe(0), g2));
}

static void test_knob_groups_builder(Backtrace *err_bt) {
    constexpr u64 MEM_SIZE = u64{1} << 16;
    alignas(64) u8 mem[MEM_SIZE];
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, sizeof(mem)));

    fuzz_::KnobGroupsBuilder builder;
    assert(fuzz_::KnobGroupsBuilder::InitStatus::Nullptr ==
           fuzz_::KnobGroupsBuilder::init(err_bt, nullptr, &builder));
    assert(fuzz_::KnobGroupsBuilder::InitStatus::Nullptr ==
           fuzz_::KnobGroupsBuilder::init(err_bt, &alloc, nullptr));

    // Groups allocation fails.
    {
        alignas(64) u8 small_mem[16];
        Alloc small = Alloc::init(
            SliceMut<u8>::init_unsafe(small_mem, sizeof(small_mem)));
        assert(fuzz_::KnobGroupsBuilder::InitStatus::OutOfMemory ==
               fuzz_::KnobGroupsBuilder::init(err_bt, &small, &builder));
        assert(small.offset() == 0);
    }

    // Groups allocation fits, hashtable allocation fails; offset is rolled
    // back.
    {
        constexpr u64 EXACT_MEM_SIZE =
            sizeof(fuzz_::KnobGroup) * (u64)fuzz_::KnobGroupsBuilder::CAPACITY_;
        alignas(64) u8 exact_mem[EXACT_MEM_SIZE];
        Alloc exact = Alloc::init(
            SliceMut<u8>::init_unsafe(exact_mem, sizeof(exact_mem)));
        assert(fuzz_::KnobGroupsBuilder::InitStatus::OutOfMemory ==
               fuzz_::KnobGroupsBuilder::init(err_bt, &exact, &builder));
        assert(exact.offset() == 0);
    }

    assert_with_trace(
        fuzz_::KnobGroupsBuilder::InitStatus::Ok ==
            fuzz_::KnobGroupsBuilder::init(err_bt, &alloc, &builder),
        err_bt);
    assert(builder.len() == 0);
    assert(builder.groups().len() == 0);

    assert_with_trace(fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                          builder.add(err_bt, 100, 0),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                          builder.add(err_bt, 200, 5),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                          builder.add(err_bt, 100, 3),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                          builder.add(err_bt, 200, 255),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                          builder.add(err_bt, 300, 7),
                      err_bt);
    // Adding the same input again is idempotent.
    assert_with_trace(fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                          builder.add(err_bt, 100, 3),
                      err_bt);
    assert(builder.len() == 3);

    Slice<fuzz_::KnobGroup> groups = builder.groups();
    assert(groups.len() == 3);

    assert(groups.read_unsafe(0).values_bitset ==
           (((u256)1 << 0) | ((u256)1 << 3)));
    assert(groups.read_unsafe(0).backtrack_discovery_bitset == 0);

    assert(groups.read_unsafe(1).values_bitset ==
           (((u256)1 << 5) | ((u256)1 << 255)));
    assert(groups.read_unsafe(1).backtrack_discovery_bitset == 0);

    assert(groups.read_unsafe(2).values_bitset == ((u256)1 << 7));
    assert(groups.read_unsafe(2).backtrack_discovery_bitset == 0);

    builder.reset();
    assert(builder.len() == 0);
    assert(builder.groups().len() == 0);

    // After reset previously seen hashes create fresh groups.
    assert_with_trace(fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                          builder.add(err_bt, 200, 2),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                          builder.add(err_bt, 100, 4),
                      err_bt);
    groups = builder.groups();
    assert(groups.len() == 2);
    assert(groups.read_unsafe(0).values_bitset == ((u256)1 << 2));
    assert(groups.read_unsafe(0).backtrack_discovery_bitset == 0);
    assert(groups.read_unsafe(1).values_bitset == ((u256)1 << 4));
    assert(groups.read_unsafe(1).backtrack_discovery_bitset == 0);

    // Capacity exhaustion.
    {
        alignas(64) u8 full_mem[MEM_SIZE];
        Alloc full_alloc =
            Alloc::init(SliceMut<u8>::init_unsafe(full_mem, sizeof(full_mem)));
        fuzz_::KnobGroupsBuilder full;
        assert_with_trace(
            fuzz_::KnobGroupsBuilder::InitStatus::Ok ==
                fuzz_::KnobGroupsBuilder::init(err_bt, &full_alloc, &full),
            err_bt);

        u32 const capacity = fuzz_::KnobGroupsBuilder::CAPACITY_;
        for (u32 i = 0; i < capacity; i++) {
            assert_with_trace(fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                                  full.add(err_bt, (u64)i + 1, (u8)i),
                              err_bt);
        }
        assert(full.len() == capacity);

        // A new hash cannot be added when full.
        assert(fuzz_::KnobGroupsBuilder::AddStatus::OutOfCapacity ==
               full.add(err_bt, (u64)capacity + 1, 0));
        assert(full.len() == capacity);

        // Existing hashes still update their groups when full.
        assert_with_trace(fuzz_::KnobGroupsBuilder::AddStatus::Ok ==
                              full.add(err_bt, 1, 255),
                          err_bt);
        assert(full.len() == capacity);

        Slice<fuzz_::KnobGroup> full_groups = full.groups();
        assert(full_groups.len() == capacity);
        for (u32 i = 0; i < capacity; i++) {
            u256 expected = (u256)1 << i;
            if (i == 0) {
                expected |= (u256)1 << 255;
            }
            assert(full_groups.read_unsafe(i).values_bitset == expected);
            assert(full_groups.read_unsafe(i).backtrack_discovery_bitset == 0);
        }
    }
}

static void test_serialize_deserialize(Backtrace *err_bt) {
    alignas(64) u8 mem[4096];
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, sizeof(mem)));
    fuzz_::KnobGroups kg;
    assert_with_trace(fuzz_::KnobGroups::InitStatus::Ok ==
                          fuzz_::KnobGroups::init(err_bt, &alloc, 4, 3, &kg),
                      err_bt);

    fuzz_::KnobGroup const g0a = make_group(0b11, 0b1);
    fuzz_::KnobGroup const g0b = make_group(0b100, 0b10);
    fuzz_::KnobGroup const g1 = make_group(0b10101, 0b1001);
    fuzz_::KnobGroup const g2 = make_group(0b111, 0b11);

    fuzz_::KnobGroup const level0[2] = {g0a, g0b};
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(level0, 2)),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          kg.push(err_bt, make_slice(&g1, 1)),
                      err_bt);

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
    assert(out.m_offset == 2);
    assert(out.len() == 2);
    assert(out.level_capacity() == 3);

    SliceMut<fuzz_::KnobGroup> level;
    assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                          out.get_mut(err_bt, 0, &level),
                      err_bt);
    assert(level.len() == 2);
    assert(groups_equal(level.read_unsafe(0), g0a));
    assert(groups_equal(level.read_unsafe(1), g0b));
    assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                          out.get_mut(err_bt, 1, &level),
                      err_bt);
    assert(level.len() == 1);
    assert(groups_equal(level.read_unsafe(0), g1));
    assert(fuzz_::KnobGroups::GetMutStatus::OutOfBounds ==
           out.get_mut(err_bt, 2, &level));

    // New levels append after deserialized levels.
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          out.push(err_bt, make_slice(&g2, 1)),
                      err_bt);
    assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                          out.get_mut(err_bt, 2, &level),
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
    assert(out.m_offset == 0);
    assert(out.len() == 0);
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
    assert_with_trace(fuzz_::KnobGroups::PushStatus::Ok ==
                          tiny.push(err_bt, make_slice(&g0a, 1)),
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
    // but further pushes fail because all levels are already occupied.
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
        assert(full.len() == 2);
        assert(full.level_capacity() == 2);
        assert(fuzz_::KnobGroups::PushStatus::OutOfLevelCapacity ==
               full.push(err_bt, make_slice(&g2, 1)));
        SliceMut<fuzz_::KnobGroup> full_level;
        assert_with_trace(fuzz_::KnobGroups::GetMutStatus::Ok ==
                              full.get_mut(err_bt, 1, &full_level),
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
            .m_offset = 0,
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
    test_knob_groups_builder(&err_bt);
    test_serialize_deserialize(&err_bt);
    return 0;
}
