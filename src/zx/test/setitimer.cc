import zx;

using namespace zx;

static constexpr sys::ITimerVal ZERO_TIMER = {
    .it_interval = {.tv_sec = 0, .tv_usec = 0},
    .it_value = {.tv_sec = 0, .tv_usec = 0},
};

static bool timeval_is_zero(sys::TimeVal const *tv) {
    return tv->tv_sec == 0 && tv->tv_usec == 0;
}

static void test_real_timer(Backtrace *err_bt) {
    // Start from a known state: a timer may have been inherited across exec.
    assert_with_trace(
        sys::SetITimerStatus::Ok ==
            sys::setitimer(err_bt, sys::ITIMER_REAL, &ZERO_TIMER, nullptr),
        err_bt);

    // Arm a one-shot timer far enough in the future that it cannot fire while
    // the test runs.
    sys::ITimerVal const one_shot = {
        .it_interval = {.tv_sec = 0, .tv_usec = 0},
        .it_value = {.tv_sec = 3600, .tv_usec = 500000},
    };

    // The timer was just disarmed, so the readback must be empty.
    sys::ITimerVal old = one_shot;
    assert_with_trace(
        sys::SetITimerStatus::Ok ==
            sys::setitimer(err_bt, sys::ITIMER_REAL, &one_shot, &old),
        err_bt);
    assert(timeval_is_zero(&old.it_interval));
    assert(timeval_is_zero(&old.it_value));

    // Replacing the one-shot with an interval timer reports the remaining
    // time of the timer it replaced.
    sys::ITimerVal const interval = {
        .it_interval = {.tv_sec = 3600, .tv_usec = 0},
        .it_value = {.tv_sec = 3600, .tv_usec = 0},
    };
    assert_with_trace(
        sys::SetITimerStatus::Ok ==
            sys::setitimer(err_bt, sys::ITIMER_REAL, &interval, &old),
        err_bt);
    assert(timeval_is_zero(&old.it_interval));
    assert(old.it_value.tv_sec > 0);
    assert(old.it_value.tv_sec <= one_shot.it_value.tv_sec);
    assert(old.it_value.tv_usec >= 0);
    assert(old.it_value.tv_usec < 1000000);

    // Disarming reports the interval timer that was just replaced.
    assert_with_trace(
        sys::SetITimerStatus::Ok ==
            sys::setitimer(err_bt, sys::ITIMER_REAL, &ZERO_TIMER, &old),
        err_bt);
    assert(old.it_interval.tv_sec == interval.it_interval.tv_sec);
    assert(old.it_interval.tv_usec == interval.it_interval.tv_usec);
    assert(old.it_value.tv_sec > 0);
    assert(old.it_value.tv_sec <= interval.it_value.tv_sec);

    // A null new_value is rejected: the kernel's handling of it is a
    // deprecated misfeature, so the wrapper never forwards it.
    assert_with_trace(
        sys::SetITimerStatus::Nullptr ==
            sys::setitimer(err_bt, sys::ITIMER_REAL, nullptr, nullptr),
        err_bt);

    // Only ITIMER_REAL, ITIMER_VIRTUAL and ITIMER_PROF are valid selectors.
    assert_with_trace(sys::SetITimerStatus::EInval ==
                          sys::setitimer(err_bt, 3, &one_shot, nullptr),
                      err_bt);
    assert_with_trace(sys::SetITimerStatus::EInval ==
                          sys::setitimer(err_bt, -1, &one_shot, nullptr),
                      err_bt);
}

static void test_cpu_timers(Backtrace *err_bt) {
    i32 const selectors[] = {sys::ITIMER_VIRTUAL, sys::ITIMER_PROF};

    // zx_start_setup_ arms ITIMER_VIRTUAL as the test watchdog when ZX_TEST is
    // set. Testing that selector has to overwrite the watchdog, so remember
    // the remaining time on the disarm below and put it back before returning;
    // otherwise the rest of this test would run without a timeout.
    sys::ITimerVal watchdog = ZERO_TIMER;

    for (u64 i = 0; i < sizeof(selectors) / sizeof(selectors[0]); i++) {
        i32 const which = selectors[i];

        sys::ITimerVal prior = ZERO_TIMER;
        assert_with_trace(
            sys::SetITimerStatus::Ok ==
                sys::setitimer(err_bt, which, &ZERO_TIMER, &prior),
            err_bt);

        if (which == sys::ITIMER_VIRTUAL) {
            watchdog = prior;
        }

        // The value is CPU-time based, so a 3600 second budget cannot expire
        // during the test.
        sys::ITimerVal const armed = {
            .it_interval = {.tv_sec = 0, .tv_usec = 0},
            .it_value = {.tv_sec = 3600, .tv_usec = 0},
        };
        sys::ITimerVal old = armed;
        assert_with_trace(sys::SetITimerStatus::Ok ==
                              sys::setitimer(err_bt, which, &armed, &old),
                          err_bt);
        assert(timeval_is_zero(&old.it_interval));
        assert(timeval_is_zero(&old.it_value));

        // Disarming must report the armed timer that is being replaced.
        old = ZERO_TIMER;
        assert_with_trace(sys::SetITimerStatus::Ok ==
                              sys::setitimer(err_bt, which, &ZERO_TIMER, &old),
                          err_bt);
        assert(timeval_is_zero(&old.it_interval));
        assert(old.it_value.tv_sec > 0);
        assert(old.it_value.tv_sec <= armed.it_value.tv_sec);
    }

    // Restoring the remaining time read above grants back the few microseconds
    // this function used, which only makes the watchdog slightly more lenient.
    // With ZX_TEST unset the saved value is zero and this disarms nothing.
    assert_with_trace(
        sys::SetITimerStatus::Ok ==
            sys::setitimer(err_bt, sys::ITIMER_VIRTUAL, &watchdog, nullptr),
        err_bt);
}

static void test_efault(Backtrace *err_bt) {
    // An unmapped page makes the kernel's copy_from_user fail.
    u8 *mem = nullptr;
    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::mmap(err_bt, nullptr, 4096, sys::PROT_NONE,
                                    sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1,
                                    0, &mem),
                      err_bt);

    assert_with_trace(sys::SetITimerStatus::EFault ==
                          sys::setitimer(err_bt, sys::ITIMER_REAL,
                                         (sys::ITimerVal const *)mem, nullptr),
                      err_bt);

    assert_with_trace(sys::MMapStatus::Ok == sys::munmap(err_bt, mem, 4096),
                      err_bt);
}

int main() {
    Backtrace err_bt = Backtrace::init();

    test_real_timer(&err_bt);
    test_cpu_timers(&err_bt);
    test_efault(&err_bt);
}
