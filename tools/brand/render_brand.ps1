<#
.SYNOPSIS
    Renders the Zelora Pulse brand assets (icon PNGs, multi-size .ico, logo lockups and the SVG masters)
    from the vector definitions in this file, using WPF so no external image tools are needed.

.DESCRIPTION
    Output: assets\brand\
      zelora-pulse-icon-<size>.png   16 ... 1024 px app icon
      zelora-pulse.ico               16/20/24/32/40/48/64/96/128/256 (PNG-compressed entries)
      zelora-pulse-logo-dark.png     horizontal lockup for dark backgrounds
      zelora-pulse-logo-light.png    horizontal lockup for light backgrounds
      zelora-pulse-icon.svg, zelora-pulse-icon-small.svg, zelora-pulse-logo-{dark,light}.svg
    The mark: a anthracite tile with a faint scope grid and a heartbeat trace in a neon blue -> orange
    gradient that ends in a glowing "live" dot. Sizes <= 32 px use a simplified, thicker trace.
#>
[CmdletBinding()]
param([string]$OutDir)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationCore, PresentationFramework, WindowsBase

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $OutDir) { $OutDir = Join-Path $root 'assets\brand' }
New-Item -ItemType Directory -Force $OutDir | Out-Null

# ---------------------------------------------------------------------------
# Geometry (256 x 256 design grid) - the SVG masters are written from the same values.
# ---------------------------------------------------------------------------
$Tile = 'M60,0 H196 A60,60 0 0 1 256,60 V196 A60,60 0 0 1 196,256 H60 A60,60 0 0 1 0,196 V60 A60,60 0 0 1 60,0 Z'
$Shine = 'M60,0 H196 A60,60 0 0 1 256,60 V120 H0 V60 A60,60 0 0 1 60,0 Z'
$Rim = 'M60,2 H196 A58,58 0 0 1 254,60 V196 A58,58 0 0 1 196,254 H60 A58,58 0 0 1 2,196 V60 A58,58 0 0 1 60,2 Z'
$Grid = 'M28,84 H228 M28,128 H228 M28,172 H228 M84,28 V228 M128,28 V228 M172,28 V228'
$Trace = 'M30,140 H70 L88,118 L110,196 L142,50 L168,164 L182,140 H200'
$TraceWidth = 20
$Dot = @{ X = 216; Y = 140; R = 13 }
$SmallTrace = 'M26,142 H64 L100,200 L142,50 L176,164 L190,142 H230'
$SmallWidth = 30
$Colors = @{
    # anthracite tile; the trace runs neon blue -> orange
    TileTop = '#3A3D42'; TileBottom = '#1C1E21'
    Cyan = '#00E5FF'; Violet = '#1E9BFF'; Amber = '#FF9A1F'; Pink = '#FF6A00'
}

$c = [Windows.Media.ColorConverter]
function New-Color([string]$hex) { [Windows.Media.Color]$c::ConvertFromString($hex) }

function New-PulseBrush {
    $brush = New-Object Windows.Media.LinearGradientBrush
    $brush.MappingMode = 'Absolute'
    $brush.StartPoint = New-Object Windows.Point(28, 0)
    $brush.EndPoint = New-Object Windows.Point(230, 0)
    $brush.GradientStops.Add((New-Object Windows.Media.GradientStop((New-Color $Colors.Cyan), 0)))
    $brush.GradientStops.Add((New-Object Windows.Media.GradientStop((New-Color $Colors.Violet), 0.44)))
    $brush.GradientStops.Add((New-Object Windows.Media.GradientStop((New-Color $Colors.Amber), 0.6)))
    $brush.GradientStops.Add((New-Object Windows.Media.GradientStop((New-Color $Colors.Pink), 1)))
    $brush.Freeze()
    $brush
}

function New-Stroke($brush, [double]$width) {
    $pen = New-Object Windows.Media.Pen($brush, $width)
    $pen.LineJoin = 'Round'; $pen.StartLineCap = 'Round'; $pen.EndLineCap = 'Round'
    $pen
}

