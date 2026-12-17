// prog\game\gui\sGameGUI.cpp

#include "game/gui/sGameGUI.h"

namespace game::gui
{
    void sGameGUI::Mes_DisableClearOnEnd() { interop::call<0x5D4E50, &sGameGUI::Mes_DisableClearOnEnd>(this); }
    void sGameGUI::Mes_Done() { interop::call<0x5D4E70, &sGameGUI::Mes_Done>(this); }
    int sGameGUI::Mes_Main(int* selection) { return interop::call<0x5D4EC0, &sGameGUI::Mes_Main>(this, selection); }
    void sGameGUI::Mes_SetSelection(uint32_t index) { interop::call<0x5D4F00, &sGameGUI::Mes_SetSelection>(this, index); }
    void sGameGUI::Mes_Start2(int type, uint32_t id, int type2, uint32_t id2, int param) { interop::call<0x5D4F20, &sGameGUI::Mes_Start2>(this, type, id, type2, id2, param); }
    bool sGameGUI::Mes_isPadWait() { return interop::call<0x5D50F0, &sGameGUI::Mes_isPadWait>(this); }
    uint32_t sGameGUI::getItemMessageId(int id) { return interop::call<0x5D63D0, &sGameGUI::getItemMessageId>(this, id); }
    const char* sGameGUI::getLanguageShortName() { return interop::call<0x5D6400, &sGameGUI::getLanguageShortName>(this); }
}
