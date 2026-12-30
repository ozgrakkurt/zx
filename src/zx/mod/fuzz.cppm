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

// Used by panic_handler to save the crashing fuzz input.
void save_crashing_input_();

} // namespace fuzz

namespace fuzz_ {

constexpr u64 FUZZ_INPUT_SIZE = u64{1} << 12;

struct KnobGroup {
    // Bit i is set if knob value i is in this group.
    u256 values_bitset;
    // If we are backtracking and we arrive at this group,
    // we will try all values in this group, if one of the values causes a
    // discovery then bit i in this bitmap will also be set.
    //
    // When we ascend back to the level of this group after exhausting all the
    // lower levels, we will descend back again using a value from this bitset
    // if there is one.
    u256 backtrack_discovery_bitset;
    // The coverage hash of the group as returned by process_coverage().
    u64 hash;
};
// Check that Slice<KnobGroup> isn't wasting huge amount of memory because of
// alignment.
static_assert(sizeof(u256) == 32);
// This is the crucial part, if this is 32 then we will waste space.
static_assert(alignof(u256) == 8);
static_assert(sizeof(KnobGroup) == sizeof(u64) + 2 * sizeof(u256));
static_assert(sizeof(KnobGroup) == 72);
static_assert(alignof(KnobGroup) == 8);

struct PersistedState {
    SliceMut<u8> fuzz_input;
    // Current knob group that is selected at level i.
    SliceMut<u8> current_knob_group;
    // The top level is still FUZZ_INPUT_SIZE but the inner levels are of
    // dynamic size.
    //
    // The format we use for this is 4096 * u8 values. One length per level.
    // Then we have the actual KnobGroup structures serialized using memcpy all
    // next to each other.
    SliceMut<SliceMut<KnobGroup>> groups_by_level;
    // Dynamically sized. Appended to the end of the file.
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
    UnexpectedErr,
    OutOfMemory,
    AllocFail,
    InvalidState,
};

inline void serialize_state_cleanup_(Alloc *alloc, u64 alloc_initial_offset) {
    assert_dev(AllocResizeStatus::Ok ==
               alloc->resize(nullptr, alloc_initial_offset));
}

inline SerializeStateStatus serialize_state(Backtrace *_Nullable err_bt,
                                            Alloc *alloc,
                                            PersistedState const *state,
                                            SliceMut<u8> *out) {
    if (out == nullptr || alloc == nullptr || state == nullptr) [[unlikely]] {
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

    if (state->groups_by_level.len() != FUZZ_INPUT_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InvalidState;
    }

    u8 n_groups_by_level[FUZZ_INPUT_SIZE];
    u64 n_total_groups = 0;
    for (u64 i = 0; i < state->groups_by_level.len(); i++) {
        Slice<KnobGroup> const g =
            state->groups_by_level.read_unsafe(i).as_const();

        bool overflow = false;
        u8 const n = u64_to_u8(g.len(), &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return SerializeStateStatus::InvalidState;
        }

        n_groups_by_level[i] = n;
        n_total_groups = add_unsafe_u64(n_total_groups, n);
    }

    bool overflow = false;

    // Sizes of the fixed buffers + integer fields + checksum (u64)
    constexpr u64 FIXED_SIZE = u64{FUZZ_INPUT_SIZE} * 3__wbu + sizeof(u256) +
                               sizeof(u64) + sizeof(u32) + sizeof(u64);

    u64 const global_hit_map_size =
        mul_u64(state->global_hit_map.len(), sizeof(u32), &overflow);
    u64 const groups_size =
        mul_u64(n_total_groups, sizeof(KnobGroup), &overflow);
    u64 const dyn_size = add_u64(global_hit_map_size, groups_size, &overflow);
    u64 const total_size = add_u64(dyn_size, FIXED_SIZE, &overflow);

    if (overflow) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::UnexpectedErr;
    }

    u64 const alloc_initial_offset = alloc->offset();

    switch (alloc->alloc<u8>(err_bt, total_size, out)) {
    case AllocStatus::Ok: {
        break;
    }
    case AllocStatus::OutOfMemory: {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        return SerializeStateStatus::OutOfMemory;
        break;
    }
    default: {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        return SerializeStateStatus::AllocFail;
        break;
    }
    }

    WriteCursor w = WriteCursor::init(*out);

    if (WriteCursor::Status::Ok !=
        w.write_buf(err_bt, state->fuzz_input.as_const())) [[unlikely]] {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        return SerializeStateStatus::UnexpectedErr;
    }

    if (WriteCursor::Status::Ok !=
        w.write_buf(err_bt, state->current_knob_group.as_const()))
        [[unlikely]] {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        return SerializeStateStatus::UnexpectedErr;
    }

    if (WriteCursor::Status::Ok !=
        w.write<u256>(err_bt, state->discovery_bitset)) [[unlikely]] {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        return SerializeStateStatus::UnexpectedErr;
    }

    if (WriteCursor::Status::Ok != w.write<u64>(err_bt, state->n_resets))
        [[unlikely]] {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        return SerializeStateStatus::UnexpectedErr;
    }

    if (WriteCursor::Status::Ok != w.write<u32>(err_bt, state->current_level))
        [[unlikely]] {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        return SerializeStateStatus::UnexpectedErr;
    }

    if (WriteCursor::Status::Ok !=
        w.write_buf(err_bt,
                    Slice<u8>::init_unsafe(n_groups_by_level, FUZZ_INPUT_SIZE)))
        [[unlikely]] {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        return SerializeStateStatus::UnexpectedErr;
    }

    for (u64 i = 0; i < state->groups_by_level.len(); i++) {
        Slice<u8> buf =
            state->groups_by_level.read_unsafe(i).as_const().cast_static<u8>();
        if (WriteCursor::Status::Ok != w.write_buf(err_bt, buf)) [[unlikely]] {
            serialize_state_cleanup_(alloc, alloc_initial_offset);
            return SerializeStateStatus::UnexpectedErr;
        }
    }

    if (WriteCursor::Status::Ok !=
        w.write_buf(err_bt, state->global_hit_map.as_const().cast_static<u8>()))
        [[unlikely]] {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        return SerializeStateStatus::UnexpectedErr;
    }

    u64 const checksum = rapidhash_v3::hash(w.written(), 0);

    if (WriteCursor::Status::Ok != w.write<u64>(err_bt, checksum))
        [[unlikely]] {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        return SerializeStateStatus::UnexpectedErr;
    }

    if (w.offset() != total_size || !w.is_finished()) [[unlikely]] {
        serialize_state_cleanup_(alloc, alloc_initial_offset);
        Backtrace::collect(err_bt);
        return SerializeStateStatus::UnexpectedErr;
    }

    return SerializeStateStatus::Ok;
}

enum class [[nodiscard]] DeserializeStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    OutOfMemory,
    AllocFail,
    InvalidInput,
    InvalidChecksum,
    AllocAlias,
};

