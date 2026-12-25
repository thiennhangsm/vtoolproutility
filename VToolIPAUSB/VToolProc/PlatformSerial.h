#pragma once

#include <stddef.h>

/// Caller must not free. Empty string if unavailable.
const char *kratius_platform_serial_cstr(void);