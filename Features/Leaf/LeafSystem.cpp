#include "LeafSystem.h"
#include "LeafConfig.h"
#include "LeafAtlasGenerator.h"
#include "LeafSpawner.h"
#include "LeafPhysics.h"
#include "LeafRenderer.h"
#include "LeafLightTracker.h"
#include "../../Core/MathUtils.h"
#include "../../Environment/WindSystem.h"
#include "../../Environment/SurfaceScanner.h"

#include "CTimer.h"
#include "CCamera.h"
#include "CPools.h"
#include "CClock.h"
#include "CWeather.h"
#include "CExplosion.h"
#include "CWorld.h"
#include "CWaterLevel.h"
#include "CGame.h"
#include "common.h"

#include <cstring>
#include <cmath>

CLeaf CLeafSystem::aLeaves[MAX_LEAVES_LIMIT];
CVector CLeafSystem::aClusterOffsets[CLUSTER_COUNT];
RwTexture* CLeafSystem::pLeafTexture = nullptr;
RwRaster* CLeafSystem::pProcRaster = nullptr;
RwTexture* CLeafSystem::aDecalTextures[16] = { nullptr };
RwRaster* CLeafSystem::aDecalRasters[16] = { nullptr };
bool CLeafSystem::bInitialized = false;
unsigned int CLeafSystem::nFrameCounter = 0;
CVector CLeafSystem::vecPrevPlayerPos = CVector(0.0f, 0.0f, 0.0f);
LeafEnvironmentState CLeafSystem::sEnv;

bool CLeafSystem::bDynamicQuotaScaling = true;
int CLeafSystem::nEffectiveQuota = 850;
float CLeafSystem::fSmoothedFrameTime = 0.0167f;
float CLeafSystem::fRaycastTokens = 16.0f;
float CLeafSystem::fRespawnTokens = 16.0f;

bool CLeafSystem::TryConsumeRaycastToken() {
    if (fRaycastTokens >= 1.0f) {
        fRaycastTokens -= 1.0f;
        return true;
    }
    return false;
}

// Active Lists
int CLeafSystem::aAirborneList[MAX_LEAVES_LIMIT];
int CLeafSystem::nAirborneCount = 0;
int CLeafSystem::aWaterList[MAX_LEAVES_LIMIT];
int CLeafSystem::nWaterCount = 0;
int CLeafSystem::aDormantList[MAX_LEAVES_LIMIT];
int CLeafSystem::nDormantCount = 0;
int CLeafSystem::aAttachedList[MAX_LEAVES_LIMIT];
int CLeafSystem::nAttachedCount = 0;

// Deferred Respawn Queue
int CLeafSystem::aRespawnQueue[MAX_LEAVES_LIMIT];
bool CLeafSystem::aInRespawnQueue[MAX_LEAVES_LIMIT];
int CLeafSystem::nRespawnHead = 0;
int CLeafSystem::nRespawnTail = 0;
int CLeafSystem::nRespawnCount = 0;

int CLeafSystem::nRaycastCursor = 0;

// Spatial Grid & Ground Cache
int CLeafSystem::aSpatialCellHeads[SPATIAL_GRID_CELLS];
GroundSpatialCacheEntry CLeafSystem::aGroundCache[SPATIAL_GRID_CELLS];
int CLeafSystem::nGridOriginCellX = 0;
int CLeafSystem::nGridOriginCellY = 0;

// Visible Lists
VisibleParticleEntry CLeafSystem::aVisibleCutout[MAX_LEAVES_LIMIT];
int CLeafSystem::nVisibleCutoutCount = 0;
VisibleParticleEntry CLeafSystem::aVisibleAlpha[MAX_LEAVES_LIMIT];
int CLeafSystem::nVisibleAlphaCount = 0;
unsigned int CLeafSystem::nLastVisibilityPassFrame = 0xFFFFFFFFu;

// Cached World Triggers & Lights
ActiveExplosionWave CLeafSystem::aExplosions[8];
int CLeafSystem::nExplosionCount = 0;
CachedHeadlight CLeafSystem::aHeadlights[8];
int CLeafSystem::nHeadlightCount = 0;

int CLeafSystem::nInstanceCount = 850;
float CLeafSystem::fForce = 75.0f;
float CLeafSystem::fGravity = 10.0f;
float CLeafSystem::fUpForce = 1.65f;
int CLeafSystem::nMaxTriggerPeds = 5;
int CLeafSystem::nMaxTriggerVehicles = 4;
LeafTriggerSource CLeafSystem::aActivePeds[MAX_TRIGGER_PEDS_CAP];
int CLeafSystem::nActivePedCount = 0;
LeafTriggerSource CLeafSystem::aActiveVehs[MAX_TRIGGER_VEHS_CAP];
int CLeafSystem::nActiveVehCount = 0;

CVehicle* CLeafSystem::aAttachVehCache[CLeafSystem::MAX_ATTACH_CACHE] = { nullptr };
int CLeafSystem::nAttachVehCacheCount = 0;
CPed* CLeafSystem::aAttachPedCache[CLeafSystem::MAX_ATTACH_CACHE] = { nullptr };
int CLeafSystem::nAttachPedCacheCount = 0;

float CLeafSystem::fTriggerChance = 0.48f;
float CLeafSystem::fVehicleLiftChance = 0.58f;
float CLeafSystem::fVehicleForce = 95.0f;
float CLeafSystem::fVehicleRadius = 5.5f;
float CLeafSystem::fFriction = 0.50f;
float CLeafSystem::fRadius = 3.0f;

// Entity Attachment Configuration
bool CLeafSystem::bAttachToPeds = true;
bool CLeafSystem::bAttachToVehicles = true;
float CLeafSystem::fDryAttachChance = 0.35f;
float CLeafSystem::fDryAttachDuration = 6.5f;
float CLeafSystem::fWetAttachChance = 0.65f;
float CLeafSystem::fWetAttachDuration = 14.0f;

float CLeafSystem::fSpawnHeight = 15.0f;
float CLeafSystem::fPositionRange = 32.0f;
float CLeafSystem::fScaleMin = 0.065f;
float CLeafSystem::fScaleMax = 0.125f;
float CLeafSystem::fClumpRatio = 0.65f;
float CLeafSystem::fClumpRadius = 3.8f;
float CLeafSystem::fDrawDistance = 46.0f;
float CLeafSystem::fSpawnBufferDistance = 8.0f;
float CLeafSystem::fMinCameraSpawnDist = 6.5f;
float CLeafSystem::fFadeInDuration = 0.75f;
float CLeafSystem::fFadeOutDuration = 0.65f;
bool CLeafSystem::bSnapToGroundOnStart = true;
bool CLeafSystem::bFlightCanopyBonus = true;
bool CLeafSystem::bIsSystemSuppressed = false;
bool CLeafSystem::bIsCamCovered = false;
float CLeafSystem::fGroundZPadding = kGroundZPadding;
float CLeafSystem::fUnderwaterGroundZPadding = kUnderwaterGroundZPadding;

