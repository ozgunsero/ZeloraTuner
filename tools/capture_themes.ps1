<#
.SYNOPSIS
    Captures the hub's dashboard in every colour theme, night and day, and writes the Settings theme-card
    previews to src\Managed\ZeloraPulse.DesktopHub\Assets\Themes\<theme>-<night|day>.png (480 x 302).

.DESCRIPTION
    Uses the hub's own "--capture <dir>" mode with "--theme" / "--appearance" overrides and a throw-away data
    folder (demo data, default layout), so the screenshots never contain personal paths or settings.
    Build the hub first (Release x64); rebuild afterwards so the new PNGs are embedded.
#>
[CmdletBinding()]
param(
    [string]$Hub,
    [int]$Width = 480
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationCore, WindowsBase

$root = Split-Path -Parent $PSScriptRoot
if (-not $Hub) { $Hub = Join-Path $root 'bin\x64\Release\ZeloraPulse.DesktopHub.exe' }
$target = Join-Path $root 'src\Managed\ZeloraPulse.DesktopHub\Assets\Themes'
New-Item -ItemType Directory -Force $target | Out-Null
$work = Join-Path ([IO.Path]::GetTempPath()) ('zelora-theme-capture-' + [guid]::NewGuid().ToString('N').Substring(0, 8))

function Save-Thumbnail([string]$source, [string]$destination) {
    $image = New-Object Windows.Media.Imaging.BitmapImage
    $image.BeginInit()
    $image.UriSource = $source
    $image.DecodePixelWidth = $Width
    $image.CacheOption = 'OnLoad'
    $image.EndInit()
    $encoder = New-Object Windows.Media.Imaging.PngBitmapEncoder
    $encoder.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create($image))
    $stream = [IO.File]::Create($destination)
    try { $encoder.Save($stream) } finally { $stream.Dispose() }
}

try {
    foreach ($theme in 'pulse', 'nebula', 'glacier', 'aurora', 'crimson') {
        foreach ($mode in 'Night', 'Day') {
            $shots = Join-Path $work "$theme-$mode"
            $process = Start-Process $Hub -PassThru -ArgumentList @(
                '--data-dir', "`"$(Join-Path $work 'data')`"", '--theme', $theme, '--appearance', $mode, '--capture', "`"$shots`"")
            if (-not $process.WaitForExit(180000)) { $process.Kill(); throw "capture timed out ($theme, $mode)" }
            $dashboard = Get-ChildItem $shots -Filter '0_*.png' | Select-Object -First 1
            if (-not $dashboard) { throw "no dashboard capture ($theme, $mode)" }
            $name = "$theme-$($mode.ToLowerInvariant()).png"
            Save-Thumbnail $dashboard.FullName (Join-Path $target $name)
            '{0,-22} ok' -f $name
        }
    }
} finally {
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
}
