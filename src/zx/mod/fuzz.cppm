export module zx:fuzz;
import :io;
import :def;
import :slice;
import :arith;
import :assert;
import :rapidhash_v3;
import :fmt;
import :backtrace;
import :sys;
import :alloc;
import :list;
import :checked_strlen;
import :hex;
import :panic;
import :xoshiro256;

export namespace zx {

namespace fuzz {

struct Input {
    Slice<u8> m_knobs;
    SliceMut<u8> m_limits;
    u64 m_offset;
    bool m_is_crash_input;

    // Should only be used by the fuzz engine
    static inline Input init_(Slice<u8> knobs, SliceMut<u8> limits,
                              bool is_crash_input) {
        assert(knobs.len() == limits.len());

        return Input{
            .m_knobs = knobs,
            .m_limits = limits,
            .m_offset = 0,
            .m_is_crash_input = is_crash_input,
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
            if (this->m_is_crash_input) {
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

struct Params {
    // From main()
    i32_c argc;
    i8_c **argv;
    i8_c **envp;
    // User provided context, passed to user callbacks.
    void *usr_ctx;
    // Callbacks that implement the fuzz target:
    // Called on each iteration to construct the user defined input based on the
    // fuzz::Input
    void (*make_input)(void *usr_ctx, Input *input);
    // Called on each iteration to run the code that is being tested. Code
    // coverage is only collected while this function is running.
    void (*target)(void *usr_ctx);
};

[[noreturn]] void entry(Params params);

// Used by panic_handler to save the crashing fuzz input.
void save_crashing_input_();

} // namespace fuzz

namespace fuzz_ {

constexpr u64 FUZZ_INPUT_SIZE = u64{1} << 12;

constexpr u64 STATE_SERIALIZED_SIZE = FUZZ_INPUT_SIZE + sizeof(u64);

enum class [[nodiscard]] SerializeStateStatus : u8_c {
    Ok = 0,
    InvalidInputSize,
    InvalidOutputSize,
    InputOutputOverlap,
    UnexpectedErr,
};

inline SerializeStateStatus serialize_state(Backtrace *_Nullable err_bt,
                                            Slice<u8> fuzz_input,
                                            SliceMut<u8> out) {
    if (fuzz_input.len() != FUZZ_INPUT_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InvalidInputSize;
    }

    if (out.len() != STATE_SERIALIZED_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InvalidOutputSize;
    }

    if (out.as_const().is_overlapping(fuzz_input)) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InputOutputOverlap;
    }

    // Safe to do the memcpy since we know there is no overlap
    out.slice_unsafe(0, FUZZ_INPUT_SIZE).memcpy_from_unsafe(fuzz_input);

    u64 const checksum = rapidhash_v3::hash(fuzz_input, 0);
    // Safe to do the memcpy since we know there is no overlap
    out.slice_unsafe(FUZZ_INPUT_SIZE, sizeof(checksum))
        .memcpy_from_unsafe(Slice<u8>::init_from_ptr_unsafe(&checksum));

    return SerializeStateStatus::Ok;
}

enum class [[nodiscard]] DeserializeStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    InvalidSize,
    BadChecksum,
    UnexpectedErr,
};

inline DeserializeStateStatus
deserialize_state(Backtrace *_Nullable err_bt, Slice<u8> data, Slice<u8> *out) {
    if (out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::Nullptr;
    }

    if (data.len() != STATE_SERIALIZED_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidSize;
    }

    Slice<u8> fuzz_input;
    if (data.slice(err_bt, 0, FUZZ_INPUT_SIZE, &fuzz_input) != SliceStatus::Ok)
        [[unlikely]] {
        return DeserializeStateStatus::InvalidSize;
    }

    u64 checksum = 0;
    if (SliceMut<u8>::init_from_ptr_unsafe(&checksum).memcpy_from(
            err_bt, data.slice_unsafe(FUZZ_INPUT_SIZE, sizeof(checksum))) !=
        SliceMemcpyStatus::Ok) [[unlikely]] {
        return DeserializeStateStatus::UnexpectedErr;
    }

    u64 const actual_checksum = rapidhash_v3::hash(fuzz_input, 0);
    if (actual_checksum != checksum) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::BadChecksum;
    }

    *out = fuzz_input;
    return DeserializeStateStatus::Ok;
}

enum class [[nodiscard]] LoadStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    NotFound,
    ReadFail,
    Corrupt,
};

inline LoadStateStatus load_state(Backtrace *_Nullable err_bt, Alloc *alloc,
                                  CString path, Slice<u8> *out) {
    if (alloc == nullptr || out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadStateStatus::Nullptr;
    }

    u64 const initial_offset = alloc->offset();

    SliceMut<u8> file_contents;
    io::ReadFileStatus const read_status =
        io::read_file(err_bt, path, 16, alloc, &file_contents);
    if (read_status != io::ReadFileStatus::Ok) [[unlikely]] {
        if (read_status == io::ReadFileStatus::NotFound) {
            return LoadStateStatus::NotFound;
        }
        return LoadStateStatus::ReadFail;
    }

    DeserializeStateStatus const deserialize_status =
        deserialize_state(err_bt, file_contents.as_const(), out);
    if (deserialize_status != DeserializeStateStatus::Ok) [[unlikely]] {
        assert_dev(AllocResizeStatus::Ok ==
                   alloc->resize(err_bt, initial_offset));
        return LoadStateStatus::Corrupt;
    }

    return LoadStateStatus::Ok;
}

enum class [[nodiscard]] StoreStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    PathTooLong,
    SerializeFail,
    WriteFail,
};

inline StoreStateStatus store_state(Backtrace *_Nullable err_bt,
                                    Xoshiro256 *rand, CString path,
                                    Slice<u8> fuzz_input) {
    if (rand == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return StoreStateStatus::Nullptr;
    }

    u8 buf[STATE_SERIALIZED_SIZE];
    __builtin_memset(buf, 0, sizeof(buf));

    SerializeStateStatus const serialize_status = serialize_state(
        err_bt, fuzz_input, SliceMut<u8>::init_unsafe(buf, sizeof(buf)));
    if (serialize_status != SerializeStateStatus::Ok) [[unlikely]] {
        return StoreStateStatus::SerializeFail;
    }

    u8 temp_path_buf[4096];
    __builtin_memset(temp_path_buf, 0, sizeof(temp_path_buf));
    Fmt temp_path_fmt = Fmt::init(
        SliceMut<u8>::init_unsafe(temp_path_buf, sizeof(temp_path_buf)));
    bool path_overflow = false;
    temp_path_fmt.push_str(path.as_slice(), &path_overflow);
    temp_path_fmt.push_char('.', &path_overflow);
    u64 const rand_val = rand->next();
    temp_path_fmt.push_hex_bytes(
        Slice<u8>::init_from_ptr_unsafe<u64>(&rand_val), &path_overflow);
    temp_path_fmt.push_cstr_unsafe(".tmp", &path_overflow);
    temp_path_fmt.push_char('\0', &path_overflow);
    if (path_overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return StoreStateStatus::PathTooLong;
    }

    CString const temp_path =
        CString::init_unsafe((char const *)temp_path_fmt.written().ptr());
    assert(temp_path.len() == sub_unsafe_u64(temp_path_fmt.n_written(), 1));

    io::WriteFileStatus const write_status = io::write_file(
        err_bt, temp_path, Slice<u8>::init_unsafe(buf, sizeof(buf)));
    if (write_status != io::WriteFileStatus::Ok) [[unlikely]] {
        sys::UnlinkAtStatus const unlink_status =
            sys::unlinkat(nullptr, sys::AT_FDCWD, temp_path.ptr(), 0);
        assert_dev(unlink_status == sys::UnlinkAtStatus::Ok ||
                   unlink_status == sys::UnlinkAtStatus::ENoEnt);
        return StoreStateStatus::WriteFail;
    }

    sys::RenameAt2Status const rename_status = sys::renameat2(
        err_bt, sys::AT_FDCWD, temp_path.ptr(), sys::AT_FDCWD, path.ptr(), 0);
    if (rename_status != sys::RenameAt2Status::Ok) [[unlikely]] {
        sys::UnlinkAtStatus const unlink_status =
            sys::unlinkat(nullptr, sys::AT_FDCWD, temp_path.ptr(), 0);
        assert_dev(unlink_status == sys::UnlinkAtStatus::Ok ||
                   unlink_status == sys::UnlinkAtStatus::ENoEnt);
        return StoreStateStatus::WriteFail;
    }

    return StoreStateStatus::Ok;
}

enum class [[nodiscard]] HashFileStatus : u8_c {
    Ok = 0,
    Nullptr,
    NotFound,
    ReadFail,
    UnexpectedErr,
};

inline HashFileStatus hash_file(Backtrace *_Nullable err_bt, Alloc *alloc,
                                CString path, u64 *out) {
    if (out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return HashFileStatus::Nullptr;
    }

    // Set it to garbage here in case we error out before finishing the
    // function.
    *out = U64_MAX;

    if (alloc == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return HashFileStatus::Nullptr;
    }

    u64 const initial_offset = alloc->offset();

    SliceMut<u8> file_contents;
    io::ReadFileStatus const read_status =
        io::read_file(err_bt, path, 16, alloc, &file_contents);
    if (read_status != io::ReadFileStatus::Ok) [[unlikely]] {
        if (read_status == io::ReadFileStatus::NotFound) {
            return HashFileStatus::NotFound;
        }
        return HashFileStatus::ReadFail;
    }

    u64 const hash = rapidhash_v3::hash(file_contents.as_const(), 0);

    AllocResizeStatus const resize_status =
        alloc->resize(err_bt, initial_offset);
    if (resize_status != AllocResizeStatus::Ok) [[unlikely]] {
        return HashFileStatus::UnexpectedErr;
    }

    *out = hash;
    return HashFileStatus::Ok;
}

struct Stats {
    u64 num_iters;
    u64 max_knob_depth;
    u64 make_input_ms;
    u64 target_ms;
};

inline void write_stats(Backtrace *_Nullable err_bt, Slice<u8> fuzz_path,
                        Stats const *stats, u64 elapsed_nanos) {
    assert(stats != nullptr);

    u8 path_buf[4096];
    __builtin_memset(path_buf, 0, sizeof(path_buf));
    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(path_buf, sizeof(path_buf)));
    bool path_overflow = false;

