#pragma once
#include <Windows.h>
#include <cstdio>
#include <cstdarg>

// Debug console shown on injection. Set SDK_DEBUG_CONSOLE to 0 to compile it out.
#ifndef SDK_DEBUG_CONSOLE
#define SDK_DEBUG_CONSOLE 1
#endif

namespace Log {

#if SDK_DEBUG_CONSOLE
    inline FILE* g_out  = nullptr;
    inline FILE* g_file = nullptr;          // %APPDATA%\MollySDK\log.txt, fresh each injection
    inline CRITICAL_SECTION g_lock;         // render + game thread both log: keep lines whole
    inline bool  g_lockInit = false;

    // Plain-text copy of the console, so a test run can be read back exactly afterwards.
    inline void OpenFile() {
        char dir[MAX_PATH];
        DWORD n = GetEnvironmentVariableA("APPDATA", dir, MAX_PATH);
        if (!n || n >= MAX_PATH - 32) return;
        strcat_s(dir, "\\MollySDK");
        CreateDirectoryA(dir, nullptr);
        char path[MAX_PATH];
        sprintf_s(path, "%s\\log.txt", dir);
        fopen_s(&g_file, path, "w");
    }

    inline void Init() {
        if (!g_lockInit) { InitializeCriticalSection(&g_lock); g_lockInit = true; }
        OpenFile();
        if (!AllocConsole()) return;
        freopen_s(&g_out, "CONOUT$", "w", stdout);
        SetConsoleTitleA("Molly's SDK - debug");

        // closing this window would kill CS2, so remove the close button and ignore Ctrl+C
        if (HWND w = GetConsoleWindow())
            DeleteMenu(GetSystemMenu(w, FALSE), SC_CLOSE, MF_BYCOMMAND);
        SetConsoleCtrlHandler(nullptr, TRUE);

        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode = 0;
        if (GetConsoleMode(h, &mode))
            SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }

    inline void Shutdown() {
        if (g_lockInit) EnterCriticalSection(&g_lock);
        if (g_out)  { fclose(g_out);  g_out = nullptr; }
        if (g_file) { fclose(g_file); g_file = nullptr; }
        if (g_lockInit) LeaveCriticalSection(&g_lock);
        FreeConsole();
    }

    inline void Write(const char* color, const char* tag, const char* fmt, va_list args) {
        if (!g_out && !g_file) return;
        char msg[1024];
        vsnprintf(msg, sizeof(msg), fmt, args);
        SYSTEMTIME t; GetLocalTime(&t);
        if (g_lockInit) EnterCriticalSection(&g_lock);
        if (g_out) {
            fprintf(g_out, "\x1b[90m%02d:%02d:%02d\x1b[0m %s%-5s\x1b[0m %s\n",
                    t.wHour, t.wMinute, t.wSecond, color, tag, msg);
            fflush(g_out);
        }
        if (g_file) {
            // same line without ANSI colour codes
            char plain[1024]; size_t o = 0;
            for (const char* c = msg; *c && o + 1 < sizeof(plain); ++c) {
                if (*c == '\x1b') { while (*c && *c != 'm') ++c; if (!*c) break; continue; }
                plain[o++] = *c;
            }
            plain[o] = 0;
            fprintf(g_file, "%02d:%02d:%02d %-5s %s\n", t.wHour, t.wMinute, t.wSecond, tag, plain);
            fflush(g_file);
        }
        if (g_lockInit) LeaveCriticalSection(&g_lock);
    }

    inline void Info(const char* fmt, ...)  { va_list a; va_start(a, fmt); Write("\x1b[36m", "INFO",  fmt, a); va_end(a); }
    inline void Ok(const char* fmt, ...)    { va_list a; va_start(a, fmt); Write("\x1b[32m", "OK",    fmt, a); va_end(a); }
    inline void Warn(const char* fmt, ...)  { va_list a; va_start(a, fmt); Write("\x1b[33m", "WARN",  fmt, a); va_end(a); }
    inline void Error(const char* fmt, ...) { va_list a; va_start(a, fmt); Write("\x1b[31m", "ERROR", fmt, a); va_end(a); }
#else
    inline void Init() {}
    inline void Shutdown() {}
    inline void Info(const char*, ...)  {}
    inline void Ok(const char*, ...)    {}
    inline void Warn(const char*, ...)  {}
    inline void Error(const char*, ...) {}
#endif
}
