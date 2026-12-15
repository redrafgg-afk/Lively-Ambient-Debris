#include "BirdFlockSystem.h"
#include "BirdFlockConfig.h"
#include "../../Core/MathUtils.h"
#include "../../Core/DX9Utils.h"
#include "../../Environment/WindSystem.h"
#include "../../Environment/SurfaceScanner.h"
#include "../Leaf/LeafSystem.h"

#include "common.h"
#include "CWorld.h"
#include "CPed.h"
#include "CVehicle.h"
#include "CWeather.h"
#include "CTimer.h"
#include "CCamera.h"
#include "CScene.h"
#include "CClock.h"
#include "CTimeCycle.h"
#include "CExplosion.h"
#include "CPools.h"
#include "CWanted.h"
#include "CGame.h"
#include "RenderWare.h"
#include <d3d9.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <algorithm>

BirdFlockConfigData CBirdFlockSystem::sConfig;
bool CBirdFlockSystem::bInitialized = false;
bool CBirdFlockSystem::bSuppressed = false;
int CBirdFlockSystem::nBirdsPerFlock = 46;

eBirdRenderBackend CBirdFlockSystem::sBackendMode = eBirdRenderBackend::RW_IM3D_TEXTURED;
std::array<CBirdFlockSystem::FlockUnit, BIRD_FLOCK_COUNT> CBirdFlockSystem::sFlocks;
std::vector<RwIm3DVertex> CBirdFlockSystem::sVertexBuffer;
std::vector<CBirdFlockSystem::DX9BirdVertex> CBirdFlockSystem::sDx9VertexBuffer;
std::array<unsigned int, 16> CBirdFlockSystem::sPrevExplosionCounter{};

CBirdFlockSystem::FrameCache CBirdFlockSystem::sFrameCache;
CBirdFlockSystem::WorldSenseCache CBirdFlockSystem::sWorldSense;
CBirdFlockSystem::StepBatchCache CBirdFlockSystem::sStepCache;
CBirdFlockSystem::MeshBatchParams CBirdFlockSystem::sMeshParams;

RwTexture* CBirdFlockSystem::pProcTexture = nullptr;
RwRaster* CBirdFlockSystem::pProcRaster = nullptr;
RwRaster* CBirdFlockSystem::pCachedProcRaster = nullptr;

std::thread CBirdFlockSystem::sWorkerThread;
std::mutex CBirdFlockSystem::sWorkerMutex;
std::condition_variable CBirdFlockSystem::sWorkerCv;
std::condition_variable CBirdFlockSystem::sWorkerDoneCv;
bool CBirdFlockSystem::bWorkerStop = false;
bool CBirdFlockSystem::bWorkerHasJob = false;
float CBirdFlockSystem::fWorkerJobDt = 0.0f;
uint32_t CBirdFlockSystem::nWorkerJobFrame = 0;
uint32_t CBirdFlockSystem::nAsyncDispatchedFrame = 0xFFFFFFFFu;
std::atomic<size_t> CBirdFlockSystem::nReadyVertexCount{ 0 };
std::atomic<bool> CBirdFlockSystem::bAnyBirdFading{ false };

uint32_t CBirdFlockSystem::nLastSteppedFrame = 0xFFFFFFFFu;
uint32_t CBirdFlockSystem::nLastRenderedFrame = 0xFFFFFFFFu;
uint32_t CBirdFlockSystem::nLastSimTimeMs = 0;
float CBirdFlockSystem::fSimTime = 0.0f;

float CBirdFlockSystem::fEnvPollTimer = 0.0f;
float CBirdFlockSystem::fShotPollTimer = 0.0f;
float CBirdFlockSystem::fExplosionPollTimer = 0.0f;
float CBirdFlockSystem::fEntityPollTimer = 0.0f;
float CBirdFlockSystem::fGroundProbeTimer = 0.0f;
int CBirdFlockSystem::nProbeCursor = 0;
uint32_t CBirdFlockSystem::nLastAppliedThreatSerial = 0;
uint32_t CBirdFlockSystem::nLastAppliedShotSerial = 0;
uint32_t CBirdFlockSystem::nPrevPlayerTotalAmmo = 0xFFFFFFFFu;
uint8_t CBirdFlockSystem::nPrevPlayerWeaponSlot = 0xFFu;

namespace {
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kDegToRad = kPi / 180.0f;
    constexpr float kGoldenAngle = 2.39996322972865332f;
    constexpr float kDriftReturnTime = 3.2f;
    // 7 triangles per bird (Head, Torso, V-Tail, Left/Right Inner & Outer Wings) = 21 vertices
    constexpr uint32_t kVertsPerBird = 21;

    int ResolveBirdsPerFlock(const BirdFlockConfigData& cfg) {
        if (!cfg.enabled) return 0;
        if (CBirdFlockSystem::nBirdsPerFlock >= 0) {
            return ClampInt(CBirdFlockSystem::nBirdsPerFlock, 0, MAX_BIRDS_PER_FLOCK);
        }
        if (cfg.birdsPerFlock >= 0) {
            return ClampInt(cfg.birdsPerFlock, 0, MAX_BIRDS_PER_FLOCK);
        }
        if (cfg.totalBirdCount <= 0) {
            return 0;
        }
        int activeFlocks = ClampInt(cfg.activeFlockCount, 1, BIRD_FLOCK_COUNT);
        return ClampInt(cfg.totalBirdCount / activeFlocks, 1, MAX_BIRDS_PER_FLOCK);
    }
}

void CBirdFlockSystem::SaveDefaultConfig(void* filePtr) {
    CBirdFlockConfig::SaveDefaultConfig(filePtr);
}

void CBirdFlockSystem::LoadConfig(const char* iniPath) {
    CBirdFlockConfig::LoadConfig(iniPath);
    ApplyConfiguredQuotas();
}

void CBirdFlockSystem::ApplyConfiguredQuotas() {
    int activeFlocks = ClampInt(sConfig.activeFlockCount, 1, BIRD_FLOCK_COUNT);
    int perFlock = ResolveBirdsPerFlock(sConfig);
    sConfig.birdsPerFlock = perFlock;
    sConfig.totalBirdCount = perFlock * activeFlocks;

    for (int i = 0; i < BIRD_FLOCK_COUNT; ++i) {
        if (i >= activeFlocks || perFlock <= 0 || !sConfig.enabled) {
            sFlocks[i].targetBirdCount = 0;
        }
        else {
            sFlocks[i].targetBirdCount = perFlock;
        }
    }
}

void CBirdFlockSystem::ResetRuntimeState() {
    sPrevExplosionCounter.fill(0);
    sFrameCache = FrameCache{};
    sWorldSense = WorldSenseCache{};
    sStepCache = StepBatchCache{};
    pCachedProcRaster = nullptr;

    nReadyVertexCount.store(0, std::memory_order_relaxed);
    bAnyBirdFading.store(false, std::memory_order_relaxed);
    bSuppressed = false;

    nLastSteppedFrame = 0xFFFFFFFFu;
    nLastRenderedFrame = 0xFFFFFFFFu;
    nAsyncDispatchedFrame = 0xFFFFFFFFu;
    nLastSimTimeMs = 0;
    fSimTime = 0.0f;

    fEnvPollTimer = 0.0f;
    fShotPollTimer = 0.0f;
    fExplosionPollTimer = 0.0f;
    fEntityPollTimer = 0.0f;
    fGroundProbeTimer = 0.0f;
    nProbeCursor = 0;
    nLastAppliedThreatSerial = 0;
    nLastAppliedShotSerial = 0;
    nPrevPlayerTotalAmmo = 0xFFFFFFFFu;
    nPrevPlayerWeaponSlot = 0xFFu;

    for (int i = 0; i < BIRD_FLOCK_COUNT; ++i) {
        sFlocks[i] = FlockUnit{};
        sFlocks[i].gridGen = 0;
        sFlocks[i].gridStamp.fill(0);
        sFlocks[i].gridHead.fill(-1);
        sFlocks[i].gridNext.fill(-1);
    }

    sFlocks[0].archetype = eFlockArchetype::URBAN_SOARER;
    sFlocks[0].spawnRatePerSec = 9.0f;
    sFlocks[0].preferredAltAboveGround = 34.0f;
    sFlocks[0].swirlRadius = 28.0f;
    sFlocks[0].swirlSpeed = 0.16f;
    sFlocks[0].swirlPattern = eSwirlPattern::FIGURE_EIGHT;

    sFlocks[1].archetype = eFlockArchetype::NATURE_GLIDER;
    sFlocks[1].spawnRatePerSec = 8.0f;
    sFlocks[1].preferredAltAboveGround = 44.0f;
    sFlocks[1].swirlRadius = 34.0f;
    sFlocks[1].swirlSpeed = 0.14f;
    sFlocks[1].swirlPattern = eSwirlPattern::CIRCLE;

    sFlocks[2].archetype = eFlockArchetype::THERMAL_CRUISER;
    sFlocks[2].spawnRatePerSec = 7.5f;
    sFlocks[2].preferredAltAboveGround = 54.0f;
    sFlocks[2].swirlRadius = 38.0f;
    sFlocks[2].swirlSpeed = 0.13f;
    sFlocks[2].swirlPattern = eSwirlPattern::RACETRACK;

    ApplyConfiguredQuotas();
}

int CBirdFlockSystem::GetGridBucket(float x, float y) {
    int cx = static_cast<int>(std::floor(x * BIRD_GRID_INV_CELL)) & BIRD_GRID_MASK;
    int cy = static_cast<int>(std::floor(y * BIRD_GRID_INV_CELL)) & BIRD_GRID_MASK;
    return (cy * BIRD_GRID_DIM) + cx;
}

CVector CBirdFlockSystem::NormSafe(const CVector& v, const CVector& fallback) {
    float magSq = v.MagnitudeSqr();
    if (magSq > 1e-8f) {
        return v * FastInvSqrt(magSq);
    }
    return fallback;
}

