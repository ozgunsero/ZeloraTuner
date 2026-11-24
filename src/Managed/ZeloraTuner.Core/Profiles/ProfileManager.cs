using System.Collections.ObjectModel;
using ZeloraTuner.Core.Common;

namespace ZeloraTuner.Core.Profiles;

public sealed class GameProfile : ObservableObject
{
    public string Id { get; set => SetProperty(ref field, value); } = Guid.NewGuid().ToString("N")[..10];
    public string Name { get; set => SetProperty(ref field, value); } = "Profile";
    /// <summary>Executable names that activate this profile (e.g. "cs2.exe").</summary>
    public ObservableCollection<string> ProcessNames { get; set => SetProperty(ref field, value); } = [];
    public string LayoutId { get; set => SetProperty(ref field, value); } = "detailed";
    public bool OverlayEnabled { get; set => SetProperty(ref field, value); } = true;
    /// <summary>Draw inside the game (mode B render hook / Vulkan layer) instead of the external overlay.</summary>
    public bool InGameOverlay { get; set => SetProperty(ref field, value); }
    public bool IsDefault { get; set => SetProperty(ref field, value); }

    public bool Matches(string processName) =>
        ProcessNames.Any(p => string.Equals(p.Trim(), processName, StringComparison.OrdinalIgnoreCase));
}

public sealed class ProfileStore
{
    public List<GameProfile> Profiles { get; set; } = [];

    public static ProfileStore CreateDefaults() => new()
    {
        Profiles =
        [
            new GameProfile { Id = "default", Name = "Default", LayoutId = "detailed", IsDefault = true },
            new GameProfile { Id = "competitive", Name = "Competitive", LayoutId = "minimal", ProcessNames = ["cs2.exe", "VALORANT-Win64-Shipping.exe", "r5apex.exe"] },
        ],
    };
}

/// <summary>
/// Owns the game profiles and decides which one is active: automatically from the
/// telemetry target process, or manually (hotkey / UI) until the target changes.
/// </summary>
public sealed class ProfileManager : ObservableObject
{
    private string _lastTarget = string.Empty;
    private bool _manualOverride;

    public ObservableCollection<GameProfile> Profiles { get; } = [];

    public bool AutoSwitch { get; set => SetProperty(ref field, value); } = true;

    public GameProfile? ActiveProfile
    {
        get;
        private set => SetProperty(ref field, value);
    }

    public event Action<GameProfile>? ActiveProfileChanged;

    public void Load(ProfileStore store, string? activeProfileId)
    {
        Profiles.Clear();
        foreach (GameProfile p in store.Profiles)
        {
            Profiles.Add(p);
        }
        EnsureDefault();
        Activate(Profiles.FirstOrDefault(p => p.Id == activeProfileId) ?? DefaultProfile, manual: false);
    }

    public ProfileStore ToStore() => new() { Profiles = [.. Profiles] };

    public GameProfile DefaultProfile => Profiles.FirstOrDefault(p => p.IsDefault) ?? Profiles[0];

    public GameProfile? FindForProcess(string processName) =>
        string.IsNullOrEmpty(processName) ? null : Profiles.FirstOrDefault(p => p.Matches(processName));

    /// <summary>Called whenever the frame-analysis target process changes ("" = none).</summary>
    public void OnTargetProcessChanged(string processName)
    {
        if (string.Equals(processName, _lastTarget, StringComparison.OrdinalIgnoreCase))
        {
            return;
        }
        _lastTarget = processName;
        _manualOverride = false;
        if (!AutoSwitch)
        {
            return;
        }
        Activate(FindForProcess(processName) ?? DefaultProfile, manual: false);
    }

    public void Activate(GameProfile profile, bool manual = true)
    {
        _manualOverride = manual;
        if (!ReferenceEquals(ActiveProfile, profile))
        {
            ActiveProfile = profile;
            ActiveProfileChanged?.Invoke(profile);
        }
    }

    public void Cycle(int direction)
    {
        if (Profiles.Count == 0)
        {
            return;
        }
        int index = ActiveProfile is null ? 0 : Profiles.IndexOf(ActiveProfile);
        index = ((index + direction) % Profiles.Count + Profiles.Count) % Profiles.Count;
        Activate(Profiles[index]);
    }

    public bool IsManualOverride => _manualOverride;

    public GameProfile Add(string name, string layoutId)
    {
        var profile = new GameProfile { Name = name, LayoutId = layoutId };
        Profiles.Add(profile);
        return profile;
    }

    public void Remove(GameProfile profile)
    {
        if (profile.IsDefault)
        {
            return;
        }
        Profiles.Remove(profile);
        if (ReferenceEquals(ActiveProfile, profile))
        {
            Activate(DefaultProfile, manual: false);
        }
    }

    /// <summary>Re-points profiles that reference a deleted layout.</summary>
    public void ReplaceLayout(string removedLayoutId, string fallbackLayoutId)
    {
        foreach (GameProfile p in Profiles.Where(p => p.LayoutId == removedLayoutId))
        {
            p.LayoutId = fallbackLayoutId;
        }
    }

    private void EnsureDefault()
    {
        if (Profiles.Count == 0)
        {
            Profiles.Add(new GameProfile { Id = "default", Name = "Default", IsDefault = true });
        }
        if (!Profiles.Any(p => p.IsDefault))
        {
            Profiles[0].IsDefault = true;
        }
    }
}
