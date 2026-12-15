export module zx:fuzz;
import :io;
import :def;
import :slice;
import :arith;
import :assert;
import :backtrace;
import :alloc;
import :list;
import :sys;
import :page_alloc;
import :rapidhash_v3;
import :fmt;

export namespace zx {

namespace fuzz {

struct Input {
    Slice<u8> m_knobs;
    SliceMut<u8> m_limits;
    u64 m_offset;
    bool is_crash_input;

    // Should only be used by the fuzz engine
    static inline Input init_(Slice<u8> knobs, SliceMut<u8> limits,
                              bool is_crash_input) {
        assert(knobs.len() == limits.len());

        return Input{
            .m_knobs = knobs,
            .m_limits = limits,
            .m_offset = 0,
            .is_crash_input = is_crash_input,
        };
    }

    // Should only be used by the fuzz engine
    inline Slice<u8> limits_() const { return this->m_limits.as_const(); }

    // Should only be used by the fuzz engine
    inline u64 n_read_() const { return this->m_offset; }

    // Used by the fuzz target to get its input.
    inline u8 next(u8 limit) {
        // Limit is exclusive so passing limit=0 is invalid.
        assert(limit > 0);

        // Fuzz target read too much input, it should be re-designed so it
        // doesn't read so much.
        u64 const offset = this->m_offset;
        assert(offset < this->m_knobs.len());
        u8 const out = this->m_knobs.read_unsafe(offset);
        this->m_limits.write_unsafe(offset, limit);

        this->m_offset = add_unsafe_u64(offset, 1);

        if (out >= limit) {
            if (this->is_crash_input) {
                // We do this to not crash when re-running previously
                // crashing inputs.
                //
                // Specifically, we want to handle a case where we have some
                // value >= limit here because the code for the fuzz target
                // changed which cause the limit to be lower than what it was
                // before when this saved crash input happened.
                //
                // This will just run the fuzz target and exit because the
                // target is expected to always accept 0 knob values. If the
                // target crashes anyway, then we coincidentally found a bug in
                // the fuzz target.
                return 0;
            } else {
                // This should never happen. It indicates a bug in the fuzz
                // engine.
                panic();
            }
        }

        return out;
    }
};

// Expected to be defined by the specific fuzz target in
// src/<entry>/fuzz/<fuzz_target_name>.cc
//
// Called once before fuzzing starts.
//
// The pointer it returns will be passed as `usr_ctx` to the `target`
// function.
//
// Should always produce the same result.
// Meaning it should be deterministic and idempotent.
void *target_setup(Backtrace *_Nullable err_bt);

// Expected to be defined by the specific fuzz target in
// src/<entry>/fuzz/<fuzz_target_name>.cc
//
// Called before each call to `target` to construct a user-defined input based
// on the given `Input`.
//
// The returned pointer will be passed as `usr_input` to the `target` function.
//
// The reason we want to have a seperate function for this is so we can avoid
// coverage pollution cause by input
//  construction operations.
//
// This function is expected to be idempotent and deterministic, meaning we
// expect it to generate the same exact output given the same Input.
void *target_make_input(Backtrace *_Nullable err_bt, void *usr_ctx,
                        Input *input);

// Expected to be defined by the specific fuzz target in
// src/<entry>/fuzz/<fuzz_target_name>.cc
//
// Called repeatedly with different outputs to run the fuzz test.
//
// Should always produce the same result given the same input.
// Meaning it should be deterministic and idempotent.
void target(Backtrace *_Nullable err_bt, void *usr_ctx, void *usr_input);

constexpr u64 INPUT_SIZE_ = u64{1} << 12;

// This being set to `nullptr` will make the panic_handler just not write a
// crash input file.
u8 const *_Nullable INPUT_;
char const *_Nullable FUZZ_PATH_;

// Used by panic_handler to save a crashing input to disk so it can be retried
// on next fuzz runs.
inline void save_crashing_input_() {
    if (INPUT_ == nullptr) {
        return;
    }

    assert(FUZZ_PATH_ != nullptr);

    Backtrace err_bt = Backtrace::init();

    u8 fmt_buf[4096];
    __builtin_memset(fmt_buf, 0, sizeof(fmt_buf));

    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(fmt_buf, sizeof(fmt_buf)));

    bool path_overflow = false;

    // Build the output file path
    Slice<u8> fuzz_path = Slice<u8>::init_unsafe((u8 const *)FUZZ_PATH_,
                                                 __builtin_strlen(FUZZ_PATH_));

    path_builder.push_str(fuzz_path, &path_overflow);

