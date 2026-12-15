#pragma once

// prog\game\scene\sSceneInfo.cpp

#include "game/scene/cScene.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game
{
    class uCharaBase;

    /// The four scenes (the current room and the ones loaded next to it) and the room changes (0x61E2C0).
    /// @address vtable 0xCE83A4
    class sSceneInfo
    {
    public:
        /// Sets the current scene's camera cut. What a demo's end calls (0x608596, 0x60864F).
        /// @address 0x618C10
        void setCameraCut(uint32_t cut, uint32_t flag);

        /// Puts unit into scene.
        /// @address 0x619E30
        void addChara(cScene* scene, uCharaBase* unit);

        /// Takes unit out of its scene.
        /// @address 0x61B100
        void removeChara(uCharaBase* unit);

        /// Stores the live units in sArrange, as a save does (all = 1: every scene).
        /// @address 0x61D460
        void storeScenes(uint32_t all);

        /// Unloads scene.
        /// @address 0x61DDE0
        void teardownScene(cScene* scene);

        uint8_t _00[0x20];
        cScene* mpCurrent; ///< +0x20, the current scene.
        uint8_t _24[0x2DC70 - 0x24];
        cScene* mpScenes[4]; ///< +0x2DC70

        /// The scenes.
        /// @address 0xDCBF40
        static inline sSceneInfo*& instance = interop::ref<sSceneInfo*>(0xDCBF40);
    };
    static_assert(offsetof(sSceneInfo, mpCurrent) == 0x20);
    static_assert(offsetof(sSceneInfo, mpScenes) == 0x2DC70);
}
