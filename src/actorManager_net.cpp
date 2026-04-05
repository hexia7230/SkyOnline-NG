// actorManager_net.cpp
// Network Events: OnSnapshotReceived / OnMetadataReceived / RemovePlayer
#include "actorManager.h"

// =========================================================
// OnSnapshotReceived
//
// BUG FIX #6 (NPCが動かない主因):
//   旧コード: snap.time = packet.timestamp  ← サーバー側の時刻 (UNIX epoch ms 等)
//   修正後:   snap.time = now               ← ローカルSteadyClock (ms)
//
//   理由: Interpolate() の renderTime = Now() はローカルSteadyClockを使う。
//   スナップショットとrenderTimeの時刻ベースが異なると、
//   補間の t が常に0か1の範囲外になり、NPCが全く動かない。
//   受信時刻(now)で統一することで正しく補間される。
// =========================================================
void ActorManager::OnSnapshotReceived(uint32_t playerID,
                                      const PositionPacket &packet) {
  std::lock_guard<std::recursive_mutex> lock(mtx);
  uint64_t now = Now();
  auto &ghost  = ghosts[playerID];

  // 永続キャッシュに名前があればそれを使う
  if (ghost.playerName.empty() || ghost.playerName == "Adventurer") {
    if (nameCache.count(playerID)) {
      ghost.playerName = nameCache[playerID];
    }
  }

  ghost.lastReceivedAt = now;
  ghost.state          = GhostState::Online;
  ghost.locationName   = std::string(packet.locationName, strnlen(packet.locationName, sizeof(packet.locationName)));
  ghost.lastUpdate     = now;
  ghost.needsDespawn   = false;

  ghost.serverX    = packet.x;
  ghost.serverY    = packet.y;
  ghost.serverZ    = packet.z;
  ghost.serverRotZ = packet.rotZ;

  // 補間バッファへ投入
  Snapshot snap{};
  snap.x          = packet.x;
  snap.y          = packet.y;
  snap.z          = packet.z;
  snap.rotZ       = packet.rotZ;
  snap.time       = now;            // BUG FIX #6: packet.timestamp ではなく now
  snap.flags      = packet.flags;
  snap.weaponType = packet.weaponType;

  interpolator.OnSnapshotReceived(playerID, snap);
}

// =========================================================
// OnMetadataReceived
// =========================================================
void ActorManager::OnMetadataReceived(uint32_t playerID, const char *name) {
  std::lock_guard<std::recursive_mutex> lock(mtx);
  std::string newName = (name && name[0] != '\0') ? name : "Adventurer";
  
  // 永続キャッシュに保存
  nameCache[playerID] = newName;
  
  // アクティブなゴーストにも反映
  if (ghosts.count(playerID)) {
    ghosts[playerID].playerName = newName;
  }
}

// =========================================================
// RemovePlayer
// =========================================================
void ActorManager::RemovePlayer(uint32_t playerID) {
  std::lock_guard<std::recursive_mutex> lock(mtx);
  if (ghosts.count(playerID))
    ghosts[playerID].needsDespawn = true;
}