CVector CLeafSystem::vecCamVelocity = CVector(0.0f, 0.0f, 0.0f);
float CLeafSystem::fCamHorizSpeed = 0.0f;

float CLeafSystem::fCanopyLeafPct = 12.0f;
float CLeafSystem::fGroundLeafPct = 88.0f;

// Order: Leaf, Newspaper, PlasticBag, CanCap, GravelBrick, CigaretteNail, GlassShard, Feather, Tumbleweed, Insect, PollenDust
DebrisSpawnWeights CLeafSystem::sWeightsDesert = { { 15.0f, 0.0f, 0.0f, 0.0f, 30.0f, 6.5f, 0.0f, 0.0f, 3.0f, 1.5f, 44.0f } };
DebrisSpawnWeights CLeafSystem::sWeightsForest = { { 64.0f, 0.0f, 0.0f, 0.0f,  6.0f, 0.0f, 0.0f, 8.0f, 0.0f, 6.0f, 16.0f } };
DebrisSpawnWeights CLeafSystem::sWeightsCityNatural = { { 62.0f, 7.0f, 0.0f, 0.0f,  0.0f, 0.0f, 0.0f, 9.0f, 0.0f, 5.5f, 16.5f } };
DebrisSpawnWeights CLeafSystem::sWeightsCityUrban = { { 47.0f, 6.0f, 3.0f, 2.5f, 13.0f, 4.0f, 1.5f, 7.0f, 0.0f, 2.0f, 14.0f } };

namespace {
    unsigned int s_PrevExplosionCounter[16] = { 0 };

    inline int WorldToCellCoord(float v) {
        return static_cast<int>(std::floor(v * SPATIAL_INV_CELL_SIZE));
    }

    inline int GetSpatialBucketIndex(int worldCellX, int worldCellY) {
        int lx = (worldCellX - CLeafSystem::nGridOriginCellX) & (SPATIAL_GRID_DIM - 1);
        int ly = (worldCellY - CLeafSystem::nGridOriginCellY) & (SPATIAL_GRID_DIM - 1);
        return (ly * SPATIAL_GRID_DIM) + lx;
    }

    inline bool QueryWaterHeightLocal(float x, float y, float refZ, float& outWaterZ) {
        float waterZ = 0.0f;
        if (CWaterLevel::GetWaterLevelNoWaves(x, y, refZ, &waterZ)) {
            outWaterZ = waterZ;
            return true;
        }
        if (CLeafSystem::sEnv.camWaterZ != 0.0f && CWaterLevel::GetWaterLevelNoWaves(x, y, CLeafSystem::sEnv.camWaterZ, &waterZ)) {
            outWaterZ = waterZ;
            return true;
        }
        if (CWaterLevel::GetWaterLevelNoWaves(x, y, 0.0f, &waterZ)) {
            outWaterZ = waterZ;
            return true;
        }
        outWaterZ = 0.0f;
        return false;
    }

    void ResetAllSpatialLinks() {
        std::memset(CLeafSystem::aSpatialCellHeads, -1, sizeof(CLeafSystem::aSpatialCellHeads));
        for (int i = 0; i < MAX_LEAVES_LIMIT; ++i) {
            CLeafSystem::aLeaves[i].m_nSpatialCell = -1;
            CLeafSystem::aLeaves[i].m_nNextInCell = -1;
            CLeafSystem::aLeaves[i].m_nPrevInCell = -1;
        }
    }
}

void CLeafSystem::SaveDefaultConfig(void* filePtr) {
    CLeafConfig::SaveDefaultConfig(filePtr);
}

void CLeafSystem::LoadConfig(const char* iniPath) {
    CLeafConfig::LoadConfig(iniPath);
}

void CLeafSystem::CreateProceduralAtlasTexture() {
    pLeafTexture = CLeafAtlasGenerator::CreateProceduralAtlasTexture(pProcRaster);
    if (pProcRaster) {
        CLeafAtlasGenerator::CreateSingleDecalTextures(pProcRaster, aDecalTextures, aDecalRasters);
    }
}

void CLeafSystem::SetLeafState(int leafIdx, eLeafState newState) {
    if (leafIdx < 0 || leafIdx >= MAX_LEAVES_LIMIT) return;

    CLeaf& leaf = aLeaves[leafIdx];
    eLeafState oldState = leaf.m_nState;
    if (oldState == newState && (newState == eLeafState::INACTIVE_RESPAWN || leaf.m_nStateListPos >= 0)) return;

    if (leaf.m_nStateListPos >= 0) {
        int pos = leaf.m_nStateListPos;
        if (oldState == eLeafState::AIRBORNE && nAirborneCount > 0 && pos < nAirborneCount && aAirborneList[pos] == leafIdx) {
            int lastIdx = aAirborneList[--nAirborneCount];
            aAirborneList[pos] = lastIdx;
            if (lastIdx >= 0 && lastIdx < MAX_LEAVES_LIMIT) aLeaves[lastIdx].m_nStateListPos = pos;
        }
        else if (oldState == eLeafState::WATER_DRIFT && nWaterCount > 0 && pos < nWaterCount && aWaterList[pos] == leafIdx) {
            int lastIdx = aWaterList[--nWaterCount];
            aWaterList[pos] = lastIdx;
            if (lastIdx >= 0 && lastIdx < MAX_LEAVES_LIMIT) aLeaves[lastIdx].m_nStateListPos = pos;
        }
        else if (oldState == eLeafState::DORMANT_GROUND && nDormantCount > 0 && pos < nDormantCount && aDormantList[pos] == leafIdx) {
            int lastIdx = aDormantList[--nDormantCount];
            aDormantList[pos] = lastIdx;
            if (lastIdx >= 0 && lastIdx < MAX_LEAVES_LIMIT) aLeaves[lastIdx].m_nStateListPos = pos;
        }
        else if (oldState == eLeafState::ATTACHED_ENTITY && nAttachedCount > 0 && pos < nAttachedCount && aAttachedList[pos] == leafIdx) {
            int lastIdx = aAttachedList[--nAttachedCount];
            aAttachedList[pos] = lastIdx;
            if (lastIdx >= 0 && lastIdx < MAX_LEAVES_LIMIT) aLeaves[lastIdx].m_nStateListPos = pos;
        }
        leaf.m_nStateListPos = -1;
    }

    leaf.m_nState = newState;
    leaf.m_fSleepTimer = 0.0f;
    leaf.m_fSimAccumDt = 0.0f;

    if (newState == eLeafState::AIRBORNE && nAirborneCount < MAX_LEAVES_LIMIT) {
        leaf.m_nStateListPos = nAirborneCount;
        aAirborneList[nAirborneCount++] = leafIdx;
    }
    else if (newState == eLeafState::WATER_DRIFT && nWaterCount < MAX_LEAVES_LIMIT) {
        leaf.m_nStateListPos = nWaterCount;
        aWaterList[nWaterCount++] = leafIdx;
    }
    else if (newState == eLeafState::DORMANT_GROUND && nDormantCount < MAX_LEAVES_LIMIT) {
        leaf.m_nStateListPos = nDormantCount;
        aDormantList[nDormantCount++] = leafIdx;
    }
    else if (newState == eLeafState::ATTACHED_ENTITY && nAttachedCount < MAX_LEAVES_LIMIT) {
        leaf.m_nStateListPos = nAttachedCount;
        aAttachedList[nAttachedCount++] = leafIdx;
    }
    else {
        leaf.m_nStateListPos = -1;
    }
}

