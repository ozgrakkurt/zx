export module zx:perf_record;
import :perf_event;
import :sys;
import :def;
import :arith;
import :assert;
import :backtrace;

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

// Event counts between two points in time. These measurements aren't meaninful
// between different computers/CPUs etc.
//
// They are measured in a best effort way so some invalid measurement might
// create zero values or meaningless values.
//
// They are intended to be a signal for understanding that is limiting the
// performance of a piece of code.
struct Measurements {
    // from perf_event_open
    u64 cycles;
    u64 instructions;
    u64 branch_instructions;
    u64 branch_misses;
    u64 cache_misses;
    // from RUsage
    u64 context_switches;
    u64 page_faults;
};

// Opened once with `init()` and then sampled with `lap()` until `deinit()`;
// the counters run the whole time, so consecutive laps tile the interval since
// `init()`.
struct Recorder {
    i32 m_fds[N_HW_EVENTS_];
    GroupCount_ m_prev_counts;
    sys::RUsage m_prev_usage;

    inline static void cleanup_(Recorder *rec) {
        for (u64 i = 0; i < N_HW_EVENTS_; i++) {
            if (rec->m_fds[i] >= 0) {
                sys::CloseStatus const status =
                    sys::close(nullptr, rec->m_fds[i]);
                // Nothing useful can be done from a failed close, and this is
                // the cleanup path; keep it out of the caller's way.
                assert_dev(status == sys::CloseStatus::Ok);
                rec->m_fds[i] = -1;
            }
        }
    }

    // Result of draining the group counter buffer; `Recorder` maps it to the
    // status enum of the operation that asked for the read.
    enum class [[nodiscard]] CountsStatus_ : u8_c {
        Ok = 0,
        ReadErr,
        ShortRead,
    };

    inline static CountsStatus_ read_counts_(Backtrace *_Nullable err_bt,
                                             Recorder const *rec,
                                             GroupCount_ *out) {
        u64 n_read = 0;
        // we read using the first fd since that is the leader.
        sys::ReadStatus const status = sys::read(
            err_bt, rec->m_fds[0], (u8 *)out, sizeof(GroupCount_), &n_read);
        if (status != sys::ReadStatus::Ok) [[unlikely]] {
            return CountsStatus_::ReadErr;
        }
        if (n_read != sizeof(GroupCount_) || out->m_nr != N_HW_EVENTS_)
            [[unlikely]] {
            Backtrace::collect(err_bt);
            return CountsStatus_::ShortRead;
        }

        return CountsStatus_::Ok;
    }

    inline static u64 context_switches_(sys::RUsage const *usage,
                                        bool *invalid) {
        u64 const voluntary = i64_to_u64(usage->ru_nvcsw, invalid);
        u64 const involuntary = i64_to_u64(usage->ru_nivcsw, invalid);
        return add_u64(voluntary, involuntary, invalid);
    }

    inline static u64 page_faults_(sys::RUsage const *usage, bool *invalid) {
        u64 const minor = i64_to_u64(usage->ru_minflt, invalid);
        u64 const major = i64_to_u64(usage->ru_majflt, invalid);
        return add_u64(minor, major, invalid);
    }

    enum class [[nodiscard]] InitStatus : u8_c {
        Ok = 0,
        Nullptr,
        PerfEventOpenErr,
        IoCtlErr,
        ReadErr,
        ShortRead,
        GetRUsageErr,
        Leak,
    };

    // Acquires necessary resources from the OS and starts the measurement.
    // Use `.lap()` to get results and rebase the underlying counters.
    //
    // Calls to this init are expected to have matching deinit calls to avoid
    // the OS resources leaking.
    inline static InitStatus init(Backtrace *_Nullable err_bt, Recorder *out) {
        // Opens the five perf_event_open events as one group, resets them and
        // starts them, then takes the baseline the first `lap()` measures
        // against.

        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return InitStatus::Nullptr;
        }

