# Draws farterm's icon and writes src\farterm.ico: two Far panels - a file list
# with its cursor bar on the left, a picture on the right - over a command
# line. Every size is drawn on its own pixel grid, so the small ones stay sharp.
#
#   powershell -ExecutionPolicy Bypass -File tools\make-icon.ps1 [-Preview icon.png]
#
# The .ico is checked in; run this only to change the drawing.
param([string]$Out = "$PSScriptRoot\..\src\farterm.ico", [string]$Preview)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$navy = [Drawing.Color]::FromArgb(0, 0, 128)
$cyan = [Drawing.Color]::FromArgb(0, 255, 255)
$bar = [Drawing.Color]::FromArgb(0, 168, 168)
$picture = [Drawing.Color]::FromArgb(255, 176, 0)
$sun = [Drawing.Color]::FromArgb(255, 255, 255)
$black = [Drawing.Color]::FromArgb(48, 48, 48)   # the command line's ground: dark, but not lost on a black taskbar
$text = [Drawing.Color]::FromArgb(204, 204, 204)

function Draw-Icon([int]$S) {
    $bmp = New-Object Drawing.Bitmap $S, $S, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.Clear([Drawing.Color]::Transparent)
    $u = $S / 16.0
    $px = { param($v) [int][Math]::Round($v * $u) }        # sixteenths of the icon to whole pixels
    $t = [Math]::Max(1, [int][Math]::Round(0.7 * $u))      # line thickness
    $fill = { param($color, $x0, $y0, $x1, $y1) $b = New-Object Drawing.SolidBrush $color; $g.FillRectangle($b, $x0, $y0, $x1 - $x0, $y1 - $y0); $b.Dispose() }

    # The tile: black with round corners, then the panels' blue over all but the command line.
    $r = [single](2.6 * $u); $d = 2 * $r; $e = [single]$S
    $g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'Half'
    $tile = New-Object Drawing.Drawing2D.GraphicsPath
    $tile.AddArc(0, 0, $d, $d, 180, 90); $tile.AddArc($e - $d, 0, $d, $d, 270, 90); $tile.AddArc($e - $d, $e - $d, $d, $d, 0, 90); $tile.AddArc(0, $e - $d, $d, $d, 90, 90); $tile.CloseFigure()
    $b = New-Object Drawing.SolidBrush $black; $g.FillPath($b, $tile); $b.Dispose()
    $split = [single](& $px 11.6)
    $top = New-Object Drawing.Drawing2D.GraphicsPath
    $top.AddArc(0, 0, $d, $d, 180, 90); $top.AddArc($e - $d, 0, $d, $d, 270, 90); $top.AddLine($e, $split, 0, $split); $top.CloseFigure()
    $b = New-Object Drawing.SolidBrush $navy; $g.FillPath($b, $top); $b.Dispose()
    $g.SmoothingMode = 'None'; $g.PixelOffsetMode = 'None'

    # The two panels' frame.
    $x0 = & $px 1.75; $y0 = & $px 1.75; $x1 = $S - $x0; $y1 = & $px 10.4
    $mid = [int](($S - $t) / 2)
    & $fill $cyan $x0 $y0 $x1 ($y0 + $t); & $fill $cyan $x0 ($y1 - $t) $x1 $y1
    & $fill $cyan $x0 $y0 ($x0 + $t) $y1; & $fill $cyan ($x1 - $t) $y0 $x1 $y1
    & $fill $cyan $mid $y0 ($mid + $t) $y1

    # Left: lines of names, one under the cursor bar.
    $gap = [Math]::Max(1, [int][Math]::Round(0.6 * $u))
    $lx0 = $x0 + $t + $gap; $lx1 = $mid - $gap
    $ly0 = $y0 + $t + $gap; $ly1 = $y1 - $t - $gap
    $rows = if ($S -ge 40) { 4 } elseif ($S -ge 24) { 3 } else { 2 }
    $rowH = ($ly1 - $ly0) / $rows
    $cursorRow = if ($rows -gt 2) { 1 } else { 0 }
    for ($i = 0; $i -lt $rows; $i++) {
        $ry0 = [int][Math]::Round($ly0 + $i * $rowH); $ry1 = [int][Math]::Round($ly0 + ($i + 1) * $rowH)
        if ($i -eq $cursorRow) { & $fill $bar ($x0 + $t) $ry0 $mid $ry1 }
        $th = [Math]::Max(1, [int](($ry1 - $ry0) / 3))
        $ty = $ry0 + [int](($ry1 - $ry0 - $th) / 2)
        $len = ($lx1 - $lx0) * @(1.0, 0.7, 0.85, 0.55)[$i]
        & $fill $(if ($i -eq $cursorRow) { [Drawing.Color]::Black } else { $cyan }) $lx0 $ty ($lx0 + [Math]::Max(2, [int]$len)) ($ty + $th)
    }

    # Right: the picture.
    $pgap = [Math]::Max(1, [int][Math]::Round(0.5 * $u))
    $qx0 = $mid + $t + $pgap; $qx1 = $x1 - $t - $pgap; $qy0 = $y0 + $t + $pgap; $qy1 = $y1 - $t - $pgap
    & $fill $picture $qx0 $qy0 $qx1 $qy1
    if ($S -ge 24) {
        $g.SmoothingMode = 'AntiAlias'
        $dia = [single](($qx1 - $qx0) * 0.5)
        $b = New-Object Drawing.SolidBrush $sun
        $g.FillEllipse($b, [single]($qx0 + ($qx1 - $qx0 - $dia) / 2), [single]($qy0 + ($qy1 - $qy0 - $dia) / 2), $dia, $dia); $b.Dispose()
        $g.SmoothingMode = 'None'
    }

    # The command line: a prompt and the cursor.
    $cy0 = & $px 12.5; $cy1 = & $px 14.4
    if ($S -ge 32) {
        # ">" one pixel row at a time, so it is as sharp as the rest.
        $h = $cy1 - $cy0; $w = [Math]::Max(2, [int][Math]::Round(1.1 * $u)); $left = & $px 2.6
        for ($i = 0; $i -lt $h; $i++) { $step = [Math]::Min($i, $h - 1 - $i); & $fill $text ($left + $step) ($cy0 + $i) ($left + $step + $w) ($cy0 + $i + 1) }
        & $fill $text (& $px 5.6) $cy0 (& $px 7.1) $cy1
    } else {
        & $fill $text (& $px 2.5) (& $px 13.0) (& $px 5.5) ([Math]::Max((& $px 13.0) + 1, (& $px 14.0)))
    }
    $g.Dispose()
    $bmp
}

