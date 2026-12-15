#include "LeafSpawner.h"
#include "LeafConfig.h"
#include "LeafSystem.h"
#include "../../Core/MathUtils.h"
#include "../../Environment/WindSystem.h"
#include "CWaterLevel.h"
#include <cmath>

namespace {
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

    bool PickWeightedDebrisType(const DebrisSpawnWeights& w, float roll01, eDebrisType& outType, int excludeIndex = -1) {
        float totalWeight = 0.0f;
        int lastValidIdx = -1;
        for (int i = 0; i < 11; ++i) {
            if (i == excludeIndex) continue;
            if (w.weights[i] > 0.0f) {
                totalWeight += w.weights[i];
                lastValidIdx = i;
            }
        }
        if (totalWeight <= 0.0001f || lastValidIdx < 0) {
            return false;
        }

        float target = roll01 * totalWeight;
        float accum = 0.0f;
        for (int i = 0; i < 11; ++i) {
            if (i == excludeIndex || w.weights[i] <= 0.0f) continue;
            accum += w.weights[i];
            if (target <= accum) {
                outType = static_cast<eDebrisType>(i);
                return true;
            }
        }
        outType = static_cast<eDebrisType>(lastValidIdx);
        return true;
    }

    void ApplyDebrisVisualsAndPhysics(CLeaf& leaf, eBiomeZone biome, float baseScale) {
        switch (leaf.m_eType) {
        case eDebrisType::LEAF:           leaf.m_nAtlasSlot = static_cast<unsigned char>(leaf.m_nRngState % 3u); leaf.SetScale(baseScale); break;
        case eDebrisType::NEWSPAPER:      leaf.m_nAtlasSlot = 3; leaf.SetScale(baseScale * 1.75f); break;
        case eDebrisType::PLASTIC_BAG:    leaf.m_nAtlasSlot = 4; leaf.SetScale(baseScale * 1.65f); leaf.m_nAlpha = 180; break;
        case eDebrisType::CAN_CAP:        leaf.m_nAtlasSlot = 5; leaf.SetScale(baseScale * 0.80f); break;
        case eDebrisType::GRAVEL_BRICK:   leaf.m_nAtlasSlot = 6; leaf.SetScale(baseScale * 0.55f); break;
        case eDebrisType::CIGARETTE_NAIL: leaf.m_nAtlasSlot = 7; leaf.SetScale(baseScale * 0.50f); break;
        case eDebrisType::GLASS_SHARD:    leaf.m_nAtlasSlot = 8; leaf.SetScale(baseScale * 0.55f); leaf.m_nAlpha = 185; break;
        case eDebrisType::FEATHER:        leaf.m_nAtlasSlot = 9; leaf.SetScale(baseScale * 0.85f); break;
        case eDebrisType::TUMBLEWEED:     leaf.m_nAtlasSlot = 10; leaf.SetScale(baseScale * 2.55f); break;
        case eDebrisType::INSECT: {
            uint32_t variant = leaf.m_nRngState & 3u;
            if (variant == 0) {
                leaf.m_nAtlasSlot = 11;
                leaf.SetScale(baseScale * 0.72f);
                leaf.m_nAlpha = 240;
            }
            else if (variant == 1) {
                leaf.m_nAtlasSlot = 13;
                leaf.SetScale(baseScale * 0.52f);
                leaf.m_nAlpha = 250;
            }
            else if (variant == 2) {
                leaf.m_nAtlasSlot = 14;
                leaf.SetScale(baseScale * 0.82f);
                leaf.m_nAlpha = 235;
            }
            else {
                leaf.m_nAtlasSlot = 15;
                leaf.SetScale(baseScale * 0.44f);
                leaf.m_nAlpha = 245;
            }
            break;
        }
        case eDebrisType::POLLEN_DUST:
            leaf.m_nAtlasSlot = 12;
            leaf.SetScale((biome == eBiomeZone::DESERT) ? (baseScale * 0.72f) : (baseScale * 0.24f));
            leaf.m_nAlpha = (biome == eBiomeZone::DESERT) ? 62 : 140;
            break;
        }

        leaf.RebuildPhysicsProps();
    }

