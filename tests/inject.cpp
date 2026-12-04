// Minimal LoadLibraryA injector used by tests/run.py to load our own build into CS2
// started with -insecure (offline testing only). Built as build/bin/sdk_inject.exe.
// Usage: sdk_inject.exe <pid> <full dll path>
#include <Windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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
    if (!t) { printf("CreateRemoteThread failed %lu\n", GetLastError()); CloseHandle(p); return 4; }
    WaitForSingleObject(t, 10000);
    DWORD code = 0; GetExitCodeThread(t, &code);
    CloseHandle(t);
    VirtualFreeEx(p, mem, 0, MEM_RELEASE);
    CloseHandle(p);
    printf(code ? "loaded (module low bits 0x%08lX)\n" : "LoadLibrary returned NULL (0x%08lX)\n", code);
    return code ? 0 : 5;
}