void CLeafSystem::RemoveLeafFromSpatialCell(int leafIdx) {
    if (leafIdx < 0 || leafIdx >= MAX_LEAVES_LIMIT) return;

    CLeaf& leaf = aLeaves[leafIdx];
    int cell = leaf.m_nSpatialCell;
    int prevIdx = leaf.m_nPrevInCell;
    int nextIdx = leaf.m_nNextInCell;

    if (cell >= 0 && cell < SPATIAL_GRID_CELLS) {
        if (prevIdx >= 0 && prevIdx < MAX_LEAVES_LIMIT && prevIdx != leafIdx) {
            if (aLeaves[prevIdx].m_nNextInCell == leafIdx) {
                aLeaves[prevIdx].m_nNextInCell = (nextIdx != leafIdx) ? nextIdx : -1;
            }
        }
        else if (aSpatialCellHeads[cell] == leafIdx) {
            aSpatialCellHeads[cell] = (nextIdx != leafIdx) ? nextIdx : -1;
        }

        if (nextIdx >= 0 && nextIdx < MAX_LEAVES_LIMIT && nextIdx != leafIdx) {
            if (aLeaves[nextIdx].m_nPrevInCell == leafIdx) {
                aLeaves[nextIdx].m_nPrevInCell = (prevIdx != leafIdx) ? prevIdx : -1;
            }
        }
    }

    leaf.m_nSpatialCell = -1;
    leaf.m_nNextInCell = -1;
    leaf.m_nPrevInCell = -1;
}

void CLeafSystem::UpdateLeafSpatialCell(int leafIdx) {
    if (leafIdx < 0 || leafIdx >= MAX_LEAVES_LIMIT) return;

    CLeaf& leaf = aLeaves[leafIdx];
    if (leaf.m_nState == eLeafState::INACTIVE_RESPAWN) {
        RemoveLeafFromSpatialCell(leafIdx);
        return;
    }

    int wx = WorldToCellCoord(leaf.m_vecPos.x);
    int wy = WorldToCellCoord(leaf.m_vecPos.y);
    int newCell = GetSpatialBucketIndex(wx, wy);
    if (newCell < 0 || newCell >= SPATIAL_GRID_CELLS) return;

    if (newCell == leaf.m_nSpatialCell) return;

    RemoveLeafFromSpatialCell(leafIdx);

    int headIdx = aSpatialCellHeads[newCell];
    if (headIdx == leafIdx) {
        leaf.m_nSpatialCell = newCell;
        leaf.m_nPrevInCell = -1;
        return;
    }

    leaf.m_nSpatialCell = newCell;
    leaf.m_nPrevInCell = -1;
    leaf.m_nNextInCell = (headIdx >= 0 && headIdx < MAX_LEAVES_LIMIT) ? headIdx : -1;
    if (leaf.m_nNextInCell >= 0) {
        aLeaves[leaf.m_nNextInCell].m_nPrevInCell = leafIdx;
    }
    aSpatialCellHeads[newCell] = leafIdx;
}

void CLeafSystem::EnqueueRespawn(int leafIdx) {
    if (leafIdx < 0 || leafIdx >= MAX_LEAVES_LIMIT) return;
    if (aInRespawnQueue[leafIdx] || nRespawnCount >= MAX_LEAVES_LIMIT) return;

    aInRespawnQueue[leafIdx] = true;
    SetLeafState(leafIdx, eLeafState::INACTIVE_RESPAWN);
    RemoveLeafFromSpatialCell(leafIdx);

    aRespawnQueue[nRespawnTail] = leafIdx;
    nRespawnTail = (nRespawnTail + 1) % MAX_LEAVES_LIMIT;
    ++nRespawnCount;
}

void CLeafSystem::ProcessRespawnQueue(const CVector& playerPos, const CVector& windVec, float currentTime, int maxPerFrame) {
    if (maxPerFrame <= 0) return;
    int processed = 0;
    while (nRespawnCount > 0 && processed < maxPerFrame) {
        if (nRespawnHead < 0 || nRespawnHead >= MAX_LEAVES_LIMIT) nRespawnHead = 0;
        int leafIdx = aRespawnQueue[nRespawnHead];
        nRespawnHead = (nRespawnHead + 1) % MAX_LEAVES_LIMIT;
        --nRespawnCount;

        if (leafIdx < 0 || leafIdx >= MAX_LEAVES_LIMIT) continue;
        aInRespawnQueue[leafIdx] = false;

        if (leafIdx < nEffectiveQuota) {
            CLeafSpawner::Respawn(aLeaves[leafIdx], playerPos, leafIdx, windVec, currentTime);
            UpdateLeafSpatialCell(leafIdx);
        }
        ++processed;
    }
    if (nRespawnCount == 0) {
        nRespawnHead = 0;
        nRespawnTail = 0;
    }
}

