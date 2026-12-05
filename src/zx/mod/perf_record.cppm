export module zx:perf_record;
import :perf_event;
import :sys;
import :def;
import :arith;

export namespace zx {

namespace perf_record {

enum class HwIndex_ : u8_c {
    Cycles = 0,
    Instructions,
    BranchInstructions,
    BranchMisses,
    CacheMisses,

    Count,
};

constexpr u64 N_HW_EVENTS_ = (u64)HwIndex_::Count;

constexpr perf_event::PerfEventHwId HW_CONFIGS_[N_HW_EVENTS_] = {
    perf_event::PerfEventHwId::CountHwCpuCycles,
    perf_event::PerfEventHwId::CountHwInstructions,
    perf_event::PerfEventHwId::CountHwBranchInstructions,
    perf_event::PerfEventHwId::CountHwBranchMisses,
    perf_event::PerfEventHwId::CountHwCacheMisses,
};

// Layout the kernel writes for a PERF_FORMAT_GROUP read with
// PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING:
//   u64 nr, time_enabled, time_running;
//   struct { u64 value; } values[nr];
// The values are in the order the events were added to the group, which is
// HW_CONFIGS_ order here (group leader first).
struct GroupCount_ {
    u64 m_nr;
    u64 m_time_enabled;
    u64 m_time_running;
    u64 m_values[N_HW_EVENTS_];
};

static_assert(sizeof(GroupCount_) == 3 * 8 + N_HW_EVENTS_ * 8);

struct Measurements {};

struct Recorder {
    inline static InitStatus init(Recorder *out) {}
    inline LapStatus lap(Measurements *out) {}
};

} // namespace perf_record

} // namespace zx
