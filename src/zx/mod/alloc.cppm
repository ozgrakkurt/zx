export module zx:alloc;
import :def;
import :slice;
import :arith;
import :backtrace;

export namespace zx {

enum class [[nodiscard]] AllocStatus : u8_c {
    Ok = 0,
    IntegerOverflow,
    OutOfMemory,
    Nullptr,
    InvalidAlign,
    Overlapping,
};

enum class [[nodiscard]] AllocResizeStatus : u8_c {
    Ok = 0,
    OutOfBounds,
};

struct Alloc {
    SliceMut<u8> m_mem;
    u64 m_offset;

    inline static Alloc init(SliceMut<u8> mem) {
#ifdef ZX_DEV
        mem.memset(0xaa);
#endif
        return Alloc{
            .m_mem = mem,
            .m_offset = 0,
        };
    }

    inline u64 capacity_left() const {
        return sub_unsafe_u64(this->m_mem.len(), this->m_offset);
    }

    inline u64 offset() const { return this->m_offset; }

    inline void reset() {
#ifdef ZX_DEV
        this->m_mem.slice_unsafe(0, this->m_offset).memset(0xaa);
#endif
        this->m_offset = 0;
    }

    inline AllocResizeStatus resize(Backtrace *_Nullable err_bt, u64 offset) {
        if (offset > this->m_mem.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocResizeStatus::OutOfBounds;
        }

#ifdef ZX_DEV
        if (this->m_offset > offset) {
            // shrinking backwards
            u64 const len = this->m_offset - offset;
            this->m_mem.slice_unsafe(offset, len).memset(0xaa);
        } else if (this->m_offset < offset) {
            // extending forwards
            u64 const len = offset - this->m_offset;
            this->m_mem.slice_unsafe(this->m_offset, len).memset(0xaa);
        }
#endif

        this->m_offset = offset;

        return AllocResizeStatus::Ok;
    }

    // We refactor the majority of code into this function without a template
    // because we don't want the compiler to mindlessly copy paste the code that
    // doesn't have to be generic.
    inline AllocStatus alloc_impl_(Backtrace *_Nullable err_bt, u16 align,
                                   u64 size, SliceMut<u8> *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocStatus::Nullptr;
        }

        if (!is_pow_two_u16(align)) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocStatus::InvalidAlign;
        }

        if (align > 128) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocStatus::InvalidAlign;
        }

        if (size == 0) {
            *out = SliceMut<u8>::aligned_init_dangling_unsafe(align);
            return AllocStatus::Ok;
        }

        SliceMut<u8> const mem = this->m_mem;
        u64 const offset = this->m_offset;

        bool overflow = false;

        u64 const mem_pos = add_u64((u64)mem.ptr(), offset, &overflow);
        u64 const mem_aligned = align_up_u64(mem_pos, align, &overflow);
        u64 const padding = sub_u64(mem_aligned, mem_pos, &overflow);

        u64 const alloc_offset = add_u64(offset, padding, &overflow);
        u64 const new_offset = add_u64(alloc_offset, size, &overflow);

        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocStatus::IntegerOverflow;
        }

        if (new_offset > mem.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocStatus::OutOfMemory;
        }

        // should be safe since we check bounds beforehand
        SliceMut<u8> out_mem = mem.slice_unsafe(alloc_offset, size);

#ifdef ZX_DEV
        out_mem.memset(0xaa);
#endif

        this->m_offset = new_offset;
        *out = out_mem;

        return AllocStatus::Ok;
    }

    template <typename T>
    inline AllocStatus aligned_alloc(Backtrace *_Nullable err_bt, u16 align,
                                     u64 len, SliceMut<T> *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocStatus::Nullptr;
        }

        if (align < alignof(T)) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocStatus::InvalidAlign;
        }

        bool overflow = false;
        u64 const size = mul_u64(len, sizeof(T), &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocStatus::IntegerOverflow;
        }

        SliceMut<u8> buf;
        AllocStatus const status = this->alloc_impl_(err_bt, align, size, &buf);
        if (AllocStatus::Ok != status) {
            return status;
        }

        // safe since we construct the out_mem to be a valid slice of
        // T in alloc_impl_
        *out = buf.cast_unsafe<T>();

        return AllocStatus::Ok;
    }

    template <typename T>
    inline AllocStatus alloc(Backtrace *_Nullable err_bt, u64 len,
                             SliceMut<T> *out) {
        return this->aligned_alloc<T>(err_bt, alignof(T), len, out);
    }

    template <typename T>
    inline AllocStatus create(Backtrace *_Nullable err_bt, T **out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocStatus::Nullptr;
        }

        SliceMut<T> slice;
        AllocStatus const status = this->alloc<T>(err_bt, 1, &slice);
        if (status != AllocStatus::Ok) {
            return status;
        }

        *out = slice.offset_mut_unsafe(0);
        return AllocStatus::Ok;
    }

    template <typename T>
    inline AllocStatus aligned_copy_from(Backtrace *_Nullable err_bt, u16 align,
                                         Slice<T> data, SliceMut<T> *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return AllocStatus::Nullptr;
        }

        u64 const initial_offset = this->m_offset;

        SliceMut<T> mem;
        AllocStatus const status =
            this->aligned_alloc<T>(err_bt, align, data.len(), &mem);
        if (status != AllocStatus::Ok) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       this->resize(nullptr, initial_offset));
            return status;
        }

        if (mem.as_const().is_overlapping(data)) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       this->resize(nullptr, initial_offset));
            Backtrace::collect(err_bt);
            return AllocStatus::Overlapping;
        }

        mem.memcpy_from_unsafe(data);

        *out = mem;
        return AllocStatus::Ok;
    }

    template <typename T>
    inline AllocStatus copy_from(Backtrace *_Nullable err_bt, Slice<T> data,
                                 SliceMut<T> *out) {
        return this->aligned_copy_from(err_bt, alignof(T), data, out);
    }
};

} // namespace zx
