#include "actorManager.h"
#include "config.h"
#include "net.h"
#include <SKSE/SKSE.h>
#include <RE/Skyrim.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <thread>



// =========================================================
// Activate Event Handler
// Blocks activation on ghost actors to prevent CTD
// (Ghost NPCs have broken MovementControllerNPC -> NULL ptr crash on dialogue)
// =========================================================
class ActivateEventHandler : public RE::BSTEventSink<RE::TESActivateEvent>
{
public:
    static ActivateEventHandler* GetSingleton()
    {
        static ActivateEventHandler instance;
        return &instance;
    }

    RE::BSEventNotifyControl ProcessEvent(
        const RE::TESActivateEvent* a_event,
        RE::BSTEventSource<RE::TESActivateEvent>*) override
    {
        if (!a_event || !a_event->objectActivated) {
            return RE::BSEventNotifyControl::kContinue;
        }

        // Check if the activated object is one of our ghost actors
        if (ActorManager::Get().TryBlockActivation(a_event->objectActivated.get())) {
            // Block the activation entirely
            return RE::BSEventNotifyControl::kStop;
        }

        return RE::BSEventNotifyControl::kContinue;
    }

private:
    ActivateEventHandler() = default;
};

// =========================================================
// Initialize logging
// =========================================================
namespace
{
    void InitializeLogging()
    {
        auto path = SKSE::log::log_directory();
        if (!path) return;

        *path /= "OnlineGhost.log";
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
        auto log  = std::make_shared<spdlog::logger>("global log", std::move(sink));

        log->set_level(spdlog::level::trace);
        log->flush_on(spdlog::level::trace);

        spdlog::set_default_logger(std::move(log));
        spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
    }

    static std::atomic<bool> runUpdateLoop(true);
    static std::atomic<bool> isUpdating(false);
    static bool              threadStarted = false;

    void OnMessage(SKSE::MessagingInterface::Message* a_msg)
    {
        if (a_msg->type == SKSE::MessagingInterface::kDataLoaded) {
            if (threadStarted) {
                SKSE::log::info("kDataLoaded received, but update thread already running. Skipping...");
                return;
            }

            SKSE::log::info("kDataLoaded: Data loaded, starting system...");
            runUpdateLoop = true;
            threadStarted = true;
            
            // Register activation event handler
            auto* eventSource = RE::ScriptEventSourceHolder::GetSingleton();
            if (eventSource) {
                eventSource->AddEventSink(ActivateEventHandler::GetSingleton());
            }

            // Update loop: Safe managed thread
            std::thread([]() {
                SKSE::log::info("Background update thread started (Singleton: {:p}).", (void*)&ActorManager::Get());
                while (runUpdateLoop.load()) {
                    auto* ti = SKSE::GetTaskInterface();
                    if (ti && !isUpdating.load()) {
                        isUpdating = true;
                        ti->AddTask([]() {
                            // RAII guard: always reset isUpdating even if Update() throws
                            struct Guard {
                                ~Guard() { isUpdating = false; }
                            } guard;
                            if (runUpdateLoop.load()) {
                                ActorManager::Get().Update(0.016f);
                            }
                        });
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                }
                SKSE::log::info("Background update thread stopping.");
                threadStarted = false;
            }).detach();

            // Connect to server
            Net::Get().Connect(Config::Get().serverURL);
        }

        // kNewGame=1, kPreLoadGame=5, kPostLoadGame=6, kSaveGame=11, kDeleteGame=12
        // Shutdown: kMessage_PreExitGame=9, kMessage_PostExitGame=10
        if (a_msg->type == 9 || a_msg->type == 10) {
            SKSE::log::info("Shutdown detected (MsgType={}). Stopping background threads...", a_msg->type);
            runUpdateLoop = false;
        }

        if (a_msg->type == SKSE::MessagingInterface::kPreLoadGame ||
            a_msg->type == SKSE::MessagingInterface::kNewGame) {
            ActorManager::Get().CleanupGhosts();
        }

        // Clean up ghosts on save (prevents ghost actors from being baked into saves)
        if (a_msg->type == SKSE::MessagingInterface::kSaveGame) {
            ActorManager::Get().CleanupGhosts();
        }

        if (a_msg->type == SKSE::MessagingInterface::kPostLoadGame) {
            ActorManager::Get().CleanupGhosts();
        }
    }
}

// =========================================================
// Papyrus Debug Commands
// =========================================================
namespace PapyrusFunctions
{
    void CMD_GetInfo(RE::StaticFunctionTag*)
    {
        auto&  am     = ActorManager::Get();
        auto   status = am.GetDebugStatus();
        bool   conn   = Net::Get().IsConnected();

        std::string msg = std::string(conn ? "[Connected]" : "[Disconnected]") + " " + status;
        SKSE::log::info("[Debug] {}", msg);

        std::string notif = msg.substr(0, 128);
        RE::DebugNotification(notif.c_str());
    }

