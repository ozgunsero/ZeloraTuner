using System.ComponentModel;
using System.Globalization;
using System.Resources;

namespace ZeloraTuner.Localization;

public sealed record LanguageOption(string Code, string NativeName);

/// <summary>
/// Runtime-switchable string table backed by Strings.resx (EN, neutral), Strings.tr.resx and
/// Strings.de.resx. WPF binds to the indexer ("[Key]"); changing <see cref="Language"/> raises
/// "Item[]" so every bound text refreshes without restarting the application.
/// </summary>
public sealed class Loc : INotifyPropertyChanged
{
    public static readonly IReadOnlyList<string> SupportedCodes = ["tr", "en", "de"];

    private static readonly ResourceManager Resources = new("ZeloraTuner.Localization.Strings", typeof(Loc).Assembly);

    private Loc()
    {
        Culture = Resolve(string.Empty);
    }

    public static Loc Instance { get; } = new();

    public event PropertyChangedEventHandler? PropertyChanged;

    /// <summary>Raised after the language changed (UI thread of the caller).</summary>
    public event Action? LanguageChanged;

    public CultureInfo Culture { get; private set; }

    /// <summary>"tr", "en", "de" or "" (follow Windows).</summary>
    public string Language { get; private set; } = string.Empty;

    public string this[string key] => Resources.GetString(key, Culture) ?? $"#{key}";

    public static string Get(string key) => Instance[key];

    public static string Format(string key, params object?[] args) => string.Format(Instance.Culture, Instance[key], args);

    public static IReadOnlyList<LanguageOption> Languages { get; } =
    [
        new(string.Empty, "Windows"),
        new("tr", "Türkçe"),
        new("en", "English"),
        new("de", "Deutsch"),
    ];

    public void SetLanguage(string? code)
    {
        Language = code ?? string.Empty;
        Culture = Resolve(Language);
        CultureInfo.DefaultThreadCurrentUICulture = Culture;
        CultureInfo.DefaultThreadCurrentCulture = Culture;
        CultureInfo.CurrentUICulture = Culture;
        CultureInfo.CurrentCulture = Culture;
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs("Item[]"));
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Culture)));
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Language)));
        LanguageChanged?.Invoke();
    }

    public static CultureInfo Resolve(string code)
    {
        if (string.IsNullOrWhiteSpace(code))
        {
            string system = CultureInfo.InstalledUICulture.TwoLetterISOLanguageName;
            code = SupportedCodes.Contains(system) ? system : "en";
        }
        return code switch
        {
            "tr" => CultureInfo.GetCultureInfo("tr-TR"),
            "de" => CultureInfo.GetCultureInfo("de-DE"),
            _ => CultureInfo.GetCultureInfo("en-US"),
        };
    }

    /// <summary>All key/value pairs defined for exactly this culture (no fallback). Used by tests.</summary>
    public static IReadOnlyDictionary<string, string> GetTable(CultureInfo culture)
    {
        var result = new Dictionary<string, string>(StringComparer.Ordinal);
        ResourceSet? set = Resources.GetResourceSet(culture, createIfNotExists: true, tryParents: false);
        if (set is null)
        {
            return result;
        }
        foreach (System.Collections.DictionaryEntry entry in set)
        {
            if (entry.Key is string key && entry.Value is string value)
            {
                result[key] = value;
            }
        }
        return result;
    }
}
