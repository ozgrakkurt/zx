export module zx:fuzz;
import :def;
import :slice;
import :arith;
import :assert;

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
        assert(this->m_offset < this->m_knobs.len());
        u8 const out = this->m_knobs.read_unsafe(this->m_offset);

        this->m_offset++;

        if (out >= limit) {
            if (this->is_crash_input) {
                // We do this to not crash when re-running previously
                // crashing inputs.
                //
                // Specifically, we want to handle a case where we have some value >= limit here because
                // the code for the fuzz target changed which cause the limit to be lower than what it was before
                // when this saved crash input happened.
                //
                // This will just run the fuzz target and exit because the target is expected to always accept 0 knob values.
                // If the target crashes anyway, then we coincidentally found a bug in the fuzz target.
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
void *target_setup();

// Expected to be defined by the specific fuzz target in
// src/<entry>/fuzz/<fuzz_target_name>.cc
//
// Called before each call to `target` to construct a user-defined input based on the given `Input`.
// 
// The returned pointer will be passed as `usr_input` to the `target` function.
//
// The reason we want to have a seperate function for this is so we can avoid coverage pollution cause by input
//  construction operations.
//
// This function is expected to be idempotent and deterministic, meaning we expect it to generate the same exact output
// given the same FuzzInput.
void *target_make_input(void* usr_ctx, FuzzInput* input);

// Expected to be defined by the specific fuzz target in
// src/<entry>/fuzz/<fuzz_target_name>.cc
//
// Called repeatedly with different outputs to run the fuzz test.
//
// Should always produce the same result given the same input.
// Meaning it should be deterministic and idempotent.
void target(void *usr_ctx, void* usr_input);

// Used by panic_handler to save a crashing input to disk so it can be retried on next fuzz runs.
Fuzz const* INPUT_;

// Set to true only when the fuzz target code is executing.
// 
// This is used by the panic_handler to determine if it should save the crashing input to disk. if this is false
//   then the crash happened in non fuzz target code so there is no need to save the input.
bool GUARD_;

} // namespace fuzz

} // export namespace zx
