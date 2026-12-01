// =====================================================================================
//  ZeloraPulse.Injector - loads / unloads the in-game render hook (mode B) in ONE game
//  process chosen by the hub. Runs with the hub's rights (no elevation): games running as
//  administrator, protected processes, Store (AppContainer) apps and 32-bit processes are
//  refused, and so is every process that shows an anti-cheat component - the hub then keeps
//  the external overlay (mode A).
//
//    ZeloraPulse.Injector.exe --pid <pid> --dll <path> [--timeout-ms <n>]
//    ZeloraPulse.Injector.exe --pid <pid> --unload [--timeout-ms <n>]
//    ZeloraPulse.Injector.exe --pid <pid> --check
//    ZeloraPulse.Injector.exe --list-blocked      (built-in block lists as JSON, for the hub tests)
//
//  Prints one JSON line {"code":N,"result":"...","detail":"..."} and exits with `code`:
//   0 ok | 2 bad arguments | 10 already loaded | 20 access denied | 21 not a 64-bit process
//   22 AppContainer / protected | 23 anti-cheat detected | 24 process not running
//   30 LoadLibrary failed | 31 start export failed | 32 hook did not report in time
//   33 hook reported a failure | 34 unload timed out
// =====================================================================================
#include <AntiCheat.h>
#include <ZeloraHookStatus.h>

#include <windows.h>

#include <tlhelp32.h>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>

namespace {

struct Result {
    int code;
    const char* name;
    std::wstring detail;
};

int Emit(const Result& r) {
    std::string detail;
    for (wchar_t c : r.detail) {
        if (c == L'"' || c == L'\\') {
            detail.push_back('\\');
            detail.push_back(static_cast<char>(c));
        } else if (c < 0x20) {
            detail.push_back(' ');
        } else if (c < 0x80) {
            detail.push_back(static_cast<char>(c));
        } else {
            char utf8[8];
            const int n = WideCharToMultiByte(CP_UTF8, 0, &c, 1, utf8, sizeof(utf8), nullptr, nullptr);
            detail.append(utf8, utf8 + (n > 0 ? n : 0));
        }
    }
    std::printf("{\"code\":%d,\"result\":\"%s\",\"detail\":\"%s\"}\n", r.code, r.name, detail.c_str());
    std::fflush(stdout);
    return r.code;
}

struct Handle {
    HANDLE h = nullptr;
    explicit Handle(HANDLE handle = nullptr) noexcept : h(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
    ~Handle() {
        if (h != nullptr) CloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const noexcept { return h != nullptr; }
};

// Reads the hook status of `pid`; false when no hook mapping exists.
bool ReadStatus(DWORD pid, zelora::ipc::HookStatus& out) {
    wchar_t name[64];
    zelora::ipc::HookObjectName(zelora::ipc::kHookStatusPrefix, pid, name, 64);
    Handle mapping(OpenFileMappingW(FILE_MAP_READ, FALSE, name));
    if (!mapping) {
        return false;
    }
    const void* view = MapViewOfFile(mapping.h, FILE_MAP_READ, 0, 0, sizeof(zelora::ipc::HookStatus));
    if (view == nullptr) {
        return false;
    }
    std::memcpy(&out, view, sizeof(out));
    UnmapViewOfFile(view);
    return out.magic == zelora::ipc::kHookMagic;
}

bool ProcessRunning(HANDLE process) { return WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }

ULONGLONG RemoteModuleBase(DWORD pid, const std::wstring& path) {
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid));
    if (!snapshot) {
        return 0;
    }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL ok = Module32FirstW(snapshot.h, &entry); ok; ok = Module32NextW(snapshot.h, &entry)) {
        if (CompareStringOrdinal(entry.szExePath, -1, path.c_str(), -1, TRUE) == CSTR_EQUAL) {
            return reinterpret_cast<ULONGLONG>(entry.modBaseAddr);
        }
    }
    return 0;
}

