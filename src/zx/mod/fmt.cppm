export module zx:fmt;
import :def;
import :assert;
import :slice;
import :arith;
import :hex;

export namespace zx {

struct Fmt {
    SliceMut<u8> m_mem;
    u64 m_offset;

    inline static Fmt init(SliceMut<u8> mem) {
        return Fmt{
            .m_mem = mem,
            .m_offset = 0,
        };
    }

    inline SliceMut<u8> mem() const { return this->m_mem; }

    inline u64 n_written() const {
        assert_dev(this->m_mem.len() >= this->m_offset);
        return this->m_offset;
    }

    inline Slice<u8> written() const {
        return this->m_mem.slice_unsafe(0, this->m_offset).as_const();
    }

    inline u64 capacity() const { return this->m_mem.len(); }

    inline u64 capacity_left() const {
        return sub_unsafe_u64(this->m_mem.len(), this->m_offset);
    }

    inline void reset() {
#ifdef ZX_DEV
        this->m_mem.memset(0xaa);
#endif
        this->m_offset = 0;
    }

    inline void resize(u64 offset, bool *fail) {
        if (offset > this->m_mem.len()) [[unlikely]] {
            *fail = true;
            return;
        }

#ifdef ZX_DEV
        if (offset > this->m_offset) {
            u64 const diff = sub_unsafe_u64(offset, this->m_offset);
            this->m_mem.slice_unsafe(this->m_offset, diff).memset(0xaa);
        } else if (offset < this->m_offset) {
            u64 const diff = sub_unsafe_u64(this->m_offset, offset);
            this->m_mem.slice_unsafe(this->m_offset, diff).memset(0xaa);
        }
#endif

        this->m_offset = offset;
    }

    inline void push_str(Slice<u8> str, bool *fail) {
        SliceMut<u8> const mem = this->m_mem;
        u64 const offset = this->m_offset;
        u64 const capacity_left = this->capacity_left();
        u64 const n_write =
            (capacity_left > str.len()) ? str.len() : capacity_left;
        *fail |= (n_write < str.len());
        if (n_write > 0) {
            SliceMut<u8> out = mem.slice_unsafe(offset, n_write);
            Slice<u8> in = str.slice_unsafe(0, n_write);

            if (out.as_const().is_overlapping(in)) {
                *fail = true;
                return;
            }
            out.memcpy_from_unsafe(in);
        }
        this->m_offset = add_unsafe_u64(offset, n_write);
    }

    inline void push_cstr_unsafe(char const *str, bool *fail) {
        assert_dev(str != nullptr);
        this->push_str(
            Slice<u8>::init_unsafe((u8 const *)str, __builtin_strlen(str)),
            fail);
    }

    inline void push_char(u8 ch, bool *overflow) {
        SliceMut<u8> const mem = this->m_mem;
        u64 const offset = this->m_offset;
        bool const capacity_left = this->capacity_left() > 0;
        *overflow |= !capacity_left;
        if (capacity_left) {
            mem.write_unsafe(offset, ch);
            this->m_offset = add_unsafe_u64(offset, 1);
        }
    }

    inline void push_u64(u64 val, bool *overflow) {
        constexpr u64 MAX_NUM_DIGITS = 20;
        u8 digits[MAX_NUM_DIGITS];

        u64 pos = MAX_NUM_DIGITS;
        do {
            pos = sub_unsafe_u64(pos, 1);
            digits[pos] = (u8)'0' + (u8)(val % 10);
            val /= 10;
        } while (val > 0);
        u64 const len = sub_unsafe_u64(MAX_NUM_DIGITS, pos);
        this->push_str(Slice<u8>::init_unsafe(&digits[pos], len), overflow);
    }

    inline void push_i64(i64 val, bool *overflow) {
        if (val >= 0) {
            this->push_u64((u64)val, overflow);
        } else {
            this->push_char((u8)'-', overflow);
            this->push_u64(inverse_u64((u64)val), overflow);
        }
    }

    inline void push_hex_bytes(Slice<u8> bytes, bool *fail) {
        hex::EncodeStatus const status =
            hex::encode(nullptr, bytes, this->m_mem, &this->m_offset);
        *fail |= (status != hex::EncodeStatus::Ok);
    }

    inline void push_u64_hex(u64 val, bool *fail) {
        constexpr u64 MAX_NUM_DIGITS = 16;
        constexpr u8 DIGITS[16] = {'0', '1', '2', '3', '4', '5', '6', '7',
                                   '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
        u8 digits[MAX_NUM_DIGITS];

        u64 pos = MAX_NUM_DIGITS;
        do {
            pos = sub_unsafe_u64(pos, 1);
            digits[pos] = DIGITS[val & u64{0xf}];
            val >>= 4;
        } while (val > 0);

        this->push_cstr_unsafe("0x", fail);
        u64 const len = sub_unsafe_u64(MAX_NUM_DIGITS, pos);
        this->push_str(Slice<u8>::init_unsafe(&digits[pos], len), fail);
    }
};

} // namespace zx
