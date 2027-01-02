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
import :cursor;
import :fuzz_knob_group;
import :murmur2_64;

export namespace zx {

namespace fuzz {

struct Input {
    Slice<u8> m_knobs;
    SliceMut<u8> m_limits;
    u64 m_offset;

    // Should only be used by the fuzz engine
    static inline Input init_(Slice<u8> knobs, SliceMut<u8> limits) {
        assert(knobs.len() == limits.len());
        return Input{
            .m_knobs = knobs,
            .m_limits = limits,
            .m_offset = 0,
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

        u64 const offset = this->m_offset;

        // Fuzz target read too much input, it should be re-designed so it
        // doesn't read so much.
        assert(offset < this->m_knobs.len());

        u8 const out = this->m_knobs.read_unsafe(offset);
        this->m_limits.write_unsafe(offset, limit);

        this->m_offset = add_unsafe_u64(offset, 1);
        return mod_unsafe_u8(out, limit);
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

enum class [[nodiscard]] SaveCrashingInputStatus : u8_c {
    Ok = 0,
    Fail,
};

// Used by panic_handler to save the crashing fuzz input.
SaveCrashingInputStatus save_crashing_input_(Backtrace *_Nullable err_bt);

} // namespace fuzz

namespace fuzz_ {

constexpr u64 FUZZ_INPUT_SIZE = u64{1} << 12;

struct PersistedState {
    SliceMut<u8> fuzz_input;
    // Current knob group that is selected at level i.
    SliceMut<u8> current_knob_group;
    KnobGroups knob_groups;
    // Dynamically sized. Serialized as <u32 length> + <content>.
    SliceMut<u32> global_hit_map;
    // We execute the fuzz target while grouping. These executions might make a
    // new discovery. We collect the values that caused a discovery while
    // grouping to this bitset.
    //
    // After grouping is done, we backtrack on these one by one. We may exit the
    // fuzzing and store state between these runs so we need to persist this
    // bitset in order to be able continue from where we left off.
    u256 discovery_bitset;
    // Number of time that the engine exhausted level 0 and did randomized
    // reset. We persist this because it is interesting to keep tract of how
    // many resets a fuzzer has gone through after being first started.
    u64 n_resets;
    // Current level the engine is exploring.
    u32 current_level;
};

enum class [[nodiscard]] SerializeStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    WriteFail,
    InvalidState,
};

inline SerializeStateStatus serialize_state(Backtrace *_Nullable err_bt,
                                            PersistedState const *state,
                                            WriteCursor *out) {
    if (out == nullptr || state == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::Nullptr;
    }

    if (state->fuzz_input.len() != FUZZ_INPUT_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InvalidState;
    }

    if (state->current_knob_group.len() != FUZZ_INPUT_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InvalidState;
    }

    if (state->current_level >= FUZZ_INPUT_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InvalidState;
    }

    bool overflow = false;
    u32 const global_hit_map_len =
        u64_to_u32(state->global_hit_map.len(), &overflow);
    if (overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InvalidState;
    }

    u64 const initial_offset = out->offset();

    if (WriteCursor::Status::Ok !=
        out->write_buf(err_bt, state->fuzz_input.as_const())) [[unlikely]] {
        return SerializeStateStatus::WriteFail;
    }

    if (WriteCursor::Status::Ok !=
        out->write_buf(err_bt, state->current_knob_group.as_const()))
        [[unlikely]] {
        return SerializeStateStatus::WriteFail;
    }

    KnobGroups::SerializeStatus const knob_groups_status =
        state->knob_groups.serialize(err_bt, out);
    if (KnobGroups::SerializeStatus::Ok != knob_groups_status) [[unlikely]] {
        return SerializeStateStatus::WriteFail;
    }

    if (WriteCursor::Status::Ok != out->write<u32>(err_bt, global_hit_map_len))
        [[unlikely]] {
        return SerializeStateStatus::WriteFail;
    }

    if (WriteCursor::Status::Ok !=
        out->write_buf(err_bt,
                       state->global_hit_map.as_const().cast_static<u8>()))
        [[unlikely]] {
        return SerializeStateStatus::WriteFail;
    }

    if (WriteCursor::Status::Ok !=
        out->write<u256>(err_bt, state->discovery_bitset)) [[unlikely]] {
        return SerializeStateStatus::WriteFail;
    }

    if (WriteCursor::Status::Ok != out->write<u64>(err_bt, state->n_resets))
        [[unlikely]] {
        return SerializeStateStatus::WriteFail;
    }

    if (WriteCursor::Status::Ok !=
        out->write<u32>(err_bt, state->current_level)) [[unlikely]] {
        return SerializeStateStatus::WriteFail;
    }

    Slice<u8> const written = out->buf().as_const().slice_unsafe(
        initial_offset, sub_unsafe_u64(out->offset(), initial_offset));
    u64 const checksum = rapidhash_v3::hash(written, 0);

    if (WriteCursor::Status::Ok != out->write<u64>(err_bt, checksum))
        [[unlikely]] {
        return SerializeStateStatus::WriteFail;
    }

    return SerializeStateStatus::Ok;
}

enum class [[nodiscard]] DeserializeStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    InvalidInput,
    InvalidChecksum,
};

inline DeserializeStateStatus deserialize_state(Backtrace *_Nullable err_bt,
                                                Cursor *input,
                                                PersistedState *out) {
    if (input == nullptr || out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::Nullptr;
    }

    if (out->fuzz_input.len() != FUZZ_INPUT_SIZE ||
        out->current_knob_group.len() != FUZZ_INPUT_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidInput;
    }

    u64 const initial_offset = input->offset();

    Slice<u8> fuzz_input_bytes;
    if (Cursor::Status::Ok != input->read_buf(err_bt, FUZZ_INPUT_SIZE,
                                              &fuzz_input_bytes)) [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    if (SliceMemcpyStatus::Ok !=
        out->fuzz_input.memcpy_from(err_bt, fuzz_input_bytes)) [[unlikely]] {
        return DeserializeStateStatus::UnexpectedErr;
    }

    Slice<u8> current_knob_group_bytes;
    if (Cursor::Status::Ok !=
        input->read_buf(err_bt, FUZZ_INPUT_SIZE, &current_knob_group_bytes))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    if (SliceMemcpyStatus::Ok !=
        out->current_knob_group.memcpy_from(err_bt, current_knob_group_bytes))
        [[unlikely]] {
        return DeserializeStateStatus::UnexpectedErr;
    }

    KnobGroups::DeserializeStatus const knob_groups_status =
        KnobGroups::deserialize(err_bt, input, &out->knob_groups);
    if (KnobGroups::DeserializeStatus::Ok != knob_groups_status) [[unlikely]] {
        if (knob_groups_status == KnobGroups::DeserializeStatus::InvalidInput)
            [[unlikely]] {
            return DeserializeStateStatus::InvalidInput;
        }
        return DeserializeStateStatus::UnexpectedErr;
    }

    u32 global_hit_map_len = 0;
    if (Cursor::Status::Ok != input->read<u32>(err_bt, &global_hit_map_len))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    if (global_hit_map_len != out->global_hit_map.len()) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidInput;
    }

    u64 const global_hit_map_size =
        mul_unsafe_u64(global_hit_map_len, sizeof(u32));
    Slice<u8> global_hit_map_bytes;
    if (Cursor::Status::Ok !=
        input->read_buf(err_bt, global_hit_map_size, &global_hit_map_bytes))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    if (SliceMemcpyStatus::Ok !=
        out->global_hit_map.cast_static<u8>().memcpy_from(
            err_bt, global_hit_map_bytes)) [[unlikely]] {
        return DeserializeStateStatus::UnexpectedErr;
    }

    u256 discovery_bitset;
    if (Cursor::Status::Ok != input->read<u256>(err_bt, &discovery_bitset))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    u64 n_resets;
    if (Cursor::Status::Ok != input->read<u64>(err_bt, &n_resets))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    u32 current_level;
    if (Cursor::Status::Ok != input->read<u32>(err_bt, &current_level))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    if (current_level >= FUZZ_INPUT_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidInput;
    }

    u64 const checksum_offset = input->offset();
    u64 expected_checksum = 0;
    if (Cursor::Status::Ok != input->read<u64>(err_bt, &expected_checksum))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    Slice<u8> const content = input->buf().slice_unsafe(
        initial_offset, sub_unsafe_u64(checksum_offset, initial_offset));
    u64 const got_checksum = rapidhash_v3::hash(content, 0);

    if (expected_checksum != got_checksum) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidChecksum;
    }

