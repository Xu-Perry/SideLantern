/**
 * @file drivers/windows-vdd/src/Trace.h
 * @brief WPP software tracing configuration for SideLanternVDD.
 */
#pragma once

// Tracing GUID - 56a358f2-e99c-4bd0-b474-27b20581094f
#define WPP_CONTROL_GUIDS \
  WPP_DEFINE_CONTROL_GUID( \
    SideLanternVDDTraceGuid, \
    (56a358f2, e99c, 4bd0, b474, 27b20581094f), \
    WPP_DEFINE_BIT(SLVDD_ALL_INFO) \
    WPP_DEFINE_BIT(TRACE_DRIVER) \
    WPP_DEFINE_BIT(TRACE_DEVICE) \
    WPP_DEFINE_BIT(TRACE_QUEUE) \
  )

#define WPP_FLAG_LEVEL_LOGGER(flag, level) \
  WPP_LEVEL_LOGGER(flag)

#define WPP_FLAG_LEVEL_ENABLED(flag, level) \
  (WPP_LEVEL_ENABLED(flag) && \
   WPP_CONTROL(WPP_BIT_##flag).Level >= level)

#define WPP_LEVEL_FLAGS_LOGGER(lvl, flags) \
  WPP_LEVEL_LOGGER(flags)

#define WPP_LEVEL_FLAGS_ENABLED(lvl, flags) \
  (WPP_LEVEL_ENABLED(flags) && WPP_CONTROL(WPP_BIT_##flags).Level >= lvl)

// begin_wpp config
// FUNC Trace{FLAG=SLVDD_ALL_INFO}(LEVEL, MSG, ...);
// FUNC TraceEvents(LEVEL, FLAGS, MSG, ...);
// end_wpp

#if UMDF_VERSION_MAJOR == 2 && UMDF_VERSION_MINOR == 0
  #define SLVDD_TRACING_ID L"SideLantern\\UMDF2.0\\SideLanternVDD V1.0"
#endif
