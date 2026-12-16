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
        static constexpr int kLeechCount = 5;
        /// Its leeches' chara type and the vtable of their class (uEnemy41, a uLeechBase).
        static constexpr int kLeechType = 0x41;
        static constexpr uintptr_t kLeechVtable = 0xCC1E60;

        /// Makes a leech (0x41) in `parent`'s scene at the parent's x/z and the height of `matrix`'s translation
        /// (+0x34), facing along its rows; routine 4, mActFlg 0xFFFF, life 1. Null unless the controlled player
        /// is in the parent's scene (and not scene 0x67), or when sGameChara::create has no room. The caller
        /// stores it (mLeeches). Static (__cdecl).
        /// @address 0x4A7110
        static uEnemyBase* createLeech02(uCharaBase* parent, const float* matrix);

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
        /// +0x73AC, its leeches (0x41, arrangeSlot -1, stride 0x10): leech 0 made at its init (0x4B07E6), 1..4 by
        /// createLeech02 as it collapses: a hit that empties its leech armour (+0x6AB4) sets piece flags 0x200 on every
        /// piece (onHit2 0x4AFAB8; leechUpdate 0x4AE293 throws one at pieces 0, 2, 4 and 10), routine 1 sub 12 sets 0x400
        /// (0x4A3026; leechUpdate 0x4ADC42). A leech stays in its slot after its death and is thrown again (mActFlg).
        PieceRef mLeeches[kLeechCount];
    };
    static_assert(sizeof(uEnemy43::PieceRef) == 0x10);
    static_assert(offsetof(uEnemy43, mPieceFlags) == 0x6AB8);
    static_assert(offsetof(uEnemy43, mpBody) == 0x6B0C);
    static_assert(offsetof(uEnemy43, mPieceMatrix) == 0x6B10);
    static_assert(offsetof(uEnemy43, mPieceState) == 0x6F90);
    static_assert(offsetof(uEnemy43, mpPiece0) == 0x728C);
    static_assert(offsetof(uEnemy43, mPieces) == 0x729C);
    static_assert(offsetof(uEnemy43, mLeeches) == 0x73AC);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
