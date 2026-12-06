import zx;

using namespace zx;

// Hardware counters require perf_event_open for unprivileged users
// (kernel.perf_event_paranoid); same requirement as test/time.cc.
int main(void) {
    Backtrace err_bt = Backtrace::init();

    perf_record::Recorder rec;
    perf_record::Recorder::InitStatus const init_status =
        perf_record::Recorder::init(&err_bt, &rec);
    assert_with_trace(init_status == perf_record::Recorder::InitStatus::Ok,
                      &err_bt);

    // Something to measure. Its instruction count is not asserted: -O2 may fold
    // the loop away and the first interval may then be tiny.
    u64 sum = 0;
    for (u64 i = 0; i < 100000; i++) {
        sum += i;
    }
    (void)sum;

    perf_record::Measurements m;
    assert_with_trace(
        rec.lap(&err_bt, &m) == perf_record::Recorder::LapStatus::Ok, &err_bt);
    // A successful lap means the group was scheduled the whole interval, so it
    // must have counted the instruction stream that got us here.
    assert(m.cycles > 0);
    assert(m.instructions > 0);

    // A fresh anonymous mapping is guaranteed to fault on first touch, so the
    // second lap must see those minor faults in its getrusage delta.
    constexpr u64 FAULT_BYTES = 64 * 1024;
    u8 *fault_mem = nullptr;
    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::mmap(&err_bt, nullptr, FAULT_BYTES,
                                    sys::PROT_READ | sys::PROT_WRITE,
                                    sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1,
                                    0, &fault_mem),
                      &err_bt);
    assert(fault_mem != nullptr);
    volatile u8 *fault_ptr = fault_mem;
    for (u64 i = 0; i < FAULT_BYTES; i += 4096) {
        fault_ptr[i] = (u8)i;
    }

    perf_record::Measurements m2;
    assert_with_trace(
        rec.lap(&err_bt, &m2) == perf_record::Recorder::LapStatus::Ok, &err_bt);
    assert(m2.page_faults > 0);
    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::munmap(&err_bt, fault_mem, FAULT_BYTES),
                      &err_bt);

    rec.deinit();

    // `deinit` restores the -1 fd sentinel, so a further lap must refuse
    // instead of reading from a stale descriptor.
    perf_record::Measurements m3;
    assert_with_trace(rec.lap(&err_bt, &m3) ==
                          perf_record::Recorder::LapStatus::NotInitialized,
                      &err_bt);

    return 0;
}