function Get-PngBytes($bmp) { $m = New-Object IO.MemoryStream; $bmp.Save($m, [Drawing.Imaging.ImageFormat]::Png); , $m.ToArray() }

# A classic icon image: a 32-bit bitmap, bottom row first, followed by a one-bit mask.
function Get-DibBytes($bmp) {
    $S = $bmp.Width
    $m = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter $m
    $w.Write([int]40); $w.Write([int]$S); $w.Write([int]($S * 2)); $w.Write([int16]1); $w.Write([int16]32)
    $w.Write([int]0); $w.Write([int]0); $w.Write([int]0); $w.Write([int]0); $w.Write([int]0); $w.Write([int]0)
    for ($y = $S - 1; $y -ge 0; $y--) { for ($x = 0; $x -lt $S; $x++) { $c = $bmp.GetPixel($x, $y); $w.Write([byte]$c.B); $w.Write([byte]$c.G); $w.Write([byte]$c.R); $w.Write([byte]$c.A) } }
    $rowBytes = [int]([Math]::Ceiling($S / 32.0) * 4)
    for ($y = $S - 1; $y -ge 0; $y--) {
        $row = New-Object byte[] $rowBytes
        for ($x = 0; $x -lt $S; $x++) { if ($bmp.GetPixel($x, $y).A -eq 0) { $row[$x -shr 3] = $row[$x -shr 3] -bor (0x80 -shr ($x -band 7)) } }
        $w.Write($row)
    }
    $w.Flush(); , $m.ToArray()
}

$sizes = 16, 20, 24, 32, 40, 48, 256
$images = foreach ($s in $sizes) { $bmp = Draw-Icon $s; [pscustomobject]@{ Size = $s; Bitmap = $bmp; Bytes = [byte[]]$(if ($s -ge 256) { Get-PngBytes $bmp } else { Get-DibBytes $bmp }) } }

$m = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter $m
$w.Write([int16]0); $w.Write([int16]1); $w.Write([int16]$images.Count)
$offset = 6 + 16 * $images.Count
foreach ($i in $images) {
    $w.Write([byte]($i.Size -band 0xFF)); $w.Write([byte]($i.Size -band 0xFF)); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([int16]1); $w.Write([int16]32); $w.Write([int]$i.Bytes.Length); $w.Write([int]$offset)
    $offset += $i.Bytes.Length
}
foreach ($i in $images) { $w.Write($i.Bytes) }
$w.Flush()
[IO.File]::WriteAllBytes([IO.Path]::GetFullPath($Out), $m.ToArray())
"wrote $([IO.Path]::GetFullPath($Out)): $($m.Length) bytes, sizes $($sizes -join ', ')"

if ($Preview) {
    # All sizes side by side, the small ones also enlarged, on a light and a dark ground.
    $sheet = New-Object Drawing.Bitmap 900, 620
    $g = [Drawing.Graphics]::FromImage($sheet)
    $g.Clear([Drawing.Color]::FromArgb(240, 240, 240)); $g.FillRectangle([Drawing.Brushes]::Black, 0, 310, 900, 310)
    $g.InterpolationMode = 'NearestNeighbor'; $g.PixelOffsetMode = 'Half'
    foreach ($base in 0, 310) {
        $x = 10
        foreach ($i in ($images | Where-Object { $_.Size -le 48 })) { $g.DrawImage($i.Bitmap, $x, $base + 10, $i.Size, $i.Size); $x += $i.Size + 10 }
        $x = 10
        foreach ($i in ($images | Where-Object { $_.Size -le 48 })) { $z = if ($i.Size -le 24) { 5 } else { 2 }; $g.DrawImage($i.Bitmap, $x, $base + 150, $i.Size * $z, $i.Size * $z); $x += $i.Size * $z + 12 }
        $big = $images | Where-Object { $_.Size -eq 256 }
        $g.DrawImage($big.Bitmap, 630, $base + 27, 256, 256)
    }
    $g.Dispose(); $sheet.Save([IO.Path]::GetFullPath($Preview), [Drawing.Imaging.ImageFormat]::Png)
    "preview: $([IO.Path]::GetFullPath($Preview))"
}
