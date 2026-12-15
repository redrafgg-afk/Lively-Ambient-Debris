#include "LeafLightTracker.h"
#include "LeafTypes.h"
#include "../../Core/MathUtils.h"

#include "plugin.h"
#include "CCamera.h"
#include "CPools.h"
#include "CVehicle.h"
#include "CAutomobile.h"
#include "CDamageManager.h"
#include "CModelInfo.h"
#include "CVehicleModelInfo.h"
#include "CColModel.h"
#include "CCoronas.h"
#include "CPointLights.h"
#include "CEntity.h"
#include "CTheScripts.h"
#include "CTimer.h"
#include "common.h"

#include <cmath>
#include <cstring>
#include <algorithm>

TrackedVehicleLight CLeafLightTracker::aVehicleLights[CLeafLightTracker::MAX_VEHICLE_LIGHTS];
int CLeafLightTracker::nVehicleLightCount = 0;

TrackedWorldLight CLeafLightTracker::aWorldLights[CLeafLightTracker::MAX_WORLD_LIGHTS];
int CLeafLightTracker::nWorldLightCount = 0;

uint32_t CLeafLightTracker::aVehLightGridMasks[CLeafLightTracker::LIGHT_GRID_CELLS] = { 0u };
uint32_t CLeafLightTracker::aWorldLightGridMasks[CLeafLightTracker::LIGHT_GRID_CELLS] = { 0u };
int CLeafLightTracker::nLightGridOriginX = 0;
int CLeafLightTracker::nLightGridOriginY = 0;

namespace {
    constexpr unsigned int kMaxEnginePointLights = 32u;
    constexpr int kMaxVehExclusionZones = 24;
    constexpr int kModelCacheSize = 64;

    struct PointLightSnapshot {
        CVector pos;
        float r;
        float g;
        float b;
        float range;
    };

    struct WorldLightCandidate {
        TrackedWorldLight light;
        float distSq;
    };

    struct VehExclusionZone {
        float bodyX;
        float bodyY;
        float frontX;
        float frontY;
        float z;
    };

    struct CachedVehModelGeometry {
        int modelIndex;
        CVector dummyFront;
        CVector dummyRear;
        float roofZ;
        bool valid;
        bool hasFrontDummy;
        bool hasRearDummy;
    };

    PointLightSnapshot s_PointLightSnap[kMaxEnginePointLights];
    int s_PointLightSnapCount = 0;
    unsigned int s_LastSeenPointLightNum = 0;

    VehExclusionZone s_VehExclusionZones[kMaxVehExclusionZones];
    int s_VehExclusionCount = 0;

    CachedVehModelGeometry s_ModelGeoCache[kModelCacheSize];

    float s_VehScanTimer = 0.0f;
    float s_WorldScanTimer = 0.0f;
    CVector s_LastWorldScanCamPos(0.0f, 0.0f, 0.0f);
    bool s_WorldLightsValid = false;
    bool s_HookRegistered = false;

    inline bool IsValidPtr(const void* ptr) {
        const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
        return (addr >= 0x00400000u) && ((addr & 0x3u) == 0u);
    }

    inline float FastMax3(float a, float b, float c) {
        float m = (a > b) ? a : b;
        return (m > c) ? m : c;
    }

    inline CVector TransformVehicleLocal(CVehicle* veh, const CVector& localOffset) {
        CVector pos = veh->GetPosition();
        CVector right = veh->GetRight();
        CVector fwd = veh->GetForward();
        CVector up = veh->GetUp();
        return pos + (right * localOffset.x) + (fwd * localOffset.y) + (up * localOffset.z);
    }

    const CachedVehModelGeometry& GetCachedVehicleGeometry(int modelIndex) {
        int slot = static_cast<unsigned int>(modelIndex) & (kModelCacheSize - 1);
        CachedVehModelGeometry& entry = s_ModelGeoCache[slot];
        if (entry.modelIndex == modelIndex) {
            return entry;
        }

        entry.modelIndex = modelIndex;
        entry.valid = false;
        entry.hasFrontDummy = false;
        entry.hasRearDummy = false;
        entry.roofZ = 1.15f;

        CBaseModelInfo* baseInfo = CModelInfo::GetModelInfo(modelIndex);
        if (!baseInfo || baseInfo->GetModelType() != MODEL_INFO_VEHICLE) {
            return entry;
        }

        auto* vehModelInfo = static_cast<CVehicleModelInfo*>(baseInfo);
        if (!IsValidPtr(vehModelInfo->m_pVehicleStruct)) {
            return entry;
        }

        constexpr int kVehDummyHeadlights = 0;
        constexpr int kVehDummyTaillights = 1;

        entry.dummyFront = vehModelInfo->m_pVehicleStruct->m_avDummyPos[kVehDummyHeadlights];
        entry.dummyRear = vehModelInfo->m_pVehicleStruct->m_avDummyPos[kVehDummyTaillights];
        entry.hasFrontDummy = (entry.dummyFront.MagnitudeSqr() >= 0.0025f);
        entry.hasRearDummy = (entry.dummyRear.MagnitudeSqr() >= 0.0025f);

        if (IsValidPtr(baseInfo->m_pColModel)) {
            entry.roofZ = ClampFloat(baseInfo->m_pColModel->m_boundBox.m_vecMax.z + 0.08f, 0.70f, 2.65f);
        }

        entry.valid = true;
        return entry;
    }

