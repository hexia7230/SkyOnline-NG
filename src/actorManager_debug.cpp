// Debug & Status: ForceSpawnDebugGhost / GetDebugStatus
#include "actorManager.h"
#include "config.h"

// =========================================================
// ForceSpawnDebugGhost
// コンソールコマンド ForceSpawnTest から呼び出す。
// プレイヤーの150u横にデバッグゴーストをスポーンさせ、
// スポーン・補間・デスポーンの動作確認に使う。
// =========================================================
void ActorManager::ForceSpawnDebugGhost() {
  std::lock_guard<std::recursive_mutex> lock(mtx);
  auto *player = RE::PlayerCharacter::GetSingleton();
  if (!player)
    return;

  constexpr uint32_t DEBUG_ID = 0xDEB06;
  uint64_t now = Now();
  RE::NiPoint3 pos = player->GetPosition();
  pos.x += 150.0f; // プレイヤーの右横にスポーン

  auto &ghost = ghosts[DEBUG_ID];
  ghost.lastReceivedAt = now;
  ghost.locationName = currentLocation;
  ghost.playerName = "DebugGhost";
  ghost.needsDespawn = false;
  ghost.serverX = pos.x;
  ghost.serverY = pos.y;
  ghost.serverZ = pos.z;
  ghost.serverRotZ = player->GetAngle().z;
  ghost.state = GhostState::Online;

  // 補間バッファにも初期スナップショットを投入（動作確認用）
  Snapshot snap{};
  snap.x = pos.x;
  snap.y = pos.y;
  snap.z = pos.z;
  snap.rotZ = ghost.serverRotZ;
  snap.time = now;
  interpolator.OnSnapshotReceived(DEBUG_ID, snap);

  SKSE::log::info("[Debug] デバッグゴーストをリクエスト (id=0x{:X}, loc={})",
                  DEBUG_ID, currentLocation);
}

// =========================================================
// GetDebugStatus
// 現在の接続状態・ゴースト一覧を文字列で返す（通知・ログ用）
// =========================================================
std::string ActorManager::GetDebugStatus() {
  std::lock_guard<std::recursive_mutex> lock(mtx);
  std::string s = "Location:[" + currentLocation +
                  "] Ghosts:" + std::to_string(ghosts.size()) + "/" +
                  std::to_string(Config::MAX_GHOSTS);

  for (auto &[id, g] : ghosts) {
    std::string st = (g.state == GhostState::Online)    ? "Online"
                     : (g.state == GhostState::Suspect) ? "Suspect"
                                                        : "Offline";
    s += "\n  id:" + std::to_string(id) + " name:" + g.playerName +
         " state:" + st + " spawned:" + (g.actorCache ? "Y" : "N");
  }
  return s;
}
