#include "plugin.h"
#include "CTimer.h"
#include "Environment/WindSystem.h"
#include "Features/Leaf/LeafSystem.h"
#include "Features/BirdFlock/BirdFlockSystem.h"
#include "Features/FishSchool/FishSchoolSystem.h"

#include <windows.h>
#include <string>
#include <cstdio>
#include <cstdint>

using namespace plugin;

namespace {
    std::string g_IniPath;

    // 0x53E1AF = call CVisibilityPlugins::RenderWeaponPedsForPC (0x732F30) at the end of RenderScene
    // Leaves 0x53E175 (CSkidmarks::Render) 100% intact for base game & Proper Shaders
    constexpr uintptr_t kRenderHookAddr = 0x53E1AF;
    constexpr uintptr_t kDefaultTargetAddr = 0x732F30;
    using RenderFn = void(__cdecl*)();

    RenderFn g_OrigCallTarget = nullptr;
    uint32_t g_LastUpdatedFrame = 0xFFFFFFFFu;

    std::string GetModuleDirectory() {
        char path[MAX_PATH] = { 0 };
        HMODULE hMod = nullptr;
        GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(&GetModuleDirectory),
            &hMod
        );
        if (hMod && GetModuleFileNameA(hMod, path, MAX_PATH)) {
            std::string fullPath(path);
            size_t pos = fullPath.find_last_of("\\/");
            if (pos != std::string::npos) {
                return fullPath.substr(0, pos + 1);
            }
        }
        return "";
    }

    void EnsureConfigExists() {
        std::string dir = GetModuleDirectory();
        g_IniPath = dir + "LivelyAmbientDebris.ini";

        if (GetFileAttributesA(g_IniPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
            if (GetFileAttributesA("LivelyAmbientDebris.ini") != INVALID_FILE_ATTRIBUTES) {
                g_IniPath = "LivelyAmbientDebris.ini";
            }
            else {
                FILE* f = nullptr;
                if (fopen_s(&f, g_IniPath.c_str(), "w") == 0 && f) {
                    CLeafSystem::SaveDefaultConfig(f);
                    CWindSystem::SaveDefaultConfig(f);
                    CBirdFlockSystem::SaveDefaultConfig(f);
                    CFishSchoolSystem::SaveDefaultConfig(f);
                    std::fclose(f);
                }
            }
        }
    }

    void InitAllSystems() {
        EnsureConfigExists();
        CWindSystem::LoadConfig(g_IniPath.c_str());
        CLeafSystem::Init(g_IniPath.c_str());
        CBirdFlockSystem::Init(g_IniPath.c_str());
        CFishSchoolSystem::Init(g_IniPath.c_str());
        g_LastUpdatedFrame = 0xFFFFFFFFu;
    }

    void UpdateAllSystems() {
        if (!CLeafSystem::bInitialized) {
            InitAllSystems();
        }

        // Ensure update runs once per frame even when invoked from both gameProcessEvent & RenderAllSystems
        uint32_t currentFrame = CTimer::m_FrameCounter;
        if (currentFrame == g_LastUpdatedFrame) {
            return;
        }
        g_LastUpdatedFrame = currentFrame;

        float baseDt = CTimer::ms_fTimeStep / 50.0f;
        if (baseDt <= 0.0f || baseDt > 0.2f) baseDt = 0.016f;

        float currentTime = static_cast<float>(CTimer::m_snTimeInMilliseconds) * 0.001f;

        CWindSystem::Update(currentTime);
        CLeafSystem::Update(baseDt, currentTime);
        CBirdFlockSystem::Update(baseDt);
        CFishSchoolSystem::Update(baseDt);
    }

    void __cdecl RenderAllSystems() {
        // 1. Call original CVisibilityPlugins::RenderWeaponPedsForPC first
        if (g_OrigCallTarget != nullptr) {
            g_OrigCallTarget();
        }

        // 2. Execute Update & Render for leaves, bird flocks, and open-sea fish schools
        UpdateAllSystems();
        CLeafSystem::Render();
        CBirdFlockSystem::Render();
        CFishSchoolSystem::Render();
    }

    void EnsureSimpleRenderHook() {
        uint8_t opcode = patch::GetUChar(kRenderHookAddr, false);
        uintptr_t ourFunc = reinterpret_cast<uintptr_t>(&RenderAllSystems);

        if (opcode == 0xE8) {
            int32_t relOffset = patch::GetInt(kRenderHookAddr + 1, false);
            uintptr_t currentTarget = kRenderHookAddr + 5 + static_cast<uintptr_t>(relOffset);
            if (currentTarget != ourFunc) {
                g_OrigCallTarget = reinterpret_cast<RenderFn>(currentTarget);
                patch::RedirectCall(kRenderHookAddr, RenderAllSystems);
            }
        }
        else if (opcode == 0x90) {
            bool is5ByteNop = true;
            for (uintptr_t i = 0; i < 5; ++i) {
                if (patch::GetUChar(kRenderHookAddr + i, false) != 0x90) {
                    is5ByteNop = false;
                    break;
                }
            }
            if (is5ByteNop) {
                if (g_OrigCallTarget == nullptr) {
                    g_OrigCallTarget = reinterpret_cast<RenderFn>(kDefaultTargetAddr);
                }
                patch::RedirectCall(kRenderHookAddr, RenderAllSystems);
            }
        }
    }
}

class LeafPhysicsPlugin {
public:
    LeafPhysicsPlugin() {
        Events::initGameEvent += []() {
            InitAllSystems();
            EnsureSimpleRenderHook();
        };

        Events::gameProcessEvent += []() {
            UpdateAllSystems();
            EnsureSimpleRenderHook();
        };

        Events::shutdownRwEvent += []() {
            CFishSchoolSystem::Shutdown();
            CBirdFlockSystem::Shutdown();
            CLeafSystem::Shutdown();
            g_LastUpdatedFrame = 0xFFFFFFFFu;
        };

        EnsureSimpleRenderHook();
    }
} g_LeafPhysicsPlugin;
