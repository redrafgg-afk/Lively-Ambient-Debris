#pragma once
#include "BirdFlockTypes.h"
#include <vector>
#include <array>
#include <cstdint>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>

class CPed;

class CBirdFlockSystem {
public:
    static BirdFlockConfigData sConfig;
    static int nBirdsPerFlock;
    static bool bInitialized;
    static bool bSuppressed;

    static void SaveDefaultConfig(void* filePtr);
    static void LoadConfig(const char* iniPath);
    static void Init(const char* iniPath);
    static void Shutdown();
    static void Update(float dt);
    static void Render();

    static void SetMode(eFlockMode newMode);
    static eFlockMode GetMode();
    static void CycleRenderBackend();
    static eBirdRenderBackend GetRenderBackend();

    static void SummonInFrontOfCamera(float distanceMeters = 46.0f);
    static void TriggerPanic(const CVector& sourcePos);
    static void SpawnAllFlocks(const CVector& anchorPos);
    static void DespawnAllFlocks();
    static int GetActiveBirdCount();

private:
    struct DX9BirdVertex {
        float x, y, z;
        uint32_t color;
    };

    struct FlockUnit {
        eFlockArchetype archetype = eFlockArchetype::URBAN_SOARER;
        eFlockMode mode = eFlockMode::CALM_SWIRL;
        eFlockMode lastMode = eFlockMode::CALM_SWIRL;
        eSwirlPattern swirlPattern = eSwirlPattern::FIGURE_EIGHT;

        std::vector<BirdAgent> birds;
        uint32_t gridGen = 0;
        std::array<uint32_t, BIRD_GRID_CELLS> gridStamp{};
        std::array<int, BIRD_GRID_CELLS> gridHead{};
        std::array<int, MAX_BIRDS_PER_FLOCK> gridNext{};

        int targetBirdCount = 46;
        float spawnAccumulator = 0.0f;
        float spawnRatePerSec = 9.0f;

        CVector anchor{ 0.0f, 0.0f, 45.0f };
        CVector home{ 0.0f, 0.0f, 45.0f };
        CVector poiTarget{ 0.0f, 0.0f, 45.0f };
        CVector diveTarget{ 0.0f, 0.0f, 15.0f };
        CVector panicPoint{ 0.0f, 0.0f, 20.0f };
        CVector centroid{ 0.0f, 0.0f, 45.0f };
        CVector blobTarget{ 0.0f, 0.0f, 45.0f };
        CVector swirlPoint{ 0.0f, 0.0f, 45.0f };
        CVector arriveDir{ 1.0f, 0.0f, 0.0f };
        CVector headingDir{ 1.0f, 0.0f, 0.0f };
        CVector lastAvgVel{ 5.0f, 0.0f, 0.0f };

        CVector cachedFwdAxis{ 1.0f, 0.0f, 0.0f };
        CVector cachedSideAxis{ 0.0f, 1.0f, 0.0f };
        CVector cachedAvgTravelDir{ 1.0f, 0.0f, 0.0f };
        float cachedAvgSpeedSq = 0.0f;

        float localGroundZ = 0.0f;
        float preferredAltAboveGround = 34.0f;
        float swirlRadius = 28.0f;
        float swirlSpeed = 0.16f;

        float panicTimer = 0.0f;
        float formationScaleLive = 1.0f;
        float modeAutoTimer = 20.0f;
        float patternAutoTimer = 24.0f;
        float poiInterestTimer = 25.0f;
        int activeDivers = 0;
        uint32_t stepSkipCounter = 0;
        bool initialized = false;
    };

    struct FrameCache {
        uint32_t frameId = 0xFFFFFFFFu;
        bool hasCameraWindow = false;
        CPed* player = nullptr;
        CVector playerPos{ 0.0f, 0.0f, 0.0f };
        CVector playerVel{ 0.0f, 0.0f, 0.0f };
        bool hasPlayer = false;
        bool isPlayerAirborne = false;
        bool isPlayerAttacking = false;

        CVector camPos{ 0.0f, 0.0f, 0.0f };
        CVector camFwd{ 0.0f, 1.0f, 0.0f };
        CVector camRight{ 1.0f, 0.0f, 0.0f };
        CVector camUp{ 0.0f, 0.0f, 1.0f };
        float tanHalfFovX = 1.32f;
        float tanHalfFovY = 0.85f;
    };

    struct WorldSenseCache {
        bool badWeather = false;
        bool isNight = false;
        bool playerHostileWanted = false;

        uint8_t skyFogR = 165;
        uint8_t skyFogG = 185;
        uint8_t skyFogB = 205;

        float lightR = 1.0f;
        float lightG = 1.0f;
        float lightB = 1.0f;

        CVector sharedWind2D{ 0.0f, 0.0f, 0.0f };

        CVector crowdHotspot{ 0.0f, 0.0f, 0.0f };
        bool hasCrowdHotspot = false;

        CVector threatPos{ 0.0f, 0.0f, 0.0f };
        float threatRadiusSq = 0.0f;
        uint32_t threatSerial = 0;

        CVector shotOrigin{ 0.0f, 0.0f, 0.0f };
        CVector shotDir{ 0.0f, 1.0f, 0.0f };
        uint32_t shotSerial = 0;
    };

