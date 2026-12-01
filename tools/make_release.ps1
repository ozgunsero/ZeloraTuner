<#
.SYNOPSIS
    Builds Zelora Pulse (Release | x64) and packages the distributable into <repo>\release.

.DESCRIPTION
    Output (outside src/, ignored by git):
      release\ZeloraPulse-<version>-win-x64\            ready-to-run folder
      release\ZeloraPulse-<version>-win-x64.zip         the same folder zipped
      release\ZeloraPulse-<version>-win-x64.exe         single-file build: self-contained (no .NET install
                                                       needed), native tools embedded and extracted to
                                                       %LOCALAPPDATA%\ZeloraPulse\bin on first start
      release\ZeloraPulse-<version>-win-x64-symbols.zip PDBs for crash analysis
      release\ZeloraTuner-<ver>-win-x64.exe             same exe under the pre-0.7 name (updater of old installs)
      release\SHA256SUMS.txt                            checksums of the published files
    Test executables, import libraries and PDBs are not part of the main package.

.PARAMETER SkipBuild
    Package the existing bin\x64\Release output without rebuilding (the single-file exe is still published).

.PARAMETER OnlineRestore
    Let the single-file publish restore the .NET runtime packs from nuget.org. By default it restores
    only from the local NuGet cache (%USERPROFILE%\.nuget\packages) and fails if the packs are missing.
#>
[CmdletBinding()]
param([switch]$SkipBuild, [switch]$OnlineRestore)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'bin\x64\Release'

[xml]$props = Get-Content (Join-Path $root 'build\ZeloraPulse.Managed.props')
$version = ($props.Project.PropertyGroup | Where-Object { $_.Version } | Select-Object -First 1).Version
$name = "ZeloraPulse-$version-win-x64"
$releaseDir = Join-Path $root 'release'
$stage = Join-Path $releaseDir $name

if (-not $SkipBuild) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $msbuild = & $vswhere -latest -prerelease -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\amd64\MSBuild.exe' | Select-Object -First 1
    if (-not $msbuild) { throw 'MSBuild was not found (Visual Studio with the C++ workload is required).' }
    $projects = @(
        'src\Native\ZeloraPulse.TelemetryHost\ZeloraPulse.TelemetryHost.vcxproj',
        'src\Native\ZeloraPulse.TelemetryConsole\ZeloraPulse.TelemetryConsole.vcxproj',
        'src\Native\ZeloraPulse.Overlay\ZeloraPulse.Overlay.vcxproj',
        'src\Native\ZeloraPulse.RenderHook\ZeloraPulse.RenderHook.vcxproj',
        'src\Native\ZeloraPulse.Injector\ZeloraPulse.Injector.vcxproj'
    )
    foreach ($project in $projects) {
        Write-Host "Building $project"
        & $msbuild (Join-Path $root $project) /p:Configuration=Release /p:Platform=x64 /m /nologo /v:minimal /restore
        if ($LASTEXITCODE -ne 0) { throw "Build failed: $project" }
    }
    Write-Host 'Building ZeloraPulse.DesktopHub'
    & dotnet build (Join-Path $root 'src\Managed\ZeloraPulse.DesktopHub\ZeloraPulse.DesktopHub.csproj') -c Release -p:Platform=x64 -nologo -v:minimal
    if ($LASTEXITCODE -ne 0) { throw 'Build failed: ZeloraPulse.DesktopHub' }
}

$files = @(
    'ZeloraPulse.DesktopHub.exe', 'ZeloraPulse.DesktopHub.dll', 'ZeloraPulse.DesktopHub.deps.json', 'ZeloraPulse.DesktopHub.runtimeconfig.json',
    'ZeloraPulse.Core.dll', 'ZeloraPulse.Telemetry.Client.dll', 'ZeloraPulse.Localization.dll', 'ZeloraPulse.Companion.dll',
    'ZeloraPulse.TelemetryHost.exe', 'ZeloraPulse.TelemetryConsole.exe', 'ZeloraPulse.Overlay.exe',
    'ZeloraPulse.RenderHook.dll', 'ZeloraPulse.VulkanLayer.json', 'ZeloraPulse.Injector.exe',
    'LICENSE', 'NOTICE', 'THIRD_PARTY_NOTICES.md'
)
$folders = @('tr', 'de', 'licenses')

