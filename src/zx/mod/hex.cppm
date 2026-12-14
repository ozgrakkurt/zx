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

    u8 const *in = input.ptr();
    u8 *out = &output.ptr()[initial_offset];

    // Remember we are mapping every byte of input to a nibble (4bits) on the
    // output. Imagine these two tables are next to each other in memory. We are
    // essentially indexing into that combined table using each input byte with
    // vpermi2b instruction.
    //
    // What this gives us is a byte output per byte input but the output byte we
    // get will be only 4bits of meaningful value. We have 0x80 as a sentinel
    // value here since the characters that aren't valid hex digits will map to
    // that. So we can OR all those output nibble vectors and check if any bits
    // past position 4 are set to check if the input was invalid.
    //
    // Since after the lookup we end up with nibles, we want to combine the
    // nibbles that are next to each other into bytes. We do this using the 
    // vpmaddubsw (out[j] = (b[2j] << 4) | b[2j+1]) and vpmovwb (discard the lefover bytes).
    // We need the (16, 1) table below with vpmaddubsw instruction so it implements << 4 (x16) and + 1.
    v512_u8 const tab_lo = {
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
        0x07, 0x08, 0x09, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    };
    v512_u8 const tab_hi = {
        0x80, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    };
    // vpmaddubsw multiplies adjacent byte pairs into words: 16 * high + low (high << 4 + low)
    // puts one output byte in the low half of every word, and vpmovwb drops the
    // high halves.
    v512_u8 const pair_mul = {16, 1, 16, 1, 16, 1, 16, 1, 16, 1, 16, 1, 16, 1,
                              16, 1, 16, 1, 16, 1, 16, 1, 16, 1, 16, 1, 16, 1,
                              16, 1, 16, 1, 16, 1, 16, 1, 16, 1, 16, 1, 16, 1,
                              16, 1, 16, 1, 16, 1, 16, 1, 16, 1, 16, 1, 16, 1,
                              16, 1, 16, 1, 16, 1, 16, 1};
    // vpermi2b indexes with the low seven bits of each byte, so a byte >= 0x80
    // would alias a hex digit through them (0xc1 would read 'A'). Folding such
    // bytes to zero sends them to tab_lo's 0x80 sentinel instead.
    v512_u8 const ascii_limit = {
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    };
    // A mapped byte is a nibble or the 0x80 sentinel, so a set bit above the
    // low nibble marks a byte that was not a hex digit.
    v512_u8 const high_nibble = {
        0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0,
        0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0,
        0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0,
        0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0,
        0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0,
        0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0, 0xf0,
    };

    u8 const *in_ptr = in;
    u8 *out_ptr = out;

    // Whatever does not fill a whole block, with masked accesses on both sides.
    u64 const rem = count % 64;

    v512_u8 invalid;
    __builtin_memset(&invalid, 0, sizeof(invalid));

    if (rem > 0) {
        u64_c const load0 =
            (u64_c)__builtin_ia32_bzhi_di(U64_MAX, min_u64(rem, 32));
        u64_c const load1 =
            (u64_c)__builtin_ia32_bzhi_di(U64_MAX, saturating_sub_u64(rem, 32));
        // Lanes past the end of the input are zero-filled, map to the invalid
        // marker, and are masked out of the accumulated nibble vectors here.
        u64_c const lanes = load0 | (u64_c)(load1 << 32);
        u64_c const store_mask =
            (u64_c)__builtin_ia32_bzhi_di(U64_MAX, rem / 2);

        __asm__ volatile(
            "vmovdqu8 (%[input]), %%ymm1 %{%[load0]%}%{z%}\n\t"
            "vmovdqu8 32(%[input]), %%ymm2 %{%[load1]%}%{z%}\n\t"
            "vinserti64x4 $1, %%ymm2, %%zmm1, %%zmm1\n\t"
            "vpcmpub $1, %[ascii_limit], %%zmm1, %%k1\n\t"
            "vmovdqu8 %%zmm1, %%zmm1 %{%%k1%}%{z%}\n\t"
            "vpermi2b %[tab_hi], %[tab_lo], %%zmm1 %{%[lanes]%}%{z%}\n\t"
            "vporq %%zmm1, %[invalid], %[invalid]\n\t"
            "vpmaddubsw %[pair_mul], %%zmm1, %%zmm1\n\t"
            "vpmovwb %%zmm1, %%ymm2\n\t"
            "vmovdqu8 %%ymm2, (%[output]) %{%[store_mask]%}\n\t"
            : [invalid] "+&v"(invalid)
            : [input] "r"(in_ptr), [output] "r"(out_ptr), [load0] "Yk"(load0),
              [load1] "Yk"(load1), [store_mask] "Yk"(store_mask),
              [lanes] "Yk"(lanes), [ascii_limit] "v"(ascii_limit),
              [tab_lo] "v"(tab_lo), [tab_hi] "v"(tab_hi),
              [pair_mul] "v"(pair_mul)
            : "zmm1", "ymm2", "k1", "memory");

        in_ptr = &in_ptr[rem];
        out_ptr = &out_ptr[rem / 2];
    }

    // One 64-character block per iteration, decoded into 32 bytes.
    for (u64 blocks = sub_unsafe_u64(count, rem) / 64; blocks > 0; blocks--) {
        __asm__ volatile("vmovdqu (%[input]), %%ymm1\n\t"
                         "vinserti64x4 $1, 32(%[input]), %%zmm1, %%zmm1\n\t"
                         "vpcmpub $1, %[ascii_limit], %%zmm1, %%k1\n\t"
                         "vmovdqu8 %%zmm1, %%zmm1 %{%%k1%}%{z%}\n\t"
                         "vpermi2b %[tab_hi], %[tab_lo], %%zmm1\n\t"
                         "vporq %%zmm1, %[invalid], %[invalid]\n\t"
                         "vpmaddubsw %[pair_mul], %%zmm1, %%zmm1\n\t"
                         "vpmovwb %%zmm1, %%ymm2\n\t"
                         "vmovdqu %%ymm2, (%[output])\n\t"
                         : [invalid] "+&v"(invalid)
                         : [input] "r"(in_ptr), [output] "r"(out_ptr),
                           [ascii_limit] "v"(ascii_limit), [tab_lo] "v"(tab_lo),
                           [tab_hi] "v"(tab_hi), [pair_mul] "v"(pair_mul)
                         : "zmm1", "ymm2", "k1", "memory");

        in_ptr = &in_ptr[64];
        out_ptr = &out_ptr[32];
    }

    // One horizontal step: any set bit above the low nibble anywhere in the
    // accumulated vector means some byte was not a hex digit.
    if (count > 0) {
        u64_c invalid_mask = 0;
        __asm__ volatile(
            "vptestmb %[invalid], %[high_nibble], %%k1\n\t"
            "kmovq %%k1, %[mask]"
            : [mask] "=r"(invalid_mask)
            : [invalid] "v"(invalid), [high_nibble] "v"(high_nibble)
            : "k1");

        if (invalid_mask != 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return DecodeStatus::InvalidInput;
        }
    }

    return DecodeStatus::Ok;
}

} // namespace hex

} // namespace zx
