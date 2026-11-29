<#
.SYNOPSIS
    Renders the Zelora Tuner brand assets (icon PNGs, multi-size .ico, logo lockups) from the
    vector definitions in this file, using WPF so no external image tools are needed.

.DESCRIPTION
    Output: assets\brand\
      zelora-icon-<size>.png   16 … 1024 px app icon
      zelora.ico               16/20/24/32/40/48/64/96/128/256 (PNG-compressed entries)
      zelora-logo-dark.png     horizontal lockup for dark backgrounds
      zelora-logo-light.png    horizontal lockup for light backgrounds
    The SVG masters (zelora-icon.svg, zelora-icon-small.svg, zelora-logo-*.svg) carry the same
    geometry; keep both in sync when the mark changes.
#>
[CmdletBinding()]
param([string]$OutDir)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationCore, PresentationFramework, WindowsBase

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $OutDir) { $OutDir = Join-Path $root 'assets\brand' }
New-Item -ItemType Directory -Force $OutDir | Out-Null

# ---------------------------------------------------------------------------
# Geometry (256 x 256 design grid) — identical to the SVG masters.
# ---------------------------------------------------------------------------
$Tile = 'M56,0 H200 A56,56 0 0 1 256,56 V200 A56,56 0 0 1 200,256 H56 A56,56 0 0 1 0,200 V56 A56,56 0 0 1 56,0 Z'
# Large mark: two bars + a frame-time trace (with one spike) as the diagonal of the Z.
$Bars = 'M56,44 H200 V76 H56 Z M56,180 H200 V212 H56 Z'
$Trace = 'M220,36 L148,108 L126,94 L114,160 L98,158 L36,220'
$TraceWidth = 28
$TraceClip = 'M0,76 H256 V180 H0 Z'
# Small mark (<= 32 px): a solid geometric Z that stays crisp on the pixel grid.
$SmallZ = 'M52,46 H204 V92 L116,164 H204 V210 H52 V164 L140,92 H52 Z'

$c = [Windows.Media.ColorConverter]
function New-Color([string]$hex) { [Windows.Media.Color]$c::ConvertFromString($hex) }

function New-TileBrush {
    $brush = New-Object Windows.Media.LinearGradientBrush
    $brush.StartPoint = New-Object Windows.Point(0, 0)
    $brush.EndPoint = New-Object Windows.Point(1, 1)
    $brush.GradientStops.Add((New-Object Windows.Media.GradientStop((New-Color '#FFFDBA74'), 0)))
    $brush.GradientStops.Add((New-Object Windows.Media.GradientStop((New-Color '#FFF97316'), 0.48)))
    $brush.GradientStops.Add((New-Object Windows.Media.GradientStop((New-Color '#FFC2410C'), 1)))
    $brush.Freeze()
    $brush
}

function New-MarkDrawing([bool]$small) {
    $group = New-Object Windows.Media.DrawingGroup
    $ink = New-Object Windows.Media.SolidColorBrush((New-Color '#FF0F172A'))
    $group.Children.Add((New-Object Windows.Media.GeometryDrawing((New-TileBrush), $null, [Windows.Media.Geometry]::Parse($Tile))))
    # soft top highlight
    $shine = New-Object Windows.Media.LinearGradientBrush((New-Color '#33FFFFFF'), (New-Color '#00FFFFFF'), 90)
    $group.Children.Add((New-Object Windows.Media.GeometryDrawing($shine, $null, [Windows.Media.Geometry]::Parse('M56,0 H200 A56,56 0 0 1 256,56 V112 H0 V56 A56,56 0 0 1 56,0 Z'))))
    if ($small) {
        $group.Children.Add((New-Object Windows.Media.GeometryDrawing($ink, $null, [Windows.Media.Geometry]::Parse($SmallZ))))
    } else {
        $group.Children.Add((New-Object Windows.Media.GeometryDrawing($ink, $null, [Windows.Media.Geometry]::Parse($Bars))))
        $pen = New-Object Windows.Media.Pen($ink, $TraceWidth)
        $pen.LineJoin = 'Round'; $pen.StartLineCap = 'Flat'; $pen.EndLineCap = 'Flat'
        # the trace is clipped to the Z's outer box so its ends sit flush with the bars
        $traceGroup = New-Object Windows.Media.DrawingGroup
        $traceGroup.ClipGeometry = [Windows.Media.Geometry]::Parse($TraceClip)
        $traceGroup.Children.Add((New-Object Windows.Media.GeometryDrawing($null, $pen, [Windows.Media.Geometry]::Parse($Trace))))
        $group.Children.Add($traceGroup)
    }
    $group.Freeze()
    $group
}

function Save-Png([Windows.Media.Imaging.BitmapSource]$bitmap, [string]$path) {
    $encoder = New-Object Windows.Media.Imaging.PngBitmapEncoder
    $encoder.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create($bitmap))
    $stream = [IO.File]::Create($path)
    try { $encoder.Save($stream) } finally { $stream.Dispose() }
}