float CBirdFlockSystem::Dot(const CVector& a, const CVector& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

CVector CBirdFlockSystem::Cross(const CVector& a, const CVector& b) {
    return VecCross(a, b);
}

float CBirdFlockSystem::RandRange(float minVal, float maxVal) {
    return RandomFloat(minVal, maxVal);
}

float CBirdFlockSystem::ValueNoise2D(float x, float y) {
    float ix = std::floor(x);
    float iy = std::floor(y);
    float fx = x - ix;
    float fy = y - iy;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);

    int32_t ixi = static_cast<int32_t>(ix);
    int32_t iyi = static_cast<int32_t>(iy);
    float a = static_cast<float>(HashCoords2D(ixi, iyi, 4099u) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
    float b = static_cast<float>(HashCoords2D(ixi + 1, iyi, 4099u) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
    float c = static_cast<float>(HashCoords2D(ixi, iyi + 1, 4099u) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
    float d = static_cast<float>(HashCoords2D(ixi + 1, iyi + 1, 4099u) & 0x00FFFFFFu) * (1.0f / 16777216.0f);

    float ab = a + (b - a) * ux;
    float cd = c + (d - c) * ux;
    return ab + (cd - ab) * uy;
}

CVector CBirdFlockSystem::ClampMag(const CVector& v, float maxLen) {
    float magSq = v.MagnitudeSqr();
    if (magSq > maxLen * maxLen && magSq > 1e-8f) {
        return v * (maxLen * FastInvSqrt(magSq));
    }
    return v;
}

float CBirdFlockSystem::GetEffectiveCloudCeiling(float groundZ) {
    if (groundZ > 95.0f) {
        return std::min(groundZ + 66.0f, 238.0f);
    }
    return sConfig.cloudCeilingZ;
}

// ============================================================================
// Async Worker Scheduling (Offloads boid physics + culling off main thread)
// ============================================================================

void CBirdFlockSystem::StartAsyncWorker() {
    if (sWorkerThread.joinable()) return;
    bWorkerStop = false;
    bWorkerHasJob = false;
    sWorkerThread = std::thread(&CBirdFlockSystem::WorkerThreadMain);
}

void CBirdFlockSystem::StopAsyncWorker() {
    if (!sWorkerThread.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(sWorkerMutex);
        bWorkerStop = true;
        bWorkerHasJob = false;
    }
    sWorkerCv.notify_all();
    sWorkerThread.join();
}

void CBirdFlockSystem::WorkerThreadMain() {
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

        StepAllFlocksAndBuildMesh(jobDt, jobFrame);

        {
            std::lock_guard<std::mutex> lock(sWorkerMutex);
            bWorkerHasJob = false;
        }
        sWorkerDoneCv.notify_all();
    }
}

void CBirdFlockSystem::DispatchAsyncStep(float dt, uint32_t curFrame) {
    if (!sWorkerThread.joinable()) {
        StepAllFlocksAndBuildMesh(dt, curFrame);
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

void CBirdFlockSystem::WaitForAsyncStep() {
    if (!sWorkerThread.joinable()) return;
    std::unique_lock<std::mutex> lock(sWorkerMutex);
    if (bWorkerHasJob) {
        sWorkerDoneCv.wait(lock, []() { return !bWorkerHasJob || bWorkerStop; });
    }
}

// ============================================================================
// Main-Thread Frame Cache & Shared Pipeline World Sensing
// ============================================================================

void CBirdFlockSystem::RefreshFrameCache(RwCamera* activeRwCam) {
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

        if (sFrameCache.hasPlayer) {
            sFrameCache.playerPos = (CLeafSystem::bInitialized && !CLeafSystem::bIsSystemSuppressed)
                ? CLeafSystem::sEnv.playerPosCache
                : sFrameCache.player->GetPosition();
            sFrameCache.isPlayerAttacking = (sFrameCache.player->m_ePedState == PEDSTATE_ATTACK);

            CVehicle* veh = FindPlayerVehicle(-1, false);
            if (veh != nullptr) {
                sFrameCache.playerVel = veh->m_vecMoveSpeed * 50.0f;
                bool isAircraft = (veh->m_nVehicleSubClass == VEHICLE_HELI ||
                                   veh->m_nVehicleSubClass == VEHICLE_PLANE);
                sFrameCache.isPlayerAirborne = isAircraft ||
                    ((sFrameCache.playerPos.z - sFlocks[0].localGroundZ) > 6.5f);
            }
            else {
                sFrameCache.playerVel = sFrameCache.player->m_vecMoveSpeed * 50.0f;
                sFrameCache.isPlayerAirborne =
                    ((sFrameCache.playerPos.z - sFlocks[0].localGroundZ) > 5.5f);
            }
        }
        else {
            sFrameCache.playerVel = CVector(0.0f, 0.0f, 0.0f);
            sFrameCache.isPlayerAirborne = false;
            sFrameCache.isPlayerAttacking = false;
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

CVector CBirdFlockSystem::PickAttractivePoI(int flockIdx, const CVector& refPos) {
    float minDist = (flockIdx == 0) ? 75.0f : ((flockIdx == 1) ? 125.0f : 165.0f);
    float maxDist = (flockIdx == 0) ? 270.0f : ((flockIdx == 1) ? 360.0f : 430.0f);

    CVector bestPos = refPos + CVector(
        FastCos(flockIdx * 2.1f + fSimTime * 0.13f) * minDist,
        FastSin(flockIdx * 2.1f + fSimTime * 0.13f) * minDist,
        36.0f
    );
    float bestScore = -1e9f;

    constexpr float kFlockSepRadius = 110.0f;
    constexpr float kFlockSepRadiusSq = kFlockSepRadius * kFlockSepRadius;
    constexpr float kHotspotRadiusSq = 140.0f * 140.0f;

    for (int sample = 0; sample < 4; ++sample) {
        float angle = RandRange(0.0f, 2.0f * kPi) + static_cast<float>(sample) * kGoldenAngle;
        float dist = RandRange(minDist, maxDist);
        float candX = refPos.x + FastCos(angle) * dist;
        float candY = refPos.y + FastSin(angle) * dist;

        float gz = CWorld::FindGroundZForCoord(candX, candY);
        if (gz <= -900.0f) {
            gz = sFlocks[flockIdx].localGroundZ;
        }

        eBiomeZone candBiome = CSurfaceScanner::DetectBiome(CVector(candX, candY, gz));
        float score = RandRange(0.0f, 18.0f);

        for (int other = 0; other < BIRD_FLOCK_COUNT; ++other) {
            if (other == flockIdx || !sFlocks[other].initialized || sFlocks[other].targetBirdCount <= 0) continue;
            float dx = candX - sFlocks[other].poiTarget.x;
            float dy = candY - sFlocks[other].poiTarget.y;
            float sepSq = dx * dx + dy * dy;
            if (sepSq < kFlockSepRadiusSq) {
                score -= (kFlockSepRadius - std::sqrt(sepSq)) * 0.6f;
            }
        }

        if (flockIdx == 0) {
            if (candBiome == eBiomeZone::URBAN) score += 16.0f;
            score += std::clamp(gz, 0.0f, 85.0f) * 0.45f;
            if (sWorldSense.hasCrowdHotspot) {
                float dx = candX - sWorldSense.crowdHotspot.x;
                float dy = candY - sWorldSense.crowdHotspot.y;
                if ((dx * dx + dy * dy) < kHotspotRadiusSq) {
                    score += 24.0f;
                }
            }
        }
        else if (flockIdx == 1) {
            if (candBiome == eBiomeZone::FOREST_RURAL) score += 18.0f;
            if (gz <= 2.5f) {
                score += 28.0f;
            }
            else if (gz > 25.0f) {
                score += std::min(gz * 0.35f, 30.0f);
            }
        }
        else {
            if (candBiome == eBiomeZone::DESERT) score += 16.0f;
            score += (dist / maxDist) * 20.0f;
        }

        float desiredZ = gz + sFlocks[flockIdx].preferredAltAboveGround + RandRange(-6.0f, 12.0f);
        float ceilingZ = GetEffectiveCloudCeiling(gz);
        float floorZ = std::max(gz + sConfig.floorOffsetZ, 18.0f);
        desiredZ = std::clamp(desiredZ, floorZ, ceilingZ - 6.0f);

        if (score > bestScore) {
            bestScore = score;
            bestPos = CVector(candX, candY, desiredZ);
        }
    }

    return bestPos;
}

void CBirdFlockSystem::PollWorldBackendStaggered(float dt) {
    if (!sFrameCache.hasPlayer) return;

    const CVector& playerPos = sFrameCache.playerPos;
    const CVector& camPos = (sFrameCache.camPos.MagnitudeSqr() > 0.01f) ? sFrameCache.camPos : playerPos;

    // 0. Pull live weather- and time-modulated wind from shared CWindSystem
    sWorldSense.sharedWind2D = CVector(
        CWindSystem::vecActiveWindForce.x * 0.045f * sConfig.windInfluence,
        CWindSystem::vecActiveWindForce.y * 0.045f * sConfig.windInfluence,
        0.0f
    );

    // 1. Gunfire & Aim Ray Detection (20 Hz)
    fShotPollTimer += dt;
    if (fShotPollTimer >= 0.05f) {
        fShotPollTimer = 0.0f;

        uintptr_t pedAddr = reinterpret_cast<uintptr_t>(sFrameCache.player);
        uint8_t pedFlags0 = *reinterpret_cast<const uint8_t*>(pedAddr + 0x46C);
        uint8_t pedFlags2 = *reinterpret_cast<const uint8_t*>(pedAddr + 0x46E);
        bool isAimingGun = (pedFlags0 & 0x10) != 0;
        bool isFiringFlag = (pedFlags2 & 0x01) != 0;

        uint8_t activeSlot = *reinterpret_cast<const uint8_t*>(pedAddr + 0x718);
        bool firedProjectile = isFiringFlag || sFrameCache.isPlayerAttacking;

        if (activeSlot < 13) {
            uintptr_t weapAddr = pedAddr + 0x5A0 + static_cast<uintptr_t>(activeSlot) * 0x1C;
            uint32_t weapType = *reinterpret_cast<const uint32_t*>(weapAddr + 0x00);
            uint32_t weapState = *reinterpret_cast<const uint32_t*>(weapAddr + 0x04);
            uint32_t totalAmmo = *reinterpret_cast<const uint32_t*>(weapAddr + 0x0C);

            if (weapType >= 22 && weapType <= 38) {
                if (weapState == 1) {
                    firedProjectile = true;
                }
                if (nPrevPlayerWeaponSlot == activeSlot &&
                    nPrevPlayerTotalAmmo != 0xFFFFFFFFu &&
                    totalAmmo < nPrevPlayerTotalAmmo) {
                    firedProjectile = true;
                }
            }
            nPrevPlayerWeaponSlot = activeSlot;
            nPrevPlayerTotalAmmo = totalAmmo;
        }

        if (firedProjectile) {
            CVector rayOrigin = isAimingGun ? camPos : (playerPos + CVector(0.0f, 0.0f, 1.55f));
            CVector rayDir = NormSafe(sFrameCache.camFwd, sFrameCache.player->GetForward());
            if (!isAimingGun && rayDir.z < 0.04f) {
                rayDir = NormSafe(CVector(rayDir.x, rayDir.y, 0.12f), rayDir);
            }

            sWorldSense.shotOrigin = rayOrigin;
            sWorldSense.shotDir = rayDir;
            ++sWorldSense.shotSerial;
        }
    }

    // 2. Environment & Live TimeCycle Lighting / Horizon Color (every 0.25s)
    fEnvPollTimer += dt;
    if (fEnvPollTimer >= 0.25f) {
        fEnvPollTimer = 0.0f;
        short weather = CWeather::OldWeatherType;
        sWorldSense.badWeather = (weather == WEATHER_RAINY_COUNTRYSIDE ||
            weather == WEATHER_RAINY_SF ||
            weather == WEATHER_SANDSTORM_DESERT ||
            weather == WEATHER_FOGGY_SF);
        uint8_t hour = CClock::ms_nGameClockHours;
        sWorldSense.isNight = (hour >= 20 || hour < 5);

        CWanted* wanted = FindPlayerWanted(-1);
        sWorldSense.playerHostileWanted = (wanted != nullptr && wanted->m_nWantedLevel >= 2);

        const CColourSet& tc = CTimeCycle::m_CurrentColours;
        sWorldSense.skyFogR = static_cast<uint8_t>(std::clamp<int>(tc.m_nSkyBottomRed, 0, 255));
        sWorldSense.skyFogG = static_cast<uint8_t>(std::clamp<int>(tc.m_nSkyBottomGreen, 0, 255));
        sWorldSense.skyFogB = static_cast<uint8_t>(std::clamp<int>(tc.m_nSkyBottomBlue, 0, 255));

        float ambR = tc.m_fAmbientRed + tc.m_fDirectionalRed * 0.35f;
        float ambG = tc.m_fAmbientGreen + tc.m_fDirectionalGreen * 0.35f;
        float ambB = tc.m_fAmbientBlue + tc.m_fDirectionalBlue * 0.35f;
        sWorldSense.lightR = std::clamp(ambR, 0.14f, 1.15f);
        sWorldSense.lightG = std::clamp(ambG, 0.14f, 1.15f);
        sWorldSense.lightB = std::clamp(ambB, 0.16f, 1.15f);
    }

    // 3. Explosions: Reuse CLeafSystem's pre-scanned explosions if active, else fallback scan
    if (CLeafSystem::bInitialized && !CLeafSystem::bIsSystemSuppressed) {
        if (CLeafSystem::nExplosionCount > 0) {
            sWorldSense.threatPos = CLeafSystem::aExplosions[0].pos;
            sWorldSense.threatRadiusSq = 180.0f * 180.0f;
            ++sWorldSense.threatSerial;
        }
    }
    else {
        fExplosionPollTimer += dt;
        if (fExplosionPollTimer >= 0.10f) {
            fExplosionPollTimer = 0.0f;
            CExplosion* explosionPool = reinterpret_cast<CExplosion*>(0xC88950);
            for (int i = 0; i < 16; ++i) {
                CExplosion& exp = explosionPool[i];
                if (exp.m_nType != 0 && exp.m_nActiveCounter > 0) {
                    if (exp.m_nActiveCounter < sPrevExplosionCounter[i] || sPrevExplosionCounter[i] == 0) {
                        sWorldSense.threatPos = exp.m_vecPosition;
                        sWorldSense.threatRadiusSq = 180.0f * 180.0f;
                        ++sWorldSense.threatSerial;
                    }
                    sPrevExplosionCounter[i] = exp.m_nActiveCounter;
                }
                else {
                    sPrevExplosionCounter[i] = 0;
                }
            }
        }
    }

    // 4. Time-sliced Ped & Vehicle Scan (4 Hz), reusing CLeafSystem active vehicle triggers when available
    fEntityPollTimer += dt;
    if (fEntityPollTimer >= 0.25f) {
        fEntityPollTimer = 0.0f;

        if (CLeafSystem::bInitialized && !CLeafSystem::bIsSystemSuppressed && CLeafSystem::nActiveVehCount > 0) {
            for (int v = 0; v < CLeafSystem::nActiveVehCount; ++v) {
                const LeafTriggerSource& vehSrc = CLeafSystem::aActiveVehs[v];
                if (vehSrc.isAircraftRotor || vehSrc.speed > 22.0f) {
                    sWorldSense.threatPos = vehSrc.pos;
                    sWorldSense.threatRadiusSq = vehSrc.isAircraftRotor ? (105.0f * 105.0f) : (70.0f * 70.0f);
                    ++sWorldSense.threatSerial;
                    break;
                }
            }
        }
        else {
            CVehicle* playerVeh = FindPlayerVehicle(-1, false);
            if (playerVeh != nullptr) {
                CVector vehPos = playerVeh->GetPosition();
                float vehSpeedSq = playerVeh->m_vecMoveSpeed.MagnitudeSqr() * 2500.0f;
                bool sirenActive = (playerVeh->bSirenOrAlarm != 0);
                bool isAircraft = (playerVeh->m_nVehicleSubClass == VEHICLE_HELI ||
                                   playerVeh->m_nVehicleSubClass == VEHICLE_PLANE);
                if (isAircraft || vehSpeedSq > (22.0f * 22.0f) || sirenActive) {
                    sWorldSense.threatPos = vehPos;
                    sWorldSense.threatRadiusSq = isAircraft ? (105.0f * 105.0f) : (70.0f * 70.0f);
                    ++sWorldSense.threatSerial;
                }
            }
        }

        sWorldSense.hasCrowdHotspot = false;
        if (CPools::ms_pPedPool != nullptr) {
            int poolSize = std::min(CPools::ms_pPedPool->m_nSize, 48);
            CVector accumCrowd(0.0f, 0.0f, 0.0f);
            int crowdCount = 0;
            for (int i = 0; i < poolSize; i += 2) {
                CPed* ped = CPools::ms_pPedPool->GetAt(i);
                if (ped == nullptr || ped == sFrameCache.player || ped->m_fHealth <= 0.0f) continue;
                CVector pedPos = ped->GetPosition();
                float distToPlayerSq = (pedPos - playerPos).MagnitudeSqr();
                if (distToPlayerSq > 625.0f && distToPlayerSq < 67600.0f) {
                    accumCrowd += pedPos;
                    ++crowdCount;
                }
                if (ped->m_ePedState == PEDSTATE_ATTACK && distToPlayerSq < 90000.0f) {
                    sWorldSense.threatPos = pedPos;
                    sWorldSense.threatRadiusSq = 85.0f * 85.0f;
                    ++sWorldSense.threatSerial;
                }
            }
            if (crowdCount >= 2) {
                sWorldSense.crowdHotspot = accumCrowd * (1.0f / static_cast<float>(crowdCount));
                sWorldSense.hasCrowdHotspot = true;
            }
        }
    }

    // 5. Round-robin single ground probe & PoI relocation (1 raycast per 0.16s)
    fGroundProbeTimer += dt;
    if (fGroundProbeTimer >= 0.16f) {
        fGroundProbeTimer = 0.0f;
        int activeFlocks = ClampInt(sConfig.activeFlockCount, 1, BIRD_FLOCK_COUNT);
        int fIdx = nProbeCursor % activeFlocks;
        ++nProbeCursor;

        FlockUnit& flock = sFlocks[fIdx];
        if (flock.targetBirdCount <= 0) return;

        if (!flock.initialized || flock.birds.empty()) {
            CVector spawnAnchor;
            if (fIdx == 0) {
                CVector fwd = NormSafe(CVector(sFrameCache.camFwd.x, sFrameCache.camFwd.y, 0.0f), CVector(0.0f, 1.0f, 0.0f));
                spawnAnchor = camPos + fwd * 56.0f + CVector(0.0f, 0.0f, 34.0f);
                float gz = CWorld::FindGroundZForCoord(spawnAnchor.x, spawnAnchor.y);
                if (gz > -900.0f) {
                    flock.localGroundZ = gz;
                    spawnAnchor.z = std::clamp(gz + 34.0f, gz + sConfig.floorOffsetZ, GetEffectiveCloudCeiling(gz) - 6.0f);
                }
            }
            else {
                spawnAnchor = PickAttractivePoI(fIdx, playerPos);
            }
            InitializeFlockUnit(fIdx, spawnAnchor, (fIdx == 0) ? 16 : 10);
            return;
        }

        float gz = CWorld::FindGroundZForCoord(flock.home.x, flock.home.y);
        if (gz > -900.0f) {
            flock.localGroundZ = gz;
        }

        float distSqFromPlayer = (flock.home - playerPos).MagnitudeSqr();
        float maxSimSq = sConfig.simulationDistance * sConfig.simulationDistance;
        if (distSqFromPlayer > maxSimSq) {
            for (auto& b : flock.birds) {
                if (!b.isPursued && b.fleeTimer <= 0.0f && b.lifePhase != eBirdLifePhase::DEAD) {
                    b.lifePhase = eBirdLifePhase::DESPAWNING;
                }
            }
            CVector newPoI = PickAttractivePoI(fIdx, playerPos);
            flock.home = newPoI;
            flock.anchor = newPoI;
            flock.poiTarget = newPoI;
            flock.poiInterestTimer = RandRange(24.0f, 40.0f);
        }
        else if (flock.poiInterestTimer <= 0.0f) {
            flock.poiTarget = PickAttractivePoI(fIdx, playerPos);
            flock.poiInterestTimer = RandRange(26.0f, 46.0f);
        }
    }
}

// ============================================================================
// Procedural Texture & Lifecycle
// ============================================================================

void CBirdFlockSystem::CreateProceduralTexture() {
    if (pProcTexture != nullptr) return;

    constexpr int texSize = 64;
    pProcRaster = RwRasterCreate(texSize, texSize, 32, rwRASTERTYPETEXTURE | rwRASTERFORMAT8888);
    if (pProcRaster == nullptr) return;

    RwUInt8* locked = RwRasterLock(pProcRaster, 0, rwRASTERLOCKWRITE);
    if (locked != nullptr) {
        int stride = RwRasterGetStride(pProcRaster) / 4;
        unsigned int* pixels = reinterpret_cast<unsigned int*>(locked);
        std::memset(pixels, 0, texSize * stride * sizeof(unsigned int));

        for (int y = 0; y < texSize; ++y) {
            float v = static_cast<float>(y) / static_cast<float>(texSize - 1);
            for (int x = 0; x < texSize; ++x) {
                float u = (static_cast<float>(x) - 31.5f) / 31.5f;
                float absU = std::fabs(u);

                float tipDarken = 1.0f - 0.38f * std::clamp((absU - 0.35f) / 0.65f, 0.0f, 1.0f);
                float trailDarken = 1.0f - 0.25f * v;
                float shade = tipDarken * trailDarken;

                unsigned char r = static_cast<unsigned char>(std::clamp(225.0f * shade, 95.0f, 238.0f));
                unsigned char g = static_cast<unsigned char>(std::clamp(227.0f * shade, 98.0f, 238.0f));
                unsigned char b = static_cast<unsigned char>(std::clamp(232.0f * shade, 105.0f, 242.0f));
                float edgeFade = 1.0f - std::clamp((v - 0.84f) / 0.16f, 0.0f, 1.0f);
                unsigned char a = static_cast<unsigned char>(240.0f * edgeFade);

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

void CBirdFlockSystem::DestroyProceduralTexture() {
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

void CBirdFlockSystem::Init(const char* iniPath) {
    LoadConfig(iniPath);

    if (!sConfig.enabled || ResolveBirdsPerFlock(sConfig) <= 0) {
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
    std::srand(static_cast<unsigned int>(CTimer::m_snTimeInMilliseconds));
    const size_t maxVerts = static_cast<size_t>(MAX_TOTAL_BIRDS) * kVertsPerBird;
    sVertexBuffer.resize(maxVerts);
    sDx9VertexBuffer.resize(maxVerts);
    CreateProceduralTexture();
    StartAsyncWorker();
    bInitialized = true;

    CPed* player = FindPlayerPed(-1);
    if (player != nullptr) {
        CVector p = player->GetPosition();
        SpawnAllFlocks(CVector(p.x + 32.0f, p.y + 32.0f, p.z + 34.0f));
    }
    else {
        SpawnAllFlocks(CVector(0.0f, 0.0f, 45.0f));
    }
}

void CBirdFlockSystem::Shutdown() {
    StopAsyncWorker();
    for (auto& f : sFlocks) {
        f.birds.clear();
        f.initialized = false;
    }
    sVertexBuffer.clear();
    sDx9VertexBuffer.clear();
    DestroyProceduralTexture();
    bInitialized = false;
    ResetRuntimeState();
}

void CBirdFlockSystem::CycleRenderBackend() {
    WaitForAsyncStep();
    uint8_t next = (static_cast<uint8_t>(sBackendMode) + 1) % 3;
    sBackendMode = static_cast<eBirdRenderBackend>(next);
}

eBirdRenderBackend CBirdFlockSystem::GetRenderBackend() {
    return sBackendMode;
}

int CBirdFlockSystem::GetActiveBirdCount() {
    int total = 0;
    for (const auto& f : sFlocks) {
        total += static_cast<int>(f.birds.size());
    }
    return total;
}

eFlockMode CBirdFlockSystem::GetMode() {
    return sFlocks[0].mode;
}

void CBirdFlockSystem::SetMode(eFlockMode newMode) {
    WaitForAsyncStep();
    for (auto& f : sFlocks) {
        f.mode = newMode;
    }
}

void CBirdFlockSystem::TriggerPanic(const CVector& sourcePos) {
    if (!bInitialized) return;
    WaitForAsyncStep();
    for (auto& f : sFlocks) {
        if ((f.centroid - sourcePos).MagnitudeSqr() < 180.0f * 180.0f) {
            f.mode = eFlockMode::PANIC;
            f.panicPoint = sourcePos;
            f.panicTimer = sConfig.panicDuration;
        }
    }
}

void CBirdFlockSystem::SpawnSingleBirdInFlock(
    FlockUnit& flock,
    const CVector& spawnCenter,
    bool immediateVisible) {

    if (static_cast<int>(flock.birds.size()) >= MAX_BIRDS_PER_FLOCK) return;

    float slotLong = RandRange(-1.0f, 1.0f);
    float slotLat  = RandRange(-1.0f, 1.0f);
    float slotVert = RandRange(-1.0f, 1.0f);

    float longT = (slotLong + 1.0f) * 0.5f;
    float halfW = sConfig.trapRearHalfWidth + (sConfig.trapFrontHalfWidth - sConfig.trapRearHalfWidth) * longT;

    CVector fwd = NormSafe(flock.headingDir, flock.arriveDir);
    CVector side = NormSafe(Cross(CVector(0.0f, 0.0f, 1.0f), fwd), CVector(0.0f, 1.0f, 0.0f));

    CVector trapOffset =
        fwd  * (slotLong * sConfig.trapHalfLength) +
        side * (slotLat  * halfW) +
        CVector(0.0f, 0.0f, slotVert * sConfig.trapHalfHeight);

    BirdAgent b;
    b.pos = spawnCenter + trapOffset + CVector(RandRange(-3.0f, 3.0f), RandRange(-3.0f, 3.0f), RandRange(-1.5f, 1.5f));
    float ceilingZ = GetEffectiveCloudCeiling(flock.localGroundZ);
    float floorZ = std::max(flock.localGroundZ + sConfig.floorOffsetZ, 18.0f);
    b.pos.z = std::clamp(b.pos.z, floorZ, ceilingZ - 2.0f);

    CVector inVel = fwd * (sConfig.maxSpeed * 0.65f);
    b.vel = inVel + CVector(RandRange(-1.2f, 1.2f), RandRange(-1.2f, 1.2f), RandRange(-0.4f, 0.4f));

    b.lifePhase = eBirdLifePhase::SPAWNING;
    b.alpha = immediateVisible ? RandRange(0.05f, 0.22f) : 0.01f;
    b.fadeSpeed = RandRange(0.35f, 0.58f);

    b.slotLong = slotLong;
    b.slotLat = slotLat;
    b.slotVert = slotVert;
    b.slotPhase = RandRange(0.0f, 2.0f * kPi);

    b.isPursued = false;
    b.fleeTimer = 0.0f;

    b.personality = RandRange(0.93f, 1.07f);
    b.flapTempo = 1.0f + RandRange(-sConfig.flapVariation, sConfig.flapVariation);
    b.wanderSeed = RandRange(0.0f, 1000.0f);
    b.diveCooldown = RandRange(2.5f, 11.0f);
    b.wingPhase = RandRange(0.0f, 2.0f * kPi);
    b.twitchTimer = RandRange(1.5f, 6.5f);
    b.glideCooldown = RandRange(0.5f, 6.0f);
    b.driftPhase = -999.0f;

    flock.birds.push_back(b);
}

void CBirdFlockSystem::InitializeFlockUnit(int flockIdx, const CVector& anchorPos, int immediateBirds) {
    FlockUnit& flock = sFlocks[flockIdx];
    flock.birds.clear();
    flock.birds.reserve(MAX_BIRDS_PER_FLOCK);

    if (flock.targetBirdCount <= 0) {
        flock.initialized = false;
        return;
    }

    float ceilingZ = GetEffectiveCloudCeiling(flock.localGroundZ);
    float floorZ = std::max(flock.localGroundZ + sConfig.floorOffsetZ, 18.0f);
    CVector clampedAnchor = anchorPos;
    clampedAnchor.z = std::clamp(clampedAnchor.z, floorZ, ceilingZ - 6.0f);

    flock.home = clampedAnchor;
    flock.anchor = clampedAnchor;
    flock.poiTarget = clampedAnchor;
    flock.centroid = clampedAnchor;
    flock.swirlPoint = clampedAnchor;
    flock.poiInterestTimer = RandRange(24.0f, 40.0f);

    float angle = RandRange(0.0f, 2.0f * kPi);
    flock.arriveDir = CVector(FastCos(angle), FastSin(angle), 0.0f);
    flock.headingDir = flock.arriveDir;
    flock.cachedFwdAxis = flock.headingDir;
    flock.cachedSideAxis = NormSafe(Cross(CVector(0.0f, 0.0f, 1.0f), flock.cachedFwdAxis), CVector(0.0f, 1.0f, 0.0f));

    int cappedTarget = std::min(flock.targetBirdCount, MAX_BIRDS_PER_FLOCK);
    int initialCount = std::clamp(immediateBirds, 1, cappedTarget);
    for (int i = 0; i < initialCount; ++i) {
        SpawnSingleBirdInFlock(flock, clampedAnchor, true);
    }
    flock.spawnAccumulator = 0.0f;
    flock.mode = eFlockMode::CALM_SWIRL;
    flock.lastMode = eFlockMode::CALM_SWIRL;
    flock.initialized = true;
}

void CBirdFlockSystem::SpawnAllFlocks(const CVector& anchorPos) {
    if (!sConfig.enabled || ResolveBirdsPerFlock(sConfig) <= 0) return;
    WaitForAsyncStep();

    int activeFlocks = ClampInt(sConfig.activeFlockCount, 1, BIRD_FLOCK_COUNT);
    for (int i = 0; i < BIRD_FLOCK_COUNT; ++i) {
        if (i >= activeFlocks || sFlocks[i].targetBirdCount <= 0) {
            sFlocks[i].birds.clear();
            sFlocks[i].initialized = false;
            continue;
        }
        float offsetAngle = static_cast<float>(i) * 2.0943951f;
        float offsetDist = (i == 0) ? 0.0f : (115.0f * static_cast<float>(i));
        CVector pos = anchorPos + CVector(
            FastCos(offsetAngle) * offsetDist,
            FastSin(offsetAngle) * offsetDist,
            static_cast<float>(i) * 10.0f
        );
        InitializeFlockUnit(i, pos, (i == 0) ? 16 : 10);
    }
}

void CBirdFlockSystem::DespawnAllFlocks() {
    WaitForAsyncStep();
    for (auto& flock : sFlocks) {
        for (auto& b : flock.birds) {
            if (!b.isPursued && b.fleeTimer <= 0.0f && b.lifePhase != eBirdLifePhase::DEAD) {
                b.lifePhase = eBirdLifePhase::DESPAWNING;
            }
        }
    }
}

void CBirdFlockSystem::SummonInFrontOfCamera(float distanceMeters) {
    if (!bInitialized || !sConfig.enabled) return;
    WaitForAsyncStep();
    RefreshFrameCache(nullptr);

    CVector camPos = sFrameCache.camPos;
    CVector camFwd = sFrameCache.camFwd;
    if (camPos.MagnitudeSqr() < 0.01f && sFrameCache.hasPlayer) {
        camPos = sFrameCache.playerPos + CVector(0.0f, 0.0f, 2.0f);
        camFwd = sFrameCache.player->GetForward();
    }
    camFwd = NormSafe(camFwd, CVector(0.0f, 1.0f, 0.0f));
    CVector flatFwd = NormSafe(CVector(camFwd.x, camFwd.y, 0.0f), CVector(0.0f, 1.0f, 0.0f));

    CVector targetCenter = camPos + flatFwd * std::max(distanceMeters, 46.0f) + CVector(0.0f, 0.0f, 32.0f);
    float gz = CWorld::FindGroundZForCoord(targetCenter.x, targetCenter.y);
    if (gz > -900.0f) {
        sFlocks[0].localGroundZ = gz;
        float ceilingZ = GetEffectiveCloudCeiling(gz);
        float floorZ = std::max(gz + sConfig.floorOffsetZ, 20.0f);
        targetCenter.z = std::clamp(gz + 32.0f, floorZ, ceilingZ - 6.0f);
    }

    if (!sFlocks[0].initialized || sFlocks[0].birds.empty()) {
        InitializeFlockUnit(0, targetCenter, 16);
        return;
    }

    CVector delta = targetCenter - sFlocks[0].centroid;
    for (auto& b : sFlocks[0].birds) {
        b.pos += delta;
    }
    sFlocks[0].home = targetCenter;
    sFlocks[0].anchor = targetCenter;
    sFlocks[0].poiTarget = targetCenter;
    sFlocks[0].centroid = targetCenter;
    sFlocks[0].swirlPoint = targetCenter;
}

// ============================================================================
// Simulation & Boid Physics (Runs on Worker Thread)
// ============================================================================

void CBirdFlockSystem::RefreshStepBatchCache() {
    sStepCache.perceptionSq = sConfig.perception * sConfig.perception;

    float sepDist = std::max(sConfig.separationDistance, sConfig.birdSpacing * 0.78f);
    sStepCache.sepDistSq = sepDist * sepDist;

    sStepCache.boundsRadiusSq = sConfig.boundsRadius * sConfig.boundsRadius;
    sStepCache.homeGuardRadius = sConfig.boundsRadius * 0.95f;
    sStepCache.homeGuardRadiusSq = sStepCache.homeGuardRadius * sStepCache.homeGuardRadius;

    float maxScatter = sConfig.boundsRadius * 1.32f;
    sStepCache.maxScatterRadiusSq = maxScatter * maxScatter;

    float panicDetect = sConfig.boundsRadius * 1.45f;
    sStepCache.panicDetectRadiusSq = panicDetect * panicDetect;

    sStepCache.simulationDistanceSq = sConfig.simulationDistance * sConfig.simulationDistance;
    sStepCache.flockBoundR = sConfig.boundsRadius + 75.0f;

    sStepCache.invSpeedSpan = 1.0f / std::max(sConfig.maxSpeed - sConfig.minSpeed, 0.01f);
    sStepCache.invSteerForce = 1.0f / std::max(sConfig.steerForce, 0.01f);

    float pulloutDist = sConfig.orbitRadius * 0.38f;
    sStepCache.divePulloutDistSq = pulloutDist * pulloutDist;
}

void CBirdFlockSystem::BuildSpatialGrid(FlockUnit& flock) {
    ++flock.gridGen;
    if (flock.gridGen == 0) {
        flock.gridStamp.fill(0);
        flock.gridGen = 1;
    }
    const uint32_t gen = flock.gridGen;

    size_t count = std::min(flock.birds.size(), static_cast<size_t>(MAX_BIRDS_PER_FLOCK));
    for (size_t i = 0; i < count; ++i) {
        if (flock.birds[i].lifePhase == eBirdLifePhase::DEAD) continue;
        int bucket = GetGridBucket(flock.birds[i].pos.x, flock.birds[i].pos.y);
        if (flock.gridStamp[bucket] != gen) {
            flock.gridStamp[bucket] = gen;
            flock.gridHead[bucket] = -1;
        }
        flock.gridNext[i] = flock.gridHead[bucket];
        flock.gridHead[bucket] = static_cast<int>(i);
    }
}

void CBirdFlockSystem::UpdateFlockLifecycleAndPoI(int flockIdx, float dt) {
    FlockUnit& flock = sFlocks[flockIdx];
    if (!flock.initialized) return;

    flock.poiInterestTimer -= dt;

    // 1. Distant gunfire / aim-ray reaction
    if (sWorldSense.shotSerial != nLastAppliedShotSerial) {
        CVector toFlock = flock.centroid - sWorldSense.shotOrigin;
        float proj = std::clamp(Dot(toFlock, sWorldSense.shotDir), 0.0f, 520.0f);
        CVector closestOnRay = sWorldSense.shotOrigin + sWorldSense.shotDir * proj;
        float rayDistSq = (flock.centroid - closestOnRay).MagnitudeSqr();
        float muzzleDistSq = toFlock.MagnitudeSqr();

        if (rayDistSq < 85.0f * 85.0f || muzzleDistSq < 165.0f * 165.0f) {
            CVector threatPt = (rayDistSq < muzzleDistSq) ? closestOnRay : sWorldSense.shotOrigin;
            flock.mode = eFlockMode::PANIC;
            flock.panicPoint = threatPt;
            flock.panicTimer = sConfig.panicDuration;

            for (auto& b : flock.birds) {
                if (b.lifePhase == eBirdLifePhase::DEAD) continue;
                float birdRayDistSq = (b.pos - closestOnRay).MagnitudeSqr();
                if (birdRayDistSq < 52.0f * 52.0f || muzzleDistSq < 140.0f * 140.0f) {
                    b.fleeTimer = std::max(b.fleeTimer, RandRange(4.0f, 6.6f));
                    b.panicOrigin = threatPt;
                }
            }
        }
    }

    // 2. Explosions / fast vehicle / rotor threats
    if (sWorldSense.threatSerial != nLastAppliedThreatSerial) {
        float distSq = (flock.centroid - sWorldSense.threatPos).MagnitudeSqr();
        if (distSq < sWorldSense.threatRadiusSq) {
            flock.mode = eFlockMode::PANIC;
            flock.panicPoint = sWorldSense.threatPos;
            flock.panicTimer = sConfig.panicDuration;
        }
    }

    if (flock.mode == eFlockMode::PANIC && flock.lastMode != eFlockMode::PANIC && flock.panicTimer <= 0.0f) {
        flock.panicPoint = flock.anchor;
        flock.panicTimer = sConfig.panicDuration;
    }
    flock.lastMode = flock.mode;

    if (flock.mode == eFlockMode::PANIC) {
        flock.panicTimer -= dt;
        if (flock.panicTimer <= 0.0f) {
            flock.mode = eFlockMode::CALM_SWIRL;
        }
    }
    else {
        flock.modeAutoTimer -= dt;
        if (sWorldSense.badWeather || sWorldSense.isNight) {
            flock.mode = eFlockMode::HOVER;
            flock.swirlPattern = eSwirlPattern::CIRCLE;
        }
        else if (sWorldSense.playerHostileWanted && sFrameCache.hasPlayer &&
                 (flock.centroid - sFrameCache.playerPos).MagnitudeSqr() < 120.0f * 120.0f) {
            flock.mode = eFlockMode::DIVE_ATTACK;
            flock.diveTarget = sFrameCache.playerPos + CVector(0.0f, 0.0f, 2.2f);
        }
        else if (flock.modeAutoTimer <= 0.0f) {
            if (flock.mode == eFlockMode::CALM_SWIRL) {
                if (sWorldSense.hasCrowdHotspot &&
                    (flock.centroid - sWorldSense.crowdHotspot).MagnitudeSqr() < 130.0f * 130.0f &&
                    RandRange(0.0f, 1.0f) < 0.50f) {
                    flock.mode = eFlockMode::DIVE_ATTACK;
                    flock.modeAutoTimer = RandRange(8.0f, 13.0f);
                    flock.diveTarget = sWorldSense.crowdHotspot + CVector(0.0f, 0.0f, 1.8f);
                }
                else {
                    flock.mode = eFlockMode::HOVER;
                    flock.modeAutoTimer = RandRange(11.0f, 17.0f);
                }
            }
            else {
                flock.mode = eFlockMode::CALM_SWIRL;
                flock.modeAutoTimer = RandRange(24.0f, 38.0f);
            }
        }

        flock.patternAutoTimer -= dt;
        if (flock.patternAutoTimer <= 0.0f && !sWorldSense.badWeather) {
            flock.patternAutoTimer = RandRange(22.0f, 34.0f);
            uint8_t nextPat = (static_cast<uint8_t>(flock.swirlPattern) + 1) % 3;
            flock.swirlPattern = static_cast<eSwirlPattern>(nextPat);
        }
    }

    // Move flock home smoothly toward current PoI
    float ceilingZ = GetEffectiveCloudCeiling(flock.localGroundZ);
    float floorZ = std::max(flock.localGroundZ + sConfig.floorOffsetZ, 18.0f);
    flock.poiTarget.z = std::clamp(flock.poiTarget.z, floorZ, ceilingZ - 6.0f);

    CVector toPoI = flock.poiTarget - flock.home;
    if (toPoI.MagnitudeSqr() > 1.0f) {
        float speed = sConfig.roamSpeed * ((flock.archetype == eFlockArchetype::THERMAL_CRUISER) ? 1.15f : 1.0f);
        flock.home += ClampMag(toPoI, speed * dt);
    }
    else {
        float driftAngle = fSimTime * 0.14f + static_cast<float>(flockIdx) * 2.1f;
        flock.home.x += FastCos(driftAngle) * 1.4f * dt;
        flock.home.y += FastSin(driftAngle) * 1.4f * dt;
    }
    flock.home.z = std::clamp(flock.home.z, floorZ, ceilingZ - 6.0f);
    flock.anchor = flock.home;

    // Gradual bird spawn replenishment according to configured quota
    int livingCount = 0;
    for (const auto& b : flock.birds) {
        if (b.lifePhase == eBirdLifePhase::SPAWNING || b.lifePhase == eBirdLifePhase::ACTIVE) {
            ++livingCount;
        }
    }

    int cappedTarget = std::min(flock.targetBirdCount, MAX_BIRDS_PER_FLOCK);
    if (livingCount > cappedTarget) {
        int excess = livingCount - cappedTarget;
        for (int i = static_cast<int>(flock.birds.size()) - 1; i >= 0 && excess > 0; --i) {
            if (flock.birds[i].lifePhase == eBirdLifePhase::ACTIVE || flock.birds[i].lifePhase == eBirdLifePhase::SPAWNING) {
                flock.birds[i].lifePhase = eBirdLifePhase::DESPAWNING;
                --excess;
            }
        }
    }
    else if (livingCount < cappedTarget && flock.mode != eFlockMode::PANIC) {
        flock.spawnAccumulator += flock.spawnRatePerSec * dt;
        int toSpawn = std::min(2, static_cast<int>(flock.spawnAccumulator));
        if (toSpawn > 0) {
            flock.spawnAccumulator -= static_cast<float>(toSpawn);
            CVector entryOffset = -flock.headingDir * (sConfig.trapHalfLength * 0.85f);
            for (int s = 0; s < toSpawn; ++s) {
                SpawnSingleBirdInFlock(flock, flock.anchor + entryOffset, false);
            }
        }
    }

    if (flock.birds.empty()) return;

    CVector centroid(0.0f, 0.0f, 0.0f);
    CVector avgVel(0.0f, 0.0f, 0.0f);
    int velSamples = 0;
    for (const auto& b : flock.birds) {
        if (b.lifePhase == eBirdLifePhase::DEAD) continue;
        centroid += b.pos;
        avgVel += b.vel;
        ++velSamples;
    }
    if (velSamples > 0) {
        float invN = 1.0f / static_cast<float>(velSamples);
        centroid *= invN;
        avgVel *= invN;
    }
    else {
        centroid = flock.anchor;
    }

    flock.centroid = centroid;
    flock.lastAvgVel = avgVel;

    CVector flatVel(avgVel.x, avgVel.y, 0.0f);
    if (flatVel.MagnitudeSqr() > 0.25f) {
        CVector targetHead = NormSafe(flatVel, flock.headingDir);
        flock.headingDir = NormSafe(flock.headingDir + (targetHead - flock.headingDir) * std::min(1.0f, dt * 1.6f), targetHead);
    }

    flock.cachedFwdAxis = NormSafe(flock.headingDir, CVector(1.0f, 0.0f, 0.0f));
    flock.cachedSideAxis = NormSafe(Cross(CVector(0.0f, 0.0f, 1.0f), flock.cachedFwdAxis), CVector(0.0f, 1.0f, 0.0f));
    flock.cachedAvgSpeedSq = avgVel.MagnitudeSqr();
    flock.cachedAvgTravelDir = (flock.cachedAvgSpeedSq > 0.01f) ? NormSafe(avgVel, flock.cachedFwdAxis) : flock.cachedFwdAxis;

    flock.formationScaleLive = 1.0f;
    if (sConfig.breathe > 0.0f) {
        flock.formationScaleLive *= 1.0f + sConfig.breathe * 0.22f * FastSin(fSimTime * 0.55f + flockIdx);
    }

    flock.blobTarget = centroid;
    if (sConfig.sway > 0.0f) {
        float st = fSimTime + static_cast<float>(flockIdx) * 13.0f;
        CVector swayOffset(
            (ValueNoise2D(st * 0.08f, 3.7f) - 0.5f),
            (ValueNoise2D(st * 0.07f, 11.3f) - 0.5f),
            (ValueNoise2D(7.7f, st * 0.06f) - 0.5f) * 0.35f
        );
        flock.blobTarget += swayOffset * (16.0f * sConfig.sway);
    }

    if (flock.mode == eFlockMode::HOVER) {
        flock.swirlPoint = flock.anchor;
        flock.formationScaleLive *= 0.92f;
    }
    else {
        float a = fSimTime * flock.swirlSpeed + static_cast<float>(flockIdx) * 1.7f;
        CVector off(0.0f, 0.0f, 0.0f);
        switch (flock.swirlPattern) {
        case eSwirlPattern::FIGURE_EIGHT:
            off.x = FastSin(a) * flock.swirlRadius;
            off.y = FastSin(a) * FastCos(a) * flock.swirlRadius;
            break;
        case eSwirlPattern::RACETRACK:
            off.x = FastCos(a) * flock.swirlRadius;
            off.y = FastSin(a) * flock.swirlRadius * 0.55f;
            break;
        case eSwirlPattern::CIRCLE:
        default:
            off.x = FastCos(a) * flock.swirlRadius;
            off.y = FastSin(a) * flock.swirlRadius;
            break;
        }
        off.z = FastSin(a * 0.7f) * flock.swirlRadius * 0.12f;
        flock.swirlPoint = flock.anchor + off;
        flock.swirlPoint.z = std::clamp(flock.swirlPoint.z, floorZ, ceilingZ - 4.0f);
    }

    flock.activeDivers = 0;
    for (const auto& b : flock.birds) {
        if (b.diving && b.lifePhase != eBirdLifePhase::DEAD) {
            ++flock.activeDivers;
        }
    }

    // Blend shared CWindSystem weather-driven wind with localized atmospheric turbulence
    CVector wind = sWorldSense.sharedWind2D;
    if (sConfig.windInfluence > 0.0f) {
        float wt = fSimTime * 0.15f + static_cast<float>(flockIdx) * 5.0f;
        wind += CVector(
            ValueNoise2D(wt, 0.3f) - 0.5f,
            ValueNoise2D(wt, 7.1f) - 0.5f,
            (ValueNoise2D(0.7f, wt) - 0.5f) * 0.30f
        ) * (sConfig.windInfluence * 1.5f);
    }

    BuildSpatialGrid(flock);

    for (size_t i = 0; i < flock.birds.size(); ++i) {
        UpdateIndividualBird(flock, i, dt, avgVel, wind);
    }

    for (size_t i = 0; i < flock.birds.size(); ) {
        if (flock.birds[i].lifePhase == eBirdLifePhase::DEAD) {
            flock.birds[i] = flock.birds.back();
            flock.birds.pop_back();
        }
        else {
            ++i;
        }
    }
}

CVector CBirdFlockSystem::ComputeBoidSteering(
    FlockUnit& flock,
    size_t idx,
    float dt,
    const CVector& avgVel,
    const CVector& wind,
    float& outPaceBoost) {

    (void)avgVel;
    BirdAgent& b = flock.birds[idx];
    outPaceBoost = 1.0f;

    const bool personalPanic = (flock.mode == eFlockMode::PANIC) || b.isPursued || (b.fleeTimer > 0.0f);
    const bool calm = (!personalPanic && flock.mode == eFlockMode::CALM_SWIRL);
    const bool hover = (!personalPanic && flock.mode == eFlockMode::HOVER);
    const bool calmLike = calm || hover;
    const bool diveMode = (!personalPanic && flock.mode == eFlockMode::DIVE_ATTACK);

    if (calmLike) {
        if (b.driftPhase <= -kDriftReturnTime && RandRange(0.0f, 1.0f) < sConfig.drifterChance * dt) {
            b.driftPhase = sConfig.drifterTime * RandRange(0.6f, 1.4f);
            b.driftFwd = RandRange(-0.4f, 1.2f);
            b.driftSide = RandRange(-1.4f, 1.4f);
            b.driftUp = RandRange(-0.25f, 0.55f);
        }
        else {
            b.driftPhase -= dt;
        }
    }
    else {
        b.driftPhase = -999.0f;
    }

    const bool drifting = calmLike && (b.driftPhase > 0.0f);
    const bool returning = calmLike && !drifting && (b.driftPhase > -kDriftReturnTime);

    CVector separation(0.0f, 0.0f, 0.0f);
    CVector alignment(0.0f, 0.0f, 0.0f);
    CVector cohesion(0.0f, 0.0f, 0.0f);
    int neighbours = 0;

    const float percSq = sStepCache.perceptionSq;
    const float sepDistSq = sStepCache.sepDistSq;
    const uint32_t gridGen = flock.gridGen;

    int baseCx = static_cast<int>(std::floor(b.pos.x * BIRD_GRID_INV_CELL));
    int baseCy = static_cast<int>(std::floor(b.pos.y * BIRD_GRID_INV_CELL));
    for (int dy = -1; dy <= 1 && neighbours < 8; ++dy) {
        int cy = (baseCy + dy) & BIRD_GRID_MASK;
        int rowOff = cy * BIRD_GRID_DIM;
        for (int dx = -1; dx <= 1 && neighbours < 8; ++dx) {
            int cx = (baseCx + dx) & BIRD_GRID_MASK;
            int bucket = rowOff + cx;
            int j = (flock.gridStamp[bucket] == gridGen) ? flock.gridHead[bucket] : -1;
            while (j >= 0) {
                if (static_cast<size_t>(j) != idx) {
                    CVector offset = flock.birds[j].pos - b.pos;
                    float distSq = offset.MagnitudeSqr();
                    if (distSq <= percSq && distSq > 1e-7f) {
                        ++neighbours;
                        alignment += flock.birds[j].vel;
                        cohesion += flock.birds[j].pos;

                        if (distSq < sepDistSq) {
                            float invDistSq = 1.0f / std::max(distSq, 0.04f);
                            separation -= offset * invDistSq;
                        }
                        if (neighbours >= 8) break;
                    }
                }
                j = flock.gridNext[j];
            }
        }
    }

    CVector steer = wind;

    float sepW = sConfig.separationWeight * (personalPanic ? 3.2f : 1.0f);
    float aliW = sConfig.alignmentWeight * (drifting ? 0.1f : (personalPanic ? 0.10f : 1.0f));
    float cohW = sConfig.cohesionWeight * ((drifting || personalPanic) ? 0.0f : 1.0f);

    if (neighbours > 0) {
        float invN = 1.0f / static_cast<float>(neighbours);
        CVector aliDir = NormSafe(alignment * invN, b.vel);
        steer += (aliDir * sConfig.maxSpeed - b.vel) * aliW;

        CVector cohCenter = cohesion * invN;
        CVector toCoh = NormSafe(cohCenter - b.pos, b.vel);
        steer += (toCoh * sConfig.maxSpeed - b.vel) * cohW;

        steer += separation * sepW;
    }

    const CVector& fwdAxis = flock.cachedFwdAxis;
    const CVector& sideAxis = flock.cachedSideAxis;
    const CVector upAxis(0.0f, 0.0f, 1.0f);

    if (!drifting && !personalPanic && !diveMode && b.lifePhase != eBirdLifePhase::DESPAWNING) {
        float flowT = fSimTime * 0.055f + b.slotPhase;
        float dynLong = std::clamp(b.slotLong + FastSin(flowT) * 0.24f, -1.0f, 1.0f);
        float dynLat  = std::clamp(b.slotLat  + FastCos(flowT * 0.83f) * 0.22f, -1.0f, 1.0f);
        float dynVert = std::clamp(b.slotVert + FastSin(flowT * 1.17f) * 0.25f, -1.0f, 1.0f);

        float longNorm = (dynLong + 1.0f) * 0.5f;
        float halfWidthAtLong = (sConfig.trapRearHalfWidth + (sConfig.trapFrontHalfWidth - sConfig.trapRearHalfWidth) * longNorm) * flock.formationScaleLive;
        float halfLen = sConfig.trapHalfLength * flock.formationScaleLive;
        float halfHgt = sConfig.trapHalfHeight * flock.formationScaleLive;

        CVector slotWorldPos = flock.blobTarget
            + fwdAxis  * (dynLong * halfLen)
            + sideAxis * (dynLat  * halfWidthAtLong)
            + upAxis   * (dynVert * halfHgt);

        CVector toSlot = slotWorldPos - b.pos;
        float distToSlotSq = toSlot.MagnitudeSqr();
        constexpr float kSlotComfortRadius = 3.8f;
        constexpr float kSlotComfortRadiusSq = kSlotComfortRadius * kSlotComfortRadius;
        if (distToSlotSq > kSlotComfortRadiusSq) {
            float invDist = FastInvSqrt(distToSlotSq);
            float distToSlot = distToSlotSq * invDist;
            float stretchRatio = std::clamp((distToSlot - kSlotComfortRadius) / 18.0f, 0.0f, 1.8f);
            CVector slotDir = toSlot * invDist;
            steer += slotDir * (sConfig.maxSpeed * sConfig.trapSpring * stretchRatio * (returning ? 2.4f : 1.0f));
        }

        if (flock.cachedAvgSpeedSq > 0.01f) {
            const CVector& travel = flock.cachedAvgTravelDir;
            float lag = Dot(slotWorldPos - b.pos, travel);
            float safeLen = std::max(halfLen, 1.0f);
            steer += (travel * sConfig.maxSpeed - b.vel) * sConfig.groupUnity;

            if (lag > 4.5f) {
                outPaceBoost = 1.0f + std::clamp(lag / safeLen, 0.0f, 1.0f) * 0.42f;
            }
            else if (lag < -5.5f) {
                outPaceBoost = 0.86f;
            }
        }
    }
    else if (drifting && flock.cachedAvgSpeedSq > 0.01f) {
        CVector spot = flock.blobTarget
            + fwdAxis  * (b.driftFwd  * sConfig.trapHalfLength)
            + sideAxis * (b.driftSide * sConfig.trapRearHalfWidth)
            + upAxis   * (b.driftUp   * sConfig.trapHalfHeight * 1.6f);
        CVector toSpot = NormSafe(spot - b.pos, fwdAxis);
        steer += toSpot * (sConfig.maxSpeed * 0.85f);
    }

    if (b.lifePhase == eBirdLifePhase::DESPAWNING && !personalPanic) {
        CVector glideOut = NormSafe(CVector(b.vel.x, b.vel.y, 0.15f), flock.arriveDir);
        steer += glideOut * (sConfig.maxSpeed * 1.15f);
    }
    else if (calmLike) {
        CVector toLead = flock.swirlPoint - b.pos;
        if (toLead.MagnitudeSqr() > 1.0f) {
            CVector leadDir = NormSafe(toLead);
            steer += leadDir * (sConfig.swirlWeight * sConfig.maxSpeed * (drifting ? 0.3f : 0.9f));
        }
    }
    else if (personalPanic) {
        CVector threatOrigin = (b.isPursued || b.fleeTimer > 0.0f) ? b.panicOrigin : flock.panicPoint;
        CVector away = NormSafe(b.pos - threatOrigin, CVector(0.0f, 1.0f, 0.35f));
        float scatterAngle = (b.wanderSeed * 0.19f) + (static_cast<float>(idx) * 1.17f) + FastSin(fSimTime * 1.4f + b.wanderSeed) * 0.55f;
        CVector lateralSpread(FastCos(scatterAngle), FastSin(scatterAngle), 0.30f);
        CVector evadeDir = NormSafe(away * 1.45f + lateralSpread * 1.10f, CVector(0.0f, 0.0f, 1.0f));
        evadeDir.z = std::clamp(evadeDir.z, -0.12f, 0.58f);
        evadeDir = NormSafe(evadeDir, CVector(0.0f, 0.0f, 1.0f));
        steer += evadeDir * (sConfig.maxSpeed * 2.45f);
    }
    else if (diveMode) {
        if (!b.diving) {
            b.diveCooldown -= dt;
            if (b.diveCooldown <= 0.0f && flock.activeDivers < sConfig.maxDivers) {
                b.diving = true;
                ++flock.activeDivers;
            }

            CVector fromT = b.pos - flock.diveTarget;
            CVector flat(fromT.x, fromT.y, 0.0f);
            flat = NormSafe(flat, CVector(1.0f, 0.0f, 0.0f));

            CVector ringPoint = flock.diveTarget + flat * sConfig.orbitRadius + CVector(0.0f, 0.0f, sConfig.orbitRadius * 0.70f);
            steer += (ringPoint - b.pos) * 1.5f;

            CVector tangent = NormSafe(Cross(upAxis, flat), CVector(0.0f, 1.0f, 0.0f));
            steer += tangent * (sConfig.maxSpeed * 1.2f);
        }
        else {
            CVector toT = flock.diveTarget - b.pos;
            float distTSq = toT.MagnitudeSqr();
            if (distTSq < sStepCache.divePulloutDistSq) {
                b.diving = false;
                b.diveCooldown = RandRange(5.0f, 13.0f);
                CVector velDir = NormSafe(b.vel);
                steer += (CVector(0.0f, 0.0f, 1.0f) + velDir) * (sConfig.maxSpeed * 2.2f);
            }
            else {
                CVector diveDir = (distTSq > 1e-8f) ? (toT * FastInvSqrt(distTSq)) : CVector(0.0f, 0.0f, -1.0f);
                steer += diveDir * (sConfig.maxSpeed * 2.5f);
            }
        }
    }

    float wt = fSimTime * 0.85f + b.wanderSeed;
    CVector wander(
        FastSin(wt) * 0.35f + FastCos(wt * 0.47f) * 0.15f,
        FastCos(wt * 0.91f) * 0.35f + FastSin(wt * 0.53f) * 0.15f,
        FastSin(wt * 0.67f + 1.3f) * 0.27f
    );
    steer += wander * (sConfig.wanderWeight * sConfig.maxSpeed * (drifting ? 1.5f : 1.0f));

    if (sConfig.twitch > 0.0f && !personalPanic) {
        b.twitchTimer -= dt;
        if (b.twitchTimer <= 0.0f) {
            b.twitchTimer = RandRange(2.5f, 8.0f) * std::max(0.2f, 1.2f - sConfig.twitch);
            float yawRad = b.yawDeg * kDegToRad;
            CVector rightVec(-FastSin(yawRad), FastCos(yawRad), 0.0f);
            CVector kick = rightVec * RandRange(-1.0f, 1.0f) + CVector(0.0f, 0.0f, RandRange(-0.25f, 0.25f));
            kick = NormSafe(kick, rightVec);
            b.vel += kick * (sConfig.maxSpeed * 0.42f * sConfig.twitch);
        }
    }

    if (!personalPanic && b.lifePhase != eBirdLifePhase::DESPAWNING) {
        CVector fromHome = b.pos - flock.anchor;
        float homeDistSq = fromHome.MagnitudeSqr();
        if (homeDistSq > sStepCache.homeGuardRadiusSq) {
            float invDist = FastInvSqrt(homeDistSq);
            float homeDist = homeDistSq * invDist;
            float outside = homeDist / std::max(sConfig.boundsRadius, 0.01f);
            CVector backDir = fromHome * (-invDist);
            float factor = std::clamp((outside - 0.95f) / 0.30f, 0.0f, 1.0f);
            steer += (backDir * sConfig.maxSpeed - b.vel) * (factor * 2.5f);
        }
    }

    float minFloorZ = std::max(flock.localGroundZ + sConfig.floorOffsetZ, 18.0f);
    float maxCeilingZ = GetEffectiveCloudCeiling(flock.localGroundZ);

    if (b.pos.z < minFloorZ) {
        steer.z += sConfig.maxSpeed * (2.4f + (minFloorZ - b.pos.z) * 0.55f);
    }
    else if (b.pos.z > maxCeilingZ - 14.0f) {
        float overRatio = std::clamp((b.pos.z - (maxCeilingZ - 14.0f)) / 14.0f, 0.0f, 1.5f);
        steer.z -= sConfig.maxSpeed * (1.8f + overRatio * 3.2f);
    }

    return steer;
}

void CBirdFlockSystem::UpdateBirdKinematicsAndAnimation(
    FlockUnit& flock,
    BirdAgent& b,
    const CVector& steer,
    float paceBoost,
    float dt) {

    bool personalPanic = (flock.mode == eFlockMode::PANIC) || b.isPursued || (b.fleeTimer > 0.0f);

    CVector accel = ClampMag(steer, sConfig.steerForce * (personalPanic ? 1.65f : 1.0f));
    b.vel += accel * dt;

    float boost = (personalPanic ? sConfig.panicSpeedBoost : (b.diving ? sConfig.diveSpeedBoost : 1.0f)) * paceBoost;
    float curSpeed = b.vel.Magnitude();
    float clampedSpeed = std::clamp(
        curSpeed,
        sConfig.minSpeed * b.personality,
        sConfig.maxSpeed * b.personality * boost
    );

    if (curSpeed > 1e-5f) {
        b.vel = b.vel * (clampedSpeed / curSpeed);
    }
    else {
        b.vel = CVector(clampedSpeed, 0.0f, 0.0f);
    }

    b.pos += b.vel * dt;

    float minFloorZ = std::max(flock.localGroundZ + 6.0f, 14.0f);
    float maxCeilingZ = GetEffectiveCloudCeiling(flock.localGroundZ);
    if (b.pos.z > maxCeilingZ) {
        b.pos.z = maxCeilingZ;
        if (b.vel.z > 0.0f) b.vel.z *= 0.25f;
    }
    else if (b.pos.z < minFloorZ) {
        b.pos.z = minFloorZ;
        if (b.vel.z < 0.0f) b.vel.z *= 0.25f;
    }

    if (clampedSpeed > 0.001f) {
        CVector dir = b.vel * (1.0f / clampedSpeed);
        float targetYaw = std::atan2(dir.y, dir.x) / kDegToRad;
        float horiz = std::sqrt(dir.x * dir.x + dir.y * dir.y);
        float targetPitch = std::atan2(dir.z, std::max(horiz, 0.0001f)) / kDegToRad;

        CVector rightVec(0.0f, 1.0f, 0.0f);
        if (horiz > 1e-5f) {
            float invHoriz = 1.0f / horiz;
            rightVec = CVector(-dir.y * invHoriz, dir.x * invHoriz, 0.0f);
        }
        float lateral = Dot(accel, rightVec) * sStepCache.invSteerForce;
        float targetBank = -lateral * sConfig.bankAmount;

        float rotLerp = std::min(1.0f, dt * 7.0f);
        b.yawDeg = targetYaw;
        b.pitchDeg += (targetPitch - b.pitchDeg) * rotLerp;
        b.bankDeg += (targetBank - b.bankDeg) * std::min(1.0f, dt * 4.5f);

        b.headPitchOffset = -b.pitchDeg * 0.55f;
    }

    float speedRatio = std::clamp(
        (clampedSpeed - sConfig.minSpeed) * sStepCache.invSpeedSpan,
        0.0f, 1.0f
    );
    float flapFreq = (6.5f + speedRatio * 5.5f)
        * (personalPanic ? 1.45f : 1.0f)
        * b.flapTempo
        * (1.0f + 0.12f * sConfig.flapVariation * FastSin(fSimTime * 0.23f + b.wanderSeed));

    if (b.glidePulse > 0.0f) {
        b.glidePulse -= dt;
    }
    else {
        b.glideCooldown -= dt;
        if (b.glideCooldown <= 0.0f) {
            b.glideCooldown = (20.0f + (4.0f - 20.0f) * sConfig.glideAmount) * RandRange(0.7f, 1.3f);
            b.glidePulse = RandRange(0.35f, 0.85f);
        }
    }

    bool wantGlide = b.diving || (sConfig.glideAmount > 0.0f && b.glidePulse > 0.0f) || (b.vel.z < -0.2f * clampedSpeed);
    if (personalPanic) wantGlide = b.diving;
    b.gliding = wantGlide;

    if (!b.gliding) {
        b.wingPhase += dt * flapFreq * 2.0f * kPi;
        if (b.wingPhase > 2.0f * kPi) {
            b.wingPhase -= 2.0f * kPi;
        }
    }
    else {
        b.wingPhase *= std::max(0.0f, 1.0f - dt * 8.0f);
    }
}

void CBirdFlockSystem::UpdateIndividualBird(
    FlockUnit& flock,
    size_t idx,
    float dt,
    const CVector& avgVel,
    const CVector& wind) {

    BirdAgent& b = flock.birds[idx];
    if (b.lifePhase == eBirdLifePhase::DEAD) return;

    if (b.fleeTimer > 0.0f) {
        b.fleeTimer = std::max(0.0f, b.fleeTimer - dt);
    }

    if (flock.mode == eFlockMode::PANIC && (b.pos - flock.panicPoint).MagnitudeSqr() < sStepCache.panicDetectRadiusSq) {
        b.fleeTimer = std::max(b.fleeTimer, RandRange(3.8f, 6.6f));
        b.panicOrigin = flock.panicPoint;
    }

    if (sFrameCache.hasPlayer) {
        CVector fromPlayer = b.pos - sFrameCache.playerPos;
        float distSq = fromPlayer.MagnitudeSqr();
        constexpr float kPursuitDetectDistSq = 82.0f * 82.0f;
        constexpr float kPursuitBreakDistSq  = 100.0f * 100.0f;

        if (distSq < kPursuitDetectDistSq) {
            float playerSpeedSq = sFrameCache.playerVel.MagnitudeSqr();
            float closingDot = Dot(sFrameCache.playerVel, NormSafe(fromPlayer));
            bool activeChase = sFrameCache.isPlayerAirborne ||
                               sFrameCache.isPlayerAttacking ||
                               (playerSpeedSq > 81.0f && closingDot > 3.5f);

            if (activeChase || (b.fleeTimer > 0.0f && distSq < 66.0f * 66.0f)) {
                b.isPursued = true;
                b.fleeTimer = std::max(b.fleeTimer, 4.0f);
                b.panicOrigin = sFrameCache.playerPos;

                if (b.lifePhase == eBirdLifePhase::DESPAWNING && b.alpha > 0.14f) {
                    b.lifePhase = eBirdLifePhase::SPAWNING;
                }
            }
        }
        else if (b.isPursued && distSq > kPursuitBreakDistSq && b.fleeTimer <= 0.0f) {
            b.isPursued = false;
        }
    }
    else if (b.fleeTimer <= 0.0f) {
        b.isPursued = false;
    }

    if (b.lifePhase == eBirdLifePhase::SPAWNING) {
        b.alpha += b.fadeSpeed * dt;
        if (b.alpha >= 1.0f) {
            b.alpha = 1.0f;
            b.lifePhase = eBirdLifePhase::ACTIVE;
        }
    }
    else if (b.lifePhase == eBirdLifePhase::ACTIVE) {
        if (!b.isPursued && b.fleeTimer <= 0.0f) {
            float homeDistSq = (b.pos - flock.anchor).MagnitudeSqr();
            CVector refPos = sFrameCache.hasPlayer ? sFrameCache.playerPos : sFrameCache.camPos;
            float simDistSq = (b.pos - refPos).MagnitudeSqr();

            if (homeDistSq > sStepCache.maxScatterRadiusSq || simDistSq > sStepCache.simulationDistanceSq) {
                b.lifePhase = eBirdLifePhase::DESPAWNING;
            }
        }
    }
    else if (b.lifePhase == eBirdLifePhase::DESPAWNING) {
        b.alpha -= (b.fadeSpeed * 0.65f) * dt;
        if (b.alpha <= 0.0f) {
            b.alpha = 0.0f;
            b.lifePhase = eBirdLifePhase::DEAD;
            return;
        }
    }

    float paceBoost = 1.0f;
    CVector steer = ComputeBoidSteering(flock, idx, dt, avgVel, wind, paceBoost);
    UpdateBirdKinematicsAndAnimation(flock, b, steer, paceBoost, dt);
}

void CBirdFlockSystem::StepAllFlocksAndBuildMesh(float dt, uint32_t curFrame) {
    (void)curFrame;
    fSimTime += dt;
    float stepDt = std::min(dt, 0.10f);

    RefreshStepBatchCache();

    const CVector& camPos = sFrameCache.camPos;
    const CVector& camFwd = sFrameCache.camFwd;
    const CVector& camRight = sFrameCache.camRight;
    const CVector& camUp = sFrameCache.camUp;
    const float tanHalfX = sFrameCache.tanHalfFovX;
    const float tanHalfY = sFrameCache.tanHalfFovY;
    const float maxRenderDist = sConfig.maxRenderDistance;
    const float cloudDeckZ = sConfig.cloudDeckZ;
    const bool camAboveClouds = (camPos.z > cloudDeckZ + 4.0f);
    const float flockBoundR = sStepCache.flockBoundR;

    bool flockVisible[BIRD_FLOCK_COUNT] = { false };
    int activeFlocks = ClampInt(sConfig.activeFlockCount, 1, BIRD_FLOCK_COUNT);

    for (int f = 0; f < activeFlocks; ++f) {
        FlockUnit& flock = sFlocks[f];
        if (!flock.initialized) continue;

        CVector toFlock = flock.centroid - camPos;
        float distSq = toFlock.MagnitudeSqr();
        float zFlock = Dot(toFlock, camFwd);
        float zClamped = std::max(zFlock, 1.0f);

        bool inFrustum = (zFlock >= -flockBoundR && zFlock <= maxRenderDist + flockBoundR) &&
            (std::fabs(Dot(toFlock, camRight)) <= (zClamped * tanHalfX + flockBoundR)) &&
            (std::fabs(Dot(toFlock, camUp)) <= (zClamped * tanHalfY + flockBoundR));
        flockVisible[f] = inFrustum && !flock.birds.empty();

        // Kawanan yang sangat jauh (>190m) atau di luar layar (>95m) cukup di-step 30Hz (2x dt)
        bool useHalfRate = (distSq > 36100.0f) || (!inFrustum && distSq > 9025.0f);
        if (useHalfRate && ((++flock.stepSkipCounter & 1u) != 0u)) {
            continue;
        }

        UpdateFlockLifecycleAndPoI(f, useHalfRate ? std::min(stepDt * 2.0f, 0.14f) : stepDt);
    }

    nLastAppliedThreatSerial = sWorldSense.threatSerial;
    nLastAppliedShotSerial = sWorldSense.shotSerial;

    PrepareMeshBatchParams();

    size_t visibleCount = 0;
    bool anyFading = false;
    constexpr float kBirdMargin = 2.0f;

    for (int f = 0; f < activeFlocks; ++f) {
        if (!flockVisible[f]) continue;
        const FlockUnit& flock = sFlocks[f];

        for (size_t i = 0; i < flock.birds.size(); ++i) {
            const BirdAgent& b = flock.birds[i];
            if (b.lifePhase == eBirdLifePhase::DEAD || b.alpha <= 0.01f) continue;

            CVector rel = b.pos - camPos;
            float zCam = rel.x * camFwd.x + rel.y * camFwd.y + rel.z * camFwd.z;
            if (zCam < -kBirdMargin || zCam > maxRenderDist) continue;

            float zTest = (zCam > 0.5f) ? zCam : 0.5f;
            float xCam = rel.x * camRight.x + rel.y * camRight.y + rel.z * camRight.z;
            if (std::fabs(xCam) > zTest * tanHalfX + kBirdMargin) continue;

            float yCam = rel.x * camUp.x + rel.y * camUp.y + rel.z * camUp.z;
            if (std::fabs(yCam) > zTest * tanHalfY + kBirdMargin) continue;

            float tNear = std::clamp((zTest - 1.2f) * sMeshParams.nearFadeInvSpan, 0.0f, 1.0f);
            float nearFade = tNear * tNear * (3.0f - 2.0f * tNear);

            float tFar = std::clamp((zTest - sMeshParams.farFadeStart) * sMeshParams.farFadeInvSpan, 0.0f, 1.0f);
            float farFade = 1.0f - (tFar * tFar * (3.0f - 2.0f * tFar));

            float effectiveAlpha = b.alpha * nearFade * farFade;

            float maxFogMix = sWorldSense.isNight ? 0.42f : 0.68f;
            float tFog = std::clamp((zTest - 45.0f) * sMeshParams.fogDistInvSpan, 0.0f, 1.0f);
            float fogMix = (tFog * tFog * (3.0f - 2.0f * tFog)) * maxFogMix;

            float tCloud = std::clamp((b.pos.z - sMeshParams.cloudAltStart) * sMeshParams.cloudAltInvSpan, 0.0f, 1.0f);
            float cloudAltBlend = (tCloud * tCloud * (3.0f - 2.0f * tCloud)) * (sWorldSense.isNight ? 0.10f : 0.25f);
            fogMix = std::clamp(fogMix + cloudAltBlend, 0.0f, sWorldSense.isNight ? 0.48f : 0.85f);

            if (camAboveClouds && b.pos.z < cloudDeckZ) {
                float depthBelowCloud = (cloudDeckZ - b.pos.z) * (1.0f / 22.0f);
                float cloudOcclusion = 1.0f - std::clamp(depthBelowCloud, 0.0f, 0.95f);
                effectiveAlpha *= cloudOcclusion;
                fogMix = std::max(fogMix, std::clamp(depthBelowCloud * 0.85f, 0.0f, 0.90f));
            }

            if (effectiveAlpha <= 0.015f) continue;
            if (visibleCount >= static_cast<size_t>(MAX_TOTAL_BIRDS)) break;
            if (effectiveAlpha < 0.96f) anyFading = true;

            BuildBirdMesh(b, visibleCount, zTest, effectiveAlpha, fogMix);
            ++visibleCount;
        }
    }

    bAnyBirdFading.store(anyFading, std::memory_order_relaxed);
    nReadyVertexCount.store(visibleCount, std::memory_order_release);
}

// ============================================================================
// Mesh Generation & Rendering
// ============================================================================

void CBirdFlockSystem::PrepareMeshBatchParams() {
    sMeshParams.baseHalfSpan = std::max(sConfig.wingSpan, 0.45f) * 0.50f;
    sMeshParams.baseHalfLen = std::max(sConfig.bodyLength, 0.30f) * 0.50f;

    sMeshParams.fogR = static_cast<float>(sWorldSense.skyFogR);
    sMeshParams.fogG = static_cast<float>(sWorldSense.skyFogG);
    sMeshParams.fogB = static_cast<float>(sWorldSense.skyFogB);

    const float lR = sWorldSense.lightR;
    const float lG = sWorldSense.lightG;
    const float lB = sWorldSense.lightB;

    if (sBackendMode == eBirdRenderBackend::RW_IM3D_TEXTURED) {
        sMeshParams.bodyR = 62.0f * lR; sMeshParams.bodyG = 66.0f * lG; sMeshParams.bodyB = 74.0f * lB; sMeshParams.bodyA = 235.0f;
        sMeshParams.wingR = 46.0f * lR; sMeshParams.wingG = 50.0f * lG; sMeshParams.wingB = 58.0f * lB; sMeshParams.wingA = 235.0f;
        sMeshParams.tipR = 30.0f * lR; sMeshParams.tipG = 33.0f * lG; sMeshParams.tipB = 40.0f * lB; sMeshParams.tipA = 230.0f;
    }
    else {
        sMeshParams.bodyR = 72.0f * lR; sMeshParams.bodyG = 66.0f * lG; sMeshParams.bodyB = 62.0f * lB; sMeshParams.bodyA = 245.0f;
        sMeshParams.wingR = 50.0f * lR; sMeshParams.wingG = 46.0f * lG; sMeshParams.wingB = 44.0f * lB; sMeshParams.wingA = 245.0f;
        sMeshParams.tipR = 34.0f * lR; sMeshParams.tipG = 31.0f * lG; sMeshParams.tipB = 30.0f * lB; sMeshParams.tipA = 240.0f;
    }

    const float maxRenderDist = std::max(sConfig.maxRenderDistance, 10.0f);
    sMeshParams.nearFadeInvSpan = 1.0f / (5.5f - 1.2f);
    sMeshParams.farFadeStart = maxRenderDist * 0.68f;
    sMeshParams.farFadeInvSpan = 1.0f / std::max(maxRenderDist - sMeshParams.farFadeStart, 0.001f);
    sMeshParams.fogDistInvSpan = 1.0f / std::max(maxRenderDist * 0.92f - 45.0f, 0.001f);
    sMeshParams.cloudAltStart = sConfig.cloudDeckZ - 14.0f;
    sMeshParams.cloudAltInvSpan = 1.0f / 28.0f;
}

void CBirdFlockSystem::BuildBirdMesh(
    const BirdAgent& b,
    size_t vertexBirdIndex,
    float distToCam,
    float effectiveAlpha,
    float fogMix) {

    const float yawRad = b.yawDeg * kDegToRad;
    const float pitchRad = b.pitchDeg * kDegToRad;
    const float cosP = FastCos(pitchRad);

    const CVector fwd(
        FastCos(yawRad) * cosP,
        FastSin(yawRad) * cosP,
        FastSin(pitchRad)
    );

    const CVector worldUp(0.0f, 0.0f, 1.0f);
    const CVector flatRight = NormSafe(Cross(fwd, worldUp), CVector(0.0f, 1.0f, 0.0f));
    const CVector localUp = Cross(flatRight, fwd);

    const float bankRad = b.bankDeg * kDegToRad;
    const float cosB = FastCos(bankRad);
    const float sinB = FastSin(bankRad);

    const CVector right = flatRight * cosB + localUp * sinB;
    const CVector up = localUp * cosB - flatRight * sinB;

    const float distScale = 1.0f + std::clamp((distToCam - 75.0f) * (1.0f / 360.0f), 0.0f, 0.65f);
    const float halfSpan = sMeshParams.baseHalfSpan * distScale;
    const float halfLen = sMeshParams.baseHalfLen * distScale;
    const float innerSpan = halfSpan * 0.48f;
    const float outerSpan = halfSpan * 0.52f;

    const float innerFlap = b.gliding ? 0.12f : (FastSin(b.wingPhase) * 0.55f);
    const float outerFlap = b.gliding ? 0.04f : (FastSin(b.wingPhase - 0.52f) * 0.78f);

    const float cosInner = FastCos(innerFlap);
    const float sinInner = FastSin(innerFlap);
    const float cosOuter = FastCos(outerFlap);
    const float sinOuter = FastSin(outerFlap);

    const CVector pBeak     = b.pos + fwd * (halfLen * 1.40f);
    const CVector pNeckL    = b.pos + fwd * (halfLen * 0.52f) - right * (halfSpan * 0.11f);
    const CVector pNeckR    = b.pos + fwd * (halfLen * 0.52f) + right * (halfSpan * 0.11f);
    const CVector pRootL    = b.pos - fwd * (halfLen * 0.32f) - right * (halfSpan * 0.10f);
    const CVector pRootR    = b.pos - fwd * (halfLen * 0.32f) + right * (halfSpan * 0.10f);
    const CVector pTailBase = b.pos - fwd * (halfLen * 0.58f);
    const CVector pTailL    = b.pos - fwd * (halfLen * 1.18f) - right * (halfSpan * 0.21f) + up * (halfLen * 0.04f);
    const CVector pTailR    = b.pos - fwd * (halfLen * 1.18f) + right * (halfSpan * 0.21f) + up * (halfLen * 0.04f);

    const CVector pWristL = b.pos + fwd * (halfLen * 0.18f)
        - right * (innerSpan * cosInner)
        + up    * (innerSpan * sinInner);
    const CVector pWristR = b.pos + fwd * (halfLen * 0.18f)
        + right * (innerSpan * cosInner)
        + up    * (innerSpan * sinInner);

    const CVector pTipL = pWristL - fwd * (halfLen * 0.46f)
        - right * (outerSpan * cosOuter)
        + up    * (outerSpan * sinOuter);
    const CVector pTipR = pWristR - fwd * (halfLen * 0.46f)
        + right * (outerSpan * cosOuter)
        + up    * (outerSpan * sinOuter);

    const float invFog = 1.0f - fogMix;
    const float fogAddR = sMeshParams.fogR * fogMix;
    const float fogAddG = sMeshParams.fogG * fogMix;
    const float fogAddB = sMeshParams.fogB * fogMix;

    const RwRGBA colBody{
        static_cast<RwUInt8>(std::clamp(sMeshParams.bodyR * invFog + fogAddR, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.bodyG * invFog + fogAddG, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.bodyB * invFog + fogAddB, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.bodyA * effectiveAlpha, 0.0f, 255.0f))
    };
    const RwRGBA colWing{
        static_cast<RwUInt8>(std::clamp(sMeshParams.wingR * invFog + fogAddR, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.wingG * invFog + fogAddG, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.wingB * invFog + fogAddB, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.wingA * effectiveAlpha, 0.0f, 255.0f))
    };
    const RwRGBA colTip{
        static_cast<RwUInt8>(std::clamp(sMeshParams.tipR * invFog + fogAddR, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.tipG * invFog + fogAddG, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.tipB * invFog + fogAddB, 0.0f, 255.0f)),
        static_cast<RwUInt8>(std::clamp(sMeshParams.tipA * effectiveAlpha, 0.0f, 255.0f))
    };

    const uint32_t vBase = static_cast<uint32_t>(vertexBirdIndex * kVertsPerBird);
    const bool directDx9 = (sBackendMode == eBirdRenderBackend::DIRECT_D3D9_SOLID);
    RwIm3DVertex* vOut = directDx9 ? nullptr : &sVertexBuffer[vBase];
    DX9BirdVertex* dxOut = directDx9 ? &sDx9VertexBuffer[vBase] : nullptr;

    auto setV = [&](int idx, const CVector& p, const RwRGBA& c, float u, float v) {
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

    // 0: Head / Beak
    setV(0,  pBeak,     colTip,  0.50f, 0.00f);
    setV(1,  pNeckL,    colBody, 0.45f, 0.25f);
    setV(2,  pNeckR,    colBody, 0.55f, 0.25f);
    // 1: Torso
    setV(3,  pNeckL,    colBody, 0.45f, 0.25f);
    setV(4,  pTailBase, colBody, 0.50f, 0.72f);
    setV(5,  pNeckR,    colBody, 0.55f, 0.25f);
    // 2: Tail Fan (V-Tail)
    setV(6,  pTailBase, colBody, 0.50f, 0.72f);
    setV(7,  pTailL,    colTip,  0.38f, 1.00f);
    setV(8,  pTailR,    colTip,  0.62f, 1.00f);
    // 3: Left Inner Wing
    setV(9,  pNeckL,    colBody, 0.45f, 0.25f);
    setV(10, pWristL,   colWing, 0.22f, 0.35f);
    setV(11, pRootL,    colBody, 0.44f, 0.62f);
    // 4: Left Outer Wing (Swept Primaries)
    setV(12, pWristL,   colWing, 0.22f, 0.35f);
    setV(13, pTipL,     colTip,  0.00f, 0.68f);
    setV(14, pRootL,    colBody, 0.44f, 0.62f);
    // 5: Right Inner Wing
    setV(15, pNeckR,    colBody, 0.55f, 0.25f);
    setV(16, pRootR,    colBody, 0.56f, 0.62f);
    setV(17, pWristR,   colWing, 0.78f, 0.35f);
    // 6: Right Outer Wing (Swept Primaries)
    setV(18, pWristR,   colWing, 0.78f, 0.35f);
    setV(19, pRootR,    colBody, 0.56f, 0.62f);
    setV(20, pTipR,     colTip,  1.00f, 0.68f);
}

void CBirdFlockSystem::RenderViaRwIm3D(size_t visibleCount) {
    if (visibleCount == 0) return;

    const bool useFadeBlend = bAnyBirdFading.load(std::memory_order_relaxed);
    RwRaster* batchRaster = (sBackendMode == eBirdRenderBackend::RW_IM3D_TEXTURED) ? pCachedProcRaster : nullptr;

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
    RwRenderStateSet(rwRENDERSTATECULLMODE, reinterpret_cast<void*>(rwCULLMODECULLNONE));
    RwRenderStateSet(rwRENDERSTATEFOGENABLE, reinterpret_cast<void*>(FALSE));
    RwRenderStateSet(rwRENDERSTATESHADEMODE, reinterpret_cast<void*>(rwSHADEMODEGOURAUD));
    RwRenderStateSet(rwRENDERSTATETEXTUREFILTER, reinterpret_cast<void*>(rwFILTERLINEAR));

    if (batchRaster != nullptr) {
        RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, reinterpret_cast<void*>(FALSE));
        RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, reinterpret_cast<void*>(TRUE));
        RwRenderStateSet(rwRENDERSTATESRCBLEND, reinterpret_cast<void*>(rwBLENDSRCALPHA));
        RwRenderStateSet(rwRENDERSTATEDESTBLEND, reinterpret_cast<void*>(rwBLENDINVSRCALPHA));
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTION, reinterpret_cast<void*>(rwALPHATESTFUNCTIONGREATEREQUAL));
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTIONREF, reinterpret_cast<void*>(3));
        RwRenderStateSet(rwRENDERSTATETEXTURERASTER, reinterpret_cast<void*>(batchRaster));
    }
    else {
        RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, reinterpret_cast<void*>(useFadeBlend ? FALSE : TRUE));
        RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, reinterpret_cast<void*>(useFadeBlend ? TRUE : FALSE));
        if (useFadeBlend) {
            RwRenderStateSet(rwRENDERSTATESRCBLEND, reinterpret_cast<void*>(rwBLENDSRCALPHA));
            RwRenderStateSet(rwRENDERSTATEDESTBLEND, reinterpret_cast<void*>(rwBLENDINVSRCALPHA));
        }
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTION, reinterpret_cast<void*>(rwALPHATESTFUNCTIONALWAYS));
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTIONREF, reinterpret_cast<void*>(0));
        RwRenderStateSet(rwRENDERSTATETEXTURERASTER, reinterpret_cast<void*>(nullptr));
    }

    RwUInt32 totalVerts = static_cast<RwUInt32>(visibleCount * kVertsPerBird);
    if (RwIm3DTransform(sVertexBuffer.data(), totalVerts, nullptr, rwIM3D_VERTEXUV | rwIM3D_VERTEXRGBA)) {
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

void CBirdFlockSystem::RenderViaDirectD3D9(size_t visibleCount) {
    static_assert(sizeof(DX9BirdVertex) == 16, "DX9BirdVertex layout mismatch");
    IDirect3DDevice9* dev = GetD3D9Device();
    if (dev == nullptr || visibleCount == 0) return;

    const bool useFadeBlend = bAnyBirdFading.load(std::memory_order_relaxed);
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
        static_cast<UINT>(visibleCount * 7),
        sDx9VertexBuffer.data(),
        sizeof(DX9BirdVertex)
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
    if (prevZWrite != targetZWrite) dev->SetRenderState(D3DRS_ZWRITEENABLE, prevZWrite);
    if (prevZEnable != kZEnableTrue) dev->SetRenderState(D3DRS_ZENABLE, prevZEnable);
    if (prevCull != D3DCULL_NONE) dev->SetRenderState(D3DRS_CULLMODE, prevCull);
    if (prevLighting != 0u) dev->SetRenderState(D3DRS_LIGHTING, prevLighting);
}

void CBirdFlockSystem::Update(float dt) {
    if (!sConfig.enabled || ResolveBirdsPerFlock(sConfig) <= 0) {
        return;
    }

    if (!bInitialized) {
        Init(nullptr);
        if (!bInitialized) return;
    }

    CPed* player = FindPlayerPed(-1);
    bool isInterior = (CGame::currArea != 0) || (player && player->m_nAreaCode != 0);
    bool isUnderwater = CLeafSystem::bInitialized && CLeafSystem::sEnv.camUnderwater;
    if (isInterior || isUnderwater) {
        bSuppressed = true;
        return;
    }
    bSuppressed = false;

    WaitForAsyncStep();

    if (GetActiveBirdCount() == 0) {
        CVector p = player ? player->GetPosition() : TheCamera.GetPosition();
        SpawnAllFlocks(CVector(p.x + 32.0f, p.y + 32.0f, p.z + 34.0f));
    }

    uint32_t curFrame = CTimer::m_FrameCounter;
    if (curFrame != 0 && nLastSteppedFrame == curFrame) return;
    nLastSteppedFrame = curFrame;
    nLastSimTimeMs = CTimer::m_snTimeInMilliseconds;

    if (dt <= 0.0f || dt > 0.25f) {
        dt = 1.0f / 60.0f;
    }

    RwCamera* activeRwCam = RwCameraGetCurrentCamera();
    if (activeRwCam == nullptr) activeRwCam = Scene.m_pCamera;
    if (activeRwCam == nullptr) activeRwCam = TheCamera.m_pRwCamera;

    RefreshFrameCache(activeRwCam);
    PollWorldBackendStaggered(dt);

    DispatchAsyncStep(dt, curFrame);
}

void CBirdFlockSystem::Render() {
    if (!sConfig.enabled || ResolveBirdsPerFlock(sConfig) <= 0 || !bInitialized || bSuppressed) {
        return;
    }

    uint32_t curFrame = CTimer::m_FrameCounter;
    if (curFrame != 0 && nLastRenderedFrame == curFrame) {
        return;
    }
    nLastRenderedFrame = curFrame;

    WaitForAsyncStep();

    RwCamera* activeRwCam = RwCameraGetCurrentCamera();
    if (activeRwCam == nullptr) activeRwCam = Scene.m_pCamera;
    if (activeRwCam == nullptr) activeRwCam = TheCamera.m_pRwCamera;
    RefreshFrameCache(activeRwCam);

    if (curFrame == 0 || nAsyncDispatchedFrame != curFrame) {
        nLastSteppedFrame = curFrame;
        uint32_t nowMs = CTimer::m_snTimeInMilliseconds;
        if (nLastSimTimeMs == 0) nLastSimTimeMs = nowMs;
        uint32_t deltaMs = (nowMs >= nLastSimTimeMs) ? (nowMs - nLastSimTimeMs) : 0;
        nLastSimTimeMs = nowMs;

        float dt = (deltaMs > 0)
            ? std::clamp(static_cast<float>(deltaMs) * 0.001f, 0.001f, 0.05f)
            : (1.0f / 60.0f);

        PollWorldBackendStaggered(dt);
        StepAllFlocksAndBuildMesh(dt, curFrame);
        nAsyncDispatchedFrame = curFrame;
    }

    size_t visibleCount = nReadyVertexCount.load(std::memory_order_acquire);
    if (visibleCount == 0) return;

    if (sBackendMode == eBirdRenderBackend::DIRECT_D3D9_SOLID) {
        RenderViaDirectD3D9(visibleCount);
    }
    else {
        RenderViaRwIm3D(visibleCount);
    }
}
