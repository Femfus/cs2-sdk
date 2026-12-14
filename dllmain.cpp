#include <Windows.h>
#include "debug/Log.hpp"
#include "hooks/Hooks.hpp"
#include "input/Input.hpp"

static HINSTANCE g_hInst = nullptr;

static HANDLE g_instance = nullptr;

DWORD WINAPI MainThread(LPVOID) {
    // One copy per game process: a second injection would stack its hooks on top of the
    // first one's, and unloading stacked hooks in the wrong order crashes.
    char name[64];
    sprintf_s(name, "Local\\MollySDK.%lu", GetCurrentProcessId());
    g_instance = CreateMutexA(nullptr, FALSE, name);
    if (!g_instance || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (g_instance) CloseHandle(g_instance);
        MessageBeep(MB_ICONWARNING);
        FreeLibraryAndExitThread(g_hInst, 0);   // the copy already running keeps its console
    }

    Log::Init();
    // Input::Edge counts presses from the WndProc hook (from injection on), so even a short
    // tap ejects, including one made while the hooks are still being installed.
    Input::Edge insert;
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
    Tests::Init();                        // logs the test keys (F6 / F7) and the run.txt trigger

    // keep alive until unload (INSERT = eject, or "eject" in tests/run.txt)
    while (!insert.Pressed(VK_INSERT) && !Tests::EjectRequested())
        Sleep(50);
    Tests::Shutdown();

    Log::Info("ejecting");
    // waits for render-thread teardown and for every hook call to return (R7)
    bool idle = Hooks::Shutdown();
    if (!idle) {                          // something is still executing our code: never free it
        // the instance mutex stays held too, so no second copy can stack its hooks on ours
        Log::Warn("unload refused: this copy stays loaded; restart the game before injecting again");
        Tests::MarkUnloaded(false);       // (the log stays open: hooks may still write to it)
        return 0;
    }
    if (!Log::Shutdown()) {               // log writer stuck in a console write: same
        Log::Warn("unload: log writer blocked for 2 s; staying loaded to avoid a crash");
        Tests::MarkUnloaded(false);
        return 0;
    }
    CloseHandle(g_instance);              // a new copy may be injected from here on
    Tests::MarkUnloaded(true);            // tests/run.py waits for this (tests/unloaded.txt)
    FreeLibraryAndExitThread(g_hInst, 0);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hInst = hInst;
        DisableThreadLibraryCalls(hInst);
        if (HANDLE t = CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
