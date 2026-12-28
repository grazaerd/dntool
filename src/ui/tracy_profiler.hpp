// tracy_profiler.hpp - optional Tracy profiler instrumentation (built only with -DDNTOOLS_ENABLE_TRACY=ON).
//
// Default builds (DNTOOLS_ENABLE_TRACY OFF in CMake, the default) compile every macro here to a
// no-op and do not include or link any Tracy code. When enabled (CMake option
// -DDNTOOLS_ENABLE_TRACY=ON), TracyClient from lib/tracy is linked and the same macros become
// real Tracy zones/frames/messages.
#pragma once

#ifdef DNTOOLS_ENABLE_TRACY
#  include <tracy/Tracy.hpp>
#  define DNTOOLS_TRACY_ENABLED 1
#  define DNTOOLS_TRACY_ZONE() ZoneScoped
#  define DNTOOLS_TRACY_ZONE_N(name) ZoneScopedN(name)
#  define DNTOOLS_TRACY_ZONE_C(color) ZoneScopedC(color)
#  define DNTOOLS_TRACY_FRAME() FrameMark
#  define DNTOOLS_TRACY_MESSAGE(text) TracyMessageL(text)
#  define DNTOOLS_TRACY_SET_THREAD_NAME(name) tracy::SetThreadName(name)
#  define DNTOOLS_TRACY_PLOT(name, value) TracyPlot(name, value)
#else
#  define DNTOOLS_TRACY_ENABLED 0
#  define DNTOOLS_TRACY_ZONE() ((void)0)
#  define DNTOOLS_TRACY_ZONE_N(name) ((void)0)
#  define DNTOOLS_TRACY_ZONE_C(color) ((void)0)
#  define DNTOOLS_TRACY_FRAME() ((void)0)
#  define DNTOOLS_TRACY_MESSAGE(text) ((void)0)
#  define DNTOOLS_TRACY_SET_THREAD_NAME(name) ((void)0)
#  define DNTOOLS_TRACY_PLOT(name, value) ((void)0)
#endif
