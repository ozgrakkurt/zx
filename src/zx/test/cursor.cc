import zx;

using namespace zx;

void test_empty(Backtrace *err_bt) {
    Cursor empty = Cursor::init(Slice<u8>::init_dangling());

    u8 val8 = 69;
    i32 val32 = -1131;

    assert(empty.is_finished());

    assert(Cursor::Status::OutOfBounds == empty.read<u8>(err_bt, &val8));
    assert(Cursor::Status::OutOfBounds == empty.read<i32>(err_bt, &val32));

    assert(empty.is_finished());
}

void test_empty_write(Backtrace *err_bt) {
    WriteCursor empty = WriteCursor::init(SliceMut<u8>::init_dangling());

    assert(WriteCursor::Status::OutOfBounds == empty.write<u8>(err_bt, 69));
    assert(WriteCursor::Status::OutOfBounds == empty.write<i32>(err_bt, 69));
}

void test_write_cursor(Backtrace *err_bt) {
    u8 buf[100];
    SliceMut<u8> mut_slice = SliceMut<u8>::init_unsafe(buf, 100);
    WriteCursor wc = WriteCursor::init(mut_slice);

    assert(wc.offset() == 0);
    assert(wc.buf().len() == 100);
    assert(!wc.is_finished());
    assert(wc.written().len() == 0);

    // write
    u32 const v1 = 0x12345678;
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, v1), err_bt);
    assert(wc.offset() == 4);

    i32 const v2 = -42;
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, v2), err_bt);
    assert(wc.offset() == 8);

    u16 const v3 = 0xabcd;
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, v3), err_bt);
    assert(wc.offset() == 10);

    // written
    assert(wc.written().len() == 10);

    // OutOfBounds
    for (u8 i = 0; i < 90; i++) {
        assert_with_trace(WriteCursor::Status::Ok == wc.write<u8>(err_bt, i),
                          err_bt);
    }
    assert(wc.offset() == 100);
    assert(wc.is_finished());
    assert(WriteCursor::Status::OutOfBounds == wc.write(err_bt, (u8)0));

    // IntegerOverflow
    WriteCursor wc2 = WriteCursor::init(mut_slice);
    wc2.m_offset = ~u64{0} - 2;
    assert(WriteCursor::Status::IntegerOverflow == wc2.write(err_bt, u32{0}));
}

