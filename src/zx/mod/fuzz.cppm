export module zx:fuzz;
import :io;
import :def;
import :slice;
import :arith;
import :assert;
import :rapidhash_v3;
import :murmur2_64;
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

        // Fuzz target read too much input, it should be re-designed so it
        // doesn't read so much.
        u64 const offset = this->m_offset;
        assert(offset < this->m_knobs.len());
        u8 const out = this->m_knobs.read_unsafe(offset);
        this->m_limits.write_unsafe(offset, limit);

        this->m_offset = add_unsafe_u64(offset, 1);

        // Raw knob bytes are reduced modulo the limit. This also handles saved
        // crash inputs whose knob values may exceed a lower limit after target
        // code changes, and the grouping values which may be any random byte.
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
constexpr u64 MAX_KNOB_LEVELS = FUZZ_INPUT_SIZE;
constexpr u64 MAX_KNOB_GROUPS_PER_LEVEL = U8_MAX;
constexpr u64 MAX_POSSIBLE_KNOB_GROUPS =
    MAX_KNOB_LEVELS * MAX_KNOB_GROUPS_PER_LEVEL;

static_assert(MAX_POSSIBLE_KNOB_GROUPS <= U32_MAX);

struct KnobGroup {
    // The coverage hash of this group as returned by process_coverage().
    u64 hash;
    // Bit i is set if knob value i is in this group. Since valid knob values
    // are in [0, 255), bit 255 is always clear.
    u256 values_bitset;
    // Bit i is set if backtracking with value i from this group discovered new
    // coverage. These values are descended into before advancing past the
    // group. Always a subset of values_bitset.
    u256 backtrack_discovery_values = 0;
};

// KnobGroup is stored in large per-level arrays and serialized with a fixed
// stride, so it must not contain alignment padding. On x86_64 Clang's _BitInt
// alignment is capped at 8 bytes, making KnobGroup exactly 72 bytes.
static_assert(sizeof(u256) == 32);
static_assert(alignof(u256) == 8);
static_assert(sizeof(KnobGroup) == sizeof(u64) + 2 * sizeof(u256));
static_assert(sizeof(KnobGroup) == 72);
static_assert(alignof(KnobGroup) == 8);

// Scratch space holds the per-level List<KnobGroup> (255 groups) and the
// temporary hash table used to deduplicate them.
constexpr u64 KNOB_GROUP_SCRATCH_BUDGET = u64{32} << 10;

constexpr u64 STATE_OFF_FUZZ_INPUT = 0;
constexpr u64 STATE_OFF_CURRENT_KNOB_GROUP = FUZZ_INPUT_SIZE;
constexpr u64 STATE_OFF_CURRENT_LEVEL =
    STATE_OFF_CURRENT_KNOB_GROUP + MAX_KNOB_LEVELS;
constexpr u64 STATE_OFF_RESETS = STATE_OFF_CURRENT_LEVEL + sizeof(u64);
constexpr u64 STATE_OFF_GLOBAL_HIT_COUNTERS_LEN =
    STATE_OFF_RESETS + sizeof(u64);
constexpr u64 STATE_OFF_DISCOVERY_BITMAP =
    STATE_OFF_GLOBAL_HIT_COUNTERS_LEN + sizeof(u64);
constexpr u64 STATE_OFF_LEVEL_PHASE = STATE_OFF_DISCOVERY_BITMAP + sizeof(u256);
constexpr u64 STATE_OFF_GROUP_COUNTS = STATE_OFF_LEVEL_PHASE + sizeof(u64);
constexpr u64 STATE_HEADER_SIZE = STATE_OFF_GROUP_COUNTS + MAX_KNOB_LEVELS;
constexpr u64 STATE_CHECKSUM_SIZE = sizeof(u64);

static_assert(STATE_HEADER_SIZE % alignof(KnobGroup) == 0);

// Whether groups for current_level have already been computed. While
// backtracking the persisted state also carries the pending discovery bitmap
// so a time-budget exit can resume without recomputing the level.
enum class LevelPhase : u8_c {
    Grouping = 0,
    Backtracking = 1,
};

inline u64 state_global_counters_padded_size_(u64 count) {
    u64 const bytes = count * sizeof(u32);
    return (bytes + u64{7}) & ~u64{7};
}

inline u64 state_serialized_size(u64 total_groups, u64 global_counter_count) {
    return STATE_HEADER_SIZE +
           state_global_counters_padded_size_(global_counter_count) +
           total_groups * sizeof(KnobGroup) + STATE_CHECKSUM_SIZE;
}

