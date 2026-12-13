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

    // We will shuffle this table using the input bytes which means the least
    // significant 5bits of each byte will be used to index into the table. 5th
    // bit won't matter because we repeat the pattern.
    //
    // This means we can do shuffle on input bytes directly and then shift right
    // by 4bits and do another shuffle to get the output bytes.
    v256_u8 const lut = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a',
                         'b', 'c', 'd', 'e', 'f', '0', '1', '2', '3', '4', '5',
                         '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};

    u64 offs = count % 64;
    if (offs > 0) {
        u64_c const loadmask = __builtin_ia32_bzhi_di(U64_MAX, offs);

        u32_c const load0 = (u32_c)loadmask;
        u32_c const load1 = (u32_c)(loadmask >> 32);

        u64 const out_len = mul_unsafe_u64(offs, 2);

        u32_c const store0 = (u32_c)__builtin_ia32_bzhi_di(U64_MAX, out_len);
        u32_c const store1 = (u32_c)__builtin_ia32_bzhi_di(
            U64_MAX, saturating_sub_u64(out_len, 32));
        u32_c const store2 = (u32_c)__builtin_ia32_bzhi_di(
            U64_MAX, saturating_sub_u64(out_len, 64));
        u32_c const store3 = (u32_c)__builtin_ia32_bzhi_di(
            U64_MAX, saturating_sub_u64(out_len, 96));

        __asm__ volatile("vmovdqu8 (%[input]), %%ymm31 %{%[load0]%}%{z%}\n\t"
                         "vmovdqu8 32(%[input]), %%ymm30 %{%[load1]%}%{z%}\n\t"
                         "vpsrlw $4, %%ymm31, %%ymm29\n\t"
                         "vpsrlw $4, %%ymm30, %%ymm28\n\t"
                         "vpermb %[lut], %%ymm29, %%ymm27\n\t"
                         "vpermb %[lut], %%ymm31, %%ymm26\n\t"
                         "vpermb %[lut], %%ymm28, %%ymm25\n\t"
                         "vpermb %[lut], %%ymm30, %%ymm24\n\t"
                         "vpunpcklbw %%ymm26, %%ymm27, %%ymm23\n\t"
                         "vpunpckhbw %%ymm26, %%ymm27, %%ymm22\n\t"
                         "vpunpcklbw %%ymm24, %%ymm25, %%ymm21\n\t"
                         "vpunpckhbw %%ymm24, %%ymm25, %%ymm20\n\t"
                         "vshufi64x2 $0, %%ymm22, %%ymm23, %%ymm29\n\t"
                         "vshufi64x2 $3, %%ymm22, %%ymm23, %%ymm28\n\t"
                         "vshufi64x2 $0, %%ymm20, %%ymm21, %%ymm27\n\t"
                         "vshufi64x2 $3, %%ymm20, %%ymm21, %%ymm26\n\t"
                         "vmovdqu8 %%ymm29, (%[output]) %{%[store0]%}\n\t"
                         "vmovdqu8 %%ymm28, 32(%[output]) %{%[store1]%}\n\t"
                         "vmovdqu8 %%ymm27, 64(%[output]) %{%[store2]%}\n\t"
                         "vmovdqu8 %%ymm26, 96(%[output]) %{%[store3]%}\n\t"
                         :
                         : [store0] "Yk"(store0), [store1] "Yk"(store1),
                           [store2] "Yk"(store2), [store3] "Yk"(store3),
                           [load0] "Yk"(load0), [load1] "Yk"(load1),
                           [input] "r"(in), [output] "r"(out), [lut] "v"(lut)
                         : "ymm31", "ymm30", "ymm29", "ymm28", "ymm27", "ymm26",
                           "ymm25", "ymm24", "ymm23", "ymm22", "ymm21", "ymm20",
                           "memory");
    }

    for (; offs < count; offs = add_unsafe_u64(offs, 64)) {
        __asm__ volatile(
            "vmovdqu8 (%[input]), %%ymm31\n\t"
            "vmovdqu8 32(%[input]), %%ymm30\n\t"
            "vpsrlw $4, %%ymm31, %%ymm29\n\t"
            "vpsrlw $4, %%ymm30, %%ymm28\n\t"
            "vpermb %[lut], %%ymm29, %%ymm27\n\t"
            "vpermb %[lut], %%ymm31, %%ymm26\n\t"
            "vpermb %[lut], %%ymm28, %%ymm25\n\t"
            "vpermb %[lut], %%ymm30, %%ymm24\n\t"
            "vpunpcklbw %%ymm26, %%ymm27, %%ymm23\n\t"
            "vpunpckhbw %%ymm26, %%ymm27, %%ymm22\n\t"
            "vpunpcklbw %%ymm24, %%ymm25, %%ymm21\n\t"
            "vpunpckhbw %%ymm24, %%ymm25, %%ymm20\n\t"
            "vshufi64x2 $0, %%ymm22, %%ymm23, %%ymm29\n\t"
            "vshufi64x2 $3, %%ymm22, %%ymm23, %%ymm28\n\t"
            "vshufi64x2 $0, %%ymm20, %%ymm21, %%ymm27\n\t"
            "vshufi64x2 $3, %%ymm20, %%ymm21, %%ymm26\n\t"
            "vmovdqu8 %%ymm29, (%[output])\n\t"
            "vmovdqu8 %%ymm28, 32(%[output])\n\t"
            "vmovdqu8 %%ymm27, 64(%[output])\n\t"
            "vmovdqu8 %%ymm26, 96(%[output])\n\t"
            :
            : [input] "r"(&in[offs]),
              [output] "r"(&out[mul_unsafe_u64(offs, 2)]), [lut] "v"(lut)
            : "ymm31", "ymm30", "ymm29", "ymm28", "ymm27", "ymm26", "ymm25",
              "ymm24", "ymm23", "ymm22", "ymm21", "ymm20", "memory");
    }

    return EncodeStatus::Ok;
}

} // namespace hex

} // namespace zx
