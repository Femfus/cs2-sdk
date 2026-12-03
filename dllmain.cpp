#include <Windows.h>
#include "debug/Log.hpp"
#include "hooks/Hooks.hpp"
#include "input/Input.hpp"

static HINSTANCE g_hInst = nullptr;

DWORD WINAPI MainThread(LPVOID) {
    Log::Init();
    Log::Info("Molly's SDK injected (DELETE = menu, INSERT = eject)");

    // wait for client.dll to be loaded
    while (!GetModuleHandleA("client.dll"))
        Sleep(200);
    Sleep(500);
    Log::Ok("client.dll at %p", (void*)GetModuleHandleA("client.dll"));

    ConfigIO::AutoLoad();   // before any hook runs, so no feature sees a half-loaded config

    if (!Hooks::Init()) {
        Log::Error("Hooks::Init failed, nothing is hooked. Console stays open; close the game to exit.");
        return 1;
    }
    Log::Ok("hooks installed, waiting for first frame");

    // keep alive until unload (INSERT = eject)
    // Input::Edge counts presses from the WndProc hook, so even a short tap ejects
    Input::Edge insert;
    while (!insert.Pressed(VK_INSERT))
        Sleep(50);

    Log::Info("ejecting");
    Hooks::Shutdown(); // waits for render-thread teardown and drains hooks itself
    Log::Shutdown();
    FreeLibraryAndExitThread(g_hInst, 0);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hInst = hInst;
        DisableThreadLibraryCalls(hInst);
        CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr);
    }
    return TRUE;
}