struct StateSnapshot {
    Slice<u8> fuzz_input;
    Slice<u8> current_knob_group;
    u32 current_level;
    Slice<SliceMut<KnobGroup>> groups_by_level;
    Slice<u32> global_hit_counters;
    u256 discovery_bitmap = 0;
    LevelPhase level_phase = LevelPhase::Grouping;
    u64 resets = 0;
};

struct DeserializedState {
    Slice<u8> fuzz_input;
    Slice<u8> current_knob_group;
    u32 current_level;
    Slice<u32> global_hit_counters;
    u256 discovery_bitmap = 0;
    LevelPhase level_phase = LevelPhase::Grouping;
    u64 resets = 0;
};

enum class [[nodiscard]] SerializeStateStatus : u8_c {
    Ok = 0,
    InvalidInputSize,
    InvalidOutputSize,
    InputOutputOverlap,
    UnexpectedErr,
};

inline u64 state_checksum_append_(u64 hash, Slice<u8> bytes) {
    assert(bytes.len() % sizeof(u64) == 0);
    for (u64 off = 0; off < bytes.len(); off += sizeof(u64)) {
        u64 const word = bytes.read_unaligned_unsafe<u64>(off);
        hash = murmur2_64::hash_u64_with_seed(word, hash);
    }
    return hash;
}

inline u64 state_checksum_append_global_counters_(u64 hash,
                                                  Slice<u32> counters) {
    for (u64 i = 0; i < counters.len(); i += 2) {
        u64 const lo = (u64)counters.read_unsafe(i);
        u64 const hi =
            (i + 1 < counters.len()) ? (u64)counters.read_unsafe(i + 1) : 0;
        hash = murmur2_64::hash_u64_with_seed(lo | (hi << 32), hash);
    }
    return hash;
}

inline SerializeStateStatus
validate_state_snapshot_(Backtrace *_Nullable err_bt, StateSnapshot state,
                         u64 *total_groups_out) {
    if (state.fuzz_input.len() != FUZZ_INPUT_SIZE ||
        state.current_knob_group.len() != MAX_KNOB_LEVELS ||
        state.groups_by_level.len() != MAX_KNOB_LEVELS ||
        state.global_hit_counters.len() == 0 ||
        (state.level_phase != LevelPhase::Grouping &&
         state.level_phase != LevelPhase::Backtracking)) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InvalidInputSize;
    }

    u64 total_groups = 0;
    for (u64 i = 0; i < MAX_KNOB_LEVELS; i++) {
        u64 const count = state.groups_by_level.read_unsafe(i).len();
        if (count > MAX_KNOB_GROUPS_PER_LEVEL) [[unlikely]] {
            Backtrace::collect(err_bt);
            return SerializeStateStatus::InvalidInputSize;
        }
        total_groups = add_unsafe_u64(total_groups, count);
    }

    *total_groups_out = total_groups;
    return SerializeStateStatus::Ok;
}

inline void write_state_header_(StateSnapshot state, SliceMut<u8> out) {
    assert(out.len() == STATE_HEADER_SIZE);
    out.slice_unsafe(STATE_OFF_FUZZ_INPUT, FUZZ_INPUT_SIZE)
        .memcpy_from_unsafe(state.fuzz_input);
    out.slice_unsafe(STATE_OFF_CURRENT_KNOB_GROUP, MAX_KNOB_LEVELS)
        .memcpy_from_unsafe(state.current_knob_group);
    out.write_unaligned_unsafe<u64>(STATE_OFF_CURRENT_LEVEL,
                                    u64{state.current_level});
    out.write_unaligned_unsafe<u64>(STATE_OFF_RESETS, state.resets);
    out.write_unaligned_unsafe<u64>(STATE_OFF_GLOBAL_HIT_COUNTERS_LEN,
                                    state.global_hit_counters.len());
    out.write_unaligned_unsafe<u256>(STATE_OFF_DISCOVERY_BITMAP,
                                     state.discovery_bitmap);
    out.write_unaligned_unsafe<u64>(STATE_OFF_LEVEL_PHASE,
                                    (u64)state.level_phase);
    for (u64 i = 0; i < MAX_KNOB_LEVELS; i++) {
        u8 const count = (u8)state.groups_by_level.read_unsafe(i).len();
        out.write_unsafe(STATE_OFF_GROUP_COUNTS + i, count);
    }
}