    bool AssignTypeInternal(CLeaf& leaf, eBiomeZone biome, unsigned char surfaceType, bool isTreeLeaf, bool& outAllowCanopySpawn) {
        outAllowCanopySpawn = false;

        float roll = HashToFloat01(leaf.m_nRngState);
        float canopyRoll = HashToFloat01(leaf.m_nRngState);
        float baseScale = CLeafSystem::fScaleMin + HashToFloat01(leaf.m_nRngState) * (CLeafSystem::fScaleMax - CLeafSystem::fScaleMin);

        eDebrisLocationZone locZone = CLeafConfig::ResolveLocationZone(biome, surfaceType);
        const DebrisSpawnWeights& activeWeights = CLeafConfig::GetLocationWeights(locZone);

        float totalWeight = 0.0f;
        for (int i = 0; i < 11; ++i) {
            if (activeWeights.weights[i] > 0.0f) {
                totalWeight += activeWeights.weights[i];
            }
        }

        const int leafIdx = static_cast<int>(eDebrisType::LEAF);
        float leafWeight = (activeWeights.weights[leafIdx] > 0.0f) ? activeWeights.weights[leafIdx] : 0.0f;
        bool isLeafAllowed = (leafWeight > 0.0001f) && (totalWeight > 0.0001f);
        float leafShare01 = isLeafAllowed ? ClampFloat(leafWeight / totalWeight, 0.0f, 1.0f) : 0.0f;

        leaf.m_nAlpha = 250;

        // Low-altitude flight canopy bonus: proportional to active location's Leaf weight (disabled when Leaf=0.0)
        if (!CLeafSystem::bIsCamCovered && CLeafSystem::sEnv.isFlying && CLeafSystem::bFlightCanopyBonus) {
            if (!isLeafAllowed || canopyRoll >= leafShare01) {
                return false;
            }
            leaf.m_eType = eDebrisType::LEAF;
            outAllowCanopySpawn = true;
            ApplyDebrisVisualsAndPhysics(leaf, biome, baseScale);
            return true;
        }

        // Canopy candidate slot: scales proportionally with Leaf weight; falls back to ground debris if not selected
        if (isTreeLeaf && isLeafAllowed && (canopyRoll < leafShare01)) {
            leaf.m_eType = eDebrisType::LEAF;
            outAllowCanopySpawn = true;
            ApplyDebrisVisualsAndPhysics(leaf, biome, baseScale);
            return true;
        }

        if (CLeafSystem::sEnv.camUnderwater && roll < 0.55f) {
            static constexpr eDebrisType kUnderwaterDebris[4] = {
                eDebrisType::GRAVEL_BRICK,
                eDebrisType::CAN_CAP,
                eDebrisType::CIGARETTE_NAIL,
                eDebrisType::GLASS_SHARD
            };
            eDebrisType candidate = kUnderwaterDebris[leaf.m_nRngState & 3u];
            if (activeWeights.weights[static_cast<int>(candidate)] > 0.0001f) {
                leaf.m_eType = candidate;
                ApplyDebrisVisualsAndPhysics(leaf, biome, baseScale);
                return true;
            }
        }

        eDebrisType pickedType = eDebrisType::LEAF;
        if (!PickWeightedDebrisType(activeWeights, roll, pickedType)) {
            return false;
        }

        leaf.m_eType = pickedType;
        ApplyDebrisVisualsAndPhysics(leaf, biome, baseScale);
        return true;
    }

    bool ResolveCoveredOrWaterInsect(CLeaf& leaf, eBiomeZone biome, unsigned char surfaceType) {
        eDebrisLocationZone locZone = CLeafConfig::ResolveLocationZone(biome, surfaceType);
        const DebrisSpawnWeights& activeWeights = CLeafConfig::GetLocationWeights(locZone);
        float roll = HashToFloat01(leaf.m_nRngState);
        float baseScale = CLeafSystem::fScaleMin + HashToFloat01(leaf.m_nRngState) * (CLeafSystem::fScaleMax - CLeafSystem::fScaleMin);

        eDebrisType fallbackType = eDebrisType::LEAF;
        if (!PickWeightedDebrisType(activeWeights, roll, fallbackType, static_cast<int>(eDebrisType::INSECT))) {
            return false;
        }

        leaf.m_eType = fallbackType;
        leaf.m_nAlpha = 250;
        ApplyDebrisVisualsAndPhysics(leaf, biome, baseScale);
        return true;
    }

    void GenerateBalancedSpawnXY(const CVector& centerPos, int index, uint32_t& rngState, float& outX, float& outY, unsigned char& outClusterId) {
        float range = CLeafSystem::fPositionRange;
        float minCamDist = CLeafSystem::fMinCameraSpawnDist;
        float minCamDistSq = minCamDist * minCamDist;
        float speed = CLeafSystem::fCamHorizSpeed;

        // When moving at high speed (in a vehicle), bias 70% of spawns into the forward sector
        if (speed > 7.5f && HashToFloat01(rngState) < 0.70f) {
            outClusterId = CLUSTER_COUNT;
            float invSpd = 1.0f / speed;
            float dirX = CLeafSystem::vecCamVelocity.x * invSpd;
            float dirY = CLeafSystem::vecCamVelocity.y * invSpd;
            float perpX = -dirY;
            float perpY = dirX;

            float forwardDist = ClampFloat(minCamDist + 3.5f + HashToFloat01(rngState) * (range - minCamDist), 9.0f, range * 1.08f);
            float lateralSpread = (HashToFloat01(rngState) * 2.0f - 1.0f) * (range * 0.62f);

            outX = centerPos.x + dirX * forwardDist + perpX * lateralSpread;
            outY = centerPos.y + dirY * forwardDist + perpY * lateralSpread;
        }
        else if (!CLeafSystem::sEnv.isFlying && HashToFloat01(rngState) < CLeafSystem::fClumpRatio) {
            int clusterIdx = index % CLUSTER_COUNT;
            outClusterId = static_cast<unsigned char>(clusterIdx);
            float angle = HashToFloat01(rngState) * 6.283185f;
            float r = std::sqrt(HashToFloat01(rngState)) * CLeafSystem::fClumpRadius;
            outX = ClampFloat(centerPos.x + CLeafSystem::aClusterOffsets[clusterIdx].x + FastCos(angle) * r, centerPos.x - range, centerPos.x + range);
            outY = ClampFloat(centerPos.y + CLeafSystem::aClusterOffsets[clusterIdx].y + FastSin(angle) * r, centerPos.y - range, centerPos.y + range);
        }
        else {
            outClusterId = CLUSTER_COUNT;
            outX = centerPos.x + (HashToFloat01(rngState) * 2.0f - 1.0f) * range;
            outY = centerPos.y + (HashToFloat01(rngState) * 2.0f - 1.0f) * range;
        }

        // Push spawn point outside the camera's near exclusion radius
        float dx = outX - centerPos.x;
        float dy = outY - centerPos.y;
        float distSq = dx * dx + dy * dy;
        if (distSq < minCamDistSq) {
            float angle = (distSq > 0.0001f) ? std::atan2(dy, dx) : (HashToFloat01(rngState) * 6.283185f);
            float pushedDist = minCamDist + HashToFloat01(rngState) * 3.5f;
            outX = centerPos.x + FastCos(angle) * pushedDist;
            outY = centerPos.y + FastSin(angle) * pushedDist;
        }
    }

