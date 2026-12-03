#pragma once
#include "LeafTypes.h"
#include "../../Environment/SurfaceScanner.h"

class CEntity;

class CLeaf {
public:
    CVector m_vecPos;
    CVector m_vecVel;
    CVector m_vecForward;
    CVector m_vecUp;

    float m_fGroundZ;
    float m_fLastSampleX;
    float m_fLastSampleY;
    float m_fLastSampleTime;
    float m_fLastTriggerTime;

    // Sleep timer, simulation accumulator & cached visibility/lighting
    float m_fSleepTimer;
    float m_fSimAccumDt;
    CVector m_vecActivationImpulse;
    float m_fActivationEaseTimer;
    float m_fActivationEaseDuration;
    unsigned int m_nLastVisFrame;
    bool m_bCachedVisible;

    RwRGBA m_CachedDynColor;
    unsigned int m_nLastColorFrame;

    // Entity attachment tracking (Vehicle / Ped / Player)
    CEntity* m_pAttachedEntity;
    CVector m_vecAttachLocalOffset;
    CVector m_vecAttachLocalNormal;
    CVector m_vecAttachLocalForward;
    float m_fAttachRemainingTime;
    int m_nAttachBoneId;
    bool m_bAttachedToVehicle;

    // Active list & Spatial grid intrusive/index tracking
    int m_nStateListPos;
    int m_nSpatialCell;
    int m_nNextInCell;
    int m_nPrevInCell;
    unsigned char m_nClusterId;
    uint32_t m_nRngState;

    // Precomputed per-instance physics & properties
    LeafPhysicsProps m_Phys;

    float m_fScale;
    CVector m_vecAngVel;
    CVector m_vecGroundNormal;

    eLeafState m_nState;
    eDebrisType m_eType;
    unsigned char m_nAtlasSlot;
    unsigned char m_nShade;
    unsigned char m_nAlpha;
    float m_fFadeAlpha;      // 0.0f (invisible) -> 1.0f (fully visible)
    float m_fFadeSpeed;      // Opacity units per second
    bool m_bFadingOut;       // True when despawning / out of buffered range
    bool m_bIsTreeLeaf;
    bool m_bCanopyDrift;
    bool m_bOverWater;

    float GetScale() const { return m_fScale; }
    void SetScale(float s) { m_fScale = s; }

    CVector GetAngVel() const { return m_vecAngVel; }
    void SetAngVel(const CVector& v) { m_vecAngVel = v; }

    CVector GetGroundNormal() const { return m_vecGroundNormal; }
    void SetGroundNormal(const CVector& n) { m_vecGroundNormal = n; }

    void RebuildPhysicsProps();
    void AlignToNormal(const CVector& targetNormal, float lerpSpeed);
    void BeginFadeOut(float durationSec);
    void UpdateFade(float dt, int index);
    bool CheckOutOfBounds(const CVector& camPos) const;
};
