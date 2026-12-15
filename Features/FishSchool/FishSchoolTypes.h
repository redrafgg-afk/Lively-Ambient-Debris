#pragma once
#include "CVector.h"
#include "RenderWare.h"
#include <cstdint>

constexpr int FISH_SCHOOL_COUNT = 3;
constexpr int MAX_FISH_PER_SCHOOL = 50;
constexpr int MAX_TOTAL_FISH = FISH_SCHOOL_COUNT * MAX_FISH_PER_SCHOOL;
constexpr int FISH_GRID_DIM = 16;
constexpr int FISH_GRID_MASK = FISH_GRID_DIM - 1;
constexpr int FISH_GRID_CELLS = FISH_GRID_DIM * FISH_GRID_DIM;
constexpr float FISH_GRID_INV_CELL = 1.0f / 8.0f;

enum class eSchoolMode : uint8_t {
    CRUISE_SWIRL = 0,
    SCATTER_PANIC = 1,
    VORTEX_SWIRL = 2,
    FEEDING_BALL = 3
};

enum class eSwimPattern : uint8_t {
    CIRCLE = 0,
    FIGURE_EIGHT = 1,
    RACETRACK = 2
};

enum class eFishRenderBackend : uint8_t {
    RW_IM3D_TEXTURED = 0,
    RW_IM3D_SOLID = 1,
    DIRECT_D3D9_SOLID = 2
};

enum class eFishLifePhase : uint8_t {
    SPAWNING = 0,
    ACTIVE = 1,
    DESPAWNING = 2,
    DEAD = 3
};

enum class eSchoolArchetype : uint8_t {
    PELAGIC_BAITFISH = 0,
    COASTAL_CRUISER = 1,
    DEEP_PELAGIC = 2
};

struct FishSchoolConfigData {
    bool enabled = true;
    int fishPerSchool = 45;
    int totalFishCount = 135;
    int activeSchoolCount = 3;

    // Open-sea water & depth validation thresholds
    float minOpenSeaDepth = 8.5f;
    float surfaceMargin = 0.65f;
    float seabedMargin = 1.50f;

    // Wide, uncrowded 3D shoal envelope
    float boundsRadius = 60.0f;
    float fishSpacing = 3.30f;
    float schoolHalfLength = 32.0f;
    float schoolFrontHalfWidth = 9.0f;
    float schoolRearHalfWidth = 20.0f;
    float schoolHalfHeight = 5.6f;
    float formationSpring = 1.15f;
    float groupUnity = 1.32f;

    float breathe = 0.26f;
    float sway = 0.34f;
    float dartChance = 0.055f;

    // Swimming kinematics
    float minSpeed = 2.0f;
    float maxSpeed = 5.2f;
    float steerForce = 7.0f;

    float perception = 9.5f;
    float separationDistance = 3.05f;
    float separationWeight = 3.10f;
    float alignmentWeight = 1.15f;
    float cohesionWeight = 0.30f;
    float wanderWeight = 0.48f;
    float swirlWeight = 1.00f;

    eSwimPattern swimPattern = eSwimPattern::FIGURE_EIGHT;
    float swirlRadius = 24.0f;
    float swirlSpeed = 0.19f;

    float currentInfluence = 0.25f;
    float bodyLength = 0.92f;
    float bodyWidth = 0.24f;
    float maxJumpHeight = 2.65f;

    float panicDuration = 4.5f;
    float panicSpeedBoost = 1.75f;
    float bankAmount = 34.0f;
    float tailVariation = 0.26f;

    // Close-range 200m simulation & roaming envelope
    float simulationDistance = 200.0f;
    float maxRenderDistanceAboveWater = 175.0f;
    float maxRenderDistanceUnderwater = 110.0f;
    float lodSwitchDistance = 48.0f;
    float roamSpeed = 2.6f;
};

struct FishAgent {
    CVector pos{ 0.0f, 0.0f, -4.0f };
    CVector vel{ 0.0f, 0.0f, 0.0f };
    CVector panicOrigin{ 0.0f, 0.0f, -4.0f };

    eFishLifePhase lifePhase = eFishLifePhase::DEAD;
    float alpha = 0.0f;
    float fadeSpeed = 0.50f;

    // Normalized local slot coordinates inside the 3D school [-1, 1]
    float slotLong = 0.0f;
    float slotLat = 0.0f;
    float slotVert = 0.0f;
    float slotPhase = 0.0f;

    bool isStartled = false;
    bool isBreaching = false;
    bool wasAboveWater = false;
    float fleeTimer = 0.0f;
    float breachCooldown = 4.0f;
    float breachExitVz = 0.0f;

    float sizeScale = 1.0f;
    float personality = 1.0f;
    float tailTempo = 1.0f;
    float wanderSeed = 0.0f;
    float bankDeg = 0.0f;
    float pitchDeg = 0.0f;
    float yawDeg = 0.0f;

    float dartTimer = 3.0f;
    float swimPhase = 0.0f;
};
