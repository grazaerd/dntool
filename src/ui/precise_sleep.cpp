// Precise sleep for the app loop and worker waits: based on
// https://github.com/blat-blatnik/Snippets/blob/main/precise_sleep.c
// Only the high-resolution waitable timer path is kept (Windows 10 1803+, target 22H2+);
// the legacy Sleep-slice fallback branch is intentionally not included.
#include "ui/precise_sleep.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#include <cstdint>
#include <mutex>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace {

struct PreciseSleepGlobal {
    INT64 schedulerPeriodMs = 1;
    INT64 qpcPerSecond = 1;

    PreciseSleepGlobal() {
        LARGE_INTEGER qpf = {};
        QueryPerformanceFrequency(&qpf);
        if (qpf.QuadPart > 0) qpcPerSecond = qpf.QuadPart;

        TIMECAPS caps = {};
        if (timeGetDevCaps(&caps, sizeof(caps)) == TIMERR_NOERROR && caps.wPeriodMin > 0) {
            schedulerPeriodMs = (INT64)caps.wPeriodMin;
            timeBeginPeriod(caps.wPeriodMin);
        }
    }
};

struct PreciseSleepThreadTimer {
    HANDLE timer = NULL;

    PreciseSleepThreadTimer() {
        timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    }
    ~PreciseSleepThreadTimer() {
        if (timer != NULL) CloseHandle(timer);
    }
};

PreciseSleepGlobal& GlobalState() {
    static PreciseSleepGlobal s_global;
    return s_global;
}

// Each thread gets its own waitable timer so the UI loop and audio worker can sleep concurrently.
HANDLE ThreadTimer() {
    thread_local PreciseSleepThreadTimer s_timer;
    return s_timer.timer;
}

} // namespace

namespace dntui {

void precise_sleep(double seconds) {
    if (!(seconds > 0.0)) return;

    PreciseSleepGlobal& global = GlobalState();
    LARGE_INTEGER qpc = {};
    QueryPerformanceCounter(&qpc);
    const INT64 targetQpc = qpc.QuadPart + (INT64)(seconds * (double)global.qpcPerSecond);

    HANDLE timer = ThreadTimer();
    if (timer != NULL) {
        const double kTolerance = 0.00102; // 1.02 ms: wait well past the target, then spin
        const INT64 maxTicks = global.schedulerPeriodMs * 9500; // shorter than one scheduler period (100 ns units)
        for (;;) {
            const double remainingSeconds = (double)(targetQpc - qpc.QuadPart) / (double)global.qpcPerSecond;
            const INT64 sleepTicks = (INT64)((remainingSeconds - kTolerance) * 10000000.0);
            if (sleepTicks <= 0) break;

            LARGE_INTEGER due = {};
            due.QuadPart = -(sleepTicks > maxTicks ? maxTicks : sleepTicks);
            SetWaitableTimerEx(timer, &due, 0, NULL, NULL, NULL, 0);
            WaitForSingleObject(timer, INFINITE);
            QueryPerformanceCounter(&qpc);
        }
    }

    while (qpc.QuadPart < targetQpc) {
        YieldProcessor();
        QueryPerformanceCounter(&qpc);
    }
}

} // namespace dntui
