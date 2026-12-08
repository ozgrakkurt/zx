export module zx:fuzz;
import :def;
import :slice;
import :arith;
import :assert;
import :alloc;
import :panic;

export namespace zx {

// Amount of memory that the fuzzing engine allocates for itself with
// `page_alloc`. It is only allocated when `ZX_FUZZ` is defined.
constexpr u64 FUZZ_MEM_CAP = u64{1} << 22;

// Storage for the fuzz input of the current run. The engine (lib/fuzz.cc)
// sets it up before invoking a fuzz target; `get_fuzz_input()` consumes from
// it and lib/panic.cc reads it to persist the crashing input.
//
// Fuzz targets are single-threaded, so these are plain globals with no
// synchronization.
extern u64 *FUZZ_INPUT_;
extern u64 FUZZ_INPUT_LEN_;

// Index of the next word that `get_fuzz_input()` returns.
extern u64 FUZZ_INPUT_CONSUMED_;

// Value of the ZX_FUZZ_PATH environment variable. Borrowed from envp and set
// once during process startup; lib/panic.cc writes crash inputs under it and
// lib/fuzz.cc writes its end-of-run report there.
extern char const *FUZZ_PATH_;

// Returns the next u64 of the current fuzz input. Consuming more input than
// the engine provided is a fuzz target bug, so this panics instead of reading
// out of bounds.
//
// This is fuzzer plumbing, not target code: keep it out of the coverage map so
// its hit count can't look like target progress.
[[nodiscard]] __attribute__((no_sanitize("coverage"))) inline u64
get_fuzz_input() {
    u64 const consumed = FUZZ_INPUT_CONSUMED_;
    if (consumed >= FUZZ_INPUT_LEN_) [[unlikely]] {
        panic();
    }
    FUZZ_INPUT_CONSUMED_ = add_unsafe_u64(consumed, 1);
    return FUZZ_INPUT_[consumed];
}

typedef void (*fuzz_one_fn)(void *_Nullable usr_ctx);

struct FuzzParams {
    void *_Nullable usr_ctx;
    fuzz_one_fn fuzz_one;
};

void fuzz(FuzzParams params);

} // namespace zx
