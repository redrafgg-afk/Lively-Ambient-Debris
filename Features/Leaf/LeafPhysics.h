#pragma once
#include "LeafParticle.h"

class CLeafPhysics {
public:
    static void DispatchEventDrivenActivations(float currentTime, const CVector& activeWindVec);
    static void UpdateAirborne(CLeaf& leaf, float dt, float currentTime, int index, unsigned int frameCount, const CVector& activeWindVec, float canopyDriftScale, float distToPlayerSq, bool allowRaycast);
    static void UpdateWaterDrift(CLeaf& leaf, float dt, float currentTime, int index, const CVector& activeWindVec, bool allowRaycast);
    static void UpdateAttached(CLeaf& leaf, float dt, float currentTime, int index, const CVector& activeWindVec);
};
