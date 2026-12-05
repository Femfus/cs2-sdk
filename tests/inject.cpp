// Minimal LoadLibraryA injector used by tests/run.py to load our own build into CS2
// started with -insecure (offline testing only). Built as build/bin/sdk_inject.exe.
// Usage: sdk_inject.exe <pid> <full dll path>
// Success = the DLL is in the target's module list afterwards (the remote thread's exit
// code is only the low 32 bits of the HMODULE on x64, so it is not trusted for that).
#include <Windows.h>
#include <TlHelp32.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Is a module with this full path loaded in pid?
static bool ModuleLoaded(DWORD pid, const char* path, void** base) {
    HANDLE snap = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 10 && snap == INVALID_HANDLE_VALUE; ++i) {   // ERROR_BAD_LENGTH: retry
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap == INVALID_HANDLE_VALUE && GetLastError() != ERROR_BAD_LENGTH) break;
    }
    if (snap == INVALID_HANDLE_VALUE) return false;
    // compare full long paths (a short 8.3 %TEMP% must still match)
    auto norm = [](const char* in, char (&out)[MAX_PATH]) {
        char full[MAX_PATH] = {};
        if (!GetFullPathNameA(in, MAX_PATH, full, nullptr)) strncpy_s(full, in, _TRUNCATE);
        if (!GetLongPathNameA(full, out, MAX_PATH)) strncpy_s(out, full, _TRUNCATE);
    };
    char want[MAX_PATH], have[MAX_PATH];
    norm(path, want);
    MODULEENTRY32 me = { sizeof(me) };
    bool found = false;
    for (BOOL ok = Module32First(snap, &me); ok; ok = Module32Next(snap, &me)) {
        norm(me.szExePath, have);
        if (!_stricmp(have, want)) { found = true; if (base) *base = me.modBaseAddr; break; }
    }
    CloseHandle(snap);
    return found;
}

int main(int argc, char** argv) {
    if (argc < 3) { printf("usage: sdk_inject <pid> <dll>\n"); return 1; }
    DWORD pid = (DWORD)strtoul(argv[1], nullptr, 10);
    const char* dll = argv[2];
    HANDLE p = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                           PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!p) { printf("OpenProcess failed %lu\n", GetLastError()); return 2; }
    size_t n = strlen(dll) + 1;
    void* mem = VirtualAllocEx(p, nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem || !WriteProcessMemory(p, mem, dll, n, nullptr)) { printf("write failed %lu\n", GetLastError()); CloseHandle(p); return 3; }
    auto ll = (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
    HANDLE t = CreateRemoteThread(p, nullptr, 0, ll, mem, 0, nullptr);
    if (!t) { printf("CreateRemoteThread failed %lu\n", GetLastError()); VirtualFreeEx(p, mem, 0, MEM_RELEASE); CloseHandle(p); return 4; }
    DWORD w = WaitForSingleObject(t, 10000);
    CloseHandle(t);
    if (w != WAIT_OBJECT_0) {
        // LoadLibraryA may still be running and reading the path: leave the string (a few
        // bytes) in the target rather than free memory it may still read
        printf("LoadLibraryA did not return within 10 s (wait result %lu): not confirmed loaded\n", w);
        CloseHandle(p);
        return 6;
    }
    VirtualFreeEx(p, mem, 0, MEM_RELEASE);
    CloseHandle(p);
    void* base = nullptr;
    if (!ModuleLoaded(pid, dll, &base)) { printf("LoadLibraryA returned but %s is not in the target's modules\n", dll); return 5; }
    printf("loaded at %p\n", base);
    return 0;
}
