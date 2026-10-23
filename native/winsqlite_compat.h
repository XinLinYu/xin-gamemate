#pragma once

#include <sdkddkver.h>

#if defined(NTDDI_WIN11_ZN) && NTDDI_VERSION < NTDDI_WIN11_ZN
// SDK 26100 hides this alias although older SQLite declarations still use it.
typedef const char* sqlite3_filename;
#endif

#include <winsqlite/winsqlite3.h>
