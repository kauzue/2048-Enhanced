#include <windows.h>
#include <stdlib.h>
#include "init.h"
#include "gui.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR commandLine, int showCommand)
{
    (void)instance;
    (void)previous;
    (void)commandLine;
    (void)showCommand;

    if (!guiInitialize()) {
        MessageBoxW(NULL, L"게임 창을 초기화하지 못했습니다.", L"2048 Enhanced", MB_ICONERROR | MB_OK);
        return EXIT_FAILURE;
    }

    init();
    printMainMenu();
    return EXIT_SUCCESS;
}
