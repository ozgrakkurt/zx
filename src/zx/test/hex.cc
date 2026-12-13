import zx;

using namespace zx;

namespace {

constexpr u64 MAX_LEN = 200;
constexpr u64 MAX_SLACK = 64;
constexpr u8 POISON = 0xaa;

void reference_encode(Slice<u8> in, SliceMut<u8> out) {
    u8 const *digits = (u8 const *)"0123456789abcdef";
    for (u64 i = 0; i < in.len(); i++) {
        u8 const byte = in.ptr()[i];
        out.ptr()[mul_unsafe_u64(i, 2)] = digits[byte >> 4];
        out.ptr()[add_unsafe_u64(mul_unsafe_u64(i, 2), 1)] = digits[byte & 0xf];
    }
}

bool is_all(Slice<u8> slice, u8 value) {
    for (u64 i = 0; i < slice.len(); i++) {
        if (slice.ptr()[i] != value) {
            return false;
        }
    }
    return true;
}

// Encodes len bytes at offset and checks the encoded bytes, the untouched bytes
// on both sides, the advanced offset and the exact-capacity rejection.
void testcase(Backtrace *err_bt, Xoshiro256 *rand, u64 len, u64 offset) {
    u8 in_buf[MAX_LEN];
    SliceMut<u8> in_mut = SliceMut<u8>::init_unsafe(in_buf, MAX_LEN);
    rand->fill(in_mut.slice_unsafe(0, len));
    Slice<u8> const in = in_mut.slice_unsafe(0, len).as_const();

    u64 const encoded_len = mul_unsafe_u64(len, 2);
    u64 const out_len = add_unsafe_u64(offset, encoded_len);

    u8 out_buf[MAX_LEN * 2 + MAX_SLACK];
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));
    out.memset(POISON);

    u64 advanced = offset;
    assert_with_trace(hex::EncodeStatus::Ok ==
                          hex::encode(err_bt, in, out, &advanced),
                      err_bt);
    assert(advanced == out_len);

    u8 ref_buf[MAX_LEN * 2];
    SliceMut<u8> ref = SliceMut<u8>::init_unsafe(ref_buf, sizeof(ref_buf));
    reference_encode(in, ref);

    assert(is_all(out.slice_unsafe(0, offset).as_const(), POISON));
    assert(out.slice_unsafe(offset, encoded_len)
               .as_const()
               .memcmp_unsafe(ref.slice_unsafe(0, encoded_len).as_const()) ==
           0);
    assert(
        is_all(out.slice_unsafe(out_len, sizeof(out_buf) - out_len).as_const(),
               POISON));

    // A buffer that is one byte too small has to be rejected without moving the
    // offset.
    if (out_len > 0) {
        SliceMut<u8> tight =
            SliceMut<u8>::init_unsafe(out_buf, sub_unsafe_u64(out_len, 1));
        u64 rejected = offset;
        assert(hex::EncodeStatus::OutOfCapacity ==
               hex::encode(err_bt, in, tight, &rejected));
        assert(rejected == offset);
    }
}

void test_lengths(Backtrace *err_bt) {
    Xoshiro256 rand = Xoshiro256::init(0x68657831);

    constexpr u64 OFFSETS[] = {0, 1, 7, 31, 32, 33, 63};
    for (u64 len = 0; len <= MAX_LEN; len++) {
        for (u64 o = 0; o < sizeof(OFFSETS) / sizeof(OFFSETS[0]); o++) {
            testcase(err_bt, &rand, len, OFFSETS[o]);
        }
    }
}