bool CLeafSystem::QueryGroundCached(float x, float y, float refZ, float currentTime, bool allowRaycast, GroundSampleResult& outGround, bool& outOverWater, float upOffset, bool* outHasCeiling) {
    if (outHasCeiling) *outHasCeiling = false;

    int wx = WorldToCellCoord(x);
    int wy = WorldToCellCoord(y);
    int bucket = GetSpatialBucketIndex(wx, wy);
    GroundSpatialCacheEntry& entry = aGroundCache[bucket];

    float cacheAge = currentTime - entry.timestamp;
    float heightDiff = std::fabs(entry.groundZ - refZ);
    bool cacheValid = (entry.worldCellX == wx && entry.worldCellY == wy &&
        cacheAge >= 0.0f && cacheAge < 2.5f &&
        heightDiff < 4.5f);

    bool identicalRecentSample = cacheValid && (cacheAge < 0.65f) && (heightDiff < 1.50f);

    if (cacheValid && (!allowRaycast || identicalRecentSample)) {
        outGround.bValid = !entry.overWater;
        outGround.fGroundZ = entry.groundZ;
        outGround.vecNormal = entry.normal;
        outGround.nSurfaceType = entry.surfaceType;
        outGround.fShade01 = static_cast<float>(entry.shade) * (1.0f / 255.0f);
        outOverWater = entry.overWater;
        if (outHasCeiling) *outHasCeiling = entry.hasCeiling;
        return outGround.bValid;
    }

    if (allowRaycast && TryConsumeRaycastToken()) {
        float waterZ = 0.0f;
        bool hasWater = QueryWaterHeightLocal(x, y, refZ, waterZ);
        bool sampledCeiling = false;

        if (CSurfaceScanner::SampleGround(x, y, refZ, upOffset, 65.0f, outGround, true, false, &sampledCeiling, false)) {
            outOverWater = hasWater && (outGround.fGroundZ <= waterZ - 0.02f);
            if (outHasCeiling) *outHasCeiling = sampledCeiling;
            entry.worldCellX = wx;
            entry.worldCellY = wy;
            entry.timestamp = currentTime;
            entry.groundZ = outGround.fGroundZ;
            entry.normal = outGround.vecNormal;
            entry.surfaceType = outGround.nSurfaceType;
            entry.shade = static_cast<unsigned char>(outGround.fShade01 * 255.0f);
            entry.overWater = outOverWater;
            entry.hasCeiling = sampledCeiling;
            return true;
        }
        else {
            outGround.bValid = false;
            outGround.fGroundZ = hasWater ? (waterZ - 45.0f) : 0.002f;
            outGround.vecNormal = CVector(0.0f, 0.0f, 1.0f);
            outGround.nSurfaceType = 0;
            outGround.fShade01 = 0.85f;
            outOverWater = hasWater;

            entry.worldCellX = wx;
            entry.worldCellY = wy;
            entry.timestamp = currentTime;
            entry.groundZ = outGround.fGroundZ;
            entry.normal = CVector(0.0f, 0.0f, 1.0f);
            entry.surfaceType = 0;
            entry.shade = 216;
            entry.overWater = outOverWater;
            entry.hasCeiling = false;
            return false;
        }
    }

    if (cacheValid) {
        outGround.bValid = !entry.overWater;
        outGround.fGroundZ = entry.groundZ;
        outGround.vecNormal = entry.normal;
        outGround.nSurfaceType = entry.surfaceType;
        outGround.fShade01 = static_cast<float>(entry.shade) * (1.0f / 255.0f);
        outOverWater = entry.overWater;
        if (outHasCeiling) *outHasCeiling = entry.hasCeiling;
        return outGround.bValid;
    }

    return false;
}

void CLeafSystem::Init(const char* iniPath) {
    if (bInitialized) return;

    LoadConfig(iniPath);
    CreateProceduralAtlasTexture();

    nAirborneCount = 0;
    nWaterCount = 0;
    nDormantCount = 0;
    nAttachedCount = 0;
    nRespawnHead = 0;
    nRespawnTail = 0;
    nRespawnCount = 0;
    nRaycastCursor = 0;

    fRaycastTokens = 16.0f;
    fRespawnTokens = 16.0f;

    for (int i = 0; i < SPATIAL_GRID_CELLS; ++i) {
        aSpatialCellHeads[i] = -1;
        aGroundCache[i].worldCellX = 0x7FFFFFFF;
        aGroundCache[i].worldCellY = 0x7FFFFFFF;
        aGroundCache[i].timestamp = -100.0f;
        aGroundCache[i].hasCeiling = false;
    }

    for (int c = 0; c < CLUSTER_COUNT; ++c) {
        float angle = (6.283185f / static_cast<float>(CLUSTER_COUNT)) * c + RandomFloat(-0.3f, 0.3f);
        float dist = RandomFloat(fPositionRange * 0.25f, fPositionRange * 0.75f);
        aClusterOffsets[c] = CVector(FastCos(angle) * dist, FastSin(angle) * dist, 0.0f);
    }

    CPlayerPed* player = FindPlayerPed();
    CVector camPos = TheCamera.GetPosition();
    CVector startPos = (camPos.MagnitudeSqr() > 1.0f)
        ? camPos
        : (player ? player->GetPosition() : CVector(0.0f, 0.0f, 10.0f));

    vecPrevPlayerPos = player ? player->GetPosition() : startPos;
    nGridOriginCellX = WorldToCellCoord(startPos.x) - (SPATIAL_GRID_DIM / 2);
    nGridOriginCellY = WorldToCellCoord(startPos.y) - (SPATIAL_GRID_DIM / 2);

    GroundSampleResult initGround{};
    bool initCovered = false;
    bool initHasG = CSurfaceScanner::SampleGround(startPos.x, startPos.y, startPos.z, 1.25f, 65.0f, initGround, true, false, &initCovered, true);
    if (!initCovered) {
        // Top-down ceiling probe directly above camera (startZ > endZ required by GTA:SA ProcessVerticalLine)
        CColPoint ceilCol;
        CEntity* ceilEnt = nullptr;
        initCovered = CWorld::ProcessVerticalLine(
            CVector(startPos.x, startPos.y, startPos.z + 32.0f),
            startPos.z + 0.35f,
            ceilCol,
            ceilEnt,
            true,  // buildings
            false, // vehicles
            false, // peds
            true,  // objects
            false, // dummies
            false, // doSeeThroughCheck
            nullptr
        );
    }
    bIsCamCovered = initCovered;

    eBiomeZone initBiome = CSurfaceScanner::DetectBiome(startPos);
    unsigned char initSurfType = initHasG ? initGround.nSurfaceType : 0;
    int maxPoolCap = ClampInt(CLeafConfig::GetMaxConfiguredInstanceCap(), 0, MAX_LEAVES_LIMIT);
    int initActiveCount = ClampInt(CLeafConfig::GetEffectiveInstanceCount(initBiome, initSurfType), 0, MAX_LEAVES_LIMIT);
    nEffectiveQuota = initActiveCount;

    float totalLeafSplit = fCanopyLeafPct + fGroundLeafPct;
    float canopyRatio = (totalLeafSplit > 0.001f) ? (fCanopyLeafPct / totalLeafSplit) : 0.12f;
    int canopyLeafCount = static_cast<int>(std::round(static_cast<float>(maxPoolCap) * canopyRatio));
    if (fCanopyLeafPct > 0.0f && canopyLeafCount < 1 && maxPoolCap > 0) canopyLeafCount = 1;
    if (canopyLeafCount > maxPoolCap) canopyLeafCount = maxPoolCap;

    for (int i = 0; i < MAX_LEAVES_LIMIT; ++i) {
        aInRespawnQueue[i] = false;
        aLeaves[i].m_nRngState = 0x9E3779B9u ^ (static_cast<uint32_t>(i + 1) * 2654435761u);
        aLeaves[i].m_vecForward = CVector(1.0f, 0.0f, 0.0f);
        aLeaves[i].m_vecUp = CVector(0.0f, 0.0f, 1.0f);
        aLeaves[i].m_bIsTreeLeaf = (i < canopyLeafCount);
        aLeaves[i].m_nState = eLeafState::INACTIVE_RESPAWN;
        aLeaves[i].m_nStateListPos = -1;
        aLeaves[i].m_nSpatialCell = -1;
        aLeaves[i].m_nNextInCell = -1;
        aLeaves[i].m_nPrevInCell = -1;
        aLeaves[i].m_nClusterId = CLUSTER_COUNT;
    }

    for (int i = 0; i < initActiveCount; ++i) {
        CLeafSpawner::SpawnInitial(aLeaves[i], startPos, i, aLeaves[i].m_bIsTreeLeaf, bSnapToGroundOnStart);
        UpdateLeafSpatialCell(i);
    }

    CLeafLightTracker::Init();
    bInitialized = true;
}

