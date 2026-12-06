export module zx:page_alloc;
import :sys;
import :def;
import :backtrace;

export namespace zx {

namespace page_alloc {

enum class [[nodiscard]] AllocStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    InvalidSize,
    PermissionErr,
    NoMem,
    OsReturnedNullptr,
    InvalidInput,
};

// `size` must be a non-zero multiple of `page_size`.
inline AllocStatus alloc_(Backtrace *_Nullable err_bt, u64 size, u64 page_size,
                          i32 huge_page_flags, u8 **out) {
    if (out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return AllocStatus::Nullptr;
    }

    if (size < page_size || size % page_size != 0) [[unlikely]] {
        Backtrace::collect(err_bt);
        return AllocStatus::InvalidSize;
    }

    i32 const prot = sys::PROT_READ | sys::PROT_WRITE;
    i32 const flags = sys::MAP_PRIVATE | sys::MAP_ANONYMOUS |
                      sys::MAP_POPULATE | sys::MAP_LOCKED | huge_page_flags;

    u8 *mem = nullptr;
    if (sys::MMapStatus const status =
            sys::mmap(err_bt, nullptr, size, prot, flags, -1, 0, &mem);
        sys::MMapStatus::Ok != status) [[unlikely]] {
        switch (status) {
        case sys::MMapStatus::EPerm: {
            return AllocStatus::PermissionErr;
        }
        case sys::MMapStatus::ENoMem: {
            return AllocStatus::NoMem;
        }
        case sys::MMapStatus::EInval: {
            return AllocStatus::InvalidInput;
        }
        default: {
            return AllocStatus::UnexpectedErr;
        }
        }
    }

    if (mem == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return AllocStatus::OsReturnedNullptr;
    }

    *out = mem;
    return AllocStatus::Ok;
}

inline AllocStatus alloc_4kb(Backtrace *_Nullable err_bt, u64 size, u8 **out) {
    return alloc_(err_bt, size, u64{1} << 12, 0, out);
}

inline AllocStatus alloc_huge_2mb(Backtrace *_Nullable err_bt, u64 size,
                                  u8 **out) {
    return alloc_(err_bt, size, u64{1} << 21,
                  sys::MAP_HUGETLB | sys::MAP_HUGE_2MB, out);
}

inline AllocStatus alloc_huge_1gb(Backtrace *_Nullable err_bt, u64 size,
                                  u8 **out) {
    return alloc_(err_bt, size, u64{1} << 30,
                  sys::MAP_HUGETLB | sys::MAP_HUGE_1GB, out);
}

enum class [[nodiscard]] FreeStatus : u8_c {
    Ok = 0,
    Nullptr,
    InvalidSize,
    InvalidInput,
    UnexpectedErr,
};

inline FreeStatus free(Backtrace *_Nullable err_bt, u8 *mem, u64 size) {
    if (mem == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return FreeStatus::Nullptr;
    }

    // The size must still be a whole number of native pages so munmap cannot
    // split the mapping.
    if (size == 0 || size % (u64{1} << 12) != 0) [[unlikely]] {
        Backtrace::collect(err_bt);
        return FreeStatus::InvalidSize;
    }

    sys::MMapStatus const status = sys::munmap(err_bt, mem, size);
    if (sys::MMapStatus::Ok != status) {
        switch (status) {
        case sys::MMapStatus::EInval: {
            return FreeStatus::InvalidInput;
        }
        default: {
            return FreeStatus::UnexpectedErr;
        }
        }
    }

    return FreeStatus::Ok;
}

} // namespace page_alloc

} // namespace zx
