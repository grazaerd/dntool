#pragma once

// High-resolution sleep (precise_sleep.c approach by blat-blatnik):
// CreateWaitableTimerExW(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION) + short wait slices +
// QueryPerformanceCounter spin for the last ~1 ms. Call directly instead of Sleep().
namespace dntui {
void precise_sleep(double seconds);
}
