// actorManager_tick.cpp
// Per-frame update: TickActor（補間移動・Havok制御・セル転送）
#include "actorManager.h"
#include "config.h"
#include <cmath>

// =========================================================
// TickActor
// 毎フレーム呼ばれる。補間座標へアクターを移動し、
// Havok物理の有効・無効を速度に応じて制御する。
// =========================================================
void ActorManager::TickActor(uint32_t id, GhostActor &ghost, float /*delta*/) {
  // ハンドルを毎フレーム再解決（エンジン側でのアクターリサイクルに対する防御）
  auto actorPtr = ghost.handle.get();
  auto *actor   = actorPtr ? actorPtr->As<RE::Actor>() : nullptr;

  // 1. 基本的なアクターの生存確認
  // 削除済み(IsDeleted)、無効化された(IsDisabled)、または削除待ち(pendingDeletions)の場合は
  // エンジン側の MovementControllerNPC が不安定なため、一切の操作を中断する。
  if (!actor || actor->IsDeleted() || actor->IsDisabled() || 
      actor->GetFormID() == 0 || // エンジン側で削除フェーズに入った証拠
      pendingDeletions.count(actor->GetFormID()) ||
      !actor->IsHandleValid() || !actor->Is3DLoaded()) {
    return;
  }

  // 2. 徹底ガード: AIプロセスと移動コントローラの生存確認
  // SetPosition() など、エンジン内部で移動計算を誘発する関数の直前でポインタを確認する。
  auto& runtimeData = actor->GetActorRuntimeData();
  if (!runtimeData.currentProcess || !runtimeData.movementController) {
    return;
  }

  uint64_t now        = Now();
  uint64_t renderTime = (now > Config::SYNC_DELAY_MS) ? (now - Config::SYNC_DELAY_MS) : 0;

  // 補間データがまだない（スポーン直後など）なら何もしない
  if (!interpolator.HasPlayer(id)) {
    return;
  }

  Snapshot snap = interpolator.Interpolate(id, renderTime);

  // -----------------------------------------------------------------------
  // セル境界処理 — MovementController CTD防止
  //
  // SetPosition(false) だけでセルをまたぐと、アクターが旧セルに紐付いたまま
  // 残り、旧セルのアンロード時に MovementController が壊れてCTDする。
  //
  // 対策: 本当にセルをまたいでいる かつ 8192u以上離れている場合のみ
  //       MoveTo() でセル転送を行い、直後の SetPosition() で正しい座標に上書きする
  //       （同一ゲームティック内なので1フレームワープは発生しない）。
  //       閾値を 4096→8192 に引き上げ、セル境界付近での誤発動を排除した。
  // -----------------------------------------------------------------------
  auto *player = RE::PlayerCharacter::GetSingleton();
  if (player && player->IsHandleValid() && !player->IsDeleted()) {
    auto playerCell = player->GetParentCell();
    auto actorCell  = actor->GetParentCell();

    if (playerCell && actorCell && actorCell != playerCell) {
      float dist = actor->GetPosition().GetDistance({snap.x, snap.y, snap.z});
      if (dist > 8192.0f) {
        actor->MoveTo(player);
        SKSE::log::trace("[TickActor] id={} Cell transfer triggered (dist={:.0f})", id, dist);
      }
    }
  }

  // -----------------------------------------------------------------------
  // 座標・回転を補間値で更新
  // -----------------------------------------------------------------------
  actor->SetPosition({snap.x, snap.y, snap.z}, false);

  // 重要: ひっくり返るのを防ぐため、X軸（ピッチ）とY軸（ロール）を 0.0 に固定する
  actor->data.angle.x = 0.0f;
  actor->data.angle.y = 0.0f;

  float speedSq = snap.vx * snap.vx + snap.vy * snap.vy + snap.vz * snap.vz;
  float speed   = std::sqrt(speedSq);

  // 速度が十分あれば進行方向、なければサーバー回転値を使う
  if (speed > 10.0f) {
    actor->data.angle.z = std::atan2(snap.vx, snap.vy);
  } else {
    actor->data.angle.z = snap.rotZ;
  }

  // -----------------------------------------------------------------------
  // Havok物理トグル — 移動中は毎フレーム強制OFF
  //
  // 【移動中 (speed >= 0.01)】
  //   SetCollision(false) + kNoSim を毎フレーム無条件で適用する。
  //   エンジンは AI ティック・セル転送・物理ステップ後に kNoSim を
  //   内部リセットする場合があるため、状態変化時のみの適用では不十分。
  //
  // 【停止中 (speed < 0.01)】
  //   状態変化時のみ SetCollision(true) + kNoSim クリアを行う。
  //   毎フレーム再適用するとスロットリングが発生するため遷移時のみでよい。
  //
  // 【コントローラーが nullptr の場合】
  //   isCollisionEnabled フラグを更新せずスキップ → 次フレームでリトライ。
  // -----------------------------------------------------------------------
  const bool isMoving = (speed >= 0.01f);

  if (isMoving) {
    auto *controller = actor->GetCharController();
    if (controller) {
      actor->SetCollision(false);
      controller->flags.set(RE::CHARACTER_FLAGS::kNoSim);

      if (ghost.isCollisionEnabled) {
        SKSE::log::trace("[TickActor] id={} Havok DISABLED (moving, speed={:.1f})", id, speed);
        ghost.isCollisionEnabled = false;
      }
    }
    // controller が nullptr: SetCollision は内部でnullチェック済みなので安全
  } else {
    if (!ghost.isCollisionEnabled) {
      auto *controller = actor->GetCharController();
      if (controller) {
        actor->SetCollision(true);
        controller->flags.reset(RE::CHARACTER_FLAGS::kNoSim);
        ghost.isCollisionEnabled = true;
        SKSE::log::trace("[TickActor] id={} Havok ENABLED (stopped)", id);
      }
      // controller が nullptr なら isCollisionEnabled をそのままにして次フレームでリトライ
    }
  }

  // フォールバック用座標キャッシュ更新
  ghost.serverX    = snap.x;
  ghost.serverY    = snap.y;
  ghost.serverZ    = snap.z;
  ghost.serverRotZ = snap.rotZ;
}