        __builtin_memset(out, 0, sizeof(Recorder));
        for (u64 i = 0; i < N_HW_EVENTS_; i++) {
            out->m_fds[i] = -1;
        }

        perf_event::PerfEventAttr attr;
        __builtin_memset(&attr, 0, sizeof(attr));
        attr.type = (u32)perf_event::PerfEventTypeId::Hardware;
        attr.size = sizeof(attr);
        attr.config = (u64)HW_CONFIGS_[0];
        attr.read_format = sys::PERF_FORMAT_GROUP |
                           sys::PERF_FORMAT_TOTAL_TIME_ENABLED |
                           sys::PERF_FORMAT_TOTAL_TIME_RUNNING;
        // Start disabled so nothing is counted before the reset and enable
        // below; excluding the kernel/hypervisor keeps the counts to this
        // thread's user code, so we measure what we want and also avoid
        // permission problems since we don't expect to run with admin
        // privileges.
        attr.disabled = 1;
        attr.exclude_kernel = 1;
        attr.exclude_hv = 1;

        // pid 0 and cpu -1 attach the group to the calling thread on any cpu as
        // documented in manpage of perf_event_open. group_fd = -1 and flags =
        // 0.
        //
        // The first fd is the group leader. We will open the rest in a loop.
        // And indicate the leader by passing the first fd.
        sys::PerfEventOpenStatus const leader_status =
            sys::perf_event_open(err_bt, &attr, 0, -1, -1, 0, &out->m_fds[0]);
        if (leader_status != sys::PerfEventOpenStatus::Ok) [[unlikely]] {
            cleanup_(out);
            return InitStatus::PerfEventOpenErr;
        }

        for (u64 i = 1; i < N_HW_EVENTS_; i++) {
            // Select event to measure.
            attr.config = (u64)HW_CONFIGS_[i];
            // Pass the first fd as leader.
            sys::PerfEventOpenStatus const member_status = sys::perf_event_open(
                err_bt, &attr, 0, -1, out->m_fds[0], 0, &out->m_fds[i]);
            if (member_status != sys::PerfEventOpenStatus::Ok) [[unlikely]] {
                cleanup_(out);
                return InitStatus::PerfEventOpenErr;
            }
        }

        // Just enabling or resetting the leader effects the whole group so we
        // only operate on the leader.
        //
        // First do a reset and then enable so we get clean data.
        i64 ret = 0;
        sys::IoCtlStatus const reset_status =
            sys::ioctl(err_bt, out->m_fds[0], sys::PERF_EVENT_IOC_RESET,
                       sys::PERF_IOC_FLAG_GROUP, &ret);
        if (reset_status != sys::IoCtlStatus::Ok) [[unlikely]] {
            cleanup_(out);
            return InitStatus::IoCtlErr;
        }

        sys::IoCtlStatus const enable_status =
            sys::ioctl(err_bt, out->m_fds[0], sys::PERF_EVENT_IOC_ENABLE,
                       sys::PERF_IOC_FLAG_GROUP, &ret);
        if (enable_status != sys::IoCtlStatus::Ok) [[unlikely]] {
            cleanup_(out);
            return InitStatus::IoCtlErr;
        }

        // The baseline makes the first lap cover the interval that starts after
        // init returns instead of including the setup above.
        CountsStatus_ const counts_status =
            read_counts_(err_bt, out, &out->m_prev_counts);
        if (counts_status == CountsStatus_::ReadErr) [[unlikely]] {
            cleanup_(out);
            return InitStatus::ReadErr;
        }
        if (counts_status == CountsStatus_::ShortRead) [[unlikely]] {
            cleanup_(out);
            return InitStatus::ShortRead;
        }

        sys::GetRUsageStatus const usage_status =
            sys::getrusage(err_bt, sys::RUSAGE_THREAD, &out->m_prev_usage);
        if (usage_status != sys::GetRUsageStatus::Ok) [[unlikely]] {
            cleanup_(out);
            return InitStatus::GetRUsageErr;
        }

