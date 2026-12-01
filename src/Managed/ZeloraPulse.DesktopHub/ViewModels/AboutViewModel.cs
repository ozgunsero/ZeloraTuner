using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Input;
using ZeloraPulse.Core.Common;
using ZeloraPulse.DesktopHub.Infrastructure;
using ZeloraPulse.DesktopHub.Services;
using ZeloraPulse.Localization;
using ZeloraPulse.Telemetry.Interop;

namespace ZeloraPulse.DesktopHub.ViewModels;

/// <summary>One open-source component listed on the About page (texts come from the embedded licenses/ files).</summary>
public sealed class ThirdPartyComponent : ObservableObject
{
    public ThirdPartyComponent(string name, string version, string license, string copyright, string url,
                               string usageKey, string shippingKey, string resourceName)
    {
        Name = name;
        Version = version;
        License = license;
        Copyright = copyright;
        Url = url;
        UsageKey = usageKey;
        ShippingKey = shippingKey;
        ResourceName = resourceName;
        Loc.Instance.LanguageChanged += () =>
        {
            OnPropertyChanged(nameof(Usage));
            OnPropertyChanged(nameof(Shipping));
        };
    }

    public string Name { get; }
    public string Version { get; }
    public string License { get; }
    public string Copyright { get; }
    public string Url { get; }
    public string UsageKey { get; }
    public string ShippingKey { get; }
    public string ResourceName { get; }
    public string Usage => Loc.Get(UsageKey);
    public string Shipping => Loc.Get(ShippingKey);
}

/// <summary>Modal license viewer opened from the third-party licenses tab.</summary>
public sealed class LicenseDialogViewModel(ThirdPartyComponent component, string text, ICommand openUrl, ICommand close)
{
    public ThirdPartyComponent Component { get; } = component;
    public string Text { get; } = text;
    public ICommand OpenUrlCommand { get; } = openUrl;
    public ICommand CloseCommand { get; } = close;
}

public sealed class AboutViewModel : ObservableObject
{
    public const string ProjectUrl = "https://github.com/ozgunsero/ZeloraPulse";
    private const string ApacheResource = "Licenses.LICENSE";

    private readonly AppServices _services;

    public AboutViewModel(AppServices services)
    {
        _services = services;
        Assembly assembly = Assembly.GetExecutingAssembly();
        string informational = assembly.GetCustomAttribute<AssemblyInformationalVersionAttribute>()?.InformationalVersion ?? "0.0.0";
        int plus = informational.IndexOf('+', StringComparison.Ordinal);
        Version = plus >= 0 ? informational[..plus] : informational;
        string revision = plus >= 0 ? informational[(plus + 1)..] : string.Empty;
        Build = revision.Length > 0 ? revision[..Math.Min(7, revision.Length)] : "—";
        Runtime = RuntimeInformation.FrameworkDescription;
        OperatingSystem = $"{RuntimeInformation.OSDescription} ({RuntimeInformation.OSArchitecture})";
        Ipc = $"v{IpcConstants.VersionMajor}.{IpcConstants.VersionMinor}";
        InstallFolder = AppContext.BaseDirectory.TrimEnd(Path.DirectorySeparatorChar);
        DataFolder = services.Workspace.Paths.Root;
        Copyright = $"© {Math.Max(2026, DateTime.Now.Year)} Zelora · Apache License 2.0";

        Components =
        [
            new ThirdPartyComponent("Dear ImGui", "1.91.9", "MIT", "© 2014-2025 Omar Cornut", "https://github.com/ocornut/imgui",
                                    "About_Use_ImGui", "About_Ship_Compiled", "Licenses.DearImGui-MIT.txt"),
            new ThirdPartyComponent("stb_rect_pack · stb_textedit · stb_truetype", "1.01 · 1.14 · 1.26", "MIT / Public Domain", "© 2017 Sean Barrett",
                                    "https://github.com/nothings/stb", "About_Use_Stb", "About_Ship_Compiled", "Licenses.stb-MIT-or-PublicDomain.txt"),
            new ThirdPartyComponent("Vulkan-Headers", "1.4.309", "Apache-2.0 / MIT", "© 2015-2023 The Khronos Group Inc.",
                                    "https://github.com/KhronosGroup/Vulkan-Headers", "About_Use_Vulkan", "About_Ship_BuildOnly", "Licenses.Vulkan-Headers.txt"),
            new ThirdPartyComponent(".NET / WPF", Environment.Version.ToString(2), "MIT", "© .NET Foundation and Contributors",
                                    "https://github.com/dotnet/runtime", "About_Use_DotNet", "About_Ship_Separate", "Licenses.dotnet-MIT.txt"),
        ];

        ShowOwnLicenseCommand = new RelayCommand(() => SelectedTab = 1);
        ShowThirdPartyCommand = new RelayCommand(() => SelectedTab = 2);
        OpenComponentCommand = new RelayCommand(parameter =>
        {
            if (parameter is ThirdPartyComponent component)
            {
                string text = ReadResource(component.ResourceName) ?? Loc.Get("About_LicenseMissing");
                _services.Dialogs.Show(new LicenseDialogViewModel(component, text, OpenUrlCommand!, _services.Dialogs.CloseCommand));
            }
        });
        OpenUrlCommand = new RelayCommand(parameter => OpenShell(parameter as string ?? ProjectUrl));
        OpenLicensesCommand = new RelayCommand(() => OpenShell(LicenseFolder), () => Directory.Exists(LicenseFolder));
        CopyInfoCommand = new RelayCommand(CopyInfo);
        Loc.Instance.LanguageChanged += () => OnPropertyChanged(nameof(ApacheLicenseText));
    }

