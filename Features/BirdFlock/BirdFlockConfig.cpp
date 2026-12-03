#include "BirdFlockConfig.h"
#include "BirdFlockSystem.h"
#include "../../Core/MathUtils.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <algorithm>

namespace {
    float ReadIniFloatBird(const char* section, const char* key, float defaultVal, const char* filePath) {
        char buf[64] = { 0 };
        char defStr[64] = { 0 };
        std::snprintf(defStr, sizeof(defStr), "%.4f", defaultVal);
        GetPrivateProfileStringA(section, key, defStr, buf, sizeof(buf), filePath);
        return static_cast<float>(std::atof(buf));
    }
}

void CBirdFlockConfig::SaveDefaultConfig(void* filePtr) {
    FILE* f = static_cast<FILE*>(filePtr);
    if (!f) return;

    std::fprintf(f, "[BirdFlock]\n");
    std::fprintf(f, "; Enable or disable ambient bird flocks in the sky (1 = Enabled, 0 = Disabled)\n");
    std::fprintf(f, "Enabled=1\n");
    std::fprintf(f, "; Number of active bird flocks in the sky (1 - 3)\n");
    std::fprintf(f, "FlockCount=3\n");
    std::fprintf(f, "; Maximum number of birds per individual flock (0 - 50, separate pool from debris)\n");
    std::fprintf(f, "BirdsPerFlock=46\n");
    std::fprintf(f, "; Maximum simulation distance (in meters) before a flock relocates closer to the player\n");
    std::fprintf(f, "SimulationDistance=470.0\n");
    std::fprintf(f, "; Maximum visibility/render distance (in meters) from the camera\n");
    std::fprintf(f, "MaxRenderDistance=490.0\n");
    std::fprintf(f, "; Bird wing span and body length (in meters)\n");
    std::fprintf(f, "WingSpan=1.28\n");
    std::fprintf(f, "BodyLength=0.74\n");
    std::fprintf(f, "; Global wind system influence multiplier on flock flight (0.0 - 2.0)\n");
    std::fprintf(f, "WindInfluence=0.65\n\n");
}

void CBirdFlockConfig::LoadConfig(const char* iniPath) {
    if (!iniPath || iniPath[0] == '\0') return;

    // Append default [BirdFlock] section automatically if upgrading an existing INI file
    char sectionProbe[32] = { 0 };
    if (GetPrivateProfileSectionA("BirdFlock", sectionProbe, sizeof(sectionProbe), iniPath) == 0) {
        FILE* f = nullptr;
        if (fopen_s(&f, iniPath, "a") == 0 && f) {
            std::fprintf(f, "\n");
            SaveDefaultConfig(f);
            std::fclose(f);
        }
    }

    BirdFlockConfigData& cfg = CBirdFlockSystem::sConfig;
    cfg.enabled = GetPrivateProfileIntA("BirdFlock", "Enabled", 1, iniPath) != 0;

    int rawFlockCount = GetPrivateProfileIntA("BirdFlock", "FlockCount", 3, iniPath);
    cfg.activeFlockCount = ClampInt(rawFlockCount, 1, BIRD_FLOCK_COUNT);

    int rawBirdsPerFlock = GetPrivateProfileIntA("BirdFlock", "BirdsPerFlock", -1, iniPath);
    if (rawBirdsPerFlock >= 0) {
        CBirdFlockSystem::nBirdsPerFlock = ClampInt(rawBirdsPerFlock, 0, MAX_BIRDS_PER_FLOCK);
    }
    else {
        // Backward compatibility fallback for legacy BirdCount total key
        int legacyBirdCount = GetPrivateProfileIntA("BirdFlock", "BirdCount", 138, iniPath);
        int safeFlocks = std::max(1, cfg.activeFlockCount);
        int perFlock = static_cast<int>(std::round(static_cast<float>(legacyBirdCount) / static_cast<float>(safeFlocks)));
        CBirdFlockSystem::nBirdsPerFlock = ClampInt(perFlock, 0, MAX_BIRDS_PER_FLOCK);
    }

    cfg.totalBirdCount = ClampInt(CBirdFlockSystem::nBirdsPerFlock * cfg.activeFlockCount, 0, MAX_TOTAL_BIRDS);

    cfg.simulationDistance = ClampFloat(ReadIniFloatBird("BirdFlock", "SimulationDistance", 470.0f, iniPath), 120.0f, 900.0f);
    cfg.maxRenderDistance = ClampFloat(ReadIniFloatBird("BirdFlock", "MaxRenderDistance", 490.0f, iniPath), 120.0f, 950.0f);
    cfg.wingSpan = ClampFloat(ReadIniFloatBird("BirdFlock", "WingSpan", 1.28f, iniPath), 0.45f, 3.50f);
    cfg.bodyLength = ClampFloat(ReadIniFloatBird("BirdFlock", "BodyLength", 0.74f, iniPath), 0.30f, 2.20f);
    cfg.windInfluence = ClampFloat(ReadIniFloatBird("BirdFlock", "WindInfluence", 0.65f, iniPath), 0.0f, 2.0f);
}