    *out = PersistedState{
        .fuzz_input = out->fuzz_input,
        .current_knob_group = out->current_knob_group,
        .knob_groups = out->knob_groups,
        .global_hit_map = out->global_hit_map,
        .discovery_bitset = discovery_bitset,
        .n_resets = n_resets,
        .current_level = current_level,
    };

    return DeserializeStateStatus::Ok;
}

enum class [[nodiscard]] ValidateStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    InvalidState,
};

inline ValidateStateStatus
validate_persisted_state(Backtrace *_Nullable err_bt,
                         PersistedState const *state) {
    if (state == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return ValidateStateStatus::Nullptr;
    }

    if (state->fuzz_input.len() != FUZZ_INPUT_SIZE ||
        state->current_knob_group.len() != FUZZ_INPUT_SIZE ||
        state->current_level >= FUZZ_INPUT_SIZE ||
        state->knob_groups.level_capacity() != FUZZ_INPUT_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return ValidateStateStatus::InvalidState;
    }

    u32 const n_levels = state->knob_groups.len();
    if (n_levels != state->current_level &&
        n_levels != add_unsafe_u32(state->current_level, 1)) [[unlikely]] {
        Backtrace::collect(err_bt);
        return ValidateStateStatus::InvalidState;
    }
    if (n_levels > state->knob_groups.m_ends.len()) [[unlikely]] {
        Backtrace::collect(err_bt);
        return ValidateStateStatus::InvalidState;
    }

    u32 prev_end = 0;
    for (u32 level = 0; level < n_levels; level++) {
        u32 const end = state->knob_groups.m_ends.read_unsafe(level);
        if (end <= prev_end ||
            end > state->knob_groups.m_storage.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return ValidateStateStatus::InvalidState;
        }

        u32 const n_groups = sub_unsafe_u32(end, prev_end);
        if (n_groups > U8_MAX) [[unlikely]] {
            Backtrace::collect(err_bt);
            return ValidateStateStatus::InvalidState;
        }

        u256 values_union = 0;
        for (u32 group_idx = prev_end; group_idx < end; group_idx++) {
            KnobGroup const group =
                state->knob_groups.m_storage.read_unsafe(group_idx);

            u256 const values = group.values_bitset;
            if (values == 0 ||
                (values & (u256{1} << U8_MAX)) != 0) [[unlikely]] {
                Backtrace::collect(err_bt);
                return ValidateStateStatus::InvalidState;
            }

            if ((group.backtrack_discovery_bitset & ~values) != 0)
                [[unlikely]] {
                Backtrace::collect(err_bt);
                return ValidateStateStatus::InvalidState;
            }

            if ((values_union & values) != 0) [[unlikely]] {
                Backtrace::collect(err_bt);
                return ValidateStateStatus::InvalidState;
            }
            values_union |= values;
        }

        if (values_union == 0 ||
            (values_union & (values_union + u256{1})) != 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return ValidateStateStatus::InvalidState;
        }

        prev_end = end;
    }

    for (u32 level = 0; level < n_levels; level++) {
        u32 const start =
            (level == 0) ? u32{0}
                         : state->knob_groups.m_ends.read_unsafe(level - 1);
        u32 const end = state->knob_groups.m_ends.read_unsafe(level);
        u32 const n_groups = sub_unsafe_u32(end, start);

        u8 const group_idx =
            state->current_knob_group.read_unsafe(level);
        if (group_idx >= n_groups) [[unlikely]] {
            Backtrace::collect(err_bt);
            return ValidateStateStatus::InvalidState;
        }

        if (level < state->current_level) {
            KnobGroup const group =
                state->knob_groups.m_storage.read_unsafe(
                    add_unsafe_u32(start, (u32)group_idx));
            u8 const value = state->fuzz_input.read_unsafe(level);
            if ((group.values_bitset & (u256{1} << value)) == 0)
                [[unlikely]] {
                Backtrace::collect(err_bt);
                return ValidateStateStatus::InvalidState;
            }
        }
    }

    u256 const invalid_value_bit = u256{1} << U8_MAX;
    if ((state->discovery_bitset & invalid_value_bit) != 0) [[unlikely]] {
        Backtrace::collect(err_bt);
        return ValidateStateStatus::InvalidState;
    }

    if (n_levels == state->current_level) {
        if (state->discovery_bitset != 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return ValidateStateStatus::InvalidState;
        }
    } else {
        u32 const start =
            (state->current_level == 0)
                ? u32{0}
                : state->knob_groups.m_ends.read_unsafe(
                      state->current_level - 1);
        u32 const end =
            state->knob_groups.m_ends.read_unsafe(state->current_level);

        u256 values_union = 0;
        for (u32 group_idx = start; group_idx < end; group_idx++) {
            values_union |=
                state->knob_groups.m_storage.read_unsafe(group_idx)
                    .values_bitset;
        }

        if ((state->discovery_bitset & ~values_union) != 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return ValidateStateStatus::InvalidState;
        }
    }

    return ValidateStateStatus::Ok;
}

enum class [[nodiscard]] StoreStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    PathTooLong,
    SerializeFail,
    WriteFail,
};