    public string Version { get; }
    public string Build { get; }
    public string Runtime { get; }
    public string OperatingSystem { get; }
    public string Ipc { get; }
    public string InstallFolder { get; }
    public string DataFolder { get; }
    public string Copyright { get; }
    public string ProjectLink => ProjectUrl;
    public IReadOnlyList<ThirdPartyComponent> Components { get; }

    /// <summary>0 = About, 1 = Apache License 2.0, 2 = third-party licenses.</summary>
    public int SelectedTab { get; set => SetProperty(ref field, value); }

    public string ApacheLicenseText => ReadResource(ApacheResource) ?? Loc.Get("About_LicenseMissing");

    public ICommand ShowOwnLicenseCommand { get; }
    public ICommand ShowThirdPartyCommand { get; }
    public ICommand OpenComponentCommand { get; }
    public ICommand OpenUrlCommand { get; }
    public ICommand OpenLicensesCommand { get; }
    public ICommand CopyInfoCommand { get; }

    private static string LicenseFolder => Path.Combine(NativePayload.Directory, "licenses");

    private static string? ReadResource(string name)
    {
        using Stream? stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(name);
        if (stream is null)
        {
            return null;
        }
        using var reader = new StreamReader(stream, Encoding.UTF8);
        return reader.ReadToEnd().Replace("\r\n", "\n", StringComparison.Ordinal).Trim('\n', '﻿');
    }

    private static void OpenShell(string target)
    {
        try
        {
            Process.Start(new ProcessStartInfo(target) { UseShellExecute = true })?.Dispose();
        }
        catch (System.ComponentModel.Win32Exception)
        {
            // No handler registered for the target (e.g. no default browser); nothing else to do.
        }
    }

    private void CopyInfo()
    {
        var text = new StringBuilder()
            .AppendLine($"Zelora Pulse {Version} ({Build})")
            .AppendLine($"{Loc.Get("About_Runtime")}: {Runtime}")
            .AppendLine($"{Loc.Get("About_Os")}: {OperatingSystem}")
            .AppendLine($"{Loc.Get("About_Ipc")}: {Ipc}")
            .ToString();
        try
        {
            Clipboard.SetText(text);
            _services.Notify(Loc.Get("About_Copied"));
        }
        catch (COMException)
        {
            // Clipboard held open by another process; the user can simply retry.
        }
    }
}
