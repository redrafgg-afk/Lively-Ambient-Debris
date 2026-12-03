#include "LeafRenderer.h"
#include "LeafSystem.h"
#include "LeafBatchRenderer.h"
#include "../../Core/MathUtils.h"
#include "CCamera.h"
#include "CTimeCycle.h"
#include "CWaterLevel.h"
#include "CClock.h"
#include "CWorld.h"
#include "CColPoint.h"
#include <cmath>
#include <cstdlib>

namespace {
    struct AtlasSlotUV {
        float u0, v0, u1, v1;
    };

    constexpr float kAtlasCellSize = 0.25f;
    constexpr float kAtlasHalfTexel = 0.5f / 256.0f;
    constexpr AtlasSlotUV kAtlasUVTable[16] = {
        { 0 * kAtlasCellSize + kAtlasHalfTexel, 0 * kAtlasCellSize + kAtlasHalfTexel, 1 * kAtlasCellSize - kAtlasHalfTexel, 1 * kAtlasCellSize - kAtlasHalfTexel },
        { 1 * kAtlasCellSize + kAtlasHalfTexel, 0 * kAtlasCellSize + kAtlasHalfTexel, 2 * kAtlasCellSize - kAtlasHalfTexel, 1 * kAtlasCellSize - kAtlasHalfTexel },
        { 2 * kAtlasCellSize + kAtlasHalfTexel, 0 * kAtlasCellSize + kAtlasHalfTexel, 3 * kAtlasCellSize - kAtlasHalfTexel, 1 * kAtlasCellSize - kAtlasHalfTexel },
        { 3 * kAtlasCellSize + kAtlasHalfTexel, 0 * kAtlasCellSize + kAtlasHalfTexel, 4 * kAtlasCellSize - kAtlasHalfTexel, 1 * kAtlasCellSize - kAtlasHalfTexel },
        { 0 * kAtlasCellSize + kAtlasHalfTexel, 1 * kAtlasCellSize + kAtlasHalfTexel, 1 * kAtlasCellSize - kAtlasHalfTexel, 2 * kAtlasCellSize - kAtlasHalfTexel },
        { 1 * kAtlasCellSize + kAtlasHalfTexel, 1 * kAtlasCellSize + kAtlasHalfTexel, 2 * kAtlasCellSize - kAtlasHalfTexel, 2 * kAtlasCellSize - kAtlasHalfTexel },
        { 2 * kAtlasCellSize + kAtlasHalfTexel, 1 * kAtlasCellSize + kAtlasHalfTexel, 3 * kAtlasCellSize - kAtlasHalfTexel, 2 * kAtlasCellSize - kAtlasHalfTexel },
        { 3 * kAtlasCellSize + kAtlasHalfTexel, 1 * kAtlasCellSize + kAtlasHalfTexel, 4 * kAtlasCellSize - kAtlasHalfTexel, 2 * kAtlasCellSize - kAtlasHalfTexel },
        { 0 * kAtlasCellSize + kAtlasHalfTexel, 2 * kAtlasCellSize + kAtlasHalfTexel, 1 * kAtlasCellSize - kAtlasHalfTexel, 3 * kAtlasCellSize - kAtlasHalfTexel },
        { 1 * kAtlasCellSize + kAtlasHalfTexel, 2 * kAtlasCellSize + kAtlasHalfTexel, 2 * kAtlasCellSize - kAtlasHalfTexel, 3 * kAtlasCellSize - kAtlasHalfTexel },
        { 2 * kAtlasCellSize + kAtlasHalfTexel, 2 * kAtlasCellSize + kAtlasHalfTexel, 3 * kAtlasCellSize - kAtlasHalfTexel, 3 * kAtlasCellSize - kAtlasHalfTexel },
        { 3 * kAtlasCellSize + kAtlasHalfTexel, 2 * kAtlasCellSize + kAtlasHalfTexel, 4 * kAtlasCellSize - kAtlasHalfTexel, 3 * kAtlasCellSize - kAtlasHalfTexel },
        { 0 * kAtlasCellSize + kAtlasHalfTexel, 3 * kAtlasCellSize + kAtlasHalfTexel, 1 * kAtlasCellSize - kAtlasHalfTexel, 4 * kAtlasCellSize - kAtlasHalfTexel },
        { 1 * kAtlasCellSize + kAtlasHalfTexel, 3 * kAtlasCellSize + kAtlasHalfTexel, 2 * kAtlasCellSize - kAtlasHalfTexel, 4 * kAtlasCellSize - kAtlasHalfTexel },
        { 2 * kAtlasCellSize + kAtlasHalfTexel, 3 * kAtlasCellSize + kAtlasHalfTexel, 3 * kAtlasCellSize - kAtlasHalfTexel, 4 * kAtlasCellSize - kAtlasHalfTexel },
        { 3 * kAtlasCellSize + kAtlasHalfTexel, 3 * kAtlasCellSize + kAtlasHalfTexel, 4 * kAtlasCellSize - kAtlasHalfTexel, 4 * kAtlasCellSize - kAtlasHalfTexel }
    };

