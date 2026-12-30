export module zx:fuzz_knob_group;
import :arith;
import :def;
import :slice;
import :backtrace;
import :assert;
import :alloc;
import :cursor;

export namespace zx {

namespace fuzz_ {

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

// This is flattened SliceMut<SliceMut<KnobGroup>>.
//
// It implements storing x number of KnobGroups per Level.
//
// The ends[i] holds the index into storage that the knob groups of level i ends
// in. So to get the KnobGroup list corresponding to level i we can do:
// storage[ends[i-1]..ends[i]]
//
// ends[-1] is implicitly mapped to 0.
//
// Levels aren't allowed to be empty.
//
// Caller first pushes the groups that will be in current level by calling
// push_group, then the caller can call finish_level to finalize the current
// open level.
//
// get_level_mut can be used to get a mutable slice pointing to a finalized
// level.
//
// pop_level deletes the last finalized level. it is an error to call pop_level
// while there is an unfinalized level at the tip.
struct KnobGroups {
    SliceMut<KnobGroup> m_storage;
    SliceMut<u32> m_ends;
    u32 m_n_levels;

    enum class [[nodiscard]] InitStatus : u8_c {
        Ok = 0,
        Nullptr,
        OutOfMemory,
        UnexpectedErr,
    };

    static inline InitStatus init(Backtrace *_Nullable err_bt, Alloc *alloc,
                                  u64 storage_capacity, u32 num_levels,
                                  KnobGroups *out) {
        if (alloc == nullptr || out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return InitStatus::Nullptr;
        }

        u64 const initial_alloc_pos = alloc->offset();

        SliceMut<KnobGroup> storage;
        AllocStatus alloc_status =
            alloc->alloc<KnobGroup>(err_bt, storage_capacity, &storage);
        if (AllocStatus::Ok != alloc_status) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, initial_alloc_pos));
            if (AllocStatus::OutOfMemory == alloc_status) {
                return InitStatus::OutOfMemory;
            } else {
                return InitStatus::UnexpectedErr;
            }
        }