    inline void RasterizeLightToGrid(uint32_t* gridMasks, int lightIdx, float x, float y, float radius) {
        if (lightIdx < 0 || lightIdx >= 32) return;
        const uint32_t bit = (1u << static_cast<unsigned int>(lightIdx));

        int minCx = static_cast<int>(std::floor((x - radius) * CLeafLightTracker::LIGHT_GRID_INV_CELL_SIZE)) - CLeafLightTracker::nLightGridOriginX;
        int maxCx = static_cast<int>(std::floor((x + radius) * CLeafLightTracker::LIGHT_GRID_INV_CELL_SIZE)) - CLeafLightTracker::nLightGridOriginX;
        int minCy = static_cast<int>(std::floor((y - radius) * CLeafLightTracker::LIGHT_GRID_INV_CELL_SIZE)) - CLeafLightTracker::nLightGridOriginY;
        int maxCy = static_cast<int>(std::floor((y + radius) * CLeafLightTracker::LIGHT_GRID_INV_CELL_SIZE)) - CLeafLightTracker::nLightGridOriginY;

        if (maxCx < 0 || minCx >= CLeafLightTracker::LIGHT_GRID_DIM ||
            maxCy < 0 || minCy >= CLeafLightTracker::LIGHT_GRID_DIM) {
            return;
        }

        if (minCx < 0) minCx = 0;
        if (maxCx >= CLeafLightTracker::LIGHT_GRID_DIM) maxCx = CLeafLightTracker::LIGHT_GRID_DIM - 1;
        if (minCy < 0) minCy = 0;
        if (maxCy >= CLeafLightTracker::LIGHT_GRID_DIM) maxCy = CLeafLightTracker::LIGHT_GRID_DIM - 1;

        for (int cy = minCy; cy <= maxCy; ++cy) {
            int rowOffset = cy * CLeafLightTracker::LIGHT_GRID_DIM;
            for (int cx = minCx; cx <= maxCx; ++cx) {
                gridMasks[rowOffset + cx] |= bit;
            }
        }
    }

    void RebuildVehicleLightGrid() {
        std::memset(CLeafLightTracker::aVehLightGridMasks, 0, sizeof(CLeafLightTracker::aVehLightGridMasks));
        for (int i = 0; i < CLeafLightTracker::nVehicleLightCount; ++i) {
            const TrackedVehicleLight& vl = CLeafLightTracker::aVehicleLights[i];
            float effR = std::sqrt(vl.rangeSq);
            RasterizeLightToGrid(CLeafLightTracker::aVehLightGridMasks, i, vl.pos.x, vl.pos.y, effR);
        }
    }

    void RebuildWorldLightGrid() {
        std::memset(CLeafLightTracker::aWorldLightGridMasks, 0, sizeof(CLeafLightTracker::aWorldLightGridMasks));
        for (int i = 0; i < CLeafLightTracker::nWorldLightCount; ++i) {
            const TrackedWorldLight& wl = CLeafLightTracker::aWorldLights[i];
            RasterizeLightToGrid(CLeafLightTracker::aWorldLightGridMasks, i, wl.pos.x, wl.pos.y, wl.radius);
        }
    }

    // O(kMaxVehExclusionZones) check against pre-cached nearby vehicle zones (no pool iteration)
    inline bool IsVehicleGeneratedWorldLightFast(const CVector& pos) {
        for (int i = 0; i < s_VehExclusionCount; ++i) {
            const VehExclusionZone& vz = s_VehExclusionZones[i];
            if (std::fabs(pos.z - vz.z) > 2.0f) continue;

            float dxBody = pos.x - vz.bodyX;
            float dyBody = pos.y - vz.bodyY;
            if ((dxBody * dxBody + dyBody * dyBody) < 16.0f) {
                return true;
            }

            float dxFront = pos.x - vz.frontX;
            float dyFront = pos.y - vz.frontY;
            if ((dxFront * dxFront + dyFront * dyFront) < 25.0f) {
                return true;
            }
        }
        return false;
    }

