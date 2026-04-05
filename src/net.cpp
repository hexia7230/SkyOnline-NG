#include "net.h"
#include "actorManager.h"
#include "config.h"
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <ixwebsocket/IXWebSocket.h>
#include <ixwebsocket/IXWebSocketMessage.h>

// =========================================================
// Connect
// =========================================================
void NetworkManager::Connect(const std::string& url)
{
    serverUrl = url;
    subServerUrl = Config::Get().subServerURL;
    usingSubServer = false;

    // Stop old connection if reconnecting
    if (connected) {
        webSocket.stop();
        connected = false;
    }

    // Configure ix::WebSocket to reconnect automatically (infinite)
    webSocket.enableAutomaticReconnection();
    webSocket.setUrl(url);

    webSocket.setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
        if (msg->type == ix::WebSocketMessageType::Open) {
            connected = true;
            connectionAttempts = 0; // Reset failure counter on success
            
            // Enable Ping to keep Cloudflare Worker DO alive during loading screens (default DO timeout 100s)
            webSocket.setPingInterval(20);

            // If we successfully connected to a sub-server, log it
            SKSE::log::info("[Net] Connected to {}. Handshaking...", webSocket.getUrl());
            
            SendHandshake();
        }
        else if (msg->type == ix::WebSocketMessageType::Close) {
            connected = false;
            SKSE::log::info("[Net] WebSocket closed. Code={} Reason={}",
                            msg->closeInfo.code, msg->closeInfo.reason);
        }
        else if (msg->type == ix::WebSocketMessageType::Error) {
            connected = false;
            connectionAttempts++; // Increment failures
            
            // Fallback Logic: After 5 failed attempts, try the sub-server if available
            if (connectionAttempts == 5 && !subServerUrl.empty() && !usingSubServer) {
                SKSE::log::warn("[Net] Primary server failed 5 times. Switching to SubServer: {}", subServerUrl);
                
                usingSubServer = true;
                connectionAttempts = 0;
                
                auto* ti = SKSE::GetTaskInterface();
                if (ti) {
                    ti->AddTask([]() {
                        RE::DebugNotification("[Skyrim Online] Primary server down. Switching to SubServer...");
                    });
                }

                webSocket.stop();
                webSocket.setUrl(subServerUrl);
                webSocket.start();
                return;
            }

            // Only log and notify if within the first 10 attempts
            if (connectionAttempts <= 10) {
                SKSE::log::error("[Net] WebSocket error (Attempt {}/10): {}. Silencing further logs.", 
                                 connectionAttempts, msg->errorInfo.reason);

                auto* ti = SKSE::GetTaskInterface();
                if (ti) {
                    ti->AddTask([this]() {
                        RE::DebugNotification(
                            ("[Skyrim Online] Connection failed (Attempt " + std::to_string(connectionAttempts) + "/10). Retrying...").c_str());
                    });
                }
            }
        }
        else if (msg->type == ix::WebSocketMessageType::Message) {
            OnMessage(msg);
        }
    });

    webSocket.start();
    SKSE::log::info("[Net] WebSocket started for URL: {}", url);
}

// =========================================================
// Disconnect
// =========================================================
void NetworkManager::Disconnect() {
  if (connected) {
    uint8_t buf = static_cast<uint8_t>(PacketType::Disconnect);
    webSocket.sendBinary(std::string(1, static_cast<char>(buf)));
  }
  webSocket.stop();
  connected = false;
  assignedID = 0;
  SKSE::log::info("[Net] Disconnected.");
}

// =========================================================
// SendPosition
// =========================================================
void NetworkManager::SendPosition(const PositionPacket &packet) {
  if (!connected)
    return;
  std::string buf(reinterpret_cast<const char *>(&packet), sizeof(packet));
  webSocket.sendBinary(buf);
}