        SliceMut<u32> ends;
        alloc_status = alloc->alloc<u32>(err_bt, num_levels, &ends);
        if (AllocStatus::Ok != alloc_status) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, initial_alloc_pos));
            if (AllocStatus::OutOfMemory == alloc_status) {
                return InitStatus::OutOfMemory;
            } else {
                return InitStatus::UnexpectedErr;
            }
        }
        ends.memset(0);

        *out = KnobGroups{
            .m_storage = storage,
            .m_ends = ends,
            .m_n_levels = 0,
        };
        return InitStatus::Ok;
    }

    enum class [[nodiscard]] PushGroupStatus : u8_c {
        Ok = 0,
        OutOfCapacity,
        IntegerOverflow,
    };

    inline PushGroupStatus push_group(Backtrace *_Nullable err_bt,
                                      KnobGroup group) {
        u32 const n_levels = this->m_n_levels;

        assert_dev(n_levels <= this->m_ends.len());
        if (n_levels == this->m_ends.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PushGroupStatus::OutOfCapacity;
        }

        u32 const end = this->m_ends.read_unsafe(n_levels);

        assert_dev(end <= this->m_storage.len());
        if (end == this->m_storage.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PushGroupStatus::OutOfCapacity;
        }

        bool overflow = false;
        u32 const new_end = add_u32(end, 1, &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PushGroupStatus::IntegerOverflow;
        }

        this->m_ends.write_unsafe(n_levels, new_end);
        this->m_storage.write_unsafe(end, group);

        return PushGroupStatus::Ok;
    }

    enum class [[nodiscard]] FinishLevelStatus : u8_c {
        Ok = 0,
        EmptyLevel,
        IntegerOverflow,
    };

    inline FinishLevelStatus finish_level(Backtrace *_Nullable err_bt) {
        u32 const n_levels = this->m_n_levels;

        assert_dev(n_levels <= this->m_ends.len());
        if (n_levels == this->m_ends.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return FinishLevelStatus::EmptyLevel;
        }

        u32 prev_end = 0;
        if (n_levels > 0) {
            prev_end = this->m_ends.read_unsafe(n_levels - 1);
        }

        u32 const end = this->m_ends.read_unsafe(n_levels);

        assert_dev(prev_end <= end);

        if (prev_end == end) [[unlikely]] {
            Backtrace::collect(err_bt);
            return FinishLevelStatus::EmptyLevel;
        }

        bool overflow = false;
        u32 const new_n_levels = add_u32(n_levels, 1, &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return FinishLevelStatus::IntegerOverflow;
        }

        this->m_n_levels = new_n_levels;

        if (new_n_levels < this->m_ends.len()) {
            this->m_ends.write_unsafe(new_n_levels,
                                      this->m_ends.read_unsafe(n_levels));
        }

        return FinishLevelStatus::Ok;
    }

    enum class [[nodiscard]] GetLevelStatus : u8_c {
        Ok = 0,
        Nullptr,
        NotFound,
    };

    inline GetLevelStatus get_level_mut(Backtrace *_Nullable err_bt,
                                        u32 level_idx,
                                        SliceMut<KnobGroup> *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return GetLevelStatus::Nullptr;
        }

        u32 const n_levels = this->m_n_levels;
        if (n_levels <= level_idx) [[unlikely]] {
            Backtrace::collect(err_bt);
            return GetLevelStatus::NotFound;
        }

        u32 begin = 0;
        if (level_idx > 0) {
            begin = this->m_ends.read_unsafe(level_idx - 1);
        }
        u32 const end = this->m_ends.read_unsafe(level_idx);

        assert_dev(begin < end);
        *out = this->m_storage.slice_unsafe(begin, sub_unsafe_u32(end, begin));

        return GetLevelStatus::Ok;
    }

    inline bool has_unfinalized_level() const {
        u64 const n_levels = this->m_n_levels;

        if (this->m_ends.len() == 0) {
            return false;
        }

        if (n_levels == 0) {
            return this->m_ends.read_unsafe(n_levels) > 0;
        } else {
            return n_levels < this->m_ends.len() &&
                   this->m_ends.read_unsafe(n_levels) !=
                       this->m_ends.read_unsafe(n_levels - 1);
        }
    }

    enum class [[nodiscard]] PopLevelStatus : u8_c {
        Ok = 0,
        Empty,
        UnfinalizedLevel,
    };

    inline PopLevelStatus pop_level(Backtrace *_Nullable err_bt) {
        u32 const n_levels = this->m_n_levels;
        if (n_levels == 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PopLevelStatus::Empty;
        }

        if (this->has_unfinalized_level()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PopLevelStatus::UnfinalizedLevel;
        }

        u32 before_end = 0;
        if (n_levels > 1) {
            before_end = this->m_ends.read_unsafe(n_levels - 2);
        }
        this->m_ends.write_unsafe(n_levels - 1, before_end);
        this->m_n_levels = n_levels - 1;
        return PopLevelStatus::Ok;
    }

    enum class [[nodiscard]] SerializeStatus : u8_c {
        Ok = 0,
        Nullptr,
        WriteFail,
        UnfinalizedLevel,
    };

    inline SerializeStatus serialize(Backtrace *_Nullable err_bt,
                                     WriteCursor *out) const {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return SerializeStatus::Nullptr;
        }

        if (this->has_unfinalized_level()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return SerializeStatus::UnfinalizedLevel;
        }

        u64 const initial_offset = out->offset();

        if (WriteCursor::Status::Ok !=
            out->write<u32>(err_bt, this->m_n_levels)) [[unlikely]] {
            assert_dev(WriteCursor::Status::Ok ==
                       out->seek(nullptr, initial_offset));
            return SerializeStatus::WriteFail;
        }

        if (this->m_n_levels > 0) {
            Slice<u8> ends = this->m_ends.slice_unsafe(0, this->m_n_levels)
                                 .cast_static<u8>()
                                 .as_const();
            if (WriteCursor::Status::Ok != out->write_buf(err_bt, ends))
                [[unlikely]] {
                assert_dev(WriteCursor::Status::Ok ==
                           out->seek(nullptr, initial_offset));
                return SerializeStatus::WriteFail;
            }

            u32 const storage_end =
                this->m_ends.read_unsafe(this->m_n_levels - 1);
            Slice<u8> storage = this->m_storage.slice_unsafe(0, storage_end)
                                    .cast_static<u8>()
                                    .as_const();
            if (WriteCursor::Status::Ok != out->write_buf(err_bt, storage))
                [[unlikely]] {
                assert_dev(WriteCursor::Status::Ok ==
                           out->seek(nullptr, initial_offset));
                return SerializeStatus::WriteFail;
            }
        }

        return SerializeStatus::Ok;
    }

    enum class [[nodiscard]] DeserializeStatus : u8_c {
        Ok = 0,
        Nullptr,
        InvalidInput,
        OutOfMemory,
        UnexpectedErr,
    };

    static inline DeserializeStatus deserialize(Backtrace *_Nullable err_bt,
                                                Alloc *alloc, Cursor *input,
                                                KnobGroups *out) {
        if (input == nullptr || out == nullptr || alloc == nullptr)
            [[unlikely]] {
            Backtrace::collect(err_bt);
            return DeserializeStatus::Nullptr;
        }

        u64 const initial_offset = input->offset();

        u32 n_levels = 0;
        if (Cursor::Status::Ok != input->read<u32>(err_bt, &n_levels))
            [[unlikely]] {
            assert_dev(Cursor::Status::Ok ==
                       input->seek(nullptr, initial_offset));
            return DeserializeStatus::InvalidInput;
        }

        if (n_levels == 0) {
            *out = KnobGroups{
                .m_storage = SliceMut<KnobGroup>::init_dangling(),
                .m_ends = SliceMut<u32>::init_dangling(),
                .m_n_levels = 0,
            };
            return DeserializeStatus::Ok;
        }

        bool overflow = false;
        u64 const ends_size = mul_u64((u64)n_levels, sizeof(u32), &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            assert_dev(Cursor::Status::Ok ==
                       input->seek(nullptr, initial_offset));
            return DeserializeStatus::InvalidInput;
        }

        Slice<u8> ends_bytes;
        if (Cursor::Status::Ok !=
            input->read_buf(err_bt, ends_size, &ends_bytes)) [[unlikely]] {
            assert_dev(Cursor::Status::Ok ==
                       input->seek(nullptr, initial_offset));
            return DeserializeStatus::InvalidInput;
        }

        u64 const alloc_initial_offset = alloc->offset();

        SliceMut<u8> ends_raw_alloc;
        AllocStatus alloc_status = alloc->aligned_copy_from<u8>(
            err_bt, alignof(u32), ends_bytes, &ends_raw_alloc);
        if (alloc_status != AllocStatus::Ok) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, alloc_initial_offset));
            assert_dev(Cursor::Status::Ok ==
                       input->seek(nullptr, initial_offset));
            if (alloc_status == AllocStatus::OutOfMemory) {
                return DeserializeStatus::OutOfMemory;
            }
            return DeserializeStatus::UnexpectedErr;
        }

        SliceMut<u32> ends_alloc;
        if (SliceCastStatus::Ok !=
            ends_raw_alloc.cast<u32>(err_bt, &ends_alloc)) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, alloc_initial_offset));
            assert_dev(Cursor::Status::Ok ==
                       input->seek(nullptr, initial_offset));
            return DeserializeStatus::UnexpectedErr;
        }

        if (ends_alloc.read_unsafe(0) == 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, alloc_initial_offset));
            assert_dev(Cursor::Status::Ok ==
                       input->seek(nullptr, initial_offset));
            return DeserializeStatus::InvalidInput;
        }
        for (u64 i = 1; i < ends_alloc.len(); i++) {
            if (ends_alloc.read_unsafe(i) <= ends_alloc.read_unsafe(i - 1))
                [[unlikely]] {
                Backtrace::collect(err_bt);
                assert_dev(AllocResizeStatus::Ok ==
                           alloc->resize(nullptr, alloc_initial_offset));
                assert_dev(Cursor::Status::Ok ==
                           input->seek(nullptr, initial_offset));
                return DeserializeStatus::InvalidInput;
            }
        }
        u32 const n_groups = ends_alloc.read_last_unsafe();

        u64 const groups_size =
            mul_u64((u64)n_groups, sizeof(KnobGroup), &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, alloc_initial_offset));
            assert_dev(Cursor::Status::Ok ==
                       input->seek(nullptr, initial_offset));
            return DeserializeStatus::InvalidInput;
        }

        Slice<u8> groups_bytes;
        if (Cursor::Status::Ok !=
            input->read_buf(err_bt, groups_size, &groups_bytes)) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, alloc_initial_offset));
            assert_dev(Cursor::Status::Ok ==
                       input->seek(nullptr, initial_offset));
            return DeserializeStatus::InvalidInput;
        }

        SliceMut<u8> groups_raw_alloc;
        alloc_status = alloc->aligned_copy_from<u8>(
            err_bt, alignof(KnobGroup), groups_bytes, &groups_raw_alloc);
        if (alloc_status != AllocStatus::Ok) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, alloc_initial_offset));
            assert_dev(Cursor::Status::Ok ==
                       input->seek(nullptr, initial_offset));
            if (alloc_status == AllocStatus::OutOfMemory) {
                return DeserializeStatus::OutOfMemory;
            }
            return DeserializeStatus::UnexpectedErr;
        }

        SliceMut<KnobGroup> groups_alloc;
        if (SliceCastStatus::Ok != groups_raw_alloc.cast<KnobGroup>(
                                       err_bt, &groups_alloc)) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, alloc_initial_offset));
            assert_dev(Cursor::Status::Ok ==
                       input->seek(nullptr, initial_offset));
            return DeserializeStatus::UnexpectedErr;
        }

        *out = KnobGroups{
            .m_storage = groups_alloc,
            .m_ends = ends_alloc,
            .m_n_levels = n_levels,
        };
        return DeserializeStatus::Ok;
    }
};

} // namespace fuzz_

} // namespace zx
