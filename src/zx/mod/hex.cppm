export module zx:hex;
import :vec;
import :arith;
import :def;
import :slice;
import :backtrace;

export namespace zx {

namespace hex {

enum class [[nodiscard]] EncodeStatus : u8_c {
    Ok = 0,
    Nullptr,
    OutOfCapacity,
    IntegerOverflow,
    Overlapping,
};

inline EncodeStatus encode(Backtrace *_Nullable err_bt, Slice<u8> input,
                           SliceMut<u8> output, u64 *offset) {
    if (offset == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return EncodeStatus::Nullptr;
    }

    if (input.is_overlapping(output.as_const())) [[unlikely]] {
        Backtrace::collect(err_bt);
        return EncodeStatus::Overlapping;
    }

    u64 const initial_offset = *offset;

    u64 const count = input.len();
    bool overflow = false;
    // We will write 2 * input.len() to output since we are encoding hex, duh.
    u64 const end_offs =
        add_u64(initial_offset, mul_u64(count, 2, &overflow), &overflow);
    if (overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return EncodeStatus::IntegerOverflow;
    }

    if (end_offs > output.len()) [[unlikely]] {
        Backtrace::collect(err_bt);
        return EncodeStatus::OutOfCapacity;
    }
    *offset = end_offs;

    u8 const *in = input.ptr();
    u8 *out = &output.ptr()[initial_offset];

    // The 16 ASCII digits replicated to 32 bytes. vpermb indexes with the low
    // five bits of each byte and ignores the rest, so the repeated half also
    // absorbs the bit a word shift drags in from the neighbouring byte.
    v256_u8 const lut = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a',
                         'b', 'c', 'd', 'e', 'f', '0', '1', '2', '3', '4', '5',
                         '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};

    // vpermt2b reads two 32-byte tables and picks one byte per output lane;
    // index bit 5 selects the table. Table 1 is the high-nibble digits, table 2
    // the low-nibble digits, so a single instruction interleaves both halves of
    // the output *and* places them in the order a 128-bit-lane-local unpack
    // cannot produce. That matters because on this core every byte shuffle,
    // permute and shift competes for one port that issues one 512-bit (or two
    // 256-bit) operation per cycle; an unpack-based encoder needs two unpacks
    // plus two lane-fix shuffles per 32 input bytes where these two permutes
    // suffice.
    v256_u8 const idx_lo = {0,  32, 1,  33, 2,  34, 3,  35, 4,  36, 5,
                            37, 6,  38, 7,  39, 8,  40, 9,  41, 10, 42,
                            11, 43, 12, 44, 13, 45, 14, 46, 15, 47};
    v256_u8 const idx_hi = {16, 48, 17, 49, 18, 50, 19, 51, 20, 52, 21,
                            53, 22, 54, 23, 55, 24, 56, 25, 57, 26, 58,
                            27, 59, 28, 60, 29, 61, 30, 62, 31, 63};

    u8 const *in_ptr = in;
    u8 *out_ptr = out;

    u64 const rem = count % 32;
    if (rem > 0) {
        u32_c const load_mask = (u32_c)__builtin_ia32_bzhi_di(U64_MAX, rem);

        u64 const out_len = mul_unsafe_u64(rem, 2);

        u32_c const store0 = (u32_c)__builtin_ia32_bzhi_di(U64_MAX, out_len);
        u32_c const store1 = (u32_c)__builtin_ia32_bzhi_di(
            U64_MAX, saturating_sub_u64(out_len, 32));

        __asm__ volatile("vmovdqu8 (%[input]), %%ymm1 %{%[load_mask]%}%{z%}\n\t"
                         "vpsrlw $4, %%ymm1, %%ymm2\n\t"
                         "vmovdqa %%ymm2, %%ymm4\n\t"
                         "vpermt2b %%ymm1, %[idx_lo], %%ymm4\n\t"
                         "vpermt2b %%ymm1, %[idx_hi], %%ymm2\n\t"
                         "vpermb %[lut], %%ymm4, %%ymm4\n\t"
                         "vpermb %[lut], %%ymm2, %%ymm2\n\t"
                         "vmovdqu8 %%ymm4, (%[output]) %{%[store0]%}\n\t"
                         "vmovdqu8 %%ymm2, 32(%[output]) %{%[store1]%}\n\t"
                         :
                         : [store0] "Yk"(store0), [store1] "Yk"(store1),
                           [load_mask] "Yk"(load_mask), [input] "r"(in_ptr),
                           [output] "r"(out_ptr), [lut] "v"(lut),
                           [idx_lo] "v"(idx_lo), [idx_hi] "v"(idx_hi)
                         : "ymm1", "ymm2", "ymm4", "memory");

        in_ptr = &in_ptr[rem];
        out_ptr = &out_ptr[out_len];
    }

    for (u64 blocks = sub_unsafe_u64(count, rem) / 32; blocks > 0; blocks--) {
        __asm__ volatile(
            "vmovdqu8 (%[input]), %%ymm1\n\t"
            "vpsrlw $4, %%ymm1, %%ymm2\n\t"
            "vmovdqa %%ymm2, %%ymm4\n\t"
            "vpermt2b %%ymm1, %[idx_lo], %%ymm4\n\t"
            "vpermt2b %%ymm1, %[idx_hi], %%ymm2\n\t"
            "vpermb %[lut], %%ymm4, %%ymm4\n\t"
            "vpermb %[lut], %%ymm2, %%ymm2\n\t"
            "vmovdqu8 %%ymm4, (%[output])\n\t"
            "vmovdqu8 %%ymm2, 32(%[output])\n\t"
            :
            : [input] "r"(in_ptr), [output] "r"(out_ptr), [lut] "v"(lut),
              [idx_lo] "v"(idx_lo), [idx_hi] "v"(idx_hi)
            : "ymm1", "ymm2", "ymm4", "memory");

        in_ptr = &in_ptr[32];
        out_ptr = &out_ptr[64];
    }

    return EncodeStatus::Ok;
}

enum class [[nodiscard]] DecodeStatus : u8_c {
    Ok = 0,
    Nullptr,
    OutOfCapacity,
    IntegerOverflow,
    Overlapping,
    OddLength,
    // The input is not hexadecimal. The decoded prefix and the advanced offset
    // are left in place: they describe how far the input was accepted.
    InvalidInput,
};

// Value of an ASCII hex digit, or -1 when the byte is not one.
inline i32 hex_nibble_(u8 byte) {
    if (byte >= (u8)'0' && byte <= (u8)'9') {
        return (i32)(byte - (u8)'0');
    }

    u8 const folded = (u8)(byte | (u8)0x20);
    if (folded >= (u8)'a' && folded <= (u8)'f') {
        return add_unsafe_i32((i32)(folded - (u8)'a'), 10);
    }

    return -1;
}

inline DecodeStatus decode(Backtrace *_Nullable err_bt, Slice<u8> input,
                           SliceMut<u8> output, u64 *offset) {
    if (offset == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DecodeStatus::Nullptr;
    }

    if (input.is_overlapping(output.as_const())) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DecodeStatus::Overlapping;
    }

