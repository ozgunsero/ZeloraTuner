using ZeloraPulse.Core.Profiles;

namespace ZeloraPulse.Core.InGame;

/// <summary>Where the in-game overlay (mode B, render hook / Vulkan layer) may run.</summary>
public enum InGameOverlayMode
{
    /// <summary>Never: the external overlay (mode A) is used for every game.</summary>
    Disabled,
    /// <summary>Only in games whose profile has "in-game overlay" switched on (default).</summary>
    WhitelistOnly,
    /// <summary>Every game except the block lists (built-in anti-cheat titles + user list).</summary>
    AllowAll,
}

public enum HookDecision
{
    Allowed,
    ModeDisabled,
    NotWhitelisted,
    Blocked,
    UnsupportedApi,
}

/// <summary>
/// Decides whether the hub may load the render hook into a game. The built-in list mirrors
/// the native one (src/Native/Shared/AntiCheat.h, compared by the test suite through
/// ZeloraPulse.Injector.exe --list-blocked); the injector and the hook re-check anti-cheat
/// modules and folders natively before anything is written into the game.
/// </summary>
public static class HookPolicy
{
    public static IReadOnlyList<string> BuiltInBlockedExecutables { get; } =
    [
        "valorant-win64-shipping.exe", "valorant.exe", "leagueoflegends.exe", "league of legends.exe",
        "cs2.exe", "csgo.exe", "dota2.exe", "r5apex.exe",
        "r5apex_dx12.exe", "fortniteclient-win64-shipping.exe", "rainbowsix.exe",
        "rainbowsix_be.exe", "tslgame.exe", "escapefromtarkov.exe", "destiny2.exe",
        "overwatch.exe", "cod.exe", "modernwarfare.exe", "blackops6.exe",
        "rustclient.exe", "dayz_x64.exe", "arma3_x64.exe", "eldenring.exe",
        "gta5.exe", "gta5_enhanced.exe", "deadbydaylight-win64-shipping.exe",
        "huntgame.exe", "discovery.exe", "marvel-win64-shipping.exe", "bf2042.exe",
        "haloinfinite.exe", "fallguys_client_game.exe", "robloxplayerbeta.exe", "naraka.exe",
    ];

    public static bool IsBlocked(string processName, IEnumerable<string> userBlocked) =>
        BuiltInBlockedExecutables.Contains(processName, StringComparer.OrdinalIgnoreCase) ||
        userBlocked.Any(b => string.Equals(b.Trim(), processName, StringComparison.OrdinalIgnoreCase));

    public static HookDecision Decide(string processName, InGameOverlayMode mode, GameProfile? profile, IEnumerable<string> userBlocked)
    {
        if (mode == InGameOverlayMode.Disabled)
        {
            return HookDecision.ModeDisabled;
        }
        if (string.IsNullOrWhiteSpace(processName) || IsBlocked(processName, userBlocked))
        {
            return HookDecision.Blocked;
        }
        if (mode == InGameOverlayMode.WhitelistOnly && (profile is null || !profile.InGameOverlay || !profile.Matches(processName)))
        {
            return HookDecision.NotWhitelisted;
        }
        return HookDecision.Allowed;
    }

    /// <summary>
    /// Executables the Vulkan layer may activate in (runtime.json "inGame.allowedProcesses"):
    /// whitelisted profile executables minus the block lists, or "*" in AllowAll mode.
    /// </summary>
    public static List<string> AllowedProcesses(InGameOverlayMode mode, IEnumerable<GameProfile> profiles, IReadOnlyCollection<string> userBlocked) =>
        mode switch
        {
            InGameOverlayMode.Disabled => [],
            InGameOverlayMode.AllowAll => ["*"],
            _ =>
            [
                .. profiles.Where(p => p.InGameOverlay)
                    .SelectMany(p => p.ProcessNames)
                    .Select(n => n.Trim())
                    .Where(n => n.Length > 0 && !IsBlocked(n, userBlocked))
                    .Distinct(StringComparer.OrdinalIgnoreCase),
            ],
        };
}