    assert(fuzz_path.len() > 0);
    // Has to be an absolute path.
    assert(fuzz_path.read_unsafe(0) == '/');
    u8 const last = fuzz_path.read_last_unsafe();
    if (last != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("crash/", &path_overflow);

    Slice<u8> const fuzz_input = Slice<u8>::init_unsafe(INPUT_, INPUT_SIZE_);
    u64 const hash = rapidhash_v3::hash(fuzz_input, 0);
    path_builder.push_u64_hex(hash, &path_overflow);

    path_builder.push_char('\0', &path_overflow);

    assert(!path_overflow);

    // Finish path
    CString const path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    assert(add_unsafe_u64(path.len(), 1) == path_builder.n_written());

    // Write file
    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, path, fuzz_input),
                      &err_bt);
}

inline u64 dirent_name_len_(u8 const *name, u64 max_len) {
    for (u64 i = 0; i < max_len; i++) {
        if (name[i] == 0) {
            return i;
        }
    }
    return U64_MAX;
}

inline bool is_hash_name_(u8 const *name, u64 len) {
    if (len != 16) {
        return false;
    }

    for (u64 i = 0; i < len; i++) {
        u8 const c = name[i];
        bool const is_digit = c >= (u8)'0' && c <= (u8)'9';
        bool const is_lower_hex = c >= (u8)'a' && c <= (u8)'f';
        if (!is_digit && !is_lower_hex) {
            return false;
        }
    }

    return true;
}