function New-MarkDrawing([bool]$small) {
    $group = New-Object Windows.Media.DrawingGroup
    $tileBrush = New-Object Windows.Media.LinearGradientBrush((New-Color $Colors.TileTop), (New-Color $Colors.TileBottom), 90)
    $group.Children.Add((New-Object Windows.Media.GeometryDrawing($tileBrush, $null, [Windows.Media.Geometry]::Parse($Tile))))
    $shineBrush = New-Object Windows.Media.LinearGradientBrush((New-Color '#1AFFFFFF'), (New-Color '#00FFFFFF'), 90)
    $group.Children.Add((New-Object Windows.Media.GeometryDrawing($shineBrush, $null, [Windows.Media.Geometry]::Parse($Shine))))
    $rimPen = New-Object Windows.Media.Pen((New-Object Windows.Media.SolidColorBrush((New-Color '#24FFFFFF'))), 3)
    $group.Children.Add((New-Object Windows.Media.GeometryDrawing($null, $rimPen, [Windows.Media.Geometry]::Parse($Rim))))
    $pulse = New-PulseBrush
    if ($small) {
        $group.Children.Add((New-Object Windows.Media.GeometryDrawing($null, (New-Stroke $pulse $SmallWidth), [Windows.Media.Geometry]::Parse($SmallTrace))))
    } else {
        $gridPen = New-Object Windows.Media.Pen((New-Object Windows.Media.SolidColorBrush((New-Color '#14FFFFFF'))), 2)
        $group.Children.Add((New-Object Windows.Media.GeometryDrawing($null, $gridPen, [Windows.Media.Geometry]::Parse($Grid))))
        # soft glow under the trace and the live dot
        foreach ($layer in @(@{ W = 50; O = 0.07 }, @{ W = 36; O = 0.12 })) {
            $glow = $pulse.Clone(); $glow.Opacity = $layer.O
            $group.Children.Add((New-Object Windows.Media.GeometryDrawing($null, (New-Stroke $glow $layer.W), [Windows.Media.Geometry]::Parse($Trace))))
        }
        $halo = New-Object Windows.Media.SolidColorBrush((New-Color $Colors.Pink)); $halo.Opacity = 0.22
        $group.Children.Add((New-Object Windows.Media.GeometryDrawing($halo, $null, (New-Object Windows.Media.EllipseGeometry((New-Object Windows.Point($Dot.X, $Dot.Y)), ($Dot.R + 12), ($Dot.R + 12))))))
        $group.Children.Add((New-Object Windows.Media.GeometryDrawing($null, (New-Stroke $pulse $TraceWidth), [Windows.Media.Geometry]::Parse($Trace))))
        $group.Children.Add((New-Object Windows.Media.GeometryDrawing((New-Object Windows.Media.SolidColorBrush((New-Color $Colors.Pink))), $null, (New-Object Windows.Media.EllipseGeometry((New-Object Windows.Point($Dot.X, $Dot.Y)), $Dot.R, $Dot.R)))))
        $group.Children.Add((New-Object Windows.Media.GeometryDrawing((New-Object Windows.Media.SolidColorBrush((New-Color '#FFFFFFFF'))), $null, (New-Object Windows.Media.EllipseGeometry((New-Object Windows.Point($Dot.X, $Dot.Y)), 5, 5)))))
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

$Font = 'Segoe UI Variable Display, Segoe UI'
$Tagline = 'FPS  {0}  FRAME TIME  {0}  OVERLAY' -f [char]0x00B7

function Render-Logo([bool]$dark) {
    $height = 160; $markSize = 128; $pad = 16
    $ink = if ($dark) { '#FFF8FAFC' } else { '#FF0F172A' }
    $sub = if ($dark) { '#FF94A3B8' } else { '#FF475569' }
    $face = New-Object Windows.Media.Typeface((New-Object Windows.Media.FontFamily($Font)), [Windows.FontStyles]::Normal, [Windows.FontWeights]::Bold, [Windows.FontStretches]::Normal)
    $faceLight = New-Object Windows.Media.Typeface((New-Object Windows.Media.FontFamily($Font)), [Windows.FontStyles]::Normal, [Windows.FontWeights]::Light, [Windows.FontStretches]::Normal)
    $culture = [Globalization.CultureInfo]::InvariantCulture
    $title = New-Object Windows.Media.FormattedText('ZELORA', $culture, 'LeftToRight', $face, 64, (New-Object Windows.Media.SolidColorBrush((New-Color $ink))), 1.0)
    $wordBrush = New-Object Windows.Media.LinearGradientBrush((New-Color $Colors.Cyan), (New-Color $Colors.Pink), 0)
    $wordBrush.GradientStops.Insert(1, (New-Object Windows.Media.GradientStop((New-Color $Colors.Violet), 0.44)))
    $wordBrush.GradientStops.Insert(2, (New-Object Windows.Media.GradientStop((New-Color $Colors.Amber), 0.6)))
    $title2 = New-Object Windows.Media.FormattedText('PULSE', $culture, 'LeftToRight', $face, 64, $wordBrush, 1.0)
    $tag = New-Object Windows.Media.FormattedText($Tagline, $culture, 'LeftToRight', $faceLight, 17, (New-Object Windows.Media.SolidColorBrush((New-Color $sub))), 1.0)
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
    @{ Bitmap = $bitmap; Width = $width }
}

# --- SVG masters ----------------------------------------------------------------
function Get-SvgPath([string]$wpf) { ($wpf -replace ',', ' ' -replace '\s+([A-Za-z])\s*', '$1') }

function Get-SvgDefs {
    @"
<defs><linearGradient id="zp-tile" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="$($Colors.TileTop)"/><stop offset="1" stop-color="$($Colors.TileBottom)"/></linearGradient><linearGradient id="zp-shine" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#fff" stop-opacity=".1"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></linearGradient><linearGradient id="zp-pulse" gradientUnits="userSpaceOnUse" x1="28" y1="0" x2="230" y2="0"><stop offset="0" stop-color="$($Colors.Cyan)"/><stop offset=".44" stop-color="$($Colors.Violet)"/><stop offset=".6" stop-color="$($Colors.Amber)"/><stop offset="1" stop-color="$($Colors.Pink)"/></linearGradient></defs>
"@.Trim()
}

function Get-SvgMark([bool]$small) {
    $parts = @(
        "<path d=`"$(Get-SvgPath $Tile)`" fill=`"url(#zp-tile)`"/>",
        "<path d=`"$(Get-SvgPath $Shine)`" fill=`"url(#zp-shine)`"/>",
        "<path d=`"$(Get-SvgPath $Rim)`" fill=`"none`" stroke=`"#fff`" stroke-opacity=`".14`" stroke-width=`"3`"/>"
    )
    if ($small) {
        $parts += "<path d=`"$(Get-SvgPath $SmallTrace)`" fill=`"none`" stroke=`"url(#zp-pulse)`" stroke-width=`"$SmallWidth`" stroke-linecap=`"round`" stroke-linejoin=`"round`"/>"
    } else {
        $parts += "<path d=`"$(Get-SvgPath $Grid)`" stroke=`"#fff`" stroke-opacity=`".08`" stroke-width=`"2`"/>"
        $parts += "<path d=`"$(Get-SvgPath $Trace)`" fill=`"none`" stroke=`"url(#zp-pulse)`" stroke-opacity=`".07`" stroke-width=`"50`" stroke-linecap=`"round`" stroke-linejoin=`"round`"/>"
        $parts += "<path d=`"$(Get-SvgPath $Trace)`" fill=`"none`" stroke=`"url(#zp-pulse)`" stroke-opacity=`".12`" stroke-width=`"36`" stroke-linecap=`"round`" stroke-linejoin=`"round`"/>"
        $parts += "<circle cx=`"$($Dot.X)`" cy=`"$($Dot.Y)`" r=`"$($Dot.R + 12)`" fill=`"$($Colors.Pink)`" fill-opacity=`".22`"/>"
        $parts += "<path d=`"$(Get-SvgPath $Trace)`" fill=`"none`" stroke=`"url(#zp-pulse)`" stroke-width=`"$TraceWidth`" stroke-linecap=`"round`" stroke-linejoin=`"round`"/>"
        $parts += "<circle cx=`"$($Dot.X)`" cy=`"$($Dot.Y)`" r=`"$($Dot.R)`" fill=`"$($Colors.Pink)`"/><circle cx=`"$($Dot.X)`" cy=`"$($Dot.Y)`" r=`"5`" fill=`"#fff`"/>"
    }
    $parts -join ''
}

function Write-Text([string]$path, [string]$text) {
    [IO.File]::WriteAllText($path, $text + "`n", (New-Object Text.UTF8Encoding($false)))
}

$svgHead = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256"><title>Zelora Pulse</title>'
Write-Text (Join-Path $OutDir 'zelora-pulse-icon.svg') ($svgHead + (Get-SvgDefs) + (Get-SvgMark $false) + '</svg>')
Write-Text (Join-Path $OutDir 'zelora-pulse-icon-small.svg') ($svgHead + (Get-SvgDefs) + (Get-SvgMark $true) + '</svg>')

# --- PNG icons -------------------------------------------------------------------
$pngSizes = 16, 20, 24, 32, 40, 48, 64, 96, 128, 256, 512, 1024
$pngBytes = @{}
foreach ($size in $pngSizes) {
    $path = Join-Path $OutDir "zelora-pulse-icon-$size.png"
    Save-Png (Render-Icon $size) $path
    $pngBytes[$size] = [IO.File]::ReadAllBytes($path)
}

# --- .ico (PNG entries; supported since Windows Vista) ---------------------------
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
[IO.File]::WriteAllBytes((Join-Path $OutDir 'zelora-pulse.ico'), $ms.ToArray())

# --- Logo lockups ------------------------------------------------------------------
foreach ($dark in $true, $false) {
    $suffix = if ($dark) { 'dark' } else { 'light' }
    $logo = Render-Logo $dark
    Save-Png $logo.Bitmap (Join-Path $OutDir "zelora-pulse-logo-$suffix.png")
    $ink = if ($dark) { '#F8FAFC' } else { '#0F172A' }
    $sub = if ($dark) { '#94A3B8' } else { '#475569' }
    $fontAttr = 'font-family="Segoe UI Variable Display, Segoe UI, Inter, Arial, sans-serif"'
    $svg = "<svg xmlns=`"http://www.w3.org/2000/svg`" viewBox=`"0 0 $($logo.Width) 160`"><title>Zelora Pulse</title>" + (Get-SvgDefs) +
        "<linearGradient id=`"zp-word`" x1=`"0`" y1=`"0`" x2=`"1`" y2=`"0`"><stop offset=`"0`" stop-color=`"$($Colors.Cyan)`"/><stop offset=`".44`" stop-color=`"$($Colors.Violet)`"/><stop offset=`".6`" stop-color=`"$($Colors.Amber)`"/><stop offset=`"1`" stop-color=`"$($Colors.Pink)`"/></linearGradient>" +
        "<g transform=`"translate(16 16) scale(.5)`">" + (Get-SvgMark $false) + '</g>' +
        "<text x=`"172`" y=`"89`" $fontAttr font-size=`"64`" font-weight=`"700`"><tspan fill=`"$ink`">ZELORA</tspan><tspan dx=`"18`" fill=`"url(#zp-word)`">PULSE</tspan></text>" +
        "<text x=`"175`" y=`"130`" $fontAttr font-size=`"17`" font-weight=`"300`" fill=`"$sub`">$Tagline</text></svg>"
    Write-Text (Join-Path $OutDir "zelora-pulse-logo-$suffix.svg") $svg
}

Get-ChildItem $OutDir -File -Filter 'zelora-pulse*' | ForEach-Object { '{0,-34} {1,9:N0} bytes' -f $_.Name, $_.Length }
