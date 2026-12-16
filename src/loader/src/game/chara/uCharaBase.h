#pragma once

// prog\game\chara\uCharaBase.cpp

#include "game/scene/SceneInfo.h"
#include "game/unit/uGameModel.h"
#include "interop/interop.h"
#include "mt/rMotionList.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    class cCharaResource;

    /// The base of every character unit: the players, the enemies, the floor items. The subclasses' own fields start
    /// at +0x67A0 (inferred: uItem's are there, a player's lock and an enemy's routine right after), so that is
    /// taken as its size. The fields below are what co-op reads (see the Co-op wiki page). uGameModel is an empty
    /// base, so the class stays standard-layout.
    class uCharaBase : public unit::uGameModel
    {
    public:
        /// A hit shape: 20 of them per unit.
        struct Shape
        {
            void* mpOwner; ///< +0x00
            uint8_t _04[0x30 - 0x04];
            float mRadius; ///< +0x30
            uint8_t _34[0x44 - 0x34];
            float mWeight; ///< +0x44
            uint8_t _48[0x50 - 0x48];
        };

        /// Whether layer's motion has ended. It is in the zombies' code (0x41xxxx), but co-op asks it of a player.
        /// @address 0x41EFD0
        bool motionEnded(int layer);

        /// Whether the unit is alive: the motion's end bit (+0x4A6 & 4) is clear and +0x1004 > 0. __fastcall with
        /// the unit in ecx and nothing on the stack, which is __thiscall without arguments.
        /// @return not 0 (al) when alive.
        /// @address 0x521A00
        uint8_t animIsPlaying();

        /// Plays motion packed ((bank << 8) | index) on layer 0. What the AI calls (0x4CC370).
        /// @address 0x521AC0
        void animSet(uint32_t packed, uint32_t flags, float interp, float start);

        /// Plays motion packed on layer: the original's animSet(MOT_TYPE, ...) overload, named apart here because
        /// interop::call needs a single function to point at.
        /// @address 0x521B00
        void animSetType(uint32_t layer, uint32_t packed, uint32_t flags, float interp, float start);

        /// Sets the motion speed (the motion control at +0xFF8, 0x4148C0; its +0x0C is mSpeed): an AI holds a pose
        /// with 0 and plays on with 1 (the tr10 dog waiting behind the window, routine 3).
        /// @address 0x521B90
        void animSetSpeed(float speed);

        /// How far the unit's shapes overlap shape: the put-back after the push-out (called at 0x5285E8).
        /// @address 0x521D20
        uint32_t checkObjAtari(void* shape);

        /// The character id: 1..3 Rebecca, 5 and 7 Billy.
        /// @address 0x522AF0
        uint32_t getCharaID();

        /// The unit's effect provider (rEffectProvider*): what its effects are spawned from (sGameEffect::callEffect).
        /// @address 0x522D20
        void* getEffectProvider();

        /// The unit's scene.
        /// @address 0x526490
        scene::SceneInfo* getScene();

        /// Stage collision sphere i (0 or 1, at +0x1070 + i * 0x20): the centre's offset (x, y, z), then the radius.
        /// A collision move goes in steps no longer than sphere 0's radius (0x4554C0).
        /// @address 0x5264A0
        const float* getScrAtari(uint32_t i);

        /// Moves the unit by move (x, y, z, 0) in its own frame (z forward) through the push-out and the stage
        /// collision (0x528760 is called from it).
        /// @address 0x526DB0
        void moveCommon(float* move);

        /// Pushes the unit out of the other units by move (called at 0x527A53 from uCharaBase::move).
        /// @address 0x528760
        bool pushOut(float* move);

        /// mCollision &= ~bits.
        /// @address 0x528EC0
        void offCommonFlag(uint32_t bits);

        /// mCollision |= bits.
        /// @address 0x528EE0
        void onCommonFlag(uint32_t bits);

        /// Turns the unit to yaw (radians). MT Framework's (the coordinates' setter); here until MT's unit classes
        /// are laid out.
        /// @address 0x71AC90
        void setAngle(float yaw);

        /// The per-type update (vtable +0xA4), called once a frame from uCharaBase::move (0x526B30).
        /// @address vtable +0xA4
        void onUpdate() { interop::vcall<0xA4, &uCharaBase::onUpdate>(this); }

        /// Binds a chara resource: the model (vtable +0x54) and the motion banks.
        /// @address vtable +0xB0
        void setCharaResource(cCharaResource* resource) { interop::vcall<0xB0, &uCharaBase::setCharaResource>(this, resource); }

        /// Turns the unit toward pos (XZ) by at most maxAngle radians, scaled by the frame's time step when it is
        /// under pi (0x5295F0 in the base vtable and the player's). The Lurker turns its swallowed target toward
        /// itself with it every frame (0x44F6C9).
        /// @address vtable +0xE4
        void turnToDest(const float* pos, float maxAngle) { interop::vcall<0xE4, &uCharaBase::turnToDest>(this, pos, maxAngle); }

        /// The motion speed scale (cAnimControl::animSet 0x4144D0, animSetSpeed 0x4148C0): a layer's speed (mSpeed0) is the
        /// control's speed (animSetSpeed) times this, 2 (the motions are 30 frames a second, the game runs 60).
        /// @address 0xCBA414
        static inline const float& sMotionSpeedScale = interop::ref<float>(0xCBA414);

        /// The motion flags word the AIs pass with their motions (the partner AI's animSet, the Queen Leech's
        /// sub-model idles).
        /// @address 0xDCF33C
        static inline uint32_t& sMotionFlags = interop::ref<uint32_t>(0xDCF33C);

        uint8_t _00[0x0C];
        uint32_t mFlags; ///< +0x0C, 0x4000 drawn.
        uint8_t _10[0x30 - 0x10];
        /// +0x30, MT's uCoord parent: a player's uWeapon has the player (uWeapon::updateModelVisible, 0x535A70, shows the
        /// weapon while the parent is drawn).
        uCharaBase* mpParent;
        uint8_t _34[0x40 - 0x34];
        float mPos[3]; ///< +0x40
        uint8_t _4C[0x50 - 0x4C];
        float mQuat[4]; ///< +0x50, x, y, z, w.
        uint8_t _60[0xF0 - 0x60];
        void* mpModel; ///< +0xF0, the rModel (null until a resource is bound).
        uint8_t _F4[0x110 - 0xF4];
        uint32_t mMeshBits[2]; ///< +0x110, the meshes drawn.
        uint8_t _118[0x158 - 0x118];
        /// +0x158, MT's uBaseModel alpha, 1 opaque: uBaseModel::draw (0x77A410) draws nothing at 0 and takes the
        /// transparent path below 1, setCommonState (0x77C440) passes it to cDraw::setTransparency (0x866A00). The enemies
        /// fade with it (uEnemyBase::enemySetModelTransparency, 0x4CA4C0: 0..255 / 255).
        float mTransparency;
        uint8_t _15C[0x4A4 - 0x15C];
        uint16_t mMotion0; ///< +0x4A4, layer 0's motion, (bank << 8) | index (vtable +0x10C reads it).
        uint8_t _4A6[0x4AC - 0x4A6];
        uint8_t mMotionState0; ///< +0x4AC, layer 0: 0x10 stopped (a valve wheel at rest reads it).
        uint8_t _4AD[0x4EC - 0x4AD];
        float mFrame0;     ///< +0x4EC, layer 0's frame.
        uint8_t _4F0[0x4F4 - 0x4F0];
        float mLastFrame0; ///< +0x4F4, layer 0's frame count - 1.
        float mLoopFrame0; ///< +0x4F8, layer 0's loop start: a looping motion goes on from here after its last frame
                           ///< (Rebecca's idle 0x020C: 90 of 0..200).
        float mSpeed0;     ///< +0x4FC, layer 0's speed: the control's speed (animSetSpeed) times sMotionSpeedScale.
        uint8_t _500[0x5E4 - 0x500];
        uint16_t mMotion1; ///< +0x5E4, layer 1's motion.
        uint8_t _5E6[0x62C - 0x5E6];
        float mFrame1;     ///< +0x62C, layer 1's frame.
        uint8_t _630[0xEF4 - 0x630];
        mt::rMotionList* mpMotionBanks[16]; ///< +0xEF4, by bank.
        uint8_t _F34[0xFC8 - 0xF34];
        /// +0xFC8, uGameModel's hide reasons (setModelVisible): drawn while none is left. 0x2 a script's
        /// (ObjInvisibleType), 0x4 a scene change, 0x100 co-op's.
        uint32_t mModelHide;
        uint8_t _FCC[0xFE8 - 0xFCC];
        uint32_t mResourceId; ///< +0xFE8, the id passed to sGameChara's create (0x529110).
        uint8_t _FEC[0xFF0 - 0xFEC];
        int32_t mArrangeSlot; ///< +0xFF0, its sArrange node, -1 none.
        scene::SceneInfo* mpScene;      ///< +0xFF4
        uint8_t _FF8[0x1004 - 0xFF8];
        float mSpeed; ///< +0x1004
        uint8_t _1008[0x1030 - 0x1008];
        int32_t mLife; ///< +0x1030, HP.
        uint8_t _1034[0x10A0 - 0x1034];
        Shape mShapes[20]; ///< +0x10A0
        uint8_t _16E0[0x16EC - 0x16E0]; // +0x16E0 / +0x16E4: the trigger zones it is in (vtable +0xBC)
        /// +0x16EC, 0x1 not solid (corpses; co-op's puppet, see player_push.h), 0x100 / 0x200 a player's damage
        /// and grab states.
        uint32_t mCollision;
        uint8_t _16F0[0x67A0 - 0x16F0];
    };
    static_assert(sizeof(uCharaBase::Shape) == 0x50);
    static_assert(offsetof(uCharaBase::Shape, mRadius) == 0x30);
    static_assert(offsetof(uCharaBase::Shape, mWeight) == 0x44);
    static_assert(offsetof(uCharaBase, mFlags) == 0x0C);
    static_assert(offsetof(uCharaBase, mpParent) == 0x30);
    static_assert(offsetof(uCharaBase, mPos) == 0x40);
    static_assert(offsetof(uCharaBase, mTransparency) == 0x158);
    static_assert(offsetof(uCharaBase, mTransparency) == unit::uGameModel::kTransparencyOffset);
    static_assert(offsetof(uCharaBase, mModelHide) == 0xFC8);
    static_assert(offsetof(uCharaBase, mQuat) == 0x50);
    static_assert(offsetof(uCharaBase, mpModel) == 0xF0);
    static_assert(offsetof(uCharaBase, mMeshBits) == 0x110);
    static_assert(offsetof(uCharaBase, mMotion0) == 0x4A4);
    static_assert(offsetof(uCharaBase, mMotionState0) == 0x4AC);
    static_assert(offsetof(uCharaBase, mFrame0) == 0x4EC);
    static_assert(offsetof(uCharaBase, mLastFrame0) == 0x4F4);
    static_assert(offsetof(uCharaBase, mLoopFrame0) == 0x4F8);
    static_assert(offsetof(uCharaBase, mSpeed0) == 0x4FC);
    static_assert(offsetof(uCharaBase, mMotion1) == 0x5E4);
    static_assert(offsetof(uCharaBase, mFrame1) == 0x62C);
    static_assert(offsetof(uCharaBase, mpMotionBanks) == 0xEF4);
    static_assert(offsetof(uCharaBase, mResourceId) == 0xFE8);
    static_assert(offsetof(uCharaBase, mArrangeSlot) == 0xFF0);
    static_assert(offsetof(uCharaBase, mpScene) == 0xFF4);
    static_assert(offsetof(uCharaBase, mSpeed) == 0x1004);
    static_assert(offsetof(uCharaBase, mLife) == 0x1030);
    static_assert(offsetof(uCharaBase, mShapes) == 0x10A0);
    static_assert(offsetof(uCharaBase, mCollision) == 0x16EC);
    static_assert(sizeof(uCharaBase) == 0x67A0);
}
