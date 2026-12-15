#include "LeafPhysics.h"
#include "LeafSystem.h"
#include "../../Core/MathUtils.h"
#include "../../Environment/WindSystem.h"
#include "CWorld.h"
#include "CColPoint.h"
#include "CWaterLevel.h"
#include "CPools.h"
#include "CPed.h"
#include "ePedBones.h"
#include "CVehicle.h"
#include "CEntity.h"
#include "CWeather.h"
#include "CTimer.h"
#include "common.h"
#include <cmath>
#include <cstdlib>

namespace {
    struct CachedPedBoneFrame {
        CPed* ped;
        int boneId;
        unsigned int frame;
        RwV3d bonePos;
        CVector boneRight;
        CVector boneFwd;
        CVector boneAxis;
    };

    inline int GetChildBoneForAttach(int boneId) {
        switch (boneId) {
        case 3:  return 4;
        case 4:  return 5;
        case 5:  return 6;
        case 6:  return 5;
        case 32: return 33;
        case 22: return 23;
        case 33: return 34;
        case 23: return 24;
        case 41: return 42;
        case 51: return 52;
        case 42: return 43;
        case 52: return 53;
        default: return 4;
        }
    }

    inline const CachedPedBoneFrame& ResolvePedBoneTransformCached(CPed* ped, int boneId, unsigned int frame) {
        static CachedPedBoneFrame s_Cache[8];
        static int s_NextSlot = 0;

        for (int i = 0; i < 8; ++i) {
            if (s_Cache[i].ped == ped && s_Cache[i].boneId == boneId && s_Cache[i].frame == frame) {
                return s_Cache[i];
            }
        }

        CachedPedBoneFrame& slot = s_Cache[s_NextSlot];
        s_NextSlot = (s_NextSlot + 1) & 7;

        slot.ped = ped;
        slot.boneId = boneId;
        slot.frame = frame;

        int childBone = GetChildBoneForAttach(boneId);
        RwV3d cPos;
        ped->GetBonePosition(slot.bonePos, boneId, true);
        ped->GetBonePosition(cPos, childBone, true);

        CVector boneAxis(cPos.x - slot.bonePos.x, cPos.y - slot.bonePos.y, cPos.z - slot.bonePos.z);
        if (boneId == 6) boneAxis = boneAxis * -1.0f;
        if (boneAxis.MagnitudeSqr() < 0.0001f) boneAxis = ped->m_matrix->at;
        FastVecNormalize(boneAxis);

        CVector refVec = ped->m_matrix->up;
        if (std::fabs(boneAxis.x * refVec.x + boneAxis.y * refVec.y + boneAxis.z * refVec.z) > 0.92f) {
            refVec = ped->m_matrix->right;
        }
        CVector boneRight = VecCross(refVec, boneAxis);
        FastVecNormalize(boneRight);
        CVector boneFwd = VecCross(boneAxis, boneRight);
        FastVecNormalize(boneFwd);

        slot.boneRight = boneRight;
        slot.boneFwd = boneFwd;
        slot.boneAxis = boneAxis;
        return slot;
    }

    inline bool RandomEventRate(float lambda, float dt, uint32_t& rngState) {
        return RandomEventRateFast(lambda, dt, rngState);
    }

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

    inline bool BounceOffSteepSurface(CVector& vel, const CVector& normal, float restitution, float minBounceSpeed) {
        float vDotN = vel.x * normal.x + vel.y * normal.y + vel.z * normal.z;
        if (vDotN < 0.0f) {
            float impulse = (1.0f + restitution) * vDotN;
            vel.x -= normal.x * impulse;
            vel.y -= normal.y * impulse;
            vel.z -= normal.z * impulse;

            float postDot = vel.x * normal.x + vel.y * normal.y + vel.z * normal.z;
            if (postDot < minBounceSpeed) {
                float boost = minBounceSpeed - postDot;
                vel.x += normal.x * boost;
                vel.y += normal.y * boost;
                vel.z += normal.z * boost;
            }
            return true;
        }
        return false;
    }

    inline void BeginPhysicsEaseIn(CLeaf& leaf, const CVector& targetVel, float durationSec) {
        leaf.m_vecVel = targetVel * 0.12f; // Impuls awal lembut (12%) agar langsung lepas dari tanah
        leaf.m_vecActivationImpulse = targetVel * 0.88f; // Sisa 88% disalurkan bertahap
        leaf.m_fActivationEaseTimer = 0.0f;
        leaf.m_fActivationEaseDuration = durationSec;
    }

    inline bool IsPedSafeForBoneAttachment(CPed* ped) {
        if (!ped || !CPools::ms_pPedPool || !CPools::ms_pPedPool->IsObjectValid(ped)) {
            return false;
        }
        if (!ped->m_matrix || ped->bFadeOut || !ped->m_pRwClump) {
            return false;
        }
        // Verify skin animation hierarchy exists before CPed::GetBonePosition calls _RpClumpForAllAtomics
        return GetAnimHierarchyFromSkinClump(ped->m_pRwClump) != nullptr;
    }

    inline bool IsVehicleSafeForAttachment(CVehicle* veh) {
        if (!veh || !CPools::ms_pVehiclePool || !CPools::ms_pVehiclePool->IsObjectValid(veh)) {
            return false;
        }
        if (!veh->m_matrix || veh->bFadeOut || !veh->m_pRwClump) {
            return false;
        }
        return veh->m_nStatus != STATUS_WRECKED;
    }