inline SerializeStateStatus serialize_state(Backtrace *_Nullable err_bt,
                                            StateSnapshot state,
                                            SliceMut<u8> out) {
    u64 total_groups = 0;
    SerializeStateStatus const validate_status =
        validate_state_snapshot_(err_bt, state, &total_groups);
    if (validate_status != SerializeStateStatus::Ok) [[unlikely]] {
        return validate_status;
    }

    u64 const expected_size =
        state_serialized_size(total_groups, state.global_hit_counters.len());
    if (out.len() != expected_size) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InvalidOutputSize;
    }

    if (out.as_const().is_overlapping(state.fuzz_input) ||
        out.as_const().is_overlapping(state.current_knob_group) ||
        out.as_const().is_overlapping(
            state.global_hit_counters.cast_unsafe<u8>())) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SerializeStateStatus::InputOutputOverlap;
    }

    for (u64 i = 0; i < MAX_KNOB_LEVELS; i++) {
        SliceMut<KnobGroup> const groups = state.groups_by_level.read_unsafe(i);
        if (groups.len() == 0) {
            continue;
        }
        Slice<u8> const bytes = groups.as_const().cast_unsafe<u8>();
        if (out.as_const().is_overlapping(bytes)) [[unlikely]] {
            Backtrace::collect(err_bt);
            return SerializeStateStatus::InputOutputOverlap;
        }
    }

    write_state_header_(state, out.slice_unsafe(0, STATE_HEADER_SIZE));

    u64 const global_bytes = state.global_hit_counters.len() * sizeof(u32);
    u64 const global_padded =
        state_global_counters_padded_size_(state.global_hit_counters.len());
    out.slice_unsafe(STATE_HEADER_SIZE, global_bytes)
        .memcpy_from_unsafe(state.global_hit_counters.cast_unsafe<u8>());
    if (global_padded > global_bytes) {
        out.slice_unsafe(STATE_HEADER_SIZE + global_bytes,
                         global_padded - global_bytes)
            .memset(0);
    }

    u64 offset = STATE_HEADER_SIZE + global_padded;
    for (u64 i = 0; i < MAX_KNOB_LEVELS; i++) {
        SliceMut<KnobGroup> const groups = state.groups_by_level.read_unsafe(i);
        if (groups.len() == 0) {
            continue;
        }
        Slice<u8> const bytes = groups.as_const().cast_unsafe<u8>();
        out.slice_unsafe(offset, bytes.len()).memcpy_from_unsafe(bytes);
        offset = add_unsafe_u64(offset, bytes.len());
    }
    assert(offset == sub_unsafe_u64(expected_size, STATE_CHECKSUM_SIZE));

    u64 const checksum =
        state_checksum_append_(0, out.as_const().slice_unsafe(0, offset));
    out.slice_unsafe(offset, STATE_CHECKSUM_SIZE)
        .memcpy_from_unsafe(Slice<u8>::init_from_ptr_unsafe<u64>(&checksum));

    return SerializeStateStatus::Ok;
}

enum class [[nodiscard]] DeserializeStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    InvalidSize,
    InvalidData,
    BadChecksum,
    UnexpectedErr,
};

