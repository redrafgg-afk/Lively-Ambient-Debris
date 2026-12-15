#include "FishSchoolSystem.h"
#include "FishSchoolConfig.h"
#include "../../Core/MathUtils.h"
#include "../../Core/DX9Utils.h"
#include "../../Environment/WindSystem.h"
#include "../Leaf/LeafSystem.h"

#include "common.h"
#include "CWorld.h"
#include "CWaterLevel.h"
#include "CPed.h"
#include "CVehicle.h"
#include "CTimer.h"
#include "CCamera.h"
#include "CScene.h"
#include "CClock.h"
#include "CTimeCycle.h"
#include "CGame.h"
#include "RenderWare.h"
#include <d3d9.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <algorithm>

FishSchoolConfigData CFishSchoolSystem::sConfig;
bool CFishSchoolSystem::bInitialized = false;
bool CFishSchoolSystem::bSuppressed = false;
bool CFishSchoolSystem::bHasOpenSeaNearby = false;
int CFishSchoolSystem::nFishPerSchool = 45;

eFishRenderBackend CFishSchoolSystem::sBackendMode = eFishRenderBackend::RW_IM3D_TEXTURED;
std::array<CFishSchoolSystem::SchoolUnit, FISH_SCHOOL_COUNT> CFishSchoolSystem::sSchools;
std::vector<RwIm3DVertex> CFishSchoolSystem::sVertexBuffer;
std::vector<CFishSchoolSystem::DX9FishVertex> CFishSchoolSystem::sDx9VertexBuffer;

CFishSchoolSystem::FrameCache CFishSchoolSystem::sFrameCache;
CFishSchoolSystem::WaterSenseCache CFishSchoolSystem::sWaterSense;
CFishSchoolSystem::StepBatchCache CFishSchoolSystem::sStepCache;
CFishSchoolSystem::MeshBatchParams CFishSchoolSystem::sMeshParams;

RwTexture* CFishSchoolSystem::pProcTexture = nullptr;
RwRaster* CFishSchoolSystem::pProcRaster = nullptr;
RwRaster* CFishSchoolSystem::pCachedProcRaster = nullptr;

std::thread CFishSchoolSystem::sWorkerThread;
std::mutex CFishSchoolSystem::sWorkerMutex;
std::condition_variable CFishSchoolSystem::sWorkerCv;
std::condition_variable CFishSchoolSystem::sWorkerDoneCv;
bool CFishSchoolSystem::bWorkerStop = false;
bool CFishSchoolSystem::bWorkerHasJob = false;
float CFishSchoolSystem::fWorkerJobDt = 0.0f;
uint32_t CFishSchoolSystem::nWorkerJobFrame = 0;
uint32_t CFishSchoolSystem::nAsyncDispatchedFrame = 0xFFFFFFFFu;
std::atomic<size_t> CFishSchoolSystem::nReadyVertexCount{ 0 };
std::atomic<bool> CFishSchoolSystem::bAnyFishFading{ false };

uint32_t CFishSchoolSystem::nLastSteppedFrame = 0xFFFFFFFFu;
uint32_t CFishSchoolSystem::nLastRenderedFrame = 0xFFFFFFFFu;
uint32_t CFishSchoolSystem::nLastSimTimeMs = 0;
float CFishSchoolSystem::fSimTime = 0.0f;

float CFishSchoolSystem::fDormantSeaScanTimer = 0.0f;
float CFishSchoolSystem::fEnvPollTimer = 0.0f;
float CFishSchoolSystem::fThreatPollTimer = 0.0f;
float CFishSchoolSystem::fSeaProbeTimer = 0.0f;
int CFishSchoolSystem::nSeaScanCursor = 0;
int CFishSchoolSystem::nSchoolProbeCursor = 0;
uint32_t CFishSchoolSystem::nLastAppliedThreatSerial = 0;

namespace {
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kDegToRad = kPi / 180.0f;
    constexpr float kGoldenAngle = 2.39996322972865332f;

    // High LOD: 12 triangles (36 verts) 3D volumetric fish | Low LOD: 4 triangles (12 verts) 3D silhouette
    constexpr size_t kVertsPerFishHigh = 36;
    constexpr size_t kVertsPerFishLow = 12;
    constexpr size_t kMaxVertsPerFish = kVertsPerFishHigh;
    constexpr int kMaxSimultaneousBreachesPerSchool = 6;

    int ResolveFishPerSchool(const FishSchoolConfigData& cfg) {
        if (!cfg.enabled) return 0;
        if (CFishSchoolSystem::nFishPerSchool >= 0) {
            return ClampInt(CFishSchoolSystem::nFishPerSchool, 0, MAX_FISH_PER_SCHOOL);
        }
        return ClampInt(cfg.fishPerSchool, 0, MAX_FISH_PER_SCHOOL);
    }
}

void CFishSchoolSystem::SaveDefaultConfig(void* filePtr) {
    CFishSchoolConfig::SaveDefaultConfig(filePtr);
}

void CFishSchoolSystem::LoadConfig(const char* iniPath) {
    CFishSchoolConfig::LoadConfig(iniPath);
    ApplyConfiguredQuotas();
}

void CFishSchoolSystem::ApplyConfiguredQuotas() {
    int activeSchools = ClampInt(sConfig.activeSchoolCount, 1, FISH_SCHOOL_COUNT);
    int perSchool = ResolveFishPerSchool(sConfig);
    sConfig.fishPerSchool = perSchool;
    sConfig.totalFishCount = perSchool * activeSchools;

    for (int i = 0; i < FISH_SCHOOL_COUNT; ++i) {
        if (i >= activeSchools || perSchool <= 0 || !sConfig.enabled) {
            sSchools[i].targetFishCount = 0;
        }
        else {
            sSchools[i].targetFishCount = perSchool;
        }
    }
}

void CFishSchoolSystem::ResetRuntimeState() {
    sFrameCache = FrameCache{};
    sWaterSense = WaterSenseCache{};
    sStepCache = StepBatchCache{};
    pCachedProcRaster = nullptr;

    nReadyVertexCount.store(0, std::memory_order_relaxed);
    bAnyFishFading.store(false, std::memory_order_relaxed);
    bSuppressed = false;
    bHasOpenSeaNearby = false;

    nLastSteppedFrame = 0xFFFFFFFFu;
    nLastRenderedFrame = 0xFFFFFFFFu;
    nAsyncDispatchedFrame = 0xFFFFFFFFu;
    nLastSimTimeMs = 0;
    fSimTime = 0.0f;

    fDormantSeaScanTimer = 0.0f;
    fEnvPollTimer = 0.0f;
    fThreatPollTimer = 0.0f;
    fSeaProbeTimer = 0.0f;
    nSeaScanCursor = 0;
    nSchoolProbeCursor = 0;
    nLastAppliedThreatSerial = 0;

    for (int i = 0; i < FISH_SCHOOL_COUNT; ++i) {
        sSchools[i] = SchoolUnit{};
        sSchools[i].activeCount = 0;
        sSchools[i].deadCount = 0;
        sSchools[i].activeBreachCount = 0;
        sSchools[i].gcTickCounter = 0;
        sSchools[i].gridGen = 0;
        sSchools[i].gridStamp.fill(0);
        sSchools[i].gridHead.fill(-1);
        sSchools[i].gridNext.fill(-1);
    }

    // Archetype 0: Upper-column wide baitfish shoal (frequent jumpers)
    sSchools[0].archetype = eSchoolArchetype::PELAGIC_BAITFISH;
    sSchools[0].spawnRatePerSec = 9.5f;
    sSchools[0].preferredDepthBelowSurface = 2.0f;
    sSchools[0].swirlRadius = 22.0f;
    sSchools[0].swirlSpeed = 0.21f;
    sSchools[0].swimPattern = eSwimPattern::FIGURE_EIGHT;

    // Archetype 1: Mid-upper coastal cruiser shoal
    sSchools[1].archetype = eSchoolArchetype::COASTAL_CRUISER;
    sSchools[1].spawnRatePerSec = 8.5f;
    sSchools[1].preferredDepthBelowSurface = 3.4f;
    sSchools[1].swirlRadius = 25.0f;
    sSchools[1].swirlSpeed = 0.18f;
    sSchools[1].swimPattern = eSwimPattern::CIRCLE;

    // Archetype 2: Mid-column pelagic cruiser shoal
    sSchools[2].archetype = eSchoolArchetype::DEEP_PELAGIC;
    sSchools[2].spawnRatePerSec = 7.5f;
    sSchools[2].preferredDepthBelowSurface = 4.8f;
    sSchools[2].swirlRadius = 28.0f;
    sSchools[2].swirlSpeed = 0.16f;
    sSchools[2].swimPattern = eSwimPattern::RACETRACK;

    ApplyConfiguredQuotas();
}

int CFishSchoolSystem::GetGridBucket(float x, float y) {
    int cx = static_cast<int>(std::floor(x * FISH_GRID_INV_CELL)) & FISH_GRID_MASK;
    int cy = static_cast<int>(std::floor(y * FISH_GRID_INV_CELL)) & FISH_GRID_MASK;
    return (cy * FISH_GRID_DIM) + cx;
}

CVector CFishSchoolSystem::NormSafe(const CVector& v, const CVector& fallback) {
    float magSq = v.MagnitudeSqr();
    if (magSq > 1e-8f) {
        return v * FastInvSqrt(magSq);
    }
    return fallback;
}