    inline bool TryAttachDebrisToEntity(CLeaf& leaf, int leafIdx, CEntity* entity, const CVector& hitPos, const CVector& hitNormal, float currentTime) {
        if (!entity) return false;
        if (leaf.m_eType == eDebrisType::INSECT || leaf.m_eType == eDebrisType::TUMBLEWEED || leaf.m_eType == eDebrisType::POLLEN_DUST) return false;
        if (leaf.m_fSleepTimer < 0.0f) return false;

        bool isVeh = (entity->m_nType == ENTITY_TYPE_VEHICLE);
        bool isPed = (entity->m_nType == ENTITY_TYPE_PED);
        if (!isVeh && !isPed) return false;

        // Partikel berat (kerikil/kaleng) tidak menempel di baju ped, hanya bisa tersangkut sebentar di celah/kap kendaraan
        if (isPed && leaf.m_Phys.mass > 1.45f) return false;

        leaf.m_nAttachBoneId = -1;

        if (isPed) {
            CPed* ped = static_cast<CPed*>(entity);
            if (!IsPedSafeForBoneAttachment(ped) || !ped->IsAlive() || ped->bInVehicle) return false;
            // ID tulang standar GTA:SA: 3=Spine1, 4=UpperTorso, 5=Neck, 6=Head,
            // 32=L_UpperArm, 22=R_UpperArm, 33=L_ForeArm, 23=R_ForeArm,
            // 41=L_Thigh, 51=R_Thigh, 42=L_Calf, 52=R_Calf
            static const int kCandidateBones[12] = {
                3, 4, 5, 6,
                32, 22, 33, 23,
                41, 51, 42, 52
            };

            int bestBone = 3;
            float bestDistSq = 9999.0f;
            RwV3d bestBonePos = { 0.0f, 0.0f, 0.0f };

            for (int i = 0; i < 12; ++i) {
                int b = kCandidateBones[i];
                RwV3d bPos;
                ped->GetBonePosition(bPos, b, true); // true = posisi tulang animasi dinamis aktif
                float dx = hitPos.x - bPos.x;
                float dy = hitPos.y - bPos.y;
                float dz = hitPos.z - bPos.z;
                float dSq = dx * dx + dy * dy + dz * dz;
                if (dSq < bestDistSq) {
                    bestDistSq = dSq;
                    bestBone = b;
                    bestBonePos = bPos;
                }
            }

            float limbRadius = (bestBone == 3 || bestBone == 4) ? 0.18f
                : ((bestBone == 6 || bestBone == 5) ? 0.12f : 0.095f);

            CVector radial(hitPos.x - bestBonePos.x, hitPos.y - bestBonePos.y, hitPos.z - bestBonePos.z);
            if (radial.MagnitudeSqr() < 0.0001f) radial = hitNormal;
            FastVecNormalize(radial);
            CVector snappedBodyPos(
                bestBonePos.x + radial.x * limbRadius,
                bestBonePos.y + radial.y * limbRadius,
                bestBonePos.z + radial.z * limbRadius
            );

            // Bangun basis ortonormal tulang dari vektor tulang induk -> anak (mengikuti animasi rig)
            int childBone = 4;
            switch (bestBone) {
            case 3:  childBone = 4;  break; // Spine1 -> UpperTorso
            case 4:  childBone = 5;  break; // UpperTorso -> Neck
            case 5:  childBone = 6;  break; // Neck -> Head
            case 6:  childBone = 5;  break; // Head -> Neck
            case 32: childBone = 33; break; // L_UpperArm -> L_ForeArm
            case 22: childBone = 23; break; // R_UpperArm -> R_ForeArm
            case 33: childBone = 34; break; // L_ForeArm -> L_Hand
            case 23: childBone = 24; break; // R_ForeArm -> R_Hand
            case 41: childBone = 42; break; // L_Thigh -> L_Calf
            case 51: childBone = 52; break; // R_Thigh -> R_Calf
            case 42: childBone = 43; break; // L_Calf -> L_Foot
            case 52: childBone = 53; break; // R_Calf -> R_Foot
            default: childBone = 4;  break;
            }

            RwV3d childPos;
            ped->GetBonePosition(childPos, childBone, true); // true = tulang anak dinamis
            CVector boneAxis(childPos.x - bestBonePos.x, childPos.y - bestBonePos.y, childPos.z - bestBonePos.z);
            if (bestBone == 6) boneAxis = boneAxis * -1.0f;
            if (boneAxis.MagnitudeSqr() < 0.0001f) boneAxis = entity->m_matrix->at;
            FastVecNormalize(boneAxis);

            // Di CMatrix GTA:SA: up = forward ped, right = kanan ped, at = atas (Z) ped
            CVector refVec = entity->m_matrix->up;
            if (std::fabs(boneAxis.x * refVec.x + boneAxis.y * refVec.y + boneAxis.z * refVec.z) > 0.92f) {
                refVec = entity->m_matrix->right;
            }
            CVector boneRight = VecCross(refVec, boneAxis);
            FastVecNormalize(boneRight);
            CVector boneFwd = VecCross(boneAxis, boneRight);
            FastVecNormalize(boneFwd);

            CVector relBone(
                snappedBodyPos.x - bestBonePos.x,
                snappedBodyPos.y - bestBonePos.y,
                snappedBodyPos.z - bestBonePos.z
            );

            leaf.m_vecAttachLocalOffset.x = relBone.x * boneRight.x + relBone.y * boneRight.y + relBone.z * boneRight.z;
            leaf.m_vecAttachLocalOffset.y = relBone.x * boneFwd.x + relBone.y * boneFwd.y + relBone.z * boneFwd.z;
            leaf.m_vecAttachLocalOffset.z = relBone.x * boneAxis.x + relBone.y * boneAxis.y + relBone.z * boneAxis.z;

            leaf.m_vecAttachLocalNormal.x = radial.x * boneRight.x + radial.y * boneRight.y + radial.z * boneRight.z;
            leaf.m_vecAttachLocalNormal.y = radial.x * boneFwd.x + radial.y * boneFwd.y + radial.z * boneFwd.z;
            leaf.m_vecAttachLocalNormal.z = radial.x * boneAxis.x + radial.y * boneAxis.y + radial.z * boneAxis.z;
            FastVecNormalize(leaf.m_vecAttachLocalNormal);

            float fwdDotN = leaf.m_vecForward.x * radial.x + leaf.m_vecForward.y * radial.y + leaf.m_vecForward.z * radial.z;
            CVector tangentFwd = leaf.m_vecForward - (radial * fwdDotN);
            if (tangentFwd.MagnitudeSqr() < 0.0001f) {
                tangentFwd = VecCross(boneAxis, radial);
                if (tangentFwd.MagnitudeSqr() < 0.0001f) tangentFwd = boneRight;
            }
            FastVecNormalize(tangentFwd);

            leaf.m_vecAttachLocalForward.x = tangentFwd.x * boneRight.x + tangentFwd.y * boneRight.y + tangentFwd.z * boneRight.z;
            leaf.m_vecAttachLocalForward.y = tangentFwd.x * boneFwd.x + tangentFwd.y * boneFwd.y + tangentFwd.z * boneFwd.z;
            leaf.m_vecAttachLocalForward.z = tangentFwd.x * boneAxis.x + tangentFwd.y * boneAxis.y + tangentFwd.z * boneAxis.z;
            FastVecNormalize(leaf.m_vecAttachLocalForward);
            leaf.m_nAttachBoneId = bestBone;
        }
        else {
            if (!IsVehicleSafeForAttachment(static_cast<CVehicle*>(entity))) return false;
            CMatrix* mat = entity->m_matrix;
            CVector relWorld = hitPos - mat->pos;

            leaf.m_vecAttachLocalOffset.x = relWorld.x * mat->right.x + relWorld.y * mat->right.y + relWorld.z * mat->right.z;
            leaf.m_vecAttachLocalOffset.y = relWorld.x * mat->up.x + relWorld.y * mat->up.y + relWorld.z * mat->up.z;
            leaf.m_vecAttachLocalOffset.z = relWorld.x * mat->at.x + relWorld.y * mat->at.y + relWorld.z * mat->at.z;

            leaf.m_vecAttachLocalNormal.x = hitNormal.x * mat->right.x + hitNormal.y * mat->right.y + hitNormal.z * mat->right.z;
            leaf.m_vecAttachLocalNormal.y = hitNormal.x * mat->up.x + hitNormal.y * mat->up.y + hitNormal.z * mat->up.z;
            leaf.m_vecAttachLocalNormal.z = hitNormal.x * mat->at.x + hitNormal.y * mat->at.y + hitNormal.z * mat->at.z;
            FastVecNormalize(leaf.m_vecAttachLocalNormal);

            float fwdDotN = leaf.m_vecForward.x * hitNormal.x + leaf.m_vecForward.y * hitNormal.y + leaf.m_vecForward.z * hitNormal.z;
            CVector tangentFwd = leaf.m_vecForward - (hitNormal * fwdDotN);
            if (tangentFwd.MagnitudeSqr() < 0.0001f) {
                CVector refAxis = (std::fabs(hitNormal.z) < 0.9f) ? CVector(0.0f, 0.0f, 1.0f) : CVector(1.0f, 0.0f, 0.0f);
                tangentFwd = VecCross(refAxis, hitNormal);
            }
            FastVecNormalize(tangentFwd);

            leaf.m_vecAttachLocalForward.x = tangentFwd.x * mat->right.x + tangentFwd.y * mat->right.y + tangentFwd.z * mat->right.z;
            leaf.m_vecAttachLocalForward.y = tangentFwd.x * mat->up.x + tangentFwd.y * mat->up.y + tangentFwd.z * mat->up.z;
            leaf.m_vecAttachLocalForward.z = tangentFwd.x * mat->at.x + tangentFwd.y * mat->at.y + tangentFwd.z * mat->at.z;
            FastVecNormalize(leaf.m_vecAttachLocalForward);
        }

        leaf.m_pAttachedEntity = entity;
        leaf.m_bAttachedToVehicle = isVeh;
        leaf.m_bCanopyDrift = false;
        leaf.m_vecVel = CVector(0.0f, 0.0f, 0.0f);
        leaf.m_fLastTriggerTime = currentTime;

        // Durasi menempel: pada kendaraan lebih lama (3.5 - 7.5 detik), pada ped/player sebentar (1.2 - 2.6 detik)
        float rand01 = HashToFloat01(leaf.m_nRngState);
        leaf.m_fAttachRemainingTime = isVeh ? (3.5f + rand01 * 4.0f) : (1.2f + rand01 * 1.4f);

        CLeafSystem::SetLeafState(leafIdx, eLeafState::ATTACHED_ENTITY);
        return true;
    }
}

