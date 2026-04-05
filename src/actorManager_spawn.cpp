// actorManager_spawn.cpp
// Lifecycle: SpawnGhost / DespawnGhostFully
#include "actorManager.h"
#include "config.h"

// =========================================================
// SpawnGhost
// プレイヤー位置にゴーストNPCを配置し、物理・AI・名前を初期化する。
// =========================================================
void ActorManager::SpawnGhost(uint32_t id, GhostActor &ghost) {
  // テンプレート取得（初回のみ）
  if (!ghostTemplate) {
    ghostTemplate = RE::TESForm::LookupByEditorID<RE::TESNPC>("OnlineNPC");
    if (!ghostTemplate) {
      SKSE::log::error(
          "[SpawnGhost] OnlineNPC not found. Please check your ESP.");
      return;
    }
  }

  // プレイヤー遷移中はスポーン不可（PlaceObjectAtMe がクラッシュする）
  auto *player = RE::PlayerCharacter::GetSingleton();
  if (!player || !player->IsHandleValid() || player->IsDeleted() ||
      !player->GetParentCell()) {
    SKSE::log::warn("[SpawnGhost] id={} Player is invalid or transitioning. "
                    "Aborting spawn.",
                    id);
    return;
  }

  auto placed = player->PlaceObjectAtMe(ghostTemplate, false);
  if (!placed) {
    SKSE::log::error("[SpawnGhost] id={} PlaceObjectAtMe returned nullptr.",
                     id);
    return;
  }

  auto *actor = placed.get() ? placed.get()->template As<RE::Actor>() : nullptr;
  if (!actor) {
    SKSE::log::error("[SpawnGhost] id={} Could not cast result to Actor.", id);
    return;
  }

  // ── Havok無効化 Pass 1:
  // SetPosition前（コントローラーはまだnullの可能性大）── PlaceObjectAtMe
  // は非同期なので 3D がまだロードされていない場合がある。 SetCollision(false)
  // は TESObjectREFR フラグに即座に書かれるため有効。 kNoSim
  // はベストエフォート（TickActor の毎フレーム強制が最終安全網）。
  actor->SetCollision(false);
  if (auto *controller = actor->GetCharController()) {
    controller->flags.set(RE::CHARACTER_FLAGS::kNoSim);
  }
  ghost.isCollisionEnabled = false;

  // ハンドルとキャッシュを登録
  ghost.handle = actor->GetHandle();
  ghost.actorCache = actor;
  ghost.isInitialized = true;
  managedFormIDs[actor->GetFormID()] = id;

  std::string name = ghost.playerName.empty() ? "Adventurer" : ghost.playerName;

  // 初期座標を設定（navmeshチェックなし）
  actor->SetPosition({ghost.serverX, ghost.serverY, ghost.serverZ}, false);
  actor->data.angle.z = ghost.serverRotZ;

  // ── Havok無効化 Pass 2:
  // SetPosition後（エンジンがコントローラーを初期化するタイミング）──
  // SetPosition() はエンジン内部で CharController を（再）初期化し kNoSim
  // をリセットする
  // 場合がある。ここで再度強制的に無効化することでスポーン直後の物理フレームを防ぐ。
  actor->SetCollision(false);
  if (auto *controller = actor->GetCharController()) {
    controller->flags.set(RE::CHARACTER_FLAGS::kNoSim);
    SKSE::log::trace(
        "[SpawnGhost] id={} Havok disabled post-SetPosition (controller valid)",
        id);
  } else {
    SKSE::log::trace("[SpawnGhost] id={} SetCollision(false) applied; "
                     "controller not yet ready (TickActor will enforce)",
                     id);
  }

  // kGhost / kProtected は SkyOnline.esp の OnlineNPC レコードで設定済みのため
  // コードでの設定は不要。

  actor->StopCombat();
  actor->StopAlarmOnActor(); // スポーン時のアラーム状態をリセット

  // 表示名を ExtraTextDisplayData で設定
  {
    auto *extraList = &actor->extraList;
    auto *xText = extraList->template GetByType<RE::ExtraTextDisplayData>();
    if (!xText) {
      xText = new RE::ExtraTextDisplayData();
      extraList->Add(xText);
    }
    if (xText) {
      xText->displayName = name.c_str();
    }
  }

  SKSE::log::info(
      "[SpawnGhost] id={} Spawned at ({:.1f},{:.1f},{:.1f}) name={}", id,
      ghost.serverX, ghost.serverY, ghost.serverZ, name);
}

// =========================================================
// DespawnGhostFully
// クリーンアップ手順: Havok無効 > Disable > SetDelete > ハンドル解放
// =========================================================
void ActorManager::DespawnGhostFully(uint32_t id, GhostActor &ghost, bool a_immediate) {
  auto handle = ghost.handle;
  auto actorPtr = handle.get();
  auto *actor = actorPtr ? actorPtr->As<RE::Actor>() : nullptr;
 
  // すでに対象アクターが存在する場合のみ削除シーケンスを実行
  if (actor) {
    auto formID = actor->GetFormID();
 
    if (a_immediate) {
      // エリア移動やリロード時は即座に消さないと無限ロード(ILS)の原因になる
      if (!actor->IsDeleted()) {
        actor->SetDelete(true);
      }
      std::lock_guard<std::recursive_mutex> lock(mtx);
      managedFormIDs.erase(formID);
      pendingDeletions.erase(formID);
      safeDeleteQueue.erase(formID);
    } else {
      // 通常のデスポーンは安全のため2秒待機
      if (pendingDeletions.count(formID)) {
        SKSE::log::trace("[DespawnGhost] id={} Actor {:08X} is already pending deletion.", id, formID);
      } else {
        pendingDeletions.insert(formID);
 
        if (!actor->IsDeleted()) {
          actor->StopCombat();
          actor->StopMoving(0.0f);
          actor->SetCollision(false);
          if (auto *controller = actor->GetCharController()) {
            controller->flags.set(RE::CHARACTER_FLAGS::kNoSim);
          }
          if (!actor->IsDisabled()) {
            actor->Disable();
          }
 
          std::lock_guard<std::recursive_mutex> lock(mtx);
          safeDeleteQueue[formID] = 2.0f;
          SKSE::log::info("[DespawnGhost] Actor queued for safe deletion (2.0s delay): {:08X}", formID);
        }
      }
    }
  }

  // ハンドル・内部キャッシュを即座に無効化 (MOD側から二度と参照されないようにする)
  ghost.handle = {};
  ghost.actorCache = nullptr;
  ghost.lastRemovedAt = Now();
  ghost.isInitialized = false;
  ghost.isCollisionEnabled = false;

  interpolator.RemovePlayer(id);
  SKSE::log::info("[DespawnGhost] id={} 解放処理を完了しました。", id);
}
