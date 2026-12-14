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

    // False in SDK_RELEASE builds: every Log call is an empty function, so callers that only
    // gather data for the log (features/OnlineLog.hpp) can skip their work.
    constexpr bool kEnabled = SDK_DEBUG_CONSOLE != 0;

#if SDK_DEBUG_CONSOLE
    inline FILE* g_out  = nullptr;
    inline FILE* g_file = nullptr;          // %APPDATA%\MollySDK\log.txt, fresh each injection
    // Size cap: past kFileMax bytes log.txt is renamed to log.txt.old (replacing the previous
    // one) and a fresh log.txt is started, so a long session keeps at most ~2 x kFileMax on disk.
    constexpr long long kFileMax = 32ll << 20;
    inline char      g_path[MAX_PATH] = {};
    inline long long g_fileBytes = 0;       // written to the current log.txt (writer thread only)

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
        sprintf_s(g_path, "%s\\log.txt", dir);
        g_file = _fsopen(g_path, "w", _SH_DENYWR);   // others may read it live (tail the log during a test)
        g_fileBytes = 0;
    }

    // Writer thread: log.txt -> log.txt.old, then a fresh log.txt. If the rename fails (a
    // reader holds the file without delete sharing), log.txt is truncated instead; if even
    // that fails, file output stops (the console keeps going).
    inline void Rotate() {
        if (!g_file || !g_path[0]) return;
        fclose(g_file); g_file = nullptr;
        char old[MAX_PATH];
        sprintf_s(old, "%s.old", g_path);
        bool moved = MoveFileExA(g_path, old, MOVEFILE_REPLACE_EXISTING) != 0;
        g_file = _fsopen(g_path, "w", _SH_DENYWR);
        g_fileBytes = 0;
        if (g_file)
            g_fileBytes += fprintf(g_file, "-------- log.txt passed %lld MB: %s\n", kFileMax >> 20,
                                   moved ? "the earlier part is in log.txt.old" : "could not keep the earlier part (log.txt.old busy), truncated");
        else if (g_out)
            fprintf(g_out, "log.txt passed %lld MB and could not be reopened: file output off\n", kFileMax >> 20);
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
            int n = fprintf(g_file, "%s %-5s %s\n", l.time, l.tag, plain.c_str());
            if (n > 0) g_fileBytes += n;
            if (g_fileBytes > kFileMax) Rotate();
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