void CLeafPhysics::DispatchEventDrivenActivations(float currentTime, const CVector& activeWindVec) {
    // 1. Explosion events -> query only spatial cells overlapped by explosion radius
    for (int e = 0; e < CLeafSystem::nExplosionCount; ++e) {
        const ActiveExplosionWave& exp = CLeafSystem::aExplosions[e];
        int minCx = WorldToCellCoord(exp.pos.x - exp.radius);
        int maxCx = WorldToCellCoord(exp.pos.x + exp.radius);
        int minCy = WorldToCellCoord(exp.pos.y - exp.radius);
        int maxCy = WorldToCellCoord(exp.pos.y + exp.radius);

        for (int cy = minCy; cy <= maxCy; ++cy) {
            for (int cx = minCx; cx <= maxCx; ++cx) {
                int bucket = GetSpatialBucketIndex(cx, cy);
                if (bucket < 0 || bucket >= SPATIAL_GRID_CELLS) continue;
                int leafIdx = CLeafSystem::aSpatialCellHeads[bucket];
                int safetySteps = 0;
                while (leafIdx >= 0 && leafIdx < MAX_LEAVES_LIMIT && safetySteps++ < MAX_LEAVES_LIMIT) {
                    CLeaf& leaf = CLeafSystem::aLeaves[leafIdx];
                    int nextIdx = (leaf.m_nNextInCell != leafIdx) ? leaf.m_nNextInCell : -1;
                    if (leafIdx >= CLeafSystem::nEffectiveQuota) {
                        leafIdx = nextIdx;
                        continue;
                    }
                    if (leaf.m_nState == eLeafState::DORMANT_GROUND) {
                        float dx = leaf.m_vecPos.x - exp.pos.x;
                        float dy = leaf.m_vecPos.y - exp.pos.y;
                        float dz = leaf.m_vecPos.z - exp.pos.z;
                        float distSq = dx * dx + dy * dy + dz * dz;
                        if (distSq < exp.radSq && distSq > 0.001f) {
                            float invDist = FastInvSqrt(distSq);
                            float dist = distSq * invDist;
                            float falloff = 1.0f - (dist / exp.radius);
                            float invMass = leaf.m_Phys.invMass;
                            float radialImpulse = exp.power * falloff * invMass;

                            leaf.m_vecVel.x = dx * invDist * radialImpulse;
                            leaf.m_vecVel.y = dy * invDist * radialImpulse;
                            leaf.m_vecVel.z = exp.upLift * (0.45f + 0.75f * falloff) * invMass * (0.85f + HashToFloat01(leaf.m_nRngState) * 0.40f);
                            leaf.m_vecPos.z = leaf.m_fGroundZ + 0.12f;
                            leaf.m_bCanopyDrift = false;
                            leaf.m_fLastTriggerTime = currentTime;
                            CLeafSystem::SetLeafState(leafIdx, eLeafState::AIRBORNE);
                        }
                    }
                    leafIdx = nextIdx;
                }
            }
        }
    }

    // 2. Moving Ped events -> query only cells within ped trigger radius
    for (int p = 0; p < CLeafSystem::nActivePedCount; ++p) {
        const LeafTriggerSource& pedSrc = CLeafSystem::aActivePeds[p];
        float pRadSq = pedSrc.radius * pedSrc.radius;
        int minCx = WorldToCellCoord(pedSrc.pos.x - pedSrc.radius);
        int maxCx = WorldToCellCoord(pedSrc.pos.x + pedSrc.radius);
        int minCy = WorldToCellCoord(pedSrc.pos.y - pedSrc.radius);
        int maxCy = WorldToCellCoord(pedSrc.pos.y + pedSrc.radius);

        for (int cy = minCy; cy <= maxCy; ++cy) {
            for (int cx = minCx; cx <= maxCx; ++cx) {
                int bucket = GetSpatialBucketIndex(cx, cy);
                if (bucket < 0 || bucket >= SPATIAL_GRID_CELLS) continue;
                int leafIdx = CLeafSystem::aSpatialCellHeads[bucket];
                int safetySteps = 0;
                while (leafIdx >= 0 && leafIdx < MAX_LEAVES_LIMIT && safetySteps++ < MAX_LEAVES_LIMIT) {
                    CLeaf& leaf = CLeafSystem::aLeaves[leafIdx];
                    int nextIdx = (leaf.m_nNextInCell != leafIdx) ? leaf.m_nNextInCell : -1;
                    if (leafIdx >= CLeafSystem::nEffectiveQuota) {
                        leafIdx = nextIdx;
                        continue;
                    }
                    if (leaf.m_nState == eLeafState::DORMANT_GROUND && (currentTime - leaf.m_fLastTriggerTime) >= 0.65f) {
                        float dx = leaf.m_vecPos.x - pedSrc.pos.x;
                        float dy = leaf.m_vecPos.y - pedSrc.pos.y;
                        float dz = leaf.m_vecPos.z - pedSrc.pos.z;
                        float distPedSq = dx * dx + dy * dy + dz * dz;
                        if (distPedSq < pRadSq) {
                            leaf.m_fLastTriggerTime = currentTime;
                            if (HashToFloat01(leaf.m_nRngState) <= pedSrc.chance) {
                                float invDist = (distPedSq > 1e-6f) ? FastInvSqrt(distPedSq) : 0.0f;
                                float dist = distPedSq * invDist;
                                float t = 1.0f - (dist / pedSrc.radius);
                                float invMass = leaf.m_Phys.invMass;

                                float pedZComp = dz * 0.25f + CLeafSystem::fUpForce * 0.45f;
                                float diffPedSq = dx * dx + dy * dy + pedZComp * pedZComp;
                                float invDiffPed = (diffPedSq > 1e-6f) ? FastInvSqrt(diffPedSq) : 0.0f;
                                CVector diffPed(dx * invDiffPed, dy * invDiffPed, pedZComp * invDiffPed);

                                float speedFactor = ClampFloat(pedSrc.speed * 0.35f, 0.40f, 1.15f);
                                float launchPower = pedSrc.force * (0.35f + 0.65f * t) * speedFactor * 0.095f * invMass;
                                CVector targetVel = diffPed * launchPower;
                                targetVel.z = CLeafSystem::fUpForce * (1.35f + HashToFloat01(leaf.m_nRngState) * 1.00f) * speedFactor * invMass;
                                BeginPhysicsEaseIn(leaf, targetVel, 0.18f);
                                leaf.m_vecPos.z = leaf.m_fGroundZ + 0.04f;
                                leaf.m_bCanopyDrift = false;
                                CLeafSystem::SetLeafState(leafIdx, eLeafState::AIRBORNE);
                            }
                        }
                    }
                    leafIdx = nextIdx;
                }
            }
        }
    }

    // 3. Moving Vehicle / Rotor events -> query only cells within vehicle radius
    for (int v = 0; v < CLeafSystem::nActiveVehCount; ++v) {
        const LeafTriggerSource& vehSrc = CLeafSystem::aActiveVehs[v];
        float vRadSq = vehSrc.radius * vehSrc.radius;
        int minCx = WorldToCellCoord(vehSrc.pos.x - vehSrc.radius);
        int maxCx = WorldToCellCoord(vehSrc.pos.x + vehSrc.radius);
        int minCy = WorldToCellCoord(vehSrc.pos.y - vehSrc.radius);
        int maxCy = WorldToCellCoord(vehSrc.pos.y + vehSrc.radius);

        for (int cy = minCy; cy <= maxCy; ++cy) {
            for (int cx = minCx; cx <= maxCx; ++cx) {
                int bucket = GetSpatialBucketIndex(cx, cy);
                if (bucket < 0 || bucket >= SPATIAL_GRID_CELLS) continue;
                int leafIdx = CLeafSystem::aSpatialCellHeads[bucket];
                int safetySteps = 0;
                while (leafIdx >= 0 && leafIdx < MAX_LEAVES_LIMIT && safetySteps++ < MAX_LEAVES_LIMIT) {
                    CLeaf& leaf = CLeafSystem::aLeaves[leafIdx];
                    int nextIdx = (leaf.m_nNextInCell != leafIdx) ? leaf.m_nNextInCell : -1;
                    if (leafIdx >= CLeafSystem::nEffectiveQuota) {
                        leafIdx = nextIdx;
                        continue;
                    }
                    if (leaf.m_nState == eLeafState::DORMANT_GROUND && (currentTime - leaf.m_fLastTriggerTime) >= 0.65f) {
                        float dx = leaf.m_vecPos.x - vehSrc.pos.x;
                        float dy = leaf.m_vecPos.y - vehSrc.pos.y;
                        float dz = leaf.m_vecPos.z - vehSrc.pos.z;
                        float invMass = leaf.m_Phys.invMass;

                        if (vehSrc.isAircraftRotor) {
                            if (dz <= 2.0f && dz >= -26.0f) {
                                float horizSq = dx * dx + dy * dy;
                                if (horizSq < vRadSq && horizSq > 0.01f) {
                                    leaf.m_fLastTriggerTime = currentTime;
                                    float invDist = FastInvSqrt(horizSq);
                                    float dist = horizSq * invDist;
                                    float t = 1.0f - (dist / vehSrc.radius);
                                    float heightAtten = 1.0f - (std::fabs(dz) / 26.0f);

                                    float rx = dx * invDist;
                                    float ry = dy * invDist;
                                    float tx = -ry;
                                    float ty = rx;

                                    float blast = vehSrc.force * (0.35f + 0.65f * t) * heightAtten * 0.14f * invMass;
                                    CVector targetVel(
                                        (rx * 0.78f + tx * 0.45f) * blast,
                                        (ry * 0.78f + ty * 0.45f) * blast,
                                        CLeafSystem::fUpForce * (1.8f + HashToFloat01(leaf.m_nRngState) * 1.6f) * (0.4f + 0.6f * t) * heightAtten * invMass
                                    );
                                    BeginPhysicsEaseIn(leaf, targetVel, 0.22f);
                                    leaf.m_vecPos.z = leaf.m_fGroundZ + 0.05f;
                                    leaf.m_bCanopyDrift = false;
                                    CLeafSystem::SetLeafState(leafIdx, eLeafState::AIRBORNE);
                                }
                            }
                        }
                        else {
                            float distVehSq = dx * dx + dy * dy + dz * dz;
                            if (distVehSq < vRadSq) {
                                leaf.m_fLastTriggerTime = currentTime;
                                if (HashToFloat01(leaf.m_nRngState) <= vehSrc.chance) {
                                    float invDist = (distVehSq > 1e-6f) ? FastInvSqrt(distVehSq) : 0.0f;
                                    float dist = distVehSq * invDist;
                                    float t = 1.0f - (dist / vehSrc.radius);

                                    float vehZComp = dz * 0.25f + CLeafSystem::fUpForce * (0.45f + HashToFloat01(leaf.m_nRngState) * 0.30f);
                                    float diffVehSq = dx * dx + dy * dy + vehZComp * vehZComp;
                                    float invDiffVeh = (diffVehSq > 1e-6f) ? FastInvSqrt(diffVehSq) : 0.0f;
                                    CVector diffVeh(dx * invDiffVeh, dy * invDiffVeh, vehZComp * invDiffVeh);

                                    CVector pushDir = diffVeh + (vehSrc.moveDir * 5.0f);
                                    FastVecNormalize(pushDir);

                                    float speedScale = ClampFloat(vehSrc.speed * 0.06f, 0.50f, 1.50f);
                                    float launchPower = vehSrc.force * (0.4f + 0.6f * t) * speedScale * 0.12f * invMass;
                                    CVector targetVel = pushDir * launchPower;
                                    targetVel.z = CLeafSystem::fUpForce * (2.10f + HashToFloat01(leaf.m_nRngState) * 1.50f) * speedScale * invMass;
                                    BeginPhysicsEaseIn(leaf, targetVel, 0.15f);
                                    leaf.m_vecPos.z = leaf.m_fGroundZ + 0.04f;
                                    leaf.m_bCanopyDrift = false;
                                    CLeafSystem::SetLeafState(leafIdx, eLeafState::AIRBORNE);
                                }
                            }
                        }
                    }
                    leafIdx = nextIdx;
                }
            }
        }
    }

    // 4. Staggered ambient wind & insect takeoff over dormant list (1/4th slice per frame)
    if (CLeafSystem::nDormantCount > 0) {
        int slice = static_cast<int>(CLeafSystem::nFrameCounter & 3u);
        for (int i = CLeafSystem::nDormantCount - 1 - slice; i >= 0; i -= 4) {
            int leafIdx = CLeafSystem::aDormantList[i];
            CLeaf& leaf = CLeafSystem::aLeaves[leafIdx];
            if ((currentTime - leaf.m_fLastTriggerTime) < 0.65f) continue;

            if (leaf.m_eType == eDebrisType::INSECT && !leaf.m_bOverWater && HashToFloat01(leaf.m_nRngState) < 0.28f) {
                float ang = HashToFloat01(leaf.m_nRngState) * 6.283185f;
                CVector targetVel(FastCos(ang) * 1.65f, FastSin(ang) * 1.65f, 0.45f + HashToFloat01(leaf.m_nRngState) * 0.60f);
                BeginPhysicsEaseIn(leaf, targetVel, 0.20f);
                leaf.m_vecPos.z = leaf.m_fGroundZ + 0.08f;
                leaf.m_fLastTriggerTime = currentTime;
                CLeafSystem::SetLeafState(leafIdx, eLeafState::AIRBORNE);
            }
            else if (!leaf.m_bOverWater && CWindSystem::fWindThreshold < 0.98f && leaf.m_Phys.mass <= 1.35f) {
                float windSample = CWindSystem::SampleSpatialGust(leaf.m_vecPos.x, leaf.m_vecPos.y);
                if (windSample > CWindSystem::fWindThreshold) {
                    float intensity = (windSample - CWindSystem::fWindThreshold) / (1.0f - CWindSystem::fWindThreshold);
                    float liftFactor = (0.18f + intensity * 0.20f) * leaf.m_Phys.invMass;
                    CVector targetVel(
                        activeWindVec.x * liftFactor * (0.75f + HashToFloat01(leaf.m_nRngState) * 0.50f),
                        activeWindVec.y * liftFactor * (0.75f + HashToFloat01(leaf.m_nRngState) * 0.50f),
                        activeWindVec.z * (0.06f + intensity * 0.08f) * (0.75f + HashToFloat01(leaf.m_nRngState) * 0.40f) * leaf.m_Phys.invMass
                    );
                    BeginPhysicsEaseIn(leaf, targetVel, 0.28f);
                    leaf.m_vecPos.z = leaf.m_fGroundZ + 0.04f;
                    leaf.m_bCanopyDrift = false;
                    leaf.m_fLastTriggerTime = currentTime;
                    CLeafSystem::SetLeafState(leafIdx, eLeafState::AIRBORNE);
                }
            }
        }
    }
}

