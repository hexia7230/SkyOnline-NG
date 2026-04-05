#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>

struct Snapshot {
    float x, y, z;
    float vx, vy, vz;
    float rotZ;
    uint64_t time;
    uint8_t flags;
    uint8_t weaponType;
};

struct Velocity {
    float vx, vy, vz;
};

class Interpolator {
public:
    void OnSnapshotReceived(uint32_t playerID, Snapshot snap);
    Snapshot Interpolate(uint32_t playerID, uint64_t renderTime);
    void RemovePlayer(uint32_t playerID);
    bool HasPlayer(uint32_t playerID);

private:
    float LerpAngle(float from, float to, float t);
    Snapshot Extrapolate(uint32_t playerID, uint64_t renderTime);

    std::mutex mtx;
    std::map<uint32_t, std::deque<Snapshot>> buffers;
    std::map<uint32_t, Velocity> velocities;
    std::map<uint32_t, uint64_t> lastUpdate;
};
