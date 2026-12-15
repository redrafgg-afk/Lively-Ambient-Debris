#include "FishSchoolConfig.h"
#include "FishSchoolSystem.h"
#include "../../Core/MathUtils.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <algorithm>

namespace {
    float ReadIniFloatFish(const char* section, const char* key, float defaultVal, const char* filePath) {
        char buf[64] = { 0 };
        char defStr[64] = { 0 };
        std::snprintf(defStr, sizeof(defStr), "%.4f", defaultVal);
        GetPrivateProfileStringA(section, key, defStr, buf, sizeof(buf), filePath);
        return static_cast<float>(std::atof(buf));
    }
}

void CFishSchoolConfig::SaveDefaultConfig(void* filePtr) {
    FILE* f = static_cast<FILE*>(filePtr);
    if (!f) return;

    std::fprintf(f, "[FishSchool]\n");
    std::fprintf(f, "; Enable or disable procedural open-sea fish schools (1 = Enabled, 0 = Disabled)\n");
    std::fprintf(f, "Enabled=1\n");
    std::fprintf(f, "; Number of active fish schools in open sea (1 - 3)\n");
    std::fprintf(f, "SchoolCount=3\n");
    std::fprintf(f, "; Number of fish per school (0 - 50)\n");
    std::fprintf(f, "FishPerSchool=45\n");
    std::fprintf(f, "; Minimum water column depth (in meters) required to classify an area as open sea\n");
    std::fprintf(f, "MinOpenSeaDepth=4.5\n");
    std::fprintf(f, "; Maximum simulation and roaming radius (in meters) from player/camera\n");
    std::fprintf(f, "SimulationDistance=200.0\n");
    std::fprintf(f, "; Maximum visibility distance (in meters) when camera is above water vs underwater\n");
    std::fprintf(f, "MaxRenderDistanceAboveWater=175.0\n");
    std::fprintf(f, "MaxRenderDistanceUnderwater=110.0\n");
    std::fprintf(f, "; Distance threshold (in meters) where fish switch to low-poly 3D LOD mesh\n");
    std::fprintf(f, "LodSwitchDistance=48.0\n");
    std::fprintf(f, "; Base fish body length and width (in meters)\n");
    std::fprintf(f, "BodyLength=0.92\n");
    std::fprintf(f, "BodyWidth=0.24\n");
    std::fprintf(f, "; Underwater current drift influence multiplier (0.0 - 1.5)\n");
    std::fprintf(f, "CurrentInfluence=0.25\n");
    std::fprintf(f, "; Maximum breach jump height above water surface in meters (0.0 disables jumping)\n");
    std::fprintf(f, "MaxJumpHeight=2.65\n\n");
}
void CFishSchoolConfig::LoadConfig(const char* iniPath) {
    if (!iniPath || iniPath[0] == '\0') return;

    // Auto-append default [FishSchool] section if upgrading an existing INI file
    char sectionProbe[32] = { 0 };
    if (GetPrivateProfileSectionA("FishSchool", sectionProbe, sizeof(sectionProbe), iniPath) == 0) {
        FILE* f = nullptr;
        if (fopen_s(&f, iniPath, "a") == 0 && f) {
            std::fprintf(f, "\n");
            SaveDefaultConfig(f);
            std::fclose(f);
        }
    }

    FishSchoolConfigData& cfg = CFishSchoolSystem::sConfig;
    cfg.enabled = GetPrivateProfileIntA("FishSchool", "Enabled", 1, iniPath) != 0;

    int rawSchoolCount = GetPrivateProfileIntA("FishSchool", "SchoolCount", 3, iniPath);
    cfg.activeSchoolCount = ClampInt(rawSchoolCount, 1, FISH_SCHOOL_COUNT);

    int rawFishPerSchool = GetPrivateProfileIntA("FishSchool", "FishPerSchool", 45, iniPath);
    CFishSchoolSystem::nFishPerSchool = ClampInt(rawFishPerSchool, 0, MAX_FISH_PER_SCHOOL);
    cfg.fishPerSchool = CFishSchoolSystem::nFishPerSchool;
    cfg.totalFishCount = ClampInt(cfg.fishPerSchool * cfg.activeSchoolCount, 0, MAX_TOTAL_FISH);

    cfg.minOpenSeaDepth = ClampFloat(ReadIniFloatFish("FishSchool", "MinOpenSeaDepth", 4.5f, iniPath), 4.0f, 35.0f);
    cfg.simulationDistance = ClampFloat(ReadIniFloatFish("FishSchool", "SimulationDistance", 200.0f, iniPath), 80.0f, 350.0f);
    cfg.maxRenderDistanceAboveWater = ClampFloat(ReadIniFloatFish("FishSchool", "MaxRenderDistanceAboveWater", 175.0f, iniPath), 50.0f, 300.0f);
    cfg.maxRenderDistanceUnderwater = ClampFloat(ReadIniFloatFish("FishSchool", "MaxRenderDistanceUnderwater", 110.0f, iniPath), 35.0f, 220.0f);
    cfg.lodSwitchDistance = ClampFloat(ReadIniFloatFish("FishSchool", "LodSwitchDistance", 48.0f, iniPath), 15.0f, 120.0f);
    cfg.bodyLength = ClampFloat(ReadIniFloatFish("FishSchool", "BodyLength", 0.92f, iniPath), 0.35f, 2.20f);
    cfg.bodyWidth = ClampFloat(ReadIniFloatFish("FishSchool", "BodyWidth", 0.24f, iniPath), 0.08f, 0.70f);
    cfg.currentInfluence = ClampFloat(ReadIniFloatFish("FishSchool", "CurrentInfluence", 0.25f, iniPath), 0.0f, 1.5f);
    cfg.maxJumpHeight = ClampFloat(ReadIniFloatFish("FishSchool", "MaxJumpHeight", 2.65f, iniPath), 0.0f, 8.0f);
}
