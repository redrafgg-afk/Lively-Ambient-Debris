#include "LeafConfig.h"
#include "LeafSystem.h"
#include "../../Core/MathUtils.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>

int CLeafConfig::aLocationInstanceOverrides[static_cast<int>(eDebrisLocationZone::COUNT)] = { -1, -1, -1, -1 };

namespace {
    const char* kDebrisIniKeys[11] = {
        "Leaf",
        "Newspaper",
        "PlasticBag",
        "CanCap",
        "GravelBrick",
        "CigaretteNail",
        "GlassShard",
        "Feather",
        "Tumbleweed",
        "Insect",
        "PollenDust"
    };

    float ReadIniFloatLeaf(const char* section, const char* key, float defaultVal, const char* filePath) {
        char buf[64] = { 0 };
        char defStr[64] = { 0 };
        std::snprintf(defStr, sizeof(defStr), "%.4f", defaultVal);
        GetPrivateProfileStringA(section, key, defStr, buf, sizeof(buf), filePath);
        return static_cast<float>(std::atof(buf));
    }

    void WriteWeightSection(FILE* f, const char* sectionName, const char* description, int instanceOverride, const DebrisSpawnWeights& w) {
        std::fprintf(f, "; ----------------------------------------------------------------------------\n");
        std::fprintf(f, "; %s\n", description);
        std::fprintf(f, "; ----------------------------------------------------------------------------\n");
        std::fprintf(f, "[%s]\n", sectionName);
        std::fprintf(f, "; Override maximum active debris particles while in this location:\n");
        std::fprintf(f, ";   -1 = Use global [General] InstanceCount (Default)\n");
        std::fprintf(f, ";    0 = Disable debris spawning completely in this location\n");
        std::fprintf(f, "; 1-%d = Custom maximum particle quota for this location\n", MAX_LEAVES_LIMIT);
        std::fprintf(f, "InstanceCount=%d\n\n", instanceOverride);
        std::fprintf(f, "; Relative spawn weights for debris types in this location (0.0 - 100.0):\n");
        std::fprintf(f, "; Note: Leaf weight controls both ground-level leaves and elevated canopy leaves\n");
        std::fprintf(f, ";       proportionally. Setting Leaf=0.0 disables all leaves in this location.\n");
        for (int i = 0; i < 11; ++i) {
            std::fprintf(f, "%s=%.1f\n", kDebrisIniKeys[i], w.weights[i]);
        }
        std::fprintf(f, "\n");
    }

    void ReadWeightSection(const char* sectionName, int& outInstanceOverride, DebrisSpawnWeights& w, const char* iniPath) {
        int rawOverride = GetPrivateProfileIntA(sectionName, "InstanceCount", -1, iniPath);
        if (rawOverride < 0) {
            outInstanceOverride = -1;
        }
        else {
            outInstanceOverride = (rawOverride > MAX_LEAVES_LIMIT) ? MAX_LEAVES_LIMIT : rawOverride;
        }

        for (int i = 0; i < 11; ++i) {
            float val = ReadIniFloatLeaf(sectionName, kDebrisIniKeys[i], w.weights[i], iniPath);
            w.weights[i] = (val < 0.0f) ? 0.0f : val;
        }
    }
}

eDebrisLocationZone CLeafConfig::ResolveLocationZone(eBiomeZone biome, unsigned char surfaceType) {
    if (biome == eBiomeZone::DESERT) {
        return eDebrisLocationZone::DESERT;
    }
    if (biome == eBiomeZone::FOREST_RURAL) {
        return eDebrisLocationZone::FOREST_RURAL;
    }
    if (CSurfaceScanner::IsNaturalGroundSurface(surfaceType)) {
        return eDebrisLocationZone::CITY_NATURAL;
    }
    return eDebrisLocationZone::CITY_URBAN;
}

const DebrisSpawnWeights& CLeafConfig::GetLocationWeights(eDebrisLocationZone zone) {
    switch (zone) {
    case eDebrisLocationZone::DESERT:       return CLeafSystem::sWeightsDesert;
    case eDebrisLocationZone::FOREST_RURAL: return CLeafSystem::sWeightsForest;
    case eDebrisLocationZone::CITY_NATURAL: return CLeafSystem::sWeightsCityNatural;
    case eDebrisLocationZone::CITY_URBAN:
    default:                                return CLeafSystem::sWeightsCityUrban;
    }
}

