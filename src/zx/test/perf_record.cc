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

    // page_alloc prefaults the mapping with MAP_POPULATE, so the allocation
    // itself must show up as page faults in the second getrusage delta. Touch
    // the pages to make sure they are resident.
    constexpr u64 FAULT_BYTES = 64 * 1024;
    u8 *fault_mem = nullptr;
    assert_with_trace(
        page_alloc::AllocStatus::Ok ==
            page_alloc::alloc_4kb(&err_bt, FAULT_BYTES, &fault_mem),
        &err_bt);

    volatile u8 *fault_ptr = fault_mem;
    for (u64 i = 0; i < FAULT_BYTES; i += 4096) {
        fault_ptr[i] = (u8)i;
    }

    perf_record::Measurements m2;
    assert_with_trace(
        rec.lap(&err_bt, &m2) == perf_record::Recorder::LapStatus::Ok, &err_bt);
    assert(m2.page_faults > 0);
    assert_with_trace(page_alloc::FreeStatus::Ok ==
                          page_alloc::free(&err_bt, fault_mem, FAULT_BYTES),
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
