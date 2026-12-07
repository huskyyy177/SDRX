/* Windows implementation of liquid-dsp's timer API.
 * Copyright (c) 2026 SDRX contributors. SPDX-License-Identifier: MIT
 * Replaces the POSIX timer.c from liquid-dsp 1.8.3 on Windows only.
 */
#include <windows.h>
#include <stdlib.h>
#include "liquid.h"

struct liquid_timer_s { int type; double started; };

static double liquid_windows_time(int type)
{
    if (type == LIQUID_TIMER_CLOCK) {
        LARGE_INTEGER counter, frequency;
        if (!QueryPerformanceFrequency(&frequency) || !QueryPerformanceCounter(&counter)) return -1.0;
        return (double)counter.QuadPart / (double)frequency.QuadPart;
    }
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return -1.0;
    ULARGE_INTEGER k, u;
    k.LowPart = kernel.dwLowDateTime; k.HighPart = kernel.dwHighDateTime;
    u.LowPart = user.dwLowDateTime; u.HighPart = user.dwHighDateTime;
    return ((double)k.QuadPart + (double)u.QuadPart) * 1.0e-7;
}

liquid_timer liquid_timer_create(int type)
{
    if (type != LIQUID_TIMER_CLOCK && type != LIQUID_TIMER_RUSAGE) return NULL;
    liquid_timer timer = (liquid_timer)malloc(sizeof(struct liquid_timer_s));
    if (!timer) return NULL;
    timer->type = type;
    if (liquid_timer_tic(timer) != LIQUID_OK) { free(timer); return NULL; }
    return timer;
}

int liquid_timer_destroy(liquid_timer timer) { free(timer); return LIQUID_OK; }
int liquid_timer_tic(liquid_timer timer)
{
    timer->started = liquid_windows_time(timer->type);
    return timer->started >= 0.0 ? LIQUID_OK : LIQUID_EINT;
}
float liquid_timer_toc(liquid_timer timer)
{
    double now = liquid_windows_time(timer->type);
    return now >= 0.0 ? (float)(now - timer->started) : -1.0f;
}
liquid_timer liquid_tic(void) { return liquid_timer_create(LIQUID_TIMER_CLOCK); }
float liquid_toc(liquid_timer timer)
{
    float elapsed = liquid_timer_toc(timer);
    liquid_timer_destroy(timer);
    return elapsed;
}