        return InitStatus::Ok;
    }

    // Releases the underlying OS resources.
    inline void deinit() { cleanup_(this); }

    enum class [[nodiscard]] LapStatus : u8_c {
        Ok = 0,
        Nullptr,
        NotInitialized,
        ReadErr,
        ShortRead,
        GetRUsageErr,
        InvalidRUsage,
        Multiplexed,
    };

    // Returns what was counted since the previous lap (or since init for the
    // first lap) and makes the current snapshot the new baseline. The events
    // stay running between laps, so the intervals tile the time since start.
    // Returns LapStatus::Multiplexed instead of measurements when the PMU
    // could not keep the whole group scheduled for the interval.
    inline LapStatus lap(Backtrace *_Nullable err_bt, Measurements *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return LapStatus::Nullptr;
        }
        if (this->m_fds[0] <= 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return LapStatus::NotInitialized;
        }

        GroupCount_ cur;
        CountsStatus_ const counts_status = read_counts_(err_bt, this, &cur);
        if (counts_status == CountsStatus_::ReadErr) [[unlikely]] {
            return LapStatus::ReadErr;
        }
        if (counts_status == CountsStatus_::ShortRead) [[unlikely]] {
            return LapStatus::ShortRead;
        }

        // Equal deltas mean the PMU kept the whole group scheduled for the
        // interval. Otherwise the kernel scaled the events down and the counts
        // understate the work, so refuse to report misleading numbers.
        u64 const enabled_delta = saturating_sub_u64(
            cur.m_time_enabled, this->m_prev_counts.m_time_enabled);
        u64 const running_delta = saturating_sub_u64(
            cur.m_time_running, this->m_prev_counts.m_time_running);
        if (enabled_delta != running_delta) [[unlikely]] {
            Backtrace::collect(err_bt);
            return LapStatus::Multiplexed;
        }

        sys::RUsage usage;
        sys::GetRUsageStatus const usage_status =
            sys::getrusage(err_bt, sys::RUSAGE_THREAD, &usage);
        if (usage_status != sys::GetRUsageStatus::Ok) [[unlikely]] {
            return LapStatus::GetRUsageErr;
        }

        bool invalid_usage = false;
        u64 const context_switches = context_switches_(&usage, &invalid_usage);
        u64 const page_faults = page_faults_(&usage, &invalid_usage);
        u64 const prev_context_switches =
            context_switches_(&this->m_prev_usage, &invalid_usage);
        u64 const prev_page_faults =
            page_faults_(&this->m_prev_usage, &invalid_usage);
        if (invalid_usage) [[unlikely]] {
            Backtrace::collect(err_bt);
            return LapStatus::InvalidRUsage;
        }

        Measurements const measurements = Measurements{
            .cycles = saturating_sub_u64(
                cur.m_values[(u64)HwIndex_::Cycles],
                this->m_prev_counts.m_values[(u64)HwIndex_::Cycles]),
            .instructions = saturating_sub_u64(
                cur.m_values[(u64)HwIndex_::Instructions],
                this->m_prev_counts.m_values[(u64)HwIndex_::Instructions]),
            .branch_instructions = saturating_sub_u64(
                cur.m_values[(u64)HwIndex_::BranchInstructions],
                this->m_prev_counts
                    .m_values[(u64)HwIndex_::BranchInstructions]),
            .branch_misses = saturating_sub_u64(
                cur.m_values[(u64)HwIndex_::BranchMisses],
                this->m_prev_counts.m_values[(u64)HwIndex_::BranchMisses]),
            .cache_misses = saturating_sub_u64(
                cur.m_values[(u64)HwIndex_::CacheMisses],
                this->m_prev_counts.m_values[(u64)HwIndex_::CacheMisses]),
            .context_switches =
                saturating_sub_u64(context_switches, prev_context_switches),
            .page_faults = saturating_sub_u64(page_faults, prev_page_faults),
        };

        *out = measurements;
        this->m_prev_counts = cur;
        this->m_prev_usage = usage;

        return LapStatus::Ok;
    }
};

} // namespace perf_record

} // namespace zx