inline StoreStateStatus store_state(Backtrace *_Nullable err_bt,
                                    SliceMut<u8> scratch, Xoshiro256 *rand,
                                    CString path, PersistedState const *state) {
    if (rand == nullptr || state == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return StoreStateStatus::Nullptr;
    }

    WriteCursor cursor = WriteCursor::init(scratch);
    SerializeStateStatus const serialize_status =
        serialize_state(err_bt, state, &cursor);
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
    assert_dev(temp_path.len() == sub_unsafe_u64(temp_path_fmt.n_written(), 1));

    io::WriteFileStatus const write_status =
        io::write_file(err_bt, temp_path, cursor.written());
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

enum class [[nodiscard]] LoadStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    NotFound,
    ReadFail,
    BadFile,
    OutOfMemory,
};

inline LoadStateStatus load_state(Backtrace *_Nullable err_bt,
                                  SliceMut<u8> scratch, CString path,
                                  PersistedState *out) {
    if (out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadStateStatus::Nullptr;
    }

    Alloc scratch_alloc = Alloc::init(scratch);

    SliceMut<u8> file_contents;
    io::ReadFileStatus const read_status =
        io::read_file(err_bt, path, 16, &scratch_alloc, &file_contents);
    if (read_status != io::ReadFileStatus::Ok) [[unlikely]] {
        if (read_status == io::ReadFileStatus::NotFound) {
            return LoadStateStatus::NotFound;
        }
        if (read_status == io::ReadFileStatus::OutOfMemory) {
            return LoadStateStatus::OutOfMemory;
        }
        return LoadStateStatus::ReadFail;
    }

    Cursor reader = Cursor::init(file_contents.as_const());
    DeserializeStateStatus const deserialize_status =
        deserialize_state(err_bt, &reader, out);
    bool const fully_consumed = reader.is_finished();

    if (deserialize_status != DeserializeStateStatus::Ok) [[unlikely]] {
        return LoadStateStatus::BadFile;
    }

    if (!fully_consumed) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadStateStatus::BadFile;
    }

    return LoadStateStatus::Ok;
}

