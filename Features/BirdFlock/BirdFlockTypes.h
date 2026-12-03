#pragma once
#include "CVector.h"
#include "RenderWare.h"
#include <cstdint>

constexpr int BIRD_FLOCK_COUNT = 3;
constexpr int MAX_BIRDS_PER_FLOCK = 50;
constexpr int MAX_TOTAL_BIRDS = BIRD_FLOCK_COUNT * MAX_BIRDS_PER_FLOCK;
constexpr int BIRD_GRID_DIM = 16;
constexpr int BIRD_GRID_MASK = BIRD_GRID_DIM - 1;
constexpr int BIRD_GRID_CELLS = BIRD_GRID_DIM * BIRD_GRID_DIM;
constexpr float BIRD_GRID_INV_CELL = 1.0f / 9.0f;

enum class eFlockMode : uint8_t {
    CALM_SWIRL = 0,
    PANIC = 1,
    DIVE_ATTACK = 2,
    HOVER = 3
};

enum class eSwirlPattern : uint8_t {
    CIRCLE = 0,
    FIGURE_EIGHT = 1,
    RACETRACK = 2
};

enum class eBirdRenderBackend : uint8_t {
    RW_IM3D_TEXTURED = 0,
    RW_IM3D_SOLID = 1,
    DIRECT_D3D9_SOLID = 2
};

enum class eBirdLifePhase : uint8_t {
    SPAWNING = 0,
    ACTIVE = 1,
    DESPAWNING = 2,
    DEAD = 3
};

enum class eFlockArchetype : uint8_t {
    URBAN_SOARER = 0,
    NATURE_GLIDER = 1,
    THERMAL_CRUISER = 2
};

struct BirdFlockConfigData {
    bool enabled = true;
    int birdsPerFlock = 46;
    int totalBirdCount = 138;
    int activeFlockCount = 3;

    float boundsRadius = 72.0f;
    float birdSpacing = 3.40f;

    // Dispersed Trapezoid Formation Dimensions
    float trapHalfLength = 26.0f;
    float trapFrontHalfWidth = 11.0f;
    float trapRearHalfWidth = 38.0f;
    float trapHalfHeight = 5.5f;
    float trapSpring = 0.95f;
    float groupUnity = 1.15f;

    float breathe = 0.25f;
    float sway = 0.35f;
    float twitch = 0.42f;
    float floorOffsetZ = 16.0f;
    float cloudCeilingZ = 166.0f;
    float cloudDeckZ = 152.0f;

    float minSpeed = 3.5f;
    float maxSpeed = 7.8f;
    float steerForce = 8.6f;

    float perception = 10.0f;
    float separationDistance = 2.85f;
    float separationWeight = 2.65f;
    float alignmentWeight = 0.85f;
    float cohesionWeight = 0.14f;
    float wanderWeight = 0.55f;
    float swirlWeight = 0.90f;

    eSwirlPattern swirlPattern = eSwirlPattern::FIGURE_EIGHT;
    float swirlRadius = 30.0f;
    float swirlSpeed = 0.16f;

    float drifterChance = 0.032f;
    float drifterTime = 5.5f;
    float windInfluence = 0.65f;
    float wingSpan = 1.28f;
    float bodyLength = 0.74f;

    float panicDuration = 5.2f;
    float panicSpeedBoost = 1.42f;

    float orbitRadius = 11.0f;
    int maxDivers = 3;
    float diveSpeedBoost = 1.48f;

    float bankAmount = 50.0f;
    float glideAmount = 0.32f;
    float flapVariation = 0.32f;

    float simulationDistance = 470.0f;
    float maxRenderDistance = 490.0f;
    float roamSpeed = 5.6f;
};

struct BirdAgent {
    CVector pos{ 0.0f, 0.0f, 0.0f };
    CVector vel{ 0.0f, 0.0f, 0.0f };
    CVector panicOrigin{ 0.0f, 0.0f, 0.0f };

    eBirdLifePhase lifePhase = eBirdLifePhase::SPAWNING;
    float alpha = 0.02f;
    float fadeSpeed = 0.42f;

    // Distributed coordinates inside the trapezoid formation [-1, 1]
    float slotLong = 0.0f;
    float slotLat = 0.0f;
    float slotVert = 0.0f;
    float slotPhase = 0.0f;

    bool isPursued = false;
    float fleeTimer = 0.0f;

    float personality = 1.0f;
    float flapTempo = 1.0f;
    float wanderSeed = 0.0f;
    float bankDeg = 0.0f;
    float pitchDeg = 0.0f;
    float yawDeg = 0.0f;

    float driftPhase = -999.0f;
    float driftFwd = 0.0f;
    float driftSide = 0.0f;
    float driftUp = 0.0f;

    bool diving = false;
    float diveCooldown = 5.0f;

    bool gliding = false;
    float glidePulse = 0.0f;
    float glideCooldown = 3.0f;

    float twitchTimer = 4.0f;
    float wingPhase = 0.0f;
    float headPitchOffset = 0.0f;
};
