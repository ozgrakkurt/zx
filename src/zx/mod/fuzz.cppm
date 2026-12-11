export module zx:fuzz;
import :def;
import :slice;
import :arith;
import :assert;

export namespace zx {

struct FuzzInput {
    Slice<u8> m_knobs;
    SliceMut<u8> m_limits;
    u64 m_offset;
    bool is_crash_input;

    // Should only be used by the fuzz engine
    static FuzzInput init_(Slice<u8> knobs, SliceMut<u8> limits,
                           bool is_crash_input) {
        assert(knobs.len() == limits.len());

        return FuzzInput{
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
                // We do this to not crash like this when re-running previously
                // crashing inputs. This will just run the fuzz target and
                // shouldn't crash. If it crashes with 0 input then we found a
                // bug in the current target by coincidence.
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
// The pointer it returns will be passed as `usr_ctx` to the `fuzz_target`
// function.
void *fuzz_target_setup();

// Expected to be defined by the specific fuzz target in
// src/<entry>/fuzz/<fuzz_target_name>.cc
//
// Called repeatedly with different outputs to run the fuzz test.
//
// Should always produce the same result given the same input.
// Meaning it should be deterministic and idempotent.
void fuzz_target(void *usr_ctx, FuzzInput *input);

} // namespace zx
