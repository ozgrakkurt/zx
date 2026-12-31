import zx;

using namespace zx;

constexpr u64 MEMORY_SIZE = u64{1} << 16;

static void do_test(Backtrace *err_bt, Alloc *alloc) {
    // null output pointers are rejected before any allocation is attempted.
    assert(AllocStatus::Nullptr ==
           alloc->aligned_alloc<u8>(err_bt, 1, 1, nullptr));
    assert(AllocStatus::Nullptr == alloc->alloc<u8>(err_bt, 1, nullptr));

    SliceMut<i32 *> slice;
    assert_with_trace(
        AllocStatus::Ok == alloc->alloc<i32 *>(err_bt, 100, &slice), err_bt);
    assert(slice.len() == 100);

    for (u64 i = 0; i < 100; i++) {
        assert_with_trace(
            AllocStatus::Ok ==
                alloc->create<i32>(err_bt, slice.offset_mut_unsafe(i)),
            err_bt);
        *slice.read_unsafe(i) = (i32)i;
    }

    for (u64 i = 0; i < 100; i++) {
        assert(*slice.read_unsafe(i) == (i32)i);
    }

    SliceMut<u256> zero_len;
    assert_with_trace(
        AllocStatus::Ok == alloc->alloc<u256>(err_bt, 0, &zero_len), err_bt);
    assert(zero_len.len() == 0);

    // not nullptr and also not a valid address
    u8 *const dangling = (u8 *)alignof(u8);

    {
        SliceMut<u8> big = SliceMut<u8>::init_dangling();
        assert(AllocStatus::OutOfMemory ==
               alloc->alloc<u8>(err_bt, MEMORY_SIZE, &big));
        assert(big.ptr() == dangling);
        assert(big.len() == 0);
    }

    alloc->reset();

    {
        SliceMut<u8> big = SliceMut<u8>::init_dangling();
        assert_with_trace(AllocStatus::Ok ==
                              alloc->alloc<u8>(err_bt, MEMORY_SIZE, &big),
                          err_bt);
        assert(big.ptr() != dangling);
        assert(big.len() == MEMORY_SIZE);
    }

    SliceMut<u8> small = SliceMut<u8>::init_dangling();
    assert(AllocStatus::OutOfMemory == alloc->alloc<u8>(err_bt, 1, &small));
    assert(small.ptr() == dangling);
    assert(small.len() == 0);

    SliceMut<u256> zero2 = SliceMut<u256>::init_dangling();
    assert_with_trace(AllocStatus::Ok == alloc->alloc<u256>(err_bt, 0, &zero2),
                      err_bt);
    assert(zero2.ptr() != (u256 *)dangling);
    assert(__builtin_is_aligned(zero2.ptr(), alignof(u256)));
}

static void do_test_nocap(Backtrace *err_bt) {
    Alloc alloc = Alloc::init(SliceMut<u8>::init_dangling());

    SliceMut<u64> slice;
    AllocStatus const status = alloc.alloc<u64>(err_bt, 0, &slice);
    assert_with_trace(AllocStatus::Ok == status, err_bt);

    assert(AllocStatus::OutOfMemory == alloc.alloc<u64>(err_bt, 1, &slice));
    assert(AllocStatus::OutOfMemory == alloc.alloc<u64>(err_bt, 69, &slice));
}

static void do_test_resize(Backtrace *err_bt, SliceMut<u8> mem) {
    constexpr u64 CAP = 256;
    constexpr u64 BUF_LEN = CAP / 2;

    assert(mem.len() >= CAP);
    Alloc alloc = Alloc::init(mem.slice_unsafe(0, CAP));

    SliceMut<u8> nums;
    assert_with_trace(
        AllocStatus::Ok == alloc.alloc<u8>(err_bt, BUF_LEN, &nums), err_bt);

    for (u8 i = 0; i < BUF_LEN; i++) {
        nums.write_unsafe(i, i);
    }

    u64 const resize_offset = alloc.offset();
    assert(resize_offset == nums.len());

    SliceMut<u8> nums2;
    assert_with_trace(
        AllocStatus::Ok == alloc.alloc<u8>(err_bt, BUF_LEN, &nums2), err_bt);

    for (u8 i = 0; i < BUF_LEN; i++) {
        nums2.write_unsafe(i, ~i);
    }

    SliceMut<u8> nums3;
    assert(AllocStatus::OutOfMemory ==
           alloc.alloc<u8>(err_bt, BUF_LEN, &nums3));

    assert_with_trace(
        AllocResizeStatus::Ok == alloc.resize(err_bt, resize_offset), err_bt);

    assert_with_trace(
        AllocStatus::Ok == alloc.alloc<u8>(err_bt, BUF_LEN, &nums3), err_bt);

    for (u8 i = 0; i < BUF_LEN; i++) {
        nums3.write_unsafe(i, 69);
    }

    for (u8 i = 0; i < BUF_LEN; i++) {
        assert(nums.read_unsafe(i) == i);
    }
}

