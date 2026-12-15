#pragma once
#include "RenderWare.h"
#include "CVector.h"
#include <cstdint>

constexpr int MAX_LEAVES_LIMIT = 1500;
constexpr int CLUSTER_COUNT = 12;
constexpr int MAX_TRIGGER_PEDS_CAP = 12;
constexpr int MAX_TRIGGER_VEHS_CAP = 10;

// Uniform Spatial Grid Configuration (16x16 cells covering local player bubble)
constexpr int SPATIAL_GRID_DIM = 16;
constexpr int SPATIAL_GRID_CELLS = SPATIAL_GRID_DIM * SPATIAL_GRID_DIM;
constexpr float SPATIAL_CELL_SIZE = 6.0f;
constexpr float SPATIAL_INV_CELL_SIZE = 1.0f / SPATIAL_CELL_SIZE;

// Default Surface & Physics Thresholds
constexpr float kSlope45CosThreshold = 0.70710678f;
constexpr float kGroundZPadding = 0.062f;
constexpr float kUnderwaterGroundZPadding = 0.095f;

enum class eLeafState : unsigned char {
    DORMANT_GROUND = 0,
    AIRBORNE = 1,
    WATER_DRIFT = 2,
    INACTIVE_RESPAWN = 3,
    ATTACHED_ENTITY = 4
};

enum class eDebrisType : unsigned char {
    LEAF = 0,
    NEWSPAPER = 1,
    PLASTIC_BAG = 2,
    CAN_CAP = 3,
    GRAVEL_BRICK = 4,
    CIGARETTE_NAIL = 5,
    GLASS_SHARD = 6,
    FEATHER = 7,
    TUMBLEWEED = 8,
    INSECT = 9,
    POLLEN_DUST = 10
};

enum class eInsectVariant : unsigned char {
    MOTH_BUTTERFLY = 0, // Slot 11
    FIREFLY = 1,        // Slot 13
    DRAGONFLY = 2,      // Slot 14
    BEETLE_GNAT = 3     // Slot 15
};

enum class eRenderLOD : unsigned char {
    NEAR_FULL = 0,      // 0 - 12m: full 3D geometry & dynamic lighting
    MID_REDUCED = 1,    // 12 - 22m: reduced geometry & ambient+sun lighting
    FAR_BILLBOARD = 2   // 22m+: single billboard quad & cached ambient lighting
};

struct LeafTriggerSource {
    CVector pos;
    CVector moveDir;
    float speed;
    float radius;
    float force;
    float chance;
    bool isAircraftRotor;
};

struct ActiveExplosionWave {
    CVector pos;
    float radius;
    float radSq;
    float power;
    float upLift;
};

struct CachedHeadlight {
    CVector pos;
    CVector fwd;
    int cellX;
    int cellY;
};

// Precomputed physics & visual traits per particle
struct LeafPhysicsProps {
    float mass;
    float invMass;
    float gravityFallMult;
    float gravityRiseMult;
    float dragMult;
    float windLiftMult;
    float freqMult;
    float ampMult;
    float flapSpeed;
    float baseHoverZ;
    bool canFloatOnWater;
    bool isCutoutAlpha;
    bool useBillboard;
};

// Spatial Ground Sample Cache per cell
struct GroundSpatialCacheEntry {
    float groundZ;
    CVector normal;
    unsigned char shade;
    unsigned char surfaceType;
    bool overWater;
    bool hasCeiling;
    float timestamp;
    int worldCellX;
    int worldCellY;
};

// Visible particle entry generated during Visibility Pass
struct VisibleParticleEntry {
    int leafIndex;
    float distSq;
    float scale;
    float submergedDepth;
    eRenderLOD lod;
    bool isSubmerged;
};

// Customizable percentage weights for all 11 debris types per location
struct DebrisSpawnWeights {
    float weights[11]; // Indexed by eDebrisType (0..10)
};

// Shared per-frame environment snapshot used across Spawner, Physics, and Renderer
struct LeafEnvironmentState {
    bool camUnderwater = false;
    bool camHasWater = false;
    float camWaterZ = 0.0f;
    float camAltAboveGround = 0.0f;
    bool isFlying = false;
    float flightKeepRatio = 1.0f;
    bool isNightOrDusk = false;
    bool isWetWeather = false;
    CVector playerPosCache = CVector(0.0f, 0.0f, 0.0f);
};