    void CMD_GetLocation(RE::StaticFunctionTag*)
    {
        SKSE::log::info("[Debug] CMD_GetLocation is deprecated. Use GetInfo for state overview.");
        RE::DebugNotification("Location check deprecated.");
    }

    void CMD_ForceSpawnTest(RE::StaticFunctionTag*)
    {
        SKSE::log::info("[Debug] ForceSpawnTest called via console command.");
        ActorManager::Get().ForceSpawnDebugGhost();
        RE::DebugNotification("[OnlineGhost] Debug ghost spawn requested!");
    }

    void CMD_Reconnect(RE::StaticFunctionTag*)
    {
        SKSE::log::info("[Debug] Reconnect called via console command.");
        std::string serverURL = Config::Get().serverURL;
        Net::Get().Connect(serverURL);
        SKSE::log::info("[OnlineGhost] Reconnecting to {}...", serverURL);
        RE::DebugNotification(("[OnlineGhost] Reconnecting to " + serverURL + "...").c_str());
    }

    bool Register(RE::BSScript::IVirtualMachine* a_vm)
    {
        a_vm->RegisterFunction("GetInfo",        "OnlineGhost", CMD_GetInfo);
        a_vm->RegisterFunction("GetLocation",    "OnlineGhost", CMD_GetLocation);
        a_vm->RegisterFunction("ForceSpawnTest", "OnlineGhost", CMD_ForceSpawnTest);
        a_vm->RegisterFunction("Reconnect",      "OnlineGhost", CMD_Reconnect);

        SKSE::log::info("Papyrus functions registered (class='OnlineGhost').");
        return true;
    }
}

// =========================================================
// SKSEPluginLoad entry point
// =========================================================
SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    InitializeLogging();

    auto* plugin = SKSE::PluginDeclaration::GetSingleton();
    SKSE::log::info("=== {} {} loading ===", plugin->GetName(), plugin->GetVersion().string());

    SKSE::Init(a_skse);

    // Load Config
    if (!Config::Load()) {
        SKSE::log::error("Failed to load config!");
        return false;
    }

    SKSE::log::info("Config: PlayerName='{}', BlockedLocations={} entries",
                    Config::Get().playerName,
                    Config::Get().blockedLocations.size());

    // Messaging
    auto* messaging = SKSE::GetMessagingInterface();
    if (!messaging->RegisterListener(OnMessage)) {
        SKSE::log::error("Failed to register messaging listener!");
        return false;
    }

    // Papyrus
    auto* papyrus = SKSE::GetPapyrusInterface();
    if (papyrus) {
        papyrus->Register(PapyrusFunctions::Register);
    } else {
        SKSE::log::warn("Papyrus interface not available. Console commands disabled.");
    }

    SKSE::log::info("=== {} loaded successfully ===", plugin->GetName());
    return true;
}