// =========================================================
// SendHandshake
// Changed: Use PlayerName from INI config instead of character name
// =========================================================
void NetworkManager::SendHandshake() {
  HandshakePacket handshake{};

  // Use INI-configured player name (alphanumeric only, validated at load time)
  const std::string &configName = Config::Get().playerName;
  strncpy_s(handshake.playerName, configName.c_str(),
            sizeof(handshake.playerName) - 1);

  SKSE::log::info("[Net] Sending handshake as '{}'.", handshake.playerName);
  std::string buf(reinterpret_cast<const char *>(&handshake),
                  sizeof(handshake));
  webSocket.sendBinary(buf);
}

// =========================================================
// SendMetadata: Explicitly send our name to other players
// =========================================================
void NetworkManager::SendMetadata() {
  if (!connected || assignedID == 0)
    return;

  PlayerMetadataPacket metadata{};
  metadata.playerID = assignedID;
  const std::string &configName = Config::Get().playerName;
  strncpy_s(metadata.playerName, configName.c_str(),
            sizeof(metadata.playerName) - 1);

  SKSE::log::info("[Net] Sending PlayerMetadata name='{}'",
                  metadata.playerName);
  std::string buf(reinterpret_cast<const char *>(&metadata), sizeof(metadata));
  webSocket.sendBinary(buf);
}

// =========================================================
// OnMessage (Called from network thread)
// =========================================================
void NetworkManager::OnMessage(const ix::WebSocketMessagePtr &msg) {
  if (msg->str.empty())
    return;

  const uint8_t *data = reinterpret_cast<const uint8_t *>(msg->str.data());
  uint8_t type = data[0];

  SKSE::log::trace("[Net] Received packet type=0x{:02X} size={}", type,
                   msg->str.size());

  // ---- HandshakeACK: Receive playerID assigned by server ----
  if (type == static_cast<uint8_t>(PacketType::Handshake)) {
    if (msg->str.size() >= 5) {
      assignedID = *reinterpret_cast<const uint32_t *>(data + 1);
      SKSE::log::info("[Net] Assigned playerID = {}", assignedID);

      // Once we have an ID, broadcast our metadata (name) to others
      SendMetadata();
    }
  }
  // ---- PositionUpdate: Other players' positions ----
  else if (type == static_cast<uint8_t>(PacketType::PositionUpdate)) {
    if (msg->str.size() >= sizeof(PositionPacket)) {
      const PositionPacket *packet =
          reinterpret_cast<const PositionPacket *>(data);

      // Ignore packets from self
      if (packet->playerID == assignedID && assignedID != 0) {
        return;
      }

      SKSE::log::trace("[Net] PositionUpdate from playerID={} loc=[{}]",
                       packet->playerID, packet->locationName);

      ActorManager::Get().OnSnapshotReceived(packet->playerID,
                                                       *packet);
    } else {
      SKSE::log::warn("[Net] PositionPacket too short: {} bytes (expected {})",
                      msg->str.size(), sizeof(PositionPacket));
    }
  }
  // ---- RemovePlayer ----
  else if (type == static_cast<uint8_t>(PacketType::RemovePlayer)) {
    if (msg->str.size() >= 5) {
      uint32_t playerID = *reinterpret_cast<const uint32_t *>(data + 1);
      SKSE::log::info("[Net] RemovePlayer playerID={}", playerID);
      ActorManager::Get().RemovePlayer(playerID);
    }
  }
  // ---- PlayerMetadata: Other players' names ----
  else if (type == static_cast<uint8_t>(PacketType::PlayerMetadata)) {
    if (msg->str.size() >= sizeof(PlayerMetadataPacket)) {
      const PlayerMetadataPacket *packet =
          reinterpret_cast<const PlayerMetadataPacket *>(data);
      SKSE::log::info("[Net] PlayerMetadata playerID={} name='{}'",
                      packet->playerID, packet->playerName);
      ActorManager::Get().OnMetadataReceived(packet->playerID,
                                                       packet->playerName);
    }
  } else {
    SKSE::log::warn("[Net] Unknown packet type: 0x{:02X}", type);
  }
}
