#pragma once

#include "protocol.h"
#include <string>
#include <vector>
#include <mutex>
#include <ixwebsocket/IXWebSocket.h>

class NetworkManager
{
public:
    static NetworkManager* GetSingleton()
    {
        static NetworkManager instance;
        return &instance;
    }

    static NetworkManager& Get() {
        return *GetSingleton();
    }

    void Connect(const std::string& url);
    void Disconnect();
    void SendPosition(const PositionPacket& packet);
    bool IsConnected() const { return connected; }
    bool IsUsingSubServer() const { return usingSubServer; }
    uint32_t GetAssignedID() const { return assignedID; }
    
    void SendHandshake();
    void SendMetadata();

private:
    NetworkManager() = default;
    void OnMessage(const ix::WebSocketMessagePtr& msg);

    ix::WebSocket webSocket;
    bool connected = false;
    uint32_t connectionAttempts = 0; // Tracks consecutive failures for notification throttling
    uint32_t assignedID = 0;
    std::string serverUrl;
    std::string subServerUrl;
    bool usingSubServer = false;
    std::mutex mtx;
};

using Net = NetworkManager;
