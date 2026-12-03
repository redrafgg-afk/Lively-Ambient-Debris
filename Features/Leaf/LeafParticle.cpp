#include "LeafParticle.h"
#include "LeafSystem.h"
#include "../../Core/MathUtils.h"
#include <cmath>

static constexpr float kMassTable[11] = {
    1.00f, // LEAF
    0.75f, // NEWSPAPER
    0.55f, // PLASTIC_BAG
    2.50f, // CAN_CAP
    2.65f, // GRAVEL_BRICK
    1.75f, // CIGARETTE_NAIL
    1.75f, // GLASS_SHARD
    0.45f, // FEATHER
    1.10f, // TUMBLEWEED
    0.60f, // INSECT
    0.45f  // POLLEN_DUST
};

static constexpr float kInvMassTable[11] = {
    1.0000f,
    1.3333f,
    1.8182f,
    0.4000f,
    0.3774f,
    0.5714f,
    0.5714f,
    2.2222f,
    0.9091f,
    1.6667f,
    2.2222f
};

void CLeaf::RebuildPhysicsProps() {
    int typeIdx = static_cast<int>(m_eType);
    m_Phys.mass = kMassTable[typeIdx];
    m_Phys.invMass = kInvMassTable[typeIdx];
    m_Phys.gravityFallMult = (m_bIsTreeLeaf ? 0.35f : 0.55f) * m_Phys.invMass;
    m_Phys.gravityRiseMult = m_bIsTreeLeaf ? 0.50f : 1.00f;
    m_Phys.dragMult = 2.8f * m_Phys.invMass;
    m_Phys.windLiftMult = m_Phys.invMass;

    m_Phys.freqMult = 1.0f;
    m_Phys.ampMult = 1.0f;
    m_Phys.flapSpeed = 38.0f;
    m_Phys.baseHoverZ = 0.75f;

    if (m_eType == eDebrisType::INSECT) {
        if (m_nAtlasSlot == 13) { // Firefly
            m_Phys.freqMult = 0.55f;
            m_Phys.ampMult = 0.55f;
            m_Phys.flapSpeed = 24.0f;
            m_Phys.baseHoverZ = 0.95f;
        }
        else if (m_nAtlasSlot == 14) { // Dragonfly
            m_Phys.freqMult = 1.45f;
            m_Phys.ampMult = 1.40f;
            m_Phys.flapSpeed = 52.0f;
            m_Phys.baseHoverZ = 0.85f;
        }
        else if (m_nAtlasSlot == 15) { // Beetle/Gnat
            m_Phys.freqMult = 1.85f;
            m_Phys.ampMult = 0.75f;
            m_Phys.flapSpeed = 60.0f;
            m_Phys.baseHoverZ = 0.50f;
        }
    }

    switch (m_eType) {
    case eDebrisType::LEAF:
    case eDebrisType::FEATHER:
    case eDebrisType::NEWSPAPER:
    case eDebrisType::PLASTIC_BAG:
    case eDebrisType::TUMBLEWEED:
        m_Phys.canFloatOnWater = true;
        break;
    default:
        m_Phys.canFloatOnWater = false;
        break;
    }

    switch (m_eType) {
    case eDebrisType::LEAF:
    case eDebrisType::NEWSPAPER:
    case eDebrisType::CAN_CAP:
    case eDebrisType::GRAVEL_BRICK:
    case eDebrisType::CIGARETTE_NAIL:
    case eDebrisType::TUMBLEWEED:
        m_Phys.isCutoutAlpha = true;
        break;
    default:
        m_Phys.isCutoutAlpha = false;
        break;
    }

    m_Phys.useBillboard = (m_eType == eDebrisType::POLLEN_DUST);
}

void CLeaf::AlignToNormal(const CVector& targetNormal, float lerpSpeed) {
    m_vecUp = LerpVector(m_vecUp, targetNormal, ClampFloat(lerpSpeed, 0.0f, 1.0f));
    FastVecNormalize(m_vecUp);

    CVector right = VecCross(m_vecForward, m_vecUp);
    if (right.MagnitudeSqr() < 0.0001f) right = CVector(1.0f, 0.0f, 0.0f);
    else FastVecNormalize(right);

    m_vecForward = VecCross(m_vecUp, right);
    FastVecNormalize(m_vecForward);
}

void CLeaf::BeginFadeOut(float durationSec) {
    if (m_bFadingOut) return;
    m_bFadingOut = true;
    m_fFadeSpeed = (durationSec > 0.05f) ? (1.0f / durationSec) : 20.0f;
}

void CLeaf::UpdateFade(float dt, int index) {
    if (m_bFadingOut) {
        m_fFadeAlpha -= m_fFadeSpeed * dt;
        if (m_fFadeAlpha <= 0.0f) {
            m_fFadeAlpha = 0.0f;
            m_bFadingOut = false;
            CLeafSystem::EnqueueRespawn(index);
        }
    }
    else if (m_fFadeAlpha < 1.0f) {
        m_fFadeAlpha += m_fFadeSpeed * dt;
        if (m_fFadeAlpha > 1.0f) {
            m_fFadeAlpha = 1.0f;
        }
    }
}

bool CLeaf::CheckOutOfBounds(const CVector& camPos) const {
    float baseRange = (m_eType == eDebrisType::TUMBLEWEED) ? (CLeafSystem::fPositionRange * 2.0f) : CLeafSystem::fPositionRange;
    float hardOuterRange = baseRange + CLeafSystem::fSpawnBufferDistance;
    float dx = m_vecPos.x - camPos.x;
    float dy = m_vecPos.y - camPos.y;

    return (m_eType == eDebrisType::TUMBLEWEED)
        ? ((dx * dx + dy * dy) > (hardOuterRange * hardOuterRange))
        : (std::fabs(dx) > hardOuterRange || std::fabs(dy) > hardOuterRange);
}