float CFishSchoolSystem::Dot(const CVector& a, const CVector& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

CVector CFishSchoolSystem::Cross(const CVector& a, const CVector& b) {
    return VecCross(a, b);
}

float CFishSchoolSystem::RandRange(float minVal, float maxVal) {
    return RandomFloat(minVal, maxVal);
}

float CFishSchoolSystem::ValueNoise2D(float x, float y) {
    float ix = std::floor(x);
    float iy = std::floor(y);
    float fx = x - ix;
    float fy = y - iy;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);

    int32_t ixi = static_cast<int32_t>(ix);
    int32_t iyi = static_cast<int32_t>(iy);
    float a = static_cast<float>(HashCoords2D(ixi, iyi, 7919u) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
    float b = static_cast<float>(HashCoords2D(ixi + 1, iyi, 7919u) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
    float c = static_cast<float>(HashCoords2D(ixi, iyi + 1, 7919u) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
    float d = static_cast<float>(HashCoords2D(ixi + 1, iyi + 1, 7919u) & 0x00FFFFFFu) * (1.0f / 16777216.0f);

    float ab = a + (b - a) * ux;
    float cd = c + (d - c) * ux;
    return ab + (cd - ab) * uy;
}

CVector CFishSchoolSystem::ClampMag(const CVector& v, float maxLen) {
    float magSq = v.MagnitudeSqr();
    if (magSq > maxLen * maxLen && magSq > 1e-8f) {
        return v * (maxLen * FastInvSqrt(magSq));
    }
    return v;
}

// ============================================================================
// Async Worker Scheduling (Offloads boid steering + mesh build off main thread)
// ============================================================================

void CFishSchoolSystem::StartAsyncWorker() {
    if (sWorkerThread.joinable()) return;
    bWorkerStop = false;
    bWorkerHasJob = false;
    sWorkerThread = std::thread(&CFishSchoolSystem::WorkerThreadMain);
}

void CFishSchoolSystem::StopAsyncWorker() {
    if (!sWorkerThread.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(sWorkerMutex);
        bWorkerStop = true;
        bWorkerHasJob = false;
    }
    sWorkerCv.notify_all();
    sWorkerThread.join();
}

void CFishSchoolSystem::WorkerThreadMain() {
    while (true) {
        float jobDt = 0.0f;
        uint32_t jobFrame = 0;
        {
            std::unique_lock<std::mutex> lock(sWorkerMutex);
            sWorkerCv.wait(lock, []() { return bWorkerStop || bWorkerHasJob; });
            if (bWorkerStop) {
                return;
            }
            jobDt = fWorkerJobDt;
            jobFrame = nWorkerJobFrame;
        }

        StepAllSchoolsAndBuildMesh(jobDt, jobFrame);

        {
            std::lock_guard<std::mutex> lock(sWorkerMutex);
            bWorkerHasJob = false;
        }
        sWorkerDoneCv.notify_all();
    }
}

void CFishSchoolSystem::DispatchAsyncStep(float dt, uint32_t curFrame) {
    if (!sWorkerThread.joinable()) {
        StepAllSchoolsAndBuildMesh(dt, curFrame);
        nAsyncDispatchedFrame = curFrame;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(sWorkerMutex);
        fWorkerJobDt = dt;
        nWorkerJobFrame = curFrame;
        bWorkerHasJob = true;
        nAsyncDispatchedFrame = curFrame;
    }
    sWorkerCv.notify_one();
}

void CFishSchoolSystem::WaitForAsyncStep() {
    if (!sWorkerThread.joinable()) return;
    std::unique_lock<std::mutex> lock(sWorkerMutex);
    if (bWorkerHasJob) {
        sWorkerDoneCv.wait(lock, []() { return !bWorkerHasJob || bWorkerStop; });
    }
}

// ============================================================================
// Main-Thread Frame Cache & Low-Priority Open-Sea Water Sensing
// ============================================================================

void CFishSchoolSystem::RefreshFrameCache(RwCamera* activeRwCam) {
    uint32_t curFrame = CTimer::m_FrameCounter;
    bool sameFrame = (curFrame != 0 && sFrameCache.frameId == curFrame);
    bool needsCameraRefine = (activeRwCam != nullptr &&
        (!sFrameCache.hasCameraWindow || sFrameCache.camPos.MagnitudeSqr() < 0.01f));

    if (sameFrame && !needsCameraRefine) {
        return;
    }

    if (!sameFrame) {
        sFrameCache.frameId = curFrame;
        sFrameCache.hasCameraWindow = false;
        sFrameCache.player = FindPlayerPed(-1);
        sFrameCache.hasPlayer = (sFrameCache.player != nullptr);
        sFrameCache.isCamUnderwater = (CLeafSystem::bInitialized && CLeafSystem::sEnv.camUnderwater);

        if (sFrameCache.hasPlayer) {
            sFrameCache.playerPos = (CLeafSystem::bInitialized && !CLeafSystem::bIsSystemSuppressed)
                ? CLeafSystem::sEnv.playerPosCache
                : sFrameCache.player->GetPosition();

            uintptr_t pedAddr = reinterpret_cast<uintptr_t>(sFrameCache.player);
            uint8_t pedFlags0 = *reinterpret_cast<const uint8_t*>(pedAddr + 0x46C);
            sFrameCache.isPlayerInWater = ((pedFlags0 & 0x40) != 0) || (sFrameCache.playerPos.z < -0.35f);

            CVehicle* veh = FindPlayerVehicle(-1, false);
            if (veh != nullptr) {
                sFrameCache.playerVel = veh->m_vecMoveSpeed * 50.0f;
                sFrameCache.isPlayerOnBoat = (veh->m_nVehicleSubClass == VEHICLE_BOAT);
            }
            else {
                sFrameCache.playerVel = sFrameCache.player->m_vecMoveSpeed * 50.0f;
                sFrameCache.isPlayerOnBoat = false;
            }
        }
        else {
            sFrameCache.playerVel = CVector(0.0f, 0.0f, 0.0f);
            sFrameCache.isPlayerInWater = false;
            sFrameCache.isPlayerOnBoat = false;
        }
    }

    bool gotCam = false;
    if (activeRwCam != nullptr) {
        RwFrame* frame = RwCameraGetFrame(activeRwCam);
        if (frame != nullptr && RwFrameGetLTM(frame) != nullptr) {
            RwMatrix* ltm = RwFrameGetLTM(frame);
            CVector rwPos(ltm->pos.x, ltm->pos.y, ltm->pos.z);
            if (rwPos.MagnitudeSqr() > 0.01f) {
                sFrameCache.camPos = rwPos;
                sFrameCache.camFwd = NormSafe(CVector(ltm->at.x, ltm->at.y, ltm->at.z), CVector(0.0f, 1.0f, 0.0f));
                sFrameCache.camRight = NormSafe(CVector(ltm->right.x, ltm->right.y, ltm->right.z), CVector(1.0f, 0.0f, 0.0f));
                sFrameCache.camUp = NormSafe(CVector(ltm->up.x, ltm->up.y, ltm->up.z), CVector(0.0f, 0.0f, 1.0f));
                gotCam = true;
            }
        }
    }

    if (!gotCam) {
        sFrameCache.camPos = TheCamera.GetPosition();
        sFrameCache.camFwd = NormSafe(TheCamera.GetForward(), CVector(0.0f, 1.0f, 0.0f));
        sFrameCache.camRight = NormSafe(TheCamera.GetRight(), CVector(1.0f, 0.0f, 0.0f));
        sFrameCache.camUp = NormSafe(TheCamera.GetUp(), CVector(0.0f, 0.0f, 1.0f));
    }

    if (sFrameCache.camPos.z < -0.15f) {
        sFrameCache.isCamUnderwater = true;
    }

    const RwV2d* vw = (activeRwCam != nullptr) ? RwCameraGetViewWindow(activeRwCam) : nullptr;
    if (vw != nullptr && vw->x > 0.05f && vw->y > 0.05f) {
        sFrameCache.tanHalfFovX = vw->x * 1.24f;
        sFrameCache.tanHalfFovY = vw->y * 1.24f;
        sFrameCache.hasCameraWindow = true;
    }
    else if (!sameFrame) {
        sFrameCache.tanHalfFovX = 1.32f;
        sFrameCache.tanHalfFovY = 0.85f;
    }
}

bool CFishSchoolSystem::IsPointOpenSea(float x, float y, float& outWaterZ, float& outSeabedZ) {
    float waterZ = 0.0f;
    if (!CWaterLevel::GetWaterLevelNoWaves(x, y, 2.0f, &waterZ)) {
        return false;
    }
    // Filter out elevated inland lakes/dams/pools; ocean level in GTA SA sits near Z = 0.0f
    if (std::fabs(waterZ) > 1.5f) {
        return false;
    }

    float seabedZ = CWorld::FindGroundZForCoord(x, y);
    if (seabedZ <= -900.0f) {
        seabedZ = -35.0f;
    }

    float depth = waterZ - seabedZ;
    if (depth < sConfig.minOpenSeaDepth) {
        return false;
    }

    outWaterZ = waterZ;
    outSeabedZ = seabedZ;
    return true;
}

bool CFishSchoolSystem::IsAreaOpenSeaGuarded(float x, float y, float guardOffset, float& outWaterZ, float& outSeabedZ) {
    float centerWaterZ = 0.0f;
    float centerSeabedZ = -20.0f;
    if (!IsPointOpenSea(x, y, centerWaterZ, centerSeabedZ)) {
        return false;
    }

    const float minEdgeDepth = std::max(sConfig.minOpenSeaDepth * 0.78f, 5.5f);
    const float offsets[4][2] = {
        {  guardOffset,  0.0f },
        { -guardOffset,  0.0f },
        {  0.0f,  guardOffset },
        {  0.0f, -guardOffset }
    };

    for (int i = 0; i < 4; ++i) {
        float edgeWaterZ = 0.0f;
        if (!CWaterLevel::GetWaterLevelNoWaves(x + offsets[i][0], y + offsets[i][1], 2.0f, &edgeWaterZ)) {
            return false;
        }
        if (std::fabs(edgeWaterZ) > 1.5f) {
            return false;
        }
        float edgeSeabedZ = CWorld::FindGroundZForCoord(x + offsets[i][0], y + offsets[i][1]);
        if (edgeSeabedZ > -900.0f && (edgeWaterZ - edgeSeabedZ) < minEdgeDepth) {
            return false;
        }
    }

    outWaterZ = centerWaterZ;
    outSeabedZ = centerSeabedZ;
    return true;
}

void CFishSchoolSystem::PollDormantSeaDiscovery(float dt) {
    // Low-priority scan (once per 0.65s) while inland so land gameplay pays near-zero CPU
    fDormantSeaScanTimer += dt;
    if (fDormantSeaScanTimer < 0.65f) {
        return;
    }
    fDormantSeaScanTimer = 0.0f;

    CPed* player = FindPlayerPed(-1);
    CVector refPos = (player != nullptr) ? player->GetPosition() : TheCamera.GetPosition();

    // Quick altitude skip: high elevation inland cannot have open ocean within 200m
    if (refPos.z > 85.0f) {
        bHasOpenSeaNearby = false;
        return;
    }

    int step = nSeaScanCursor & 7;
    ++nSeaScanCursor;

    float dist = (step == 0) ? 26.0f : (50.0f + static_cast<float>(step) * 18.0f);
    float angle = static_cast<float>(step) * kGoldenAngle + fSimTime * 0.11f;
    float testX = refPos.x + FastCos(angle) * dist;
    float testY = refPos.y + FastSin(angle) * dist;

    float waterZ = 0.0f;
    float seabedZ = -20.0f;
    if (IsAreaOpenSeaGuarded(testX, testY, 22.0f, waterZ, seabedZ)) {
        bHasOpenSeaNearby = true;
        sWaterSense.knownOpenSeaPos = CVector(testX, testY, waterZ - 2.6f);
        sWaterSense.knownWaterZ = waterZ;
        sWaterSense.knownSeabedZ = seabedZ;
        sWaterSense.hasValidOpenSeaAnchor = true;
    }
}

CVector CFishSchoolSystem::PickOpenSeaPoI(int schoolIdx, const CVector& refPos, float& outWaterZ, float& outSeabedZ) {
    // Keep all 3 shoals roaming closely around player well within the 200m simulation envelope
    float maxCap = std::max(75.0f, sConfig.simulationDistance * 0.78f);
    float minDist = (schoolIdx == 0) ? 26.0f : ((schoolIdx == 1) ? 48.0f : 72.0f);
    float maxDist = std::min(maxCap, (schoolIdx == 0) ? 82.0f : ((schoolIdx == 1) ? 120.0f : 152.0f));
    if (minDist >= maxDist) minDist = maxDist * 0.5f;

    CVector baseRef = sWaterSense.hasValidOpenSeaAnchor ? sWaterSense.knownOpenSeaPos : refPos;
    float bestWaterZ = sWaterSense.knownWaterZ;
    float bestSeabedZ = sWaterSense.knownSeabedZ;
    CVector bestPos(baseRef.x, baseRef.y, bestWaterZ - sSchools[schoolIdx].preferredDepthBelowSurface);
    float bestScore = -1e9f;

    constexpr float kSchoolSepRadius = 62.0f;
    constexpr float kSchoolSepRadiusSq = kSchoolSepRadius * kSchoolSepRadius;

    // Limit to 3 candidate probes per relocation to keep main-thread raycasts minimal
    for (int sample = 0; sample < 3; ++sample) {
        float angle = RandRange(0.0f, 2.0f * kPi) + static_cast<float>(sample) * kGoldenAngle;
        float dist = RandRange(minDist, maxDist);
        float candX = refPos.x + FastCos(angle) * dist;
        float candY = refPos.y + FastSin(angle) * dist;

        float candWaterZ = 0.0f;
        float candSeabedZ = -20.0f;
        if (!IsAreaOpenSeaGuarded(candX, candY, 22.0f, candWaterZ, candSeabedZ)) {
            continue;
        }

        float score = RandRange(0.0f, 15.0f) + std::min(candWaterZ - candSeabedZ, 35.0f) * 0.45f;
        for (int other = 0; other < FISH_SCHOOL_COUNT; ++other) {
            if (other == schoolIdx || !sSchools[other].initialized || sSchools[other].targetFishCount <= 0) continue;
            float dx = candX - sSchools[other].poiTarget.x;
            float dy = candY - sSchools[other].poiTarget.y;
            float sepSq = dx * dx + dy * dy;
            if (sepSq < kSchoolSepRadiusSq) {
                score -= (kSchoolSepRadius - std::sqrt(sepSq)) * 0.9f;
            }
        }

        if (score > bestScore) {
            bestScore = score;
            bestWaterZ = candWaterZ;
            bestSeabedZ = candSeabedZ;
            float maxZ = candWaterZ - sConfig.surfaceMargin - 0.55f;
            float minZ = std::min(candSeabedZ + sConfig.seabedMargin + 0.8f, maxZ - 0.35f);
            float targetZ = std::clamp(candWaterZ - sSchools[schoolIdx].preferredDepthBelowSurface, minZ, maxZ);
            bestPos = CVector(candX, candY, targetZ);
        }
    }

    outWaterZ = bestWaterZ;
    outSeabedZ = bestSeabedZ;
    return bestPos;
}

void CFishSchoolSystem::PollWaterWorldStaggered(float dt) {
    if (!sFrameCache.hasPlayer) return;

    const CVector& playerPos = sFrameCache.playerPos;
    const CVector& camPos = (sFrameCache.camPos.MagnitudeSqr() > 0.01f) ? sFrameCache.camPos : playerPos;

    sWaterSense.current2D = CVector(
        CWindSystem::vecActiveWindForce.x * 0.012f * sConfig.currentInfluence,
        CWindSystem::vecActiveWindForce.y * 0.012f * sConfig.currentInfluence,
        0.0f
    );

    // 1. TimeCycle water tint & ambient lighting (throttled to 0.40s / 2.5 Hz)
    fEnvPollTimer += dt;
    if (fEnvPollTimer >= 0.40f) {
        fEnvPollTimer = 0.0f;
        uint8_t hour = CClock::ms_nGameClockHours;
        sWaterSense.isNight = (hour >= 20 || hour < 5);

        const CColourSet& tc = CTimeCycle::m_CurrentColours;
        float ambR = tc.m_fAmbientRed + tc.m_fDirectionalRed * 0.35f;
        float ambG = tc.m_fAmbientGreen + tc.m_fDirectionalGreen * 0.36f;
        float ambB = tc.m_fAmbientBlue + tc.m_fDirectionalBlue * 0.38f;
        sWaterSense.lightR = std::clamp(ambR, 0.24f, 1.18f);
        sWaterSense.lightG = std::clamp(ambG, 0.26f, 1.20f);
        sWaterSense.lightB = std::clamp(ambB, 0.30f, 1.24f);

        float wfR = std::clamp(tc.m_fWaterRed * 0.68f, 12.0f, 125.0f);
        float wfG = std::clamp(tc.m_fWaterGreen * 0.78f, 28.0f, 170.0f);
        float wfB = std::clamp(tc.m_fWaterBlue * 0.84f, 38.0f, 190.0f);
        sWaterSense.waterFogR = wfR;
        sWaterSense.waterFogG = wfG;
        sWaterSense.waterFogB = wfB;
    }

    // 2. Boats, swimmers & water explosions (throttled to 0.35s / ~2.8 Hz)
    fThreatPollTimer += dt;
    if (fThreatPollTimer >= 0.35f) {
        fThreatPollTimer = 0.0f;

        if (CLeafSystem::bInitialized && !CLeafSystem::bIsSystemSuppressed && CLeafSystem::nExplosionCount > 0) {
            sWaterSense.threatPos = CLeafSystem::aExplosions[0].pos;
            sWaterSense.threatRadiusSq = 95.0f * 95.0f;
            ++sWaterSense.threatSerial;
        }
        else if (sFrameCache.isPlayerOnBoat && sFrameCache.playerVel.MagnitudeSqr() > 25.0f) {
            sWaterSense.threatPos = playerPos;
            sWaterSense.threatRadiusSq = 36.0f * 36.0f;
            ++sWaterSense.threatSerial;
        }
        else if (sFrameCache.isPlayerInWater && sFrameCache.playerVel.MagnitudeSqr() > 2.2f) {
            sWaterSense.threatPos = playerPos;
            sWaterSense.threatRadiusSq = 18.0f * 18.0f;
            ++sWaterSense.threatSerial;
        }
        else if (CLeafSystem::bInitialized && !CLeafSystem::bIsSystemSuppressed && CLeafSystem::nActiveVehCount > 0) {
            for (int v = 0; v < CLeafSystem::nActiveVehCount; ++v) {
                const LeafTriggerSource& vehSrc = CLeafSystem::aActiveVehs[v];
                if (vehSrc.pos.z < 2.5f && vehSrc.speed > 5.0f) {
                    sWaterSense.threatPos = vehSrc.pos;
                    sWaterSense.threatRadiusSq = 36.0f * 36.0f;
                    ++sWaterSense.threatSerial;
                    break;
                }
            }
        }
    }

    // 3. Round-robin single school water/seabed probe & PoI relocation (once per 0.32s)
    fSeaProbeTimer += dt;
    if (fSeaProbeTimer >= 0.32f) {
        fSeaProbeTimer = 0.0f;

        int activeSchools = ClampInt(sConfig.activeSchoolCount, 1, FISH_SCHOOL_COUNT);
        int sIdx = nSchoolProbeCursor % activeSchools;
        ++nSchoolProbeCursor;

        SchoolUnit& school = sSchools[sIdx];
        if (school.targetFishCount <= 0) return;

        if (!school.initialized || school.activeCount == 0) {
            float waterZ = 0.0f;
            float seabedZ = -20.0f;
            CVector spawnAnchor;

            if (sIdx == 0) {
                CVector flatFwd = NormSafe(CVector(sFrameCache.camFwd.x, sFrameCache.camFwd.y, 0.0f), CVector(0.0f, 1.0f, 0.0f));
                CVector frontCand = camPos + flatFwd * 38.0f;
                if (IsAreaOpenSeaGuarded(frontCand.x, frontCand.y, 22.0f, waterZ, seabedZ)) {
                    float maxZ = waterZ - sConfig.surfaceMargin - 0.55f;
                    float minZ = std::min(seabedZ + sConfig.seabedMargin + 0.8f, maxZ - 0.35f);
                    float z = std::clamp(waterZ - school.preferredDepthBelowSurface, minZ, maxZ);
                    spawnAnchor = CVector(frontCand.x, frontCand.y, z);
                }
                else {
                    spawnAnchor = PickOpenSeaPoI(sIdx, playerPos, waterZ, seabedZ);
                }
            }
            else {
                spawnAnchor = PickOpenSeaPoI(sIdx, playerPos, waterZ, seabedZ);
            }

            if (IsPointOpenSea(spawnAnchor.x, spawnAnchor.y, waterZ, seabedZ)) {
                sWaterSense.knownOpenSeaPos = spawnAnchor;
                sWaterSense.knownWaterZ = waterZ;
                sWaterSense.knownSeabedZ = seabedZ;
                sWaterSense.hasValidOpenSeaAnchor = true;
                InitializeSchoolUnit(sIdx, spawnAnchor, waterZ, seabedZ, (sIdx == 0) ? 18 : 12);
            }
            return;
        }

        float curWaterZ = school.localWaterZ;
        float curSeabedZ = school.localSeabedZ;
        bool stillOpenSea = IsPointOpenSea(school.home.x, school.home.y, curWaterZ, curSeabedZ);
        if (stillOpenSea) {
            school.localWaterZ = curWaterZ;
            school.localSeabedZ = curSeabedZ;
            sWaterSense.knownOpenSeaPos = school.home;
            sWaterSense.knownWaterZ = curWaterZ;
            sWaterSense.knownSeabedZ = curSeabedZ;
            sWaterSense.hasValidOpenSeaAnchor = true;
        }

        float distSqFromPlayer = (school.home - playerPos).MagnitudeSqr();
        float maxSimSq = sConfig.simulationDistance * sConfig.simulationDistance;

        if (!stillOpenSea || distSqFromPlayer > maxSimSq) {
            // Smoothly fade out existing fish at old location while new shoal fades in at new PoI
            for (int i = 0; i < school.activeCount; ++i) {
                FishAgent& f = school.fishPool[i];
                if (f.lifePhase != eFishLifePhase::DEAD) {
                    f.lifePhase = eFishLifePhase::DESPAWNING;
                    f.isBreaching = false;
                }
            }
            school.activeBreachCount = 0;

            float newWaterZ = 0.0f;
            float newSeabedZ = -20.0f;
            CVector newPoI = PickOpenSeaPoI(sIdx, playerPos, newWaterZ, newSeabedZ);
            if (IsPointOpenSea(newPoI.x, newPoI.y, newWaterZ, newSeabedZ)) {
                school.localWaterZ = newWaterZ;
                school.localSeabedZ = newSeabedZ;
                school.home = newPoI;
                school.anchor = newPoI;
                school.poiTarget = newPoI;
                school.poiInterestTimer = RandRange(18.0f, 30.0f);
            }
            else {
                bHasOpenSeaNearby = false;
                sWaterSense.hasValidOpenSeaAnchor = false;
            }
        }
        else if (school.poiInterestTimer <= 0.0f) {
            float nextWaterZ = curWaterZ;
            float nextSeabedZ = curSeabedZ;
            school.poiTarget = PickOpenSeaPoI(sIdx, playerPos, nextWaterZ, nextSeabedZ);
            school.poiInterestTimer = RandRange(18.0f, 30.0f);
        }
    }
}

// ============================================================================
// Procedural Iridescent Metallic Silver / Blue-Gold Texture & Lifecycle
// ============================================================================

void CFishSchoolSystem::CreateProceduralTexture() {
    if (pProcTexture != nullptr) return;

    constexpr int texSize = 64;
    pProcRaster = RwRasterCreate(texSize, texSize, 32, rwRASTERTYPETEXTURE | rwRASTERFORMAT8888);
    if (pProcRaster == nullptr) return;

    RwUInt8* locked = RwRasterLock(pProcRaster, 0, rwRASTERLOCKWRITE);
    if (locked != nullptr) {
        int stride = RwRasterGetStride(pProcRaster) / 4;
        unsigned int* pixels = reinterpret_cast<unsigned int*>(locked);
        std::memset(pixels, 0, texSize * stride * sizeof(unsigned int));

        // Iridescent pelagic fish texture: cobalt dorsal -> gold lateral stripe -> metallic silver
        for (int y = 0; y < texSize; ++y) {
            float v = static_cast<float>(y) / static_cast<float>(texSize - 1);
            for (int x = 0; x < texSize; ++x) {
                float u = std::fabs((static_cast<float>(x) - 31.5f) / 31.5f);

                float scaleWave = 0.92f + 0.08f * FastCos((v + u * 0.35f) * 44.0f) * FastSin((u - v * 0.35f) * 44.0f);
                float goldBand = std::exp(-((u - 0.46f) * (u - 0.46f)) / 0.022f);
                float tailTaper = 1.0f - 0.16f * std::clamp((v - 0.70f) / 0.30f, 0.0f, 1.0f);

                float baseR = 202.0f + goldBand * 44.0f;
                float baseG = 218.0f + goldBand * 16.0f;
                float baseB = 232.0f - goldBand * 58.0f;

                unsigned char r = static_cast<unsigned char>(std::clamp(baseR * scaleWave * tailTaper, 92.0f, 248.0f));
                unsigned char g = static_cast<unsigned char>(std::clamp(baseG * scaleWave * tailTaper, 118.0f, 248.0f));
                unsigned char b = static_cast<unsigned char>(std::clamp(baseB * scaleWave * tailTaper, 108.0f, 252.0f));
                unsigned char a = 255u;

                pixels[y * stride + x] =
                    (static_cast<unsigned int>(a) << 24) |
                    (static_cast<unsigned int>(r) << 16) |
                    (static_cast<unsigned int>(g) << 8) |
                    static_cast<unsigned int>(b);
            }
        }

        RwRasterUnlock(pProcRaster);
    }

    pProcTexture = RwTextureCreate(pProcRaster);
    if (pProcTexture != nullptr) {
        RwTextureSetFilterMode(pProcTexture, rwFILTERLINEAR);
        RwTextureSetAddressing(pProcTexture, rwTEXTUREADDRESSCLAMP);
        pCachedProcRaster = RwTextureGetRaster(pProcTexture);
    }
    else {
        pCachedProcRaster = nullptr;
    }
}

void CFishSchoolSystem::DestroyProceduralTexture() {
    pCachedProcRaster = nullptr;
    if (pProcTexture != nullptr) {
        RwTextureDestroy(pProcTexture);
        pProcTexture = nullptr;
        pProcRaster = nullptr;
    }
    else if (pProcRaster != nullptr) {
        RwRasterDestroy(pProcRaster);
        pProcRaster = nullptr;
    }
}

void CFishSchoolSystem::Init(const char* iniPath) {
    LoadConfig(iniPath);

    if (!sConfig.enabled || ResolveFishPerSchool(sConfig) <= 0) {
        if (bInitialized) {
            Shutdown();
        }
        return;
    }

    if (bInitialized) {
        ApplyConfiguredQuotas();
        return;
    }

    ResetRuntimeState();
    const size_t maxVerts = static_cast<size_t>(MAX_TOTAL_FISH) * kMaxVertsPerFish;
    sVertexBuffer.resize(maxVerts);
    sDx9VertexBuffer.resize(maxVerts);
    CreateProceduralTexture();
    StartAsyncWorker();
    bInitialized = true;
}

void CFishSchoolSystem::Shutdown() {
    StopAsyncWorker();
    for (auto& s : sSchools) {
        s.activeCount = 0;
        s.deadCount = 0;
        s.activeBreachCount = 0;
        s.initialized = false;
    }
    sVertexBuffer.clear();
    sVertexBuffer.shrink_to_fit();
    sDx9VertexBuffer.clear();
    sDx9VertexBuffer.shrink_to_fit();
    DestroyProceduralTexture();
    bInitialized = false;
    ResetRuntimeState();
}

void CFishSchoolSystem::CycleRenderBackend() {
    WaitForAsyncStep();
    uint8_t next = (static_cast<uint8_t>(sBackendMode) + 1) % 3;
    sBackendMode = static_cast<eFishRenderBackend>(next);
}

eFishRenderBackend CFishSchoolSystem::GetRenderBackend() {
    return sBackendMode;
}

int CFishSchoolSystem::GetActiveFishCount() {
    int total = 0;
    for (const auto& s : sSchools) {
        total += std::max(0, s.activeCount - s.deadCount);
    }
    return total;
}

void CFishSchoolSystem::TriggerScatter(const CVector& sourcePos) {
    if (!bInitialized || !bHasOpenSeaNearby) return;
    WaitForAsyncStep();
    for (auto& s : sSchools) {
        if (s.initialized && (s.centroid - sourcePos).MagnitudeSqr() < 95.0f * 95.0f) {
            s.mode = eSchoolMode::SCATTER_PANIC;
            s.panicPoint = sourcePos;
            s.panicTimer = sConfig.panicDuration;
        }
    }
}

void CFishSchoolSystem::SpawnSingleFishInSchool(
    SchoolUnit& school,
    const CVector& spawnCenter,
    bool immediateVisible) {

    if (school.activeCount >= MAX_FISH_PER_SCHOOL) return;

    float slotLong = RandRange(-1.0f, 1.0f);
    float slotLat = RandRange(-1.0f, 1.0f);
    float slotVert = RandRange(-1.0f, 1.0f);

    float longT = (slotLong + 1.0f) * 0.5f;
    float halfW = sConfig.schoolRearHalfWidth + (sConfig.schoolFrontHalfWidth - sConfig.schoolRearHalfWidth) * longT;

    CVector fwd = NormSafe(school.headingDir, school.arriveDir);
    CVector side = NormSafe(Cross(CVector(0.0f, 0.0f, 1.0f), fwd), CVector(0.0f, 1.0f, 0.0f));

    CVector offset =
        fwd * (slotLong * sConfig.schoolHalfLength) +
        side * (slotLat * halfW) +
        CVector(0.0f, 0.0f, slotVert * sConfig.schoolHalfHeight);

    FishAgent& f = school.fishPool[school.activeCount++];
    f.pos = spawnCenter + offset + CVector(RandRange(-2.6f, 2.6f), RandRange(-2.6f, 2.6f), RandRange(-1.2f, 1.2f));

    float ceilingZ = school.localWaterZ - sConfig.surfaceMargin;
    float floorZ = std::min(school.localSeabedZ + sConfig.seabedMargin, ceilingZ - 0.55f);
    f.pos.z = std::clamp(f.pos.z, floorZ, ceilingZ);

    CVector inVel = fwd * (sConfig.maxSpeed * 0.65f);
    f.vel = inVel + CVector(RandRange(-0.6f, 0.6f), RandRange(-0.6f, 0.6f), RandRange(-0.25f, 0.25f));

    // Smooth alpha fade-in on every spawn
    f.lifePhase = eFishLifePhase::SPAWNING;
    f.alpha = immediateVisible ? RandRange(0.12f, 0.35f) : 0.01f;
    f.fadeSpeed = RandRange(0.45f, 0.72f);

    f.slotLong = slotLong;
    f.slotLat = slotLat;
    f.slotVert = slotVert;
    f.slotPhase = RandRange(0.0f, 2.0f * kPi);

    f.isStartled = false;
    f.isBreaching = false;
    f.wasAboveWater = false;
    f.fleeTimer = 0.0f;
    f.breachCooldown = RandRange(1.5f, 7.0f);
    f.breachExitVz = 0.0f;

    float archetypeSize = (school.archetype == eSchoolArchetype::DEEP_PELAGIC)
        ? 1.18f
        : ((school.archetype == eSchoolArchetype::COASTAL_CRUISER) ? 1.02f : 0.88f);
    f.sizeScale = archetypeSize * RandRange(0.86f, 1.16f);
    f.personality = RandRange(0.92f, 1.08f);
    f.tailTempo = 1.0f + RandRange(-sConfig.tailVariation, sConfig.tailVariation);
    f.wanderSeed = RandRange(0.0f, 1000.0f);
    f.dartTimer = RandRange(2.2f, 8.5f);
    f.swimPhase = RandRange(0.0f, 2.0f * kPi);
}

void CFishSchoolSystem::CompactDeadFishIfNeeded(SchoolUnit& school, bool forceSweep) {
    if (school.deadCount <= 0) return;
    ++school.gcTickCounter;

    bool thresholdHit = (school.deadCount * 3 >= school.activeCount) && (school.activeCount > 12);
    bool intervalHit = (school.gcTickCounter >= 90u);
    if (!forceSweep && !thresholdHit && !intervalHit) {
        return;
    }

    int writeIdx = 0;
    for (int readIdx = 0; readIdx < school.activeCount; ++readIdx) {
        if (school.fishPool[readIdx].lifePhase != eFishLifePhase::DEAD) {
            if (writeIdx != readIdx) {
                school.fishPool[writeIdx] = school.fishPool[readIdx];
            }
            ++writeIdx;
        }
    }

    school.activeCount = writeIdx;
    school.deadCount = 0;
    school.gcTickCounter = 0;
}

void CFishSchoolSystem::InitializeSchoolUnit(
    int schoolIdx,
    const CVector& anchorPos,
    float waterZ,
    float seabedZ,
    int immediateFish) {

    SchoolUnit& school = sSchools[schoolIdx];
    school.activeCount = 0;
    school.deadCount = 0;
    school.activeBreachCount = 0;
    school.gcTickCounter = 0;

    if (school.targetFishCount <= 0) {
        school.initialized = false;
        return;
    }

    school.localWaterZ = waterZ;
    school.localSeabedZ = seabedZ;

    float ceilingZ = waterZ - sConfig.surfaceMargin;
    float floorZ = std::min(seabedZ + sConfig.seabedMargin, ceilingZ - 0.55f);
    CVector clampedAnchor = anchorPos;
    clampedAnchor.z = std::clamp(anchorPos.z, floorZ, ceilingZ);

    school.home = clampedAnchor;
    school.anchor = clampedAnchor;
    school.poiTarget = clampedAnchor;
    school.centroid = clampedAnchor;
    school.swirlPoint = clampedAnchor;
    school.poiInterestTimer = RandRange(18.0f, 30.0f);

    float angle = RandRange(0.0f, 2.0f * kPi);
    school.arriveDir = CVector(FastCos(angle), FastSin(angle), 0.0f);
    school.headingDir = school.arriveDir;
    school.cachedFwdAxis = school.headingDir;
    school.cachedSideAxis = NormSafe(Cross(CVector(0.0f, 0.0f, 1.0f), school.cachedFwdAxis), CVector(0.0f, 1.0f, 0.0f));

    int cappedTarget = std::min(school.targetFishCount, MAX_FISH_PER_SCHOOL);
    int initialCount = std::clamp(immediateFish, 1, cappedTarget);
    for (int i = 0; i < initialCount; ++i) {
        SpawnSingleFishInSchool(school, clampedAnchor, true);
    }

    school.spawnAccumulator = 0.0f;
    school.mode = eSchoolMode::CRUISE_SWIRL;
    school.initialized = true;
}

// ============================================================================
// Simulation & Boid Physics (Runs on Worker Thread)
// ============================================================================

void CFishSchoolSystem::RefreshStepBatchCache() {
    sStepCache.perceptionSq = sConfig.perception * sConfig.perception;

    float sepDist = std::max(sConfig.separationDistance, sConfig.fishSpacing * 0.88f);
    sStepCache.sepDistSq = sepDist * sepDist;

    float homeGuard = sConfig.boundsRadius * 0.95f;
    sStepCache.homeGuardRadiusSq = homeGuard * homeGuard;

    float maxScatter = sConfig.boundsRadius * 1.35f;
    sStepCache.maxScatterRadiusSq = maxScatter * maxScatter;

    float panicDetect = sConfig.boundsRadius * 1.42f;
    sStepCache.panicDetectRadiusSq = panicDetect * panicDetect;

    sStepCache.simulationDistanceSq = sConfig.simulationDistance * sConfig.simulationDistance;
    sStepCache.schoolBoundR = sConfig.boundsRadius + 32.0f;

    sStepCache.invSpeedSpan = 1.0f / std::max(sConfig.maxSpeed - sConfig.minSpeed, 0.01f);
    sStepCache.invSteerForce = 1.0f / std::max(sConfig.steerForce, 0.01f);
    sStepCache.lodSwitchDistSq = sConfig.lodSwitchDistance * sConfig.lodSwitchDistance;
}

void CFishSchoolSystem::BuildSpatialGrid(SchoolUnit& school) {
    ++school.gridGen;
    if (school.gridGen == 0) {
        school.gridStamp.fill(0);
        school.gridGen = 1;
    }
    const uint32_t gen = school.gridGen;

    int count = std::min(school.activeCount, MAX_FISH_PER_SCHOOL);
    for (int i = 0; i < count; ++i) {
        if (school.fishPool[i].lifePhase == eFishLifePhase::DEAD) continue;
        int bucket = GetGridBucket(school.fishPool[i].pos.x, school.fishPool[i].pos.y);
        if (school.gridStamp[bucket] != gen) {
            school.gridStamp[bucket] = gen;
            school.gridHead[bucket] = -1;
        }
        school.gridNext[i] = school.gridHead[bucket];
        school.gridHead[bucket] = i;
    }
}

void CFishSchoolSystem::UpdateSchoolLifecycleAndPoI(int schoolIdx, float dt, bool coarseLod) {
    SchoolUnit& school = sSchools[schoolIdx];
    if (!school.initialized) return;

    school.poiInterestTimer -= dt;

    // React to boat hulls, swimmers & explosions
    if (sWaterSense.threatSerial != nLastAppliedThreatSerial) {
        float distSq = (school.centroid - sWaterSense.threatPos).MagnitudeSqr();
        if (distSq < sWaterSense.threatRadiusSq) {
            school.mode = eSchoolMode::SCATTER_PANIC;
            school.panicPoint = sWaterSense.threatPos;
            school.panicTimer = sConfig.panicDuration;
        }
    }

    if (school.mode == eSchoolMode::SCATTER_PANIC) {
        school.panicTimer -= dt;
        if (school.panicTimer <= 0.0f) {
            school.mode = eSchoolMode::CRUISE_SWIRL;
        }
    }
    else {
        school.modeAutoTimer -= dt;
        if (school.modeAutoTimer <= 0.0f) {
            if (school.mode == eSchoolMode::CRUISE_SWIRL) {
                float r = RandRange(0.0f, 1.0f);
                school.mode = (r < 0.55f) ? eSchoolMode::VORTEX_SWIRL : eSchoolMode::FEEDING_BALL;
                school.modeAutoTimer = RandRange(12.0f, 19.0f);
            }
            else {
                school.mode = eSchoolMode::CRUISE_SWIRL;
                school.modeAutoTimer = RandRange(20.0f, 32.0f);
            }
        }

        school.patternAutoTimer -= dt;
        if (school.patternAutoTimer <= 0.0f) {
            school.patternAutoTimer = RandRange(22.0f, 35.0f);
            uint8_t nextPat = (static_cast<uint8_t>(school.swimPattern) + 1) % 3;
            school.swimPattern = static_cast<eSwimPattern>(nextPat);
        }
    }

    // Dynamic verticality: school oscillates smoothly in the upper-mid water column
    float ceilingZ = school.localWaterZ - sConfig.surfaceMargin;
    float floorZ = std::min(school.localSeabedZ + sConfig.seabedMargin, ceilingZ - 0.65f);
    float availableColumn = std::max(0.8f, ceilingZ - floorZ);
    float verticalWave = (FastSin(fSimTime * 0.24f + static_cast<float>(schoolIdx) * 1.9f) + 1.0f) * 0.5f;
    float baseDepth = school.preferredDepthBelowSurface * 0.60f;
    float desiredDepth = baseDepth + verticalWave * std::min(availableColumn * 0.55f, 5.2f);
    school.poiTarget.z = std::clamp(school.localWaterZ - desiredDepth, floorZ, ceilingZ);

    CVector toPoI = school.poiTarget - school.home;
    if (toPoI.MagnitudeSqr() > 1.0f) {
        float speed = sConfig.roamSpeed * ((school.archetype == eSchoolArchetype::DEEP_PELAGIC) ? 1.10f : 1.0f);
        school.home += ClampMag(toPoI, speed * dt);
    }
    else {
        float driftAngle = fSimTime * 0.14f + static_cast<float>(schoolIdx) * 2.1f;
        school.home.x += FastCos(driftAngle) * 1.0f * dt;
        school.home.y += FastSin(driftAngle) * 1.0f * dt;
    }
    school.home.z = std::clamp(school.home.z, floorZ, ceilingZ);
    school.anchor = school.home;

    // Gradual population replenishment with smooth fade-in / fade-out
    int livingCount = std::max(0, school.activeCount - school.deadCount);
    int cappedTarget = std::min(school.targetFishCount, MAX_FISH_PER_SCHOOL);
    if (livingCount > cappedTarget) {
        int excess = livingCount - cappedTarget;
        for (int i = school.activeCount - 1; i >= 0 && excess > 0; --i) {
            FishAgent& f = school.fishPool[i];
            if (f.lifePhase == eFishLifePhase::ACTIVE || f.lifePhase == eFishLifePhase::SPAWNING) {
                f.lifePhase = eFishLifePhase::DESPAWNING;
                f.isBreaching = false;
                --excess;
            }
        }
    }
    else if (livingCount < cappedTarget && school.mode != eSchoolMode::SCATTER_PANIC) {
        school.spawnAccumulator += school.spawnRatePerSec * dt;
        int toSpawn = std::min(2, static_cast<int>(school.spawnAccumulator));
        if (toSpawn > 0) {
            school.spawnAccumulator -= static_cast<float>(toSpawn);
            CVector entryOffset = -school.headingDir * (sConfig.schoolHalfLength * 0.85f);
            for (int s = 0; s < toSpawn; ++s) {
                SpawnSingleFishInSchool(school, school.anchor + entryOffset, false);
            }
        }
    }

    if (school.activeCount == 0) return;

    CVector centroid(0.0f, 0.0f, 0.0f);
    CVector avgVel(0.0f, 0.0f, 0.0f);
    int samples = 0;
    int breachCount = 0;
    for (int i = 0; i < school.activeCount; ++i) {
        const FishAgent& f = school.fishPool[i];
        if (f.lifePhase == eFishLifePhase::DEAD) continue;
        centroid += f.pos;
        avgVel += f.vel;
        if (f.isBreaching) ++breachCount;
        ++samples;
    }
    school.activeBreachCount = breachCount;

    if (samples > 0) {
        float invN = 1.0f / static_cast<float>(samples);
        centroid *= invN;
        avgVel *= invN;
    }
    else {
        centroid = school.anchor;
    }

    school.centroid = centroid;
    school.lastAvgVel = avgVel;

    CVector flatVel(avgVel.x, avgVel.y, 0.0f);
    if (flatVel.MagnitudeSqr() > 0.08f) {
        CVector targetHead = NormSafe(flatVel, school.headingDir);
        school.headingDir = NormSafe(school.headingDir + (targetHead - school.headingDir) * std::min(1.0f, dt * 2.1f), targetHead);
    }

    school.cachedFwdAxis = NormSafe(school.headingDir, CVector(1.0f, 0.0f, 0.0f));
    school.cachedSideAxis = NormSafe(Cross(CVector(0.0f, 0.0f, 1.0f), school.cachedFwdAxis), CVector(0.0f, 1.0f, 0.0f));
    school.cachedAvgSpeedSq = avgVel.MagnitudeSqr();
    school.cachedAvgTravelDir = (school.cachedAvgSpeedSq > 0.005f) ? NormSafe(avgVel, school.cachedFwdAxis) : school.cachedFwdAxis;

    school.formationScaleLive = 1.0f;
    if (school.mode == eSchoolMode::FEEDING_BALL) {
        school.formationScaleLive *= 0.88f;
    }
    else if (school.mode == eSchoolMode::VORTEX_SWIRL) {
        school.formationScaleLive *= 0.96f;
    }
    else if (sConfig.breathe > 0.0f) {
        school.formationScaleLive *= 1.0f + sConfig.breathe * 0.24f * FastSin(fSimTime * 0.65f + schoolIdx);
    }

    school.blobTarget = centroid;
    if (sConfig.sway > 0.0f) {
        float st = fSimTime + static_cast<float>(schoolIdx) * 11.0f;
        CVector swayOffset(
            (ValueNoise2D(st * 0.11f, 2.3f) - 0.5f),
            (ValueNoise2D(st * 0.10f, 9.7f) - 0.5f),
            (ValueNoise2D(5.1f, st * 0.09f) - 0.5f) * 0.65f
        );
        school.blobTarget += swayOffset * (11.0f * sConfig.sway);
    }

    if (school.mode == eSchoolMode::VORTEX_SWIRL || school.mode == eSchoolMode::FEEDING_BALL) {
        school.swirlPoint = school.anchor;
        school.swirlPoint.z = std::clamp(school.anchor.z + FastSin(fSimTime * 0.45f + schoolIdx) * 1.5f, floorZ, ceilingZ);
    }
    else {
        float a = fSimTime * school.swirlSpeed + static_cast<float>(schoolIdx) * 1.7f;
        CVector off(0.0f, 0.0f, 0.0f);
        switch (school.swimPattern) {
        case eSwimPattern::FIGURE_EIGHT:
            off.x = FastSin(a) * school.swirlRadius;
            off.y = FastSin(a) * FastCos(a) * school.swirlRadius;
            break;
        case eSwimPattern::RACETRACK:
            off.x = FastCos(a) * school.swirlRadius;
            off.y = FastSin(a) * school.swirlRadius * 0.52f;
            break;
        case eSwimPattern::CIRCLE:
        default:
            off.x = FastCos(a) * school.swirlRadius;
            off.y = FastSin(a) * school.swirlRadius;
            break;
        }
        off.z = FastSin(a * 0.85f) * std::min(availableColumn * 0.34f, 2.6f);
        school.swirlPoint = school.anchor + off;
        school.swirlPoint.z = std::clamp(school.swirlPoint.z, floorZ, ceilingZ);
    }

    CVector current = sWaterSense.current2D;
    if (!coarseLod && sConfig.currentInfluence > 0.0f) {
        float wt = fSimTime * 0.18f + static_cast<float>(schoolIdx) * 4.0f;
        current += CVector(
            ValueNoise2D(wt, 1.3f) - 0.5f,
            ValueNoise2D(wt, 6.7f) - 0.5f,
            0.0f
        ) * (sConfig.currentInfluence * 0.55f);
    }

    if (!coarseLod) {
        BuildSpatialGrid(school);
    }

    for (int i = 0; i < school.activeCount; ++i) {
        UpdateIndividualFish(school, i, dt, avgVel, current, coarseLod);
    }

    CompactDeadFishIfNeeded(school, false);
}

CVector CFishSchoolSystem::ComputeBoidSteering(
    SchoolUnit& school,
    int idx,
    float dt,
    const CVector& avgVel,
    const CVector& current,
    bool coarseLod,
    float& outPaceBoost) {

    (void)avgVel;
    FishAgent& f = school.fishPool[idx];
    outPaceBoost = 1.0f;

    const bool panic = (school.mode == eSchoolMode::SCATTER_PANIC) || f.isStartled || (f.fleeTimer > 0.0f);
    const bool vortexSwirl = (!panic && school.mode == eSchoolMode::VORTEX_SWIRL);
    const bool feedingBall = (!panic && school.mode == eSchoolMode::FEEDING_BALL);

    CVector separation(0.0f, 0.0f, 0.0f);
    CVector alignment(0.0f, 0.0f, 0.0f);
    CVector cohesion(0.0f, 0.0f, 0.0f);
    int neighbours = 0;

    if (!coarseLod) {
        const float percSq = sStepCache.perceptionSq;
        const float sepDistSq = sStepCache.sepDistSq;
        const uint32_t gridGen = school.gridGen;
        constexpr int kMaxNeighbors = 6;

        int baseCx = static_cast<int>(std::floor(f.pos.x * FISH_GRID_INV_CELL));
        int baseCy = static_cast<int>(std::floor(f.pos.y * FISH_GRID_INV_CELL));
        for (int dy = -1; dy <= 1 && neighbours < kMaxNeighbors; ++dy) {
            int cy = (baseCy + dy) & FISH_GRID_MASK;
            int rowOff = cy * FISH_GRID_DIM;
            for (int dx = -1; dx <= 1 && neighbours < kMaxNeighbors; ++dx) {
                int cx = (baseCx + dx) & FISH_GRID_MASK;
                int bucket = rowOff + cx;
                int j = (school.gridStamp[bucket] == gridGen) ? school.gridHead[bucket] : -1;
                while (j >= 0) {
                    if (j != idx) {
                        CVector offset = school.fishPool[j].pos - f.pos;
                        float distSq = offset.MagnitudeSqr();
                        if (distSq <= percSq && distSq > 1e-7f) {
                            ++neighbours;
                            alignment += school.fishPool[j].vel;
                            cohesion += school.fishPool[j].pos;

                            if (distSq < sepDistSq) {
                                float invDistSq = 1.0f / std::max(distSq, 0.08f);
                                separation -= offset * invDistSq;
                            }
                            if (neighbours >= kMaxNeighbors) break;
                        }
                    }
                    j = school.gridNext[j];
                }
            }
        }
    }

    CVector steer = current;

    float sepW = sConfig.separationWeight * (panic ? 3.2f : 1.0f);
    float aliW = sConfig.alignmentWeight * (panic ? 0.15f : (vortexSwirl ? 0.72f : 1.0f));
    float cohW = sConfig.cohesionWeight * (panic ? 0.0f : (feedingBall ? 1.25f : 1.0f));

    if (neighbours > 0) {
        float invN = 1.0f / static_cast<float>(neighbours);
        CVector aliDir = NormSafe(alignment * invN, f.vel);
        steer += (aliDir * sConfig.maxSpeed - f.vel) * aliW;

        CVector cohCenter = cohesion * invN;
        CVector toCoh = NormSafe(cohCenter - f.pos, f.vel);
        steer += (toCoh * sConfig.maxSpeed - f.vel) * cohW;

        steer += separation * sepW;
    }

    const CVector& fwdAxis = school.cachedFwdAxis;
    const CVector& sideAxis = school.cachedSideAxis;
    const CVector upAxis(0.0f, 0.0f, 1.0f);

    // Wide 3D dynamic formation slots with vertical wave
    if (!panic && !vortexSwirl && f.lifePhase != eFishLifePhase::DESPAWNING) {
        float flowT = fSimTime * 0.09f + f.slotPhase;
        float dynLong = std::clamp(f.slotLong + FastSin(flowT) * 0.24f, -1.0f, 1.0f);
        float dynLat = std::clamp(f.slotLat + FastCos(flowT * 0.85f) * 0.22f, -1.0f, 1.0f);
        float dynVert = std::clamp(f.slotVert + FastSin(flowT * 1.20f) * 0.28f, -1.0f, 1.0f);

        float longNorm = (dynLong + 1.0f) * 0.5f;
        float halfWidthAtLong = (sConfig.schoolRearHalfWidth + (sConfig.schoolFrontHalfWidth - sConfig.schoolRearHalfWidth) * longNorm) * school.formationScaleLive;
        float halfLen = sConfig.schoolHalfLength * school.formationScaleLive;
        float availableDepth = std::max(1.2f, (school.localWaterZ - sConfig.surfaceMargin) - (school.localSeabedZ + sConfig.seabedMargin));
        float halfHgt = std::min(sConfig.schoolHalfHeight * school.formationScaleLive, availableDepth * 0.44f);

        CVector slotWorldPos = school.blobTarget
            + fwdAxis * (dynLong * halfLen)
            + sideAxis * (dynLat * halfWidthAtLong)
            + upAxis * (dynVert * halfHgt);

        CVector toSlot = slotWorldPos - f.pos;
        float distToSlotSq = toSlot.MagnitudeSqr();
        constexpr float kComfortRadius = 3.5f;
        constexpr float kComfortRadiusSq = kComfortRadius * kComfortRadius;
        if (distToSlotSq > kComfortRadiusSq) {
            float invDist = FastInvSqrt(distToSlotSq);
            float distToSlot = distToSlotSq * invDist;
            float stretchRatio = std::clamp((distToSlot - kComfortRadius) / 14.0f, 0.0f, 1.85f);
            steer += (toSlot * invDist) * (sConfig.maxSpeed * sConfig.formationSpring * stretchRatio);
        }

        if (school.cachedAvgSpeedSq > 0.005f) {
            const CVector& travel = school.cachedAvgTravelDir;
            float lag = Dot(slotWorldPos - f.pos, travel);
            float safeLen = std::max(halfLen, 1.0f);
            steer += (travel * sConfig.maxSpeed - f.vel) * sConfig.groupUnity;

            if (lag > 3.6f) {
                outPaceBoost = 1.0f + std::clamp(lag / safeLen, 0.0f, 1.0f) * 0.42f;
            }
            else if (lag < -4.2f) {
                outPaceBoost = 0.85f;
            }
        }
    }

    if (f.lifePhase == eFishLifePhase::DESPAWNING && !panic) {
        CVector swimOut = NormSafe(CVector(f.vel.x, f.vel.y, -0.22f), school.arriveDir);
        steer += swimOut * (sConfig.maxSpeed * 1.15f);
    }
    else if (panic) {
        CVector threatOrigin = (f.isStartled || f.fleeTimer > 0.0f) ? f.panicOrigin : school.panicPoint;
        CVector away = NormSafe(f.pos - threatOrigin, CVector(1.0f, 0.0f, -0.25f));
        float scatterAngle = (f.wanderSeed * 0.23f) + (static_cast<float>(idx) * 1.13f);
        CVector lateralSpread(FastCos(scatterAngle), FastSin(scatterAngle), -0.28f);
        CVector evadeDir = NormSafe(away * 1.50f + lateralSpread * 0.95f, CVector(1.0f, 0.0f, -0.2f));
        evadeDir.z = std::clamp(evadeDir.z, -0.48f, 0.12f);
        evadeDir = NormSafe(evadeDir, CVector(1.0f, 0.0f, -0.1f));
        steer += evadeDir * (sConfig.maxSpeed * 2.45f);
    }
    else if (vortexSwirl) {
        CVector fromCenter = f.pos - school.swirlPoint;
        CVector flat(fromCenter.x, fromCenter.y, 0.0f);
        float radialDist = flat.Magnitude();
        CVector radialDir = (radialDist > 0.05f) ? (flat * (1.0f / radialDist)) : CVector(1.0f, 0.0f, 0.0f);
        CVector tangent = NormSafe(Cross(upAxis, radialDir), CVector(0.0f, 1.0f, 0.0f));

        float targetRadius = 15.0f + (f.slotLat + 1.0f) * 6.0f;
        float radialError = radialDist - targetRadius;
        float helicalZ = FastSin(fSimTime * 0.55f + f.slotPhase) * 2.8f - fromCenter.z * 0.65f;

        steer += tangent * (sConfig.maxSpeed * 1.50f)
            - radialDir * std::clamp(radialError * 0.48f, -sConfig.maxSpeed, sConfig.maxSpeed)
            + CVector(0.0f, 0.0f, helicalZ);
        outPaceBoost = 1.15f;
    }
    else if (feedingBall) {
        CVector fromCenter = f.pos - school.swirlPoint;
        CVector flat(fromCenter.x, fromCenter.y, 0.0f);
        float radialDist = flat.Magnitude();
        CVector radialDir = (radialDist > 0.05f) ? (flat * (1.0f / radialDist)) : CVector(1.0f, 0.0f, 0.0f);
        CVector tangent = NormSafe(Cross(upAxis, radialDir), CVector(0.0f, 1.0f, 0.0f));
        float targetRadius = 13.0f + (f.slotLong + 1.0f) * 5.0f;
        float radialError = radialDist - targetRadius;
        steer += tangent * (sConfig.maxSpeed * 1.38f)
            - radialDir * std::clamp(radialError * 0.45f, -sConfig.maxSpeed, sConfig.maxSpeed);
    }
    else {
        CVector toLead = school.swirlPoint - f.pos;
        if (toLead.MagnitudeSqr() > 0.6f) {
            steer += NormSafe(toLead) * (sConfig.swirlWeight * sConfig.maxSpeed);
        }
    }

    float wt = fSimTime * 1.05f + f.wanderSeed;
    CVector wander(
        FastSin(wt) * 0.34f + FastCos(wt * 0.51f) * 0.14f,
        FastCos(wt * 0.89f) * 0.34f + FastSin(wt * 0.57f) * 0.14f,
        FastSin(wt * 0.77f + 1.1f) * 0.28f
    );
    steer += wander * (sConfig.wanderWeight * sConfig.maxSpeed);

    if (!coarseLod && !panic) {
        f.dartTimer -= dt;
        if (f.dartTimer <= 0.0f) {
            f.dartTimer = RandRange(3.0f, 9.0f);
            float yawRad = f.yawDeg * kDegToRad;
            CVector rightVec(-FastSin(yawRad), FastCos(yawRad), 0.0f);
            f.vel += rightVec * (RandRange(-1.0f, 1.0f) * sConfig.maxSpeed * 0.38f);
        }
    }

    if (!panic && f.lifePhase != eFishLifePhase::DESPAWNING) {
        CVector fromHome = f.pos - school.anchor;
        float homeDistSq = fromHome.MagnitudeSqr();
        if (homeDistSq > sStepCache.homeGuardRadiusSq) {
            float invDist = FastInvSqrt(homeDistSq);
            float homeDist = homeDistSq * invDist;
            float outside = homeDist / std::max(sConfig.boundsRadius, 0.01f);
            CVector backDir = fromHome * (-invDist);
            float factor = std::clamp((outside - 0.95f) / 0.30f, 0.0f, 1.0f);
            steer += (backDir * sConfig.maxSpeed - f.vel) * (factor * 2.5f);
        }
    }

    // Sub-surface ceiling guard (skipped only for fish actively executing a resurface breach jump)
    float maxCeilingZ = school.localWaterZ - sConfig.surfaceMargin;
    float minFloorZ = std::min(school.localSeabedZ + sConfig.seabedMargin, maxCeilingZ - 0.55f);

    if (!f.isBreaching) {
        if (f.pos.z > maxCeilingZ - 0.65f) {
            float overRatio = std::clamp((f.pos.z - (maxCeilingZ - 0.65f)) / 0.65f, 0.0f, 1.8f);
            steer.z -= sConfig.maxSpeed * (2.2f + overRatio * 3.8f);
        }
    }

    if (f.pos.z < minFloorZ + 0.95f) {
        float underRatio = std::clamp(((minFloorZ + 0.95f) - f.pos.z) / 0.95f, 0.0f, 1.8f);
        steer.z += sConfig.maxSpeed * (2.0f + underRatio * 3.4f);
    }

    return steer;
}

void CFishSchoolSystem::UpdateFishKinematicsAndAnimation(
    SchoolUnit& school,
    FishAgent& f,
    const CVector& steer,
    float paceBoost,
    float dt) {

    bool panic = (school.mode == eSchoolMode::SCATTER_PANIC) || f.isStartled || (f.fleeTimer > 0.0f);

    if (panic && f.isBreaching && f.pos.z <= school.localWaterZ) {
        f.isBreaching = false;
        school.activeBreachCount = std::max(0, school.activeBreachCount - 1);
    }

    if (f.isBreaching) {
        // Ballistic parabolic jump arc above water surface
        bool aboveWater = (f.pos.z > school.localWaterZ);
        if (aboveWater) {
            if (!f.wasAboveWater) {
                f.wasAboveWater = true;
                f.vel.z = f.breachExitVz;
            }
            f.vel.z -= 9.8f * dt;
            f.pos += f.vel * dt;
        }
        else {
            if (f.wasAboveWater && f.vel.z <= 0.0f) {
                f.wasAboveWater = false;
                f.isBreaching = false;
                f.breachExitVz = 0.0f;
                f.breachCooldown = RandRange(3.5f, 9.5f);
                school.activeBreachCount = std::max(0, school.activeBreachCount - 1);
                f.vel.z *= 0.35f;
            }
            else {
                float desiredClimbVz = std::clamp(f.breachExitVz * 0.92f, 2.6f, 6.5f);
                f.vel.z += (desiredClimbVz - f.vel.z) * std::min(1.0f, dt * 8.0f);
                f.pos += f.vel * dt;
            }
        }
    }
    else {
        CVector accel = ClampMag(steer, sConfig.steerForce * (panic ? 1.80f : 1.0f));
        f.vel += accel * dt;

        float boost = (panic ? sConfig.panicSpeedBoost : 1.0f) * paceBoost;
        float curSpeed = f.vel.Magnitude();
        float clampedSpeed = std::clamp(
            curSpeed,
            sConfig.minSpeed * f.personality,
            sConfig.maxSpeed * f.personality * boost
        );

        if (curSpeed > 1e-5f) {
            f.vel = f.vel * (clampedSpeed / curSpeed);
        }
        else {
            f.vel = CVector(clampedSpeed, 0.0f, 0.0f);
        }

        f.pos += f.vel * dt;

        float maxCeilingZ = school.localWaterZ - sConfig.surfaceMargin;
        float minFloorZ = std::min(school.localSeabedZ + sConfig.seabedMargin, maxCeilingZ - 0.55f);
        if (f.pos.z > maxCeilingZ) {
            f.pos.z = maxCeilingZ;
            if (f.vel.z > 0.0f) f.vel.z = -std::fabs(f.vel.z) * 0.25f;
        }
        else if (f.pos.z < minFloorZ) {
            f.pos.z = minFloorZ;
            if (f.vel.z < 0.0f) f.vel.z = std::fabs(f.vel.z) * 0.25f;
        }
    }

    float curSpeed = f.vel.Magnitude();
    if (curSpeed > 0.001f) {
        CVector dir = f.vel * (1.0f / curSpeed);
        float targetYaw = std::atan2(dir.y, dir.x) / kDegToRad;
        float horiz = std::sqrt(dir.x * dir.x + dir.y * dir.y);
        float targetPitch = std::atan2(dir.z, std::max(horiz, 0.0001f)) / kDegToRad;

        CVector rightVec(0.0f, 1.0f, 0.0f);
        if (horiz > 1e-5f) {
            float invHoriz = 1.0f / horiz;
            rightVec = CVector(-dir.y * invHoriz, dir.x * invHoriz, 0.0f);
        }
        float lateral = Dot(steer, rightVec) * sStepCache.invSteerForce;
        float targetBank = f.isBreaching ? (FastSin(fSimTime * 5.0f + f.wanderSeed) * 22.0f) : (-lateral * sConfig.bankAmount);

        float rotLerp = std::min(1.0f, dt * (f.isBreaching ? 12.0f : 9.0f));
        f.yawDeg = targetYaw;
        f.pitchDeg += (targetPitch - f.pitchDeg) * rotLerp;
        f.bankDeg += (targetBank - f.bankDeg) * std::min(1.0f, dt * 6.0f);
    }

    float speedRatio = std::clamp(
        (curSpeed - sConfig.minSpeed) * sStepCache.invSpeedSpan,
        0.0f, 1.0f
    );
    float tailFreq = (5.6f + speedRatio * 7.2f) * (panic ? 1.55f : (f.isBreaching ? 1.35f : 1.0f)) * f.tailTempo;
    f.swimPhase += dt * tailFreq * 2.0f * kPi;
    if (f.swimPhase > 2.0f * kPi) {
        f.swimPhase -= 2.0f * kPi;
    }
}

void CFishSchoolSystem::UpdateIndividualFish(
    SchoolUnit& school,
    int idx,
    float dt,
    const CVector& avgVel,
    const CVector& current,
    bool coarseLod) {

    FishAgent& f = school.fishPool[idx];
    if (f.lifePhase == eFishLifePhase::DEAD) return;

    if (f.fleeTimer > 0.0f) {
        f.fleeTimer = std::max(0.0f, f.fleeTimer - dt);
    }
    if (f.breachCooldown > 0.0f) {
        f.breachCooldown = std::max(0.0f, f.breachCooldown - dt);
    }

    if (school.mode == eSchoolMode::SCATTER_PANIC && (f.pos - school.panicPoint).MagnitudeSqr() < sStepCache.panicDetectRadiusSq) {
        f.fleeTimer = std::max(f.fleeTimer, RandRange(3.0f, 5.2f));
        f.panicOrigin = school.panicPoint;
    }

    if (sFrameCache.hasPlayer && (sFrameCache.isPlayerInWater || sFrameCache.isPlayerOnBoat)) {
        CVector fromPlayer = f.pos - sFrameCache.playerPos;
        float distSq = fromPlayer.MagnitudeSqr();
        if (distSq < 16.0f * 16.0f) {
            f.isStartled = true;
            f.fleeTimer = std::max(f.fleeTimer, 2.8f);
            f.panicOrigin = sFrameCache.playerPos;
        }
        else if (f.isStartled && distSq > 26.0f * 26.0f && f.fleeTimer <= 0.0f) {
            f.isStartled = false;
        }
    }
    else if (f.fleeTimer <= 0.0f) {
        f.isStartled = false;
    }

    // Frequent parabolic surface breaches across all 3 shoals (up to 6 jumpers per shoal)
    if (!coarseLod && !f.isBreaching && sConfig.maxJumpHeight > 0.05f &&
        f.lifePhase == eFishLifePhase::ACTIVE &&
        !f.isStartled && f.fleeTimer <= 0.0f && f.breachCooldown <= 0.0f &&
        school.mode != eSchoolMode::SCATTER_PANIC &&
        school.activeBreachCount < kMaxSimultaneousBreachesPerSchool &&
        f.pos.z > school.localWaterZ - 5.2f) {

        if (RandRange(0.0f, 1.0f) < 0.065f) {
            f.isBreaching = true;
            f.wasAboveWater = false;
            ++school.activeBreachCount;

            // Vary individual jump apex between 28% and 100% of MaxJumpHeight
            float u = RandRange(0.0f, 1.0f);
            float heightRatio = 0.28f + 0.72f * (0.60f * u + 0.40f * u * u);
            float targetApex = std::max(0.15f, sConfig.maxJumpHeight * heightRatio);
            f.breachExitVz = std::sqrt(2.0f * 9.8f * targetApex);

            CVector fwdFlat = NormSafe(CVector(f.vel.x, f.vel.y, 0.0f), school.headingDir);
            float horizSpeed = sConfig.maxSpeed * RandRange(0.92f, 1.16f);
            float climbVz = std::clamp(f.breachExitVz * 0.85f, 2.4f, 6.5f);
            f.vel = fwdFlat * horizSpeed + CVector(0.0f, 0.0f, climbVz);
        }
        else {
            f.breachCooldown = RandRange(0.8f, 2.2f);
        }
    }

    // Smooth alpha fade-in on spawn & fade-out on despawn
    if (f.lifePhase == eFishLifePhase::SPAWNING) {
        f.alpha += f.fadeSpeed * dt;
        if (f.alpha >= 1.0f) {
            f.alpha = 1.0f;
            f.lifePhase = eFishLifePhase::ACTIVE;
        }
    }
    else if (f.lifePhase == eFishLifePhase::ACTIVE) {
        if (!f.isStartled && !f.isBreaching && f.fleeTimer <= 0.0f) {
            float homeDistSq = (f.pos - school.anchor).MagnitudeSqr();
            CVector refPos = sFrameCache.hasPlayer ? sFrameCache.playerPos : sFrameCache.camPos;
            float simDistSq = (f.pos - refPos).MagnitudeSqr();

            if (homeDistSq > sStepCache.maxScatterRadiusSq || simDistSq > sStepCache.simulationDistanceSq) {
                f.lifePhase = eFishLifePhase::DESPAWNING;
            }
        }
    }
    else if (f.lifePhase == eFishLifePhase::DESPAWNING) {
        f.alpha -= (f.fadeSpeed * 0.72f) * dt;
        if (f.alpha <= 0.0f) {
            f.alpha = 0.0f;
            f.lifePhase = eFishLifePhase::DEAD;
            if (f.isBreaching) {
                f.isBreaching = false;
                school.activeBreachCount = std::max(0, school.activeBreachCount - 1);
            }
            ++school.deadCount;
            return;
        }
    }

    float paceBoost = 1.0f;
    CVector steer = ComputeBoidSteering(school, idx, dt, avgVel, current, coarseLod, paceBoost);
    UpdateFishKinematicsAndAnimation(school, f, steer, paceBoost, dt);
}

void CFishSchoolSystem::StepAllSchoolsAndBuildMesh(float dt, uint32_t curFrame) {
    (void)curFrame;
    fSimTime += dt;
    float stepDt = std::min(dt, 0.12f);

    RefreshStepBatchCache();

    const CVector& camPos = sFrameCache.camPos;
    const CVector& camFwd = sFrameCache.camFwd;
    const CVector& camRight = sFrameCache.camRight;
    const CVector& camUp = sFrameCache.camUp;
    const float tanHalfX = sFrameCache.tanHalfFovX;
    const float tanHalfY = sFrameCache.tanHalfFovY;
    const float maxRenderDist = sFrameCache.isCamUnderwater
        ? sConfig.maxRenderDistanceUnderwater
        : sConfig.maxRenderDistanceAboveWater;
    const float schoolBoundR = sStepCache.schoolBoundR;

    bool schoolVisible[FISH_SCHOOL_COUNT] = { false };
    int activeSchools = ClampInt(sConfig.activeSchoolCount, 1, FISH_SCHOOL_COUNT);

    for (int s = 0; s < activeSchools; ++s) {
        SchoolUnit& school = sSchools[s];
        if (!school.initialized) continue;

        CVector toSchool = school.centroid - camPos;
        float distSq = toSchool.MagnitudeSqr();
        float zSchool = Dot(toSchool, camFwd);
        float zClamped = std::max(zSchool, 1.0f);

        bool inFrustum = (zSchool >= -schoolBoundR && zSchool <= maxRenderDist + schoolBoundR) &&
            (std::fabs(Dot(toSchool, camRight)) <= (zClamped * tanHalfX + schoolBoundR)) &&
            (std::fabs(Dot(toSchool, camUp)) <= (zClamped * tanHalfY + schoolBoundR));

        int livingCount = std::max(0, school.activeCount - school.deadCount);
        schoolVisible[s] = inFrustum && (livingCount > 0);

        ++school.stepSkipCounter;
        bool isVeryFarOrCulled = (!inFrustum && distSq > 4900.0f) || (distSq > 22500.0f);
        bool isMidDistance = (distSq > 5625.0f);

        if (isVeryFarOrCulled) {
            if ((school.stepSkipCounter & 3u) != 0u) {
                continue;
            }
            UpdateSchoolLifecycleAndPoI(s, std::min(stepDt * 4.0f, 0.22f), true);
        }
        else if (isMidDistance) {
            if ((school.stepSkipCounter & 1u) != 0u) {
                continue;
            }
            UpdateSchoolLifecycleAndPoI(s, std::min(stepDt * 2.0f, 0.16f), false);
        }
        else {
            UpdateSchoolLifecycleAndPoI(s, stepDt, false);
        }
    }

    nLastAppliedThreatSerial = sWaterSense.threatSerial;

    PrepareMeshBatchParams();

    size_t totalVertsBuilt = 0;
    const size_t maxBufferVerts = static_cast<size_t>(MAX_TOTAL_FISH) * kMaxVertsPerFish;
    bool anyFading = false;
    constexpr float kFishMargin = 1.5f;

    for (int s = 0; s < activeSchools; ++s) {
        if (!schoolVisible[s]) continue;
        const SchoolUnit& school = sSchools[s];
        const float waterZ = school.localWaterZ;

        for (int i = 0; i < school.activeCount; ++i) {
            const FishAgent& f = school.fishPool[i];
            if (f.lifePhase == eFishLifePhase::DEAD || f.alpha <= 0.01f) continue;

            float submergeDepth = std::max(0.0f, waterZ - f.pos.z);
            if (!sFrameCache.isCamUnderwater && !f.isBreaching && submergeDepth > sMeshParams.maxVisibleSubmergeDepth) {
                continue;
            }

            CVector rel = f.pos - camPos;
            float zCam = rel.x * camFwd.x + rel.y * camFwd.y + rel.z * camFwd.z;
            if (zCam < -kFishMargin || zCam > maxRenderDist) continue;

            float zTest = (zCam > 0.4f) ? zCam : 0.4f;
            float xCam = rel.x * camRight.x + rel.y * camRight.y + rel.z * camRight.z;
            if (std::fabs(xCam) > zTest * tanHalfX + kFishMargin) continue;

            float yCam = rel.x * camUp.x + rel.y * camUp.y + rel.z * camUp.z;
            if (std::fabs(yCam) > zTest * tanHalfY + kFishMargin) continue;

            float tNear = std::clamp((zTest - 0.8f) * sMeshParams.nearFadeInvSpan, 0.0f, 1.0f);
            float nearFade = tNear * tNear * (3.0f - 2.0f * tNear);

            float tFar = std::clamp((zTest - sMeshParams.farFadeStart) * sMeshParams.farFadeInvSpan, 0.0f, 1.0f);
            float farFade = 1.0f - (tFar * tFar * (3.0f - 2.0f * tFar));

            float distSq = rel.MagnitudeSqr();
            float invDist = FastInvSqrt(std::max(distSq, 0.01f));

            float depthFade = 1.0f;
            float depthTintBlend = 0.0f;
            if (f.pos.z > waterZ) {
                depthFade = 1.0f;
                depthTintBlend = 0.0f;
            }
            else if (!sFrameCache.isCamUnderwater) {
                float viewDownCos = std::clamp(-rel.z * invDist, 0.12f, 1.0f);
                float grazingVeil = (1.0f - viewDownCos) * 0.36f;
                float tDepth = std::clamp(submergeDepth * sMeshParams.invSubmergeDepthSpan, 0.0f, 1.0f);

                float surfaceTransmission = std::clamp(0.76f - grazingVeil * 0.45f - tDepth * 0.52f, 0.14f, 0.78f);
                depthFade = surfaceTransmission;
                depthTintBlend = std::clamp(0.24f + grazingVeil + tDepth * 0.46f, 0.24f, 0.78f);
            }
            else {
                depthTintBlend = std::clamp((zTest / std::max(maxRenderDist, 1.0f)) * 0.65f, 0.0f, 0.65f);
            }

            float effectiveAlpha = f.alpha * nearFade * farFade * depthFade;
            if (effectiveAlpha <= 0.018f) continue;

            if (totalVertsBuilt + kMaxVertsPerFish > maxBufferVerts) break;
            if (effectiveAlpha < 0.96f) anyFading = true;

            totalVertsBuilt += BuildFishMesh(f, waterZ, totalVertsBuilt, distSq, effectiveAlpha, depthTintBlend);
        }
    }

    bAnyFishFading.store(anyFading, std::memory_order_relaxed);
    nReadyVertexCount.store(totalVertsBuilt, std::memory_order_release);
}

// ============================================================================
// 3D Volumetric S-Wave Fish Mesh Builder (Silver / Cobalt-Blue / Gold)
// ============================================================================

void CFishSchoolSystem::PrepareMeshBatchParams() {
    sMeshParams.baseHalfLen = std::max(sConfig.bodyLength, 0.35f) * 0.50f;
    sMeshParams.baseHalfWidth = std::max(sConfig.bodyWidth, 0.08f) * 0.50f;
    sMeshParams.isCamUnderwater = sFrameCache.isCamUnderwater;

    sMeshParams.waterFogR = sWaterSense.waterFogR;
    sMeshParams.waterFogG = sWaterSense.waterFogG;
    sMeshParams.waterFogB = sWaterSense.waterFogB;

    const float lR = sWaterSense.lightR;
    const float lG = sWaterSense.lightG;
    const float lB = sWaterSense.lightB;

    sMeshParams.dorsalR = 38.0f * lR;  sMeshParams.dorsalG = 86.0f * lG;  sMeshParams.dorsalB = 152.0f * lB; sMeshParams.dorsalA = 236.0f;
    sMeshParams.silverR = 208.0f * lR; sMeshParams.silverG = 222.0f * lG; sMeshParams.silverB = 232.0f * lB; sMeshParams.silverA = 236.0f;
    sMeshParams.goldR   = 238.0f * lR; sMeshParams.goldG   = 198.0f * lG; sMeshParams.goldB   = 104.0f * lB; sMeshParams.goldA   = 236.0f;
    sMeshParams.bellyR  = 226.0f * lR; sMeshParams.bellyG  = 238.0f * lG; sMeshParams.bellyB  = 244.0f * lB; sMeshParams.bellyA  = 230.0f;

    const float maxRenderDist = sFrameCache.isCamUnderwater
        ? std::max(sConfig.maxRenderDistanceUnderwater, 20.0f)
        : std::max(sConfig.maxRenderDistanceAboveWater, 20.0f);
    sMeshParams.maxRenderDist = maxRenderDist;
    sMeshParams.nearFadeInvSpan = 1.0f / 2.2f;
    sMeshParams.farFadeStart = maxRenderDist * 0.60f;
    sMeshParams.farFadeInvSpan = 1.0f / std::max(maxRenderDist - sMeshParams.farFadeStart, 0.001f);
    sMeshParams.maxVisibleSubmergeDepth = 15.5f;
    sMeshParams.invSubmergeDepthSpan = 1.0f / sMeshParams.maxVisibleSubmergeDepth;
}

size_t CFishSchoolSystem::BuildFishMesh(
    const FishAgent& f,
    float waterZ,
    size_t vertexOffset,
    float distToCamSq,
    float effectiveAlpha,
    float depthBlend) {

    (void)waterZ;
    const float yawRad = f.yawDeg * kDegToRad;
    const float pitchRad = f.pitchDeg * kDegToRad;
    const float cosP = FastCos(pitchRad);

    const CVector fwd(
        FastCos(yawRad) * cosP,
        FastSin(yawRad) * cosP,
        FastSin(pitchRad)
    );

    const CVector worldUp(0.0f, 0.0f, 1.0f);
    const CVector flatRight = NormSafe(Cross(fwd, worldUp), CVector(0.0f, 1.0f, 0.0f));
    const CVector localUp = Cross(flatRight, fwd);

    const float bankRad = f.bankDeg * kDegToRad;
    const float cosB = FastCos(bankRad);
    const float sinB = FastSin(bankRad);

    const CVector right = flatRight * cosB + localUp * sinB;
    const CVector up = localUp * cosB - flatRight * sinB;

    const float halfLen = sMeshParams.baseHalfLen * f.sizeScale;
    const float halfW = sMeshParams.baseHalfWidth * f.sizeScale;
    const float halfH = halfW * 1.28f;

    // 4-station travelling sine wave so the entire 3D spine curves in an organic S-wave
    const float noseFlex     = FastSin(f.swimPhase + 0.45f) * (halfW * 0.14f);
    const float midFlex      = FastSin(f.swimPhase - 0.55f) * (halfW * 0.34f);
    const float peduncleFlex = FastSin(f.swimPhase - 1.45f) * (halfW * 0.78f);
    const float tailSwing    = FastSin(f.swimPhase - 2.35f) * (halfW * 1.55f);

    // 3D volumetric diamond cross-section stations
    const CVector pNose        = f.pos + fwd * (halfLen * 1.12f) + right * noseFlex;
    const CVector midCenter    = f.pos + fwd * (halfLen * 0.18f) + right * midFlex;
    const CVector pDorsalMid   = midCenter + up * halfH;
    const CVector pBellyMid    = midCenter - up * (halfH * 0.92f);
    const CVector pSideL       = midCenter - right * halfW;
    const CVector pSideR       = midCenter + right * halfW;

    const CVector pedCenter    = f.pos - fwd * (halfLen * 0.62f) + right * peduncleFlex;
    const CVector pPedTop      = pedCenter + up * (halfH * 0.42f);
    const CVector pPedBot      = pedCenter - up * (halfH * 0.40f);
    const CVector pPedL        = pedCenter - right * (halfW * 0.36f);
    const CVector pPedR        = pedCenter + right * (halfW * 0.36f);

    const CVector pTailTop     = f.pos - fwd * (halfLen * 1.18f) + up * (halfH * 0.90f) + right * tailSwing;
    const CVector pTailBot     = f.pos - fwd * (halfLen * 1.18f) - up * (halfH * 0.86f) + right * tailSwing;

    // Dynamic silver-gold flank glint modulated by bank angle & swim phase
    const float glintFactor = std::clamp(0.42f + 0.48f * std::fabs(sinB) + 0.18f * FastSin(f.swimPhase * 0.5f + f.wanderSeed), 0.15f, 0.95f);
    const float invGlint = 1.0f - glintFactor;
    const float flankBaseR = sMeshParams.silverR * invGlint + sMeshParams.goldR * glintFactor;
    const float flankBaseG = sMeshParams.silverG * invGlint + sMeshParams.goldG * glintFactor;
    const float flankBaseB = sMeshParams.silverB * invGlint + sMeshParams.goldB * glintFactor;

    const float invBlend = 1.0f - depthBlend;
    const float fogAddR = sMeshParams.waterFogR * depthBlend;
    const float fogAddG = sMeshParams.waterFogG * depthBlend;
    const float fogAddB = sMeshParams.waterFogB * depthBlend;

    const RwRGBA colDorsal{
        static_cast<RwUInt8>(std::clamp(sMeshParams.dorsalR * invBlend + fogAddR, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.dorsalG * invBlend + fogAddG, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.dorsalB * invBlend + fogAddB, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.dorsalA * effectiveAlpha, 0.0f, 255.0f))
    };
    const RwRGBA colFlank{
        static_cast<RwUInt8>(std::clamp(flankBaseR * invBlend + fogAddR, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(flankBaseG * invBlend + fogAddG, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(flankBaseB * invBlend + fogAddB, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.silverA * effectiveAlpha, 0.0f, 255.0f))
    };
    const RwRGBA colBelly{
        static_cast<RwUInt8>(std::clamp(sMeshParams.bellyR * invBlend + fogAddR, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.bellyG * invBlend + fogAddG, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.bellyB * invBlend + fogAddB, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.bellyA * effectiveAlpha, 0.0f, 255.0f))
    };

    const bool directDx9 = (sBackendMode == eFishRenderBackend::DIRECT_D3D9_SOLID);
    RwIm3DVertex* vOut = directDx9 ? nullptr : &sVertexBuffer[vertexOffset];
    DX9FishVertex* dxOut = directDx9 ? &sDx9VertexBuffer[vertexOffset] : nullptr;

    auto setV = [&](size_t idx, const CVector& p, const RwRGBA& c, float u, float v) {
        if (directDx9) {
            dxOut[idx].x = p.x;
            dxOut[idx].y = p.y;
            dxOut[idx].z = p.z;
            dxOut[idx].color = (static_cast<uint32_t>(c.alpha) << 24) |
                (static_cast<uint32_t>(c.red) << 16) |
                (static_cast<uint32_t>(c.green) << 8) |
                static_cast<uint32_t>(c.blue);
        }
        else {
            RwIm3DVertexSetPos(&vOut[idx], p.x, p.y, p.z);
            RwIm3DVertexSetRGBA(&vOut[idx], c.red, c.green, c.blue, c.alpha);
            RwIm3DVertexSetU(&vOut[idx], u);
            RwIm3DVertexSetV(&vOut[idx], v);
        }
    };

    // Low LOD (>= 48m): 4-triangle 3D volumetric silhouette
    if (distToCamSq >= sStepCache.lodSwitchDistSq) {
        setV(0,  pNose,     colDorsal, 0.50f, 0.00f);
        setV(1,  pSideL,    colFlank,  0.10f, 0.42f);
        setV(2,  pSideR,    colFlank,  0.90f, 0.42f);

        setV(3,  pNose,     colDorsal, 0.50f, 0.00f);
        setV(4,  pDorsalMid,colDorsal, 0.50f, 0.42f);
        setV(5,  pBellyMid, colBelly,  0.50f, 0.42f);

        setV(6,  pSideL,    colFlank,  0.10f, 0.42f);
        setV(7,  pedCenter, colFlank,  0.50f, 0.74f);
        setV(8,  pSideR,    colFlank,  0.90f, 0.42f);

        setV(9,  pedCenter, colFlank,  0.50f, 0.74f);
        setV(10, pTailTop,  colDorsal, 0.25f, 1.00f);
        setV(11, pTailBot,  colBelly,  0.75f, 1.00f);
        return kVertsPerFishLow;
    }

    // High LOD (< 48m): 12-triangle full 3D volumetric fish with S-wave flexing body & fins
    const CVector pDorsalFin = midCenter - fwd * (halfLen * 0.22f) + up * (halfH * 1.62f);
    const CVector pPecL      = midCenter - fwd * (halfLen * 0.08f) - right * (halfW * 2.05f) - up * (halfH * 0.35f);
    const CVector pPecR      = midCenter - fwd * (halfLen * 0.08f) + right * (halfW * 2.05f) - up * (halfH * 0.35f);

    // 0-3: Front 3D Pyramid
    setV(0,  pNose,      colDorsal, 0.50f, 0.00f);
    setV(1,  pDorsalMid, colDorsal, 0.50f, 0.38f);
    setV(2,  pSideR,     colFlank,  0.88f, 0.38f);

    setV(3,  pNose,      colDorsal, 0.50f, 0.00f);
    setV(4,  pSideL,     colFlank,  0.12f, 0.38f);
    setV(5,  pDorsalMid, colDorsal, 0.50f, 0.38f);

    setV(6,  pNose,      colFlank,  0.50f, 0.00f);
    setV(7,  pSideR,     colFlank,  0.88f, 0.38f);
    setV(8,  pBellyMid,  colBelly,  0.50f, 0.38f);

    setV(9,  pNose,      colFlank,  0.50f, 0.00f);
    setV(10, pBellyMid,  colBelly,  0.50f, 0.38f);
    setV(11, pSideL,     colFlank,  0.12f, 0.38f);

    // 4-7: Rear 3D Tapered Body
    setV(12, pDorsalMid, colDorsal, 0.50f, 0.38f);
    setV(13, pPedTop,    colDorsal, 0.50f, 0.74f);
    setV(14, pSideR,     colFlank,  0.88f, 0.38f);

    setV(15, pDorsalMid, colDorsal, 0.50f, 0.38f);
    setV(16, pSideL,     colFlank,  0.12f, 0.38f);
    setV(17, pPedTop,    colDorsal, 0.50f, 0.74f);

    setV(18, pBellyMid,  colBelly,  0.50f, 0.38f);
    setV(19, pSideR,     colFlank,  0.88f, 0.38f);
    setV(20, pPedBot,    colBelly,  0.50f, 0.74f);

    setV(21, pBellyMid,  colBelly,  0.50f, 0.38f);
    setV(22, pPedBot,    colBelly,  0.50f, 0.74f);
    setV(23, pSideL,     colFlank,  0.12f, 0.38f);

    // 8: Dorsal Ridge Fin
    setV(24, pDorsalMid, colDorsal, 0.50f, 0.38f);
    setV(25, pDorsalFin, colDorsal, 0.50f, 0.54f);
    setV(26, pPedTop,    colDorsal, 0.50f, 0.74f);

    // 9: Left Pectoral Fin
    setV(27, pSideL,     colFlank,  0.12f, 0.38f);
    setV(28, pPecL,      colBelly,  0.00f, 0.56f);
    setV(29, pPedL,      colFlank,  0.35f, 0.70f);

    // 10: Right Pectoral Fin
    setV(30, pSideR,     colFlank,  0.88f, 0.38f);
    setV(31, pPedR,      colFlank,  0.65f, 0.70f);
    setV(32, pPecR,      colBelly,  1.00f, 0.56f);

    // 11: Oscillating Caudal Tail Fin
    setV(33, pedCenter,  colFlank,  0.50f, 0.74f);
    setV(34, pTailTop,   colDorsal, 0.25f, 1.00f);
    setV(35, pTailBot,   colBelly,  0.75f, 1.00f);
    return kVertsPerFishHigh;
}

void CFishSchoolSystem::RenderViaRwIm3D(size_t totalVerts) {
    if (totalVerts < 3) return;

    const bool useFadeBlend = bAnyFishFading.load(std::memory_order_relaxed);
    RwRaster* batchRaster = (sBackendMode == eFishRenderBackend::RW_IM3D_TEXTURED) ? pCachedProcRaster : nullptr;

    void* prevZTest = nullptr;
    void* prevZWrite = nullptr;
    void* prevCullMode = nullptr;
    void* prevFogEnable = nullptr;
    void* prevShadeMode = nullptr;
    void* prevTexFilter = nullptr;
    void* prevVertexAlpha = nullptr;
    void* prevSrcBlend = nullptr;
    void* prevDestBlend = nullptr;
    void* prevAlphaTestFunc = nullptr;
    void* prevAlphaTestRef = nullptr;
    void* prevTexRaster = nullptr;

    RwRenderStateGet(rwRENDERSTATEZTESTENABLE, &prevZTest);
    RwRenderStateGet(rwRENDERSTATEZWRITEENABLE, &prevZWrite);
    RwRenderStateGet(rwRENDERSTATECULLMODE, &prevCullMode);
    RwRenderStateGet(rwRENDERSTATEFOGENABLE, &prevFogEnable);
    RwRenderStateGet(rwRENDERSTATESHADEMODE, &prevShadeMode);
    RwRenderStateGet(rwRENDERSTATETEXTUREFILTER, &prevTexFilter);
    RwRenderStateGet(rwRENDERSTATEVERTEXALPHAENABLE, &prevVertexAlpha);
    RwRenderStateGet(rwRENDERSTATESRCBLEND, &prevSrcBlend);
    RwRenderStateGet(rwRENDERSTATEDESTBLEND, &prevDestBlend);
    RwRenderStateGet(rwRENDERSTATEALPHATESTFUNCTION, &prevAlphaTestFunc);
    RwRenderStateGet(rwRENDERSTATEALPHATESTFUNCTIONREF, &prevAlphaTestRef);
    RwRenderStateGet(rwRENDERSTATETEXTURERASTER, &prevTexRaster);

    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, reinterpret_cast<void*>(TRUE));
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, reinterpret_cast<void*>(useFadeBlend ? FALSE : TRUE));
    RwRenderStateSet(rwRENDERSTATECULLMODE, reinterpret_cast<void*>(rwCULLMODECULLNONE));
    RwRenderStateSet(rwRENDERSTATEFOGENABLE, reinterpret_cast<void*>(FALSE));
    RwRenderStateSet(rwRENDERSTATESHADEMODE, reinterpret_cast<void*>(rwSHADEMODEGOURAUD));
    RwRenderStateSet(rwRENDERSTATETEXTUREFILTER, reinterpret_cast<void*>(rwFILTERLINEAR));
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, reinterpret_cast<void*>(useFadeBlend ? TRUE : FALSE));
    if (useFadeBlend) {
        RwRenderStateSet(rwRENDERSTATESRCBLEND, reinterpret_cast<void*>(rwBLENDSRCALPHA));
        RwRenderStateSet(rwRENDERSTATEDESTBLEND, reinterpret_cast<void*>(rwBLENDINVSRCALPHA));
    }
    RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTION, reinterpret_cast<void*>(rwALPHATESTFUNCTIONALWAYS));
    RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTIONREF, reinterpret_cast<void*>(0));
    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, reinterpret_cast<void*>(batchRaster));

    RwUInt32 vertCount = static_cast<RwUInt32>(totalVerts);
    if (RwIm3DTransform(sVertexBuffer.data(), vertCount, nullptr, rwIM3D_VERTEXUV | rwIM3D_VERTEXRGBA)) {
        RwIm3DRenderPrimitive(rwPRIMTYPETRILIST);
        RwIm3DEnd();
    }

    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, prevTexRaster);
    RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTIONREF, prevAlphaTestRef);
    RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTION, prevAlphaTestFunc);
    RwRenderStateSet(rwRENDERSTATEDESTBLEND, prevDestBlend);
    RwRenderStateSet(rwRENDERSTATESRCBLEND, prevSrcBlend);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, prevVertexAlpha);
    RwRenderStateSet(rwRENDERSTATETEXTUREFILTER, prevTexFilter);
    RwRenderStateSet(rwRENDERSTATESHADEMODE, prevShadeMode);
    RwRenderStateSet(rwRENDERSTATEFOGENABLE, prevFogEnable);
    RwRenderStateSet(rwRENDERSTATECULLMODE, prevCullMode);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, prevZWrite);
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, prevZTest);
}

