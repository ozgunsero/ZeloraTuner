using System.Text.Json;
using ZeloraTuner.Core.Benchmarks;

namespace ZeloraTuner.Companion;

/// <summary>Remote actions a companion client may trigger (only when control is allowed).</summary>
public enum CompanionAction
{
    ToggleOverlay,
    ToggleBenchmark,
    NextProfile,
    PreviousProfile,
    MuteAlerts,
}

/// <summary>
/// What the hub exposes to the web companion. Called from server threads: implementations
/// must be thread-safe (the hub marshals actions to its UI thread).
/// </summary>
public interface ICompanionHost
{
    /// <summary>Two-letter UI language and the localized strings the web UI needs.</summary>
    (string Language, IReadOnlyDictionary<string, string> Strings) GetStrings();

    /// <summary>Metric catalog for the web UI (id, unit, number format, localized label).</summary>
    void WriteMeta(Utf8JsonWriter writer);

    IReadOnlyList<BenchmarkRunInfo> ListBenchmarks();

    /// <summary>Loads a run by id; null when it does not exist.</summary>
    BenchmarkRun? LoadBenchmark(string id);

    /// <summary>Executes an action; false when it could not run (e.g. no game for a benchmark).</summary>
    bool Execute(CompanionAction action);
}