    struct StepBatchCache {
        float perceptionSq = 100.0f;
        float sepDistSq = 8.1225f;
        float boundsRadiusSq = 5184.0f;
        float homeGuardRadius = 68.4f;
        float homeGuardRadiusSq = 4678.56f;
        float maxScatterRadiusSq = 9032.6016f;
        float panicDetectRadiusSq = 10899.36f;
        float simulationDistanceSq = 220900.0f;
        float flockBoundR = 147.0f;
        float invSpeedSpan = 1.0f / 4.3f;
        float invSteerForce = 1.0f / 8.6f;
        float divePulloutDistSq = 17.4724f;
    };

    struct MeshBatchParams {
        float baseHalfSpan = 0.64f;
        float baseHalfLen = 0.37f;
        float bodyR = 62.0f, bodyG = 66.0f, bodyB = 74.0f, bodyA = 235.0f;
        float wingR = 46.0f, wingG = 50.0f, wingB = 58.0f, wingA = 235.0f;
        float tipR  = 30.0f, tipG  = 33.0f, tipB  = 40.0f, tipA  = 230.0f;
        float fogR = 165.0f, fogG = 185.0f, fogB = 205.0f;
        float nearFadeInvSpan = 1.0f / 4.3f;
        float farFadeStart = 333.2f;
        float farFadeInvSpan = 1.0f / 156.8f;
        float fogDistInvSpan = 1.0f / 405.8f;
        float cloudAltStart = 138.0f;
        float cloudAltInvSpan = 1.0f / 28.0f;
    };

    static eBirdRenderBackend sBackendMode;
    static std::array<FlockUnit, BIRD_FLOCK_COUNT> sFlocks;
    static std::vector<RwIm3DVertex> sVertexBuffer;
    static std::vector<DX9BirdVertex> sDx9VertexBuffer;
    static std::array<unsigned int, 16> sPrevExplosionCounter;

    static FrameCache sFrameCache;
    static WorldSenseCache sWorldSense;
    static StepBatchCache sStepCache;
    static MeshBatchParams sMeshParams;

    static RwTexture* pProcTexture;
    static RwRaster* pProcRaster;
    static RwRaster* pCachedProcRaster;

    static std::thread sWorkerThread;
    static std::mutex sWorkerMutex;
    static std::condition_variable sWorkerCv;
    static std::condition_variable sWorkerDoneCv;
    static bool bWorkerStop;
    static bool bWorkerHasJob;
    static float fWorkerJobDt;
    static uint32_t nWorkerJobFrame;
    static uint32_t nAsyncDispatchedFrame;
    static std::atomic<size_t> nReadyVertexCount;
    static std::atomic<bool> bAnyBirdFading;

    static uint32_t nLastSteppedFrame;
    static uint32_t nLastRenderedFrame;
    static uint32_t nLastSimTimeMs;
    static float fSimTime;

    static float fEnvPollTimer;
    static float fShotPollTimer;
    static float fExplosionPollTimer;
    static float fEntityPollTimer;
    static float fGroundProbeTimer;
    static int nProbeCursor;
    static uint32_t nLastAppliedThreatSerial;
    static uint32_t nLastAppliedShotSerial;
    static uint32_t nPrevPlayerTotalAmmo;
    static uint8_t nPrevPlayerWeaponSlot;

    static void ResetRuntimeState();
    static void ApplyConfiguredQuotas();
    static void StartAsyncWorker();
    static void StopAsyncWorker();
    static void WorkerThreadMain();
    static void DispatchAsyncStep(float dt, uint32_t curFrame);
    static void WaitForAsyncStep();

    static void CreateProceduralTexture();
    static void DestroyProceduralTexture();
    static void RefreshFrameCache(RwCamera* activeRwCam);
    static void PollWorldBackendStaggered(float dt);
    static CVector PickAttractivePoI(int flockIdx, const CVector& refPos);

    static void RefreshStepBatchCache();
    static void StepAllFlocksAndBuildMesh(float dt, uint32_t curFrame);
    static void InitializeFlockUnit(int flockIdx, const CVector& anchorPos, int immediateBirds);
    static void SpawnSingleBirdInFlock(FlockUnit& flock, const CVector& spawnCenter, bool immediateVisible);
    static void UpdateFlockLifecycleAndPoI(int flockIdx, float dt);
    static void BuildSpatialGrid(FlockUnit& flock);
    static void UpdateIndividualBird(FlockUnit& flock, size_t idx, float dt, const CVector& avgVel, const CVector& wind);
    static CVector ComputeBoidSteering(FlockUnit& flock, size_t idx, float dt, const CVector& avgVel, const CVector& wind, float& outPaceBoost);
    static void UpdateBirdKinematicsAndAnimation(FlockUnit& flock, BirdAgent& b, const CVector& steer, float paceBoost, float dt);

    static void PrepareMeshBatchParams();
    static void BuildBirdMesh(const BirdAgent& b, size_t vertexBirdIndex, float distToCam, float effectiveAlpha, float fogMix);
    static void RenderViaRwIm3D(size_t visibleCount);
    static void RenderViaDirectD3D9(size_t visibleCount);

    static float GetEffectiveCloudCeiling(float groundZ);
    static int GetGridBucket(float x, float y);
    static CVector NormSafe(const CVector& v, const CVector& fallback = CVector(1.0f, 0.0f, 0.0f));
    static float Dot(const CVector& a, const CVector& b);
    static CVector Cross(const CVector& a, const CVector& b);
    static float ValueNoise2D(float x, float y);
    static float RandRange(float minVal, float maxVal);
    static CVector ClampMag(const CVector& v, float maxLen);
};