void test_chained(Backtrace *err_bt) {
    Xoshiro256 rand = Xoshiro256::init(0x68657832);

    u8 in_buf[64];
    SliceMut<u8> in_mut = SliceMut<u8>::init_unsafe(in_buf, sizeof(in_buf));
    rand.fill(in_mut);
    Slice<u8> const in = in_mut.as_const();

    u8 ref_buf[64 * 2];
    SliceMut<u8> ref = SliceMut<u8>::init_unsafe(ref_buf, sizeof(ref_buf));
    reference_encode(in, ref);

    u8 out_buf[64 * 2 + 32 * 2];
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));

    // Three encodes of different lengths must concatenate.
    constexpr u64 LENS[] = {64, 3, 17};
    u64 offset = 0;
    for (u64 i = 0; i < sizeof(LENS) / sizeof(LENS[0]); i++) {
        Slice<u8> const part = in.slice_unsafe(0, LENS[i]);
        assert_with_trace(hex::EncodeStatus::Ok ==
                              hex::encode(err_bt, part, out, &offset),
                          err_bt);
    }
    assert(offset ==
           mul_unsafe_u64(add_unsafe_u64(64, add_unsafe_u64(3, 17)), 2));

    // The first encode is the full reference; the other two each start at the
    // beginning of the input again.
    assert(out.slice_unsafe(0, 128).as_const().memcmp_unsafe(
               ref.slice_unsafe(0, 128).as_const()) == 0);
    assert(out.slice_unsafe(128, 6).as_const().memcmp_unsafe(
               ref.slice_unsafe(0, 6).as_const()) == 0);
    assert(out.slice_unsafe(134, 34).as_const().memcmp_unsafe(
               ref.slice_unsafe(0, 34).as_const()) == 0);
}

void test_errors(Backtrace *err_bt) {
    u8 in_buf[32];
    u8 out_buf[64];
    Slice<u8> in = Slice<u8>::init_unsafe(in_buf, sizeof(in_buf));
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));

    assert(hex::EncodeStatus::Nullptr == hex::encode(err_bt, in, out, nullptr));

    // The output offset is added to twice the input length, which overflows.
    u64 huge_offset = U64_MAX;
    assert(hex::EncodeStatus::IntegerOverflow ==
           hex::encode(err_bt, in.slice_unsafe(0, 1), out, &huge_offset));
    assert(huge_offset == U64_MAX);

    // Overlapping input and output are rejected even when the encoded range
    // would not actually alias.
    Slice<u8> overlapping_in = Slice<u8>::init_unsafe(&out_buf[8], 16);
    u64 overlapping_offset = 0;
    assert(hex::EncodeStatus::Overlapping ==
           hex::encode(err_bt, overlapping_in, out, &overlapping_offset));
    assert(overlapping_offset == 0);

    // Empty input succeeds without touching the output or the offset.
    Slice<u8> empty = Slice<u8>::init_unsafe(in_buf, 0);
    out.memset(POISON);
    u64 empty_offset = 5;
    assert_with_trace(hex::EncodeStatus::Ok ==
                          hex::encode(err_bt, empty, out, &empty_offset),
                      err_bt);
    assert(empty_offset == 5);
    assert(is_all(out.as_const(), POISON));
}

bool is_hex_digit(u8 byte) {
    return (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f') ||
           (byte >= 'A' && byte <= 'F');
}

void reference_encode_upper(Slice<u8> in, SliceMut<u8> out) {
    u8 const *digits = (u8 const *)"0123456789ABCDEF";
    for (u64 i = 0; i < in.len(); i++) {
        u8 const byte = in.ptr()[i];
        out.ptr()[mul_unsafe_u64(i, 2)] = digits[byte >> 4];
        out.ptr()[add_unsafe_u64(mul_unsafe_u64(i, 2), 1)] = digits[byte & 0xf];
    }
}

// Encodes len bytes, decodes the text back at `offset` and checks both the
// decoded bytes and the untouched regions around them.
void test_decode_roundtrip(Backtrace *err_bt, Xoshiro256 *rand, u64 len,
                           u64 offset) {
    u8 in_buf[MAX_LEN];
    SliceMut<u8> in_mut = SliceMut<u8>::init_unsafe(in_buf, MAX_LEN);
    rand->fill(in_mut.slice_unsafe(0, len));
    Slice<u8> const in = in_mut.slice_unsafe(0, len).as_const();

    u8 text_buf[MAX_LEN * 2];
    SliceMut<u8> text = SliceMut<u8>::init_unsafe(text_buf, sizeof(text_buf));
    u64 text_len = 0;
    assert_with_trace(hex::EncodeStatus::Ok ==
                          hex::encode(err_bt, in, text, &text_len),
                      err_bt);
    assert(text_len == mul_unsafe_u64(len, 2));

    u8 out_buf[MAX_LEN + MAX_SLACK];
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));
    out.memset(POISON);

    u64 advanced = offset;
    assert_with_trace(hex::DecodeStatus::Ok ==
                          hex::decode(err_bt,
                                      text.slice_unsafe(0, text_len).as_const(),
                                      out, &advanced),
                      err_bt);
    assert(advanced == add_unsafe_u64(offset, len));

    assert(is_all(out.slice_unsafe(0, offset).as_const(), POISON));
    assert(out.slice_unsafe(offset, len).as_const().memcmp_unsafe(in) == 0);
    assert(is_all(out.slice_unsafe(add_unsafe_u64(offset, len),
                                   sub_unsafe_u64(sizeof(out_buf),
                                                  add_unsafe_u64(offset, len)))
                      .as_const(),
                  POISON));

    // One byte short is not enough.
    if (len > 0) {
        SliceMut<u8> tight = SliceMut<u8>::init_unsafe(
            out_buf, sub_unsafe_u64(add_unsafe_u64(offset, len), 1));
        u64 rejected = offset;
        assert(hex::DecodeStatus::OutOfCapacity ==
               hex::decode(err_bt, text.slice_unsafe(0, text_len).as_const(),
                           tight, &rejected));
        assert(rejected == offset);
    }
}

