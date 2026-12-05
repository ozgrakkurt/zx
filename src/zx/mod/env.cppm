export module zx:env;
import :def;
import :slice;
import :backtrace;

export namespace zx {

namespace env {

enum class [[nodiscard]] GetStatus : u8_c {
    Ok = 0,
    Nullptr,
    NotFound,
};

// Looks up name in a null-terminated envp array. On success, *out borrows the
// value from envp; it is not a copy and is only valid while envp is valid.
//
// The caller guarantees that envp is a valid envp array: null-terminated, with
// every entry of the form NAME=VALUE.
inline GetStatus get_unsafe(Backtrace *_Nullable err_bt,
                            i8_c const *const *envp, Slice<u8> name,
                            CString *out) {
    if (envp == nullptr || out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return GetStatus::Nullptr;
    }

    u8 const *const name_ptr = name.ptr();
    u64 const name_len = name.len();

    for (u64 i = 0; envp[i] != nullptr; i++) {
        u8 const *const entry = (u8 const *)envp[i];

        u64 j = 0;
        while (j < name_len && entry[j] == name_ptr[j]) {
            j++;
        }

        if (j != name_len || entry[j] != (u8)'=') {
            continue;
        }

        *out = CString::init_unsafe((char const *)&entry[j + 1]);
        return GetStatus::Ok;
    }

    Backtrace::collect(err_bt);
    return GetStatus::NotFound;
}

} // namespace env

} // namespace zx