void CLeafPhysics::UpdateAirborne(CLeaf& leaf, float dt, float currentTime, int index, unsigned int frameCount, const CVector& activeWindVec, float canopyDriftScale, float distToPlayerSq, bool allowRaycast) {
    // Salurkan dorongan aktivasi secara bertahap dengan kurva ease-in kuadratik (t^2)
    if (leaf.m_fActivationEaseDuration > 0.0f && leaf.m_fActivationEaseTimer < leaf.m_fActivationEaseDuration) {
        float prevT = ClampFloat(leaf.m_fActivationEaseTimer / leaf.m_fActivationEaseDuration, 0.0f, 1.0f);
        leaf.m_fActivationEaseTimer += dt;
        float currT = ClampFloat(leaf.m_fActivationEaseTimer / leaf.m_fActivationEaseDuration, 0.0f, 1.0f);

        float deltaCurve = (currT * currT) - (prevT * prevT);
        leaf.m_vecVel += leaf.m_vecActivationImpulse * deltaCurve;

        if (currT >= 1.0f) {
            leaf.m_fActivationEaseDuration = 0.0f;
        }
    }

    float scale = leaf.GetScale();
    float massFactor = leaf.m_Phys.mass;
    float invMassFactor = leaf.m_Phys.invMass;

    // Explosion shockwave & strong vertical lift for airborne debris
    for (int e = 0; e < CLeafSystem::nExplosionCount; ++e) {
        const ActiveExplosionWave& exp = CLeafSystem::aExplosions[e];
        float dx = leaf.m_vecPos.x - exp.pos.x;
        float dy = leaf.m_vecPos.y - exp.pos.y;
        float dz = leaf.m_vecPos.z - exp.pos.z;
        float distSq = dx * dx + dy * dy + dz * dz;
        if (distSq < exp.radSq && distSq > 0.001f) {
            float invDist = FastInvSqrt(distSq);
            float dist = distSq * invDist;
            float falloff = 1.0f - (dist / exp.radius);
            float dtBoost = ClampFloat(dt * 24.0f, 0.0f, 1.25f);
            float radialImpulse = exp.power * falloff * invMassFactor * dtBoost;

            leaf.m_vecVel.x += dx * invDist * radialImpulse;
            leaf.m_vecVel.y += dy * invDist * radialImpulse;
            leaf.m_vecVel.z += exp.upLift * (0.5f + 0.7f * falloff) * invMassFactor * dtBoost;
            leaf.m_fSleepTimer = 0.0f;
        }
    }

    for (int v = 0; v < CLeafSystem::nActiveVehCount; ++v) {
        const LeafTriggerSource& vehSrc = CLeafSystem::aActiveVehs[v];
        if (!vehSrc.isAircraftRotor) continue;

        float dx = leaf.m_vecPos.x - vehSrc.pos.x;
        float dy = leaf.m_vecPos.y - vehSrc.pos.y;
        float dz = leaf.m_vecPos.z - vehSrc.pos.z;
        if (dz > 2.5f || dz < -26.0f) continue;

        float horizSq = dx * dx + dy * dy;
        float rSq = vehSrc.radius * vehSrc.radius;
        if (horizSq < rSq && horizSq > 0.01f) {
            float invDist = FastInvSqrt(horizSq);
            float dist = horizSq * invDist;
            float t = 1.0f - (dist / vehSrc.radius);
            float heightAtten = 1.0f - (std::fabs(dz) / 26.0f);
            float rx = dx * invDist;
            float ry = dy * invDist;
            float blast = vehSrc.force * t * heightAtten * invMassFactor * dt * 0.45f;

            leaf.m_vecVel.x += (rx - ry * 0.55f) * blast;
            leaf.m_vecVel.y += (ry + rx * 0.55f) * blast;
            leaf.m_vecVel.z += (t - 0.35f) * blast * 0.4f;
            leaf.m_fSleepTimer = 0.0f;
        }
    }

    if (leaf.m_eType == eDebrisType::TUMBLEWEED) {
        bool impacted = false;
        for (int v = 0; v < CLeafSystem::nActiveVehCount; ++v) {
            const LeafTriggerSource& vehSrc = CLeafSystem::aActiveVehs[v];
            if (vehSrc.isAircraftRotor) continue;
            CVector diffV = leaf.m_vecPos - vehSrc.pos;
            float rad = vehSrc.radius * 0.75f;
            float diffVSq = diffV.MagnitudeSqr();
            if (diffVSq < rad * rad && diffVSq > 1e-6f) {
                diffV *= FastInvSqrt(diffVSq);
                float hitSpeed = ClampFloat(vehSrc.speed * 0.28f, 3.5f, 16.0f);
                leaf.m_vecVel = (diffV + vehSrc.moveDir * 3.0f) * hitSpeed;
                leaf.m_vecVel.z = 2.5f + HashToFloat01(leaf.m_nRngState) * 3.0f;
                impacted = true;
                break;
            }
        }

        if (!impacted) {
            for (int p = 0; p < CLeafSystem::nActivePedCount; ++p) {
                const LeafTriggerSource& pedSrc = CLeafSystem::aActivePeds[p];
                CVector diffP = leaf.m_vecPos - pedSrc.pos;
                float rad = pedSrc.radius * 0.65f;
                float diffPSq = diffP.MagnitudeSqr();
                if (diffPSq < rad * rad && diffPSq > 1e-6f) {
                    diffP *= FastInvSqrt(diffPSq);
                    leaf.m_vecVel = diffP * ClampFloat(pedSrc.speed * 1.4f, 2.2f, 7.5f);
                    leaf.m_vecVel.z = 1.4f + HashToFloat01(leaf.m_nRngState) * 1.8f;
                    break;
                }
            }
        }

        CVector prevTumblePos = leaf.m_vecPos;
        float prevGroundZ = leaf.m_fGroundZ;
        float radiusOffset = scale * 0.7f;
        bool wasTouchingGround = (prevTumblePos.z <= prevGroundZ + radiusOffset + 0.005f);

        float targetVx = activeWindVec.x * 0.16f;
        float targetVy = activeWindVec.y * 0.16f;
        float blendT = ExpDecayAlpha(1.35f, dt);
        leaf.m_vecVel.x += (targetVx - leaf.m_vecVel.x) * blendT;
        leaf.m_vecVel.y += (targetVy - leaf.m_vecVel.y) * blendT;

        leaf.m_vecVel.z -= CLeafSystem::fGravity * dt;

        CVector nextPos = leaf.m_vecPos + leaf.m_vecVel * dt;

        CVector moveDelta = nextPos - prevTumblePos;
        float moveSq = moveDelta.MagnitudeSqr();
        if (moveSq > 0.00001f) {
            float invMove = FastInvSqrt(moveSq);
            CVector moveDir = moveDelta * invMove;
            CVector rayEnd = nextPos + moveDir * radiusOffset;

            CColPoint wallCol;
            CEntity* hitEnt = nullptr;
            if (CWorld::ProcessLineOfSight(prevTumblePos, rayEnd, wallCol, hitEnt, true, false, false, true, false, false, false, false)) {
                if (wallCol.m_vecNormal.z < kSlope45CosThreshold) {
                    nextPos = wallCol.m_vecPoint + wallCol.m_vecNormal * radiusOffset;
                    BounceOffSteepSurface(leaf.m_vecVel, wallCol.m_vecNormal, 0.50f, 1.15f);
                    leaf.m_vecVel.z += 0.55f + HashToFloat01(leaf.m_nRngState) * 0.65f;
                    float jitter = (HashToFloat01(leaf.m_nRngState) - 0.5f) * 1.2f;
                    leaf.m_vecVel.x += -wallCol.m_vecNormal.y * jitter;
                    leaf.m_vecVel.y += wallCol.m_vecNormal.x * jitter;
                }
            }
        }

        CVector gNorm = leaf.GetGroundNormal();
        if (gNorm.z >= kSlope45CosThreshold && gNorm.z > 0.1f) {
            float stepDx = nextPos.x - prevTumblePos.x;
            float stepDy = nextPos.y - prevTumblePos.y;
            float slopeDz = -(gNorm.x * stepDx + gNorm.y * stepDy) / gNorm.z;
            leaf.m_fGroundZ += slopeDz;
            if (wasTouchingGround && slopeDz > 0.0f) {
                nextPos.z += slopeDz;
            }
        }

        leaf.m_vecPos = nextPos;

        float minSampleDistSq = (distToPlayerSq < 900.0f) ? 0.015f : 0.16f;
        float tumbleMoveFromSampleSq = (leaf.m_vecPos.x - leaf.m_fLastSampleX) * (leaf.m_vecPos.x - leaf.m_fLastSampleX) +
            (leaf.m_vecPos.y - leaf.m_fLastSampleY) * (leaf.m_vecPos.y - leaf.m_fLastSampleY);

        if (tumbleMoveFromSampleSq > minSampleDistSq || (currentTime - leaf.m_fLastSampleTime) > 0.15f) {
            GroundSampleResult ground;
            float probeRefZ = (leaf.m_vecPos.z > leaf.m_fGroundZ) ? leaf.m_vecPos.z : leaf.m_fGroundZ;
            if (CSurfaceScanner::SampleGround(leaf.m_vecPos.x, leaf.m_vecPos.y, probeRefZ, 2.75f, 50.0f, ground, true, false)) {
                float newGroundZ = ground.fGroundZ + kGroundZPadding;
                if ((newGroundZ - leaf.m_fGroundZ) > 1.35f && leaf.m_vecPos.z < newGroundZ) {
                    leaf.m_vecPos.x = prevTumblePos.x;
                    leaf.m_vecPos.y = prevTumblePos.y;
                    leaf.m_vecVel.x = -leaf.m_vecVel.x * 0.45f;
                    leaf.m_vecVel.y = -leaf.m_vecVel.y * 0.45f;
                    leaf.m_vecVel.z += 0.65f;
                }
                else {
                    leaf.m_fGroundZ = newGroundZ;
                    leaf.m_nShade = static_cast<unsigned char>(ground.fShade01 * 255.0f);
                    leaf.SetGroundNormal(ground.vecNormal);
                    leaf.m_bOverWater = (ground.fGroundZ <= 0.05f);
                    leaf.m_fLastSampleX = leaf.m_vecPos.x;
                    leaf.m_fLastSampleY = leaf.m_vecPos.y;
                    leaf.m_fLastSampleTime = currentTime;
                }
            }
        }

        if (leaf.m_vecPos.z <= leaf.m_fGroundZ + radiusOffset) {
            leaf.m_vecPos.z = leaf.m_fGroundZ + radiusOffset;
            gNorm = leaf.GetGroundNormal();
            if (gNorm.z < kSlope45CosThreshold) {
                BounceOffSteepSurface(leaf.m_vecVel, gNorm, 0.45f, 1.10f);
                leaf.m_vecPos += gNorm * 0.04f;
            }
            else if (leaf.m_vecVel.z < -2.0f) {
                leaf.m_vecVel.z = -leaf.m_vecVel.z * 0.42f;
            }
            else {
                leaf.m_vecVel.z = 0.45f + HashToFloat01(leaf.m_nRngState) * 0.90f;
            }
        }

        if (distToPlayerSq < 1600.0f) {
            CVector rollAxis = VecCross(CVector(0.0f, 0.0f, 1.0f), leaf.m_vecVel);
            float rollSq = rollAxis.MagnitudeSqr();
            if (rollSq > 0.001f) {
                float invRoll = FastInvSqrt(rollSq);
                rollAxis.x *= invRoll;
                rollAxis.y *= invRoll;
                rollAxis.z *= invRoll;
                float velSq = leaf.m_vecVel.MagnitudeSqr();
                float speedMag = (velSq > 1e-6f) ? (velSq * FastInvSqrt(velSq)) : 0.0f;
                float rollAngle = ClampFloat((speedMag / (radiusOffset + 0.05f)) * dt, -0.6f, 0.6f);

                float c = FastCos(rollAngle);
                float s = FastSin(rollAngle);
                float oneMinusC = 1.0f - c;
                auto rotateAroundAxis = [&](const CVector& v) -> CVector {
                    CVector kCrossV = VecCross(rollAxis, v);
                    float kDotV = rollAxis.x * v.x + rollAxis.y * v.y + rollAxis.z * v.z;
                    return CVector(
                        v.x * c + kCrossV.x * s + rollAxis.x * kDotV * oneMinusC,
                        v.y * c + kCrossV.y * s + rollAxis.y * kDotV * oneMinusC,
                        v.z * c + kCrossV.z * s + rollAxis.z * kDotV * oneMinusC
                    );
                };

                leaf.m_vecUp = rotateAroundAxis(leaf.m_vecUp);
                FastVecNormalize(leaf.m_vecUp);
                leaf.m_vecForward = rotateAroundAxis(leaf.m_vecForward);

                CVector orthoRight = VecCross(leaf.m_vecForward, leaf.m_vecUp);
                if (orthoRight.MagnitudeSqr() < 0.0001f) {
                    CVector refAxis = (std::fabs(leaf.m_vecUp.z) < 0.9f) ? CVector(0.0f, 0.0f, 1.0f) : CVector(1.0f, 0.0f, 0.0f);
                    orthoRight = VecCross(refAxis, leaf.m_vecUp);
                }
                FastVecNormalize(orthoRight);
                leaf.m_vecForward = VecCross(leaf.m_vecUp, orthoRight);
                FastVecNormalize(leaf.m_vecForward);
            }
        }
        return;
    }
    else if (leaf.m_eType == eDebrisType::POLLEN_DUST) {
        float targetVx = activeWindVec.x * 0.065f + FastSin(currentTime * 1.9f + index) * 0.85f;
        float targetVy = activeWindVec.y * 0.065f + FastSin(currentTime * 1.6f + index * 1.3f) * 0.85f;
        float blendT = ExpDecayAlpha(2.2f, dt);
        leaf.m_vecVel.x += (targetVx - leaf.m_vecVel.x) * blendT;
        leaf.m_vecVel.y += (targetVy - leaf.m_vecVel.y) * blendT;

        float desiredHeight = leaf.m_fGroundZ + 0.22f + 0.16f * FastSin(currentTime * 1.4f + index * 0.7f);
        float heightError = desiredHeight - leaf.m_vecPos.z;
        leaf.m_vecVel.z = ClampFloat(heightError * 1.8f, -0.45f, 0.45f);
        leaf.m_vecPos += leaf.m_vecVel * dt;

        if (leaf.m_vecPos.z < leaf.m_fGroundZ + 0.05f) leaf.m_vecPos.z = leaf.m_fGroundZ + 0.05f;
        else if (leaf.m_vecPos.z > leaf.m_fGroundZ + 0.95f) leaf.m_vecPos.z = leaf.m_fGroundZ + 0.95f;
    }
    else if (leaf.m_eType == eDebrisType::INSECT) {
        float freqMult = leaf.m_Phys.freqMult;
        float ampMult = leaf.m_Phys.ampMult;
        float flapSpeed = leaf.m_Phys.flapSpeed;
        float baseHoverZ = leaf.m_Phys.baseHoverZ;

        if (distToPlayerSq > 400.0f) {
            float phase = currentTime * 2.5f * freqMult + static_cast<float>(index);
            leaf.m_vecVel.x = FastSin(phase) * 1.4f * ampMult + activeWindVec.x * 0.02f;
            leaf.m_vecVel.y = FastCos(phase) * 1.4f * ampMult + activeWindVec.y * 0.02f;
            leaf.m_vecVel.z = 0.0f;
            leaf.m_vecPos.x += leaf.m_vecVel.x * dt;
            leaf.m_vecPos.y += leaf.m_vecVel.y * dt;
            float safeFloorZ = (leaf.m_bOverWater || leaf.m_fGroundZ <= 0.08f) ? 0.55f : leaf.m_fGroundZ;
            leaf.m_vecPos.z = safeFloorZ + baseHoverZ;
            return;
        }

        float phase = currentTime * 3.8f * freqMult + static_cast<float>(index) * 1.7f;
        float dartX = (FastSin(phase) * 2.4f + FastCos(phase * 2.3f) * 1.1f) * ampMult + activeWindVec.x * 0.025f;
        float dartY = (FastCos(phase * 0.9f) * 2.4f + FastSin(phase * 2.1f) * 1.1f) * ampMult + activeWindVec.y * 0.025f;

        if (leaf.m_bOverWater || leaf.m_fGroundZ <= 0.08f) {
            dartX = -leaf.m_vecVel.x * 1.4f + FastSin(phase) * 1.5f;
            dartY = -leaf.m_vecVel.y * 1.4f + FastCos(phase) * 1.5f;
        }

        float blendT = ExpDecayAlpha(3.5f, dt);
        leaf.m_vecVel.x += (dartX - leaf.m_vecVel.x) * blendT;
        leaf.m_vecVel.y += (dartY - leaf.m_vecVel.y) * blendT;

        float safeFloorZ = (leaf.m_bOverWater || leaf.m_fGroundZ <= 0.08f) ? 0.55f : leaf.m_fGroundZ;
        float preferredZ = safeFloorZ + baseHoverZ + 0.50f * FastSin(currentTime * 2.2f * freqMult + index * 0.8f);
        float zErr = preferredZ - leaf.m_vecPos.z;
        leaf.m_vecVel.z = ClampFloat(zErr * 2.8f, -1.2f, 1.4f);

        leaf.m_vecPos += leaf.m_vecVel * dt;

        if (leaf.m_vecPos.z < 0.45f) {
            leaf.m_vecPos.z = 0.45f;
            if (leaf.m_vecVel.z < 0.0f) leaf.m_vecVel.z = 0.5f;
        }
        if (leaf.m_vecPos.z < leaf.m_fGroundZ + 0.12f) {
            leaf.m_vecPos.z = leaf.m_fGroundZ + 0.12f;
        }

        float horizSpdSq = leaf.m_vecVel.x * leaf.m_vecVel.x + leaf.m_vecVel.y * leaf.m_vecVel.y;
        if (horizSpdSq > 0.02f) {
            float invH = FastInvSqrt(horizSpdSq);
            leaf.m_vecForward = CVector(leaf.m_vecVel.x * invH, leaf.m_vecVel.y * invH, 0.0f);
            float wingFlutter = FastSin(currentTime * flapSpeed + index) * 0.25f;
            leaf.m_vecUp = CVector(-leaf.m_vecForward.y * wingFlutter, leaf.m_vecForward.x * wingFlutter, 1.0f);
            FastVecNormalize(leaf.m_vecUp);
        }

        if (!leaf.m_bOverWater && leaf.m_fGroundZ > 0.15f && leaf.m_vecPos.z <= leaf.m_fGroundZ + 0.45f && RandomEventRate(0.24f, dt, leaf.m_nRngState)) {
            leaf.m_vecPos.z = leaf.m_fGroundZ;
            leaf.m_vecVel = CVector(0.0f, 0.0f, 0.0f);
            CLeafSystem::SetLeafState(index, eLeafState::DORMANT_GROUND);
            return;
        }
    }
    else {
        CVector prevDebrisPos = leaf.m_vecPos;
        float waterZ = 0.0f;
        bool hasWater = QueryWaterHeightLocal(leaf.m_vecPos.x, leaf.m_vecPos.y, leaf.m_vecPos.z, waterZ);
        bool isSubmerged = hasWater && (leaf.m_vecPos.z < waterZ);

        if (leaf.m_bCanopyDrift && !isSubmerged && leaf.m_vecPos.z > leaf.m_fGroundZ + 0.15f) {
            leaf.m_vecVel.x += activeWindVec.x * canopyDriftScale * dt;
            leaf.m_vecVel.y += activeWindVec.y * canopyDriftScale * dt;
        }

        float effectiveGravity = CLeafSystem::fGravity * massFactor;
        if (isSubmerged) {
            effectiveGravity *= 0.24f;
            leaf.m_vecVel.z *= ExpDecayFactor(4.5f, dt);
            leaf.m_vecVel.x += (activeWindVec.x * 0.015f + FastSin(currentTime * 1.4f + index) * 0.35f) * dt;
            leaf.m_vecVel.y += (activeWindVec.y * 0.015f + FastCos(currentTime * 1.3f + index * 1.2f) * 0.35f) * dt;
        }
        else if (leaf.m_vecVel.z < 0.0f) {
            effectiveGravity *= leaf.m_Phys.gravityFallMult;
            leaf.m_vecVel.z *= ExpDecayFactor(leaf.m_Phys.dragMult, dt);
        }
        else {
            effectiveGravity *= leaf.m_Phys.gravityRiseMult;
        }

        float horizDamp = ExpDecayFactor(isSubmerged ? 2.80f : 1.15f, dt);
        leaf.m_vecVel.z -= effectiveGravity * dt;
        leaf.m_vecVel.x *= horizDamp;
        leaf.m_vecVel.y *= horizDamp;
        leaf.m_vecPos += leaf.m_vecVel * dt;

        bool enteredFromSurface = (prevDebrisPos.z >= waterZ - 0.08f) && (leaf.m_vecPos.z <= waterZ + 0.03f);
        if (hasWater && leaf.m_Phys.canFloatOnWater && enteredFromSurface) {
            leaf.m_bOverWater = true;
            leaf.m_bCanopyDrift = false;
            leaf.m_vecPos.z = waterZ + 0.03f;
            leaf.m_vecUp = CVector(0.0f, 0.0f, 1.0f);
            leaf.m_vecVel.z = 0.0f;
            CLeafSystem::SetLeafState(index, eLeafState::WATER_DRIFT);
            return;
        }

        // 1. Cek penempelan menggunakan cache entitas terdekat (O(1) terhadap ukuran pool)
        if (!isSubmerged &&
            distToPlayerSq < 225.0f &&
            (CLeafSystem::bAttachToVehicles || CLeafSystem::bAttachToPeds) &&
            CLeafSystem::nAttachedCount < 56 &&
            leaf.m_eType != eDebrisType::INSECT &&
            leaf.m_eType != eDebrisType::TUMBLEWEED &&
            leaf.m_eType != eDebrisType::POLLEN_DUST &&
            leaf.m_fSleepTimer >= 0.0f) {
            float wetness = ClampFloat((CWeather::Rain > CWeather::WetRoads ? CWeather::Rain : CWeather::WetRoads), 0.0f, 1.0f);
            float weatherChanceBonus = wetness * 0.45f;

            // Cek maksimal 2 kendaraan terdekat dari cache frame
            if (CLeafSystem::bAttachToVehicles && CLeafSystem::nAttachVehCacheCount > 0) {
                CVehicle* nearestVehs[2] = { nullptr, nullptr };
                float nearestDistSq[2] = { 28.0f, 28.0f };

                for (int v = 0; v < CLeafSystem::nAttachVehCacheCount; ++v) {
                    CVehicle* veh = CLeafSystem::aAttachVehCache[v];
                    if (!IsVehicleSafeForAttachment(veh)) continue;

                    CVector relBroad = leaf.m_vecPos - veh->m_matrix->pos;
                    if (std::fabs(relBroad.x) > 3.6f || std::fabs(relBroad.y) > 3.6f || std::fabs(relBroad.z) > 2.2f) continue;

                    float dSq = relBroad.MagnitudeSqr();
                    if (dSq < nearestDistSq[0]) {
                        nearestDistSq[1] = nearestDistSq[0];
                        nearestVehs[1] = nearestVehs[0];
                        nearestDistSq[0] = dSq;
                        nearestVehs[0] = veh;
                    }
                    else if (dSq < nearestDistSq[1]) {
                        nearestDistSq[1] = dSq;
                        nearestVehs[1] = veh;
                    }
                }

                for (int k = 0; k < 2; ++k) {
                    CVehicle* veh = nearestVehs[k];
                    if (!veh) continue;

                    CVector rel = leaf.m_vecPos - veh->m_matrix->pos;
                    CMatrix* m = veh->m_matrix;
                    float lx = rel.x * m->right.x + rel.y * m->right.y + rel.z * m->right.z;
                    float ly = rel.x * m->up.x + rel.y * m->up.y + rel.z * m->up.z;
                    float lz = rel.x * m->at.x + rel.y * m->at.y + rel.z * m->at.z;

                    // Batas bodi kendaraan
                    if (std::fabs(lx) < 1.35f && std::fabs(ly) < 2.65f && lz > -0.45f && lz < 1.15f) {
                        float vehStickLambda = 14.0f + wetness * 24.0f;
                        if (RandomEventRateFast(vehStickLambda, dt, leaf.m_nRngState)) {
                            CVector targetCenter = m->pos + (m->up * ClampFloat(ly, -1.6f, 1.6f)) + (m->at * ClampFloat(lz * 0.35f, -0.1f, 0.35f));
                            CVector rayDir = targetCenter - leaf.m_vecPos;
                            float rayLenSq = rayDir.MagnitudeSqr();
                            if (rayLenSq > 0.001f) {
                                FastVecNormalize(rayDir);
                                CVector rayStart = leaf.m_vecPos - (rayDir * 0.45f);
                                CVector rayEnd = leaf.m_vecPos + (rayDir * 1.35f);

                                CColPoint colPt;
                                CEntity* hitEnt = nullptr;
                                if (CWorld::ProcessLineOfSight(rayStart, rayEnd, colPt, hitEnt, false, true, false, false, false, false, false, false) && hitEnt == veh) {
                                    CVector localHit = colPt.m_vecPoint - m->pos;
                                    float hitLocalZ = localHit.x * m->at.x + localHit.y * m->at.y + localHit.z * m->at.z;
                                    if (colPt.m_vecNormal.z > -0.15f && hitLocalZ > -0.10f) {
                                        CVector exactDecalPos = colPt.m_vecPoint + (colPt.m_vecNormal * 0.006f);
                                        if (TryAttachDebrisToEntity(leaf, index, veh, exactDecalPos, colPt.m_vecNormal, currentTime)) {
                                            leaf.m_fAttachRemainingTime *= (1.0f + wetness * 0.55f);
                                            return;
                                        }
                                    }
                                }
                            }
                        }
                        leaf.m_fSleepTimer = -0.35f;
                        break;
                    }
                }
            }

            // Cek kontak ped/player dari cache frame
            if (CLeafSystem::bAttachToPeds && leaf.m_nState == eLeafState::AIRBORNE && leaf.m_fSleepTimer >= 0.0f && CLeafSystem::nAttachPedCacheCount > 0) {
                for (int p = 0; p < CLeafSystem::nAttachPedCacheCount; ++p) {
                    CPed* ped = CLeafSystem::aAttachPedCache[p];
                    if (!IsPedSafeForBoneAttachment(ped) || !ped->IsAlive() || ped->bInVehicle) continue;

                    CVector pPos = ped->GetPosition();
                    float dx = leaf.m_vecPos.x - pPos.x;
                    float dy = leaf.m_vecPos.y - pPos.y;
                    float dz = leaf.m_vecPos.z - pPos.z;

                    // Batas silinder tubuh ped (radius 0.48m, tinggi -0.85m..0.85m)
                    if ((dx * dx + dy * dy) < 0.23f && dz > -0.85f && dz < 0.85f) {
                        float pedStickLambda = 15.0f + wetness * 22.0f;
                        if (RandomEventRateFast(pedStickLambda, dt, leaf.m_nRngState)) {
                            CVector outNorm(dx, dy, 0.25f);
                            if (outNorm.MagnitudeSqr() < 0.001f) outNorm = ped->GetForward();
                            FastVecNormalize(outNorm);
                            CVector snapPos(pPos.x + outNorm.x * 0.34f, pPos.y + outNorm.y * 0.34f, pPos.z + ClampFloat(dz, -0.65f, 0.65f));

                            if (TryAttachDebrisToEntity(leaf, index, ped, snapPos, outNorm, currentTime)) {
                                leaf.m_fAttachRemainingTime *= (1.0f + wetness * 0.40f);
                                return;
                            }
                        }
                        leaf.m_fSleepTimer = -0.45f;
                        break;
                    }
                }
            }
        }

        // Pulihkan cooldown negatif secara bertahap
        if (leaf.m_fSleepTimer < 0.0f) {
            leaf.m_fSleepTimer += dt;
            if (leaf.m_fSleepTimer > 0.0f) leaf.m_fSleepTimer = 0.0f;
        }

        // 2. Raycast tumbukan dinding/bangunan statis
        if (allowRaycast && distToPlayerSq < 625.0f) {
            CVector delta = leaf.m_vecPos - prevDebrisPos;
            if (delta.MagnitudeSqr() > 0.0004f) {
                CColPoint wallCol;
                CEntity* hitEnt = nullptr;
                if (CWorld::ProcessLineOfSight(prevDebrisPos, leaf.m_vecPos, wallCol, hitEnt, true, false, false, true, false, false, false, false)) {
                    if (wallCol.m_vecNormal.z < kSlope45CosThreshold) {
                        leaf.m_vecPos = wallCol.m_vecPoint + wallCol.m_vecNormal * 0.06f;
                        float rest = (massFactor > 1.4f) ? 0.48f : 0.35f;
                        BounceOffSteepSurface(leaf.m_vecVel, wallCol.m_vecNormal, rest, 0.75f);
                        if (leaf.m_fSleepTimer > 0.0f) leaf.m_fSleepTimer = 0.0f;
                    }
                }
            }
        }

        float minMoveSq = (distToPlayerSq < 100.0f) ? 0.35f : ((distToPlayerSq < 400.0f) ? 1.00f : 2.50f);
        if (leaf.m_eType == eDebrisType::POLLEN_DUST) minMoveSq = 2.25f;

        float moveFromSampleSq = (leaf.m_vecPos.x - leaf.m_fLastSampleX) * (leaf.m_vecPos.x - leaf.m_fLastSampleX) +
            (leaf.m_vecPos.y - leaf.m_fLastSampleY) * (leaf.m_vecPos.y - leaf.m_fLastSampleY);

        if (moveFromSampleSq > minMoveSq && (currentTime - leaf.m_fLastSampleTime) > 0.12f) {
            CVector beforeSamplePos(leaf.m_fLastSampleX, leaf.m_fLastSampleY, leaf.m_vecPos.z);
            GroundSampleResult ground;
            bool overWater = false;
            if (CLeafSystem::QueryGroundCached(leaf.m_vecPos.x, leaf.m_vecPos.y, leaf.m_vecPos.z + 0.35f, currentTime, allowRaycast, ground, overWater, 1.25f)) {
                float pad = overWater ? kUnderwaterGroundZPadding : kGroundZPadding;
                float newGroundZ = ground.fGroundZ + pad;
                if ((newGroundZ - leaf.m_fGroundZ) > 0.55f && leaf.m_vecPos.z < newGroundZ) {
                    leaf.m_vecPos.x = beforeSamplePos.x;
                    leaf.m_vecPos.y = beforeSamplePos.y;
                    leaf.m_vecVel.x = -leaf.m_vecVel.x * 0.42f;
                    leaf.m_vecVel.y = -leaf.m_vecVel.y * 0.42f;
                }
                else {
                    leaf.m_fGroundZ = newGroundZ;
                    leaf.m_nShade = static_cast<unsigned char>(ground.fShade01 * 255.0f);
                    leaf.SetGroundNormal(ground.vecNormal);
                    leaf.m_bOverWater = overWater;
                    leaf.m_fLastSampleX = leaf.m_vecPos.x;
                    leaf.m_fLastSampleY = leaf.m_vecPos.y;
                    leaf.m_fLastSampleTime = currentTime;
                }
            }
            else if (overWater) {
                if (!hasWater) {
                    QueryWaterHeightLocal(leaf.m_vecPos.x, leaf.m_vecPos.y, leaf.m_vecPos.z, waterZ);
                }
                leaf.m_fGroundZ = leaf.m_Phys.canFloatOnWater ? (waterZ + 0.03f) : (waterZ - 45.0f);
                leaf.m_bOverWater = true;
                leaf.m_fLastSampleX = leaf.m_vecPos.x;
                leaf.m_fLastSampleY = leaf.m_vecPos.y;
                leaf.m_fLastSampleTime = currentTime;
            }
        }

        if (leaf.m_eType == eDebrisType::POLLEN_DUST) return;

        CVector groundNorm = leaf.GetGroundNormal();

        if (leaf.m_vecPos.z > leaf.m_fGroundZ + 0.02f) {
            if (leaf.m_fSleepTimer > 0.0f) leaf.m_fSleepTimer = 0.0f;
            if (distToPlayerSq < 484.0f) {
                CVector angVel = leaf.GetAngVel();
                float speedSq = leaf.m_vecVel.MagnitudeSqr();
                float speedMag = (speedSq > 0.0001f) ? (speedSq * FastInvSqrt(speedSq)) : 0.0f;
                float speedFactor = ClampFloat(speedMag * 0.45f, 0.5f, 2.8f);
                float rx = angVel.x * speedFactor * dt;
                float ry = angVel.y * speedFactor * dt;
                float rz = angVel.z * speedFactor * dt;

                CVector right = VecCross(leaf.m_vecForward, leaf.m_vecUp);
                leaf.m_vecUp += right * rx + leaf.m_vecForward * ry;
                FastVecNormalize(leaf.m_vecUp);

                leaf.m_vecForward += right * rz;
                right = VecCross(leaf.m_vecForward, leaf.m_vecUp);
                FastVecNormalize(right);
                leaf.m_vecForward = VecCross(leaf.m_vecUp, right);
                FastVecNormalize(leaf.m_vecForward);
            }

            if (leaf.m_vecPos.z <= leaf.m_fGroundZ + 0.45f && groundNorm.z >= kSlope45CosThreshold) {
                leaf.AlignToNormal(groundNorm, ExpDecayAlpha(6.0f, dt));
            }
        }
        else {
            leaf.m_vecPos.z = leaf.m_fGroundZ;
            leaf.m_bCanopyDrift = false;

            if (groundNorm.z < kSlope45CosThreshold) {
                float rest = (massFactor > 1.4f) ? 0.45f : 0.32f;
                BounceOffSteepSurface(leaf.m_vecVel, groundNorm, rest, 0.85f);
                leaf.m_vecVel.x += groundNorm.x * (CLeafSystem::fGravity * 0.45f * dt);
                leaf.m_vecVel.y += groundNorm.y * (CLeafSystem::fGravity * 0.45f * dt);
                leaf.m_vecPos.z = leaf.m_fGroundZ + 0.05f;
                leaf.m_vecPos.x += groundNorm.x * 0.04f;
                leaf.m_vecPos.y += groundNorm.y * 0.04f;
                leaf.m_fSleepTimer = 0.0f;
                return;
            }

            if (massFactor > 1.4f && leaf.m_vecVel.z < -2.2f) {
                leaf.m_vecVel.z = -leaf.m_vecVel.z * 0.28f;
                leaf.m_vecVel.x *= 0.65f;
                leaf.m_vecVel.y *= 0.65f;
                return;
            }

            if (leaf.m_vecVel.z < 0.0f) leaf.m_vecVel.z = 0.0f;

            float speedSq = leaf.m_vecVel.MagnitudeSqr();
            float frictionDrop = CLeafSystem::fFriction * massFactor * dt * 10.0f;

            if (speedSq <= frictionDrop * frictionDrop || speedSq < 0.0025f) {
                leaf.m_vecVel = CVector(0.0f, 0.0f, 0.0f);
                leaf.m_fSleepTimer += dt;
                leaf.AlignToNormal(groundNorm, 1.0f);
                if (leaf.m_fSleepTimer >= 0.18f) {
                    CLeafSystem::SetLeafState(index, eLeafState::DORMANT_GROUND);
                }
            }
            else {
                leaf.m_fSleepTimer = 0.0f;
                float invVelMag = FastInvSqrt(speedSq);
                float scaleDown = 1.0f - (frictionDrop * invVelMag);
                if (scaleDown < 0.0f) scaleDown = 0.0f;
                leaf.m_vecVel *= scaleDown;
                leaf.AlignToNormal(groundNorm, ExpDecayAlpha(12.0f, dt));
            }
        }
    }
}

