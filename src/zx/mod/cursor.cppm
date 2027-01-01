export module zx:cursor;
import :def;
import :slice;
import :arith;
import :backtrace;

export namespace zx {

struct Cursor {
    enum class [[nodiscard]] Status : u8_c {
        Ok = 0,
        Nullptr,
        IntegerOverflow,
        OutOfBounds,
        Overlapping,
    };

    Slice<u8> m_buf;
    u64 m_offset;

    inline static Cursor init(Slice<u8> buf) {
        return Cursor{
            .m_buf = buf,
            .m_offset = 0,
        };
    }

    inline u64 offset() const { return this->m_offset; }

    inline Slice<u8> buf() const { return this->m_buf; }

    inline bool is_finished() const {
        return this->m_offset == this->m_buf.len();
    }

    template <typename T>
    inline Status read(Backtrace *_Nullable err_bt, T *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Nullptr;
        }

        bool overflow = false;
        u64 const end = add_u64(this->m_offset, sizeof(T), &overflow);

        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::IntegerOverflow;
        }

        if (end > this->m_buf.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::OutOfBounds;
        }

        __builtin_memcpy(out, this->m_buf.offset_unsafe(this->m_offset),
                         sizeof(T));
        this->m_offset = end;
        return Status::Ok;
    }

    inline Status read_buf(Backtrace *_Nullable err_bt, u64 len,
                           Slice<u8> *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Nullptr;
        }

        bool overflow = false;
        u64 const end = add_u64(this->m_offset, len, &overflow);

        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::IntegerOverflow;
        }

        if (end > this->m_buf.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::OutOfBounds;
        }

        *out = this->m_buf.slice_unsafe(this->m_offset, len);

        this->m_offset = end;
        return Status::Ok;
    }

    inline Status read_buf_into(Backtrace *_Nullable err_bt, SliceMut<u8> out) {
        bool overflow = false;
        u64 const end = add_u64(this->m_offset, out.len(), &overflow);

        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::IntegerOverflow;
        }

        if (end > this->m_buf.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::OutOfBounds;
        }

        Slice<u8> src = this->m_buf.slice_unsafe(this->m_offset, out.len());

        if (src.is_overlapping(out.as_const())) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Overlapping;
        }

        out.memcpy_from_unsafe(src);

        this->m_offset = end;
        return Status::Ok;
    }

    inline Status skip(Backtrace *_Nullable err_bt, u64 len) {
        bool overflow = false;
        u64 const end = add_u64(this->m_offset, len, &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::IntegerOverflow;
        }
        if (end > this->m_buf.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::OutOfBounds;
        }

        this->m_offset = end;
        return Status::Ok;
    }

    inline Status seek(Backtrace *_Nullable err_bt, u64 offset) {
        if (offset > this->m_buf.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::OutOfBounds;
        }
        this->m_offset = offset;
        return Status::Ok;
    }
};

struct WriteCursor {
    enum class [[nodiscard]] Status : u8_c {
        Ok = 0,
        IntegerOverflow,
        OutOfBounds,
        Overlapping,
    };

    SliceMut<u8> m_buf;
    u64 m_offset;

    inline static WriteCursor init(SliceMut<u8> buf) {
        return WriteCursor{
            .m_buf = buf,
            .m_offset = 0,
        };
    }

    inline u64 offset() const { return this->m_offset; }

    inline SliceMut<u8> buf() const { return this->m_buf; }

    inline bool is_finished() const {
        return this->m_offset == this->m_buf.len();
    }

    inline Slice<u8> written() const {
        return this->m_buf.slice_unsafe(0, this->m_offset).as_const();
    }

    template <typename T>
    inline Status write(Backtrace *_Nullable err_bt, T val) {
        bool overflow = false;
        u64 const end = add_u64(this->m_offset, sizeof(T), &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::IntegerOverflow;
        }

        if (end > this->m_buf.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::OutOfBounds;
        }

        __builtin_memcpy(this->m_buf.offset_mut_unsafe(this->m_offset), &val,
                         sizeof(T));
        this->m_offset = end;
        return Status::Ok;
    }

    inline Status write_buf(Backtrace *_Nullable err_bt, Slice<u8> buf) {
        bool overflow = false;
        u64 const end = add_u64(this->m_offset, buf.len(), &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::IntegerOverflow;
        }

        if (end > this->m_buf.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::OutOfBounds;
        }

        if (this->m_buf.as_const().is_overlapping(buf)) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Overlapping;
        }

        this->m_buf.slice_unsafe(this->m_offset, buf.len())
            .memcpy_from_unsafe(buf);
        this->m_offset = end;

        return Status::Ok;
    }

    inline Status seek(Backtrace *_Nullable err_bt, u64 offset) {
        if (offset > this->m_buf.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::OutOfBounds;
        }
        this->m_offset = offset;
        return Status::Ok;
    }
};

} // namespace zx