    void GenerateDonutOuterSpawnXY(const CVector& centerPos, uint32_t& rngState, float& outX, float& outY) {
        float baseRange = CLeafSystem::fPositionRange;
        float angle = HashToFloat01(rngState) * 6.283185f;
        float dist = baseRange * (1.35f + HashToFloat01(rngState) * 0.65f);
        outX = centerPos.x + FastCos(angle) * dist;
        outY = centerPos.y + FastSin(angle) * dist;
    }

    bool SampleSpawnGroundCached(float x, float y, float refZ, bool hasWater, float waterZ, float currentTime, bool forceRaycast, GroundSampleResult& outGround, bool& outOverWater, bool& outHasCeiling) {
        int wx = WorldToCellCoord(x);
        int wy = WorldToCellCoord(y);
        int bucket = GetSpatialBucketIndex(wx, wy);

        if (!forceRaycast && bucket >= 0 && bucket < SPATIAL_GRID_CELLS) {
            const GroundSpatialCacheEntry& entry = CLeafSystem::aGroundCache[bucket];
            float cacheAge = currentTime - entry.timestamp;
            if (entry.worldCellX == wx && entry.worldCellY == wy &&
                cacheAge >= 0.0f && cacheAge < 2.5f &&
                std::fabs(entry.groundZ - refZ) < 6.0f) {
                outGround.bValid = !entry.overWater;
                outGround.fGroundZ = entry.groundZ;
                outGround.vecNormal = entry.normal;
                outGround.nSurfaceType = entry.surfaceType;
                outGround.fShade01 = static_cast<float>(entry.shade) * (1.0f / 255.0f);
                outOverWater = entry.overWater;
                outHasCeiling = entry.hasCeiling;
                return outGround.bValid;
            }
        }

        if (!forceRaycast && !CLeafSystem::TryConsumeRaycastToken()) {
            outHasCeiling = CLeafSystem::bIsCamCovered;
            outOverWater = hasWater;
            return false;
        }

        bool hasCeiling = false;
        if (CSurfaceScanner::SampleGround(x, y, refZ, 2.0f, 120.0f, outGround, true, false, &hasCeiling, false)) {
            outOverWater = hasWater && (outGround.fGroundZ <= waterZ - 0.02f);
            outHasCeiling = hasCeiling;

            if (bucket >= 0 && bucket < SPATIAL_GRID_CELLS) {
                GroundSpatialCacheEntry& entry = CLeafSystem::aGroundCache[bucket];
                entry.worldCellX = wx;
                entry.worldCellY = wy;
                entry.timestamp = currentTime;
                entry.groundZ = outGround.fGroundZ;
                entry.normal = outGround.vecNormal;
                entry.surfaceType = outGround.nSurfaceType;
                entry.shade = static_cast<unsigned char>(outGround.fShade01 * 255.0f);
                entry.overWater = outOverWater;
                entry.hasCeiling = hasCeiling;
            }
            return true;
        }

        outHasCeiling = false;
        outOverWater = hasWater;
        return false;
    }
}

void CLeafSpawner::AssignTypeForLocation(CLeaf& leaf, eBiomeZone biome, unsigned char surfaceType, bool isTreeLeaf) {
    bool dummyCanopy = false;
    AssignTypeInternal(leaf, biome, surfaceType, isTreeLeaf, dummyCanopy);
}