    float s_CachedWaterR = 0.08f;
    float s_CachedWaterG = 0.18f;
    float s_CachedWaterB = 0.24f;

    inline int WorldToCellCoord(float v) {
        return static_cast<int>(std::floor(v * SPATIAL_INV_CELL_SIZE));
    }

    inline bool QueryWaterHeightLocal(float x, float y, float refZ, float& outWaterZ) {
        float waterZ = 0.0f;
        if (CWaterLevel::GetWaterLevelNoWaves(x, y, refZ, &waterZ)) {
            outWaterZ = waterZ;
            return true;
        }
        float camWaterZ = CLeafSystem::sEnv.camWaterZ;
        if (camWaterZ != 0.0f && CWaterLevel::GetWaterLevelNoWaves(x, y, camWaterZ, &waterZ)) {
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

    inline RwRGBA ApplyWaterOpticalTint(
        float r,
        float g,
        float b,
        float alpha01,
        bool camUnderwater,
        bool leafSubmerged,
        float submergedDepth,
        float distSq
    ) {
        const float wR = s_CachedWaterR;
        const float wG = s_CachedWaterG;
        const float wB = s_CachedWaterB;

        if (!camUnderwater && leafSubmerged) {
            float depthFactor = ClampFloat(submergedDepth / 14.0f, 0.0f, 1.0f);
            float absorb = 0.68f - depthFactor * 0.30f;
            float tintMix = ClampFloat(0.35f + depthFactor * 0.45f, 0.35f, 0.80f);
            r = (r * absorb * 0.65f) * (1.0f - tintMix) + (wR * 0.75f) * tintMix;
            g = (g * absorb * 0.90f) * (1.0f - tintMix) + (wG * 0.85f) * tintMix;
            b = (b * absorb * 1.00f) * (1.0f - tintMix) + (wB * 0.95f) * tintMix;
            alpha01 *= ClampFloat(0.85f - depthFactor * 0.45f, 0.38f, 0.88f);
        }
        else if (camUnderwater) {
            if (leafSubmerged) {
                r = ClampFloat(r * 0.58f + wR * 0.35f, 0.04f, 0.85f);
                g = ClampFloat(g * 0.82f + wG * 0.45f, 0.10f, 0.95f);
                b = ClampFloat(b * 0.92f + wB * 0.52f, 0.14f, 1.00f);
                float dist = std::sqrt(distSq);
                float maxUwDist = ClampFloat(CLeafSystem::fDrawDistance, 28.0f, 60.0f);
                float uwDistFade = ClampFloat(1.0f - (dist / maxUwDist) * 0.72f, 0.25f, 1.0f);
                alpha01 *= uwDistFade;
            }
            else {
                alpha01 *= 0.62f;
            }
        }

        RwRGBA outColor;
        outColor.red = static_cast<RwUInt8>(ClampFloat(r * 255.0f, 10.0f, 255.0f));
        outColor.green = static_cast<RwUInt8>(ClampFloat(g * 255.0f, 10.0f, 255.0f));
        outColor.blue = static_cast<RwUInt8>(ClampFloat(b * 255.0f, 10.0f, 255.0f));
        outColor.alpha = static_cast<RwUInt8>(ClampFloat(alpha01 * 255.0f, 0.0f, 255.0f));
        return outColor;
    }

    inline float ComputeNightBlendFactor() {
        float exactHour = static_cast<float>(CClock::ms_nGameClockHours) + (static_cast<float>(CClock::ms_nGameClockMinutes) / 60.0f);
        // Transisi sore (18:00 -> 20:30) dari 0.0 ke 1.0
        if (exactHour >= 18.0f && exactHour <= 20.5f) {
            float t = (exactHour - 18.0f) / 2.5f;
            return t * t * (3.0f - 2.0f * t);
        }
        // Transisi pagi (05:00 -> 07:00) dari 1.0 ke 0.0
        if (exactHour >= 5.0f && exactHour <= 7.0f) {
            float t = 1.0f - ((exactHour - 5.0f) / 2.0f);
            return t * t * (3.0f - 2.0f * t);
        }
        return (exactHour > 20.5f || exactHour < 5.0f) ? 1.0f : 0.0f;
    }

    inline RwRGBA ComputeLeafDynamicColorLOD(
        const CLeaf& leaf,
        eRenderLOD lod,
        const CVector& ambientBase,
        const CVector& sunDir,
        const CVector& sunColor,
        float nightBlend,
        bool camUnderwater,
        bool leafSubmerged,
        float submergedDepth,
        float distSq
    ) {
        float rawShade = static_cast<float>(leaf.m_nShade) * (1.0f / 255.0f);
        float shadeNorm = 0.50f + rawShade * 0.50f;

        float t = ClampFloat(leaf.m_fFadeAlpha, 0.0f, 1.0f);
        float smoothFade = t * t * (3.0f - 2.0f * t);
        float baseAlpha01 = (static_cast<float>(leaf.m_nAlpha) / 255.0f) * smoothFade;

        if (lod == eRenderLOD::FAR_BILLBOARD) {
            float r = (ambientBase.x + sunColor.x * 0.72f) * shadeNorm;
            float g = (ambientBase.y + sunColor.y * 0.72f) * shadeNorm;
            float b = (ambientBase.z + sunColor.z * 0.72f) * shadeNorm;

            if (leaf.m_eType == eDebrisType::INSECT && nightBlend > 0.01f && leaf.m_nAtlasSlot == 13) {
                r += 0.55f * nightBlend;
                g += 0.70f * nightBlend;
                b += 0.20f * nightBlend;
            }

            return ApplyWaterOpticalTint(r, g, b, baseAlpha01, camUnderwater, leafSubmerged, submergedDepth, distSq);
        }

        float rawDot = leaf.m_vecUp.x * sunDir.x + leaf.m_vecUp.y * sunDir.y + leaf.m_vecUp.z * sunDir.z;
        float ndotl = 0.55f + 0.45f * std::fabs(rawDot);

        float r = (ambientBase.x + sunColor.x * ndotl) * shadeNorm;
        float g = (ambientBase.y + sunColor.y * ndotl) * shadeNorm;
        float b = (ambientBase.z + sunColor.z * ndotl) * shadeNorm;

        if (leaf.m_eType == eDebrisType::INSECT && nightBlend > 0.01f) {
            if (leaf.m_nAtlasSlot == 13) {
                r += 0.62f * nightBlend;
                g += 0.78f * nightBlend;
                b += 0.22f * nightBlend;
            }
            else {
                r += 0.28f * nightBlend;
                g += 0.30f * nightBlend;
                b += 0.14f * nightBlend;
            }
        }

        if (lod != eRenderLOD::FAR_BILLBOARD && nightBlend > 0.01f) {
            int leafCellX = WorldToCellCoord(leaf.m_vecPos.x);
            int leafCellY = WorldToCellCoord(leaf.m_vecPos.y);

            for (int i = 0; i < CLeafSystem::nHeadlightCount; ++i) {
                const CachedHeadlight& hl = CLeafSystem::aHeadlights[i];
                if (std::abs(leafCellX - hl.cellX) > 7 || std::abs(leafCellY - hl.cellY) > 7) continue;

                float dx = leaf.m_vecPos.x - hl.pos.x;
                float dy = leaf.m_vecPos.y - hl.pos.y;
                float dz = leaf.m_vecPos.z - hl.pos.z;
                float hlDistSq = dx * dx + dy * dy + dz * dz;
                if (hlDistSq > 1296.0f || hlDistSq < 0.05f) continue;

                float invDist = FastInvSqrt(hlDistSq);
                float dot = (dx * hl.fwd.x + dy * hl.fwd.y + dz * hl.fwd.z) * invDist;

                if (dot > 0.62f) {
                    float outerCone = ClampFloat((dot - 0.62f) / 0.38f, 0.0f, 1.0f);
                    outerCone = outerCone * outerCone * (3.0f - 2.0f * outerCone);

                    float innerCone = 0.0f;
                    if (dot > 0.86f) {
                        float tIn = ClampFloat((dot - 0.86f) / 0.14f, 0.0f, 1.0f);
                        innerCone = tIn * tIn;
                    }

                    float dist = hlDistSq * invDist;
                    float normDist = ClampFloat(1.0f - (dist / 36.0f), 0.0f, 1.0f);
                    float distAtten = normDist * normDist;

                    // Lerp intensitas headlamp sesuai transisi siang <-> malam
                    float lightBoost = (outerCone * 0.55f + innerCone * 0.65f) * distAtten * nightBlend;

                    r += 1.00f * lightBoost;
                    g += 0.92f * lightBoost;
                    b += 0.74f * lightBoost;
                }
            }

            if (lod == eRenderLOD::NEAR_FULL) {
                float dxP = leaf.m_vecPos.x - CLeafSystem::sEnv.playerPosCache.x;
                float dyP = leaf.m_vecPos.y - CLeafSystem::sEnv.playerPosCache.y;
                float distPlayerSq = dxP * dxP + dyP * dyP;
                if (distPlayerSq < 144.0f && distPlayerSq > 0.001f) {
                    float distP = distPlayerSq * FastInvSqrt(distPlayerSq);
                    float atten = (1.0f - distP * 0.0833f) * 0.12f * nightBlend;
                    r += 0.95f * atten;
                    g += 0.82f * atten;
                    b += 0.60f * atten;
                }
            }
        }

        return ApplyWaterOpticalTint(r, g, b, baseAlpha01, camUnderwater, leafSubmerged, submergedDepth, distSq);
    }
}

void CLeafRenderer::Render() {
    if (!CLeafSystem::bInitialized || !CLeafSystem::pLeafTexture || CLeafSystem::bIsSystemSuppressed) return;

    CVector camPos = TheCamera.GetPosition();
    CVector camFwd = TheCamera.GetForward();
    CVector camRight = TheCamera.GetRight();
    CVector camUp = TheCamera.GetUp();
    CLeafSystem::sEnv.camUnderwater = QueryWaterHeightLocal(camPos.x, camPos.y, camPos.z, CLeafSystem::sEnv.camWaterZ) && (camPos.z < CLeafSystem::sEnv.camWaterZ);

    float baseMaxDistSq = CLeafSystem::fDrawDistance * CLeafSystem::fDrawDistance;
    float tumbleweedMaxDistSq = (CLeafSystem::fDrawDistance * 2.0f) * (CLeafSystem::fDrawDistance * 2.0f);

    RwCamera* activeRwCam = RwCameraGetCurrentCamera();
    auto isSphereInFrustum = [&](const CVector& pos, float radius) -> bool {
        if (activeRwCam) {
            RwSphere sphere;
            sphere.center.x = pos.x;
            sphere.center.y = pos.y;
            sphere.center.z = pos.z;
            sphere.radius = radius;
            return RwCameraFrustumTestSphere(activeRwCam, &sphere) != rwSPHEREOUTSIDE;
        }
        return TheCamera.IsSphereVisible(pos, radius);
    };

    int maxRenderQuota = ClampInt(CLeafSystem::nEffectiveQuota, 0, MAX_LEAVES_LIMIT);

    // Hierarchical Cluster Bounding Sphere
    CVector clusterMin[CLUSTER_COUNT];
    CVector clusterMax[CLUSTER_COUNT];
    bool clusterHasMembers[CLUSTER_COUNT] = { false };
    bool clusterVisible[CLUSTER_COUNT + 1];

    for (int i = 0; i < maxRenderQuota; ++i) {
        const CLeaf& leaf = CLeafSystem::aLeaves[i];
        if (leaf.m_nState == eLeafState::INACTIVE_RESPAWN) continue;
        unsigned char cid = leaf.m_nClusterId;
        if (cid < CLUSTER_COUNT) {
            if (!clusterHasMembers[cid]) {
                clusterMin[cid] = leaf.m_vecPos;
                clusterMax[cid] = leaf.m_vecPos;
                clusterHasMembers[cid] = true;
            }
            else {
                if (leaf.m_vecPos.x < clusterMin[cid].x) clusterMin[cid].x = leaf.m_vecPos.x;
                if (leaf.m_vecPos.y < clusterMin[cid].y) clusterMin[cid].y = leaf.m_vecPos.y;
                if (leaf.m_vecPos.z < clusterMin[cid].z) clusterMin[cid].z = leaf.m_vecPos.z;
                if (leaf.m_vecPos.x > clusterMax[cid].x) clusterMax[cid].x = leaf.m_vecPos.x;
                if (leaf.m_vecPos.y > clusterMax[cid].y) clusterMax[cid].y = leaf.m_vecPos.y;
                if (leaf.m_vecPos.z > clusterMax[cid].z) clusterMax[cid].z = leaf.m_vecPos.z;
            }
        }
    }

    for (int c = 0; c < CLUSTER_COUNT; ++c) {
        if (!clusterHasMembers[c]) {
            clusterVisible[c] = false;
            continue;
        }
        CVector cCenter = (clusterMin[c] + clusterMax[c]) * 0.5f;
        CVector cHalfExt = (clusterMax[c] - clusterMin[c]) * 0.5f;
        float halfExtSq = cHalfExt.MagnitudeSqr();
        float cRadius = ((halfExtSq > 1e-6f) ? (halfExtSq * FastInvSqrt(halfExtSq)) : 0.0f) + 1.0f;
        clusterVisible[c] = isSphereInFrustum(cCenter, cRadius);
    }
    clusterVisible[CLUSTER_COUNT] = true;

    // Pass A — Visibility & LOD Classification
    CLeafSystem::nLastVisibilityPassFrame = CLeafSystem::nFrameCounter;
    CLeafSystem::nVisibleCutoutCount = 0;
    CLeafSystem::nVisibleAlphaCount = 0;

    for (int i = 0; i < maxRenderQuota; ++i) {
        CLeaf& leaf = CLeafSystem::aLeaves[i];
        if (leaf.m_nState == eLeafState::INACTIVE_RESPAWN) continue;

        unsigned char cid = (leaf.m_nClusterId <= CLUSTER_COUNT) ? leaf.m_nClusterId : CLUSTER_COUNT;
        if (leaf.m_eType != eDebrisType::TUMBLEWEED && !clusterVisible[cid]) {
            leaf.m_bCachedVisible = false;
            leaf.m_nLastVisFrame = CLeafSystem::nFrameCounter;
            continue;
        }

        float dx = leaf.m_vecPos.x - camPos.x;
        float dy = leaf.m_vecPos.y - camPos.y;
        float dz = leaf.m_vecPos.z - camPos.z;

        float distSq = dx * dx + dy * dy + dz * dz;
        float maxDistSq = (leaf.m_eType == eDebrisType::TUMBLEWEED) ? tumbleweedMaxDistSq : baseMaxDistSq;
        if (distSq > maxDistSq) {
            leaf.m_bCachedVisible = false;
            leaf.m_nLastVisFrame = CLeafSystem::nFrameCounter;
            continue;
        }

        float scale = leaf.GetScale();
        float cullRadius = scale * 3.0f + 0.35f;

        float forwardDot = dx * camFwd.x + dy * camFwd.y + dz * camFwd.z;
        if (forwardDot < -cullRadius) {
            leaf.m_bCachedVisible = false;
            leaf.m_nLastVisFrame = CLeafSystem::nFrameCounter;
            continue;
        }

        float leafWaterZ = CLeafSystem::sEnv.camWaterZ;
        bool leafHasWater = false;
        if (leaf.m_bOverWater || CLeafSystem::sEnv.camUnderwater) {
            leafHasWater = QueryWaterHeightLocal(leaf.m_vecPos.x, leaf.m_vecPos.y, leaf.m_vecPos.z, leafWaterZ);
        }
        bool leafSubmerged = leafHasWater && (leaf.m_vecPos.z < leafWaterZ - 0.02f);
        float submergedDepth = leafSubmerged ? (leafWaterZ - leaf.m_vecPos.z) : 0.0f;

        if (!CLeafSystem::sEnv.camUnderwater && leafSubmerged && submergedDepth > 18.0f) {
            leaf.m_bCachedVisible = false;
            leaf.m_nLastVisFrame = CLeafSystem::nFrameCounter;
            continue;
        }

        if (!isSphereInFrustum(leaf.m_vecPos, cullRadius)) {
            leaf.m_bCachedVisible = false;
            leaf.m_nLastVisFrame = CLeafSystem::nFrameCounter;
            continue;
        }

        leaf.m_bCachedVisible = true;
        leaf.m_nLastVisFrame = CLeafSystem::nFrameCounter;

        eRenderLOD lod = eRenderLOD::NEAR_FULL;
        if (leaf.m_eType == eDebrisType::TUMBLEWEED) {
            if (distSq > 2025.0f) lod = eRenderLOD::FAR_BILLBOARD;
            else if (distSq > 784.0f) lod = eRenderLOD::MID_REDUCED;
        }
        else {
            if (distSq > 484.0f) lod = eRenderLOD::FAR_BILLBOARD;
            else if (distSq > 144.0f) lod = eRenderLOD::MID_REDUCED;
        }

        bool forceAlphaPass = leafSubmerged || (CLeafSystem::sEnv.camUnderwater && !leafSubmerged);
        if (!forceAlphaPass && leaf.m_Phys.isCutoutAlpha && leaf.m_fFadeAlpha >= 0.99f) {
            if (CLeafSystem::nVisibleCutoutCount < MAX_LEAVES_LIMIT) {
                CLeafSystem::aVisibleCutout[CLeafSystem::nVisibleCutoutCount++] = { i, distSq, scale, submergedDepth, lod, leafSubmerged };
            }
        }
        else {
            if (CLeafSystem::nVisibleAlphaCount < MAX_LEAVES_LIMIT) {
                CLeafSystem::aVisibleAlpha[CLeafSystem::nVisibleAlphaCount++] = { i, distSq, scale, submergedDepth, lod, leafSubmerged };
            }
        }
    }

    if (CLeafSystem::nVisibleCutoutCount == 0 && CLeafSystem::nVisibleAlphaCount == 0) return;

    s_CachedWaterR = ClampFloat(CTimeCycle::m_CurrentColours.m_fWaterRed * (1.0f / 255.0f), 0.04f, 0.45f);
    s_CachedWaterG = ClampFloat(CTimeCycle::m_CurrentColours.m_fWaterGreen * (1.0f / 255.0f), 0.12f, 0.65f);
    s_CachedWaterB = ClampFloat(CTimeCycle::m_CurrentColours.m_fWaterBlue * (1.0f / 255.0f), 0.16f, 0.75f);

    float nightBlend = ComputeNightBlendFactor();

    // Lerp halus batas minimum ambient antara siang (0.42) dan malam (0.14)
    float dayAmbientMin = 0.42f + (0.14f - 0.42f) * nightBlend;
    CVector ambientColor(
        ClampFloat(CTimeCycle::m_CurrentColours.m_fAmbientRed * 1.45f, dayAmbientMin, 1.0f),
        ClampFloat(CTimeCycle::m_CurrentColours.m_fAmbientGreen * 1.45f, dayAmbientMin, 1.0f),
        ClampFloat(CTimeCycle::m_CurrentColours.m_fAmbientBlue * 1.45f, dayAmbientMin, 1.0f)
    );

    CVector sunColor(
        ClampFloat(CTimeCycle::m_CurrentColours.m_fDirectionalRed * 1.15f, 0.0f, 1.0f),
        ClampFloat(CTimeCycle::m_CurrentColours.m_fDirectionalGreen * 1.15f, 0.0f, 1.0f),
        ClampFloat(CTimeCycle::m_CurrentColours.m_fDirectionalBlue * 1.15f, 0.0f, 1.0f)
    );

    int sunIdx = CTimeCycle::m_CurrentStoredValue;
    CVector sunDir = (sunIdx >= 0 && sunIdx < 16) ? CTimeCycle::m_VectorToSun[sunIdx] : CVector(0.0f, 0.0f, 1.0f);
    FastVecNormalize(sunDir);

    auto emitVisibleBatch = [&](const VisibleParticleEntry* list, int count) {
        for (int idx = 0; idx < count; ++idx) {
            const VisibleParticleEntry& vis = list[idx];
            CLeaf& leaf = CLeafSystem::aLeaves[vis.leafIndex];

            const bool leafSubmerged = vis.isSubmerged;
            const float submergedDepth = vis.submergedDepth;

            unsigned int colorInterval = (leafSubmerged || CLeafSystem::sEnv.camUnderwater) ? 1u
                : ((vis.lod == eRenderLOD::NEAR_FULL) ? 1u : ((vis.lod == eRenderLOD::MID_REDUCED) ? 3u : 6u));
            if (leaf.m_nLastColorFrame == 0xFFFFFFFFu || ((CLeafSystem::nFrameCounter - leaf.m_nLastColorFrame) >= colorInterval)) {
                leaf.m_CachedDynColor = ComputeLeafDynamicColorLOD(
                    leaf, vis.lod, ambientColor, sunDir, sunColor, nightBlend,
                    CLeafSystem::sEnv.camUnderwater, leafSubmerged, submergedDepth, vis.distSq
                );
                leaf.m_nLastColorFrame = CLeafSystem::nFrameCounter;
            }
            RwRGBA dynColor = leaf.m_CachedDynColor;

            const AtlasSlotUV& uv = kAtlasUVTable[leaf.m_nAtlasSlot & 0x0Fu];
            const float u0 = uv.u0;
            const float v0 = uv.v0;
            const float u1 = uv.u1;
            const float v1 = uv.v1;
            const float scale = vis.scale;

            if (leaf.m_nState == eLeafState::ATTACHED_ENTITY && leaf.m_pAttachedEntity) {
                CVector right = VecCross(leaf.m_vecForward, leaf.m_vecUp);
                FastVecNormalize(right);
                CVector fwd = VecCross(leaf.m_vecUp, right);
                FastVecNormalize(fwd);

                float attachScale = leaf.m_bAttachedToVehicle ? scale : (scale * 0.85f);
                CVector vF = fwd * attachScale;
                CVector vR = right * attachScale;

                CLeafBatchRenderer::PushQuad(
                    leaf.m_vecPos - vF - vR,
                    leaf.m_vecPos + vF - vR,
                    leaf.m_vecPos + vF + vR,
                    leaf.m_vecPos - vF + vR,
                    dynColor, u0, v0, u1, v1
                );
                continue;
            }

            if (leaf.m_Phys.useBillboard || (vis.lod == eRenderLOD::FAR_BILLBOARD && leaf.m_eType == eDebrisType::INSECT)) {
                CVector bR = camRight * scale;
                CVector bU = camUp * scale;
                CLeafBatchRenderer::PushQuad(
                    leaf.m_vecPos - bU - bR,
                    leaf.m_vecPos + bU - bR,
                    leaf.m_vecPos + bU + bR,
                    leaf.m_vecPos - bU + bR,
                    dynColor, u0, v0, u1, v1
                );
            }
            else if (leaf.m_eType == eDebrisType::TUMBLEWEED) {
                if (vis.lod == eRenderLOD::FAR_BILLBOARD) {
                    CVector bR = camRight * scale;
                    CVector bU = camUp * scale;
                    CLeafBatchRenderer::PushQuad(
                        leaf.m_vecPos - bU - bR,
                        leaf.m_vecPos + bU - bR,
                        leaf.m_vecPos + bU + bR,
                        leaf.m_vecPos - bU + bR,
                        dynColor, u0, v0, u1, v1
                    );
                }
                else {
                    CVector right = VecCross(leaf.m_vecForward, leaf.m_vecUp);
                    if (right.MagnitudeSqr() < 0.0001f) {
                        CVector refAxis = (std::fabs(leaf.m_vecUp.z) < 0.9f) ? CVector(0.0f, 0.0f, 1.0f) : CVector(1.0f, 0.0f, 0.0f);
                        right = VecCross(refAxis, leaf.m_vecUp);
                    }
                    FastVecNormalize(right);
                    CVector orthoFwd = VecCross(leaf.m_vecUp, right);
                    FastVecNormalize(orthoFwd);

                    CVector vF = orthoFwd * scale;
                    CVector vR = right * scale;
                    CVector vU = leaf.m_vecUp * scale;

                    CLeafBatchRenderer::PushQuad(leaf.m_vecPos - vF - vR, leaf.m_vecPos + vF - vR, leaf.m_vecPos + vF + vR, leaf.m_vecPos - vF + vR, dynColor, u0, v0, u1, v1);
                    CLeafBatchRenderer::PushQuad(leaf.m_vecPos - vF - vU, leaf.m_vecPos + vF - vU, leaf.m_vecPos + vF + vU, leaf.m_vecPos - vF + vU, dynColor, u0, v0, u1, v1);
                    if (vis.lod == eRenderLOD::NEAR_FULL) {
                        CLeafBatchRenderer::PushQuad(leaf.m_vecPos - vR - vU, leaf.m_vecPos + vR - vU, leaf.m_vecPos + vR + vU, leaf.m_vecPos - vR + vU, dynColor, u0, v0, u1, v1);
                    }
                }
            }
            else {
                CVector right = VecCross(leaf.m_vecForward, leaf.m_vecUp);
                FastVecNormalize(right);
                CVector vF = leaf.m_vecForward * scale;
                CVector vR = right * scale;
                CLeafBatchRenderer::PushQuad(
                    leaf.m_vecPos - vF - vR,
                    leaf.m_vecPos + vF - vR,
                    leaf.m_vecPos + vF + vR,
                    leaf.m_vecPos - vF + vR,
                    dynColor, u0, v0, u1, v1
                );
            }
        }
    };

    // Pass B — Split Cutout Pass & Translucent Pass
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void*)TRUE);
    RwRenderStateSet(rwRENDERSTATECULLMODE, (void*)rwCULLMODECULLNONE);
    RwRenderStateSet(rwRENDERSTATEFOGENABLE, (void*)(CLeafSystem::sEnv.camUnderwater ? TRUE : FALSE));
    RwRenderStateSet(rwRENDERSTATESHADEMODE, (void*)rwSHADEMODEGOURAUD);
    RwRenderStateSet(rwRENDERSTATETEXTUREFILTER, (void*)rwFILTERLINEAR);