int Inject(DWORD pid, const std::wstring& dllArg, DWORD timeoutMs) {
    wchar_t full[MAX_PATH * 2] = {};
    if (GetFullPathNameW(dllArg.c_str(), static_cast<DWORD>(std::size(full)), full, nullptr) == 0 ||
        GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES) {
        return Emit({2, "BadArguments", L"hook DLL not found: " + dllArg});
    }
    const std::wstring dll = full;

    std::wstring detail;
    switch (zelora::anticheat::CheckProcess(pid, detail)) {
        case zelora::anticheat::Verdict::Clear: break;
        case zelora::anticheat::Verdict::Inaccessible: return Emit({20, "AccessDenied", detail});
        default: return Emit({23, "AntiCheatDetected", detail});
    }

    Handle process(OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ |
                                   SYNCHRONIZE,
                               FALSE, pid));
    if (!process) {
        const DWORD error = GetLastError();
        return error == ERROR_INVALID_PARAMETER ? Emit({24, "ProcessNotRunning", L""})
                                                : Emit({20, "AccessDenied", L"OpenProcess error " + std::to_wstring(error)});
    }
    USHORT processMachine = IMAGE_FILE_MACHINE_UNKNOWN;
    USHORT nativeMachine = IMAGE_FILE_MACHINE_UNKNOWN;
    if (!IsWow64Process2(process.h, &processMachine, &nativeMachine) || processMachine != IMAGE_FILE_MACHINE_UNKNOWN) {
        return Emit({21, "Not64Bit", L""});
    }
    HANDLE rawToken = nullptr;
    if (OpenProcessToken(process.h, TOKEN_QUERY, &rawToken)) {
        Handle token(rawToken);
        DWORD isAppContainer = 0;
        DWORD size = 0;
        if (GetTokenInformation(token.h, TokenIsAppContainer, &isAppContainer, sizeof(isAppContainer), &size) && isAppContainer != 0) {
            return Emit({22, "AppContainer", L"Store / sandboxed app"});
        }
    }
    zelora::ipc::HookStatus status{};
    if (ReadStatus(pid, status) && status.state != static_cast<std::uint32_t>(zelora::ipc::HookState::Unloading)) {
        return Emit({10, "AlreadyLoaded", L""});
    }

    // 1) LoadLibraryW(dll) in the target.
    const SIZE_T bytes = (dll.size() + 1) * sizeof(wchar_t);
    void* remotePath = VirtualAllocEx(process.h, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remotePath == nullptr || !WriteProcessMemory(process.h, remotePath, dll.c_str(), bytes, nullptr)) {
        if (remotePath != nullptr) VirtualFreeEx(process.h, remotePath, 0, MEM_RELEASE);
        return Emit({20, "AccessDenied", L"cannot write the DLL path"});
    }
    auto* loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    DWORD loaded = 0;
    {
        Handle thread(CreateRemoteThread(process.h, nullptr, 0, loadLibrary, remotePath, 0, nullptr));
        if (!thread || WaitForSingleObject(thread.h, 10000) != WAIT_OBJECT_0 || !GetExitCodeThread(thread.h, &loaded)) {
            VirtualFreeEx(process.h, remotePath, 0, MEM_RELEASE);
            return Emit({30, "LoadFailed", L"remote LoadLibraryW did not complete"});
        }
    }
    VirtualFreeEx(process.h, remotePath, 0, MEM_RELEASE);
    const ULONGLONG remoteBase = loaded != 0 ? RemoteModuleBase(pid, dll) : 0;
    if (remoteBase == 0) {
        return Emit({30, "LoadFailed", L"the game refused to load the hook DLL"});
    }

    // 2) ZeloraHook_Start() in the target (same RVA as in a local image of the DLL).
    HMODULE local = LoadLibraryExW(dll.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    FARPROC localStart = local != nullptr ? GetProcAddress(local, "ZeloraHook_Start") : nullptr;
    const ULONGLONG rva = localStart != nullptr ? reinterpret_cast<ULONGLONG>(localStart) - reinterpret_cast<ULONGLONG>(local) : 0;
    if (local != nullptr) FreeLibrary(local);
    if (rva == 0) {
        return Emit({31, "StartFailed", L"ZeloraHook_Start export not found"});
    }
    DWORD started = 1;
    {
        Handle thread(CreateRemoteThread(process.h, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(remoteBase + rva), nullptr, 0, nullptr));
        if (!thread || WaitForSingleObject(thread.h, 10000) != WAIT_OBJECT_0 || !GetExitCodeThread(thread.h, &started) || (started != 0 && started != 2)) {
            return Emit({31, "StartFailed", L"ZeloraHook_Start returned " + std::to_wstring(started)});
        }
    }

    // 3) Wait for the hook to report (hooks installed, or a refusal such as anti-cheat).
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (GetTickCount64() < deadline && ProcessRunning(process.h)) {
        if (ReadStatus(pid, status)) {
            const auto state = static_cast<zelora::ipc::HookState>(status.state);
            if (state == zelora::ipc::HookState::Failed) {
                return Emit({33, "HookFailed", status.message});
            }
            if (state == zelora::ipc::HookState::Waiting || state == zelora::ipc::HookState::Drawing || state == zelora::ipc::HookState::Hidden) {
                return Emit({0, "Injected", status.message});
            }
        }
        Sleep(25);
    }
    return ProcessRunning(process.h) ? Emit({32, "Timeout", L"hook did not report"}) : Emit({24, "ProcessNotRunning", L""});
}