void CFishSchoolSystem::RenderViaDirectD3D9(size_t totalVerts) {
    static_assert(sizeof(DX9FishVertex) == 16, "DX9FishVertex layout mismatch");
    IDirect3DDevice9* dev = GetD3D9Device();
    if (dev == nullptr || totalVerts < 3) return;

    const bool useFadeBlend = bAnyFishFading.load(std::memory_order_relaxed);
    const DWORD targetZWrite = useFadeBlend ? 0u : 1u;
    const DWORD targetAlpha = useFadeBlend ? 1u : 0u;
    constexpr DWORD kZEnableTrue = static_cast<DWORD>(D3DZB_TRUE);

    DWORD prevLighting = 1u, prevCull = D3DCULL_CCW, prevZEnable = kZEnableTrue, prevZWrite = 1u, prevAlpha = 0u;
    DWORD prevSrcBlend = D3DBLEND_ONE, prevDestBlend = D3DBLEND_ZERO;
    IDirect3DBaseTexture9* prevTex = nullptr;
    DWORD prevFVF = 0;
    D3DMATRIX prevWorld{};
    const D3DMATRIX identityWorld{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };

    dev->GetTransform(D3DTS_WORLD, &prevWorld);
    dev->GetRenderState(D3DRS_LIGHTING, &prevLighting);
    dev->GetRenderState(D3DRS_CULLMODE, &prevCull);
    dev->GetRenderState(D3DRS_ZENABLE, &prevZEnable);
    dev->GetRenderState(D3DRS_ZWRITEENABLE, &prevZWrite);
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &prevAlpha);
    if (useFadeBlend) {
        dev->GetRenderState(D3DRS_SRCBLEND, &prevSrcBlend);
        dev->GetRenderState(D3DRS_DESTBLEND, &prevDestBlend);
    }
    dev->GetTexture(0, &prevTex);
    dev->GetFVF(&prevFVF);

    dev->SetTransform(D3DTS_WORLD, &identityWorld);
    if (prevLighting != 0u) dev->SetRenderState(D3DRS_LIGHTING, 0u);
    if (prevCull != D3DCULL_NONE) dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    if (prevZEnable != kZEnableTrue) dev->SetRenderState(D3DRS_ZENABLE, kZEnableTrue);
    if (prevZWrite != targetZWrite) dev->SetRenderState(D3DRS_ZWRITEENABLE, targetZWrite);
    if (prevAlpha != targetAlpha) dev->SetRenderState(D3DRS_ALPHABLENDENABLE, targetAlpha);
    if (useFadeBlend) {
        if (prevSrcBlend != D3DBLEND_SRCALPHA) dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        if (prevDestBlend != D3DBLEND_INVSRCALPHA) dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    }
    if (prevTex != nullptr) dev->SetTexture(0, nullptr);
    if (prevFVF != (D3DFVF_XYZ | D3DFVF_DIFFUSE)) dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);

    dev->DrawPrimitiveUP(
        D3DPT_TRIANGLELIST,
        static_cast<UINT>(totalVerts / 3),
        sDx9VertexBuffer.data(),
        sizeof(DX9FishVertex)
    );

    dev->SetTransform(D3DTS_WORLD, &prevWorld);
    if (prevFVF != (D3DFVF_XYZ | D3DFVF_DIFFUSE)) dev->SetFVF(prevFVF);
    if (prevTex != nullptr) {
        dev->SetTexture(0, prevTex);
        prevTex->Release();
    }
    if (useFadeBlend) {
        if (prevSrcBlend != D3DBLEND_SRCALPHA) dev->SetRenderState(D3DRS_SRCBLEND, prevSrcBlend);
        if (prevDestBlend != D3DBLEND_INVSRCALPHA) dev->SetRenderState(D3DRS_DESTBLEND, prevDestBlend);
    }
    if (prevAlpha != targetAlpha) dev->SetRenderState(D3DRS_ALPHABLENDENABLE, prevAlpha);
    if (prevZWrite != targetZWrite) dev->SetRenderState(D3DRS_ZWRITEENABLE, targetZWrite);
    if (prevZEnable != kZEnableTrue) dev->SetRenderState(D3DRS_ZENABLE, prevZEnable);
    if (prevCull != D3DCULL_NONE) dev->SetRenderState(D3DRS_CULLMODE, prevCull);
    if (prevLighting != 0u) dev->SetRenderState(D3DRS_LIGHTING, prevLighting);
}