void CLeafPhysics::UpdateWaterDrift(CLeaf& leaf, float dt, float currentTime, int index, const CVector& activeWindVec, bool allowRaycast) {
    float phase = currentTime * 1.8f + static_cast<float>(index) * 0.9f;
    float targetVx = activeWindVec.x * 0.045f + FastSin(phase * 0.6f) * 0.14f;
    float targetVy = activeWindVec.y * 0.045f + FastCos(phase * 0.55f) * 0.14f;

    float blend = ExpDecayAlpha(1.5f, dt);
    leaf.m_vecVel.x += (targetVx - leaf.m_vecVel.x) * blend;
    leaf.m_vecVel.y += (targetVy - leaf.m_vecVel.y) * blend;
    leaf.m_vecVel.z = 0.0f;

    float waterZ = 0.0f;
    bool hasWater = QueryWaterHeightLocal(leaf.m_vecPos.x, leaf.m_vecPos.y, leaf.m_vecPos.z, waterZ);
    if (!hasWater) {
        leaf.m_bOverWater = false;
        CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        return;
    }

    leaf.m_vecPos.x += leaf.m_vecVel.x * dt;
    leaf.m_vecPos.y += leaf.m_vecVel.y * dt;
    leaf.m_vecPos.z = waterZ + 0.03f + FastSin(phase * 1.7f) * 0.012f;

    float yawRate = 0.25f * dt;
    CVector right = VecCross(leaf.m_vecForward, leaf.m_vecUp);
    leaf.m_vecForward += right * yawRate;
    FastVecNormalize(leaf.m_vecForward);
    leaf.m_vecUp = CVector(0.0f, 0.0f, 1.0f);

    float moveFromSampleSq = (leaf.m_vecPos.x - leaf.m_fLastSampleX) * (leaf.m_vecPos.x - leaf.m_fLastSampleX) +
        (leaf.m_vecPos.y - leaf.m_fLastSampleY) * (leaf.m_vecPos.y - leaf.m_fLastSampleY);
    if (moveFromSampleSq > 0.65f && (currentTime - leaf.m_fLastSampleTime) > 0.20f) {
        GroundSampleResult ground;
        bool overWater = true;
        if (CLeafSystem::QueryGroundCached(leaf.m_vecPos.x, leaf.m_vecPos.y, waterZ + 2.0f, currentTime, allowRaycast, ground, overWater)) {
            if (!overWater && ground.fGroundZ > waterZ + 0.05f) {
                leaf.m_fGroundZ = ground.fGroundZ + kGroundZPadding;
                leaf.m_bOverWater = false;
                leaf.m_vecPos.z = leaf.m_fGroundZ;
                leaf.AlignToNormal(ground.vecNormal, 1.0f);
                CLeafSystem::SetLeafState(index, eLeafState::DORMANT_GROUND);
                return;
            }
        }
        leaf.m_fLastSampleX = leaf.m_vecPos.x;
        leaf.m_fLastSampleY = leaf.m_vecPos.y;
        leaf.m_fLastSampleTime = currentTime;
    }

    for (int e = 0; e < CLeafSystem::nExplosionCount; ++e) {
        const ActiveExplosionWave& exp = CLeafSystem::aExplosions[e];
        float dx = leaf.m_vecPos.x - exp.pos.x;
        float dy = leaf.m_vecPos.y - exp.pos.y;
        float distSq = dx * dx + dy * dy;
        if (distSq < exp.radSq && distSq > 0.001f) {
            float invDist = FastInvSqrt(distSq);
            float falloff = 1.0f - (distSq * invDist / exp.radius);
            leaf.m_vecVel.x = dx * invDist * exp.power * falloff;
            leaf.m_vecVel.y = dy * invDist * exp.power * falloff;
            leaf.m_vecVel.z = exp.upLift * (0.5f + 0.65f * falloff);
            leaf.m_vecPos.z = 0.15f;
            leaf.m_bOverWater = false;
            CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
            return;
        }
    }

    for (int v = 0; v < CLeafSystem::nActiveVehCount; ++v) {
        const LeafTriggerSource& vehSrc = CLeafSystem::aActiveVehs[v];
        float dx = leaf.m_vecPos.x - vehSrc.pos.x;
        float dy = leaf.m_vecPos.y - vehSrc.pos.y;
        float dz = leaf.m_vecPos.z - vehSrc.pos.z;
        float horizSq = dx * dx + dy * dy;
        float rSq = vehSrc.radius * vehSrc.radius;
        if (horizSq < rSq && std::fabs(dz) < (vehSrc.isAircraftRotor ? 24.0f : 3.5f)) {
            float invDist = FastInvSqrt(horizSq + 0.01f);
            leaf.m_vecVel.x += dx * invDist * 6.5f;
            leaf.m_vecVel.y += dy * invDist * 6.5f;
            leaf.m_vecVel.z = 2.8f;
            leaf.m_bOverWater = false;
            CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
            return;
        }
    }
}