inline DeserializeStateStatus
deserialize_state(Backtrace *_Nullable err_bt, SliceMut<u8> data,
                  SliceMut<SliceMut<KnobGroup>> groups_by_level_out,
                  DeserializedState *out) {
    if (out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::Nullptr;
    }

    if (groups_by_level_out.len() != MAX_KNOB_LEVELS) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidSize;
    }

    if (data.len() < STATE_HEADER_SIZE + STATE_CHECKSUM_SIZE) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidSize;
    }

    if (!__builtin_is_aligned(data.ptr(), alignof(KnobGroup))) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::UnexpectedErr;
    }

    u64 const level = data.read_unaligned_unsafe<u64>(STATE_OFF_CURRENT_LEVEL);
    if (level > MAX_KNOB_LEVELS) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidData;
    }

    u64 const global_counter_count =
        data.read_unaligned_unsafe<u64>(STATE_OFF_GLOBAL_HIT_COUNTERS_LEN);
    if (global_counter_count == 0 ||
        global_counter_count > data.len() / sizeof(u32)) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidData;
    }

    u64 const level_phase =
        data.read_unaligned_unsafe<u64>(STATE_OFF_LEVEL_PHASE);
    if (level_phase > (u64)LevelPhase::Backtracking) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidData;
    }

    u64 total_groups = 0;
    for (u64 i = 0; i < MAX_KNOB_LEVELS; i++) {
        u64 const count = data.read_unsafe(STATE_OFF_GROUP_COUNTS + i);
        total_groups = add_unsafe_u64(total_groups, count);
    }

    u64 const global_padded =
        state_global_counters_padded_size_(global_counter_count);
    u64 const expected_size =
        state_serialized_size(total_groups, global_counter_count);
    if (data.len() != expected_size) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::InvalidSize;
    }

    u64 const payload_len = sub_unsafe_u64(expected_size, STATE_CHECKSUM_SIZE);
    u64 const expected_checksum = data.read_unaligned_unsafe<u64>(payload_len);
    u64 const actual_checksum =
        state_checksum_append_(0, data.as_const().slice_unsafe(0, payload_len));
    if (actual_checksum != expected_checksum) [[unlikely]] {
        Backtrace::collect(err_bt);
        return DeserializeStateStatus::BadChecksum;
    }

    out->fuzz_input =
        data.as_const().slice_unsafe(STATE_OFF_FUZZ_INPUT, FUZZ_INPUT_SIZE);
    out->current_knob_group = data.as_const().slice_unsafe(
        STATE_OFF_CURRENT_KNOB_GROUP, MAX_KNOB_LEVELS);
    out->current_level = (u32)level;
    out->global_hit_counters =
        data.as_const()
            .slice_unsafe(STATE_HEADER_SIZE, global_counter_count * sizeof(u32))
            .cast_unsafe<u32>();
    out->discovery_bitmap =
        data.read_unaligned_unsafe<u256>(STATE_OFF_DISCOVERY_BITMAP);
    out->level_phase = (LevelPhase)level_phase;
    out->resets = data.read_unaligned_unsafe<u64>(STATE_OFF_RESETS);

    u64 offset = STATE_HEADER_SIZE + global_padded;
    for (u64 i = 0; i < MAX_KNOB_LEVELS; i++) {
        u64 const count = data.read_unsafe(STATE_OFF_GROUP_COUNTS + i);
        if (count == 0) {
            groups_by_level_out.write_unsafe(
                i, SliceMut<KnobGroup>::init_dangling());
            continue;
        }
        groups_by_level_out.write_unsafe(
            i, SliceMut<KnobGroup>::init_unsafe(
                   (KnobGroup *)(data.ptr() + offset), count));
        offset =
            add_unsafe_u64(offset, mul_unsafe_u64(count, sizeof(KnobGroup)));
    }

    return DeserializeStateStatus::Ok;
}

enum class [[nodiscard]] LoadStateStatus : u8_c {
    Ok = 0,
    Nullptr,
    NotFound,
    ReadFail,
    Corrupt,
};

