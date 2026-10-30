#pragma once

#include <atomic>
#include "game_library.h"

namespace gamemate {
// Runs on the dedicated metadata thread, never on the UI or launch runner.
// Returns false when some online data could not be obtained; local data is kept.
bool RefreshSteamMetadata(GameLibrary& library, const std::atomic<bool>& cancelled);
}
