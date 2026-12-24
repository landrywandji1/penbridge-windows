#pragma once
#include <windows.h>

namespace statuswin {

bool registerClass(HINSTANCE hInst);
HWND create(HINSTANCE hInst);

}  // namespace statuswin