static void do_test_aligned_copy_from(Backtrace *err_bt) {
    alignas(64) u8 mem[256];
    __builtin_memset(mem, 0, sizeof(mem));
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, sizeof(mem)));

    u8 src_buf[32];
    for (u64 i = 0; i < sizeof(src_buf); i++) {
        src_buf[i] = (u8)(i + 7);
    }
    Slice<u8> const src = Slice<u8>::init_unsafe(src_buf, sizeof(src_buf));

    assert(AllocStatus::Nullptr ==
           alloc.aligned_copy_from<u8>(err_bt, 16, src, nullptr));
    assert(AllocStatus::Nullptr == alloc.copy_from<u8>(err_bt, src, nullptr));

    SliceMut<u8> out = SliceMut<u8>::init_dangling();
    assert(AllocStatus::InvalidAlign ==
           alloc.aligned_copy_from<u8>(err_bt, 3, src, &out));
    assert(AllocStatus::InvalidAlign ==
           alloc.aligned_copy_from<u8>(err_bt, 256, src, &out));

    u32 const src32_buf[2] = {0x12345678, 0xabcdef01};
    Slice<u32> const src32 = Slice<u32>::init_unsafe(src32_buf, 2);
    SliceMut<u32> out32 = SliceMut<u32>::init_dangling();
    assert(AllocStatus::InvalidAlign ==
           alloc.aligned_copy_from<u32>(err_bt, 1, src32, &out32));

    // Aligned copy succeeds and honors the requested alignment.
    assert_with_trace(AllocStatus::Ok ==
                          alloc.aligned_copy_from<u8>(err_bt, 64, src, &out),
                      err_bt);
    assert(out.len() == src.len());
    assert(__builtin_is_aligned(out.ptr(), 64));
    assert(out.as_const().memcmp_unsafe(src) == 0);

    // copy_from uses the natural alignment of T.
    assert_with_trace(
        AllocStatus::Ok == alloc.copy_from<u32>(err_bt, src32, &out32), err_bt);
    assert(out32.len() == 2);
    assert(__builtin_is_aligned(out32.ptr(), alignof(u32)));
    assert(out32.read_unsafe(0) == 0x12345678);
    assert(out32.read_unsafe(1) == 0xabcdef01);

    // Out of memory.
    {
        alignas(16) u8 small_mem[16];
        Alloc small = Alloc::init(
            SliceMut<u8>::init_unsafe(small_mem, sizeof(small_mem)));
        SliceMut<u8> small_out = SliceMut<u8>::init_dangling();
        assert(AllocStatus::OutOfMemory ==
               small.aligned_copy_from<u8>(err_bt, 16, src, &small_out));
        assert(small.offset() == 0);
    }

    // Overlapping source and destination is rejected.
    {
        alignas(64) u8 overlap_mem[256];
        __builtin_memset(overlap_mem, 0, sizeof(overlap_mem));
        Alloc overlap_alloc = Alloc::init(
            SliceMut<u8>::init_unsafe(overlap_mem, sizeof(overlap_mem)));
        Slice<u8> const overlapping_src =
            Slice<u8>::init_unsafe(&overlap_mem[8], 16);
        SliceMut<u8> overlap_out = SliceMut<u8>::init_dangling();
        assert(AllocStatus::Overlapping ==
               overlap_alloc.aligned_copy_from<u8>(err_bt, 16, overlapping_src,
                                                   &overlap_out));
        assert(overlap_alloc.offset() == 0);
    }
    {
        alignas(64) u8 overlap_mem[256];
        __builtin_memset(overlap_mem, 0, sizeof(overlap_mem));
        Alloc overlap_alloc = Alloc::init(
            SliceMut<u8>::init_unsafe(overlap_mem, sizeof(overlap_mem)));
        Slice<u8> const overlapping_src =
            Slice<u8>::init_unsafe(&overlap_mem[0], 16);
        SliceMut<u8> overlap_out = SliceMut<u8>::init_dangling();
        assert(
            AllocStatus::Overlapping ==
            overlap_alloc.copy_from<u8>(err_bt, overlapping_src, &overlap_out));
        assert(overlap_alloc.offset() == 0);
    }
}

int main() {
    Backtrace err_bt = Backtrace::init();

    u8 *mem = nullptr;
    assert_with_trace(page_alloc::AllocStatus::Ok ==
                          page_alloc::alloc_4kb(&err_bt, MEMORY_SIZE, &mem),
                      &err_bt);

    SliceMut<u8> slice = SliceMut<u8>::init_unsafe(mem, MEMORY_SIZE);

    do_test_nocap(&err_bt);

    Alloc alloc = Alloc::init(slice);
    do_test(&err_bt, &alloc);

    do_test_resize(&err_bt, slice);
    do_test_aligned_copy_from(&err_bt);

    assert_with_trace(page_alloc::FreeStatus::Ok ==
                          page_alloc::free(&err_bt, mem, MEMORY_SIZE),
                      &err_bt);

    return 0;
}
