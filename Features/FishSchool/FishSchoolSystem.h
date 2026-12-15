#pragma once
#include "FishSchoolTypes.h"
#include <vector>
#include <array>
#include <cstdint>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>

class CPed;

class CFishSchoolSystem {
public:
    static FishSchoolConfigData sConfig;
    static int nFishPerSchool;
    static bool bInitialized;
    static bool bSuppressed;
    static bool bHasOpenSeaNearby;

    static void SaveDefaultConfig(void* filePtr);
    static void LoadConfig(const char* iniPath);
    static void Init(const char* iniPath);
    static void Shutdown();
    static void Update(float dt);
    static void Render();

    static void CycleRenderBackend();
    static eFishRenderBackend GetRenderBackend();
    static void TriggerScatter(const CVector& sourcePos);
    static int GetActiveFishCount();

private:
    struct DX9FishVertex {
        float x, y, z;
        uint32_t color;
    };

    struct SchoolUnit {
        eSchoolArchetype archetype = eSchoolArchetype::PELAGIC_BAITFISH;
        eSchoolMode mode = eSchoolMode::CRUISE_SWIRL;
        eSwimPattern swimPattern = eSwimPattern::FIGURE_EIGHT;

        // Stack-first inline pool to eliminate per-frame heap allocations
        std::array<FishAgent, MAX_FISH_PER_SCHOOL> fishPool{};
        int activeCount = 0;
        int deadCount = 0;
        int activeBreachCount = 0;
        uint32_t gcTickCounter = 0;

        uint32_t gridGen = 0;
        std::array<uint32_t, FISH_GRID_CELLS> gridStamp{};
        std::array<int, FISH_GRID_CELLS> gridHead{};
        std::array<int, MAX_FISH_PER_SCHOOL> gridNext{};

        int targetFishCount = 45;
        float spawnAccumulator = 0.0f;
        float spawnRatePerSec = 9.0f;

        CVector anchor{ 0.0f, 0.0f, -3.5f };
        CVector home{ 0.0f, 0.0f, -3.5f };
        CVector poiTarget{ 0.0f, 0.0f, -3.5f };
        CVector panicPoint{ 0.0f, 0.0f, -2.0f };
        CVector centroid{ 0.0f, 0.0f, -3.5f };
        CVector blobTarget{ 0.0f, 0.0f, -3.5f };
        CVector swirlPoint{ 0.0f, 0.0f, -3.5f };
        CVector arriveDir{ 1.0f, 0.0f, 0.0f };
        CVector headingDir{ 1.0f, 0.0f, 0.0f };
        CVector lastAvgVel{ 3.0f, 0.0f, 0.0f };

        CVector cachedFwdAxis{ 1.0f, 0.0f, 0.0f };
        CVector cachedSideAxis{ 0.0f, 1.0f, 0.0f };
        CVector cachedAvgTravelDir{ 1.0f, 0.0f, 0.0f };
        float cachedAvgSpeedSq = 0.0f;

        float localWaterZ = 0.0f;
        float localSeabedZ = -25.0f;
        float preferredDepthBelowSurface = 2.0f;
        float swirlRadius = 24.0f;
        float swirlSpeed = 0.19f;

        float panicTimer = 0.0f;
        float formationScaleLive = 1.0f;
        float modeAutoTimer = 18.0f;
        float patternAutoTimer = 24.0f;
        float poiInterestTimer = 28.0f;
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
        bool isPlayerInWater = false;
        bool isPlayerOnBoat = false;
        bool isCamUnderwater = false;

        CVector camPos{ 0.0f, 0.0f, 0.0f };
        CVector camFwd{ 0.0f, 1.0f, 0.0f };
        CVector camRight{ 1.0f, 0.0f, 0.0f };
        CVector camUp{ 0.0f, 0.0f, 1.0f };
        float tanHalfFovX = 1.32f;
        float tanHalfFovY = 0.85f;
    };

    struct WaterSenseCache {
        bool isNight = false;
        float lightR = 1.0f;
        float lightG = 1.0f;
        float lightB = 1.0f;

        float waterFogR = 32.0f;
        float waterFogG = 78.0f;
        float waterFogB = 88.0f;

        CVector current2D{ 0.0f, 0.0f, 0.0f };

        CVector threatPos{ 0.0f, 0.0f, 0.0f };
        float threatRadiusSq = 0.0f;
        uint32_t threatSerial = 0;

        CVector knownOpenSeaPos{ 0.0f, 0.0f, -3.5f };
        float knownWaterZ = 0.0f;
        float knownSeabedZ = -20.0f;
        bool hasValidOpenSeaAnchor = false;
    };

