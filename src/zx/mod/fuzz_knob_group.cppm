export module zx:fuzz_knob_group;
import :arith;
import :def;
import :slice;
import :backtrace;
import :assert;
import :alloc;
import :cursor;
import :hashtable;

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
};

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
struct KnobGroups {
    SliceMut<KnobGroup> m_storage;
    SliceMut<u32> m_ends;
    u32 m_offset;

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
            .m_offset = 0,
        };
        return InitStatus::Ok;
    }

    inline u32 len() const { return this->m_offset; }

    inline u32 level_capacity() const {
        // Safe since we construct m_ends based on a u32 value in init.
        return u64_to_u32_unsafe(this->m_ends.len());
    }

    inline void reset() { this->m_offset = 0; }

    enum class [[nodiscard]] PushStatus : u8_c {
        Ok = 0,
        OutOfLevelCapacity,
        OutOfStorageCapacity,
        IntegerOverflow,
        EmptyInput,
        Overlapping,
    };

    inline PushStatus push(Backtrace *_Nullable err_bt,
                           Slice<KnobGroup> groups) {
        if (groups.len() == 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PushStatus::EmptyInput;
        }

        assert_dev(this->m_offset <= this->m_ends.len());
        if (this->m_offset == this->m_ends.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PushStatus::OutOfLevelCapacity;
        }

        u32 current_end = 0;

        if (this->m_offset > 0) {
            current_end = this->m_ends.read_unsafe(this->m_offset - 1);
        }

        bool overflow = false;
        u32 const new_end = u64_to_u32(
            add_u64(current_end, groups.len(), &overflow), &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PushStatus::IntegerOverflow;
        }

        if (new_end > this->m_storage.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PushStatus::OutOfStorageCapacity;
        }

        SliceMut<KnobGroup> storage =
            this->m_storage.slice_unsafe(current_end, groups.len());
        if (storage.as_const().is_overlapping(groups)) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PushStatus::Overlapping;
        }

        storage.memcpy_from_unsafe(groups);
        this->m_ends.write_unsafe(this->m_offset, new_end);
        this->m_offset++;
        return PushStatus::Ok;
    }

    enum class [[nodiscard]] PopStatus : u8_c {
        Ok = 0,
        Empty,
    };

    inline PopStatus pop(Backtrace *_Nullable err_bt) {
        if (this->m_offset == 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return PopStatus::Empty;
        }
        this->m_offset--;
        return PopStatus::Ok;
    }

    enum class [[nodiscard]] GetMutStatus : u8_c {
        Ok = 0,
        Nullptr,
        OutOfBounds,
    };

    inline GetMutStatus get_mut(Backtrace *_Nullable err_bt, u32 level,
                                SliceMut<KnobGroup> *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return GetMutStatus::Nullptr;
        }

        if (level >= this->m_offset) [[unlikely]] {
            Backtrace::collect(err_bt);
            return GetMutStatus::OutOfBounds;
        }

        u32 start = 0;
        if (level > 0) {
            start = this->m_ends.read_unsafe(level - 1);
        }
        u32 const end = this->m_ends.read_unsafe(level);

        assert_dev(end > start);

        u32 const len = sub_unsafe_u32(end, start);

        *out = this->m_storage.slice_unsafe(start, len);

        return GetMutStatus::Ok;
    }

    enum class [[nodiscard]] SerializeStatus : u8_c {
        Ok = 0,
        Nullptr,
        WriteFail,
    };

    inline SerializeStatus serialize(Backtrace *_Nullable err_bt,
                                     WriteCursor *out) const {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return SerializeStatus::Nullptr;
        }

        if (WriteCursor::Status::Ok != out->write<u32>(err_bt, this->m_offset))
            [[unlikely]] {
            return SerializeStatus::WriteFail;
        }

        if (this->m_offset > 0) {
            Slice<u8> ends = this->m_ends.slice_unsafe(0, this->m_offset)
                                 .cast_static<u8>()
                                 .as_const();
            if (WriteCursor::Status::Ok != out->write_buf(err_bt, ends))
                [[unlikely]] {
                return SerializeStatus::WriteFail;
            }

            u32 const storage_end =
                this->m_ends.read_unsafe(this->m_offset - 1);
            Slice<u8> storage = this->m_storage.slice_unsafe(0, storage_end)
                                    .cast_static<u8>()
                                    .as_const();
            if (WriteCursor::Status::Ok != out->write_buf(err_bt, storage))
                [[unlikely]] {
                return SerializeStatus::WriteFail;
            }
        }

        return SerializeStatus::Ok;
    }

    enum class [[nodiscard]] DeserializeStatus : u8_c {
        Ok = 0,
        Nullptr,
        InvalidInput,
        UnexpectedErr,
    };

    static inline DeserializeStatus
    deserialize(Backtrace *_Nullable err_bt, Cursor *input, KnobGroups *out) {
        if (input == nullptr || out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return DeserializeStatus::Nullptr;
        }

        u64 const num_levels = out->m_ends.len();
        u64 const storage_capacity = out->m_storage.len();

        u32 n_levels = 0;
        if (Cursor::Status::Ok != input->read<u32>(err_bt, &n_levels))
            [[unlikely]] {
            return DeserializeStatus::InvalidInput;
        }

        if (n_levels > num_levels) [[unlikely]] {
            Backtrace::collect(err_bt);
            return DeserializeStatus::InvalidInput;
        }

        out->m_ends.memset(0);

        u32 n_groups = 0;
        if (n_levels > 0) {
            bool overflow = false;
            u64 const ends_size = mul_u64(n_levels, sizeof(u32), &overflow);
            if (overflow) [[unlikely]] {
                Backtrace::collect(err_bt);
                return DeserializeStatus::InvalidInput;
            }

            Slice<u8> ends_bytes;
            if (Cursor::Status::Ok !=
                input->read_buf(err_bt, ends_size, &ends_bytes)) [[unlikely]] {
                return DeserializeStatus::InvalidInput;
            }

            SliceMut<u8> ends_dst =
                out->m_ends.slice_unsafe(0, n_levels).cast_static<u8>();
            if (SliceMemcpyStatus::Ok !=
                ends_dst.memcpy_from(err_bt, ends_bytes)) [[unlikely]] {
                return DeserializeStatus::UnexpectedErr;
            }

            if (out->m_ends.read_unsafe(0) == 0) [[unlikely]] {
                Backtrace::collect(err_bt);
                return DeserializeStatus::InvalidInput;
            }
            for (u32 i = 1; i < n_levels; i++) {
                if (out->m_ends.read_unsafe(i) <=
                    out->m_ends.read_unsafe(i - 1)) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return DeserializeStatus::InvalidInput;
                }
            }
            n_groups = out->m_ends.read_unsafe(n_levels - 1);

            if (n_groups > storage_capacity) [[unlikely]] {
                Backtrace::collect(err_bt);
                return DeserializeStatus::InvalidInput;
            }
        }

        if (n_groups > 0) {
            bool overflow = false;
            u64 const groups_size =
                mul_u64(n_groups, sizeof(KnobGroup), &overflow);
            if (overflow) [[unlikely]] {
                Backtrace::collect(err_bt);
                return DeserializeStatus::InvalidInput;
            }

            Slice<u8> groups_bytes;
            if (Cursor::Status::Ok !=
                input->read_buf(err_bt, groups_size, &groups_bytes))
                [[unlikely]] {
                return DeserializeStatus::InvalidInput;
            }

            SliceMut<u8> groups_dst =
                out->m_storage.slice_unsafe(0, n_groups).cast_static<u8>();
            if (SliceMemcpyStatus::Ok !=
                groups_dst.memcpy_from(err_bt, groups_bytes)) [[unlikely]] {
                return DeserializeStatus::UnexpectedErr;
            }
        }

        out->m_offset = n_levels;
        return DeserializeStatus::Ok;
    }
};

