// mt\system\sApp.cpp (see the header).

#include "mt/sApp.h"

namespace mt
{
    void sApp::saveItem() { interop::call<0x756A40, &sApp::saveItem>(this); }
    void sApp::doRequest() { interop::call<0x757420, &sApp::doRequest>(this); }
}