    struct StepBatchCache {
        float perceptionSq = 90.25f;
        float sepDistSq = 9.30f;
        float homeGuardRadiusSq = 3249.0f;
        float maxScatterRadiusSq = 6561.0f;
        float panicDetectRadiusSq = 7259.0f;
        float simulationDistanceSq = 40000.0f;
        float schoolBoundR = 92.0f;
        float invSpeedSpan = 1.0f / 3.2f;
        float invSteerForce = 1.0f / 7.0f;
        float lodSwitchDistSq = 2304.0f;
    };

    struct MeshBatchParams {
        float baseHalfLen = 0.46f;
        float baseHalfWidth = 0.12f;
        float dorsalR = 38.0f, dorsalG = 86.0f, dorsalB = 152.0f, dorsalA = 236.0f;
        float silverR = 208.0f, silverG = 222.0f, silverB = 232.0f, silverA = 236.0f;
        float goldR = 238.0f, goldG = 198.0f, goldB = 104.0f, goldA = 236.0f;
        float bellyR = 226.0f, bellyG = 238.0f, bellyB = 244.0f, bellyA = 230.0f;
        float waterFogR = 32.0f, waterFogG = 78.0f, waterFogB = 88.0f;
        float maxRenderDist = 175.0f;
        float nearFadeInvSpan = 1.0f / 2.2f;
        float farFadeStart = 105.0f;
        float farFadeInvSpan = 1.0f / 70.0f;
        float maxVisibleSubmergeDepth = 15.5f;
        float invSubmergeDepthSpan = 1.0f / 15.5f;
        bool isCamUnderwater = false;
    };

    static eFishRenderBackend sBackendMode;
    static std::array<SchoolUnit, FISH_SCHOOL_COUNT> sSchools;
    static std::vector<RwIm3DVertex> sVertexBuffer;
    static std::vector<DX9FishVertex> sDx9VertexBuffer;

    static FrameCache sFrameCache;
    static WaterSenseCache sWaterSense;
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
    static std::atomic<bool> bAnyFishFading;

    static uint32_t nLastSteppedFrame;
    static uint32_t nLastRenderedFrame;
    static uint32_t nLastSimTimeMs;
    static float fSimTime;

    // Low-priority staggered polling timers
    static float fDormantSeaScanTimer;
    static float fEnvPollTimer;
    static float fThreatPollTimer;
    static float fSeaProbeTimer;
    static int nSeaScanCursor;
    static int nSchoolProbeCursor;
    static uint32_t nLastAppliedThreatSerial;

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

    static bool IsPointOpenSea(float x, float y, float& outWaterZ, float& outSeabedZ);
    static bool IsAreaOpenSeaGuarded(float x, float y, float guardOffset, float& outWaterZ, float& outSeabedZ);
    static void PollDormantSeaDiscovery(float dt);
    static void PollWaterWorldStaggered(float dt);
    static CVector PickOpenSeaPoI(int schoolIdx, const CVector& refPos, float& outWaterZ, float& outSeabedZ);

    static void RefreshStepBatchCache();
    static void StepAllSchoolsAndBuildMesh(float dt, uint32_t curFrame);
    static void InitializeSchoolUnit(int schoolIdx, const CVector& anchorPos, float waterZ, float seabedZ, int immediateFish);
    static void SpawnSingleFishInSchool(SchoolUnit& school, const CVector& spawnCenter, bool immediateVisible);
    static void CompactDeadFishIfNeeded(SchoolUnit& school, bool forceSweep);
    static void UpdateSchoolLifecycleAndPoI(int schoolIdx, float dt, bool coarseLod);
    static void BuildSpatialGrid(SchoolUnit& school);
    static void UpdateIndividualFish(SchoolUnit& school, int idx, float dt, const CVector& avgVel, const CVector& current, bool coarseLod);
    static CVector ComputeBoidSteering(SchoolUnit& school, int idx, float dt, const CVector& avgVel, const CVector& current, bool coarseLod, float& outPaceBoost);
    static void UpdateFishKinematicsAndAnimation(SchoolUnit& school, FishAgent& f, const CVector& steer, float paceBoost, float dt);

    static void PrepareMeshBatchParams();
    static size_t BuildFishMesh(const FishAgent& f, float waterZ, size_t vertexOffset, float distToCamSq, float effectiveAlpha, float depthBlend);
    static void RenderViaRwIm3D(size_t totalVerts);
    static void RenderViaDirectD3D9(size_t totalVerts);

    static int GetGridBucket(float x, float y);
    static CVector NormSafe(const CVector& v, const CVector& fallback = CVector(1.0f, 0.0f, 0.0f));
    static float Dot(const CVector& a, const CVector& b);
    static CVector Cross(const CVector& a, const CVector& b);
    static float ValueNoise2D(float x, float y);
    static float RandRange(float minVal, float maxVal);
    static CVector ClampMag(const CVector& v, float maxLen);
};
