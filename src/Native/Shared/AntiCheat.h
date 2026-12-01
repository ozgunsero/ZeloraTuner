// =====================================================================================
//  Zelora Pulse - anti-cheat safety checks for the in-game overlay (mode B)
//
//  Policy: Zelora never tries to hide from, bypass or coexist covertly with anti-cheat
//  software. If a game ships or loads an anti-cheat component, the in-game render hook is
//  NOT loaded into it and the hub falls back to the external overlay (mode A), which never
//  touches the game process. These checks run in the injector (before anything is written
//  into the target) and again inside the hook DLL / Vulkan layer (defence in depth).
// =====================================================================================
#pragma once

#include <windows.h>

#include <tlhelp32.h>
#include <cwctype>

#include <array>
#include <string>
#include <string_view>

namespace zelora::anticheat {

// Executables of games with kernel / online anti-cheat (lower-case). The hub has the same list
// (ZeloraPulse.Core.InGame.HookPolicy) and lets the user add more.
inline constexpr std::array<std::wstring_view, 34> kBlockedExecutables = {
    L"valorant-win64-shipping.exe", L"valorant.exe",          L"leagueoflegends.exe",      L"league of legends.exe",
    L"cs2.exe",                     L"csgo.exe",              L"dota2.exe",                L"r5apex.exe",
    L"r5apex_dx12.exe",             L"fortniteclient-win64-shipping.exe",                  L"rainbowsix.exe",
    L"rainbowsix_be.exe",           L"tslgame.exe",           L"escapefromtarkov.exe",     L"destiny2.exe",
    L"overwatch.exe",               L"cod.exe",               L"modernwarfare.exe",        L"blackops6.exe",
    L"rustclient.exe",              L"dayz_x64.exe",          L"arma3_x64.exe",            L"eldenring.exe",
    L"gta5.exe",                    L"gta5_enhanced.exe",     L"deadbydaylight-win64-shipping.exe",
    L"huntgame.exe",                L"discovery.exe",         L"marvel-win64-shipping.exe", L"bf2042.exe",
    L"haloinfinite.exe",            L"fallguys_client_game.exe", L"robloxplayerbeta.exe",  L"naraka.exe",
};

// Modules that identify an anti-cheat client inside a process (lower-case, matched exactly).
inline constexpr std::array<std::wstring_view, 16> kAntiCheatModules = {
    L"easyanticheat.dll",    L"easyanticheat_x64.dll", L"easyanticheat_eos.dll", L"beclient.dll",
    L"beclient_x64.dll",     L"battleye.dll",          L"npggnt64.des",          L"x3.xem",
    L"ace-base64.dll",       L"sguard64.dll",          L"pbcl.dll",              L"eaanticheat.gameservicelauncher.dll",
    L"vgc.dll",              L"anticheatexpert.dll",   L"equ8.dll",              L"mhyprot2.dll",
};

// Folders shipped next to the game executable (or one level up) by anti-cheat installers.
inline constexpr std::array<std::wstring_view, 9> kAntiCheatFolders = {
    L"EasyAntiCheat", L"EasyAntiCheat_EOS", L"BattlEye", L"EAAntiCheat", L"AntiCheatExpert",
    L"GameGuard",     L"XignCode",          L"Equ8",     L"anti_cheat",
};

inline std::wstring Lower(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t& c : out) {
        c = static_cast<wchar_t>(towlower(c));
    }
    return out;
}

inline std::wstring FileNameOf(std::wstring_view path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    return std::wstring(slash == std::wstring_view::npos ? path : path.substr(slash + 1));
}

inline bool IsBlockedExecutable(std::wstring_view exeName) {
    const std::wstring lower = Lower(exeName);
    for (std::wstring_view blocked : kBlockedExecutables) {
        if (lower == blocked) {
            return true;
        }
    }
    return false;
}

inline bool IsAntiCheatModule(std::wstring_view moduleName) {
    const std::wstring lower = Lower(moduleName);
    for (std::wstring_view m : kAntiCheatModules) {
        if (lower == m) {
            return true;
        }
    }
    return false;
}

// Looks for anti-cheat folders next to `exePath` and in its parent directory.
inline bool FindAntiCheatFolder(std::wstring_view exePath, std::wstring& found) {
    std::wstring dir(exePath);
    const std::size_t slash = dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return false;
    }
    dir.resize(slash);
    for (int level = 0; level < 2 && !dir.empty(); ++level) {
        for (std::wstring_view folder : kAntiCheatFolders) {
            const std::wstring candidate = dir + L"\\" + std::wstring(folder);
            const DWORD attributes = GetFileAttributesW(candidate.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                found = candidate;
                return true;
            }
        }
        const std::size_t up = dir.find_last_of(L"\\/");
        if (up == std::wstring::npos) {
            break;
        }
        dir.resize(up);
    }
    return false;
}

enum class Verdict { Clear, BlockedExecutable, AntiCheatModule, AntiCheatFolder, Inaccessible };

// Checks a process (by pid). `detail` names the reason. A process whose module list cannot be
// read is reported as Inaccessible (protected processes) and must be treated as unsafe.
inline Verdict CheckProcess(DWORD pid, std::wstring& detail) {
    wchar_t path[MAX_PATH * 2] = {};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        detail = L"process cannot be opened";
        return Verdict::Inaccessible;
    }
    DWORD length = static_cast<DWORD>(std::size(path));
    const BOOL named = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    if (!named) {
        detail = L"image path unavailable";
        return Verdict::Inaccessible;
    }
    const std::wstring exeName = FileNameOf(path);
    if (IsBlockedExecutable(exeName)) {
        detail = exeName;
        return Verdict::BlockedExecutable;
    }
    if (FindAntiCheatFolder(path, detail)) {
        return Verdict::AntiCheatFolder;
    }
    HANDLE snapshot = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 4 && snapshot == INVALID_HANDLE_VALUE; ++attempt) {
        snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);  // ERROR_BAD_LENGTH while the process loads modules
        if (snapshot == INVALID_HANDLE_VALUE && GetLastError() != ERROR_BAD_LENGTH) {
            break;
        }
    }
    if (snapshot == INVALID_HANDLE_VALUE) {
        detail = L"module list unavailable";
        return Verdict::Inaccessible;
    }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    Verdict verdict = Verdict::Clear;
    for (BOOL ok = Module32FirstW(snapshot, &entry); ok; ok = Module32NextW(snapshot, &entry)) {
        if (IsAntiCheatModule(entry.szModule)) {
            detail = entry.szModule;
            verdict = Verdict::AntiCheatModule;
            break;
        }
    }
    CloseHandle(snapshot);
    return verdict;
}

// Same checks for the calling process (used inside the hook DLL / Vulkan layer).
inline Verdict CheckCurrentProcess(std::wstring& detail) {
    wchar_t path[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    const std::wstring exeName = FileNameOf(path);
    if (IsBlockedExecutable(exeName)) {
        detail = exeName;
        return Verdict::BlockedExecutable;
    }
    if (FindAntiCheatFolder(path, detail)) {
        return Verdict::AntiCheatFolder;
    }
    for (std::wstring_view m : kAntiCheatModules) {
        if (GetModuleHandleW(std::wstring(m).c_str()) != nullptr) {
            detail = m;
            return Verdict::AntiCheatModule;
        }
    }
    return Verdict::Clear;
}

}  // namespace zelora::anticheat