enum class [[nodiscard]] HashFileStatus : u8_c {
    Ok = 0,
    Nullptr,
    NotFound,
    ReadFail,
    UnexpectedErr,
};

inline void hash_file_cleanup_(i32 fd, Alloc *alloc, u64 alloc_offset) {
    assert_dev(sys::CloseStatus::Ok == sys::close(nullptr, fd));
    assert_dev(AllocResizeStatus::Ok == alloc->resize(nullptr, alloc_offset));
}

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

    i32 fd = -1;
    sys::OpenStatus const open_status =
        sys::open(err_bt, path.ptr(), sys::O_RDONLY, 0, &fd);
    if (sys::OpenStatus::Ok != open_status) [[unlikely]] {
        if (open_status == sys::OpenStatus::ENoEnt) {
            return HashFileStatus::NotFound;
        }
        return HashFileStatus::ReadFail;
    }
    if (fd == -1) [[unlikely]] {
        Backtrace::collect(err_bt);
        return HashFileStatus::UnexpectedErr;
    }

    constexpr u64 BUFFER_CAP = u64{1} << 20;

    u64 const initial_offset = alloc->offset();
    SliceMut<u8> buffer;
    AllocStatus const alloc_status =
        alloc->alloc<u8>(err_bt, BUFFER_CAP, &buffer);
    if (AllocStatus::Ok != alloc_status) [[unlikely]] {
        assert_dev(sys::CloseStatus::Ok == sys::close(nullptr, fd));
        if (alloc_status == AllocStatus::OutOfMemory) {
            return HashFileStatus::ReadFail;
        }
        return HashFileStatus::UnexpectedErr;
    }

    constexpr u64 MAX_CHUNKS = 1024;
    u64 chunk_hashes[MAX_CHUNKS];
    u64 n_chunk_hashes = 0;

    while (true) {
        u64 n_read = 0;
        sys::ReadStatus const read_status =
            sys::read(err_bt, fd, buffer.ptr(), BUFFER_CAP, &n_read);
        if (read_status != sys::ReadStatus::Ok) [[unlikely]] {
            hash_file_cleanup_(fd, alloc, initial_offset);
            return HashFileStatus::ReadFail;
        }
        if (n_read == 0) {
            break;
        }
        if (n_read > BUFFER_CAP) [[unlikely]] {
            Backtrace::collect(err_bt);
            hash_file_cleanup_(fd, alloc, initial_offset);
            return HashFileStatus::UnexpectedErr;
        }
        if (n_chunk_hashes == MAX_CHUNKS) [[unlikely]] {
            Backtrace::collect(err_bt);
            hash_file_cleanup_(fd, alloc, initial_offset);
            return HashFileStatus::UnexpectedErr;
        }

        chunk_hashes[n_chunk_hashes] =
            rapidhash_v3::hash(buffer.as_const().slice_unsafe(0, n_read), 0);
        n_chunk_hashes = add_unsafe_u64(n_chunk_hashes, 1);
    }

    sys::CloseStatus const close_status = sys::close(err_bt, fd);
    AllocResizeStatus const resize_status =
        alloc->resize(err_bt, initial_offset);
    if (resize_status != AllocResizeStatus::Ok) [[unlikely]] {
        return HashFileStatus::UnexpectedErr;
    }
    if (close_status != sys::CloseStatus::Ok) [[unlikely]] {
        return HashFileStatus::ReadFail;
    }

    Slice<u64> const all_chunk_hashes =
        Slice<u64>::init_unsafe(chunk_hashes, MAX_CHUNKS);
    *out = rapidhash_v3::hash(
        all_chunk_hashes.slice_unsafe(0, n_chunk_hashes).cast_static<u8>(), 0);
    return HashFileStatus::Ok;
}

