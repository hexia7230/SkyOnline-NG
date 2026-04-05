#include "config.h"
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <SKSE/SKSE.h>

namespace Config
{
    static Settings g_settings;

    // Validate that a string is alphanumeric only (a-z, A-Z, 0-9)
    static bool IsAlphanumeric(const std::string& s)
    {
        return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        });
    }

    // Parse comma-separated list of location EditorIDs
    static std::vector<std::string> ParseLocationList(const std::string& val)
    {
        std::vector<std::string> result;
        std::string current;
        for (char c : val) {
            if (c == ',') {
                current.erase(0, current.find_first_not_of(" \t"));
                current.erase(current.find_last_not_of(" \t") + 1);
                if (!current.empty()) result.push_back(current);
                current.clear();
            } else {
                current += c;
            }
        }
        current.erase(0, current.find_first_not_of(" \t"));
        current.erase(current.find_last_not_of(" \t") + 1);
        if (!current.empty()) result.push_back(current);
        return result;
    }

    bool Load()
    {
        // Standard path for SKSE plugin configurations
        std::filesystem::path iniPath = "Data/SKSE/Plugins/OnlineSettings.ini";

        std::ifstream file(iniPath);
        if (!file.is_open()) 
        {
            SKSE::log::warn("OnlineSettings.ini not found at {}, using defaults.", iniPath.string());
            return true;
        }

        std::string line;
        while (std::getline(file, line))
        {
            line.erase(0, line.find_first_not_of(" \t\r\n"));
            line.erase(line.find_last_not_of(" \t\r\n") + 1);

            if (line.empty() || line[0] == ';' || line[0] == '[') continue;
            
            size_t eqPos = line.find('=');
            if (eqPos == std::string::npos) continue;

            std::string key = line.substr(0, eqPos);
            std::string val = line.substr(eqPos + 1);

            key.erase(key.find_last_not_of(" \t\r\n") + 1);
            val.erase(0, val.find_first_not_of(" \t\r\n"));

            if (key == "ServerURL") {
                g_settings.serverURL = val;
            }
            else if (key == "SubServerURL") {
                g_settings.subServerURL = val;
            }
            else if (key == "PlayerName") {
                if (IsAlphanumeric(val)) {
                    g_settings.playerName = val;
                } else {
                    SKSE::log::warn("PlayerName '{}' is invalid (alphanumeric only). Using 'Adventurer'.", val);
                    g_settings.playerName = "Adventurer";
                }
            }
            else if (key == "BlockedLocations") {
                g_settings.blockedLocations = ParseLocationList(val);
            }
        }

        SKSE::log::info("Config: OnlineSettings.ini loaded from {}", iniPath.string());
        SKSE::log::info("  ServerURL: {}", g_settings.serverURL);
        SKSE::log::info("  SubServerURL: {}", g_settings.subServerURL);
        SKSE::log::info("  PlayerName: {}", g_settings.playerName);
        SKSE::log::info("  BlockedLocations: {} entries", g_settings.blockedLocations.size());
        SKSE::log::info("  [Hardcoded Tuning] MaxGhosts={}, IdleTimeout={}s, Heartbeat={}s, SendThreshold={:.1f}u",
                        MAX_GHOSTS, IDLE_TIMEOUT, IDLE_HEARTBEAT_SEC, SEND_DISTANCE_THRESHOLD);

        return true;
    }

    const Settings& Get()
    {
        return g_settings;
    }
}
