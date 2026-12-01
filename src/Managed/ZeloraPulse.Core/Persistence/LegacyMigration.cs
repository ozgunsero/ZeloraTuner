namespace ZeloraPulse.Core.Persistence;

/// <summary>
/// Moves a user over from the app's former name, "Zelora Tuner" (≤ 0.6.0): settings, layouts, profiles, alerts and
/// benchmarks are copied from %APPDATA%\ZeloraTuner once, and the old extracted binaries / downloads under
/// %LOCALAPPDATA%\ZeloraTuner are removed. The old data folder itself is kept as a backup.
/// </summary>
public static class LegacyMigration
{
    public const string LegacyFolderName = "ZeloraTuner";

    public static string LegacyDataRoot =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), LegacyFolderName);

    public static string LegacyLocalRoot =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), LegacyFolderName);

    /// <summary>
    /// Copies <paramref name="legacyRoot"/> into <paramref name="targetRoot"/> when the target does not exist yet
    /// (first start under the new name). Returns true when something was copied.
    /// </summary>
    public static bool MigrateData(string legacyRoot, string targetRoot)
    {
        if (Directory.Exists(targetRoot) || !Directory.Exists(legacyRoot))
        {
            return false;
        }
        // copy into a temporary sibling first so a half-finished copy never looks like a complete data folder
        string staging = targetRoot.TrimEnd(Path.DirectorySeparatorChar) + ".migrating";
        if (Directory.Exists(staging))
        {
            Directory.Delete(staging, recursive: true);
        }
        CopyDirectory(legacyRoot, staging);
        Directory.Move(staging, targetRoot);
        return true;
    }

    /// <summary>Best-effort removal of the old %LOCALAPPDATA%\ZeloraTuner (extracted binaries, update downloads).</summary>
    public static void CleanupLocal(string legacyLocalRoot)
    {
        try
        {
            if (Directory.Exists(legacyLocalRoot))
            {
                Directory.Delete(legacyLocalRoot, recursive: true);
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            // a file is still in use (e.g. an old engine still running); try again on the next start
        }
    }

    private static void CopyDirectory(string source, string destination)
    {
        Directory.CreateDirectory(destination);
        foreach (string file in Directory.EnumerateFiles(source))
        {
            File.Copy(file, Path.Combine(destination, Path.GetFileName(file)), overwrite: true);
        }
        foreach (string directory in Directory.EnumerateDirectories(source))
        {
            CopyDirectory(directory, Path.Combine(destination, Path.GetFileName(directory)));
        }
    }
}