void test_decode(Backtrace *err_bt) {
    Xoshiro256 rand = Xoshiro256::init(0x68657833);

    constexpr u64 OFFSETS[] = {0, 1, 7, 31, 32, 63};
    for (u64 len = 0; len <= MAX_LEN; len++) {
        for (u64 o = 0; o < sizeof(OFFSETS) / sizeof(OFFSETS[0]); o++) {
            test_decode_roundtrip(err_bt, &rand, len, OFFSETS[o]);
        }
    }
}

void test_decode_uppercase(Backtrace *err_bt) {
    Xoshiro256 rand = Xoshiro256::init(0x68657834);

    u8 in_buf[64];
    SliceMut<u8> in_mut = SliceMut<u8>::init_unsafe(in_buf, sizeof(in_buf));
    rand.fill(in_mut);
    Slice<u8> const in = in_mut.as_const();

    u8 text_buf[64 * 2];
    SliceMut<u8> text = SliceMut<u8>::init_unsafe(text_buf, sizeof(text_buf));
    reference_encode_upper(in, text);

    u8 out_buf[64];
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));
    u64 offset = 0;
    assert_with_trace(hex::DecodeStatus::Ok ==
                          hex::decode(err_bt, text.as_const(), out, &offset),
                      err_bt);
    assert(offset == 64);
    assert(out.as_const().memcmp_unsafe(in) == 0);
}

// Every byte value in the first position: only the twenty-two hex digits may be
// accepted, the rest has to be InvalidInput.
void test_decode_all_bytes(Backtrace *err_bt) {
    for (u64 byte = 0; byte < 256; byte++) {
        u8 text_buf[2] = {(u8)byte, (u8)'0'};
        u8 out_buf[1];

        SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));
        u64 offset = 0;
        hex::DecodeStatus const status = hex::decode(
            err_bt, Slice<u8>::init_unsafe(text_buf, sizeof(text_buf)), out,
            &offset);

        if (is_hex_digit((u8)byte)) {
            assert(status == hex::DecodeStatus::Ok);
            assert(offset == 1);
        } else {
            assert(status == hex::DecodeStatus::InvalidInput);
        }
    }
}

void test_decode_invalid(Backtrace *err_bt) {
    u8 out_buf[128];
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));

    // Invalid character in the tail (< 64 bytes) and in a later block.
    u8 const bad_tail[] = {'0', '0', 'g', '0'};
    u8 const bad_loop[] = {
        '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
        '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
        '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
        '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
        '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
        '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
        '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
        '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
        '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
        '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
        '0', '0', '0', '0', '0', '0', '0', '0', ' ', '0'};

    u64 offset = 0;
    assert(hex::DecodeStatus::InvalidInput ==
           hex::decode(err_bt,
                       Slice<u8>::init_unsafe(bad_tail, sizeof(bad_tail)), out,
                       &offset));

    offset = 0;
    assert(hex::DecodeStatus::InvalidInput ==
           hex::decode(err_bt,
                       Slice<u8>::init_unsafe(bad_loop, sizeof(bad_loop)), out,
                       &offset));

    // Odd length is reported separately and leaves the output untouched.
    u8 const odd[] = {'0', '0', '0'};
    out.memset(POISON);
    offset = 0;
    assert(hex::DecodeStatus::OddLength ==
           hex::decode(err_bt, Slice<u8>::init_unsafe(odd, sizeof(odd)), out,
                       &offset));
    assert(offset == 0);
    assert(is_all(out.as_const(), POISON));
}

