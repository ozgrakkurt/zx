export module zx:checked_strlen;
import :def;
import :arith;
import :assert;
import :backtrace;

export namespace zx {

enum class [[nodiscard]] CheckedStrlenStatus : u8_c {
    Ok = 0,
    Nullptr,
    NotFound,
};

// Assumes the str pointer is readable up-to max_len. Finds the position of the
// first NULL (0) byte.
inline CheckedStrlenStatus checked_strlen(Backtrace *_Nullable err_bt,
                                          u8 const *str, u64 max_len,
                                          u64 *len) {
    if (str == nullptr || len == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return CheckedStrlenStatus::Nullptr;
    }

    u64 offset = max_len % 32;
    if (offset > 0) {
        u32_c const loadmask =
            __builtin_ia32_bzhi_si(U32_MAX, u64_to_u32_unsafe(offset));

        u64_c zero_pos;
        __asm__ volatile(
            "vmovdqu8 (%[input]), %%ymm31 %{%[loadmask]%}%{z%}\n\t"
            // The masking of vptestnmb is implicitly {z} anyway so we
            // can't/won't specify it here.
            "vptestnmb %%ymm31, %%ymm31, %[zero_pos]%{%[loadmask]%}\n\t"
            : [zero_pos] "=&Yk"(zero_pos)
            : [input] "r"(str), [loadmask] "Yk"(loadmask)
            : "ymm31", "memory");

        if (zero_pos != 0) {
            // find first zero position
            u8 const idx = (u8)__builtin_ctzg(zero_pos, 64);
            // idx can't be oob of the vector.
            assert_dev(idx < 32);
            // idx can't be oob of the masked head.
            assert_dev(idx < offset);

            *len = idx;
            return CheckedStrlenStatus::Ok;
        }
    }

    for (; offset < max_len; offset = add_unsafe_u64(offset, 32)) {
        u64_c zero_pos;
        __asm__ volatile("vmovdqu8 (%[input]), %%ymm30\n\t"
                         "vptestnmb %%ymm30, %%ymm30, %[zero_pos]\n\t"
                         : [zero_pos] "=&Yk"(zero_pos)
                         : [input] "r"(&str[offset])
                         : "ymm30", "memory");

        if (zero_pos != 0) {
            // find first zero position
            u8 const idx = (u8)__builtin_ctzg(zero_pos, 64);
            // idx can't be oob of the vector.
            assert_dev(idx < 32);

            *len = add_unsafe_u64(offset, idx);
            return CheckedStrlenStatus::Ok;
        }
    }

    Backtrace::collect(err_bt);
    *len = U64_MAX;
    return CheckedStrlenStatus::NotFound;
}

} // namespace zx
