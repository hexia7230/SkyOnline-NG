#pragma once
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <set>
#include <mutex>
#include <unordered_map>
#include <string>
#include <cstdint>
#include "net.h"
#include "interpolation.h"

enum class GhostState { Online, Suspect, Offline };

/**
 * Stores the dual-actor state for each remote ghost player.
 * Architecture: [Navigation Marker (Invisible)] + [Visible Ghost Actor]
 */
struct GhostActor {
  RE::ObjectRefHandle handle;        // Visible Ghost Actor

  RE::Actor *actorCache  = nullptr;

  std::string locationName;
  std::string playerName;

  uint64_t lastReceivedAt     = 0;
  uint64_t lastUpdate         = 0;
  uint64_t lastRemovedAt      = 0;

  // Target Server Coordinates (used only as fallback if interpolator fails)
  float serverX    = 0.0f;
  float serverY    = 0.0f;
  float serverZ    = 0.0f;
  float serverRotZ = 0.0f;

  GhostState state     = GhostState::Offline;
  bool needsDespawn    = false;
  bool isInitialized   = false;
  bool isCollisionEnabled = false;
};

class ActorManager {
public:
  static ActorManager &Get() {
    static ActorManager instance;
    return instance;
  }

  void Update(float delta);
  void OnSnapshotReceived(uint32_t playerID, const PositionPacket &packet);
  void OnMetadataReceived(uint32_t playerID, const char *name);
  void RemovePlayer(uint32_t playerID);
  void CleanupGhosts();
  bool IsGhostManaged(RE::Actor *a_actor);
  bool TryBlockActivation(RE::TESObjectREFR *a_activatedRef);
  bool IsModActive() const;
  size_t GetGhostCount();
  std::string GetDebugStatus();
  void ForceSpawnDebugGhost();

private:
  ActorManager() = default;

  // 各 .cpp ファイルで共有するローカル時刻取得ユーティリティ
  static uint64_t Now();

  void SpawnGhost(uint32_t id, GhostActor &ghost);
  void DespawnGhostFully(uint32_t id, GhostActor &ghost, bool a_immediate = false);

  // 毎フレーム: 目標座標へ補間移動
  void TickActor(uint32_t id, GhostActor &ghost, float delta);

  // Garbage Collection
  void PerformGarbageCollection();
  void DespawnUntrackedActor(RE::Actor *a_actor);

  // Internal helpers
  bool IsGhostManagedInternal(RE::Actor *a_actor);
  bool IsVisible(const std::string &location);
  bool IsLocationAllowed() const;

  mutable std::recursive_mutex mtx;
  // プレイヤー名キャッシュ（クリーンアップ時も保持する）
  std::unordered_map<uint32_t, std::string> nameCache;

  std::unordered_map<uint32_t, GhostActor> ghosts;
  std::unordered_map<RE::FormID, uint32_t> managedFormIDs; // FormID -> PlayerID for O(1) lookups
  Interpolator interpolator;

  RE::TESNPC    *ghostTemplate  = nullptr;  // SkyOnlineNPC
  RE::TESFaction *onlineFaction = nullptr;  // OnlineFaction

  std::string currentLocation;
  RE::NiPoint3 lastSentPos{};
  uint64_t     lastSentAt   = 0;
  float        idleTimer    = 0.0f;
  bool         playerIsIdle = false;
  float        gcTimer      = 60.0f;

  std::set<RE::FormID>        pendingDeletions; // 削除フェーズ開始済みのアクター
  std::map<RE::FormID, float> safeDeleteQueue;  // 削除実行までの待機カウントダウン（秒数）
};