void test_decode_errors(Backtrace *err_bt) {
    u8 const text[] = {'0', '1', 'a', 'b'};
    Slice<u8> in = Slice<u8>::init_unsafe(text, sizeof(text));

    u8 out_buf[8];
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));

    assert(hex::DecodeStatus::Nullptr == hex::decode(err_bt, in, out, nullptr));

    u64 huge_offset = U64_MAX;
    assert(hex::DecodeStatus::IntegerOverflow ==
           hex::decode(err_bt, Slice<u8>::init_unsafe(text, 2), out,
                       &huge_offset));
    assert(huge_offset == U64_MAX);

    Slice<u8> overlapping_in = Slice<u8>::init_unsafe(&out_buf[2], 4);
    u64 overlapping_offset = 0;
    assert(hex::DecodeStatus::Overlapping ==
           hex::decode(err_bt, overlapping_in, out, &overlapping_offset));
    assert(overlapping_offset == 0);

    out.memset(POISON);
    u64 empty_offset = 3;
    assert_with_trace(hex::DecodeStatus::Ok ==
                          hex::decode(err_bt, Slice<u8>::init_unsafe(text, 0),
                                      out, &empty_offset),
                      err_bt);
    assert(empty_offset == 3);
    assert(is_all(out.as_const(), POISON));
}

void test_decode_chained(Backtrace *err_bt) {
    u8 const text[] = {'0', '1', '2', '3', 'f', 'f', 'a', '0'};
    Slice<u8> in = Slice<u8>::init_unsafe(text, sizeof(text));

    u8 out_buf[4];
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));

    u64 offset = 0;
    assert_with_trace(
        hex::DecodeStatus::Ok ==
            hex::decode(err_bt, in.slice_unsafe(0, 2), out, &offset),
        err_bt);
    assert(offset == 1);
    assert(out_buf[0] == 0x01);

    assert_with_trace(
        hex::DecodeStatus::Ok ==
            hex::decode(err_bt, in.slice_unsafe(4, 4), out, &offset),
        err_bt);
    assert(offset == 3);
    assert(out_buf[1] == 0xff);
    assert(out_buf[2] == 0xa0);
}

// The vector path only runs for 32 characters or more, so the sentinel and
// range checks inside it need bad bytes placed there, including the ones whose
// low nibble aliases a hex digit ('Q'/'q' alias 'a'/'A', ' ' aliases '0').
void test_decode_simd_invalid(Backtrace *err_bt) {
    constexpr u8 BAD[] = {'g', 'G', 'Q',  'q',  ' ',  '`',
                          '@', ':', 0x00, 0x7f, 0x80, 0xff};
    constexpr u64 N_BAD = sizeof(BAD) / sizeof(BAD[0]);
    constexpr u64 TEXT = 64;

    u8 text_buf[TEXT];
    SliceMut<u8> text = SliceMut<u8>::init_unsafe(text_buf, sizeof(text_buf));

    u8 out_buf[TEXT / 2];
    SliceMut<u8> out = SliceMut<u8>::init_unsafe(out_buf, sizeof(out_buf));

    for (u64 b = 0; b < N_BAD; b++) {
        for (u64 pos = 0; pos < TEXT; pos++) {
            text.memset('a');
            text_buf[pos] = BAD[b];

            u64 offset = 0;
            assert(hex::DecodeStatus::InvalidInput ==
                   hex::decode(err_bt, text.as_const(), out, &offset));
        }
    }

    // The same buffer with only valid characters still decodes.
    text.memset('a');
    u64 offset = 0;
    assert_with_trace(hex::DecodeStatus::Ok ==
                          hex::decode(err_bt, text.as_const(), out, &offset),
                      err_bt);
    assert(offset == TEXT / 2);
}

} // namespace

int main(void) {
    Backtrace err_bt = Backtrace::init();

    test_lengths(&err_bt);
    test_chained(&err_bt);
    test_errors(&err_bt);

    test_decode(&err_bt);
    test_decode_uppercase(&err_bt);
    test_decode_all_bytes(&err_bt);
    test_decode_invalid(&err_bt);
    test_decode_simd_invalid(&err_bt);
    test_decode_errors(&err_bt);
    test_decode_chained(&err_bt);

    return 0;
}