    // Snapshot active CPointLights right before RenderEffects calls CPointLights::InitPerFrame()
    void CaptureEnginePointLights() {
        s_PointLightSnapCount = 0;
        if (!CPointLights::aLights) return;

        unsigned int count = CPointLights::NumLights;
        s_LastSeenPointLightNum = count;
        if (count > kMaxEnginePointLights) count = kMaxEnginePointLights;

        for (unsigned int i = 0; i < count; ++i) {
            const CPointLight& pl = CPointLights::aLights[i];

            // Skip darkness/shadow lights (PLTYPE_DARKLIGHT == 2)
            if (static_cast<unsigned int>(pl.m_nType) == 2u) continue;
            if (pl.m_fRange < 0.75f) continue;

            // Skip ped/vehicle-attached lights (handled by directional vehicle tracker)
            if (IsValidPtr(pl.m_pEntityToLight)) {
                unsigned char entType = pl.m_pEntityToLight->m_nType;
                if (entType == ENTITY_TYPE_PED || entType == ENTITY_TYPE_VEHICLE) {
                    continue;
                }
            }

            if (pl.m_fColorRed <= 0.01f && pl.m_fColorGreen <= 0.01f && pl.m_fColorBlue <= 0.01f) {
                continue;
            }

            if (IsVehicleGeneratedWorldLightFast(pl.m_vecPosn)) {
                continue;
            }

            if (s_PointLightSnapCount < static_cast<int>(kMaxEnginePointLights)) {
                s_PointLightSnap[s_PointLightSnapCount++] = {
                    pl.m_vecPosn,
                    pl.m_fColorRed,
                    pl.m_fColorGreen,
                    pl.m_fColorBlue,
                    pl.m_fRange
                };
            }
        }
    }

    void InsertOrMergeWorldCandidate(
        WorldLightCandidate* cands,
        int& candCount,
        const CVector& worldPos,
        float rawR,
        float rawG,
        float rawB,
        float intensity,
        float effRadius,
        float distSq,
        bool isOmni
    ) {
        float maxChannel = FastMax3(rawR, rawG, rawB);
        if (maxChannel < 0.001f) maxChannel = 0.001f;
        float normScale = 1.0f / maxChannel;
        float tintR = rawR * normScale;
        float tintG = rawG * normScale;
        float tintB = rawB * normScale;

        for (int m = 0; m < candCount; ++m) {
            CVector diff = cands[m].light.pos - worldPos;
            if (diff.MagnitudeSqr() < 1.0f) {
                if (intensity > cands[m].light.intensity) {
                    cands[m].light.intensity = intensity;
                    cands[m].light.r = tintR;
                    cands[m].light.g = tintG;
                    cands[m].light.b = tintB;
                }
                if (effRadius > cands[m].light.radius) {
                    cands[m].light.radius = effRadius;
                    cands[m].light.radiusSq = effRadius * effRadius;
                    cands[m].light.invRadiusSq = 1.0f / cands[m].light.radiusSq;
                }
                if (isOmni) {
                    cands[m].light.isOmni = true;
                }
                return;
            }
        }

        TrackedWorldLight wl;
        wl.pos = worldPos;
        wl.r = tintR;
        wl.g = tintG;
        wl.b = tintB;
        wl.intensity = intensity;
        wl.radius = effRadius;
        wl.radiusSq = effRadius * effRadius;
        wl.invRadiusSq = 1.0f / wl.radiusSq;
        wl.isOmni = isOmni;

        int insertIdx = candCount;
        while (insertIdx > 0 && cands[insertIdx - 1].distSq > distSq) {
            if (insertIdx < CLeafLightTracker::MAX_WORLD_LIGHTS) {
                cands[insertIdx] = cands[insertIdx - 1];
            }
            --insertIdx;
        }
        if (insertIdx < CLeafLightTracker::MAX_WORLD_LIGHTS) {
            cands[insertIdx] = { wl, distSq };
            if (candCount < CLeafLightTracker::MAX_WORLD_LIGHTS) {
                ++candCount;
            }
        }
    }

