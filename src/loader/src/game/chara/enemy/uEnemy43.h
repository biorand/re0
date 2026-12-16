#pragma once

// prog\game\chara\enemy\uEnemy43.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// Marcus's leech form (chara type 0x43). The visible body is a child unit (0x44) whose motions only the parent's
    /// routines set; its 18 leech pieces (0x45) are placed by 0x4A8CC0 from a per-piece state machine (see the
    /// Co-op wiki page, M6e and M7).
    class uEnemy43 : public uEnemyBase
    {
    public:
        static constexpr int kPieceCount = 18;

        /// The effect of its whip `kind` on `target` at `pos`, from its hit check (checkWhipHit 0x4A6CAB).
        /// @address 0x4A78D0
        void dispEffectAttack(uCharaBase* target, const float* pos, uint32_t kind, float scale);
        static constexpr uintptr_t kDispEffectAttack = 0x4A78D0;
        /// One-shot effect of its grab (move10Hold, callEffect with the handle dropped; its effect-set spawns there
        /// keep their handles and aren't listed).
        static constexpr uintptr_t kRoutineSpawns[] = {0x4A2696};

        /// Its hit effect, drawn from its damage entry (0x4AF4E9).
        /// @address 0x4A7AB0
        void dispEffectDamage(int32_t kind);
        static constexpr uintptr_t kDispEffectDamage = 0x4A7AB0;

        /// A child pointer in the pieces' table (stride 0x10).
        struct PieceRef
        {
            uCharaBase* mpUnit; ///< +0x00
            uint8_t _04[0x0C];
        };

        uint8_t _6A10[0x6AB8 - 0x6A10];
        uint32_t mPieceFlags[kPieceCount]; ///< +0x6AB8
        uint8_t _6B00[0x6B0C - 0x6B00];
        uCharaBase* mpBody;                      ///< +0x6B0C, the body (0x44).
        float mPieceMatrix[kPieceCount][4][4];   ///< +0x6B10
        uint32_t mPieceState[kPieceCount];       ///< +0x6F90
        uint8_t _6FD8[0x728C - 0x6FD8];
        uCharaBase* mpPiece0; ///< +0x728C, piece 0 (0x45).
        uint8_t _7290[0x729C - 0x7290];
        PieceRef mPieces[kPieceCount - 1]; ///< +0x729C, pieces 1..17.
        uCharaBase* mpLeech;              ///< +0x73AC, a leech (0x41).
    };
    static_assert(sizeof(uEnemy43::PieceRef) == 0x10);
    static_assert(offsetof(uEnemy43, mPieceFlags) == 0x6AB8);
    static_assert(offsetof(uEnemy43, mpBody) == 0x6B0C);
    static_assert(offsetof(uEnemy43, mPieceMatrix) == 0x6B10);
    static_assert(offsetof(uEnemy43, mPieceState) == 0x6F90);
    static_assert(offsetof(uEnemy43, mpPiece0) == 0x728C);
    static_assert(offsetof(uEnemy43, mPieces) == 0x729C);
    static_assert(offsetof(uEnemy43, mpLeech) == 0x73AC);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
