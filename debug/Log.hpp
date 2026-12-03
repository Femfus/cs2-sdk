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
    inline FILE* g_out = nullptr;

    inline void Init() {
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
        if (g_out) { fclose(g_out); g_out = nullptr; }
        FreeConsole();
    }

    inline void Write(const char* color, const char* tag, const char* fmt, va_list args) {
        if (!g_out) return;
        SYSTEMTIME t; GetLocalTime(&t);
        fprintf(g_out, "\x1b[90m%02d:%02d:%02d\x1b[0m %s%-5s\x1b[0m ", t.wHour, t.wMinute, t.wSecond, color, tag);
        vfprintf(g_out, fmt, args);
        fputc('\n', g_out);
        fflush(g_out);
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
