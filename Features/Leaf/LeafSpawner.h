#pragma once
#include "LeafParticle.h"
#include "../../Environment/SurfaceScanner.h"

class CLeafSpawner {
public:
    static void AssignTypeForLocation(CLeaf& leaf, eBiomeZone biome, unsigned char surfaceType, bool isTreeLeaf);
    static void SpawnInitial(CLeaf& leaf, const CVector& centerPos, int index, bool isTreeLeaf, bool snapToGround);
    static void Respawn(CLeaf& leaf, const CVector& playerPos, int index, const CVector& activeWindVec, float currentTime);
};