    path_builder.push_str(fuzz_path, &path_overflow);

    assert(fuzz_path.len() > 0);
    // Has to be an absolute path.
    assert(fuzz_path.read_unsafe(0) == '/');
    if (fuzz_path.read_last_unsafe() != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("stats", &path_overflow);
    path_builder.push_char('\0', &path_overflow);
    assert(!path_overflow);

    CString const path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    assert(path.len() == sub_unsafe_u64(path_builder.n_written(), 1));

    u64 iterations_per_second = 0;
    if (elapsed_nanos > 0) {
        constexpr u64 NANOS_PER_SECOND = 1'000'000'000;
        bool overflow = false;
        u64 const numerator =
            mul_u64(stats->num_iters, NANOS_PER_SECOND, &overflow);
        iterations_per_second =
            overflow ? U64_MAX : div_unsafe_u64(numerator, elapsed_nanos);
    }

    u8 stats_buf[1024];
    __builtin_memset(stats_buf, 0, sizeof(stats_buf));
    Fmt stats_fmt =
        Fmt::init(SliceMut<u8>::init_unsafe(stats_buf, sizeof(stats_buf)));
    bool stats_overflow = false;

    stats_fmt.push_cstr_unsafe("Total iterations = ", &stats_overflow);
    stats_fmt.push_u64(stats->num_iters, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Iterations per second = ", &stats_overflow);
    stats_fmt.push_u64(iterations_per_second, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Total time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(elapsed_nanos / 1'000'000, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Max knob depth = ", &stats_overflow);
    stats_fmt.push_u64(stats->max_knob_depth, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Make input time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(stats->make_input_ms, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Target time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(stats->target_ms, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);
    assert(!stats_overflow);

    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(err_bt, path, stats_fmt.written()),
                      err_bt);
}

inline void save_crashing_input_impl(Backtrace *_Nullable err_bt,
                                     Slice<u8> fuzz_path,
                                     Slice<u8> fuzz_input) {
    assert(fuzz_input.len() == FUZZ_INPUT_SIZE);

    u8 fmt_buf[4096];
    __builtin_memset(fmt_buf, 0, sizeof(fmt_buf));

    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(fmt_buf, sizeof(fmt_buf)));

    bool path_overflow = false;

    path_builder.push_str(fuzz_path, &path_overflow);

    assert(fuzz_path.len() > 0);
    // Has to be an absolute path.
    assert(fuzz_path.read_unsafe(0) == '/');
    u8 const last = fuzz_path.read_last_unsafe();
    if (last != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("crash", &path_overflow);
    path_builder.push_char('\0', &path_overflow);
    assert(!path_overflow);

    CString const crash_dir =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    sys::MkdirAtStatus const mkdir_status =
        sys::mkdirat(err_bt, sys::AT_FDCWD, crash_dir.ptr(), sys::S_IRWXU);
    assert_with_trace(mkdir_status == sys::MkdirAtStatus::Ok ||
                          mkdir_status == sys::MkdirAtStatus::EExist,
                      err_bt);

    u64 const crash_dir_len = sub_unsafe_u64(path_builder.n_written(), 1);
    path_builder.resize(crash_dir_len, &path_overflow);
    assert(!path_overflow);
    path_builder.push_char('/', &path_overflow);

    u64 const hash = rapidhash_v3::hash(fuzz_input, 0);
    path_builder.push_hex_bytes(Slice<u8>::init_from_ptr_unsafe<u64>(&hash),
                                &path_overflow);

    path_builder.push_char('\0', &path_overflow);

    assert(!path_overflow);

    CString const path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    assert(add_unsafe_u64(path.len(), 1) == path_builder.n_written());

    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(err_bt, path, fuzz_input),
                      err_bt);
}

inline Slice<Slice<u8>> load_crashing_inputs(Backtrace *_Nullable err_bt,
                                             Alloc *alloc,
                                             Slice<u8> fuzz_path) {
    assert(alloc != nullptr);

    u8 fmt_buf[4096];
    __builtin_memset(fmt_buf, 0, sizeof(fmt_buf));

    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(fmt_buf, sizeof(fmt_buf)));

    bool path_overflow = false;

    path_builder.push_str(fuzz_path, &path_overflow);

    assert(fuzz_path.len() > 0);
    // Has to be an absolute path.
    assert(fuzz_path.read_unsafe(0) == '/');
    u8 const last = fuzz_path.read_last_unsafe();
    if (last != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("crash/", &path_overflow);
    assert(!path_overflow);

    Slice<u8> const crash_dir_path = path_builder.written();

    path_builder.push_char('\0', &path_overflow);
    assert(!path_overflow);

    i32 dir_fd = -1;
    sys::OpenStatus const open_status =
        sys::open(err_bt, crash_dir_path.ptr(),
                  sys::O_RDONLY | sys::O_DIRECTORY, 0, &dir_fd);
    if (sys::OpenStatus::ENoEnt == open_status) {
        // Nothing has crashed yet.
        return Slice<Slice<u8>>::init_dangling();
    }
    assert_with_trace(sys::OpenStatus::Ok == open_status, err_bt);

    constexpr u64 MAX_CRASHING_INPUTS = 1024;

    SliceMut<Slice<u8>> list_mem;
    assert_with_trace(
        AllocStatus::Ok ==
            alloc->alloc<Slice<u8>>(err_bt, MAX_CRASHING_INPUTS, &list_mem),
        err_bt);
    List<Slice<u8>> crashing_inputs = List<Slice<u8>>::init(list_mem);

    constexpr u64 DIR_BUF_LEN = 4096;
    alignas(alignof(sys::LinuxDirent64Header)) u8 dir_buf[DIR_BUF_LEN];

    while (true) {
        u64 n_read = 0;
        assert_with_trace(
            sys::GetDents64Status::Ok ==
                sys::getdents64(err_bt, dir_fd, dir_buf, DIR_BUF_LEN, &n_read),
            err_bt);
        if (n_read == 0) {
            break;
        }

        assert(n_read <= DIR_BUF_LEN);

        u64 off = 0;
        while (off < n_read) {
            if (crashing_inputs.n_written() == MAX_CRASHING_INPUTS)
                [[unlikely]] {
                io::eprint_lossy("The persistent fuzz directory has too many "
                                 "files. Run `zxbs clean`.\n");
                panic();
            }

            assert(off < DIR_BUF_LEN);
            sys::LinuxDirent64Header const *header =
                (sys::LinuxDirent64Header const *)(dir_buf + off);

            u64 const reclen = header->d_reclen;
            assert(reclen >= sys::LINUX_DIRENT64_HEADER_SIZE);
            assert(reclen <= sub_unsafe_u64(n_read, off));

            u64 name_offset =
                add_unsafe_u64(off, sys::LINUX_DIRENT64_HEADER_SIZE);

            assert(name_offset < DIR_BUF_LEN);
            u8 const *name = &dir_buf[name_offset];

            u64 const name_max =
                sub_unsafe_u64(reclen, sys::LINUX_DIRENT64_HEADER_SIZE);
            u64 name_len = 0;
            assert_with_trace(
                CheckedStrlenStatus::Ok ==
                    checked_strlen(err_bt, name, name_max, &name_len),
                err_bt);

            off = add_unsafe_u64(off, reclen);

            if (header->d_type != sys::DT_REG) {
                continue;
            }

            u64 const crash_path_len =
                sub_unsafe_u64(path_builder.n_written(), 1);
            path_builder.resize(crash_path_len, &path_overflow);
            assert(!path_overflow);
            u64 const path_offset = path_builder.n_written();

            path_builder.push_str(Slice<u8>::init_unsafe(name, name_len),
                                  &path_overflow);
            path_builder.push_char('\0', &path_overflow);
            assert(!path_overflow);

            CString const file_path = CString::init_unsafe(
                (char const *)path_builder.written().ptr());

            SliceMut<u8> file_contents;
            assert_with_trace(
                io::ReadFileStatus::Ok ==
                    io::read_file(err_bt, file_path, 1, alloc, &file_contents),
                err_bt);

            path_builder.resize(path_offset, &path_overflow);
            assert(!path_overflow);
            path_builder.push_char('\0', &path_overflow);
            assert(!path_overflow);

            if (file_contents.len() != FUZZ_INPUT_SIZE) {
                continue;
            }

            // The saved filename is the lowercase hex encoding of the hash.
            if (name_len != 16) {
                continue;
            }

            u64 decoded_hash = 0;
            u64 hash_decode_offset = 0;
            if (hex::DecodeStatus::Ok !=
                hex::decode(nullptr, Slice<u8>::init_unsafe(name, name_len),
                            SliceMut<u8>::init_from_ptr_unsafe(&decoded_hash),
                            &hash_decode_offset)) {
                continue;
            }
            assert(hash_decode_offset == 8);

            u64 const hash = rapidhash_v3::hash(file_contents.as_const(), 0);
            if (hash != decoded_hash) {
                continue;
            }

            assert_with_trace(
                ListPushStatus::Ok ==
                    crashing_inputs.push(err_bt, file_contents.as_const()),
                err_bt);
        }
    }

    assert_with_trace(sys::CloseStatus::Ok == sys::close(err_bt, dir_fd),
                      err_bt);

    return crashing_inputs.written();
}

} // namespace fuzz_

} // namespace zx