void CFishSchoolSystem::Update(float dt) {
    if (!sConfig.enabled || ResolveFishPerSchool(sConfig) <= 0) {
        return;
    }

    if (!bInitialized) {
        Init(nullptr);
        if (!bInitialized) return;
    }

    uint32_t curFrame = CTimer::m_FrameCounter;
    if (curFrame != 0 && nLastSteppedFrame == curFrame) return;
    nLastSteppedFrame = curFrame;

    if (dt <= 0.0f || dt > 0.25f) {
        dt = 1.0f / 60.0f;
    }

    CPed* player = FindPlayerPed(-1);
    bool isInterior = (CGame::currArea != 0) || (player && player->m_nAreaCode != 0);
    if (isInterior) {
        bSuppressed = true;
        nReadyVertexCount.store(0, std::memory_order_relaxed);
        return;
    }
    bSuppressed = false;

    // Fast-path dormant inland state
    if (!bHasOpenSeaNearby) {
        nReadyVertexCount.store(0, std::memory_order_relaxed);
        PollDormantSeaDiscovery(dt);
        if (!bHasOpenSeaNearby) {
            return;
        }
    }

    WaitForAsyncStep();
    nLastSimTimeMs = CTimer::m_snTimeInMilliseconds;

    RwCamera* activeRwCam = RwCameraGetCurrentCamera();
    if (activeRwCam == nullptr) activeRwCam = Scene.m_pCamera;
    if (activeRwCam == nullptr) activeRwCam = TheCamera.m_pRwCamera;

    RefreshFrameCache(activeRwCam);
    PollWaterWorldStaggered(dt);

    if (!bHasOpenSeaNearby) {
        nReadyVertexCount.store(0, std::memory_order_relaxed);
        return;
    }

    DispatchAsyncStep(dt, curFrame);
}

void CFishSchoolSystem::Render() {
    if (!sConfig.enabled || ResolveFishPerSchool(sConfig) <= 0 || !bInitialized || bSuppressed || !bHasOpenSeaNearby) {
        return;
    }

    uint32_t curFrame = CTimer::m_FrameCounter;
    if (curFrame != 0 && nLastRenderedFrame == curFrame) {
        return;
    }
    nLastRenderedFrame = curFrame;

    WaitForAsyncStep();

    size_t totalVerts = nReadyVertexCount.load(std::memory_order_acquire);
    if (totalVerts < 3) return;

    if (sBackendMode == eFishRenderBackend::DIRECT_D3D9_SOLID) {
        RenderViaDirectD3D9(totalVerts);
    }
    else {
        RenderViaRwIm3D(totalVerts);
    }
}
