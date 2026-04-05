#pragma once

#include <cstdint>

#pragma pack(push, 1)

// packet_type Enum
enum class PacketType : uint8_t {
  PositionUpdate = 0x01,
  Handshake = 0x02,
  Disconnect = 0x03,
  NearbyPlayers = 0x10,
  RemovePlayer = 0x11,
  PlayerMetadata = 0x12
};

// Player Flags (Not using for now)
enum class PlayerFlags : uint8_t {
  None = 0,
  Running = 1 << 0,     // 0x01
  Sneaking = 1 << 1,    // 0x02
  Jumping = 1 << 2,     // 0x04
  Swimming = 1 << 3,    // 0x08
  Mounted = 1 << 4,     // 0x10
  Attacking = 1 << 5,   // 0x20
  DrawnWeapon = 1 << 6, // 0x40
};

// 0x01: Position Update Packet
struct PositionPacket {
  uint8_t type = static_cast<uint8_t>(PacketType::PositionUpdate);
  uint32_t playerID;
  float x, y, z;
  float rotZ;
  char locationName[64]; // Worldspace or Cell EditorID
  uint64_t timestamp;
  uint8_t flags;
  uint8_t weaponType;
};

// 0x02: Handshake Packet
struct HandshakePacket {
  uint8_t type = static_cast<uint8_t>(PacketType::Handshake);
  uint32_t version = 1;
  char playerName[32] = {0};
};

// 0x12: Player Metadata Packet
struct PlayerMetadataPacket {
  uint8_t type = static_cast<uint8_t>(PacketType::PlayerMetadata);
  uint32_t playerID;
  char playerName[32] = {0};
};

#pragma pack(pop)