function Render-Icon([int]$size) {
    $visual = New-Object Windows.Media.DrawingVisual
    $dc = $visual.RenderOpen()
    $scale = $size / 256.0
    $dc.PushTransform((New-Object Windows.Media.ScaleTransform($scale, $scale)))
    $dc.DrawDrawing((New-MarkDrawing ($size -le 32)))
    $dc.Pop()
    $dc.Close()
    $bitmap = New-Object Windows.Media.Imaging.RenderTargetBitmap($size, $size, 96, 96, [Windows.Media.PixelFormats]::Pbgra32)
    $bitmap.Render($visual)
    $bitmap.Freeze()
    $bitmap
}

function Render-Logo([bool]$dark) {
    $height = 160; $markSize = 128; $pad = 16
    $ink = if ($dark) { '#FFF8FAFC' } else { '#FF0F172A' }
    $sub = if ($dark) { '#FF94A3B8' } else { '#FF475569' }
    $face = New-Object Windows.Media.Typeface((New-Object Windows.Media.FontFamily('Segoe UI Variable Display, Segoe UI')), [Windows.FontStyles]::Normal, [Windows.FontWeights]::Bold, [Windows.FontStretches]::Normal)
    $faceLight = New-Object Windows.Media.Typeface((New-Object Windows.Media.FontFamily('Segoe UI Variable Display, Segoe UI')), [Windows.FontStyles]::Normal, [Windows.FontWeights]::Light, [Windows.FontStretches]::Normal)
    $culture = [Globalization.CultureInfo]::InvariantCulture
    $title = New-Object Windows.Media.FormattedText('ZELORA', $culture, 'LeftToRight', $face, 64, (New-Object Windows.Media.SolidColorBrush((New-Color $ink))), 1.0)
    $title2 = New-Object Windows.Media.FormattedText('TUNER', $culture, 'LeftToRight', $faceLight, 64, (New-Object Windows.Media.SolidColorBrush((New-Color '#FFF97316'))), 1.0)
    $tag = New-Object Windows.Media.FormattedText(('PERFORMANCE  {0}  TELEMETRY  {0}  OVERLAY' -f [char]0x00B7), $culture, 'LeftToRight', $faceLight, 17, (New-Object Windows.Media.SolidColorBrush((New-Color $sub))), 1.0)
    $textX = $pad + $markSize + 28
    $width = [int][Math]::Ceiling($textX + [Math]::Max($title.WidthIncludingTrailingWhitespace + 18 + $title2.Width, $tag.Width) + $pad + 8)

    $visual = New-Object Windows.Media.DrawingVisual
    $dc = $visual.RenderOpen()
    $s = $markSize / 256.0
    $markTop = ($height - $markSize) / 2
    $dc.PushTransform((New-Object Windows.Media.TranslateTransform($pad, $markTop)))
    $dc.PushTransform((New-Object Windows.Media.ScaleTransform($s, $s)))
    $dc.DrawDrawing((New-MarkDrawing $false))
    $dc.Pop(); $dc.Pop()
    $dc.DrawText($title, (New-Object Windows.Point($textX, 26)))
    $dc.DrawText($title2, (New-Object Windows.Point(($textX + $title.WidthIncludingTrailingWhitespace + 18), 26)))
    $dc.DrawText($tag, (New-Object Windows.Point(($textX + 3), 108)))
    $dc.Close()
    $bitmap = New-Object Windows.Media.Imaging.RenderTargetBitmap($width, $height, 96, 96, [Windows.Media.PixelFormats]::Pbgra32)
    $bitmap.Render($visual)
    $bitmap.Freeze()
    $bitmap
}

# --- PNG icons -------------------------------------------------------------
$pngSizes = 16, 20, 24, 32, 40, 48, 64, 96, 128, 256, 512, 1024
$pngBytes = @{}
foreach ($size in $pngSizes) {
    $path = Join-Path $OutDir "zelora-icon-$size.png"
    Save-Png (Render-Icon $size) $path
    $pngBytes[$size] = [IO.File]::ReadAllBytes($path)
}

# --- .ico (PNG entries; supported since Windows Vista) ----------------------
$icoSizes = 16, 20, 24, 32, 40, 48, 64, 96, 128, 256
$ms = New-Object IO.MemoryStream
$w = New-Object IO.BinaryWriter($ms)
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$icoSizes.Count)
$offset = 6 + 16 * $icoSizes.Count
foreach ($size in $icoSizes) {
    $dim = if ($size -ge 256) { 0 } else { $size }
    $w.Write([byte]$dim); $w.Write([byte]$dim); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([uint16]1); $w.Write([uint16]32)
    $w.Write([uint32]$pngBytes[$size].Length); $w.Write([uint32]$offset)
    $offset += $pngBytes[$size].Length
}
foreach ($size in $icoSizes) { $w.Write($pngBytes[$size]) }
$w.Flush()
[IO.File]::WriteAllBytes((Join-Path $OutDir 'zelora.ico'), $ms.ToArray())

# --- Logo lockups ------------------------------------------------------------
Save-Png (Render-Logo $true) (Join-Path $OutDir 'zelora-logo-dark.png')
Save-Png (Render-Logo $false) (Join-Path $OutDir 'zelora-logo-light.png')

Get-ChildItem $OutDir -File | ForEach-Object { '{0,-28} {1,9:N0} bytes' -f $_.Name, $_.Length }