void test_cursor(Backtrace *err_bt) {
    u8 buf[100];
    SliceMut<u8> mut_slice = SliceMut<u8>::init_unsafe(buf, 100);
    WriteCursor wc = WriteCursor::init(mut_slice);

    // Prepare a known byte sequence
    assert_with_trace(WriteCursor::Status::Ok ==
                          wc.write(err_bt, u32{0x12345678}),
                      err_bt); // 4 bytes
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, i32{-42}),
                      err_bt); // 4 bytes
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, u16{0xabcd}),
                      err_bt); // 2 bytes
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, u8{0x55}),
                      err_bt); // 1 byte
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, u8{0x80}),
                      err_bt);
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, u8{0x01}),
                      err_bt); // uleb128 128 (2 bytes)
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, u8{0x7f}),
                      err_bt); // sleb128 -1 (1 byte)
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, u8{0xAC}),
                      err_bt);
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, u8{0x02}),
                      err_bt); // uleb128 300 (2 bytes)
    assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, u8{0x7e}),
                      err_bt); // sleb128 -2 (1 byte)
    for (u8 i = 0; i < 10; i++) {
        assert_with_trace(WriteCursor::Status::Ok == wc.write(err_bt, u8{0xaa}),
                          err_bt);
    }

    Slice<u8> written = wc.written();
    Cursor cur = Cursor::init(written);

    assert(cur.offset() == 0);
    assert(cur.buf().len() == written.len());
    assert(!cur.is_finished());

    // read
    u32 v1 = 0;
    assert_with_trace(Cursor::Status::Ok == cur.read<u32>(err_bt, &v1), err_bt);
    assert(v1 == 0x12345678);
    assert(cur.offset() == 4);

    i32 v2 = 0;
    assert_with_trace(Cursor::Status::Ok == cur.read<i32>(err_bt, &v2), err_bt);
    assert(v2 == -42);
    assert(cur.offset() == 8);

    u16 v3 = 0;
    assert_with_trace(Cursor::Status::Ok == cur.read<u16>(err_bt, &v3), err_bt);
    assert(v3 == 0xabcd);
    assert(cur.offset() == 10);

    u8 v4 = 0;
    assert_with_trace(Cursor::Status::Ok == cur.read<u8>(err_bt, &v4), err_bt);
    assert(v4 == 0x55);
    assert(cur.offset() == 11);

    // read_uleb128
    u64 v5 = 0;
    assert_with_trace(elf_debug_line::Status::Ok ==
                          elf_debug_line::read_uleb128(err_bt, &cur, &v5),
                      err_bt);
    assert(v5 == 128);
    assert(cur.offset() == 13);

    // read_sleb128
    i64 v6 = 0;
    assert_with_trace(elf_debug_line::Status::Ok ==
                          elf_debug_line::read_sleb128(err_bt, &cur, &v6),
                      err_bt);
    assert(v6 == -1);
    assert(cur.offset() == 14);

    // read_uleb128
    u64 v7 = 0;
    assert_with_trace(elf_debug_line::Status::Ok ==
                          elf_debug_line::read_uleb128(err_bt, &cur, &v7),
                      err_bt);
    assert(v7 == 300);
    assert(cur.offset() == 16);

    // read_sleb128
    i64 v8 = 0;
    assert_with_trace(elf_debug_line::Status::Ok ==
                          elf_debug_line::read_sleb128(err_bt, &cur, &v8),
                      err_bt);
    assert(v8 == -2);
    assert(cur.offset() == 17);

    // Nullptr
    assert(Cursor::Status::Nullptr == cur.read<u32>(err_bt, nullptr));

    // skip
    assert_with_trace(Cursor::Status::Ok == cur.skip(err_bt, 5), err_bt);
    assert(cur.offset() == 22);

    // OutOfBounds on skip leaves the cursor unchanged.
    assert(Cursor::Status::OutOfBounds == cur.skip(err_bt, 100));
    assert(cur.offset() == 22);

    // OutOfBounds on read
    u64 dummy;
    assert(Cursor::Status::OutOfBounds == cur.read(err_bt, &dummy));

    // IntegerOverflow on read.
    Cursor cur_read_overflow = Cursor::init(written);
    cur_read_overflow.m_offset = ~u64{0} - 2;
    u32 dummy32 = 0;
    assert(Cursor::Status::IntegerOverflow ==
           cur_read_overflow.read(err_bt, &dummy32));
    assert(cur_read_overflow.offset() == ~u64{0} - 2);

    // seek
    assert_with_trace(Cursor::Status::Ok == cur.seek(err_bt, 10), err_bt);
    assert(cur.offset() == 10);
    assert(Cursor::Status::OutOfBounds == cur.seek(err_bt, 100));

    // IntegerOverflow on skip
    Cursor cur2 = Cursor::init(written);
    cur2.m_offset = ~u64{0} - 2;
    assert(Cursor::Status::IntegerOverflow == cur2.skip(err_bt, 10));

    // is_finished
    Cursor cur3 = Cursor::init(written);
    assert_with_trace(Cursor::Status::Ok == cur3.seek(err_bt, written.len()),
                      err_bt);
    assert(cur3.is_finished());
}

static void test_read_buf(Backtrace *err_bt) {
    u8 buf[16];
    for (u64 i = 0; i < sizeof(buf); i++) {
        buf[i] = (u8)i;
    }
    Cursor cur = Cursor::init(Slice<u8>::init_unsafe(buf, sizeof(buf)));

    assert(Cursor::Status::Nullptr == cur.read_buf(err_bt, 4, nullptr));
    assert(cur.offset() == 0);

    Slice<u8> out = Slice<u8>::init_dangling();
    assert_with_trace(Cursor::Status::Ok == cur.read_buf(err_bt, 4, &out),
                      err_bt);
    assert(out.len() == 4);
    assert(out.ptr() == buf);
    assert(out.read_unsafe(0) == 0);
    assert(out.read_unsafe(3) == 3);
    assert(cur.offset() == 4);

    // Zero length read succeeds without advancing.
    assert_with_trace(Cursor::Status::Ok == cur.read_buf(err_bt, 0, &out),
                      err_bt);
    assert(out.len() == 0);
    assert(cur.offset() == 4);

    // Out of bounds leaves the cursor unchanged.
    assert(Cursor::Status::OutOfBounds == cur.read_buf(err_bt, 13, &out));
    assert(cur.offset() == 4);

    // Reading up to the exact end works.
    assert_with_trace(Cursor::Status::Ok == cur.read_buf(err_bt, 12, &out),
                      err_bt);
    assert(out.len() == 12);
    assert(out.ptr() == &buf[4]);
    assert(cur.is_finished());

    // Integer overflow.
    Cursor overflow = Cursor::init(Slice<u8>::init_unsafe(buf, sizeof(buf)));
    overflow.m_offset = ~u64{0} - 2;
    assert(Cursor::Status::IntegerOverflow ==
           overflow.read_buf(err_bt, 4, &out));
    assert(overflow.offset() == ~u64{0} - 2);
}