void CLeafSystem::Shutdown() {
    if (!bInitialized) return;

    CLeafLightTracker::Shutdown();

    for (int i = 0; i < 16; ++i) {
        if (aDecalTextures[i]) {
            RwTextureDestroy(aDecalTextures[i]);
            aDecalTextures[i] = nullptr;
            aDecalRasters[i] = nullptr;
        }
    }

    if (pLeafTexture) {
        RwTextureDestroy(pLeafTexture);
        pLeafTexture = nullptr;
        pProcRaster = nullptr;
    }
    bInitialized = false;
}

void CLeafSystem::Update(float baseDt, float currentTime) {
    if (!bInitialized) return;

    CPlayerPed* player = FindPlayerPed();
    CVector camPos = TheCamera.GetPosition();
    if (camPos.MagnitudeSqr() < 1.0f) return;

    bool isInterior = (CGame::currArea != 0) || (player && player->m_nAreaCode != 0);
    if (isInterior) {
        bIsSystemSuppressed = true;
        return;
    }

    sEnv.camHasWater = QueryWaterHeightLocal(camPos.x, camPos.y, camPos.z, sEnv.camWaterZ);
    sEnv.camUnderwater = sEnv.camHasWater && (camPos.z < sEnv.camWaterZ);

    float safeDt = (baseDt > 0.0005f) ? baseDt : 0.0005f;
    fRaycastTokens = ClampFloat(fRaycastTokens + 540.0f * safeDt, 0.0f, 16.0f);

    GroundSampleResult camGround{};
    bool camHasG = false;
    {
        static CVector s_LastCamProbePos(0.0f, 0.0f, 0.0f);
        static GroundSampleResult s_CachedCamGround{};
        static bool s_CachedCamHasG = false;
        static bool s_CachedCamHasCeiling = false;
        static float s_CamProbeTimer = 0.0f;

        s_CamProbeTimer -= safeDt;
        float camProbeMoveSq = (camPos - s_LastCamProbePos).MagnitudeSqr();
        if (camProbeMoveSq > 5.06f || s_CamProbeTimer <= 0.0f) {
            bool hasCeiling = false;
            s_CachedCamHasG = CSurfaceScanner::SampleGround(camPos.x, camPos.y, camPos.z, 1.25f, 65.0f, s_CachedCamGround, true, false, &hasCeiling, true);
            if (!hasCeiling) {
                // Top-down ceiling probe directly above camera (startZ > endZ required by GTA:SA ProcessVerticalLine)
                CColPoint ceilCol;
                CEntity* ceilEnt = nullptr;
                hasCeiling = CWorld::ProcessVerticalLine(
                    CVector(camPos.x, camPos.y, camPos.z + 32.0f),
                    camPos.z + 0.35f,
                    ceilCol,
                    ceilEnt,
                    true,  // buildings
                    false, // vehicles
                    false, // peds
                    true,  // objects
                    false, // dummies
                    false, // doSeeThroughCheck
                    nullptr
                );
            }
            s_CachedCamHasCeiling = hasCeiling;
            s_LastCamProbePos = camPos;
            s_CamProbeTimer = 0.085f; // ~12 Hz delta-time probe cadence
        }
        camGround = s_CachedCamGround;
        camHasG = s_CachedCamHasG;
        bIsCamCovered = s_CachedCamHasCeiling;

        // Open ocean detection: over deep water with no shallow seabed or land detected below
        bool isDeepOpenOcean = (!camHasG) && sEnv.camHasWater && (!sEnv.camUnderwater);
        if (!isDeepOpenOcean && camHasG && sEnv.camHasWater && (sEnv.camWaterZ - camGround.fGroundZ) > 28.0f && !sEnv.camUnderwater) {
            isDeepOpenOcean = true;
        }

        if (isDeepOpenOcean) {
            bIsSystemSuppressed = true;
            return;
        }
        bIsSystemSuppressed = false;

        if (camHasG || sEnv.camHasWater) {
            float surfaceZ = camHasG ? camGround.fGroundZ : sEnv.camWaterZ;
            if (sEnv.camHasWater && sEnv.camWaterZ > surfaceZ) surfaceZ = sEnv.camWaterZ;
            sEnv.camAltAboveGround = camPos.z - surfaceZ;
        }
        else {
            sEnv.camAltAboveGround = 999.0f;
        }

        float flightCanopyCeiling = fSpawnHeight + 8.0f;
        float highSkyCleanAlt = flightCanopyCeiling + 17.0f;
        sEnv.isFlying = (!bIsCamCovered) && (!sEnv.camUnderwater) && (sEnv.camAltAboveGround > 6.5f);

        if (!sEnv.isFlying) {
            // Keep flightKeepRatio at 1.0f when grounded or covered so floor-snapped respawns stay active
            sEnv.flightKeepRatio = 1.0f;
        }
        else if (!bFlightCanopyBonus) {
            sEnv.flightKeepRatio = 0.0f;
        }
        else if (sEnv.camAltAboveGround <= flightCanopyCeiling) {
            // Reduce leaf density during flight canopy bonus mode (capped at 38% of active quota)
            sEnv.flightKeepRatio = 0.38f;
        }
        else if (sEnv.camAltAboveGround < highSkyCleanAlt) {
            float climbT = (sEnv.camAltAboveGround - flightCanopyCeiling) / (highSkyCleanAlt - flightCanopyCeiling);
            float invT = 1.0f - climbT;
            sEnv.flightKeepRatio = 0.38f * (invT * invT * invT);
        }
        else {
            sEnv.flightKeepRatio = 0.0f;
        }
    }

    eBiomeZone camBiome = CSurfaceScanner::DetectBiome(camPos);
    unsigned char camSurfType = camHasG ? camGround.nSurfaceType : 0;
    int activeLocationQuota = ClampInt(CLeafConfig::GetEffectiveInstanceCount(camBiome, camSurfType), 0, MAX_LEAVES_LIMIT);

    CVector playerPos = (player && player->m_matrix != nullptr) ? player->GetPosition() : camPos;
    sEnv.playerPosCache = playerPos;

    static CVector s_PrevCamPos(0.0f, 0.0f, 0.0f);
    static bool s_HasPrevCamPos = false;
    if (!s_HasPrevCamPos) {
        s_PrevCamPos = camPos;
        s_HasPrevCamPos = true;
    }

    CVector camDelta = camPos - s_PrevCamPos;
    float camJumpSq = camDelta.MagnitudeSqr();
    s_PrevCamPos = camPos;

    if (camJumpSq > (fPositionRange * fPositionRange * 0.85f)) {
        vecCamVelocity = CVector(0.0f, 0.0f, 0.0f);
        fCamHorizSpeed = 0.0f;
        nGridOriginCellX = WorldToCellCoord(camPos.x) - (SPATIAL_GRID_DIM / 2);
        nGridOriginCellY = WorldToCellCoord(camPos.y) - (SPATIAL_GRID_DIM / 2);
        ResetAllSpatialLinks();
        int safeQuota = ClampInt(activeLocationQuota, 0, MAX_LEAVES_LIMIT);
        nEffectiveQuota = safeQuota;
        for (int i = 0; i < safeQuota; ++i) {
            CLeafSpawner::SpawnInitial(aLeaves[i], camPos, i, aLeaves[i].m_bIsTreeLeaf, bSnapToGroundOnStart);
            aLeaves[i].m_fFadeAlpha = 1.0f;
            UpdateLeafSpatialCell(i);
        }
        for (int i = safeQuota; i < MAX_LEAVES_LIMIT; ++i) {
            if (aLeaves[i].m_nState != eLeafState::INACTIVE_RESPAWN) {
                SetLeafState(i, eLeafState::INACTIVE_RESPAWN);
                RemoveLeafFromSpatialCell(i);
            }
        }
    }
    else {
        vecCamVelocity = camDelta * (1.0f / safeDt);
        fCamHorizSpeed = std::sqrt(vecCamVelocity.x * vecCamVelocity.x + vecCamVelocity.y * vecCamVelocity.y);
    }

    float playerSpeed = 0.0f;
    if (player && player->m_matrix != nullptr) {
        float playerMoveSq = (playerPos - vecPrevPlayerPos).MagnitudeSqr();
        if (playerMoveSq > 0.0001f) {
            playerSpeed = std::sqrt(playerMoveSq) / safeDt;
        }
    }
    vecPrevPlayerPos = playerPos;

    int newOriginX = WorldToCellCoord(camPos.x) - (SPATIAL_GRID_DIM / 2);
    int newOriginY = WorldToCellCoord(camPos.y) - (SPATIAL_GRID_DIM / 2);

    int prevQuota = nEffectiveQuota;

    if (activeLocationQuota <= 0) {
        nEffectiveQuota = 0;
    }
    else if (bDynamicQuotaScaling) {
        static float s_QuotaAdjustAccum = 0.0f;
        float emaAlpha = ExpDecayAlpha(6.0f, safeDt);
        fSmoothedFrameTime += (baseDt - fSmoothedFrameTime) * emaAlpha;
        s_QuotaAdjustAccum += safeDt;

        if (s_QuotaAdjustAccum >= 0.0333f) {
            int steps = static_cast<int>(s_QuotaAdjustAccum / 0.0333f);
            s_QuotaAdjustAccum -= static_cast<float>(steps) * 0.0333f;

            float targetRatio = (fSmoothedFrameTime > 0.020f) ? 0.80f : 1.00f;
            int minQuota = (activeLocationQuota < 16) ? activeLocationQuota : 16;
            int targetQuota = ClampInt(static_cast<int>(activeLocationQuota * targetRatio), minQuota, MAX_LEAVES_LIMIT);

            if (nEffectiveQuota > targetQuota) {
                nEffectiveQuota -= 4 * steps;
                if (nEffectiveQuota < targetQuota) nEffectiveQuota = targetQuota;
            }
            else if (nEffectiveQuota < targetQuota) {
                nEffectiveQuota += 2 * steps;
                if (nEffectiveQuota > targetQuota) nEffectiveQuota = targetQuota;
            }
        }
        else if (nEffectiveQuota > activeLocationQuota) {
            nEffectiveQuota = activeLocationQuota;
        }
    }
    else {
        nEffectiveQuota = activeLocationQuota;
    }

    if (newOriginX != nGridOriginCellX || newOriginY != nGridOriginCellY) {
        nGridOriginCellX = newOriginX;
        nGridOriginCellY = newOriginY;
        ResetAllSpatialLinks();
        for (int i = 0; i < nAirborneCount; ++i) UpdateLeafSpatialCell(aAirborneList[i]);
        for (int i = 0; i < nWaterCount; ++i) UpdateLeafSpatialCell(aWaterList[i]);
        for (int i = 0; i < nDormantCount; ++i) UpdateLeafSpatialCell(aDormantList[i]);
        for (int i = 0; i < nAttachedCount; ++i) UpdateLeafSpatialCell(aAttachedList[i]);
    }

    if (nEffectiveQuota < prevQuota) {
        for (int i = nEffectiveQuota; i < prevQuota; ++i) {
            SetLeafState(i, eLeafState::INACTIVE_RESPAWN);
            RemoveLeafFromSpatialCell(i);
        }
    }
    else if (nEffectiveQuota > prevQuota) {
        for (int i = prevQuota; i < nEffectiveQuota; ++i) {
            if (aLeaves[i].m_nRngState == 0u) {
                aLeaves[i].m_nRngState = 0x9E3779B9u ^ (static_cast<uint32_t>(i + 1) * 2654435761u);
            }
            if (!aInRespawnQueue[i] && aLeaves[i].m_nState == eLeafState::INACTIVE_RESPAWN) {
                EnqueueRespawn(i);
            }
        }
    }

    float hour = static_cast<float>(CClock::ms_nGameClockHours);
    sEnv.isNightOrDusk = (hour >= 18.0f || hour <= 7.0f);

    short oldW = CWeather::OldWeatherType;
    short newW = CWeather::NewWeatherType;
    bool isRainingWeather = (oldW == WEATHER_RAINY_COUNTRYSIDE || oldW == WEATHER_RAINY_SF ||
                             newW == WEATHER_RAINY_COUNTRYSIDE || newW == WEATHER_RAINY_SF);
    sEnv.isWetWeather = isRainingWeather || (CWeather::Rain > 0.05f) || (CWeather::WetRoads > 0.15f);

    // 1. Scan GTA:SA explosion pool
    nExplosionCount = 0;
    CExplosion* explosionPool = reinterpret_cast<CExplosion*>(0xC88950);
    for (int i = 0; i < 16; ++i) {
        CExplosion& exp = explosionPool[i];
        if (exp.m_nType != 0 && exp.m_nActiveCounter > 0) {
            if (exp.m_nActiveCounter < s_PrevExplosionCounter[i] || s_PrevExplosionCounter[i] == 0) {
                if (nExplosionCount < 8 && (exp.m_vecPosition - camPos).MagnitudeSqr() < 4225.0f) {
                    aExplosions[nExplosionCount++] = { exp.m_vecPosition, 24.0f, 576.0f, 19.5f, 15.5f };
                }
            }
            s_PrevExplosionCounter[i] = exp.m_nActiveCounter;
        }
        else {
            s_PrevExplosionCounter[i] = 0;
        }
    }

    // Normalize GTA:SA per-tick moveSpeed to m/s regardless of high-FPS timestep scaling
    float rawTimeStep = CTimer::ms_fTimeStep;
    float velToMps = (rawTimeStep > 0.001f) ? (50.0f / rawTimeStep) : 50.0f;
    float moveDirNormScale = (rawTimeStep > 0.001f) ? (1.0f / rawTimeStep) : 1.0f;

    // 2. Time-sliced ped pool scan (30 Hz) with delta-time position extrapolation between scans
    static float s_PedScanTimer = 0.0f;
    s_PedScanTimer -= safeDt;
    float maxSearchDistSq = (fPositionRange + fRadius) * (fPositionRange + fRadius);

    if ((nMaxTriggerPeds > 0 || bAttachToPeds) && CPools::ms_pPedPool != nullptr) {
        if (s_PedScanTimer <= 0.0f) {
            s_PedScanTimer = 0.0333f;
            nActivePedCount = 0;
            nAttachPedCacheCount = 0;

            struct CandEntry { float distSq; LeafTriggerSource src; };
            CandEntry pedCands[MAX_TRIGGER_PEDS_CAP];
            int candCount = 0;

            int pedPoolSize = CPools::ms_pPedPool->m_nSize;
            for (int i = 0; i < pedPoolSize; ++i) {
                CPed* ped = CPools::ms_pPedPool->GetAt(i);
                if (!ped || !ped->m_matrix || !ped->IsAlive() || ped->bInVehicle) continue;

                CVector pPos = ped->GetPosition();
                float distToCamSq = (pPos - camPos).MagnitudeSqr();

                if (bAttachToPeds && distToCamSq < 324.0f && nAttachPedCacheCount < MAX_ATTACH_CACHE) {
                    aAttachPedCache[nAttachPedCacheCount++] = ped;
                }

                if (nMaxTriggerPeds <= 0 || distToCamSq > maxSearchDistSq) continue;

                float spd = 0.0f;
                if (ped == player) {
                    if (playerSpeed < 0.2f) continue;
                    spd = playerSpeed;
                }
                else {
                    float pedMoveSq = ped->m_vecMoveSpeed.MagnitudeSqr();
                    if (pedMoveSq < 0.000004f) continue;
                    spd = std::sqrt(pedMoveSq) * velToMps;
                    if (spd < 0.2f) continue;
                }

                LeafTriggerSource src = { pPos, ped->m_vecMoveSpeed * moveDirNormScale, spd, fRadius, fForce, fTriggerChance, false };

                int insertIdx = candCount;
                while (insertIdx > 0 && pedCands[insertIdx - 1].distSq > distToCamSq) {
                    if (insertIdx < nMaxTriggerPeds) pedCands[insertIdx] = pedCands[insertIdx - 1];
                    --insertIdx;
                }
                if (insertIdx < nMaxTriggerPeds) {
                    pedCands[insertIdx] = { distToCamSq, src };
                    if (candCount < nMaxTriggerPeds) ++candCount;
                }
            }

            nActivePedCount = candCount;
            for (int k = 0; k < candCount; ++k) aActivePeds[k] = pedCands[k].src;
        }
        else {
            for (int k = 0; k < nActivePedCount; ++k) {
                aActivePeds[k].pos += aActivePeds[k].moveDir * (50.0f * safeDt);
            }
        }
    }
    else {
        nActivePedCount = 0;
        nAttachPedCacheCount = 0;
    }

    // 3. Time-sliced vehicle pool scan (30 Hz, staggered 16.7ms from peds) with extrapolation
    static float s_VehScanTimer = 0.0167f;
    s_VehScanTimer -= safeDt;
    float maxVehSearchSq = (fPositionRange + 22.0f) * (fPositionRange + 22.0f);

    CLeafLightTracker::Update(safeDt, camPos, sEnv.isNightOrDusk);

    if ((nMaxTriggerVehicles > 0 || bAttachToVehicles) && CPools::ms_pVehiclePool != nullptr) {
        if (s_VehScanTimer <= 0.0f) {
            s_VehScanTimer = 0.0333f;
            nActiveVehCount = 0;
            nAttachVehCacheCount = 0;
            nHeadlightCount = 0;

            struct CandEntry { float distSq; LeafTriggerSource src; };
            CandEntry vehCands[MAX_TRIGGER_VEHS_CAP];
            int candCount = 0;

            int vehPoolSize = CPools::ms_pVehiclePool->m_nSize;
            for (int i = 0; i < vehPoolSize; ++i) {
                CVehicle* veh = CPools::ms_pVehiclePool->GetAt(i);
                if (!veh || !veh->m_matrix) continue;

                CVector vPos = veh->GetPosition();
                float distToCamSq = (vPos - camPos).MagnitudeSqr();

                if (bAttachToVehicles && veh->m_nStatus != STATUS_WRECKED && distToCamSq < 576.0f && nAttachVehCacheCount < MAX_ATTACH_CACHE) {
                    aAttachVehCache[nAttachVehCacheCount++] = veh;
                }

                if (nMaxTriggerVehicles > 0 && distToCamSq <= maxVehSearchSq) {
                    bool isAircraft = (veh->m_nVehicleSubClass == VEHICLE_HELI || veh->m_nVehicleSubClass == VEHICLE_PLANE);
                    bool rotorSpinning = isAircraft && (veh->m_pDriver != nullptr || veh->bEngineOn);

                    float moveSq = veh->m_vecMoveSpeed.MagnitudeSqr();
                    float spd = (moveSq > 1e-8f) ? (std::sqrt(moveSq) * velToMps) : 0.0f;
                    if (!rotorSpinning && spd < 1.5f) continue;

                    LeafTriggerSource src;
                    if (rotorSpinning) {
                        src = { vPos, veh->m_vecMoveSpeed * moveDirNormScale, ClampFloat(spd + 25.0f, 25.0f, 90.0f), 20.0f, fVehicleForce * 1.25f, 1.0f, true };
                    }
                    else {
                        // Shift trigger point forward toward front bumper so leaves lift as the nose passes
                        CVector vehFwd = veh->GetForward();
                        CVector bumperTriggerPos = vPos + (vehFwd * 1.45f);
                        float narrowedRadius = fVehicleRadius * 0.82f;
                        src = { bumperTriggerPos, veh->m_vecMoveSpeed * moveDirNormScale, spd, narrowedRadius, fVehicleForce, fVehicleLiftChance, false };
                    }

                    int insertIdx = candCount;
                    while (insertIdx > 0 && vehCands[insertIdx - 1].distSq > distToCamSq) {
                        if (insertIdx < nMaxTriggerVehicles) vehCands[insertIdx] = vehCands[insertIdx - 1];
                        --insertIdx;
                    }
                    if (insertIdx < nMaxTriggerVehicles) {
                        vehCands[insertIdx] = { distToCamSq, src };
                        if (candCount < nMaxTriggerVehicles) ++candCount;
                    }
                }
            }

            nActiveVehCount = candCount;
            for (int k = 0; k < candCount; ++k) aActiveVehs[k] = vehCands[k].src;
        }
        else {
            for (int k = 0; k < nActiveVehCount; ++k) {
                aActiveVehs[k].pos += aActiveVehs[k].moveDir * (50.0f * safeDt);
            }
        }
    }
    else {
        nActiveVehCount = 0;
        nAttachVehCacheCount = 0;
        nHeadlightCount = 0;
    }

    ++nFrameCounter;

    const CVector& windVec = CWindSystem::vecActiveWindForce;
    const float canopyScale = CWindSystem::fCanopyDriftScale;

    // 4. Delta-Time Staggered Out-of-Bounds Check (15 Hz full sweep) & Update Fade Alpha
    static float s_OobAccum = 0.0f;
    static int s_OobCursor = 0;
    s_OobAccum += safeDt;
    int oobBatch = 0;
    if (nEffectiveQuota > 0 && s_OobAccum >= 0.008f) {
        oobBatch = ClampInt(static_cast<int>(static_cast<float>(nEffectiveQuota) * 15.0f * s_OobAccum), 1, nEffectiveQuota);
        s_OobAccum = 0.0f;
    }

    float fadeOutScale = ClampFloat(1.0f + (fCamHorizSpeed * 0.14f), 1.0f, 4.5f);
    float effFadeOut = fFadeOutDuration / fadeOutScale;

    for (int b = 0; b < oobBatch; ++b) {
        if (s_OobCursor >= nEffectiveQuota) s_OobCursor = 0;
        int idx = s_OobCursor++;
        CLeaf& leaf = aLeaves[idx];
        if (leaf.m_nState != eLeafState::INACTIVE_RESPAWN && !leaf.m_bFadingOut && leaf.CheckOutOfBounds(camPos)) {
            leaf.BeginFadeOut(effFadeOut);
        }
    }

    for (int i = 0; i < nEffectiveQuota; ++i) {
        CLeaf& leaf = aLeaves[i];
        if (leaf.m_nState == eLeafState::INACTIVE_RESPAWN) continue;

        if (leaf.m_bFadingOut || leaf.m_fFadeAlpha < 1.0f) {
            leaf.UpdateFade(baseDt, i);
            leaf.m_nLastColorFrame = 0xFFFFFFFFu;
        }
    }

    if (sEnv.flightKeepRatio > 0.02f && nRespawnCount < 64) {
        int reawakeBudget = 16;
        for (int i = 0; i < nEffectiveQuota && reawakeBudget > 0; ++i) {
            if (!aInRespawnQueue[i] && aLeaves[i].m_nState == eLeafState::INACTIVE_RESPAWN) {
                EnqueueRespawn(i);
                --reawakeBudget;
            }
        }
    }

    fRespawnTokens = ClampFloat(fRespawnTokens + (480.0f + fCamHorizSpeed * 32.0f) * safeDt, 0.0f, 16.0f);
    int respawnBudget = static_cast<int>(fRespawnTokens);
    if (respawnBudget > 0) {
        fRespawnTokens -= static_cast<float>(respawnBudget);
        ProcessRespawnQueue(camPos, windVec, currentTime, respawnBudget);
    }

    // 5. Event-Driven Spatial Activation for Dormant Particles
    CLeafPhysics::DispatchEventDrivenActivations(currentTime, windVec);

    // Round-robin raycast eligibility window (scaled by delta time)
    int totalDynamic = nAirborneCount + nWaterCount;
    int raycastWindowStart = (totalDynamic > 0) ? (nRaycastCursor % totalDynamic) : 0;
    if (totalDynamic > 0) {
        int windowAdvance = ClampInt(static_cast<int>(1440.0f * safeDt), 1, totalDynamic);
        nRaycastCursor = (nRaycastCursor + windowAdvance) % totalDynamic;
    }

    // 5b. Update Attached Entity List (debris clinging to vehicles, peds, or player)
    if (!bAttachToPeds && !bAttachToVehicles) {
        for (int i = nAttachedCount - 1; i >= 0; --i) {
            int leafIdx = aAttachedList[i];
            SetLeafState(leafIdx, eLeafState::AIRBORNE);
            UpdateLeafSpatialCell(leafIdx);
        }
    }
    else {
        for (int i = nAttachedCount - 1; i >= 0; --i) {
            int leafIdx = aAttachedList[i];
            CLeaf& leaf = aLeaves[leafIdx];
            CLeafPhysics::UpdateAttached(leaf, baseDt, currentTime, leafIdx, windVec);
            UpdateLeafSpatialCell(leafIdx);
        }
    }

    // 6. Update Active Water Drift List (Delta-Time Distance LOD: Full <12m, 30Hz 12-22m, 15Hz >22m)
    for (int i = nWaterCount - 1; i >= 0; --i) {
        int leafIdx = aWaterList[i];
        CLeaf& leaf = aLeaves[leafIdx];

        float dxC = leaf.m_vecPos.x - camPos.x;
        float dyC = leaf.m_vecPos.y - camPos.y;
        float distSq = dxC * dxC + dyC * dyC;

        leaf.m_fSimAccumDt += baseDt;
        float minStepDt = (distSq < 144.0f) ? 0.0f : ((distSq < 484.0f) ? (0.03333f - baseDt * 0.5f) : (0.06667f - baseDt * 0.5f));
        if (leaf.m_fSimAccumDt < minStepDt) {
            continue;
        }

        float stepDt = ClampFloat(leaf.m_fSimAccumDt, 0.0f, 0.10f);
        leaf.m_fSimAccumDt = 0.0f;

        int relSlot = (i - raycastWindowStart + totalDynamic) % (totalDynamic > 0 ? totalDynamic : 1);
        bool allowRaycast = (relSlot < 24);

        CLeafPhysics::UpdateWaterDrift(leaf, stepDt, currentTime, leafIdx, windVec, allowRaycast);
        UpdateLeafSpatialCell(leafIdx);
    }

    // 7. Update Active Airborne List (Delta-Time Distance LOD: Full <12m, 30Hz 12-22m, 15Hz >22m)
    for (int i = nAirborneCount - 1; i >= 0; --i) {
        int leafIdx = aAirborneList[i];
        CLeaf& leaf = aLeaves[leafIdx];

        float dxC = leaf.m_vecPos.x - camPos.x;
        float dyC = leaf.m_vecPos.y - camPos.y;
        float distSq = dxC * dxC + dyC * dyC;

        leaf.m_fSimAccumDt += baseDt;

        float minStepDt = 0.0f;
        if (leaf.m_eType == eDebrisType::TUMBLEWEED) {
            if (distSq > 1024.0f) minStepDt = 0.04167f - baseDt * 0.5f;
            else if (distSq > 324.0f) minStepDt = 0.03333f - baseDt * 0.5f;
        }
        else {
            if (distSq > 484.0f) minStepDt = 0.06667f - baseDt * 0.5f;
            else if (distSq > 144.0f) minStepDt = 0.03333f - baseDt * 0.5f;
        }

        if (leaf.m_fSimAccumDt < minStepDt) {
            continue;
        }

        float stepDt = ClampFloat(leaf.m_fSimAccumDt, 0.0f, 0.10f);
        leaf.m_fSimAccumDt = 0.0f;

        int relSlot = (i - raycastWindowStart + totalDynamic) % (totalDynamic > 0 ? totalDynamic : 1);
        bool allowRaycast = (relSlot < 24);

        CLeafPhysics::UpdateAirborne(leaf, stepDt, currentTime, leafIdx, nFrameCounter, windVec, canopyScale, distSq, allowRaycast);
        UpdateLeafSpatialCell(leafIdx);
    }
}

void CLeafSystem::Render() {
    CLeafRenderer::Render();
}