inline DeserializeStateStatus
deserialize_state_alloc_status_(AllocStatus status) {
    assert_dev(AllocStatus::Ok != status);
    switch (status) {
    case AllocStatus::OutOfMemory: {
        return DeserializeStateStatus::OutOfMemory;
    }
    default: {
        return DeserializeStateStatus::AllocFail;
    }
    }
}

inline void deserialize_state_cleanup_(Alloc *alloc, Alloc *group_alloc,
                                       u64 alloc_initial_offset,
                                       u64 group_alloc_initial_offset) {
    assert_dev(AllocResizeStatus::Ok ==
               alloc->resize(nullptr, alloc_initial_offset));
    assert_dev(AllocResizeStatus::Ok ==
               group_alloc->resize(nullptr, group_alloc_initial_offset));
}

// `group_alloc_offsets` is allocated from alloc by this function, it is not
// expected for the caller to pass an allocated slice.
inline DeserializeStateStatus
deserialize_state(Backtrace *_Nullable err_bt, Slice<u8> input, Alloc *alloc,
                  Alloc *group_alloc, PersistedState *out,
                  SliceMut<u64> *group_alloc_offsets) {
    if (alloc == nullptr || out == nullptr || group_alloc_offsets == nullptr ||
        group_alloc == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::Nullptr;
    }

    if (alloc == group_alloc) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::AllocAlias;
    }

    if (input.len() <= sizeof(u64)) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidInput;
    }

    u64 const checksum_offset = sub_unsafe_u64(input.len(), sizeof(u64));
    u64 const expected_checksum =
        input.read_unaligned_unsafe<u64>(checksum_offset);
    u64 const got_checksum =
        rapidhash_v3::hash(input.slice_unsafe(0, checksum_offset), 0);

    if (expected_checksum != got_checksum) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidChecksum;
    }

    Cursor reader = Cursor::init(input.slice_unsafe(0, checksum_offset));

    Slice<u8> fuzz_input;
    if (Cursor::Status::Ok !=
        reader.read_buf(err_bt, FUZZ_INPUT_SIZE, &fuzz_input)) [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    Slice<u8> current_knob_group;
    if (Cursor::Status::Ok !=
        reader.read_buf(err_bt, FUZZ_INPUT_SIZE, &current_knob_group))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    u256 discovery_bitset;
    if (Cursor::Status::Ok != reader.read<u256>(err_bt, &discovery_bitset))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    u64 n_resets;
    if (Cursor::Status::Ok != reader.read<u64>(err_bt, &n_resets))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    u32 current_level;
    if (Cursor::Status::Ok != reader.read<u32>(err_bt, &current_level))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    if (current_level >= FUZZ_INPUT_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidInput;
    }

    Slice<u8> n_groups_by_level;
    if (Cursor::Status::Ok !=
        reader.read_buf(err_bt, FUZZ_INPUT_SIZE, &n_groups_by_level))
        [[unlikely]] {
        return DeserializeStateStatus::InvalidInput;
    }

    u64 const alloc_initial_offset = alloc->offset();
    u64 const group_alloc_initial_offset = group_alloc->offset();

    // read groups
    {
        AllocStatus const status =
            alloc->alloc<u64>(err_bt, FUZZ_INPUT_SIZE, group_alloc_offsets);
        if (AllocStatus::Ok != status) [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return deserialize_state_alloc_status_(status);
        }
    }

    SliceMut<SliceMut<KnobGroup>> groups_by_level;
    {
        AllocStatus const status = alloc->alloc<SliceMut<KnobGroup>>(
            err_bt, FUZZ_INPUT_SIZE, &groups_by_level);
        if (AllocStatus::Ok != status) [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return deserialize_state_alloc_status_(status);
        }
    }

    for (u64 i = 0; i < FUZZ_INPUT_SIZE; i++) {
        group_alloc_offsets->write_unsafe(i, group_alloc->offset());

        u8 const n = n_groups_by_level.read_unsafe(i);
        // safe obviously since this is u8 * some_small_size
        u64 const size = mul_unsafe_u64(n, sizeof(KnobGroup));

        Slice<u8> in_buf;
        if (Cursor::Status::Ok != reader.read_buf(err_bt, size, &in_buf))
            [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return DeserializeStateStatus::InvalidInput;
        }

        SliceMut<u8> grp_buf;
        AllocStatus const alloc_status = group_alloc->aligned_copy_from(
            err_bt, alignof(KnobGroup), in_buf, &grp_buf);
        if (AllocStatus::Ok != alloc_status) [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return deserialize_state_alloc_status_(alloc_status);
        }

        SliceMut<KnobGroup> group_buf;
        if (SliceCastStatus::Ok != grp_buf.cast<KnobGroup>(err_bt, &group_buf))
            [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return DeserializeStateStatus::UnexpectedErr;
        }

        if (group_buf.len() != n) [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            Backtrace::collect(err_bt);
            return DeserializeStateStatus::UnexpectedErr;
        }

        groups_by_level.write_unsafe(i, group_buf);
    }

    // read global_hit_map
    SliceMut<u32> global_hit_map;
    {
        bool overflow = false;
        u64 const global_hit_map_size =
            sub_u64(checksum_offset, reader.offset(), &overflow);
        if (overflow) [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            Backtrace::collect(err_bt);
            return DeserializeStateStatus::InvalidInput;
        }

        if (global_hit_map_size % sizeof(u32) != 0) [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return DeserializeStateStatus::InvalidInput;
        }

        Slice<u8> in_buf;
        if (Cursor::Status::Ok != reader.read_buf(err_bt, global_hit_map_size,
                                                  &in_buf)) [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return DeserializeStateStatus::UnexpectedErr;
        }

        SliceMut<u8> buf;
        AllocStatus const alloc_status =
            alloc->aligned_copy_from(err_bt, alignof(u32), in_buf, &buf);
        if (AllocStatus::Ok != alloc_status) [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return deserialize_state_alloc_status_(alloc_status);
        }

        if (SliceCastStatus::Ok != buf.cast<u32>(err_bt, &global_hit_map))
            [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return DeserializeStateStatus::UnexpectedErr;
        }
    }

    SliceMut<u8> fuzz_input_;
    {
        AllocStatus const alloc_status =
            alloc->copy_from(err_bt, fuzz_input, &fuzz_input_);
        if (AllocStatus::Ok != alloc_status) [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return deserialize_state_alloc_status_(alloc_status);
        }
    }

    SliceMut<u8> current_knob_group_;
    {
        AllocStatus const alloc_status =
            alloc->copy_from(err_bt, current_knob_group, &current_knob_group_);
        if (AllocStatus::Ok != alloc_status) [[unlikely]] {
            deserialize_state_cleanup_(alloc, group_alloc, alloc_initial_offset,
                                       group_alloc_initial_offset);
            return deserialize_state_alloc_status_(alloc_status);
        }
    }

    *out = PersistedState{
        .fuzz_input = fuzz_input_,
        .current_knob_group = current_knob_group_,
        .groups_by_level = groups_by_level,
        .global_hit_map = global_hit_map,
        .discovery_bitset = discovery_bitset,
        .n_resets = n_resets,
        .current_level = current_level,
    };

    return DeserializeStateStatus::Ok;
}