void CLeafSpawner::SpawnInitial(CLeaf& leaf, const CVector& centerPos, int index, bool isTreeLeaf, bool snapToGround) {
    leaf.m_nRngState = 0x9E3779B9u ^ (static_cast<uint32_t>(index + 1) * 2654435761u);
    HashToFloat01(leaf.m_nRngState);

    leaf.m_pAttachedEntity = nullptr;
    leaf.m_vecAttachLocalOffset = CVector(0.0f, 0.0f, 0.0f);
    leaf.m_vecAttachLocalNormal = CVector(0.0f, 0.0f, 1.0f);
    leaf.m_fAttachRemainingTime = 0.0f;
    leaf.m_nAttachBoneId = -1;
    leaf.m_bAttachedToVehicle = false;

    leaf.m_nStateListPos = -1;
    leaf.m_nSpatialCell = -1;
    leaf.m_nNextInCell = -1;
    leaf.m_nPrevInCell = -1;
    leaf.m_nLastVisFrame = 0xFFFFFFFFu;
    leaf.m_bCachedVisible = false;
    leaf.m_nLastColorFrame = 0xFFFFFFFFu;
    leaf.m_CachedDynColor = { 200, 200, 200, 250 };
    leaf.m_fSleepTimer = 0.0f;
    leaf.m_fSimAccumDt = 0.0f;
    leaf.m_vecActivationImpulse = CVector(0.0f, 0.0f, 0.0f);
    leaf.m_fActivationEaseTimer = 0.0f;
    leaf.m_fActivationEaseDuration = 0.0f;
    leaf.m_fFadeAlpha = 0.0f;
    leaf.m_bFadingOut = false;
    leaf.m_fFadeSpeed = (CLeafSystem::fFadeInDuration > 0.05f) ? (1.0f / CLeafSystem::fFadeInDuration) : 20.0f;

    leaf.m_bIsTreeLeaf = isTreeLeaf;
    leaf.m_bCanopyDrift = false;
    leaf.m_bOverWater = false;
    leaf.m_nShade = 220;
    leaf.m_vecVel = CVector(0.0f, 0.0f, 0.0f);
    leaf.SetGroundNormal(CVector(0.0f, 0.0f, 1.0f));
    leaf.m_fLastTriggerTime = -10.0f;
    leaf.m_fLastSampleTime = -10.0f;

    float rx = 0.0f, ry = 0.0f;
    GenerateBalancedSpawnXY(centerPos, index, leaf.m_nRngState, rx, ry, leaf.m_nClusterId);
    float rz = centerPos.z + CLeafSystem::fSpawnHeight;

    float yaw = HashToFloat01(leaf.m_nRngState) * 6.283185f;
    leaf.m_vecForward = CVector(FastCos(yaw), FastSin(yaw), 0.0f);
    leaf.m_vecUp = CVector(0.0f, 0.0f, 1.0f);
    leaf.SetAngVel(CVector(
        (HashToFloat01(leaf.m_nRngState) * 10.0f) - 5.0f,
        (HashToFloat01(leaf.m_nRngState) * 10.0f) - 5.0f,
        (HashToFloat01(leaf.m_nRngState) * 8.0f) - 4.0f
    ));

    eBiomeZone biome = CSurfaceScanner::DetectBiome(CVector(rx, ry, centerPos.z));
    bool canopySpawn = false;
    bool hasValidType = AssignTypeInternal(leaf, biome, 0, isTreeLeaf, canopySpawn);

    if (hasValidType && leaf.m_eType == eDebrisType::TUMBLEWEED) {
        GenerateDonutOuterSpawnXY(centerPos, leaf.m_nRngState, rx, ry);
    }

    float waterZ = 0.0f;
    bool hasWater = QueryWaterHeightLocal(rx, ry, centerPos.z, waterZ);

    GroundSampleResult ground;
    bool sampledOverWater = false;
    bool sampledHasCeiling = false;
    if (SampleSpawnGroundCached(rx, ry, centerPos.z, hasWater, waterZ, 0.0f, true, ground, sampledOverWater, sampledHasCeiling)) {
        leaf.m_bOverWater = sampledOverWater;
        leaf.m_fGroundZ = ground.fGroundZ + (leaf.m_bOverWater ? kUnderwaterGroundZPadding : kGroundZPadding);
        leaf.m_nShade = static_cast<unsigned char>(ground.fShade01 * 255.0f);
        leaf.SetGroundNormal(ground.vecNormal);

        if (!hasValidType || leaf.m_eType != eDebrisType::TUMBLEWEED) {
            hasValidType = AssignTypeInternal(leaf, biome, ground.nSurfaceType, isTreeLeaf, canopySpawn);
            if (!hasValidType) {
                leaf.m_vecPos = CVector(rx, ry, -9999.0f);
                CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
                return;
            }
            if (leaf.m_eType == eDebrisType::TUMBLEWEED) {
                GenerateDonutOuterSpawnXY(centerPos, leaf.m_nRngState, rx, ry);
                hasWater = QueryWaterHeightLocal(rx, ry, centerPos.z, waterZ);
                if (SampleSpawnGroundCached(rx, ry, centerPos.z, hasWater, waterZ, 0.0f, true, ground, sampledOverWater, sampledHasCeiling)) {
                    leaf.m_bOverWater = sampledOverWater;
                    leaf.m_fGroundZ = ground.fGroundZ + (leaf.m_bOverWater ? kUnderwaterGroundZPadding : kGroundZPadding);
                    leaf.m_nShade = static_cast<unsigned char>(ground.fShade01 * 255.0f);
                    leaf.SetGroundNormal(ground.vecNormal);
                }
            }
        }

        bool isCoveredLocation = CLeafSystem::bIsCamCovered || sampledHasCeiling;

        if (leaf.m_eType == eDebrisType::INSECT && (leaf.m_bOverWater || isCoveredLocation)) {
            if (!ResolveCoveredOrWaterInsect(leaf, biome, ground.nSurfaceType)) {
                leaf.m_vecPos = CVector(rx, ry, -9999.0f);
                CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
                return;
            }
            canopySpawn = false;
        }

        // Disable overhead canopy air-spawns inside tunnels, underpasses, and covered parking garages
        bool allowHighSpawn = !isCoveredLocation &&
            (((biome != eBiomeZone::DESERT) && canopySpawn && (leaf.m_eType == eDebrisType::LEAF))
            || (CLeafSystem::sEnv.isFlying && CLeafSystem::bFlightCanopyBonus && canopySpawn));
        float scale = leaf.GetScale();
        eLeafState initialState = eLeafState::AIRBORNE;

        float surfaceChance = CLeafSystem::sEnv.camUnderwater ? 0.15f : 0.45f;
        bool spawnOnWaterSurface = !CLeafSystem::sEnv.isFlying && leaf.m_bOverWater && leaf.m_Phys.canFloatOnWater && (HashToFloat01(leaf.m_nRngState) < surfaceChance);

        if (!isCoveredLocation && CLeafSystem::sEnv.isFlying) {
            if (!allowHighSpawn || CLeafSystem::sEnv.flightKeepRatio <= 0.01f || HashToFloat01(leaf.m_nRngState) > CLeafSystem::sEnv.flightKeepRatio) {
                leaf.m_vecPos = CVector(rx, ry, -9999.0f);
                CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
                return;
            }
            float surfaceBaseZ = (hasWater && waterZ > leaf.m_fGroundZ) ? waterZ : leaf.m_fGroundZ;
            float flightCanopyCeiling = CLeafSystem::fSpawnHeight + 8.0f;
            rz = surfaceBaseZ + 4.5f + HashToFloat01(leaf.m_nRngState) * (flightCanopyCeiling - 4.5f);
            leaf.m_vecVel = CVector(
                CWindSystem::vecActiveWindForce.x * (0.02f + HashToFloat01(leaf.m_nRngState) * 0.03f),
                CWindSystem::vecActiveWindForce.y * (0.02f + HashToFloat01(leaf.m_nRngState) * 0.03f),
                -0.25f + HashToFloat01(leaf.m_nRngState) * 0.30f
            );
            leaf.m_bCanopyDrift = true;
            initialState = eLeafState::AIRBORNE;
        }
        else if (spawnOnWaterSurface) {
            rz = waterZ + 0.03f;
            leaf.m_vecUp = CVector(0.0f, 0.0f, 1.0f);
            initialState = eLeafState::WATER_DRIFT;
        }
        else if (leaf.m_bOverWater) {
            leaf.m_nShade = static_cast<unsigned char>(leaf.m_nShade * 0.80f);
            if (ground.vecNormal.z >= kSlope45CosThreshold) {
                rz = leaf.m_fGroundZ;
                leaf.m_vecUp = ground.vecNormal;
                CVector right = VecCross(leaf.m_vecForward, leaf.m_vecUp);
                FastVecNormalize(right);
                leaf.m_vecForward = VecCross(leaf.m_vecUp, right);
                initialState = eLeafState::DORMANT_GROUND;
            }
            else {
                rz = leaf.m_fGroundZ + 0.15f;
                initialState = eLeafState::AIRBORNE;
            }
        }
        else if (leaf.m_eType == eDebrisType::TUMBLEWEED) {
            rz = leaf.m_fGroundZ + scale * 0.7f;
            leaf.m_vecVel = CVector(CWindSystem::vecActiveWindForce.x * 0.14f, CWindSystem::vecActiveWindForce.y * 0.14f, 0.0f);
            initialState = eLeafState::AIRBORNE;
        }
        else if (leaf.m_eType == eDebrisType::POLLEN_DUST) {
            rz = leaf.m_fGroundZ + 0.06f + HashToFloat01(leaf.m_nRngState) * 0.39f;
            leaf.m_vecVel = CVector(CWindSystem::vecActiveWindForce.x * 0.04f, CWindSystem::vecActiveWindForce.y * 0.04f, 0.0f);
            initialState = eLeafState::AIRBORNE;
        }
        else if (leaf.m_eType == eDebrisType::INSECT) {
            rz = leaf.m_fGroundZ + 0.45f + HashToFloat01(leaf.m_nRngState) * 1.10f;
            float ang = HashToFloat01(leaf.m_nRngState) * 6.283185f;
            leaf.m_vecVel = CVector(FastCos(ang) * 0.8f, FastSin(ang) * 0.8f, 0.0f);
            initialState = eLeafState::AIRBORNE;
        }
        else if (allowHighSpawn) {
            rz = leaf.m_fGroundZ + 4.5f + HashToFloat01(leaf.m_nRngState) * (CLeafSystem::fSpawnHeight - 4.5f);
            leaf.m_vecVel = CVector(
                CWindSystem::vecActiveWindForce.x * (0.02f + HashToFloat01(leaf.m_nRngState) * 0.03f),
                CWindSystem::vecActiveWindForce.y * (0.02f + HashToFloat01(leaf.m_nRngState) * 0.03f),
                -0.2f + HashToFloat01(leaf.m_nRngState) * 0.3f
            );
            leaf.m_bCanopyDrift = true;
            initialState = eLeafState::AIRBORNE;
        }
        else if ((snapToGround || isCoveredLocation) && ground.vecNormal.z >= kSlope45CosThreshold) {
            // Converted canopy leaves in covered areas snap onto the floor so vehicle drafts can still lift them
            rz = leaf.m_fGroundZ;
            leaf.m_vecUp = ground.vecNormal;
            CVector right = VecCross(leaf.m_vecForward, leaf.m_vecUp);
            FastVecNormalize(right);
            leaf.m_vecForward = VecCross(leaf.m_vecUp, right);
            initialState = eLeafState::DORMANT_GROUND;
        }
        else {
            rz = leaf.m_fGroundZ + 0.1f;
            if (ground.vecNormal.z < kSlope45CosThreshold && leaf.m_eType != eDebrisType::INSECT) {
                leaf.m_vecVel = ground.vecNormal * 1.4f;
            }
            initialState = eLeafState::AIRBORNE;
        }

        leaf.m_vecPos = CVector(rx, ry, rz);
        leaf.m_fLastSampleX = rx;
        leaf.m_fLastSampleY = ry;
        CLeafSystem::SetLeafState(index, initialState);
    }
    else {
        leaf.m_bOverWater = hasWater;

        if (!hasValidType) {
            leaf.m_vecPos = CVector(rx, ry, -9999.0f);
            leaf.m_fLastSampleX = rx;
            leaf.m_fLastSampleY = ry;
            CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
            return;
        }

        if (leaf.m_eType == eDebrisType::INSECT) {
            if (!ResolveCoveredOrWaterInsect(leaf, biome, 0)) {
                leaf.m_vecPos = CVector(rx, ry, -9999.0f);
                leaf.m_fLastSampleX = rx;
                leaf.m_fLastSampleY = ry;
                CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
                return;
            }
        }

        eLeafState initialState = eLeafState::AIRBORNE;
        if (hasWater && leaf.m_Phys.canFloatOnWater) {
            leaf.m_fGroundZ = waterZ + 0.03f;
            rz = leaf.m_fGroundZ;
            initialState = eLeafState::WATER_DRIFT;
        }
        else if (hasWater) {
            leaf.m_fGroundZ = waterZ - 45.0f;
            rz = waterZ - (0.3f + HashToFloat01(leaf.m_nRngState) * 4.0f);
            initialState = eLeafState::AIRBORNE;
        }
        else {
            leaf.m_vecPos = CVector(rx, ry, -9999.0f);
            leaf.m_fLastSampleX = rx;
            leaf.m_fLastSampleY = ry;
            CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
            return;
        }

        leaf.m_vecPos = CVector(rx, ry, rz);
        leaf.m_fLastSampleX = rx;
        leaf.m_fLastSampleY = ry;
        CLeafSystem::SetLeafState(index, initialState);
    }
}

