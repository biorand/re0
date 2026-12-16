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

        // The item screen ops. A pickup goes into the controlled character's bag (sSubMenu::SubPict_Ready_Get adds it
        // when the screen takes it; a file at once).

        /// Sub (op 0x73): step 0 pushes room phase 5 (the item-get / select screen; sUpCut::subCall in an up-cut) and
        /// yields; then yields while the phase is 5, and goes on when the screen has closed.
        /// @address 0x568980
        static constexpr uintptr_t kSub = 0x568980;
        static constexpr int kOpSub = 0x73;
        /// Sub_ReadyGet (op 0x74, U2S2 item, count): sSubMenu::SubPict_Ready_Get(nullptr, item, count), the screen's
        /// pickup (mode 2, no world item). Doesn't open it.
        /// @address 0x568B80
        static constexpr uintptr_t kSubReadyGet = 0x568B80;
        static constexpr int kOpSubReadyGet = 0x74;
        /// Sub_GetResult (op 0x78): the screen's result (sSubMenu::SubPict_Get_Result) to thread +0x30 (1 taken).
        /// @address 0x568E30
        static constexpr uintptr_t kSubGetResult = 0x568E30;
        static constexpr int kOpSubGetResult = 0x78;
        /// ResetAccessary (op 0x105, U4 subject): uPlayerBase::resetAccessary on the character (its attached parts).
        /// @address 0x56DF80
        static constexpr uintptr_t kResetAccessary = 0x56DF80;
        static constexpr int kOpResetAccessary = 0x105;
        /// player_check_animno (op 0xF5, U4 subject, U2 motion): thread +0x30 = 1 if the character's motion is that one.
        /// @address 0x573030
        static constexpr uintptr_t kPlayerCheckAnimNo = 0x573030;
        static constexpr int kOpPlayerCheckAnimNo = 0xF5;
        /// InRoomCheck (op 0xB9, U4 subject 0x20000 / 0x30000, U4 room): thread +0x30 = 1 if the character's scene's base room
        /// (SceneInfo +0x08) is that room.
        /// @address 0x56E880
        static constexpr uintptr_t kInRoomCheck = 0x56E880;
        static constexpr int kOpInRoomCheck = 0xB9;

        /// The bytes of an op's arguments, by its signature (our name).
        /// @address 0x57CC10
        static int argSize(const char* signature);

        /// Reads the current op's arguments into a and b, by its signature.
        /// @address 0x57CCC0
        static void argLoad(EV_CONTEXT* thread, void* a, void* b);
    };
}