if (Test-Path $releaseDir) { Remove-Item $releaseDir -Recurse -Force }
New-Item -ItemType Directory -Force $stage | Out-Null

foreach ($file in $files) {
    $source = Join-Path $bin $file
    if (-not (Test-Path $source)) { throw "Missing build output: $file" }
    Copy-Item $source $stage
}
foreach ($folder in $folders) {
    $source = Join-Path $bin $folder
    if (-not (Test-Path $source)) { throw "Missing build output folder: $folder" }
    Copy-Item $source (Join-Path $stage $folder) -Recurse
}
Copy-Item (Join-Path $root 'README.md') $stage

$zip = Join-Path $releaseDir "$name.zip"
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal

$symbolsStage = Join-Path $releaseDir 'symbols'
New-Item -ItemType Directory -Force $symbolsStage | Out-Null
foreach ($file in $files | Where-Object { $_ -match '\.(exe|dll)$' }) {
    $pdb = Join-Path $bin ([IO.Path]::ChangeExtension($file, '.pdb'))
    if (Test-Path $pdb) { Copy-Item $pdb $symbolsStage -Force }
}
$symbolsZip = Join-Path $releaseDir "$name-symbols.zip"
Compress-Archive -Path (Join-Path $symbolsStage '*') -DestinationPath $symbolsZip -CompressionLevel Optimal
Remove-Item $symbolsStage -Recurse -Force

# --- Single-file exe ---------------------------------------------------------
Write-Host 'Publishing single-file ZeloraPulse.DesktopHub'
$singleRoot = Join-Path $root 'obj\singlefile'
if (Test-Path $singleRoot) { Remove-Item $singleRoot -Recurse -Force }
$publishArgs = @(
    'publish', (Join-Path $root 'src\Managed\ZeloraPulse.DesktopHub\ZeloraPulse.DesktopHub.csproj'),
    '-c', 'Release', '-p:Platform=x64', '-p:ZeloraSingleFile=true',
    "-p:OutputPath=$singleRoot\bin\", '-p:IntermediateOutputPath=obj\singlefile\',
    '-o', (Join-Path $singleRoot 'publish'), '-nologo', '-v:minimal'
)
if (-not $OnlineRestore) { $publishArgs += @('--source', (Join-Path $env:USERPROFILE '.nuget\packages')) }
& dotnet @publishArgs
if ($LASTEXITCODE -ne 0) { throw 'Single-file publish failed (use -OnlineRestore if the runtime packs are not cached).' }
$singleExe = Join-Path $releaseDir "$name.exe"
Copy-Item (Join-Path $singleRoot 'publish\ZeloraPulse.DesktopHub.exe') $singleExe

# Installs of "Zelora Tuner" (<= 0.6.0) look for ZeloraTuner-<version>-win-x64.exe in the latest release:
# publish the same file under that name too, so their in-app updater finds Zelora Pulse and switches over.
$legacyExe = Join-Path $releaseDir (($name -replace '^ZeloraPulse-', 'ZeloraTuner-') + '.exe')
Copy-Item $singleExe $legacyExe

$sums = foreach ($archive in @($zip, $singleExe, $legacyExe, $symbolsZip)) {
    '{0}  {1}' -f (Get-FileHash $archive -Algorithm SHA256).Hash.ToLowerInvariant(), (Split-Path -Leaf $archive)
}
Set-Content -Path (Join-Path $releaseDir 'SHA256SUMS.txt') -Value $sums -Encoding ascii

Write-Host "Release ready: $releaseDir"
Get-ChildItem $releaseDir -File | ForEach-Object { '{0,-48} {1,10:N0} bytes' -f $_.Name, $_.Length }
