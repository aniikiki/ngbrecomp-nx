#pragma once
#include <cstdlib>

// Do not poll the process environment for host capture and logging controls
// on the console. The player still uses normal renderer and cache settings.
#ifdef NGB_FAULT_ONLY
static constexpr const char* ngb_diagnostic_env(const char*) { return nullptr; }
#else
static inline const char* ngb_diagnostic_env(const char* key) { return std::getenv(key); }
#endif