struct KnobGroupHashEntry_ {
    u64 hash;
    u32 group_index;
};

inline bool knob_group_hash_entry_eq(void const *, KnobGroupHashEntry_ const *a,
                                     KnobGroupHashEntry_ const *b) {
    return a->hash == b->hash;
}

using KnobGroupHashTable_ =
    Hashtable<KnobGroupHashEntry_, void const *, knob_group_hash_entry_eq>;

struct KnobGroupsBuilder {
    SliceMut<KnobGroup> m_groups;
    KnobGroupHashTable_ m_table;
    u32 m_len;

    static constexpr u32 CAPACITY_ = U8_MAX;

    enum class [[nodiscard]] InitStatus : u8_c {
        Ok = 0,
        Nullptr,
        OutOfMemory,
        UnexpectedErr,
    };

    inline static InitStatus init(Backtrace *_Nullable err_bt, Alloc *alloc,
                                  KnobGroupsBuilder *out) {
        if (alloc == nullptr || out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return InitStatus::Nullptr;
        }

        u64 const initial_alloc_pos = alloc->offset();

        SliceMut<KnobGroup> groups;
        AllocStatus const alloc_status =
            alloc->alloc<KnobGroup>(err_bt, CAPACITY_, &groups);
        if (AllocStatus::Ok != alloc_status) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, initial_alloc_pos));
            if (AllocStatus::OutOfMemory == alloc_status) {
                return InitStatus::OutOfMemory;
            } else {
                return InitStatus::UnexpectedErr;
            }
        }

        KnobGroupHashTable_ table;
        HashtableInitStatus const table_status =
            KnobGroupHashTable_::init(err_bt, alloc, CAPACITY_, &table);
        if (HashtableInitStatus::Ok != table_status) [[unlikely]] {
            assert_dev(AllocResizeStatus::Ok ==
                       alloc->resize(nullptr, initial_alloc_pos));
            if (HashtableInitStatus::OutOfMemory == table_status) {
                return InitStatus::OutOfMemory;
            } else {
                return InitStatus::UnexpectedErr;
            }
        }

        *out = KnobGroupsBuilder{
            .m_groups = groups,
            .m_table = table,
            .m_len = 0,
        };
        return InitStatus::Ok;
    }

    inline u32 len() const { return this->m_len; }

    inline void reset() {
        this->m_groups.memset(0);
        this->m_table.reset();
        this->m_len = 0;
    }

    inline Slice<KnobGroup> groups() const {
        return this->m_groups.slice_unsafe(0, this->m_len).as_const();
    }

    enum class [[nodiscard]] AddStatus : u8_c {
        Ok = 0,
        OutOfCapacity,
        UnexpectedErr,
    };

    inline AddStatus add(Backtrace *_Nullable err_bt, u64 hash, u8 input) {
        KnobGroupHashEntry_ probe{
            .hash = hash,
            .group_index = this->m_len,
        };

        KnobGroupHashEntry_ const *entry = nullptr;
        HashtableGetOrInsertStatus const status =
            this->m_table.get_or_insert(hash, &probe, nullptr, &entry);

        switch (status) {
        case HashtableGetOrInsertStatus::OutOfCapacity: {
            Backtrace::collect(err_bt);
            return AddStatus::OutOfCapacity;
        }
        case HashtableGetOrInsertStatus::CreatedNewEntry:
        case HashtableGetOrInsertStatus::FoundExistingEntry: {
            if (entry == nullptr) [[unlikely]] {
                Backtrace::collect(err_bt);
                return AddStatus::UnexpectedErr;
            }
            break;
        }
        default: {
            Backtrace::collect(err_bt);
            return AddStatus::UnexpectedErr;
        }
        }

        u32 const group_index = entry->group_index;
        u256 const bit = u256{1} << input;

        if (HashtableGetOrInsertStatus::CreatedNewEntry == status) {
            assert_dev(group_index == this->m_len);
            assert_dev(group_index < this->m_groups.len());

            this->m_groups.write_unsafe(group_index,
                                        KnobGroup{
                                            .values_bitset = bit,
                                            .backtrack_discovery_bitset = 0,
                                        });
            this->m_len = add_unsafe_u32(this->m_len, 1);
        } else {
            assert_dev(HashtableGetOrInsertStatus::FoundExistingEntry ==
                       status);
            assert_dev(group_index < this->m_len);
            KnobGroup *group = this->m_groups.offset_mut_unsafe(group_index);
            group->values_bitset |= bit;
        }

        return AddStatus::Ok;
    }
};

} // namespace fuzz_

} // namespace zx