enum class [[nodiscard]] LoadStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    NotFound,
    ReadFail,
    Corrupt,
    AllocAlias,
    OutOfMemory,
};

struct LoadStateParams {
    Alloc *alloc;
    Alloc *tmp_alloc;
    Alloc *group_alloc;
    CString path;
    PersistedState *out;
    SliceMut<u64> *group_alloc_offsets;
};

inline LoadStateStatus load_state(Backtrace *_Nullable err_bt,
                                  LoadStateParams params) {
    if (params.alloc == nullptr || params.out == nullptr ||
        params.group_alloc == nullptr ||
        params.group_alloc_offsets == nullptr || params.tmp_alloc == nullptr)
        [[unlikely]] {
        Backtrace::collect(err_bt);
        return LoadStateStatus::Nullptr;
    }

    {
        bool const alloc_alias = params.alloc == params.group_alloc ||
                                 params.alloc == params.tmp_alloc ||
                                 params.group_alloc == params.tmp_alloc;
        if (alloc_alias) [[unlikely]] {
            Backtrace::collect(err_bt);
            return LoadStateStatus::AllocAlias;
        }
    }

    u64 const tmp_alloc_initial_offset = params.tmp_alloc->offset();

    SliceMut<u8> file_contents;
    io::ReadFileStatus const read_status = io::read_file(
        err_bt, params.path, 16, params.tmp_alloc, &file_contents);
    if (read_status != io::ReadFileStatus::Ok) [[unlikely]] {
        assert_dev(AllocResizeStatus::Ok ==
                   params.tmp_alloc->resize(nullptr, tmp_alloc_initial_offset));
        if (read_status == io::ReadFileStatus::NotFound) {
            return LoadStateStatus::NotFound;
        }
        if (read_status == io::ReadFileStatus::OutOfMemory) {
            return LoadStateStatus::OutOfMemory;
        }
        return LoadStateStatus::ReadFail;
    }

    DeserializeStateStatus const deserialize_status = deserialize_state(
        err_bt, file_contents.as_const(), params.alloc, params.group_alloc,
        params.out, params.group_alloc_offsets);
    if (deserialize_status != DeserializeStateStatus::Ok) [[unlikely]] {
        assert_dev(AllocResizeStatus::Ok ==
                   params.tmp_alloc->resize(nullptr, tmp_alloc_initial_offset));

        if (DeserializeStateStatus::OutOfMemory == deserialize_status) {
            return LoadStateStatus::OutOfMemory;
        }

        return LoadStateStatus::Corrupt;
    }

    // If we change this to returning error than returning that error would leak
    // the allocations that deserialize_state did, so just use assert instead.
    // It is obvious this should work.
    assert_dev(AllocResizeStatus::Ok ==
               params.tmp_alloc->resize(nullptr, tmp_alloc_initial_offset));

    return LoadStateStatus::Ok;
}

