#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Config {

// The following constants have been removed as they are no longer needed
// after moving to the AI-driven Marker-Follow synchronization architecture:
// SEND_RATE, INTERPOLATION_DELAY, UPDATE_INTERVAL_MS

static constexpr uint32_t MAX_GHOSTS = 15;
static constexpr float IDLE_TIMEOUT = 5.0f;
static constexpr float IDLE_HEARTBEAT_SEC = 60.0f;
static constexpr float SEND_DISTANCE_THRESHOLD = 350.0f; // Distance traveled to trigger a server update
static constexpr uint64_t SYNC_DELAY_MS = 5000;        // 5s delay to buffer the 5s server updates

struct Settings {
  std::string serverURL = "wss://skyrim-online-ghost.phs350438.workers.dev/ws";
  std::string subServerURL =
      "wss://skyrim-online-ghost.bifu7230.workers.dev/ws";
  std::string playerName = "Adventurer";

  // Blacklisted location EditorIDs (empty = allow all)
  std::vector<std::string> blockedLocations;
};

bool Load();
const Settings &Get();

/**
 * Checks if a given location EditorID is allowed for ghost spawning.
 * @param location The EditorID of the location (WorldSpace or Interior Cell).
 * @return True if permitted, false if blocked in the config.
 */
inline bool IsLocationAllowed(const std::string &location) {
  const auto &blocked = Get().blockedLocations;
  if (blocked.empty())
    return true;
  for (const auto &b : blocked) {
    if (b == location)
      return false;
  }
  return true;
}

} // namespace Config
