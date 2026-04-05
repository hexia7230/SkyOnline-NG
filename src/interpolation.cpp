#include "interpolation.h"
#include <algorithm>
#include <cmath>

#define PI 3.14159265358979323846f
#define TWO_PI (2.0f * PI)

void Interpolator::OnSnapshotReceived(uint32_t playerID, Snapshot snap) {
  std::lock_guard<std::mutex> lock(mtx);
  auto &buf = buffers[playerID];

  if (!buf.empty()) {
    const auto &prev = buf.back();
    float dt = static_cast<float>(snap.time - prev.time) / 1000.0f;

    // Minimum 10ms threshold to prevent NaN or Infinity velocity spikes
    if (dt > 0.010f) {
      snap.vx = (snap.x - prev.x) / dt;
      snap.vy = (snap.y - prev.y) / dt;
      snap.vz = (snap.z - prev.z) / dt;
      velocities[playerID] = {snap.vx, snap.vy, snap.vz};
    } else {
      // Re-use previous velocity to keep it smooth instead of 0
      auto it = velocities.find(playerID);
      if (it != velocities.end()) {
        snap.vx = it->second.vx;
        snap.vy = it->second.vy;
        snap.vz = it->second.vz;
      } else {
        snap.vx = snap.vy = snap.vz = 0.0f;
      }
    }
  } else {
    // Initial snapshot: no velocity yet
    snap.vx = snap.vy = snap.vz = 0.0f;
  }

  buf.push_back(snap);
  if (buf.size() > 16)
    buf.pop_front();
  lastUpdate[playerID] = snap.time;
}

Snapshot Interpolator::Interpolate(uint32_t playerID, uint64_t renderTime) {
  std::lock_guard<std::mutex> lock(mtx);
  auto &buf = buffers[playerID];

  // Remove old snapshots but keep enough for interpolation
  while (buf.size() > 2 && buf[1].time <= renderTime)
    buf.pop_front();

  if (buf.size() < 2)
    return Extrapolate(playerID, renderTime);

  const auto &A = buf[0];
  const auto &B = buf[1];

  float dt = static_cast<float>(B.time - A.time) / 1000.0f;
  if (dt <= 0.0f)
    return B;

  float t = static_cast<float>(renderTime - A.time) /
            static_cast<float>(B.time - A.time);
  t = (t < 0.0f) ? 0.0f : (t > 1.0f) ? 1.0f : t;

  // Cubic Hermite Spline for ultra-smooth movement
  float t2 = t * t;
  float t3 = t2 * t;

  float h00 = 2 * t3 - 3 * t2 + 1;
  float h10 = t3 - 2 * t2 + t;
  float h01 = -2 * t3 + 3 * t2;
  float h11 = t3 - t2;

  Snapshot res;
  res.x = h00 * A.x + h10 * A.vx * dt + h01 * B.x + h11 * B.vx * dt;
  res.y = h00 * A.y + h10 * A.vy * dt + h01 * B.y + h11 * B.vy * dt;
  res.z = h00 * A.z + h10 * A.vz * dt + h01 * B.z + h11 * B.vz * dt;

  res.rotZ = LerpAngle(A.rotZ, B.rotZ, t);
  res.vx = B.vx;
  res.vy = B.vy;
  res.vz = B.vz;
  res.flags = B.flags;
  res.time = renderTime;
  res.weaponType = B.weaponType;

  return res;
}

void Interpolator::RemovePlayer(uint32_t playerID) {
  std::lock_guard<std::mutex> lock(mtx);
  buffers.erase(playerID);
  velocities.erase(playerID);
  lastUpdate.erase(playerID);
}

bool Interpolator::HasPlayer(uint32_t playerID) {
  std::lock_guard<std::mutex> lock(mtx);
  auto it = buffers.find(playerID);
  return it != buffers.end() && !it->second.empty();
}

float Interpolator::LerpAngle(float from, float to, float t) {
  float diff = to - from;
  while (diff > PI)
    diff -= TWO_PI;
  while (diff < -PI)
    diff += TWO_PI;
  return from + diff * t;
}

Snapshot Interpolator::Extrapolate(uint32_t playerID, uint64_t renderTime) {
  auto &buf = buffers[playerID];
  if (buf.empty())
    return Snapshot{0, 0, 0, 0, 0, 0};

  const auto &last = buf.back();
  uint64_t elapsed = (renderTime > last.time) ? (renderTime - last.time) : 0;

  // Stop if too far ahead of data (prevents infinite movement on disconnect)
  if (elapsed > 10000)
    return last;

  // Damping: Slow move velocity linearly to 0 over 8 seconds
  // Since server updates are ~5s, we need to allow gliding for at least that
  // long.
  float damping = 1.0f - static_cast<float>(elapsed) / 8000.0f;
  if (damping < 0.0f)
    damping = 0.0f;

  float dt = static_cast<float>(elapsed) / 1000.0f;
  auto vel = velocities[playerID];

  Snapshot res = last;
  res.x += vel.vx * dt * damping;
  res.y += vel.vy * dt * damping;
  res.z += vel.vz * dt * damping;
  return res;
}