    void ScanVehiclePoolLights(const CVector& camPos, bool collectStandardLamps) {
        CLeafLightTracker::nVehicleLightCount = 0;
        s_VehExclusionCount = 0;
        if (!CPools::ms_pVehiclePool) return;

        struct VehCand {
            CVehicle* veh;
            float distSq;
            bool hasLamps;
            bool hasSiren;
        };

        constexpr int kMaxCandidateVehs = 8;
        VehCand cands[kMaxCandidateVehs];
        int candCount = 0;

        float rawTimeStep = CTimer::ms_fTimeStep;
        float velToMps = (rawTimeStep > 0.001f) ? (50.0f / rawTimeStep) : 50.0f;

        int poolSize = CPools::ms_pVehiclePool->m_nSize;
        for (int i = 0; i < poolSize; ++i) {
            CVehicle* veh = CPools::ms_pVehiclePool->GetAt(i);
            if (!veh || !IsValidPtr(veh->m_matrix)) continue;
            if (veh->m_nStatus == STATUS_WRECKED || veh->bIsDrowning) continue;

            CVector vPos = veh->GetPosition();
            float distSq = (vPos - camPos).MagnitudeSqr();
            if (distSq > 4900.0f) continue; // 70m outer culling

            unsigned int subClass = veh->m_nVehicleSubClass;
            if (subClass == VEHICLE_BMX || subClass == VEHICLE_TRAILER || subClass == VEHICLE_TRAIN) {
                continue;
            }

            // Cache exclusion zone for nearby active vehicles (used by world light filter)
            if (s_VehExclusionCount < kMaxVehExclusionZones) {
                CVector fwd = veh->GetForward();
                s_VehExclusionZones[s_VehExclusionCount++] = {
                    vPos.x,
                    vPos.y,
                    vPos.x + fwd.x * 2.8f,
                    vPos.y + fwd.y * 2.8f,
                    vPos.z
                };
            }

            if (distSq > 4225.0f) continue;

            bool lightsEnabled = collectStandardLamps &&
                (subClass != VEHICLE_BOAT) &&
                (veh->m_nOverrideLights != 1) &&
                (veh->bLightsOn != 0 || veh->m_nOverrideLights == 2);
            bool sirenEnabled = (veh->bSirenOrAlarm != 0);

            if (!lightsEnabled && !sirenEnabled) continue;

            int insertIdx = candCount;
            while (insertIdx > 0 && cands[insertIdx - 1].distSq > distSq) {
                if (insertIdx < kMaxCandidateVehs) cands[insertIdx] = cands[insertIdx - 1];
                --insertIdx;
            }
            if (insertIdx < kMaxCandidateVehs) {
                cands[insertIdx] = { veh, distSq, lightsEnabled, sirenEnabled };
                if (candCount < kMaxCandidateVehs) ++candCount;
            }
        }

        auto pushBeam = [&](
            const CVector& origin,
            const CVector& vel,
            const CVector& beamDir,
            float r, float g, float b,
            float range,
            float outerCos, float innerCos,
            float outerW, float innerW,
            float dayVis,
            uint32_t phaseOffsetMs,
            uint8_t sirenMode,
            uint8_t sirenSide,
            bool isRear
            ) {
                if (CLeafLightTracker::nVehicleLightCount >= CLeafLightTracker::MAX_VEHICLE_LIGHTS) return;
                TrackedVehicleLight& dst = CLeafLightTracker::aVehicleLights[CLeafLightTracker::nVehicleLightCount++];
                dst.pos = origin;
                dst.vel = vel;
                dst.dir = beamDir;
                dst.r = r;
                dst.g = g;
                dst.b = b;
                dst.rangeSq = range * range;
                dst.invRangeSq = 1.0f / dst.rangeSq;
                dst.outerCos = outerCos;
                dst.outerCosSqSigned = (outerCos >= 0.0f) ? (outerCos * outerCos) : -(outerCos * outerCos);
                dst.invOuterSpan = 1.0f / (std::max)(0.001f, 1.0f - outerCos);
                dst.innerCos = innerCos;
                dst.invInnerSpan = 1.0f / (std::max)(0.001f, 1.0f - innerCos);
                dst.outerWeight = outerW;
                dst.innerWeight = innerW;
                dst.baseWeight = outerW;
                dst.dayVisibility = dayVis;
                dst.phaseOffsetMs = phaseOffsetMs;
                dst.sirenMode = sirenMode;
                dst.sirenSide = sirenSide;
                dst.isRear = isRear;
            };

        for (int c = 0; c < candCount && CLeafLightTracker::nVehicleLightCount < CLeafLightTracker::MAX_VEHICLE_LIGHTS; ++c) {
            CVehicle* veh = cands[c].veh;
            const CachedVehModelGeometry& geo = GetCachedVehicleGeometry(veh->m_nModelIndex);
            if (!geo.valid) continue;

            unsigned int subClass = veh->m_nVehicleSubClass;
            CVector fwd = veh->GetForward();
            CVector vehVel = veh->m_vecMoveSpeed * velToMps;

            // 1. Emergency vehicle siren strobes (day & night, focused smooth vignette + smooth color crossfade)
            if (cands[c].hasSiren && cands[c].distSq < 2025.0f) {
                uint32_t vehPhaseOffset = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(veh) >> 4) * 37u;
                uint8_t mode = 1; // Police/FBI/SWAT: Red & Blue
                if (veh->m_nModelIndex == 416) {
                    mode = 2; // Ambulance: Red & White
                }
                else if (veh->m_nModelIndex == 407 || veh->m_nModelIndex == 544) {
                    mode = 3; // Firetruck: Red & Amber
                }

                float sirenRange = 10.5f;
                CVector downDir(0.0f, 0.0f, -1.0f);

                if (subClass == VEHICLE_BIKE || veh->m_nModelIndex == 523) {
                    CVector beaconOrigin = TransformVehicleLocal(veh, CVector(0.0f, -0.35f, geo.roofZ));
                    pushBeam(beaconOrigin, vehVel, downDir, 1.00f, 0.08f, 0.06f, sirenRange, -1.0f, 0.25f, 0.56f, 0.10f, 0.24f, vehPhaseOffset, mode, 0, false);
                }
                else {
                    CVector leftBar = TransformVehicleLocal(veh, CVector(-0.42f, 0.05f, geo.roofZ));
                    CVector rightBar = TransformVehicleLocal(veh, CVector(+0.42f, 0.05f, geo.roofZ));
                    pushBeam(leftBar, vehVel, downDir, 1.00f, 0.08f, 0.06f, sirenRange, -1.0f, 0.25f, 0.56f, 0.10f, 0.24f, vehPhaseOffset, mode, 1, false);
                    pushBeam(rightBar, vehVel, downDir, 0.12f, 0.42f, 1.00f, sirenRange, -1.0f, 0.25f, 0.56f, 0.10f, 0.24f, vehPhaseOffset, mode, 2, false);
                }
            }

            if (!cands[c].hasLamps) continue;
            if (!geo.hasFrontDummy && !geo.hasRearDummy) continue;

            bool hasDamageMgr = (subClass == VEHICLE_AUTOMOBILE || subClass == VEHICLE_MTRUCK || subClass == VEHICLE_QUAD);

            bool frontLeftOk = true;
            bool frontRightOk = true;
            bool rearLeftOk = true;
            bool rearRightOk = true;

            if (hasDamageMgr) {
                auto* autoVeh = static_cast<CAutomobile*>(veh);
                frontLeftOk = (autoVeh->m_damageManager.GetLightStatus(LIGHT_FRONT_LEFT) == 0);
                frontRightOk = (autoVeh->m_damageManager.GetLightStatus(LIGHT_FRONT_RIGHT) == 0);
                rearLeftOk = (autoVeh->m_damageManager.GetLightStatus(LIGHT_REAR_LEFT) == 0);
                rearRightOk = (autoVeh->m_damageManager.GetLightStatus(LIGHT_REAR_RIGHT) == 0);
            }

            // 2. Front headlights (focused beam matched to GTA:SA ground light card)
            if (geo.hasFrontDummy && (frontLeftOk || frontRightOk)) {
                CVector headDir = fwd;
                headDir.z -= 0.14f;
                FastVecNormalize(headDir);

                float halfTrackX = std::fabs(geo.dummyFront.x);
                if (halfTrackX < 0.05f || subClass == VEHICLE_BIKE) {
                    CVector lampOrigin = TransformVehicleLocal(veh, CVector(0.0f, geo.dummyFront.y, geo.dummyFront.z));
                    pushBeam(lampOrigin, vehVel, headDir, 1.00f, 0.93f, 0.78f, 18.0f, 0.85f, 0.94f, 0.32f, 0.48f, 0.0f, 0u, 0, 0, false);
                }
                else {
                    if (frontRightOk) {
                        CVector rightOrigin = TransformVehicleLocal(veh, CVector(+halfTrackX, geo.dummyFront.y, geo.dummyFront.z));
                        pushBeam(rightOrigin, vehVel, headDir, 1.00f, 0.93f, 0.78f, 19.0f, 0.85f, 0.94f, 0.24f, 0.38f, 0.0f, 0u, 0, 0, false);
                    }
                    if (frontLeftOk) {
                        CVector leftOrigin = TransformVehicleLocal(veh, CVector(-halfTrackX, geo.dummyFront.y, geo.dummyFront.z));
                        pushBeam(leftOrigin, vehVel, headDir, 1.00f, 0.93f, 0.78f, 19.0f, 0.85f, 0.94f, 0.24f, 0.38f, 0.0f, 0u, 0, 0, false);
                    }
                }
            }

            // 3. Rear taillights / brake lights
            if (geo.hasRearDummy && (rearLeftOk || rearRightOk) && cands[c].distSq < 1225.0f) {
                CVector tailDir = fwd * -1.0f;
                tailDir.z -= 0.12f;
                FastVecNormalize(tailDir);

                bool isBraking = (veh->m_fBreakPedal > 0.12f);
                float rearRange = isBraking ? 11.5f : 7.5f;
                float rearOuterW = isBraking ? 0.34f : 0.20f;
                float rearInnerW = isBraking ? 0.38f : 0.22f;

                float halfRearX = std::fabs(geo.dummyRear.x);
                if (halfRearX < 0.05f || subClass == VEHICLE_BIKE) {
                    CVector tailOrigin = TransformVehicleLocal(veh, CVector(0.0f, geo.dummyRear.y, geo.dummyRear.z));
                    pushBeam(tailOrigin, vehVel, tailDir, 1.00f, 0.14f, 0.10f, rearRange, 0.50f, 0.80f, rearOuterW, rearInnerW, 0.0f, 0u, 0, 0, true);
                }
                else {
                    if (rearRightOk) {
                        CVector rightTail = TransformVehicleLocal(veh, CVector(+halfRearX, geo.dummyRear.y, geo.dummyRear.z));
                        pushBeam(rightTail, vehVel, tailDir, 1.00f, 0.14f, 0.10f, rearRange, 0.50f, 0.80f, rearOuterW * 0.85f, rearInnerW * 0.85f, 0.0f, 0u, 0, 0, true);
                    }
                    if (rearLeftOk) {
                        CVector leftTail = TransformVehicleLocal(veh, CVector(-halfRearX, geo.dummyRear.y, geo.dummyRear.z));
                        pushBeam(leftTail, vehVel, tailDir, 1.00f, 0.14f, 0.10f, rearRange, 0.50f, 0.80f, rearOuterW * 0.85f, rearInnerW * 0.85f, 0.0f, 0u, 0, 0, true);
                    }
                }
            }
        }
    }

    void ScanWorldLights(const CVector& camPos) {
        CLeafLightTracker::nWorldLightCount = 0;

        if (CTheScripts::bPlayerIsOffTheMap || CTimer::m_UserPause || CTimer::m_CodePause) {
            return;
        }

        if (CPointLights::NumLights > 0) {
            CaptureEnginePointLights();
        }

        WorldLightCandidate cands[CLeafLightTracker::MAX_WORLD_LIGHTS];
        int candCount = 0;

        // 1. Active 3D CPointLights (corona-less 2dfx lights, wall/canopy lights, mod-placed glowing objects)
        for (int i = 0; i < s_PointLightSnapCount; ++i) {
            const PointLightSnapshot& pl = s_PointLightSnap[i];
            float dx = pl.pos.x - camPos.x;
            float dy = pl.pos.y - camPos.y;
            float dz = pl.pos.z - camPos.z;
            float distSq = dx * dx + dy * dy + dz * dz;
            if (distSq > 3600.0f) continue;

            float effRadius = ClampFloat(pl.range * 1.15f, 6.0f, 23.0f);
            float maxC = FastMax3(pl.r, pl.g, pl.b);
            float intensity = ClampFloat(maxC * 1.15f, 0.22f, 1.45f);

            InsertOrMergeWorldCandidate(
                cands, candCount,
                pl.pos, pl.r, pl.g, pl.b,
                intensity, effRadius, distSq, true
            );
        }

        // 2. Active coronas from CCoronas::aCoronas (streetlamps, traffic lights, Project 2DFX coronas)
        for (unsigned int i = 0; i < MAX_CORONAS; ++i) {
            const CRegisteredCorona& corona = CCoronas::aCoronas[i];
            if (corona.m_dwId == 0 || corona.m_dwId == 1 || corona.m_dwId == 2) continue;

            const uint8_t alpha = (corona.m_Color.a > 0) ? corona.m_Color.a : corona.m_nFadeState;
            if (alpha < 16 || corona.m_fSize < 0.15f) continue;

            const uint8_t red = corona.m_Color.r;
            const uint8_t green = corona.m_Color.g;
            const uint8_t blue = corona.m_Color.b;
            if (red == 0 && green == 0 && blue == 0) continue;

            CVector worldPos = corona.m_vPosn;
            bool isObjectAttached = false;
            if (corona.m_bAttached) {
                if (!IsValidPtr(corona.m_pAttachedTo)) continue;
                const CEntity* ent = corona.m_pAttachedTo;

                if (ent->m_nType == ENTITY_TYPE_VEHICLE || ent->m_nType == ENTITY_TYPE_PED) {
                    continue;
                }

                isObjectAttached = (ent->m_nType == ENTITY_TYPE_OBJECT);
                if (IsValidPtr(ent->m_matrix)) {
                    worldPos = ent->GetPosition()
                        + (ent->GetRight() * corona.m_vPosn.x)
                        + (ent->GetForward() * corona.m_vPosn.y)
                        + (ent->GetUp() * corona.m_vPosn.z);
                }
                else {
                    worldPos = ent->GetPosition() + corona.m_vPosn;
                }
            }
            else if (IsVehicleGeneratedWorldLightFast(worldPos)) {
                continue;
            }

            float dx = worldPos.x - camPos.x;
            float dy = worldPos.y - camPos.y;
            float dz = worldPos.z - camPos.z;
            float distSq = dx * dx + dy * dy + dz * dz;
            if (distSq > 3600.0f) continue;

            float alphaNorm = static_cast<float>(alpha) * (1.0f / 255.0f);
            float rNorm = static_cast<float>(red) * (1.0f / 255.0f);
            float gNorm = static_cast<float>(green) * (1.0f / 255.0f);
            float bNorm = static_cast<float>(blue) * (1.0f / 255.0f);

            float maxChannel = FastMax3(rNorm, gNorm, bNorm);
            if (maxChannel < 0.001f) maxChannel = 0.001f;
            float effRadius = ClampFloat(11.0f + corona.m_fSize * 4.5f, 11.5f, 22.5f);
            float intensity = ClampFloat(alphaNorm * maxChannel * (0.70f + corona.m_fSize * 0.25f), 0.18f, 1.40f);

            InsertOrMergeWorldCandidate(
                cands, candCount,
                worldPos, rNorm, gNorm, bNorm,
                intensity, effRadius, distSq, isObjectAttached
            );
        }

        for (int i = 0; i < candCount; ++i) {
            CLeafLightTracker::aWorldLights[i] = cands[i].light;
        }
        CLeafLightTracker::nWorldLightCount = candCount;
        s_LastWorldScanCamPos = camPos;
        s_WorldLightsValid = true;
    }

    // Evaluates smooth overlapping smoothstep envelopes [0..1] for primary and secondary strobe channels
    inline void EvaluateSmoothSirenWeights(uint32_t clockMs, float& outPrimaryW, float& outSecondaryW) {
        // 880ms full cycle (440ms per half-cycle) for a calm, readable color sweep
        constexpr uint32_t kFullCycleMs = 880u;
        constexpr float kInvHalfCycle = 2.0f / static_cast<float>(kFullCycleMs);

        // u spans [0.0, 2.0) continuously across the full cycle
        float u = static_cast<float>(clockMs % kFullCycleMs) * kInvHalfCycle;

        // Primary channel (Red): smooth rise [0.00..0.30], plateau, smooth crossfade out [0.76..1.20]
        float pRise = ClampFloat(u * (1.0f / 0.30f), 0.0f, 1.0f);
        pRise = pRise * pRise * (3.0f - 2.0f * pRise);
        float pFall = ClampFloat((1.20f - u) * (1.0f / 0.44f), 0.0f, 1.0f);
        pFall = pFall * pFall * (3.0f - 2.0f * pFall);
        outPrimaryW = pRise * pFall;

        // Secondary channel (Blue/White/Amber): phase-shifted so colors crossfade smoothly without harsh cuts
        float uSec = (u >= 0.80f) ? (u - 0.80f) : (u + 1.20f);
        float sRise = ClampFloat(uSec * (1.0f / 0.36f), 0.0f, 1.0f);
        sRise = sRise * sRise * (3.0f - 2.0f * sRise);
        float sFall = ClampFloat((1.24f - uSec) * (1.0f / 0.44f), 0.0f, 1.0f);
        sFall = sFall * sFall * (3.0f - 2.0f * sFall);
        outSecondaryW = sRise * sFall;
    }

    // Per-frame delta-time extrapolation for moving vehicles and smooth siren color crossfade
    void StepVehicleLightsPerFrame(float dt) {
        if (CLeafLightTracker::nVehicleLightCount <= 0) return;

        uint32_t nowMs = CTimer::m_snTimeInMilliseconds;
        for (int i = 0; i < CLeafLightTracker::nVehicleLightCount; ++i) {
            TrackedVehicleLight& vl = CLeafLightTracker::aVehicleLights[i];
            vl.pos += vl.vel * dt;

            if (vl.sirenMode != 0) {
                float primaryW = 0.0f;
                float secondaryW = 0.0f;
                EvaluateSmoothSirenWeights(nowMs + vl.phaseOffsetMs, primaryW, secondaryW);

                float secR = 0.12f, secG = 0.42f, secB = 1.00f;
                if (vl.sirenMode == 2) {
                    secR = 1.00f; secG = 0.90f; secB = 0.78f;
                }
                else if (vl.sirenMode == 3) {
                    secR = 1.00f; secG = 0.48f; secB = 0.06f;
                }

                if (vl.sirenSide == 0) {
                    // Single alternating beacon (police bike): smoothly blends color during crossover
                    float totalW = primaryW + secondaryW;
                    if (totalW > 0.001f) {
                        float mixT = secondaryW / totalW;
                        float peakW = (primaryW > secondaryW) ? primaryW : secondaryW;
                        vl.outerWeight = vl.baseWeight * peakW;
                        vl.r = 1.00f + (secR - 1.00f) * mixT;
                        vl.g = 0.08f + (secG - 0.08f) * mixT;
                        vl.b = 0.06f + (secB - 0.06f) * mixT;
                    }
                    else {
                        vl.outerWeight = 0.0f;
                    }
                }
                else if (vl.sirenSide == 1) {
                    // Left red emitter
                    vl.outerWeight = vl.baseWeight * primaryW;
                }
                else {
                    // Right secondary emitter (Blue / White / Amber)
                    vl.outerWeight = vl.baseWeight * secondaryW;
                    vl.r = secR;
                    vl.g = secG;
                    vl.b = secB;
                }
            }
        }
    }
}