static void test_read_buf_into(Backtrace *err_bt) {
    u8 buf[16];
    for (u64 i = 0; i < sizeof(buf); i++) {
        buf[i] = (u8)(i + 1);
    }
    Cursor cur = Cursor::init(Slice<u8>::init_unsafe(buf, sizeof(buf)));

    // Overlapping destination is rejected and does not advance.
    SliceMut<u8> overlapping = SliceMut<u8>::init_unsafe(&buf[2], 4);
    assert(Cursor::Status::Overlapping ==
           cur.read_buf_into(err_bt, overlapping));
    assert(cur.offset() == 0);
    assert(buf[2] == 3);

    u8 dst[4] = {0, 0, 0, 0};
    SliceMut<u8> dst_slice = SliceMut<u8>::init_unsafe(dst, sizeof(dst));
    assert_with_trace(
        Cursor::Status::Ok == cur.read_buf_into(err_bt, dst_slice), err_bt);
    assert(cur.offset() == 4);
    for (u64 i = 0; i < sizeof(dst); i++) {
        assert(dst[i] == (u8)(i + 1));
    }

    // Zero length destination succeeds without advancing.
    assert_with_trace(
        Cursor::Status::Ok ==
            cur.read_buf_into(err_bt, SliceMut<u8>::init_dangling()),
        err_bt);
    assert(cur.offset() == 4);

    // Out of bounds leaves the cursor unchanged.
    assert(Cursor::Status::OutOfBounds ==
           cur.read_buf_into(err_bt, SliceMut<u8>::init_unsafe(buf, 13)));
    assert(cur.offset() == 4);

    Cursor overflow = Cursor::init(Slice<u8>::init_unsafe(buf, sizeof(buf)));
    overflow.m_offset = ~u64{0} - 2;
    assert(Cursor::Status::IntegerOverflow ==
           overflow.read_buf_into(err_bt, dst_slice));
}

static void test_write_buf_and_seek(Backtrace *err_bt) {
    u8 buf[16];
    __builtin_memset(buf, 0, sizeof(buf));
    WriteCursor wc =
        WriteCursor::init(SliceMut<u8>::init_unsafe(buf, sizeof(buf)));

    u8 const src[] = {1, 2, 3, 4};
    assert_with_trace(
        WriteCursor::Status::Ok ==
            wc.write_buf(err_bt, Slice<u8>::init_unsafe(src, sizeof(src))),
        err_bt);
    assert(wc.offset() == 4);
    assert(buf[0] == 1);
    assert(buf[3] == 4);

    // Zero length write succeeds without advancing.
    assert_with_trace(WriteCursor::Status::Ok ==
                          wc.write_buf(err_bt, Slice<u8>::init_dangling()),
                      err_bt);
    assert(wc.offset() == 4);

    // Overlapping source is rejected without changing output or offset.
    u8 const before = buf[0];
    assert(WriteCursor::Status::Overlapping ==
           wc.write_buf(err_bt, Slice<u8>::init_unsafe(buf, 4)));
    assert(wc.offset() == 4);
    assert(buf[0] == before);

    // Out of bounds leaves offset unchanged.
    u8 const big[13] = {};
    assert(WriteCursor::Status::OutOfBounds ==
           wc.write_buf(err_bt, Slice<u8>::init_unsafe(big, sizeof(big))));
    assert(wc.offset() == 4);

    // Integer overflow.
    WriteCursor overflow =
        WriteCursor::init(SliceMut<u8>::init_unsafe(buf, sizeof(buf)));
    overflow.m_offset = ~u64{0} - 2;
    assert(
        WriteCursor::Status::IntegerOverflow ==
        overflow.write_buf(err_bt, Slice<u8>::init_unsafe(src, sizeof(src))));

    // seek within bounds, to end, and out of bounds.
    assert_with_trace(WriteCursor::Status::Ok == wc.seek(err_bt, 8), err_bt);
    assert(wc.offset() == 8);
    assert(!wc.is_finished());
    assert_with_trace(
        WriteCursor::Status::Ok ==
            wc.write_buf(err_bt, Slice<u8>::init_unsafe(src, sizeof(src))),
        err_bt);
    assert(buf[8] == 1);
    assert(buf[11] == 4);
    assert(wc.offset() == 12);

    assert(WriteCursor::Status::Ok == wc.seek(err_bt, 16));
    assert(wc.is_finished());
    assert(WriteCursor::Status::OutOfBounds == wc.seek(err_bt, 17));
    assert(wc.offset() == 16);
}

int main() {
    Backtrace err_bt = Backtrace::init();

    test_write_cursor(&err_bt);
    test_cursor(&err_bt);
    test_empty(&err_bt);
    test_empty_write(&err_bt);
    test_read_buf(&err_bt);
    test_read_buf_into(&err_bt);
    test_write_buf_and_seek(&err_bt);
    return 0;
}