int CLeafConfig::GetEffectiveInstanceCount(eBiomeZone biome, unsigned char surfaceType) {
    eDebrisLocationZone zone = ResolveLocationZone(biome, surfaceType);
    int overrideVal = aLocationInstanceOverrides[static_cast<int>(zone)];
    if (overrideVal >= 0) {
        return (overrideVal > MAX_LEAVES_LIMIT) ? MAX_LEAVES_LIMIT : overrideVal;
    }
    return CLeafSystem::nInstanceCount;
}

int CLeafConfig::GetMaxConfiguredInstanceCap() {
    int highest = CLeafSystem::nInstanceCount;
    for (int i = 0; i < static_cast<int>(eDebrisLocationZone::COUNT); ++i) {
        if (aLocationInstanceOverrides[i] > highest) {
            highest = aLocationInstanceOverrides[i];
        }
    }
    return (highest > MAX_LEAVES_LIMIT) ? MAX_LEAVES_LIMIT : highest;
}

void CLeafConfig::SaveDefaultConfig(void* filePtr) {
    FILE* f = static_cast<FILE*>(filePtr);
    if (!f) return;

    std::fprintf(f, "; ============================================================================\n");
    std::fprintf(f, "; Lively Ambient Debris - Configuration File\n");
    std::fprintf(f, "; ============================================================================\n\n");

    std::fprintf(f, "[General]\n");
    std::fprintf(f, "; Global maximum number of active ambient debris particles around the player (16 - %d)\n", MAX_LEAVES_LIMIT);
    std::fprintf(f, "; Can be overridden per location in the [DebrisWeights_*] sections below.\n");
    std::fprintf(f, "InstanceCount=850\n");
    std::fprintf(f, "; Automatically reduces particle quota when frame time spikes (1 = Enabled, 0 = Disabled)\n");
    std::fprintf(f, "DynamicQuotaScaling=1\n");
    std::fprintf(f, "; Maximum height (in meters) above ground where canopy leaves spawn and drift downward\n");
    std::fprintf(f, "SpawnHeight=15.0\n");
    std::fprintf(f, "; Horizontal radius (in meters) around the camera where debris spawns and recycles\n");
    std::fprintf(f, "PositionRange=32.0\n");
    std::fprintf(f, "; Minimum and maximum base particle scale multipliers\n");
    std::fprintf(f, "ScaleMin=0.065\n");
    std::fprintf(f, "ScaleMax=0.125\n");
    std::fprintf(f, "; Ratio of debris grouped into natural clusters vs. scattered evenly (0.0 - 1.0)\n");
    std::fprintf(f, "ClumpRatio=0.65\n");
    std::fprintf(f, "; Radius (in meters) of each natural debris cluster\n");
    std::fprintf(f, "ClumpRadius=3.8\n");
    std::fprintf(f, "; Maximum visibility/render distance (in meters) from the camera\n");
    std::fprintf(f, "DrawDistance=46.0\n");
    std::fprintf(f, "; Outer buffer distance (in meters) beyond PositionRange before debris fades out and recycles\n");
    std::fprintf(f, "SpawnBufferDistance=8.0\n");
    std::fprintf(f, "; Minimum horizontal distance (in meters) from the camera so debris never pops in front of the lens\n");
    std::fprintf(f, "MinCameraSpawnDist=6.5\n");
    std::fprintf(f, "; Smooth fade-in and fade-out durations (in seconds) when spawning and despawning\n");
    std::fprintf(f, "FadeInDuration=0.75\n");
    std::fprintf(f, "FadeOutDuration=0.65\n");
    std::fprintf(f, "; Place ground debris directly onto surfaces at startup (1 = Yes, 0 = Drop from air)\n");
    std::fprintf(f, "SnapToGroundOnStart=1\n");
    std::fprintf(f, "; Vertical height clearance/padding (in meters) above dry ground surfaces to prevent z-fighting (0.005 - 0.50)\n");
    std::fprintf(f, "GroundHeightPadding=0.062\n");
    std::fprintf(f, "; Vertical height clearance/padding (in meters) above submerged seabed/underwater surfaces (0.005 - 0.50)\n");
    std::fprintf(f, "UnderwaterGroundPadding=0.095\n\n");

    std::fprintf(f, "[LeafDistribution]\n");
    std::fprintf(f, "; Base split percentage between elevated canopy-drifting leaves and ground-level debris.\n");
    std::fprintf(f, "; Values are automatically normalized if their sum does not equal 100.\n");
    std::fprintf(f, "; Actual canopy leaf spawns scale proportionally with the active location's Leaf weight\n");
    std::fprintf(f, "; (e.g., lowering Leaf reduces both canopy and ground leaves; Leaf=0.0 disables both).\n");
    std::fprintf(f, "; CanopyLeafPercentage: Base ratio of leaves spawning high in the air (4.5m to SpawnHeight).\n");
    std::fprintf(f, "CanopyLeafPercentage=12.0\n");
    std::fprintf(f, "; GroundLeafPercentage: Base ratio of leaves and debris spawning near or on the ground.\n");
    std::fprintf(f, "GroundLeafPercentage=88.0\n");
    std::fprintf(f, "; Spawn bonus canopy leaves when flying at low or medium altitude (1 = Enabled, 0 = Disabled)\n");
    std::fprintf(f, "FlightCanopyBonus=1\n\n");

    std::fprintf(f, "; ============================================================================\n");
    std::fprintf(f, "; Debris Spawn Percentages & Quota Overrides by Location\n");
    std::fprintf(f, "; Each category's weights are automatically normalized to 100%%, allowing you to\n");
    std::fprintf(f, "; freely adjust weights or set unwanted debris types to 0.0.\n");
    std::fprintf(f, "; ============================================================================\n\n");

    WriteWeightSection(f, "DebrisWeights_Desert",
        "Bone County & Tierra Robada desert zones (sand, arid scrub, tumbleweeds, dust)",
        aLocationInstanceOverrides[static_cast<int>(eDebrisLocationZone::DESERT)], CLeafSystem::sWeightsDesert);
    WriteWeightSection(f, "DebrisWeights_ForestRural",
        "Red County, Flint County, Whetstone & Mount Chiliad forests and countryside",
        aLocationInstanceOverrides[static_cast<int>(eDebrisLocationZone::FOREST_RURAL)], CLeafSystem::sWeightsForest);
    WriteWeightSection(f, "DebrisWeights_CityNatural",
        "Urban parks, grass lawns, dirt paths, and natural surfaces inside cities",
        aLocationInstanceOverrides[static_cast<int>(eDebrisLocationZone::CITY_NATURAL)], CLeafSystem::sWeightsCityNatural);
    WriteWeightSection(f, "DebrisWeights_CityUrban",
        "City streets, sidewalks, asphalt, concrete, and industrial areas",
        aLocationInstanceOverrides[static_cast<int>(eDebrisLocationZone::CITY_URBAN)], CLeafSystem::sWeightsCityUrban);

    std::fprintf(f, "[Physics]\n");
    std::fprintf(f, "; Maximum number of nearby pedestrians and vehicles that can disturb ground debris\n");
    std::fprintf(f, "MaxTriggerPeds=5\n");
    std::fprintf(f, "MaxTriggerVehicles=4\n");
    std::fprintf(f, "; Horizontal push force, downward gravity, and upward lift applied to disturbed debris\n");
    std::fprintf(f, "Force=75.0\n");
    std::fprintf(f, "Gravity=10.0\n");
    std::fprintf(f, "UpForce=1.65\n");
    std::fprintf(f, "; Probability (0.0 - 1.0), surface friction, and trigger radius (meters) for pedestrian footsteps\n");
    std::fprintf(f, "TriggerChance=0.48\n");
    std::fprintf(f, "Friction=0.50\n");
    std::fprintf(f, "Radius=3.0\n");
    std::fprintf(f, "; Probability (0.0 - 1.0), aerodynamic push force, and wake radius (meters) for passing vehicles\n");
    std::fprintf(f, "VehicleLiftChance=0.58\n");
    std::fprintf(f, "VehicleForce=95.0\n");
    std::fprintf(f, "VehicleRadius=5.5\n\n");

    std::fprintf(f, "; --- Entity Attachment Settings (Dry vs. Wet Weather) ---\n");
    std::fprintf(f, "; Enable or disable debris sticking/clinging onto pedestrians (1 = Enabled, 0 = Disabled)\n");
    std::fprintf(f, "AttachToPeds=1\n");
    std::fprintf(f, "; Enable or disable debris sticking/clinging onto vehicles (1 = Enabled, 0 = Disabled)\n");
    std::fprintf(f, "AttachToVehicles=1\n");
    std::fprintf(f, "; Probability (0.0 - 1.0) that debris clings to an entity upon contact during dry/clear weather\n");
    std::fprintf(f, "DryAttachChance=0.35\n");
    std::fprintf(f, "; Duration (in seconds) that debris remains attached during dry/clear weather (0.5 - 60.0)\n");
    std::fprintf(f, "DryAttachDuration=6.5\n");
    std::fprintf(f, "; Probability (0.0 - 1.0) that debris clings to an entity upon contact during rain or wet road conditions\n");
    std::fprintf(f, "WetAttachChance=0.65\n");
    std::fprintf(f, "; Duration (in seconds) that debris remains attached during rain or wet road conditions (0.5 - 60.0)\n");
    std::fprintf(f, "WetAttachDuration=14.0\n\n");
}