void CLeafLightTracker::Init() {
    nVehicleLightCount = 0;
    nWorldLightCount = 0;
    s_PointLightSnapCount = 0;
    s_VehExclusionCount = 0;
    s_VehScanTimer = 0.0f;
    s_WorldScanTimer = 0.0f;
    s_WorldLightsValid = false;

    for (int i = 0; i < kModelCacheSize; ++i) {
        s_ModelGeoCache[i].modelIndex = -1;
        s_ModelGeoCache[i].valid = false;
    }

    std::memset(aVehLightGridMasks, 0, sizeof(aVehLightGridMasks));
    std::memset(aWorldLightGridMasks, 0, sizeof(aWorldLightGridMasks));

    if (!s_HookRegistered) {
        plugin::Events::renderEffectsEvent.before += CaptureEnginePointLights;
        s_HookRegistered = true;
    }
}

void CLeafLightTracker::Shutdown() {
    nVehicleLightCount = 0;
    nWorldLightCount = 0;
    s_PointLightSnapCount = 0;
    s_VehExclusionCount = 0;
    s_WorldLightsValid = false;
}

void CLeafLightTracker::Update(float dt, const CVector& camPos, bool collectStandardLamps) {
    if (camPos.MagnitudeSqr() < 1.0f) return;

    int newOriginX = static_cast<int>(std::floor(camPos.x * LIGHT_GRID_INV_CELL_SIZE)) - (LIGHT_GRID_DIM / 2);
    int newOriginY = static_cast<int>(std::floor(camPos.y * LIGHT_GRID_INV_CELL_SIZE)) - (LIGHT_GRID_DIM / 2);
    bool gridShifted = (newOriginX != nLightGridOriginX) || (newOriginY != nLightGridOriginY);
    nLightGridOriginX = newOriginX;
    nLightGridOriginY = newOriginY;

    // 1. Scheduled 30 Hz vehicle pool scan, or delta-time beam extrapolation + siren strobe update
    s_VehScanTimer -= dt;
    if (s_VehScanTimer <= 0.0f) {
        s_VehScanTimer = 0.0333f;
        ScanVehiclePoolLights(camPos, collectStandardLamps);
        StepVehicleLightsPerFrame(0.0f);
        RebuildVehicleLightGrid();
    }
    else if (nVehicleLightCount > 0) {
        StepVehicleLightsPerFrame(dt);
        RebuildVehicleLightGrid();
    }
    else if (gridShifted) {
        std::memset(aVehLightGridMasks, 0, sizeof(aVehLightGridMasks));
    }

    // 2. Scheduled 24 Hz world light scan (immediate trigger on camera jump > 2.5m or pointlight count change)
    s_WorldScanTimer -= dt;
    float camMoveSq = (camPos - s_LastWorldScanCamPos).MagnitudeSqr();
    bool pointLightsChanged = (CPointLights::NumLights != s_LastSeenPointLightNum) && (CPointLights::NumLights > 0);

    if (!s_WorldLightsValid || s_WorldScanTimer <= 0.0f || camMoveSq > 6.25f || pointLightsChanged) {
        s_WorldScanTimer = 0.0416f;
        ScanWorldLights(camPos);
        RebuildWorldLightGrid();
    }
    else if (gridShifted) {
        RebuildWorldLightGrid();
    }
}

void CLeafLightTracker::EnsureReadyForFrame() {
    if (s_WorldLightsValid) return;

    CVector camPos = TheCamera.GetPosition();
    if (camPos.MagnitudeSqr() < 1.0f) return;

    nLightGridOriginX = static_cast<int>(std::floor(camPos.x * LIGHT_GRID_INV_CELL_SIZE)) - (LIGHT_GRID_DIM / 2);
    nLightGridOriginY = static_cast<int>(std::floor(camPos.y * LIGHT_GRID_INV_CELL_SIZE)) - (LIGHT_GRID_DIM / 2);
    ScanWorldLights(camPos);
    RebuildWorldLightGrid();
}