// actorManager_gc.cpp
// Garbage Collection: CleanupGhosts / PerformGarbageCollection /
//                     DespawnUntrackedActor / IsGhostManaged /
//                     TryBlockActivation
#include "actorManager.h"

// =========================================================
// CleanupGhosts (セーブ前・ロード前に全ゴーストを安全削除)
// =========================================================
void ActorManager::CleanupGhosts() {
  std::lock_guard<std::recursive_mutex> lock(mtx);
  for (auto &[id, ghost] : ghosts) {
    DespawnGhostFully(id, ghost, true); // セル移動・終了時は即座に削除
  }
  ghosts.clear();
  pendingDeletions.clear();
  safeDeleteQueue.clear(); // 待機中の消去タスクも全て破棄

  // Reset pointers to ensure they are re-acquired on next use (safer across
  // reloads)
  ghostTemplate = nullptr;
  onlineFaction = nullptr;
  SKSE::log::info("[CleanupGhosts] 全ゴーストをクリーンアップしました。");
}

// =========================================================
// PerformGarbageCollection (60秒ごとに残骸アクターを掃除)
// OnlineFaction に属するが管理テーブルに存在しないアクターを削除する。
// セーブ＆ロード後の前セッション残骸に特に有効。
// =========================================================
void ActorManager::PerformGarbageCollection() {
  // IMPORTANT: Ensure thread safety for ghost list access
  std::lock_guard<std::recursive_mutex> lock(mtx);

  if (!onlineFaction) {
    onlineFaction =
        RE::TESForm::LookupByEditorID<RE::TESFaction>("OnlineFaction");
    if (!onlineFaction) {
      SKSE::log::warn(
          "[GC] OnlineFaction が見つかりません。espを確認してください。");
      return;
    }
  }

  auto *processLists = RE::ProcessLists::GetSingleton();
  if (!processLists) {
    SKSE::log::warn("[GC] ProcessLists::GetSingleton() returned nullptr.");
    return;
  }

  auto scanList = [&](const auto &handles) {
    if (handles.empty())
      return;

    // IMPORTANT: Copy the handle list to a vector to avoid iterator
    // invalidation if Disable() or SetDelete() causes the engine to modify the
    // BSTArray synchronously.
    std::vector<RE::ObjectRefHandle> copy;
    copy.reserve(handles.size());
    for (const auto &h : handles) {
      if (h)
        copy.push_back(h);
    }

    for (auto &handle : copy) {
      auto actorPtr = handle.get();
      auto *actor = actorPtr ? actorPtr->As<RE::Actor>() : nullptr;
      if (actor && actor->IsInFaction(onlineFaction)) {
        if (!IsGhostManagedInternal(actor))
          DespawnUntrackedActor(actor);
      }
    }
  };

  scanList(processLists->highActorHandles);
  scanList(processLists->middleHighActorHandles);
  scanList(processLists->middleLowActorHandles);
  scanList(processLists->lowActorHandles);
}

// =========================================================
// DespawnUntrackedActor
// クリーンアップ手順厳守:  Disable > 削除
// =========================================================
void ActorManager::DespawnUntrackedActor(RE::Actor *a_actor) {
  if (!a_actor || a_actor->IsDeleted() || a_actor->IsDisabled()) {
    return;
  }

  // 二重削除防止: すでに削除タスクが投入されている場合はスキップ
  auto formID = a_actor->GetFormID();
  if (pendingDeletions.count(formID))
    return;
  pendingDeletions.insert(formID);

  // Step 1: Kill physics/collision/AI before touching the actor state.
  a_actor->StopCombat();
  a_actor->StopMoving(0.0f);
  a_actor->SetCollision(false);

  if (auto *controller = a_actor->GetCharController()) {
    controller->flags.set(RE::CHARACTER_FLAGS::kNoSim);
  }

  // Step 2: Disable to remove from active AI/processing lists.
  if (!a_actor->IsDisabled()) {
    a_actor->Disable();
  }

  // Step 3: 待機リストに入れて2秒後に削除を実行
  std::lock_guard<std::recursive_mutex> lock(mtx);
  safeDeleteQueue[formID] = 2.0f; // 2.0秒間待機
  SKSE::log::info("[GC] Untracked actor queued for safe deletion (Time Based): "
                  "{:08X} (2.0s)",
                  formID);
}

// =========================================================
// IsGhostManaged (公開API: 外部から呼ぶ場合はこちら)
// =========================================================
bool ActorManager::IsGhostManaged(RE::Actor *a_actor) {
  std::lock_guard<std::recursive_mutex> lock(mtx);
  return IsGhostManagedInternal(a_actor);
}

// =========================================================
// IsGhostManagedInternal (内部用: mtx保持中に呼ぶこと)
// =========================================================
bool ActorManager::IsGhostManagedInternal(RE::Actor *a_actor) {
  if (!a_actor)
    return false;
  return managedFormIDs.count(a_actor->GetFormID()) > 0;
}

// =========================================================
// TryBlockActivation
// ゴーストNPCへの話しかけアクティベートをブロックしてCTDを防ぐ
// (MovementControllerNPC が null のためダイアログ時にクラッシュする)
// =========================================================
bool ActorManager::TryBlockActivation(RE::TESObjectREFR *a_activatedRef) {
  if (!a_activatedRef)
    return false;
  auto *actor = a_activatedRef->As<RE::Actor>();
  if (!actor)
    return false;
  std::lock_guard<std::recursive_mutex> lock(mtx);
  return IsGhostManagedInternal(actor);
}