inline LoadStateStatus
load_state(Backtrace *_Nullable err_bt, Alloc *alloc, CString path,
           SliceMut<SliceMut<KnobGroup>> groups_by_level_out,
           DeserializedState *out) {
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
        deserialize_state(err_bt, file_contents, groups_by_level_out, out);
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

// Closes the temp file descriptor and removes the temporary state file path.
// Used to clean up resources when store_state() fails partway through.
inline StoreStateStatus store_state_cleanup_(Backtrace *_Nullable err_bt,
                                             i32 fd, CString temp_path) {
    if (fd != -1) {
        assert_dev(sys::CloseStatus::Ok == sys::close(err_bt, fd));
    }
    sys::UnlinkAtStatus const unlink_status =
        sys::unlinkat(err_bt, sys::AT_FDCWD, temp_path.ptr(), 0);
    assert_dev(sys::UnlinkAtStatus::Ok == unlink_status ||
               sys::UnlinkAtStatus::ENoEnt == unlink_status);
    return StoreStateStatus::WriteFail;
}

inline StoreStateStatus store_state(Backtrace *_Nullable err_bt,
                                    Xoshiro256 *rand, CString path,
                                    StateSnapshot state) {
    if (rand == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return StoreStateStatus::Nullptr;
    }

    u64 total_groups = 0;
    SerializeStateStatus const validate_status =
        validate_state_snapshot_(err_bt, state, &total_groups);
    if (validate_status != SerializeStateStatus::Ok) [[unlikely]] {
        return StoreStateStatus::SerializeFail;
    }
    (void)total_groups;

    u8 header[STATE_HEADER_SIZE];
    __builtin_memset(header, 0, sizeof(header));
    SliceMut<u8> const header_mut =
        SliceMut<u8>::init_unsafe(header, sizeof(header));
    write_state_header_(state, header_mut);
    Slice<u8> const header_slice = header_mut.as_const();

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

    i32 fd = -1;
    sys::OpenStatus const open_status =
        sys::open(err_bt, temp_path.ptr(),
                  sys::O_WRONLY | sys::O_CREAT | sys::O_TRUNC, 0666, &fd);
    if (open_status != sys::OpenStatus::Ok || fd == -1) [[unlikely]] {
        return StoreStateStatus::WriteFail;
    }

    u64 checksum = state_checksum_append_(0, header_slice);
    if (io::write_all(err_bt, fd, header_slice) != io::WriteAllStatus::Ok)
        [[unlikely]] {
        return store_state_cleanup_(err_bt, fd, temp_path);
    }

    Slice<u8> const global_bytes = state.global_hit_counters.cast_unsafe<u8>();
    checksum = state_checksum_append_global_counters_(
        checksum, state.global_hit_counters);
    if (io::write_all(err_bt, fd, global_bytes) != io::WriteAllStatus::Ok)
        [[unlikely]] {
        return store_state_cleanup_(err_bt, fd, temp_path);
    }
    u64 const global_padded =
        state_global_counters_padded_size_(state.global_hit_counters.len());
    if (global_padded > global_bytes.len()) {
        u8 pad_bytes[8] = {};
        Slice<u8> const pad = Slice<u8>::init_unsafe(
            pad_bytes, global_padded - global_bytes.len());
        if (io::write_all(err_bt, fd, pad) != io::WriteAllStatus::Ok)
            [[unlikely]] {
            return store_state_cleanup_(err_bt, fd, temp_path);
        }
    }

    for (u64 i = 0; i < MAX_KNOB_LEVELS; i++) {
        SliceMut<KnobGroup> const groups = state.groups_by_level.read_unsafe(i);
        if (groups.len() == 0) {
            continue;
        }
        Slice<u8> const bytes = groups.as_const().cast_unsafe<u8>();
        checksum = state_checksum_append_(checksum, bytes);
        if (io::write_all(err_bt, fd, bytes) != io::WriteAllStatus::Ok)
            [[unlikely]] {
            return store_state_cleanup_(err_bt, fd, temp_path);
        }
    }

    u8 checksum_buf[STATE_CHECKSUM_SIZE];
    __builtin_memcpy(checksum_buf, &checksum, sizeof(checksum_buf));
    Slice<u8> const checksum_slice =
        Slice<u8>::init_unsafe(checksum_buf, sizeof(checksum_buf));
    if (io::write_all(err_bt, fd, checksum_slice) != io::WriteAllStatus::Ok)
        [[unlikely]] {
        return store_state_cleanup_(err_bt, fd, temp_path);
    }

    sys::CloseStatus const close_status = sys::close(err_bt, fd);
    if (close_status != sys::CloseStatus::Ok) [[unlikely]] {
        sys::UnlinkAtStatus const unlink_status =
            sys::unlinkat(err_bt, sys::AT_FDCWD, temp_path.ptr(), 0);
        assert_dev(unlink_status == sys::UnlinkAtStatus::Ok ||
                   unlink_status == sys::UnlinkAtStatus::ENoEnt);
        return StoreStateStatus::WriteFail;
    }

    sys::RenameAt2Status const rename_status = sys::renameat2(
        err_bt, sys::AT_FDCWD, temp_path.ptr(), sys::AT_FDCWD, path.ptr(), 0);
    if (rename_status != sys::RenameAt2Status::Ok) [[unlikely]] {
        sys::UnlinkAtStatus const unlink_status =
            sys::unlinkat(err_bt, sys::AT_FDCWD, temp_path.ptr(), 0);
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
    u64 make_input_ns;
    u64 target_ns;
    u64 process_coverage_ns;
    u64 grouping_ns;
    u64 backtracking_ns;
    u64 exploration_ns;
    u64 grouping_iters;
    u64 backtracking_iters;
    u64 exploration_iters;
    u64 resets = 0;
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

    stats_fmt.push_cstr_unsafe("Resets = ", &stats_overflow);
    stats_fmt.push_u64(stats->resets, &stats_overflow);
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