void CLeafPhysics::UpdateAttached(CLeaf& leaf, float dt, float currentTime, int index, const CVector& activeWindVec) {
    CEntity* ent = leaf.m_pAttachedEntity;
    if (!ent) {
        leaf.m_pAttachedEntity = nullptr;
        CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        return;
    }

    // Validate pool slot, RW clump, and bone hierarchy before dereferencing entity members
    bool isValidTarget = false;
    CVector entMoveSpeed(0.0f, 0.0f, 0.0f);
    if (leaf.m_bAttachedToVehicle) {
        CVehicle* veh = static_cast<CVehicle*>(ent);
        if (IsVehicleSafeForAttachment(veh)) {
            isValidTarget = true;
            entMoveSpeed = veh->m_vecMoveSpeed;
        }
    }
    else {
        CPed* ped = static_cast<CPed*>(ent);
        if (IsPedSafeForBoneAttachment(ped) && ped->IsAlive() && !ped->bInVehicle) {
            isValidTarget = true;
            entMoveSpeed = ped->m_vecMoveSpeed;
        }
    }

    if (!isValidTarget) {
        leaf.m_pAttachedEntity = nullptr;
        CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        return;
    }

    // Transformasi posisi, normal, & forward lokal kembali ke koordinat dunia
    const CVector& off = leaf.m_vecAttachLocalOffset;
    const CVector& locN = leaf.m_vecAttachLocalNormal;
    const CVector& locF = leaf.m_vecAttachLocalForward;
    CVector worldNormal(0.0f, 0.0f, 1.0f);
    CVector worldForward(0.0f, 1.0f, 0.0f);

    if (!leaf.m_bAttachedToVehicle && leaf.m_nAttachBoneId >= 0) {
        CPed* ped = static_cast<CPed*>(ent);
        const CachedPedBoneFrame& boneXf = ResolvePedBoneTransformCached(ped, leaf.m_nAttachBoneId, CLeafSystem::nFrameCounter);
        const RwV3d& bPos = boneXf.bonePos;
        const CVector& boneRight = boneXf.boneRight;
        const CVector& boneFwd = boneXf.boneFwd;
        const CVector& boneAxis = boneXf.boneAxis;

        leaf.m_vecPos.x = bPos.x + boneRight.x * off.x + boneFwd.x * off.y + boneAxis.x * off.z;
        leaf.m_vecPos.y = bPos.y + boneRight.y * off.x + boneFwd.y * off.y + boneAxis.y * off.z;
        leaf.m_vecPos.z = bPos.z + boneRight.z * off.x + boneFwd.z * off.y + boneAxis.z * off.z;

        worldNormal.x = boneRight.x * locN.x + boneFwd.x * locN.y + boneAxis.x * locN.z;
        worldNormal.y = boneRight.y * locN.x + boneFwd.y * locN.y + boneAxis.y * locN.z;
        worldNormal.z = boneRight.z * locN.x + boneFwd.z * locN.y + boneAxis.z * locN.z;

        worldForward.x = boneRight.x * locF.x + boneFwd.x * locF.y + boneAxis.x * locF.z;
        worldForward.y = boneRight.y * locF.x + boneFwd.y * locF.y + boneAxis.y * locF.z;
        worldForward.z = boneRight.z * locF.x + boneFwd.z * locF.y + boneAxis.z * locF.z;
    }
    else {
        CMatrix* mat = ent->m_matrix;
        leaf.m_vecPos = mat->pos + (mat->right * off.x) + (mat->up * off.y) + (mat->at * off.z);
        worldNormal = (mat->right * locN.x) + (mat->up * locN.y) + (mat->at * locN.z);
        worldForward = (mat->right * locF.x) + (mat->up * locF.y) + (mat->at * locF.z);
    }

    FastVecNormalize(worldNormal);
    float fDotN = worldForward.x * worldNormal.x + worldForward.y * worldNormal.y + worldForward.z * worldNormal.z;
    worldForward -= worldNormal * fDotN;
    if (worldForward.MagnitudeSqr() < 0.0001f) {
        CVector refAxis = (std::fabs(worldNormal.z) < 0.9f) ? CVector(0.0f, 0.0f, 1.0f) : CVector(1.0f, 0.0f, 0.0f);
        worldForward = VecCross(refAxis, worldNormal);
    }
    FastVecNormalize(worldForward);
    leaf.m_vecUp = worldNormal;
    leaf.m_vecForward = worldForward;

    // Kecepatan entitas mempercepat pengikisan waktu tempel (angin/guncangan saat lari atau mengebut)
    float rawTimeStep = CTimer::ms_fTimeStep;
    float normScale = (rawTimeStep > 0.001f) ? (1.0f / rawTimeStep) : 1.0f;
    float moveSpdSq = entMoveSpeed.MagnitudeSqr() * (normScale * normScale);
    float speedErosion = leaf.m_bAttachedToVehicle
        ? ClampFloat(moveSpdSq * 4.5f, 0.0f, 2.2f)   // Kendaraan ngebut mengikis lebih pelan per m/s agar tetap menempel lebih lama
        : ClampFloat(moveSpdSq * 18.0f, 0.0f, 3.0f); // Ped berlari cepat langsung merontokkan daun

    leaf.m_fAttachRemainingTime -= dt * (1.0f + speedErosion);

    // Cek apakah terkena ledakan di dekatnya
    bool blownOff = false;
    for (int e = 0; e < CLeafSystem::nExplosionCount; ++e) {
        const ActiveExplosionWave& exp = CLeafSystem::aExplosions[e];
        if ((leaf.m_vecPos - exp.pos).MagnitudeSqr() < exp.radSq) {
            blownOff = true;
            break;
        }
    }

    // Terlepas jika timer habis, masuk air, atau terkena ledakan
    float waterZ = 0.0f;
    bool submerged = (leaf.m_vecPos.z < 45.0f) && QueryWaterHeightLocal(leaf.m_vecPos.x, leaf.m_vecPos.y, leaf.m_vecPos.z, waterZ) && (leaf.m_vecPos.z < waterZ);

    if (leaf.m_fAttachRemainingTime <= 0.0f || blownOff || submerged) {
        leaf.m_pAttachedEntity = nullptr;
        leaf.m_fLastTriggerTime = currentTime;
        leaf.m_vecPos += worldNormal * 0.05f;

        // Inherit timestep-normalized entity velocity so detach momentum is invariant across FPS
        float rawTimeStep = CTimer::ms_fTimeStep;
        float detachVelScale = (rawTimeStep > 0.001f) ? (32.0f / rawTimeStep) : 32.0f;
        leaf.m_vecVel = (entMoveSpeed * detachVelScale) + (worldNormal * 0.85f) + (activeWindVec * 0.05f);
        leaf.m_vecVel.z += 0.45f;
        CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        leaf.m_fSleepTimer = -0.85f; // Cegah langsung menempel lagi ke bodi yang sama sesaat setelah lepas
    }
}
