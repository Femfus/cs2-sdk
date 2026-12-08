#pragma once
#include <Windows.h>
#include <cstdio>
#include <share.h>
#include <cstdarg>
#include <string>
#include <vector>
#include <algorithm>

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
    // dest: 1 = console + log.txt, 2 = the session file (both bits: both)
    struct Line { char time[9]; const char* color; const char* tag; std::string msg; uint8_t dest = 1; };
    inline CRITICAL_SECTION   g_lock;       // guards g_queue only
    inline bool               g_lockInit = false;
    inline std::vector<Line>  g_queue;
    inline HANDLE             g_wake   = nullptr;
    inline HANDLE             g_thread = nullptr;
    inline volatile LONG      g_stop   = 0;

    // ---- session log (features/SessionLog.hpp) ----
    // %APPDATA%\MollySDK\sessions\<yyyy-mm-dd_hh-mm-ss>.txt, one per injection, never
    // overwritten; the newest kSessionKeep are kept. The name is fixed at Init, the file is
    // created by the writer thread on its first line (no file I/O on the game thread), so an
    // injection with the session log off leaves no empty file. While g_sessionOn (set once
    // per tick from g_cfg.session_log) every "[olog]" line is copied there too.
    constexpr int        kSessionKeep = 50;
    inline volatile bool g_sessionOn = false;
    inline char          g_sessionDir[MAX_PATH]  = "";
    inline char          g_sessionName[64]       = "";     // file name, shown in the menu
    inline char          g_sessionPath[MAX_PATH] = "";
    inline volatile LONG g_sessionState = 0;               // 0 not created yet, 1 open, -1 cannot write
    inline FILE*         g_session = nullptr;              // writer thread only (and Shutdown)

    // Main thread (Init): the name, from the local time; a second injection in the same
    // second gets "_2", "_3", ...
    inline void SessionName() {
        char dir[MAX_PATH];
        DWORD n = GetEnvironmentVariableA("APPDATA", dir, MAX_PATH);
        if (!n || n >= MAX_PATH - 80) return;
        sprintf_s(g_sessionDir, "%s\\MollySDK\\sessions", dir);
        SYSTEMTIME t; GetLocalTime(&t);
        char base[40];
        sprintf_s(base, "%04d-%02d-%02d_%02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        for (int k = 1; k < 100; ++k) {
            if (k == 1) sprintf_s(g_sessionName, "%s.txt", base);
            else        sprintf_s(g_sessionName, "%s_%d.txt", base, k);
            sprintf_s(g_sessionPath, "%s\\%s", g_sessionDir, g_sessionName);
            if (GetFileAttributesA(g_sessionPath) == INVALID_FILE_ATTRIBUTES) break;
        }
    }

    // Writer thread: creates the folder, deletes the oldest session files so that the new one
    // makes kSessionKeep, opens the file. Only names of the session pattern are ever deleted.
    inline void OpenSession() {
        if (g_session || g_sessionState < 0) return;
        if (!g_sessionPath[0]) { g_sessionState = -1; return; }
        char parent[MAX_PATH];
        strcpy_s(parent, g_sessionDir);
        if (char* sl = strrchr(parent, '\\')) { *sl = 0; CreateDirectoryA(parent, nullptr); }
        CreateDirectoryA(g_sessionDir, nullptr);
        std::vector<std::string> old;
        char pat[MAX_PATH];
        sprintf_s(pat, "%s\\*.txt", g_sessionDir);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                const char* f = fd.cFileName;
                bool ours = !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && strlen(f) >= 23 &&
                            f[4] == '-' && f[7] == '-' && f[10] == '_' && f[13] == '-' && f[16] == '-';
                for (int i = 0; ours && i < 19; ++i)
                    if (i != 4 && i != 7 && i != 10 && i != 13 && i != 16 && (f[i] < '0' || f[i] > '9')) ours = false;
                if (ours) old.push_back(f);
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        std::sort(old.begin(), old.end());              // the names sort by time
        for (size_t i = 0; old.size() - i >= (size_t)kSessionKeep; ++i) {
            char p[MAX_PATH];
            sprintf_s(p, "%s\\%s", g_sessionDir, old[i].c_str());
            DeleteFileA(p);
        }
        g_session = _fsopen(g_sessionPath, "w", _SH_DENYWR);
        if (!g_session) { InterlockedExchange(&g_sessionState, -1); return; }
        fprintf(g_session, "# Molly's SDK session log (local file, nothing is sent anywhere) | build %s %s\n", __DATE__, __TIME__);
        InterlockedExchange(&g_sessionState, 1);
    }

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

    // The line without ANSI colour codes.
    inline std::string Plain(const std::string& msg) {
        std::string plain; plain.reserve(msg.size());
        for (const char* c = msg.c_str(); *c; ++c) {
            if (*c == '\x1b') { while (*c && *c != 'm') ++c; if (!*c) break; continue; }
            plain += *c;
        }
        return plain;
    }

    inline void Emit(const Line& l) {
        if (l.dest & 1) {
            if (g_out) fprintf(g_out, "\x1b[90m%s\x1b[0m %s%-5s\x1b[0m %s\n", l.time, l.color, l.tag, l.msg.c_str());
            if (g_file) fprintf(g_file, "%s %-5s %s\n", l.time, l.tag, Plain(l.msg).c_str());
        }
        if (l.dest & 2) {
            OpenSession();
            if (g_session) fprintf(g_session, "%s %-5s %s\n", l.time, l.tag, Plain(l.msg).c_str());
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
        if (g_session) fflush(g_session);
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
        SessionName();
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
        if (g_session) { fclose(g_session); g_session = nullptr; }
        FreeConsole();
        return true;
    }

    inline void Write(const char* color, const char* tag, const char* fmt, va_list args, uint8_t dest = 1) {
        if (!g_lockInit) return;
        char msg[1024];
        vsnprintf(msg, sizeof(msg), fmt, args);
        if (g_sessionOn && strncmp(msg, "[olog]", 6) == 0) dest |= 2;   // the online log also goes to the session file
        if (!g_sessionOn) dest &= ~2;
        if (!(dest & 2) && !g_out && !g_file) return;
        SYSTEMTIME t; GetLocalTime(&t);
        Line l;
        sprintf_s(l.time, "%02d:%02d:%02d", t.wHour % 100, t.wMinute % 100, t.wSecond % 100);
        l.color = color; l.tag = tag; l.msg = msg; l.dest = dest;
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
    // A session log line ([cfg] / [round] / [hurt] / [mark]): the session file and log.txt.
    inline void Session(const char* fmt, ...) { va_list a; va_start(a, fmt); Write("\x1b[35m", "INFO", fmt, a, 3); va_end(a); }
#else
    inline volatile bool g_sessionOn = false;
    inline char          g_sessionDir[MAX_PATH]  = "";
    inline char          g_sessionName[64]       = "";
    inline char          g_sessionPath[MAX_PATH] = "";
    inline volatile LONG g_sessionState = -1;
    inline void Session(const char*, ...) {}
    inline void Init() {}
    inline bool Shutdown() { return true; }
    inline void Info(const char*, ...)  {}
    inline void Ok(const char*, ...)    {}
    inline void Warn(const char*, ...)  {}
    inline void Error(const char*, ...) {}
#endif
}