enum class [[nodiscard]] StoreStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    PathTooLong,
    SerializeFail,
    WriteFail,
    OutOfMemory,
    UnexpectedErr,
};

inline void store_state_cleanup_(Alloc *alloc, u64 alloc_initial_offset) {
    assert_dev(AllocResizeStatus::Ok ==
               alloc->resize(nullptr, alloc_initial_offset));
}

inline StoreStateStatus store_state(Backtrace *_Nullable err_bt, Alloc *alloc,
                                    Xoshiro256 *rand, CString path,
                                    PersistedState const *state) {
    if (rand == nullptr || state == nullptr || alloc == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return StoreStateStatus::Nullptr;
    }

    u64 const alloc_initial_offset = alloc->offset();

    SliceMut<u8> buf;
    SerializeStateStatus const serialize_status =
        serialize_state(err_bt, alloc, state, &buf);
    if (serialize_status != SerializeStateStatus::Ok) [[unlikely]] {
        store_state_cleanup_(alloc, alloc_initial_offset);
        if (serialize_status == SerializeStateStatus::OutOfMemory) {
            return StoreStateStatus::OutOfMemory;
        } else {
            return StoreStateStatus::SerializeFail;
        }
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
        store_state_cleanup_(alloc, alloc_initial_offset);
        Backtrace::collect(err_bt);
        return StoreStateStatus::PathTooLong;
    }

    CString const temp_path =
        CString::init_unsafe((char const *)temp_path_fmt.written().ptr());
    assert(temp_path.len() == sub_unsafe_u64(temp_path_fmt.n_written(), 1));

    io::WriteFileStatus const write_status =
        io::write_file(err_bt, temp_path, buf.as_const());
    if (write_status != io::WriteFileStatus::Ok) [[unlikely]] {
        sys::UnlinkAtStatus const unlink_status =
            sys::unlinkat(nullptr, sys::AT_FDCWD, temp_path.ptr(), 0);
        assert_dev(unlink_status == sys::UnlinkAtStatus::Ok ||
                   unlink_status == sys::UnlinkAtStatus::ENoEnt);
        store_state_cleanup_(alloc, alloc_initial_offset);
        return StoreStateStatus::WriteFail;
    }

    sys::RenameAt2Status const rename_status = sys::renameat2(
        err_bt, sys::AT_FDCWD, temp_path.ptr(), sys::AT_FDCWD, path.ptr(), 0);
    if (rename_status != sys::RenameAt2Status::Ok) [[unlikely]] {
        sys::UnlinkAtStatus const unlink_status =
            sys::unlinkat(nullptr, sys::AT_FDCWD, temp_path.ptr(), 0);
        assert_dev(unlink_status == sys::UnlinkAtStatus::Ok ||
                   unlink_status == sys::UnlinkAtStatus::ENoEnt);
        store_state_cleanup_(alloc, alloc_initial_offset);
        return StoreStateStatus::WriteFail;
    }

    store_state_cleanup_(alloc, alloc_initial_offset);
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
