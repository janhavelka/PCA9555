/**
 * @file BuildConfig.h
 * @brief Build-time configuration for examples.
 *
 * Define LOG_LEVEL via build_flags in platformio.ini, or accept defaults here.
 */

#pragma once

/// @brief Tagged logs: 0=off, 1=errors, 2..4=errors, warnings and info.
/// Direct Serial output and the runtime verbose switch are independent of this level.
#ifndef LOG_LEVEL
#define LOG_LEVEL 2
#endif