void CLeafSpawner::Respawn(CLeaf& leaf, const CVector& playerPos, int index, const CVector& activeWindVec, float currentTime) {
    float range = (leaf.m_eType == eDebrisType::TUMBLEWEED) ? (CLeafSystem::fPositionRange * 2.0f) : CLeafSystem::fPositionRange;
    float dx = leaf.m_vecPos.x - playerPos.x;
    float dy = leaf.m_vecPos.y - playerPos.y;

    float newX = 0.0f, newY = 0.0f;
    GenerateBalancedSpawnXY(playerPos, index, leaf.m_nRngState, newX, newY, leaf.m_nClusterId);

    if (dx > range && newX > playerPos.x + range * 0.5f) newX -= range;
    else if (dx < -range && newX < playerPos.x - range * 0.5f) newX += range;

    if (dy > range && newY > playerPos.y + range * 0.5f) newY -= range;
    else if (dy < -range && newY < playerPos.y - range * 0.5f) newY += range;

    eBiomeZone biome = CSurfaceScanner::DetectBiome(CVector(newX, newY, playerPos.z));
    bool canopySpawn = false;
    bool hasValidType = AssignTypeInternal(leaf, biome, 0, leaf.m_bIsTreeLeaf, canopySpawn);

    if (hasValidType && leaf.m_eType == eDebrisType::TUMBLEWEED) {
        GenerateDonutOuterSpawnXY(playerPos, leaf.m_nRngState, newX, newY);
    }

    leaf.m_vecPos.x = newX;
    leaf.m_vecPos.y = newY;
    leaf.m_fLastSampleX = newX;
    leaf.m_fLastSampleY = newY;
    leaf.m_fLastSampleTime = currentTime;
    leaf.m_pAttachedEntity = nullptr;
    leaf.m_fAttachRemainingTime = 0.0f;
    leaf.m_nAttachBoneId = -1;
    leaf.m_bAttachedToVehicle = false;

    leaf.m_fLastTriggerTime = currentTime - 0.5f;
    leaf.m_vecActivationImpulse = CVector(0.0f, 0.0f, 0.0f);
    leaf.m_fActivationEaseTimer = 0.0f;
    leaf.m_fActivationEaseDuration = 0.0f;
    leaf.m_bCanopyDrift = false;
    leaf.m_bOverWater = false;
    leaf.m_nLastColorFrame = 0xFFFFFFFFu;
    leaf.m_fFadeAlpha = 0.0f;
    leaf.m_bFadingOut = false;

    float speedScale = ClampFloat(1.0f + (CLeafSystem::fCamHorizSpeed * 0.14f), 1.0f, 4.5f);
    float effFadeIn = CLeafSystem::fFadeInDuration / speedScale;
    leaf.m_fFadeSpeed = (effFadeIn > 0.05f) ? (1.0f / effFadeIn) : 20.0f;

    float waterZ = 0.0f;
    bool hasWater = QueryWaterHeightLocal(newX, newY, playerPos.z, waterZ);

    GroundSampleResult ground;
    bool sampledOverWater = false;
    bool sampledHasCeiling = false;
    if (SampleSpawnGroundCached(newX, newY, playerPos.z, hasWater, waterZ, currentTime, false, ground, sampledOverWater, sampledHasCeiling)) {
        leaf.m_bOverWater = sampledOverWater;
        leaf.m_fGroundZ = ground.fGroundZ + (leaf.m_bOverWater ? kUnderwaterGroundZPadding : kGroundZPadding);
        leaf.m_nShade = static_cast<unsigned char>(ground.fShade01 * 255.0f);
        leaf.SetGroundNormal(ground.vecNormal);

        if (!hasValidType || leaf.m_eType != eDebrisType::TUMBLEWEED) {
            hasValidType = AssignTypeInternal(leaf, biome, ground.nSurfaceType, leaf.m_bIsTreeLeaf, canopySpawn);
            if (!hasValidType) {
                leaf.m_vecPos.z = -9999.0f;
                CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
                return;
            }
            if (leaf.m_eType == eDebrisType::TUMBLEWEED) {
                GenerateDonutOuterSpawnXY(playerPos, leaf.m_nRngState, newX, newY);
                leaf.m_vecPos.x = newX;
                leaf.m_vecPos.y = newY;
                leaf.m_fLastSampleX = newX;
                leaf.m_fLastSampleY = newY;
                hasWater = QueryWaterHeightLocal(newX, newY, playerPos.z, waterZ);
                if (SampleSpawnGroundCached(newX, newY, playerPos.z, hasWater, waterZ, currentTime, false, ground, sampledOverWater, sampledHasCeiling)) {
                    leaf.m_bOverWater = sampledOverWater;
                    leaf.m_fGroundZ = ground.fGroundZ + (leaf.m_bOverWater ? kUnderwaterGroundZPadding : kGroundZPadding);
                    leaf.m_nShade = static_cast<unsigned char>(ground.fShade01 * 255.0f);
                    leaf.SetGroundNormal(ground.vecNormal);
                }
            }
        }

        bool isCoveredLocation = CLeafSystem::bIsCamCovered || sampledHasCeiling;

        if (leaf.m_eType == eDebrisType::INSECT && (leaf.m_bOverWater || isCoveredLocation)) {
            if (!ResolveCoveredOrWaterInsect(leaf, biome, ground.nSurfaceType)) {
                leaf.m_vecPos.z = -9999.0f;
                CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
                return;
            }
            canopySpawn = false;
        }

        // Disable overhead canopy air-spawns inside tunnels, underpasses, and covered parking garages
        bool allowHighSpawn = !isCoveredLocation &&
            (((biome != eBiomeZone::DESERT) && canopySpawn && (leaf.m_eType == eDebrisType::LEAF))
            || (CLeafSystem::sEnv.isFlying && CLeafSystem::bFlightCanopyBonus && canopySpawn));
        float scale = leaf.GetScale();

        float surfaceChance = CLeafSystem::sEnv.camUnderwater ? 0.15f : 0.45f;
        bool spawnOnWaterSurface = !CLeafSystem::sEnv.isFlying && leaf.m_bOverWater && leaf.m_Phys.canFloatOnWater && (HashToFloat01(leaf.m_nRngState) < surfaceChance);

        if (!isCoveredLocation && CLeafSystem::sEnv.isFlying) {
            if (!allowHighSpawn || CLeafSystem::sEnv.flightKeepRatio <= 0.01f || HashToFloat01(leaf.m_nRngState) > CLeafSystem::sEnv.flightKeepRatio) {
                leaf.m_vecPos.z = -9999.0f;
                CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
                return;
            }
            float surfaceBaseZ = (hasWater && waterZ > leaf.m_fGroundZ) ? waterZ : leaf.m_fGroundZ;
            float flightCanopyCeiling = CLeafSystem::fSpawnHeight + 8.0f;
            leaf.m_vecPos.z = surfaceBaseZ + 4.5f + HashToFloat01(leaf.m_nRngState) * (flightCanopyCeiling - 4.5f);
            leaf.m_vecVel = CVector(
                activeWindVec.x * (0.02f + HashToFloat01(leaf.m_nRngState) * 0.04f),
                activeWindVec.y * (0.02f + HashToFloat01(leaf.m_nRngState) * 0.04f),
                -0.25f + HashToFloat01(leaf.m_nRngState) * 0.30f
            );
            leaf.m_bCanopyDrift = true;
            CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        }
        else if (spawnOnWaterSurface) {
            leaf.m_vecPos.z = waterZ + 0.03f;
            leaf.m_vecVel = CVector(activeWindVec.x * 0.035f, activeWindVec.y * 0.035f, 0.0f);
            leaf.m_vecUp = CVector(0.0f, 0.0f, 1.0f);
            CLeafSystem::SetLeafState(index, eLeafState::WATER_DRIFT);
        }
        else if (leaf.m_bOverWater) {
            leaf.m_nShade = static_cast<unsigned char>(leaf.m_nShade * 0.80f);
            if (ground.vecNormal.z >= kSlope45CosThreshold) {
                leaf.m_vecPos.z = leaf.m_fGroundZ;
                leaf.m_vecVel = CVector(0.0f, 0.0f, 0.0f);
                leaf.m_vecUp = ground.vecNormal;
                leaf.AlignToNormal(ground.vecNormal, 1.0f);
                CLeafSystem::SetLeafState(index, eLeafState::DORMANT_GROUND);
            }
            else {
                leaf.m_vecPos.z = leaf.m_fGroundZ + 0.15f;
                leaf.m_vecVel = CVector(0.0f, 0.0f, -0.35f);
                CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
            }
        }
        else if (leaf.m_eType == eDebrisType::TUMBLEWEED) {
            leaf.m_vecPos.z = leaf.m_fGroundZ + scale * 0.7f;
            leaf.m_vecVel = CVector(activeWindVec.x * 0.14f, activeWindVec.y * 0.14f, 0.0f);
            CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        }
        else if (leaf.m_eType == eDebrisType::POLLEN_DUST) {
            leaf.m_vecPos.z = leaf.m_fGroundZ + 0.06f + HashToFloat01(leaf.m_nRngState) * 0.39f;
            leaf.m_vecVel = CVector(activeWindVec.x * 0.04f, activeWindVec.y * 0.04f, 0.0f);
            CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        }
        else if (leaf.m_eType == eDebrisType::INSECT) {
            leaf.m_vecPos.z = leaf.m_fGroundZ + 0.45f + HashToFloat01(leaf.m_nRngState) * 1.10f;
            float ang = HashToFloat01(leaf.m_nRngState) * 6.283185f;
            leaf.m_vecVel = CVector(FastCos(ang) * 0.8f, FastSin(ang) * 0.8f, 0.0f);
            CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        }
        else if (allowHighSpawn) {
            leaf.m_vecPos.z = leaf.m_fGroundZ + 5.0f + HashToFloat01(leaf.m_nRngState) * (CLeafSystem::fSpawnHeight - 5.0f);
            leaf.m_vecVel = CVector(
                activeWindVec.x * (0.02f + HashToFloat01(leaf.m_nRngState) * 0.04f),
                activeWindVec.y * (0.02f + HashToFloat01(leaf.m_nRngState) * 0.04f),
                -0.2f + HashToFloat01(leaf.m_nRngState) * 0.35f
            );
            leaf.m_bCanopyDrift = true;
            CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        }
        else if (ground.vecNormal.z < kSlope45CosThreshold) {
            leaf.m_vecPos.z = leaf.m_fGroundZ + 0.08f;
            leaf.m_vecVel = ground.vecNormal * 1.4f;
            CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        }
        else {
            // Converted canopy leaves in covered areas snap onto the floor so vehicle drafts can still lift them
            leaf.m_vecPos.z = leaf.m_fGroundZ;
            leaf.m_vecVel = CVector(0.0f, 0.0f, 0.0f);
            leaf.m_vecUp = ground.vecNormal;
            leaf.AlignToNormal(ground.vecNormal, 1.0f);
            CLeafSystem::SetLeafState(index, eLeafState::DORMANT_GROUND);
        }
    }
    else {
        leaf.m_bOverWater = hasWater;

        if (!hasValidType) {
            leaf.m_vecPos.z = -9999.0f;
            CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
            return;
        }

        if (leaf.m_eType == eDebrisType::INSECT) {
            if (!ResolveCoveredOrWaterInsect(leaf, biome, 0)) {
                leaf.m_vecPos.z = -9999.0f;
                CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
                return;
            }
        }

        if (hasWater && leaf.m_Phys.canFloatOnWater) {
            leaf.m_fGroundZ = waterZ + 0.03f;
            leaf.m_vecPos.z = leaf.m_fGroundZ;
            leaf.m_vecVel = CVector(activeWindVec.x * 0.035f, activeWindVec.y * 0.035f, 0.0f);
            leaf.m_vecUp = CVector(0.0f, 0.0f, 1.0f);
            CLeafSystem::SetLeafState(index, eLeafState::WATER_DRIFT);
        }
        else if (hasWater) {
            leaf.m_fGroundZ = waterZ - 45.0f;
            leaf.m_vecPos.z = waterZ - (0.3f + HashToFloat01(leaf.m_nRngState) * 4.0f);
            leaf.m_vecVel = CVector(0.0f, 0.0f, -0.35f);
            CLeafSystem::SetLeafState(index, eLeafState::AIRBORNE);
        }
        else {
            leaf.m_vecPos.z = -9999.0f;
            CLeafSystem::SetLeafState(index, eLeafState::INACTIVE_RESPAWN);
        }
    }
}
