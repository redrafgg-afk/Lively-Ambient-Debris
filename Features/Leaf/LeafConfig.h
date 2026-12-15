#pragma once
#include "LeafTypes.h"
#include "../../Environment/SurfaceScanner.h"

enum class eDebrisLocationZone : int {
    DESERT = 0,
    FOREST_RURAL = 1,
    CITY_NATURAL = 2,
    CITY_URBAN = 3,
    COUNT = 4
};

class CLeafConfig {
public:
    static int aLocationInstanceOverrides[static_cast<int>(eDebrisLocationZone::COUNT)];

    static void SaveDefaultConfig(void* filePtr);
    static void LoadConfig(const char* iniPath);

    static eDebrisLocationZone ResolveLocationZone(eBiomeZone biome, unsigned char surfaceType);
    static const DebrisSpawnWeights& GetLocationWeights(eDebrisLocationZone zone);
    static int GetEffectiveInstanceCount(eBiomeZone biome, unsigned char surfaceType);
    static int GetMaxConfiguredInstanceCap();
};