int Unload(DWORD pid, DWORD timeoutMs) {
    wchar_t name[64];
    zelora::ipc::HookObjectName(zelora::ipc::kHookUnloadPrefix, pid, name, 64);
    Handle event(OpenEventW(EVENT_MODIFY_STATE, FALSE, name));
    if (!event) {
        return Emit({0, "NotLoaded", L""});
    }
    SetEvent(event.h);
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    zelora::ipc::HookStatus status{};
    while (GetTickCount64() < deadline) {
        if (!ReadStatus(pid, status)) {
            return Emit({0, "Unloaded", L""});
        }
        Sleep(25);
    }
    return Emit({34, "UnloadTimeout", status.message});
}

}  // namespace

int ListBlocked() {
    auto print = [](const char* name, const auto& list, bool last) {
        std::printf("\"%s\":[", name);
        for (std::size_t i = 0; i < list.size(); ++i) {
            std::printf("%s\"%ls\"", i == 0 ? "" : ",", std::wstring(list[i]).c_str());
        }
        std::printf("]%s", last ? "" : ",");
    };
    std::printf("{");
    print("executables", zelora::anticheat::kBlockedExecutables, false);
    print("modules", zelora::anticheat::kAntiCheatModules, false);
    print("folders", zelora::anticheat::kAntiCheatFolders, true);
    std::printf("}\n");
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && std::wstring(argv[1]) == L"--list-blocked") {
        return ListBlocked();
    }
    DWORD pid = 0;
    std::wstring dll;
    DWORD timeoutMs = 5000;
    bool unload = false;
    bool check = false;
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--pid" && i + 1 < argc) pid = static_cast<DWORD>(std::wcstoul(argv[++i], nullptr, 10));
        else if (arg == L"--dll" && i + 1 < argc) dll = argv[++i];
        else if (arg == L"--timeout-ms" && i + 1 < argc) timeoutMs = static_cast<DWORD>(std::wcstoul(argv[++i], nullptr, 10));
        else if (arg == L"--unload") unload = true;
        else if (arg == L"--check") check = true;
        else return Emit({2, "BadArguments", L"unknown argument " + arg});
    }
    if (pid == 0 || (!unload && !check && dll.empty())) {
        return Emit({2, "BadArguments", L"usage: --pid <pid> (--dll <path> | --unload | --check)"});
    }
    if (check) {
        std::wstring detail;
        switch (zelora::anticheat::CheckProcess(pid, detail)) {
            case zelora::anticheat::Verdict::Clear: return Emit({0, "Clear", L""});
            case zelora::anticheat::Verdict::Inaccessible: return Emit({20, "AccessDenied", detail});
            default: return Emit({23, "AntiCheatDetected", detail});
        }
    }
    return unload ? Unload(pid, timeoutMs) : Inject(pid, dll, timeoutMs);
}