    u64 const count = input.len();
    if ((count & 1) != 0) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DecodeStatus::OddLength;
    }

    u64 const initial_offset = *offset;

    bool overflow = false;
    // Every two input bytes turn into one output byte.
    u64 const end_offs = add_u64(initial_offset, count / 2, &overflow);
    if (overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DecodeStatus::IntegerOverflow;
    }

    if (end_offs > output.len()) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DecodeStatus::OutOfCapacity;
    }
    *offset = end_offs;

    u8 const *in_ptr = input.ptr();
    u8 *out_ptr = &output.ptr()[initial_offset];

    // Folding the case bit turns 'A'..'F' into 'a'..'f', so differencing a
    // block against the '0' and 'a' bases moves both accepted ranges to zero:
    // 0..9 for digits and 0..5 for letters.  Both differences are checked
    // against their limit, the two results are OR-ed into the block's validity,
    // validity is AND-ed across the input, and one movemask at the end decides.
    // The same two differences also yield the nibble: the digit one is the
    // value, the letter one needs ten added, so their minimum picks the right
    // one.
    v256_u8 const ascii_0 = {0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
                             0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
                             0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
                             0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30};
    v256_u8 const ascii_a = {0x61, 0x61, 0x61, 0x61, 0x61, 0x61, 0x61, 0x61,
                             0x61, 0x61, 0x61, 0x61, 0x61, 0x61, 0x61, 0x61,
                             0x61, 0x61, 0x61, 0x61, 0x61, 0x61, 0x61, 0x61,
                             0x61, 0x61, 0x61, 0x61, 0x61, 0x61, 0x61, 0x61};
    // x < 10 is spelled min(x, 9) == x: AVX2 has no unsigned byte compare, and
    // this keeps the whole check in vector registers.
    // '0'..'9' spans ten values, 'a'..'f' only six, so the two differences have
    // different limits.  x < limit is spelled min(x, limit - 1) == x: AVX2 has
    // no unsigned byte compare and this keeps the check in vector registers.
    v256_u8 const digit_limit = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9,
                                 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9,
                                 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
    v256_u8 const letter_limit = {5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
                                  5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
                                  5, 5, 5, 5, 5, 5, 5, 5, 5, 5};
    v256_u8 const case_bit = {0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
                              0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
                              0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
                              0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20};
    v256_u8 const ten = {10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,
                         10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,
                         10, 10, 10, 10, 10, 10, 10, 10, 10, 10};
    v256_u8 const pair_mul = {16, 1,  16, 1,  16, 1,  16, 1,  16, 1,  16,
                              1,  16, 1,  16, 1,  16, 1,  16, 1,  16, 1,
                              16, 1,  16, 1,  16, 1,  16, 1,  16, 1};

    // 32 hex characters per block, decoded into 16 bytes.
    u64_c const blocks = (u64_c)(count / 32);
    if (blocks > 0) {
        v256_u8 valid = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                         0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                         0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                         0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

        for (u64_c i = 0; i < blocks; i++) {
            __asm__ volatile(
                "vmovdqu8 (%[input]), %%ymm1\n\t"
                // The two differences against the ASCII bases.
                "vpsubb %[ascii_0], %%ymm1, %%ymm2\n\t"
                "vpord %[case_bit], %%ymm1, %%ymm7\n\t"
                "vpsubb %[ascii_a], %%ymm7, %%ymm3\n\t"
                // x < 10 for each, then OR into the block's validity.
                "vpminub %[digit_limit], %%ymm2, %%ymm4\n\t"
                "vpcmpeqb %%ymm2, %%ymm4, %%ymm4\n\t"
                "vpminub %[letter_limit], %%ymm3, %%ymm5\n\t"
                "vpcmpeqb %%ymm3, %%ymm5, %%ymm5\n\t"
                "vpor %%ymm5, %%ymm4, %%ymm4\n\t"
                "vpand %%ymm4, %[valid], %[valid]\n\t"
                // decode: the digit difference is the value, the letter
                // difference plus ten is, so the minimum picks the nibble.
                "vpaddb %[ten], %%ymm3, %%ymm5\n\t"
                "vpminub %%ymm2, %%ymm5, %%ymm5\n\t"
                "vpmaddubsw %[pair_mul], %%ymm5, %%ymm5\n\t"
                "vpmovwb %%ymm5, %%xmm6\n\t"
                "vmovdqu8 %%xmm6, (%[output])\n\t"
                : [valid] "+v"(valid)
                : [input] "r"(in_ptr), [output] "r"(out_ptr),
                  [ascii_0] "v"(ascii_0), [ascii_a] "v"(ascii_a),
                  [digit_limit] "v"(digit_limit),
                  [letter_limit] "v"(letter_limit), [ten] "v"(ten),
                  [pair_mul] "v"(pair_mul), [case_bit] "v"(case_bit)
                : "ymm1", "ymm2", "ymm3", "ymm4", "ymm5", "ymm6", "ymm7",
                  "memory");

            in_ptr = &in_ptr[32];
            out_ptr = &out_ptr[16];
        }

        u32_c valid_mask = 0;
        __asm__ volatile("vpmovmskb %[valid], %[mask]"
                         : [mask] "=r"(valid_mask)
                         : [valid] "v"(valid));

        if (valid_mask != U32_MAX) [[unlikely]] {
            Backtrace::collect(err_bt);
            return DecodeStatus::InvalidInput;
        }
    }

    // Fewer than 32 characters are left; they are decoded one pair at a time.
    for (; in_ptr < &input.ptr()[count]; in_ptr = &in_ptr[2]) {
        i32 const hi = hex_nibble_(in_ptr[0]);
        i32 const lo = hex_nibble_(in_ptr[1]);
        if (hi < 0 || lo < 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return DecodeStatus::InvalidInput;
        }

        out_ptr[0] = (u8)(((u32)hi << 4) | (u32)lo);
        out_ptr = &out_ptr[1];
    }

    return DecodeStatus::Ok;
}

} // namespace hex

} // namespace zx
