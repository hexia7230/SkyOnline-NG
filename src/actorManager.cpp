// actorManager.cpp
// Core: Now() / Update() / IsVisible() / IsLocationAllowed() / GetGhostCount()
//
// 関数の所在:
//   actorManager_spawn.cpp  — SpawnGhost / DespawnGhostFully
//   actorManager_tick.cpp   — TickActor
//   actorManager_net.cpp    — OnSnapshotReceived / OnMetadataReceived / RemovePlayer
//   actorManager_gc.cpp     — CleanupGhosts / PerformGarbageCollection / DespawnUntrackedActor
//   actorManager_debug.cpp  — ForceSpawnDebugGhost / GetDebugStatus
#include "actorManager.h"
#include "config.h"
#include "net.h"
#include <chrono>
#include <string>
#include <cstring>

// =========================================================
// Now() — 全 actorManager_*.cpp から static メンバとして共有
// =========================================================
uint64_t ActorManager::Now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// =========================================================
// Update() — メインループ（16msごとにゲームスレッドから呼ばれる）
// =========================================================
void ActorManager::Update(float delta) {
  std::lock_guard<std::recursive_mutex> lock(mtx);
  uint64_t now = Now();

  // ── プレイヤー有効性チェック ──────────────────────────────────────────────
  auto *player = RE::PlayerCharacter::GetSingleton();
  if (!player || !player->IsHandleValid() || player->IsDeleted() || !player->GetParentCell()) {
    return;
  }

  // ── 安全削除カウントダウン（時間ベース：2.0秒待機） ──────────────────────────
  // 削除指示(SetDelete)を即座に実行せず、2.0秒間待機させる。
  // これにより、高FPS環境でも低FPS環境でも一定の安全時間を確保する。
  for (auto it = safeDeleteQueue.begin(); it != safeDeleteQueue.end(); ) {
    it->second -= delta;
    if (it->second <= 0.0f) {
      RE::FormID formID = it->first;
      SKSE::GetTaskInterface()->AddTask([formID, this]() {
        auto* actor = RE::TESForm::LookupByID<RE::Actor>(formID);
        // 最終バリデーション: 2秒経過後でも、3Dがまだ残っていたり削除済みならスキップ
        if (actor && !actor->IsDeleted() && actor->IsDisabled() && !actor->Is3DLoaded()) {
          SKSE::log::info("[DespawnGhost] 最終チェック合格。SetDelete(true)を実行: {:08X}", formID);
          actor->SetDelete(true);
        } else if (actor && !actor->IsDeleted()) {
           // まだ3Dが残っている場合は、もう1フレーム（Task経由で）待機して再トライ
           SKSE::log::warn("[DespawnGhost] 警告: 2秒経過後も3Dが残っています。安全のためスキップ: {:08X}", formID);
        }
        // フラグ類をリセット
        std::lock_guard<std::recursive_mutex> lock(mtx);
        managedFormIDs.erase(formID);
        pendingDeletions.erase(formID);
      });
      it = safeDeleteQueue.erase(it);
    } else {
      it++;
    }
  }

  // ── ロケーション追跡 ──────────────────────────────────────────────────────
  {
    auto *cell = player->GetParentCell();
    auto *ws   = player->GetWorldspace();
    RE::TESForm *loc = ws ? static_cast<RE::TESForm *>(ws)
                          : static_cast<RE::TESForm *>(cell);

    if (!loc) {
      return;  // インテリア遷移中は loc が null になる場合がある
    }

    const char *eid = loc->GetFormEditorID();
    std::string newLocation = (eid && eid[0]) ? eid : "";

    if (newLocation != currentLocation) {
      SKSE::log::info("[Location] Changed: '{}' -> '{}'. Forcing position sync.",
                      currentLocation, newLocation);
      currentLocation = newLocation;
      lastSentAt = 0;  // 5秒クールダウンを無視して即時送信
    }
  }

  // ── ロケーションブロック解決後に再バリデーション ─────────────────────────
  // 上記ブロック内でロード画面が始まった場合、player が無効になっている可能性がある。
  // GetPosition() を無効なプレイヤーに対して呼ぶとCTDするため再確認する。
  if (!player->IsHandleValid() || player->IsDeleted() || !player->GetParentCell()) {
    return;
  }

  // ── 自プレイヤー位置の送信 ────────────────────────────────────────────────
  RE::NiPoint3 pos = player->GetPosition();

  bool locationRecentlyChanged = (lastSentAt == 0);
  bool movedEnough = pos.GetDistance(lastSentPos) > Config::SEND_DISTANCE_THRESHOLD;
  bool cooledDown  = (now - lastSentAt) >= 5000;
  bool timedOut    = (now - lastSentAt) >  60000;

  if (locationRecentlyChanged || (cooledDown && (movedEnough || timedOut))) {
    lastSentPos  = pos;
    lastSentAt   = now;
    idleTimer    = 0.0f;
    playerIsIdle = false;

    PositionPacket packet{};
    packet.type     = static_cast<uint8_t>(PacketType::PositionUpdate);
    packet.playerID = 0;
    packet.x        = pos.x;
    packet.y        = pos.y;
    packet.z        = pos.z;
    packet.rotZ     = player->GetAngle().z;
    packet.timestamp = now;
    strncpy_s(packet.locationName, currentLocation.c_str(),
              sizeof(packet.locationName) - 1);

    if (locationRecentlyChanged) {
      SKSE::log::info("[Net] Sending immediate location sync: '{}' at ({:.1f}, {:.1f})",
                      currentLocation, pos.x, pos.y);
    } else {
      SKSE::log::info("[Net] Sending PositionUpdate: '{}' at ({:.1f}, {:.1f}, {:.1f})",
                      currentLocation, pos.x, pos.y, pos.z);
    }

    Net::Get().SendPosition(packet);
  } else {
    idleTimer   += delta;
    playerIsIdle = (idleTimer > Config::IDLE_TIMEOUT);
  }

  // ── GCタイマー（60秒ごとにゴースト残骸をスキャン）────────────────────────
  gcTimer -= delta;
  if (gcTimer <= 0.0f) {
    gcTimer = 60.0f;
    PerformGarbageCollection();
  }

  // ── サーバーフェイルバック（10分ごとにメインサーバーへ復帰試行）───────────
  static float failbackTimer = 0.0f;
  if (Net::Get().IsUsingSubServer()) {
    failbackTimer += delta;
    if (failbackTimer >= 600.0f) {
      failbackTimer = 0.0f;
      SKSE::log::info("[Net] 10分経過したためメインサーバーへの復帰を試みます...");
      Net::Get().Connect(Config::Get().serverURL);
    }
  } else {
    failbackTimer = 0.0f;
  }

  // ── ゴースト更新ループ ────────────────────────────────────────────────────
  std::vector<uint32_t> toRemove;

  for (auto &[id, ghost] : ghosts) {
    uint64_t age = now - ghost.lastReceivedAt;

    // 60秒以上パケットが届かない、またはサーバーからRemoveされた
    if (age > 60000 || ghost.needsDespawn) {
      ghost.state = GhostState::Offline;
    }

    if (ghost.state == GhostState::Offline) {
      DespawnGhostFully(id, ghost);
      toRemove.push_back(id);
      continue;
    }

    // ハンドルキャッシュを毎フレーム更新（3Dロード・ハンドル失効を検出）
    auto ref = ghost.handle.get();
    ghost.actorCache = ref ? ref->template As<RE::Actor>() : nullptr;

    if (ghost.actorCache &&
        (ghost.actorCache->IsDeleted() || !ghost.actorCache->IsHandleValid())) {
      ghost.actorCache = nullptr;
      ghost.handle.reset();
    }

    // 同じロケーションにいるか、かつ許可ロケーションかを確認
    bool shouldBeVisible = IsVisible(ghost.locationName) && IsLocationAllowed();

    if (shouldBeVisible && !ghost.actorCache && (now - ghost.lastRemovedAt > 3000)) {
      // size_t と uint32_t の比較: 明示的キャストで警告を抑制
      if (static_cast<uint32_t>(ghosts.size()) < Config::MAX_GHOSTS) {
        SpawnGhost(id, ghost);
      }
    } else if (!shouldBeVisible && ghost.actorCache) {
      DespawnGhostFully(id, ghost);
      continue;
    }

    // 有効なアクターのみ毎フレーム更新
    if (ghost.actorCache && ghost.isInitialized) {
      TickActor(id, ghost, delta);
    }
  }

  // イテレーション完了後に安全に削除（ループ中の erase は UB）
  for (auto id : toRemove) {
    ghosts.erase(id);
  }
}

// =========================================================
// Helpers
// =========================================================

// ゴーストが現在のプレイヤーロケーションと同じ場所にいるか判定
bool ActorManager::IsVisible(const std::string &location) {
  // 両方空文字列 → 未識別セル同士（modセルなど）では可視とみなす
  if (currentLocation.empty() && location.empty()) return true;
  // 片方だけ空 → 一方がロード中など状態が不一致
  if (currentLocation.empty() || location.empty())  return false;
  return location == currentLocation;
}

// 現在のロケーションが BlockedLocations に含まれていないか確認
bool ActorManager::IsLocationAllowed() const {
  if (currentLocation.empty()) return false;
  return Config::IsLocationAllowed(currentLocation);
}

bool ActorManager::IsModActive() const { return true; }

// GetGhostCount() は外部APIなのでロックが必要。
// Update() 内では ghosts.size() を直接参照すること（デッドロック防止）。
size_t ActorManager::GetGhostCount() {
  std::lock_guard<std::recursive_mutex> lock(mtx);
  return ghosts.size();
}