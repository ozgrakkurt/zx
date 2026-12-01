export module zx:fuzz;
import :def;
import :slice;
import :arith;
import :assert;
import :alloc;

export namespace zx {

// Amount of memory that the fuzzing engine requies.
//
// This is generally the amount of capacity that the fuzzing engine
// expects from FuzzParams.alloc.
constexpr u64 FUZZ_MEM_CAP = u64{1} << 22;

struct FuzzInput {
    Slice<u64> m_input;
    u64 m_consumed_count;

    inline static FuzzInput init_(Slice<u64> input) {
        return FuzzInput{
            .m_input = input,
            .m_consumed_count = 0,
        };
    }

    inline u64 next() {
        u64 const offset = this->m_consumed_count;
        this->m_consumed_count = add_unsafe_u64(offset, 1);
        assert(this->m_input.len() > offset);
        return this->m_input.read_unsafe(offset);
    }

    inline u64 consumed_count_() const { return this->m_consumed_count; }
};

typedef void (*fuzz_one_fn)(void *__nullable usr_ctx, FuzzInput *fuzz_input);

struct FuzzParams {
    Alloc *alloc;
    void *__nullable usr_ctx;
    fuzz_one_fn fuzz_one;
};

void fuzz(FuzzParams params);

} // namespace zx
