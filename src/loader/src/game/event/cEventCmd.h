#pragma once

// prog\game\event\cEventCmd.cpp
// The room scripts' ops (sEventScript::sOps holds them): each handler returns 0 to yield, 1 for the next op.

#include "game/script/sEventScript.h"

namespace game::script
{
    class cEventCmd
    {
    public:
        /// CheckBgChange (op 0x7D): 1 when the room's variant is in place. A null thread runs it outside a script.
        /// @address 0x569270
        static int evCmd_CheckBgChange(EV_CONTEXT* thread);

        /// TimeAttackEnd (op 0x91): stops the timer (sEventScript::mTimer = -1). A null thread doesn't advance.
        /// @address 0x56AC60
        static int evCmd_TimeAttackEnd(EV_CONTEXT* thread);

        /// SubDelete (the ch03 cable car): takes the partner out of its scene, moves its arrange node to pl0f and
        /// deletes it. A null thread runs it outside a script.
        /// @address 0x56FDD0
        static int evCmd_SubDelete(EV_CONTEXT* thread);

        /// SetEnemyFlag (op 0x27): loads the flag's enemy resources, then sets it (sFlagManager::setEnemyAsync).
        /// @address 0x577970
        static int evCmd_SetEnemyFlag(EV_CONTEXT* thread);

        // The ops that move or show a room object (co-op mirrors them, object_mirror.h). Their first arguments name the
        // arrange node: U1 type, U1 id (obj_move, obj_rotate, ObjInvisibleType, ObjVisibleType), then U4 nth
        // (ObjInvisibleTypeNo, ObjVisibleTypeNo); U2 type, U2 id (ObjPosSet), then S4 nth (ObjPosSetOff). Script
        // arguments are big-endian. They find the unit with sArrange::getUID_AreaType(thread room, type, id) (or
        // getUID_AreaTypeOffset with nth) and sGameChara::getInfoUID.

        /// obj_move (op 0x4E, U1U1F4F4F4F4F4F4): moves the unit's position (+0x40) one step (the last three, x100
        /// and by the frame time) toward the target (the first three x100, from the scene's origin), clamped there.
        /// @address 0x57A480
        static constexpr uintptr_t kObjMove = 0x57A480;
        static constexpr int kOpObjMove = 0x4E;
        /// ObjInvisibleType (op 0xC4, U1U1): setModelVisible(1, false) on the unit.
        /// @address 0x56F700
        static constexpr uintptr_t kObjInvisibleType = 0x56F700;
        static constexpr int kOpObjInvisibleType = 0xC4;
        /// ObjVisibleType (op 0xC5, U1U1): setModelVisible(1, true) on the unit.
        /// @address 0x56F7E0
        static constexpr uintptr_t kObjVisibleType = 0x56F7E0;
        static constexpr int kOpObjVisibleType = 0xC5;
        /// ObjInvisibleTypeNo (op 0xC6, U1U1U4): ObjInvisibleType on the nth node with that type and id.
        /// @address 0x56F8C0
        static constexpr uintptr_t kObjInvisibleTypeNo = 0x56F8C0;
        static constexpr int kOpObjInvisibleTypeNo = 0xC6;
        /// ObjVisibleTypeNo (op 0xC7, U1U1U4): ObjVisibleType on the nth node with that type and id.
        /// @address 0x56F9C0
        static constexpr uintptr_t kObjVisibleTypeNo = 0x56F9C0;
        static constexpr int kOpObjVisibleTypeNo = 0xC7;
        /// ObjPosSet (op 0xD4, U2U2F4F4F4F4): puts the unit at a position (x100, from the scene's origin) and yaw.
        /// @address 0x570620
        static constexpr uintptr_t kObjPosSet = 0x570620;
        static constexpr int kOpObjPosSet = 0xD4;
        /// obj_rotate (op 0xD6, U1U1F4F4F4): sets the unit's rotation (+0x50).
        /// @address 0x570A30
        static constexpr uintptr_t kObjRotate = 0x570A30;
        static constexpr int kOpObjRotate = 0xD6;
        /// ObjPosSetOff (op 0xF1, U2U2S4F4F4F4F4): ObjPosSet on the nth node with that type and id.
        /// @address 0x572CA0
        static constexpr uintptr_t kObjPosSetOff = 0x572CA0;
        static constexpr int kOpObjPosSetOff = 0xF1;

        /// The bytes of an op's arguments, by its signature (our name).
        /// @address 0x57CC10
        static int argSize(const char* signature);

        /// Reads the current op's arguments into a and b, by its signature.
        /// @address 0x57CCC0
        static void argLoad(EV_CONTEXT* thread, void* a, void* b);
    };
}
