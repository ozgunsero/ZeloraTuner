<#
.SYNOPSIS
    Builds Zelora Tuner (Release | x64) and packages the distributable into <repo>\release.

.DESCRIPTION
    Output (outside src/, ignored by git):
      release\ZeloraTuner-<version>-win-x64\            ready-to-run folder
      release\ZeloraTuner-<version>-win-x64.zip         the same folder zipped
      release\ZeloraTuner-<version>-win-x64-symbols.zip PDBs for crash analysis
      release\SHA256SUMS.txt                            checksums of both archives
    Test executables, import libraries and PDBs are not part of the main package.

.PARAMETER SkipBuild
    Package the existing bin\x64\Release output without rebuilding.
#>
[CmdletBinding()]
param([switch]$SkipBuild)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'bin\x64\Release'

[xml]$props = Get-Content (Join-Path $root 'build\ZeloraTuner.Managed.props')
$version = ($props.Project.PropertyGroup | Where-Object { $_.Version } | Select-Object -First 1).Version
$name = "ZeloraTuner-$version-win-x64"
$releaseDir = Join-Path $root 'release'
$stage = Join-Path $releaseDir $name

if (-not $SkipBuild) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $msbuild = & $vswhere -latest -prerelease -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\amd64\MSBuild.exe' | Select-Object -First 1
    if (-not $msbuild) { throw 'MSBuild was not found (Visual Studio with the C++ workload is required).' }
    $projects = @(
        'src\Native\ZeloraTuner.TelemetryHost\ZeloraTuner.TelemetryHost.vcxproj',
        'src\Native\ZeloraTuner.TelemetryConsole\ZeloraTuner.TelemetryConsole.vcxproj',
        'src\Native\ZeloraTuner.Overlay\ZeloraTuner.Overlay.vcxproj',
        'src\Native\ZeloraTuner.RenderHook\ZeloraTuner.RenderHook.vcxproj',
        'src\Native\ZeloraTuner.Injector\ZeloraTuner.Injector.vcxproj'
    )
    foreach ($project in $projects) {
        Write-Host "Building $project"
        & $msbuild (Join-Path $root $project) /p:Configuration=Release /p:Platform=x64 /m /nologo /v:minimal /restore
        if ($LASTEXITCODE -ne 0) { throw "Build failed: $project" }
    }
    Write-Host 'Building ZeloraTuner.DesktopHub'
    & dotnet build (Join-Path $root 'src\Managed\ZeloraTuner.DesktopHub\ZeloraTuner.DesktopHub.csproj') -c Release -p:Platform=x64 -nologo -v:minimal
    if ($LASTEXITCODE -ne 0) { throw 'Build failed: ZeloraTuner.DesktopHub' }
}

$files = @(
    'ZeloraTuner.DesktopHub.exe', 'ZeloraTuner.DesktopHub.dll', 'ZeloraTuner.DesktopHub.deps.json', 'ZeloraTuner.DesktopHub.runtimeconfig.json',
    'ZeloraTuner.Core.dll', 'ZeloraTuner.Telemetry.Client.dll', 'ZeloraTuner.Localization.dll', 'ZeloraTuner.Companion.dll',
    'ZeloraTuner.TelemetryHost.exe', 'ZeloraTuner.TelemetryConsole.exe', 'ZeloraTuner.Overlay.exe',
    'ZeloraTuner.RenderHook.dll', 'ZeloraTuner.VulkanLayer.json', 'ZeloraTuner.Injector.exe',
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

$sums = foreach ($archive in @($zip, $symbolsZip)) {
    '{0}  {1}' -f (Get-FileHash $archive -Algorithm SHA256).Hash.ToLowerInvariant(), (Split-Path -Leaf $archive)
}
Set-Content -Path (Join-Path $releaseDir 'SHA256SUMS.txt') -Value $sums -Encoding ascii

Write-Host "Release ready: $releaseDir"
Get-ChildItem $releaseDir -File | ForEach-Object { '{0,-48} {1,10:N0} bytes' -f $_.Name, $_.Length }
