#pragma once

// Temporary profiling must not take clocks, format messages or queue writes
// in the regular client. Enable only for an intentional profiling build.
#ifndef PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
#define PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS 0
#endif
