#pragma once
#include "LeafTypes.h"
#include "LeafParticle.h"
#include "../../Environment/SurfaceScanner.h"

class CVehicle;
class CPed;

class CLeafSystem {
public:
    static CLeaf aLeaves[MAX_LEAVES_LIMIT];
    static CVector aClusterOffsets[CLUSTER_COUNT];
    static RwTexture* pLeafTexture;
    static RwRaster* pProcRaster;
    static RwTexture* aDecalTextures[16];
    static RwRaster* aDecalRasters[16];
    static bool bInitialized;
    static unsigned int nFrameCounter;
    static CVector vecPrevPlayerPos;
    static LeafEnvironmentState sEnv;

    static bool bDynamicQuotaScaling;
    static int nEffectiveQuota;
    static float fSmoothedFrameTime;
    static float fRaycastTokens;
    static float fRespawnTokens;
    static bool TryConsumeRaycastToken();

    // Segregated Active Lists (O(1) swap-remove)
    static int aAirborneList[MAX_LEAVES_LIMIT];
    static int nAirborneCount;
    static int aWaterList[MAX_LEAVES_LIMIT];
    static int nWaterCount;
    static int aDormantList[MAX_LEAVES_LIMIT];
    static int nDormantCount;
    static int aAttachedList[MAX_LEAVES_LIMIT];
    static int nAttachedCount;

    // Deferred Respawn Ring Queue
    static int aRespawnQueue[MAX_LEAVES_LIMIT];
    static bool aInRespawnQueue[MAX_LEAVES_LIMIT];
    static int nRespawnHead;
    static int nRespawnTail;
    static int nRespawnCount;

    // Round-Robin Raycast Cursor
    static int nRaycastCursor;

    // Uniform Spatial Grid & Ground Cache
    static int aSpatialCellHeads[SPATIAL_GRID_CELLS];
    static GroundSpatialCacheEntry aGroundCache[SPATIAL_GRID_CELLS];
    static int nGridOriginCellX;
    static int nGridOriginCellY;

    // Pre-filtered Visible Particle Lists (Cutout vs Alpha-Blended)
    static VisibleParticleEntry aVisibleCutout[MAX_LEAVES_LIMIT];
    static int nVisibleCutoutCount;
    static VisibleParticleEntry aVisibleAlpha[MAX_LEAVES_LIMIT];
    static int nVisibleAlphaCount;
    static unsigned int nLastVisibilityPassFrame;

    // Cached World Triggers & Lights
    static ActiveExplosionWave aExplosions[8];
    static int nExplosionCount;
    static CachedHeadlight aHeadlights[8];
    static int nHeadlightCount;

    static int nInstanceCount;
    static float fForce;
    static float fGravity;
    static float fUpForce;
    static int nMaxTriggerPeds;
    static int nMaxTriggerVehicles;
    static LeafTriggerSource aActivePeds[MAX_TRIGGER_PEDS_CAP];
    static int nActivePedCount;
    static LeafTriggerSource aActiveVehs[MAX_TRIGGER_VEHS_CAP];
    static int nActiveVehCount;

    // Nearest entity candidate cache for attachment (populated 1x per frame)
    static constexpr int MAX_ATTACH_CACHE = 16;
    static CVehicle* aAttachVehCache[MAX_ATTACH_CACHE];
    static int nAttachVehCacheCount;
    static CPed* aAttachPedCache[MAX_ATTACH_CACHE];
    static int nAttachPedCacheCount;

    static float fTriggerChance;
    static float fVehicleLiftChance;
    static float fVehicleForce;
    static float fVehicleRadius;
    static float fFriction;
    static float fRadius;

    // Entity Attachment Configuration
    static bool bAttachToPeds;
    static bool bAttachToVehicles;
    static float fDryAttachChance;
    static float fDryAttachDuration;
    static float fWetAttachChance;
    static float fWetAttachDuration;

    static float fSpawnHeight;
    static float fPositionRange;
    static float fScaleMin;
    static float fScaleMax;
    static float fClumpRatio;
    static float fClumpRadius;
    static float fDrawDistance;
    static float fSpawnBufferDistance;
    static float fMinCameraSpawnDist;
    static float fFadeInDuration;
    static float fFadeOutDuration;
    static bool bSnapToGroundOnStart;
    static bool bFlightCanopyBonus;
    static bool bIsSystemSuppressed;
    static bool bIsCamCovered;
    static float fGroundZPadding;
    static float fUnderwaterGroundZPadding;

    static CVector vecCamVelocity;
    static float fCamHorizSpeed;

    // Leaf Distribution & Biome/Surface Spawn Percentages
    static float fCanopyLeafPct;
    static float fGroundLeafPct;
    static DebrisSpawnWeights sWeightsDesert;
    static DebrisSpawnWeights sWeightsForest;
    static DebrisSpawnWeights sWeightsCityNatural;
    static DebrisSpawnWeights sWeightsCityUrban;

    static void SaveDefaultConfig(void* filePtr);
    static void LoadConfig(const char* iniPath);
    static void CreateProceduralAtlasTexture();
    static void Init(const char* iniPath);
    static void Shutdown();
    static void Update(float baseDt, float currentTime);
    static void Render();

    // Weather & Attachment Helpers
    static bool IsWetWeather() { return sEnv.isWetWeather; }
    static float GetActiveAttachChance() { return sEnv.isWetWeather ? fWetAttachChance : fDryAttachChance; }
    static float GetActiveAttachDuration() { return sEnv.isWetWeather ? fWetAttachDuration : fDryAttachDuration; }

    // State & Spatial Management Helpers
    static void SetLeafState(int leafIdx, eLeafState newState);
    static void UpdateLeafSpatialCell(int leafIdx);
    static void RemoveLeafFromSpatialCell(int leafIdx);
    static void EnqueueRespawn(int leafIdx);
    static void ProcessRespawnQueue(const CVector& playerPos, const CVector& windVec, float currentTime, int maxPerFrame);
    static bool QueryGroundCached(float x, float y, float refZ, float currentTime, bool allowRaycast, GroundSampleResult& outGround, bool& outOverWater, float upOffset = 1.25f, bool* outHasCeiling = nullptr);
};