struct Stats {
    u64 num_iters;
    u64 max_knob_depth;
    u64 make_input_ns;
    u64 target_ns;
    u64 process_coverage_ns;
    u64 grouping_ns;
    u64 backtracking_ns;
    u64 exploration_ns;
    u64 grouping_iters;
    u64 backtracking_iters;
    u64 exploration_iters;
};

enum class [[nodiscard]] WriteStatsStatus : u8_c {
    Ok = 0,
    Nullptr,
    InvalidInput,
    PathTooLong,
    WriteFail,
    UnexpectedErr,
};

inline WriteStatsStatus write_stats(Backtrace *_Nullable err_bt,
                                    Slice<u8> fuzz_path, Stats const *stats,
                                    u64 n_resets, u64 elapsed_nanos) {
    if (stats == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return WriteStatsStatus::Nullptr;
    }

    if (fuzz_path.len() == 0 || fuzz_path.read_unsafe(0) != '/') [[unlikely]] {
        Backtrace::collect(err_bt);
        return WriteStatsStatus::InvalidInput;
    }

    u8 path_buf[4096];
    __builtin_memset(path_buf, 0, sizeof(path_buf));
    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(path_buf, sizeof(path_buf)));
    bool path_overflow = false;

    path_builder.push_str(fuzz_path, &path_overflow);

    if (fuzz_path.read_last_unsafe() != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("stats", &path_overflow);
    path_builder.push_char('\0', &path_overflow);
    if (path_overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return WriteStatsStatus::PathTooLong;
    }

    CString const path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    if (path.len() != sub_unsafe_u64(path_builder.n_written(), 1))
        [[unlikely]] {
        Backtrace::collect(err_bt);
        return WriteStatsStatus::UnexpectedErr;
    }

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

    stats_fmt.push_cstr_unsafe("Resets = ", &stats_overflow);
    stats_fmt.push_u64(n_resets, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Make input time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(stats->make_input_ns / 1'000'000, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Target time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(stats->target_ns / 1'000'000, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Process coverage time (ms) = ",
                               &stats_overflow);
    stats_fmt.push_u64(stats->process_coverage_ns / 1'000'000, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Grouping time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(stats->grouping_ns / 1'000'000, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Grouping iterations = ", &stats_overflow);
    stats_fmt.push_u64(stats->grouping_iters, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Backtracking time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(stats->backtracking_ns / 1'000'000, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Backtracking iterations = ", &stats_overflow);
    stats_fmt.push_u64(stats->backtracking_iters, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Exploration time (ms) = ", &stats_overflow);
    stats_fmt.push_u64(stats->exploration_ns / 1'000'000, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);

    stats_fmt.push_cstr_unsafe("Exploration iterations = ", &stats_overflow);
    stats_fmt.push_u64(stats->exploration_iters, &stats_overflow);
    stats_fmt.push_char('\n', &stats_overflow);
    if (stats_overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return WriteStatsStatus::UnexpectedErr;
    }

    io::WriteFileStatus const write_status =
        io::write_file(err_bt, path, stats_fmt.written());
    if (io::WriteFileStatus::Ok != write_status) [[unlikely]] {
        return WriteStatsStatus::WriteFail;
    }

    return WriteStatsStatus::Ok;
}

enum class [[nodiscard]] SaveCrashingInputStatus : u8_c {
    Ok = 0,
    InvalidInput,
    PathTooLong,
    MkdirFail,
    WriteFail,
    UnexpectedErr,
};

inline SaveCrashingInputStatus
save_crashing_input_impl(Backtrace *_Nullable err_bt, CString fuzz_path,
                         Slice<u8> fuzz_input) {
    if (fuzz_input.len() != FUZZ_INPUT_SIZE || fuzz_path.len() == 0 ||
        fuzz_path.as_slice().read_unsafe(0) != '/') [[unlikely]] {
        Backtrace::collect(err_bt);
        return SaveCrashingInputStatus::InvalidInput;
    }

    u8 fmt_buf[4096];
    __builtin_memset(fmt_buf, 0, sizeof(fmt_buf));

    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(fmt_buf, sizeof(fmt_buf)));

    bool path_overflow = false;

    path_builder.push_str(fuzz_path.as_slice(), &path_overflow);

    u8 const last = fuzz_path.as_slice().read_last_unsafe();
    if (last != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("crash", &path_overflow);
    path_builder.push_char('\0', &path_overflow);
    if (path_overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SaveCrashingInputStatus::PathTooLong;
    }

    CString const crash_dir =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    if (crash_dir.len() != sub_unsafe_u64(path_builder.n_written(), 1))
        [[unlikely]] {
        Backtrace::collect(err_bt);
        return SaveCrashingInputStatus::UnexpectedErr;
    }
    sys::MkdirAtStatus const mkdir_status =
        sys::mkdirat(err_bt, sys::AT_FDCWD, crash_dir.ptr(), sys::S_IRWXU);
    if (mkdir_status != sys::MkdirAtStatus::Ok &&
        mkdir_status != sys::MkdirAtStatus::EExist) [[unlikely]] {
        return SaveCrashingInputStatus::MkdirFail;
    }

    u64 const crash_dir_len = sub_unsafe_u64(path_builder.n_written(), 1);
    path_builder.resize(crash_dir_len, &path_overflow);
    path_builder.push_char('/', &path_overflow);

    u64 const hash = rapidhash_v3::hash(fuzz_input, 0);
    path_builder.push_hex_bytes(Slice<u8>::init_from_ptr_unsafe<u64>(&hash),
                                &path_overflow);

    path_builder.push_char('\0', &path_overflow);
    if (path_overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SaveCrashingInputStatus::PathTooLong;
    }

    CString const path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    if (add_unsafe_u64(path.len(), 1) != path_builder.n_written())
        [[unlikely]] {
        Backtrace::collect(err_bt);
        return SaveCrashingInputStatus::UnexpectedErr;
    }

    io::WriteFileStatus const write_status =
        io::write_file(err_bt, path, fuzz_input);
    if (write_status != io::WriteFileStatus::Ok) [[unlikely]] {
        return SaveCrashingInputStatus::WriteFail;
    }

    return SaveCrashingInputStatus::Ok;
}

enum class [[nodiscard]] LoadCrashingInputsStatus : u8_c {
    Ok = 0,
    Nullptr,
    InvalidInput,
    PathTooLong,
    OpenFail,
    ReadFail,
    BadFile,
    TooManyFiles,
    OutOfMemory,
    UnexpectedErr,
    BadDirPath,
};

inline LoadCrashingInputsStatus
load_crashing_input_(Backtrace *_Nullable err_bt, Alloc *alloc,
                     CString dir_path, io::DirEntry const *entry,
                     List<Slice<u8>> *crashing_inputs) {
    if (crashing_inputs->is_full()) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadCrashingInputsStatus::TooManyFiles;
    }

    if (entry->type != io::DirEntryType::Regular &&
        entry->type != io::DirEntryType::Unknown) {
        return LoadCrashingInputsStatus::Ok;
    }

    u64 const name_len = entry->name_len;

    // The saved filename is the lowercase hex encoding of the hash.
    if (name_len != 16) {
        return LoadCrashingInputsStatus::Ok;
    }

    u64 decoded_hash = 0;
    u64 hash_decode_offset = 0;
    if (hex::DecodeStatus::Ok !=
        hex::decode(nullptr, Slice<u8>::init_unsafe(entry->name, name_len),
                    SliceMut<u8>::init_from_ptr_unsafe(&decoded_hash),
                    &hash_decode_offset)) {
        return LoadCrashingInputsStatus::Ok;
    }

    if (hash_decode_offset != 8) [[unlikely]] {
        Backtrace::collect(err_bt);
        // We know that name_len == 16 at this point so this shouldn't happen
        // normally.
        return LoadCrashingInputsStatus::UnexpectedErr;
    }

    if (dir_path.len() == 0 || dir_path.as_slice().read_last_unsafe() != '/' ||
        dir_path.as_slice().read_unsafe(0) != '/') [[unlikely]] {
        return LoadCrashingInputsStatus::BadDirPath;
    }

    u8 fmt_buf[4096];
    __builtin_memset(fmt_buf, 0, sizeof(fmt_buf));
    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(fmt_buf, sizeof(fmt_buf)));
    bool path_overflow = false;

    path_builder.push_str(dir_path.as_slice(), &path_overflow);
    path_builder.push_str(Slice<u8>::init_unsafe(entry->name, name_len),
                          &path_overflow);
    path_builder.push_char('\0', &path_overflow);
    if (path_overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadCrashingInputsStatus::PathTooLong;
    }

    CString const file_path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    if (file_path.len() != sub_unsafe_u64(path_builder.n_written(), 1))
        [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadCrashingInputsStatus::UnexpectedErr;
    }

    u64 const alloc_initial_offset = alloc->offset();
    SliceMut<u8> file_contents;
    io::ReadFileStatus const read_status =
        io::read_file(err_bt, file_path, 1, alloc, &file_contents);
    if (io::ReadFileStatus::Ok != read_status) [[unlikely]] {
        assert_dev(AllocResizeStatus::Ok ==
                   alloc->resize(nullptr, alloc_initial_offset));
        if (read_status == io::ReadFileStatus::OutOfMemory) {
            return LoadCrashingInputsStatus::OutOfMemory;
        }
        return LoadCrashingInputsStatus::ReadFail;
    }

    if (file_contents.len() != FUZZ_INPUT_SIZE) {
        assert_dev(AllocResizeStatus::Ok ==
                   alloc->resize(nullptr, alloc_initial_offset));
        return LoadCrashingInputsStatus::Ok;
    }

    u64 const hash = rapidhash_v3::hash(file_contents.as_const(), 0);
    if (hash != decoded_hash) {
        assert_dev(AllocResizeStatus::Ok ==
                   alloc->resize(nullptr, alloc_initial_offset));
        return LoadCrashingInputsStatus::Ok;
    }

    ListPushStatus const push_status =
        crashing_inputs->push(err_bt, file_contents.as_const());
    if (ListPushStatus::Ok != push_status) [[unlikely]] {
        assert_dev(AllocResizeStatus::Ok ==
                   alloc->resize(nullptr, alloc_initial_offset));
        return LoadCrashingInputsStatus::UnexpectedErr;
    }

    return LoadCrashingInputsStatus::Ok;
}

inline void load_crashing_inputs_cleanup_(i32 dir_fd) {
    if (dir_fd != -1) {
        sys::CloseStatus const status = sys::close(nullptr, dir_fd);
        assert_dev(sys::CloseStatus::Ok == status);
    }
}

inline LoadCrashingInputsStatus
load_crashing_inputs(Backtrace *_Nullable err_bt, Alloc *alloc,
                     CString fuzz_path, Slice<Slice<u8>> *out) {
    if (alloc == nullptr || out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadCrashingInputsStatus::Nullptr;
    }

    *out = Slice<Slice<u8>>::init_dangling();

    if (fuzz_path.len() == 0 || fuzz_path.as_slice().read_unsafe(0) != '/')
        [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadCrashingInputsStatus::InvalidInput;
    }

    u8 fmt_buf[4096];
    __builtin_memset(fmt_buf, 0, sizeof(fmt_buf));

    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(fmt_buf, sizeof(fmt_buf)));

    bool path_overflow = false;

    path_builder.push_str(fuzz_path.as_slice(), &path_overflow);

    u8 const last = fuzz_path.as_slice().read_last_unsafe();
    if (last != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("crash/", &path_overflow);
    path_builder.push_char('\0', &path_overflow);

    if (path_overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadCrashingInputsStatus::PathTooLong;
    }

    CString const crash_dir_path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    if (crash_dir_path.len() != sub_unsafe_u64(path_builder.n_written(), 1))
        [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadCrashingInputsStatus::UnexpectedErr;
    }

    i32 dir_fd = -1;
    sys::OpenStatus const open_status =
        sys::open(err_bt, crash_dir_path.ptr(),
                  sys::O_RDONLY | sys::O_DIRECTORY, 0, &dir_fd);
    if (sys::OpenStatus::ENoEnt == open_status) {
        // Nothing has crashed yet.
        return LoadCrashingInputsStatus::Ok;
    }
    if (sys::OpenStatus::Ok != open_status) [[unlikely]] {
        return LoadCrashingInputsStatus::OpenFail;
    }
    if (dir_fd == -1) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadCrashingInputsStatus::UnexpectedErr;
    }

    constexpr u64 MAX_CRASHING_INPUTS = 1024;

    SliceMut<Slice<u8>> list_mem;
    AllocStatus const alloc_status =
        alloc->alloc<Slice<u8>>(err_bt, MAX_CRASHING_INPUTS, &list_mem);
    if (AllocStatus::Ok != alloc_status) [[unlikely]] {
        load_crashing_inputs_cleanup_(dir_fd);
        if (alloc_status == AllocStatus::OutOfMemory) {
            return LoadCrashingInputsStatus::OutOfMemory;
        }
        return LoadCrashingInputsStatus::UnexpectedErr;
    }
    List<Slice<u8>> crashing_inputs = List<Slice<u8>>::init(list_mem);

    alignas(alignof(sys::LinuxDirent64Header)) u8 dir_scratch_buf[4096];
    SliceMut<u8> const dir_scratch =
        SliceMut<u8>::init_unsafe(dir_scratch_buf, sizeof(dir_scratch_buf));
    io::DirIter dir_iter;
    io::DirIterStatus const dir_iter_init_status =
        io::DirIter::init(err_bt, dir_fd, dir_scratch, &dir_iter);
    if (io::DirIterStatus::Ok != dir_iter_init_status) [[unlikely]] {
        load_crashing_inputs_cleanup_(dir_fd);
        return LoadCrashingInputsStatus::UnexpectedErr;
    }

    while (true) {
        io::DirEntry entry;
        io::DirIterStatus const next_status = dir_iter.next(err_bt, &entry);
        if (io::DirIterStatus::Finished == next_status) {
            break;
        }
        if (io::DirIterStatus::Ok != next_status) [[unlikely]] {
            load_crashing_inputs_cleanup_(dir_fd);
            if (io::DirIterStatus::BadEntry == next_status) {
                return LoadCrashingInputsStatus::BadFile;
            }
            if (io::DirIterStatus::ReadFail == next_status) {
                return LoadCrashingInputsStatus::ReadFail;
            }
            return LoadCrashingInputsStatus::UnexpectedErr;
        }

        LoadCrashingInputsStatus const input_status = load_crashing_input_(
            err_bt, alloc, crash_dir_path, &entry, &crashing_inputs);
        if (LoadCrashingInputsStatus::Ok != input_status) [[unlikely]] {
            load_crashing_inputs_cleanup_(dir_fd);
            return input_status;
        }
    }

    sys::CloseStatus const close_status = sys::close(err_bt, dir_fd);
    if (sys::CloseStatus::Ok != close_status) [[unlikely]] {
        return LoadCrashingInputsStatus::UnexpectedErr;
    }

    *out = crashing_inputs.written();
    return LoadCrashingInputsStatus::Ok;
}

struct CoverageResult {
    // Kind-of-unique hash per run, used to deduplicate and group runs on a
    // level.
    u64 hash;
    // Indicates a new global coverage discovery. Means we hit something we
    // never hit before.
    bool discovery;
};

inline CoverageResult process_coverage_unsafe(SliceMut<u32> hit_map,
                                              SliceMut<u32> global_hit_map) {
    assert_dev(hit_map.len() == global_hit_map.len());

    u64 const len = hit_map.len();

    bool discovery = false;
    u64 hash = 0;
    for (u64 i = 1; i < len; i++) {
        u32 const count = hit_map.read_unsafe(i);

        if (count == 0) {
            continue;
        }

        // Doing this implements log2 bucketing on number of hits.
        // So hitting an edge 200 or 220 times means the same thing, but hitting
        // it 200 or 100 times are different.
        //
        // This is safe because we know count > 0.
        u32 const mask = shl_unsafe_u32(1, log2_u32(count));

        u32 const global = global_hit_map.read_unsafe(i);
        discovery |= ((global & mask) == 0);
        global_hit_map.write_unsafe(i, global | mask);

        // We update hash using the index of hit counter slot. This means this
        // hash isn't sensitive to different hit counts, it is only sensitive to
        // HIT/NO_HIT condition.
        //
        // We don't just mix in a 0/1 value because that would ignore the 0
        // counters in-between the non-zero ones. Mixing in the index makes the
        // hash more reliable.
        //
        // We could mix the mask in here in some way but that seems like it
        // would make the grouping of knob values more sensitive
        //   than we would like.
        hash = murmur2_64::hash_u64_with_seed(i, hash);

        // clear the counter for the next run
        hit_map.write_unsafe(i, 0);
    }

    return CoverageResult{
        .hash = hash,
        .discovery = discovery,
    };
}

} // namespace fuzz_

} // namespace zx