    RwRaster* batchRaster = RwTextureGetRaster(CLeafSystem::pLeafTexture);
    if (!batchRaster) return;
    CLeafBatchRenderer::BeginBatch(batchRaster);

    if (CLeafSystem::nVisibleCutoutCount > 0) {
        RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)TRUE);
        RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)TRUE);
        RwRenderStateSet(rwRENDERSTATESRCBLEND, (void*)rwBLENDSRCALPHA);
        RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void*)rwBLENDINVSRCALPHA);
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTION, (void*)rwALPHATESTFUNCTIONGREATEREQUAL);
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTIONREF, (void*)128);

        emitVisibleBatch(CLeafSystem::aVisibleCutout, CLeafSystem::nVisibleCutoutCount);
        CLeafBatchRenderer::Flush();

        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTION, (void*)rwALPHATESTFUNCTIONALWAYS);
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTIONREF, (void*)0);
    }

    if (CLeafSystem::nVisibleAlphaCount > 0) {
        RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)FALSE);
        RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)TRUE);
        RwRenderStateSet(rwRENDERSTATESRCBLEND, (void*)rwBLENDSRCALPHA);
        RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void*)rwBLENDINVSRCALPHA);
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTION, (void*)rwALPHATESTFUNCTIONALWAYS);
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTIONREF, (void*)0);

        emitVisibleBatch(CLeafSystem::aVisibleAlpha, CLeafSystem::nVisibleAlphaCount);
        CLeafBatchRenderer::Flush();
    }

    CLeafBatchRenderer::EndBatch();

    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, nullptr);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)FALSE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)TRUE);
    RwRenderStateSet(rwRENDERSTATECULLMODE, (void*)rwCULLMODECULLBACK);
}