void CLeafConfig::LoadConfig(const char* iniPath) {
    int count = GetPrivateProfileIntA("General", "InstanceCount", 850, iniPath);
    CLeafSystem::nInstanceCount = (count < 16) ? 16 : ((count > MAX_LEAVES_LIMIT) ? MAX_LEAVES_LIMIT : count);
    CLeafSystem::bDynamicQuotaScaling = GetPrivateProfileIntA("General", "DynamicQuotaScaling", 1, iniPath) != 0;
    CLeafSystem::nEffectiveQuota = CLeafSystem::nInstanceCount;
    CLeafSystem::fSpawnHeight = ReadIniFloatLeaf("General", "SpawnHeight", 15.0f, iniPath);
    CLeafSystem::fPositionRange = ReadIniFloatLeaf("General", "PositionRange", 32.0f, iniPath);
    CLeafSystem::fScaleMin = ReadIniFloatLeaf("General", "ScaleMin", 0.065f, iniPath);
    CLeafSystem::fScaleMax = ReadIniFloatLeaf("General", "ScaleMax", 0.125f, iniPath);
    CLeafSystem::fClumpRatio = ClampFloat(ReadIniFloatLeaf("General", "ClumpRatio", 0.65f, iniPath), 0.0f, 1.0f);
    CLeafSystem::fClumpRadius = ReadIniFloatLeaf("General", "ClumpRadius", 3.8f, iniPath);
    CLeafSystem::fDrawDistance = ReadIniFloatLeaf("General", "DrawDistance", 46.0f, iniPath);
    CLeafSystem::fSpawnBufferDistance = ClampFloat(ReadIniFloatLeaf("General", "SpawnBufferDistance", 8.0f, iniPath), 0.0f, 50.0f);
    CLeafSystem::fMinCameraSpawnDist = ClampFloat(ReadIniFloatLeaf("General", "MinCameraSpawnDist", 6.5f, iniPath), 0.0f, CLeafSystem::fPositionRange * 0.8f);
    CLeafSystem::fFadeInDuration = ClampFloat(ReadIniFloatLeaf("General", "FadeInDuration", 0.75f, iniPath), 0.05f, 10.0f);
    CLeafSystem::fFadeOutDuration = ClampFloat(ReadIniFloatLeaf("General", "FadeOutDuration", 0.65f, iniPath), 0.05f, 10.0f);
    CLeafSystem::bSnapToGroundOnStart = GetPrivateProfileIntA("General", "SnapToGroundOnStart", 1, iniPath) != 0;
    CLeafSystem::fGroundZPadding = ClampFloat(ReadIniFloatLeaf("General", "GroundHeightPadding", kGroundZPadding, iniPath), 0.005f, 0.50f);
    CLeafSystem::fUnderwaterGroundZPadding = ClampFloat(ReadIniFloatLeaf("General", "UnderwaterGroundPadding", kUnderwaterGroundZPadding, iniPath), 0.005f, 0.50f);

    CLeafSystem::fCanopyLeafPct = ClampFloat(ReadIniFloatLeaf("LeafDistribution", "CanopyLeafPercentage", 12.0f, iniPath), 0.0f, 100.0f);
    CLeafSystem::fGroundLeafPct = ClampFloat(ReadIniFloatLeaf("LeafDistribution", "GroundLeafPercentage", 88.0f, iniPath), 0.0f, 100.0f);
    CLeafSystem::bFlightCanopyBonus = GetPrivateProfileIntA("LeafDistribution", "FlightCanopyBonus", 1, iniPath) != 0;

    ReadWeightSection("DebrisWeights_Desert",
        aLocationInstanceOverrides[static_cast<int>(eDebrisLocationZone::DESERT)], CLeafSystem::sWeightsDesert, iniPath);
    ReadWeightSection("DebrisWeights_ForestRural",
        aLocationInstanceOverrides[static_cast<int>(eDebrisLocationZone::FOREST_RURAL)], CLeafSystem::sWeightsForest, iniPath);
    ReadWeightSection("DebrisWeights_CityNatural",
        aLocationInstanceOverrides[static_cast<int>(eDebrisLocationZone::CITY_NATURAL)], CLeafSystem::sWeightsCityNatural, iniPath);
    ReadWeightSection("DebrisWeights_CityUrban",
        aLocationInstanceOverrides[static_cast<int>(eDebrisLocationZone::CITY_URBAN)], CLeafSystem::sWeightsCityUrban, iniPath);

    int maxPeds = GetPrivateProfileIntA("Physics", "MaxTriggerPeds", 5, iniPath);
    CLeafSystem::nMaxTriggerPeds = (maxPeds < 0) ? 0 : ((maxPeds > MAX_TRIGGER_PEDS_CAP) ? MAX_TRIGGER_PEDS_CAP : maxPeds);

    int maxVehs = GetPrivateProfileIntA("Physics", "MaxTriggerVehicles", 4, iniPath);
    CLeafSystem::nMaxTriggerVehicles = (maxVehs < 0) ? 0 : ((maxVehs > MAX_TRIGGER_VEHS_CAP) ? MAX_TRIGGER_VEHS_CAP : maxVehs);

    CLeafSystem::fForce = ReadIniFloatLeaf("Physics", "Force", 75.0f, iniPath);
    CLeafSystem::fGravity = ReadIniFloatLeaf("Physics", "Gravity", 10.0f, iniPath);
    CLeafSystem::fUpForce = ReadIniFloatLeaf("Physics", "UpForce", 1.65f, iniPath);
    CLeafSystem::fTriggerChance = ClampFloat(ReadIniFloatLeaf("Physics", "TriggerChance", 0.48f, iniPath), 0.0f, 1.0f);
    CLeafSystem::fFriction = ReadIniFloatLeaf("Physics", "Friction", 0.50f, iniPath);
    CLeafSystem::fRadius = ReadIniFloatLeaf("Physics", "Radius", 3.0f, iniPath);
    CLeafSystem::fVehicleLiftChance = ClampFloat(ReadIniFloatLeaf("Physics", "VehicleLiftChance", 0.58f, iniPath), 0.0f, 1.0f);
    CLeafSystem::fVehicleForce = ReadIniFloatLeaf("Physics", "VehicleForce", 95.0f, iniPath);
    CLeafSystem::fVehicleRadius = ReadIniFloatLeaf("Physics", "VehicleRadius", 5.5f, iniPath);

    CLeafSystem::bAttachToPeds = GetPrivateProfileIntA("Physics", "AttachToPeds", 1, iniPath) != 0;
    CLeafSystem::bAttachToVehicles = GetPrivateProfileIntA("Physics", "AttachToVehicles", 1, iniPath) != 0;
    CLeafSystem::fDryAttachChance = ClampFloat(ReadIniFloatLeaf("Physics", "DryAttachChance", 0.35f, iniPath), 0.0f, 1.0f);
    CLeafSystem::fDryAttachDuration = ClampFloat(ReadIniFloatLeaf("Physics", "DryAttachDuration", 6.5f, iniPath), 0.5f, 60.0f);
    CLeafSystem::fWetAttachChance = ClampFloat(ReadIniFloatLeaf("Physics", "WetAttachChance", 0.65f, iniPath), 0.0f, 1.0f);
    CLeafSystem::fWetAttachDuration = ClampFloat(ReadIniFloatLeaf("Physics", "WetAttachDuration", 14.0f, iniPath), 0.5f, 60.0f);
}