// Used by the fuzz engine impl to load previous crashing inputs and re-run
// them.
inline Slice<Slice<u8>> load_crashing_inputs_(Alloc *tmp_alloc) {
    assert(FUZZ_PATH_ != nullptr);
    assert(tmp_alloc != nullptr);

    u64 const fuzz_path_len = __builtin_strlen(FUZZ_PATH_);
    assert(fuzz_path_len > 0);
    Slice<u8> const fuzz_path =
        Slice<u8>::init_unsafe((u8 const *)FUZZ_PATH_, fuzz_path_len);
    assert(fuzz_path.read_unsafe(0) == (u8)'/');

    u8 path_buf[4096];
    __builtin_memset(path_buf, 0, sizeof(path_buf));
    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(path_buf, sizeof(path_buf)));

    bool path_overflow = false;
    path_builder.push_str(fuzz_path, &path_overflow);
    if (fuzz_path.read_last_unsafe() != (u8)'/') {
        path_builder.push_char((u8)'/', &path_overflow);
    }
    path_builder.push_cstr_unsafe("crash/", &path_overflow);

    u64 const base_path_len = path_builder.n_written();
    assert(add_unsafe_u64(base_path_len, 17) <= (u64)sizeof(path_buf));

    path_builder.push_char(0, &path_overflow);
    assert(!path_overflow);

    CString const dir_path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    assert(add_unsafe_u64(dir_path.len(), 1) == path_builder.n_written());

    Backtrace err_bt = Backtrace::init();

    i32 dir_fd = -1;
    sys::OpenStatus const open_status =
        sys::open(&err_bt, dir_path.ptr(), sys::O_RDONLY | sys::O_DIRECTORY, 0,
                  &dir_fd);
    if (open_status == sys::OpenStatus::ENoEnt) {
        return Slice<Slice<u8>>::init_dangling();
    }
    assert_with_trace(open_status == sys::OpenStatus::Ok, &err_bt);

    constexpr u64 MAX_FILES = 1024;
    SliceMut<CString> paths_mem;
    assert_with_trace(
        AllocStatus::Ok ==
            tmp_alloc->alloc<CString>(&err_bt, MAX_FILES, &paths_mem),
        &err_bt);
    List<CString> paths = List<CString>::init(paths_mem);

    constexpr u64 DIRENT_BUF_SIZE = 4096;
    alignas(alignof(sys::LinuxDirent64Header)) u8 dirent_buf[DIRENT_BUF_SIZE];
    constexpr u64 NAME_OFFSET =
        (u64)__builtin_offsetof(sys::LinuxDirent64Header, d_type) + 1;
    static_assert(NAME_OFFSET == sys::LINUX_DIRENT64_HEADER_SIZE);

    while (true) {
        u64 n = 0;
        assert_with_trace(
            sys::GetDents64Status::Ok ==
                sys::getdents64(&err_bt, dir_fd, dirent_buf, DIRENT_BUF_SIZE,
                                &n),
            &err_bt);
        assert(n <= DIRENT_BUF_SIZE);

        if (n == 0) {
            break;
        }

        u64 off = 0;
        while (off < n) {
            sys::LinuxDirent64Header const *header =
                (sys::LinuxDirent64Header const *)(dirent_buf + off);
            u64 const reclen = (u64)header->d_reclen;
            assert(reclen >= NAME_OFFSET);
            assert(reclen <= n - off);

            u8 const *name = dirent_buf + off + NAME_OFFSET;
            u64 const name_len = dirent_name_len_(name, reclen - NAME_OFFSET);
            bool const is_regular = header->d_type == sys::DT_REG ||
                                    header->d_type == sys::DT_UNKNOWN;
            if (is_regular && name_len != U64_MAX &&
                is_hash_name_(name, name_len)) {
                for (u64 i = 0; i < 16; i++) {
                    path_buf[base_path_len + i] = name[i];
                }
                path_buf[base_path_len + 16] = 0;

                Slice<u8> const path_slice = Slice<u8>::init_unsafe(
                    path_buf, add_unsafe_u64(base_path_len, 17));
                SliceMut<u8> path_copy;
                assert_with_trace(
                    AllocStatus::Ok ==
                        tmp_alloc->copy_from(&err_bt, path_slice, &path_copy),
                    &err_bt);
                CString const path =
                    CString::init_unsafe((char const *)path_copy.ptr());
                assert_with_trace(
                    ListPushStatus::Ok == paths.push(&err_bt, path), &err_bt);
            }

            off = add_unsafe_u64(off, reclen);
        }
        assert(off == n);
    }

    assert_with_trace(sys::CloseStatus::Ok == sys::close(&err_bt, dir_fd),
                      &err_bt);

    u64 const n_paths = paths.n_written();
    if (n_paths == 0) {
        return Slice<Slice<u8>>::init_dangling();
    }

    bool arith_overflow = false;
    u64 const headers_bytes =
        mul_u64(n_paths, (u64)sizeof(Slice<u8>), &arith_overflow);
    u64 const headers_cap =
        align_up_u64(headers_bytes, u64{1} << 12, &arith_overflow);
    u64 const data_bytes = mul_u64(n_paths, INPUT_SIZE_, &arith_overflow);
    u64 const total_bytes = add_u64(headers_cap, data_bytes, &arith_overflow);
    assert(!arith_overflow);

    u8 *mem = nullptr;
    assert_with_trace(
        page_alloc::AllocStatus::Ok ==
            page_alloc::alloc_4kb(&err_bt, total_bytes, &mem),
        &err_bt);
    assert(mem != nullptr);

    Slice<u8> *headers = (Slice<u8> *)mem;
    u8 *data = mem + headers_cap;
    u64 out_len = 0;

    Slice<CString> const path_list = paths.written();
    for (u64 i = 0; i < path_list.len(); i++) {
        CString const path = path_list.read_unsafe(i);

        i32 fd = -1;
        if (sys::OpenStatus::Ok !=
            sys::open(nullptr, path.ptr(), sys::O_RDONLY, 0, &fd)) {
            continue;
        }

        u8 *const out_ptr = &data[out_len * INPUT_SIZE_];
        SliceMut<u8> const out =
            SliceMut<u8>::init_unsafe(out_ptr, INPUT_SIZE_);
        bool exact_size = false;
        if (io::ReadAllStatus::Ok == io::read_all(nullptr, fd, out)) {
            u8 extra = 0;
            u64 n_extra = 0;
            exact_size =
                sys::ReadStatus::Ok ==
                    sys::read(nullptr, fd, &extra, 1, &n_extra) &&
                n_extra == 0;
        }

        assert_with_trace(sys::CloseStatus::Ok == sys::close(&err_bt, fd),
                          &err_bt);

        if (!exact_size) {
            continue;
        }

        u64 const hash = rapidhash_v3::hash(out.as_const(), 0);
        u8 hash_buf[16];
        Fmt hash_builder =
            Fmt::init(SliceMut<u8>::init_unsafe(hash_buf, sizeof(hash_buf)));
        bool hash_overflow = false;
        hash_builder.push_u64_hex(hash, &hash_overflow);
        assert(!hash_overflow);
        assert(hash_builder.n_written() == 16);

        Slice<u8> const path_slice = path.as_slice();
        assert(path_slice.len() >= 16);
        Slice<u8> const name =
            path_slice.slice_unsafe(sub_unsafe_u64(path_slice.len(), 16), 16);

        bool matches = true;
        for (u64 j = 0; j < 16; j++) {
            if (name.read_unsafe(j) != hash_buf[j]) {
                matches = false;
                break;
            }
        }
        if (!matches) {
            continue;
        }

        headers[out_len] = Slice<u8>::init_unsafe(out_ptr, INPUT_SIZE_);
        out_len = add_unsafe_u64(out_len, 1);
    }

    if (out_len == 0) {
        assert_with_trace(
            page_alloc::FreeStatus::Ok ==
                page_alloc::free(&err_bt, mem, total_bytes),
            &err_bt);
        return Slice<Slice<u8>>::init_dangling();
    }

    return Slice<Slice<u8>>::init_unsafe(headers, out_len);
}

} // namespace fuzz

} // namespace zx
