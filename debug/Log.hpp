#pragma once
#include <Windows.h>
#include <cstdio>
#include <share.h>
#include <cstdarg>
#include <string>
#include <vector>

// Debug console shown on injection. Set SDK_DEBUG_CONSOLE to 0 to compile it out; the
// CMake option SDK_RELEASE=ON does that (and SDK_TESTS=0: no test harness, tests/Tests.hpp).
#ifndef SDK_DEBUG_CONSOLE
#define SDK_DEBUG_CONSOLE 1
#endif

namespace Log {

#if SDK_DEBUG_CONSOLE
    inline FILE* g_out  = nullptr;
    inline FILE* g_file = nullptr;          // %APPDATA%\MollySDK\log.txt, fresh each injection

    // Non-blocking (ROADMAP O11): callers only format the line and append it to a queue.
    // A writer thread does the console and file I/O, which measured 1-6 ms per burst on
    // the render thread (the once-a-second status block showed up as "debug ... (max 3000)").
    struct Line { char time[9]; const char* color; const char* tag; std::string msg; };
    inline CRITICAL_SECTION   g_lock;       // guards g_queue only
    inline bool               g_lockInit = false;
    inline std::vector<Line>  g_queue;
    inline HANDLE             g_wake   = nullptr;
    inline HANDLE             g_thread = nullptr;
    inline volatile LONG      g_stop   = 0;

    // Plain-text copy of the console, so a test run can be read back exactly afterwards.
    inline void OpenFile() {
        char dir[MAX_PATH];
        DWORD n = GetEnvironmentVariableA("APPDATA", dir, MAX_PATH);
        if (!n || n >= MAX_PATH - 32) return;
        strcat_s(dir, "\\MollySDK");
        CreateDirectoryA(dir, nullptr);
        char path[MAX_PATH];
        sprintf_s(path, "%s\\log.txt", dir);
        g_file = _fsopen(path, "w", _SH_DENYWR);   // others may read it live (tail the log during a test)
    }

    inline void Emit(const Line& l) {
        if (g_out) fprintf(g_out, "\x1b[90m%s\x1b[0m %s%-5s\x1b[0m %s\n", l.time, l.color, l.tag, l.msg.c_str());
        if (g_file) {
            // same line without ANSI colour codes
            std::string plain; plain.reserve(l.msg.size());
            for (const char* c = l.msg.c_str(); *c; ++c) {
                if (*c == '\x1b') { while (*c && *c != 'm') ++c; if (!*c) break; continue; }
                plain += *c;
            }
            fprintf(g_file, "%s %-5s %s\n", l.time, l.tag, plain.c_str());
        }
    }

    // Writes everything queued so far; only the writer thread (or Shutdown, after it stopped) calls this.
    inline void Drain() {
        std::vector<Line> batch;
        EnterCriticalSection(&g_lock);
        batch.swap(g_queue);
        LeaveCriticalSection(&g_lock);
        if (batch.empty()) return;
        for (const Line& l : batch) Emit(l);
        if (g_out)  fflush(g_out);
        if (g_file) fflush(g_file);
    }

    inline DWORD WINAPI WriterThread(LPVOID) {
        while (!InterlockedCompareExchange(&g_stop, 0, 0)) {
            WaitForSingleObject(g_wake, 250);
            Drain();
        }
        return 0;
    }

    inline void Init() {
        if (!g_lockInit) { InitializeCriticalSection(&g_lock); g_lockInit = true; }
        OpenFile();
        if (AllocConsole()) {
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

            // QuickEdit off: selecting text in the console pauses every write to it, which
            // would block the writer thread and with it the unload.
            HANDLE in = CreateFileA("CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
            if (in != INVALID_HANDLE_VALUE) {
                if (GetConsoleMode(in, &mode))
                    SetConsoleMode(in, (mode | ENABLE_EXTENDED_FLAGS) & ~ENABLE_QUICK_EDIT_MODE);
                CloseHandle(in);
            }
        }
        g_stop   = 0;
        g_wake   = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        g_thread = CreateThread(nullptr, 0, WriterThread, nullptr, 0, nullptr);
    }

    // Called from the main thread before FreeLibraryAndExitThread (not under the loader lock),
    // so waiting for the writer is safe. Everything still queued is written before closing.
    // Returns false if the writer thread did not exit (blocked in a console write): it still
    // runs our code and uses the streams, so nothing is closed and the DLL must stay loaded.
    inline bool Shutdown() {
        if (g_thread) {
            InterlockedExchange(&g_stop, 1);
            SetEvent(g_wake);
            if (WaitForSingleObject(g_thread, 2000) != WAIT_OBJECT_0) {
                InterlockedExchange(&g_stop, 0);   // keep it writing once it is unblocked
                return false;
            }
            CloseHandle(g_thread); g_thread = nullptr;
        }
        if (g_lockInit) Drain();
        if (g_wake) { CloseHandle(g_wake); g_wake = nullptr; }
        if (g_out)  { fclose(g_out);  g_out = nullptr; }
        if (g_file) { fclose(g_file); g_file = nullptr; }
        FreeConsole();
        return true;
    }

    inline void Write(const char* color, const char* tag, const char* fmt, va_list args) {
        if (!g_lockInit || (!g_out && !g_file)) return;
        char msg[1024];
        vsnprintf(msg, sizeof(msg), fmt, args);
        SYSTEMTIME t; GetLocalTime(&t);
        Line l;
        sprintf_s(l.time, "%02d:%02d:%02d", t.wHour % 100, t.wMinute % 100, t.wSecond % 100);
        l.color = color; l.tag = tag; l.msg = msg;
        EnterCriticalSection(&g_lock);
        if (g_queue.size() < 4096) g_queue.push_back(std::move(l));   // writer stalled: drop rather than grow
        LeaveCriticalSection(&g_lock);
        if (!g_thread) Drain();          // before Init's thread exists, write directly
        else           SetEvent(g_wake);
    }

    inline void Info(const char* fmt, ...)  { va_list a; va_start(a, fmt); Write("\x1b[36m", "INFO",  fmt, a); va_end(a); }
    inline void Ok(const char* fmt, ...)    { va_list a; va_start(a, fmt); Write("\x1b[32m", "OK",    fmt, a); va_end(a); }
    inline void Warn(const char* fmt, ...)  { va_list a; va_start(a, fmt); Write("\x1b[33m", "WARN",  fmt, a); va_end(a); }
    inline void Error(const char* fmt, ...) { va_list a; va_start(a, fmt); Write("\x1b[31m", "ERROR", fmt, a); va_end(a); }
#else
    inline void Init() {}
    inline bool Shutdown() { return true; }
    inline void Info(const char*, ...)  {}
    inline void Ok(const char*, ...)    {}
    inline void Warn(const char*, ...)  {}
    inline void Error(const char*, ...) {}
#endif
}
