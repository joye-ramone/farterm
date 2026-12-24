# Tests of the whole program: each one starts farterm.exe with a configuration
# of its own, types into the window through drive.ps1 and checks what comes
# back - the text a selection copies, or two photographs of the window.
#
#   powershell -ExecutionPolicy Bypass -File tests\ui\run.ps1                 every test
#   powershell -ExecutionPolicy Bypass -File tests\ui\run.ps1 -Only rewrap    the tests whose name contains "rewrap"
#   powershell -ExecutionPolicy Bypass -File tests\ui\run.ps1 -List           their names
#   powershell -ExecutionPolicy Bypass -File tests\ui\run.ps1 -Far "C:\Program Files\Far Manager\Far.exe"
#
# The tests with Far need a Far.exe (-Far, or the FARTERM_TEST_FAR variable)
# and the plugin built in out\farterm; without them they are skipped.
# Far runs with an empty profile of its own, made in the work folder.
#
# The test windows open behind the other windows and are never activated. The
# tests use the clipboard: what was on it is saved first and put back after.
# Sizes are in pixels and were chosen for the default font at 100% scaling.
param(
    [string]$Exe,
    [string]$Far = $env:FARTERM_TEST_FAR,
    [string[]]$Only,
    [string]$WorkDir,
    [switch]$List
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path "$PSScriptRoot\..\..").Path
if (-not $Exe) { $Exe = "$repo\out\farterm.exe" }
if (-not $WorkDir) { $WorkDir = "$repo\build\ui-tests" }
$utf8 = New-Object Text.UTF8Encoding $false
$esc = [char]27

function Write-File([string]$Name, [string]$Text) { [IO.File]::WriteAllText("$WorkDir\$Name", $Text, $utf8) }

# Test windows never have the keyboard. They are not darkened for it (dim = 0), so that colours can be checked.
# A configuration file: the profiles (name = command line) and the tabs opened at start.
function New-Ini([string]$Name, [string[]]$Profiles, [string]$Open, [string]$Tabs = '') {
    $first = ($Profiles[0] -split '=')[0].Trim()
    Write-File $Name ("[update]`r`ncheck = no`r`n[window]`r`ndim = 0`r`n[cursor]`r`nblink = no`r`n[profiles]`r`n" + ($Profiles -join "`r`n") + "`r`n[tabs]`r`nopen = $Open`r`nnew = $first`r`n$Tabs`r`n")
    "$WorkDir\$Name"
}

# Runs one window. Returns the driver's output lines.
function Invoke-Drive([string]$Name, [string]$Ini, [string]$Type, [int]$StartWaitMs = 2000, [switch]$Clip, [string]$ChildArgs = '', [string]$StartTitle = '') {
    Write-File "${Name}_set1.txt" 'MARKER-nothing-was-copied'
    $a = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "$PSScriptRoot\drive.ps1", '-Exe', $Exe, '-WorkDir', $WorkDir,
           '-Type', $Type, '-Out', "$WorkDir\$Name.png", '-StartWaitMs', $StartWaitMs)
    if ($ChildArgs) { $a += @('-ChildArgs', ($ChildArgs -replace '"', '\"')) }
    if ($StartTitle) { $a += @('-StartTitle', $StartTitle) }
    if ($Clip) { $a = @('-STA') + $a + @('-UseClipboard') }
    $env:FARTERM_CONFIG = $Ini
    try { & powershell @a 2>&1 | ForEach-Object { "$_" } } finally { $env:FARTERM_CONFIG = $null }
}

# The lines of "clip<n>: [...]" in the driver's output.
function Get-Clip($Output, [int]$N) {
    foreach ($line in $Output) { if ($line -match "^clip${N}: \[(.*)\]$") { return , ($Matches[1] -split '<CRLF>') } }
    return , @('MARKER-no-clip-line')
}

# Checks copied text made of the numbered lines of nl.txt: every one of them
# must be whole and they must follow one another. The first and the last line
# of a selection may be cut by the window's edge.
function Test-WholeLines([string[]]$Lines, [int]$AtLeast) {
    $whole = '^L(\d\d) (\d\dabcdefgh){13} END(\d\d)$'
    $numbers = @()
    for ($i = 0; $i -lt $Lines.Count; $i++) {
        $line = $Lines[$i]
        if ($line -match $whole -and $Matches[1] -eq $Matches[3]) { $numbers += [int]$Matches[1]; continue }
        if ($line -notmatch 'abcdefgh|^L\d\d|END\d\d') { continue }   # a prompt, a command, an empty row
        if ($i -eq 0 -or $i -eq $Lines.Count - 1) { continue }
        return "line $($i + 1) of $($Lines.Count) is not whole: [$line]"
    }
    for ($i = 1; $i -lt $numbers.Count; $i++) { if ($numbers[$i] -ne $numbers[$i - 1] + 1) { return "L$($numbers[$i - 1]) is followed by L$($numbers[$i])" } }
    if ($numbers.Count -lt $AtLeast) { return "$($numbers.Count) whole lines, expected at least $AtLeast (" + (($Lines | Select-Object -First 3) -join ' | ') + ')' }
    return $null
}

function Test-Images([string]$A, [string]$B) {
    $r = & "$PSScriptRoot\imgdiff.ps1" -A $A -B $B
    if ($r -match 'identical') { return $null }
    return "$r ($A / $B)"
}

# A new Far profile with the plugin in it, a folder of pictures, and the command line that starts Far there.
function New-FarSetup([string]$Left = 'pictures') {
    if (-not $Far) { return $null }
    if (-not (Test-Path $Far)) { throw "Far not found: $Far" }
    $plugin = "$repo\out\farterm"
    if (-not (Test-Path "$plugin\farterm.dll")) { return $null }
    $prof = "$WorkDir\far-profile"
    $command = "`"$Far`" -s `"$prof`" `"$prof`" `"$WorkDir\$Left`" `"$WorkDir\other`""
    $fresh = -not (Test-Path "$prof\generalconfig.db")
    New-Item -ItemType Directory -Force "$prof\Plugins", "$WorkDir\pictures", "$WorkDir\other" | Out-Null
    if (Test-Path "$prof\Plugins\FarTermQView") { Remove-Item "$prof\Plugins\FarTermQView" -Recurse -Force }   # the plugin's name before v0.1.2
    # The Far of the test before may still be on its way out, with the plugin open.
    foreach ($try in 1..20) { try { Copy-Item $plugin "$prof\Plugins" -Recurse -Force -ErrorAction Stop; break } catch { if ($try -eq 20) { throw }; Start-Sleep -Milliseconds 250 } }
    # The picture is orange, a colour no console text has, with a white disc.
    Add-Type -AssemblyName System.Drawing
    $bmp = New-Object Drawing.Bitmap 640, 400
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.Clear([Drawing.Color]::FromArgb(255, 128, 0)); $g.FillEllipse([Drawing.Brushes]::White, 220, 100, 200, 200)
    $g.Dispose(); $bmp.Save("$WorkDir\pictures\a_picture.png", [Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    # A second one, wider than any window: green and magenta halves, an orange square in the top left corner.
    $bmp = New-Object Drawing.Bitmap 3000, 1500
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.Clear([Drawing.Color]::FromArgb(0, 160, 0))
    $magenta = New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(200, 0, 200)); $orange = New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(255, 128, 0))
    $g.FillRectangle($magenta, 1500, 0, 1500, 1500); $g.FillRectangle($orange, 0, 0, 300, 300)
    $magenta.Dispose(); $orange.Dispose()
    $g.Dispose(); $bmp.Save("$WorkDir\pictures\b_wide.png", [Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    # A texture, as games keep them: a DDS file of plain 32-bit pixels, which Windows' own DDS codec does not read.
    # 400 x 300, orange all over, but only the left half is there: the right half has alpha 0.
    $dds = New-Object IO.MemoryStream; $out = New-Object IO.BinaryWriter $dds
    $header = @(0x20534444, 124, 0x100F, 300, 400, 1600, 0, 0) + @(0) * 11 + @(32, 0x41, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 4278190080, 0x1000, 0, 0, 0, 0)
    foreach ($v in $header) { $out.Write([uint32]$v) }
    $row = New-Object byte[] 1600
    for ($x = 0; $x -lt 400; $x++) { $row[4 * $x] = 0; $row[4 * $x + 1] = 128; $row[4 * $x + 2] = 255; $row[4 * $x + 3] = $(if ($x -lt 200) { 255 } else { 0 }) }
    for ($y = 0; $y -lt 300; $y++) { $out.Write($row) }
    $out.Flush(); [IO.File]::WriteAllBytes("$WorkDir\pictures\c_texture.dds", $dds.ToArray()); $out.Dispose()
    # The three again, inside an archive: files that are not files on a drive.
    if (-not (Test-Path "$WorkDir\pictures\d_pictures.zip")) {
        Compress-Archive -Path "$WorkDir\pictures\a_picture.png", "$WorkDir\pictures\b_wide.png", "$WorkDir\pictures\c_texture.dds" -DestinationPath "$WorkDir\pictures\d_pictures.zip"
    }
    # And an archive of forty, each of its own colour: number n has red 6n, green 255 - 6n, blue 200.
    if (-not (Test-Path "$WorkDir\pictures\e_many.zip")) {
        New-Item -ItemType Directory -Force "$WorkDir\many" | Out-Null
        foreach ($i in 1..40) {
            $bmp = New-Object Drawing.Bitmap 320, 200; $g = [Drawing.Graphics]::FromImage($bmp)
            $g.Clear([Drawing.Color]::FromArgb(6 * $i, 255 - 6 * $i, 200)); $g.Dispose()
            $bmp.Save("$WorkDir\many\p$('{0:d2}' -f $i).png", [Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
        }
        Compress-Archive -Path "$WorkDir\many\*.png" -DestinationPath "$WorkDir\pictures\e_many.zip"
    }
    if ($fresh) {
        # Far's first start with a new profile is slow and loses the keys typed meanwhile: get it over with.
        $ini = New-Ini 'far.ini' @("far = $command") 'far'
        Invoke-Drive 'farfirst' $ini '{CLIENT:1089:595}{SLEEP:4000}{F10}{SLEEP:600}{ENTER}{SLEEP:1500}' -StartWaitMs 3000 -StartTitle '} - Far' | Out-Null
    }
    $command
}

# The small programs in child.cs, as an exe.
function Get-Child {
    $source = Get-Item "$PSScriptRoot\child.cs"; $made = "$WorkDir\child.exe"
    if (-not (Test-Path $made) -or (Get-Item $made).LastWriteTime -lt $source.LastWriteTime) {
        Add-Type -TypeDefinition ([IO.File]::ReadAllText($source.FullName)) -OutputAssembly $made -OutputType ConsoleApplication
    }
    $made
}

# How many of a photograph's pixels (every third one each way is looked at) are the test picture's orange.
function Get-OrangeCount([string]$Path) {
    Add-Type -AssemblyName System.Drawing
    $bmp = New-Object Drawing.Bitmap $Path
    $n = 0
    for ($y = 0; $y -lt $bmp.Height; $y += 3) { for ($x = 0; $x -lt $bmp.Width; $x += 3) {
        $c = $bmp.GetPixel($x, $y); if ($c.R -gt 235 -and $c.G -gt 108 -and $c.G -lt 148 -and $c.B -lt 25) { $n++ } } }
    $bmp.Dispose(); $n
}

# How many pixels of a photograph are one shade of grey (255 is white), below the bars at the top. Every third pixel each way.
function Get-ShadeCount([string]$Path, [int]$Shade) {
    Add-Type -AssemblyName System.Drawing
    $bmp = New-Object Drawing.Bitmap $Path
    $n = 0
    for ($y = 60; $y -lt $bmp.Height; $y += 3) { for ($x = 0; $x -lt $bmp.Width; $x += 3) {
        $c = $bmp.GetPixel($x, $y); if ([Math]::Abs($c.R - $Shade) -le 2 -and [Math]::Abs($c.G - $Shade) -le 2 -and [Math]::Abs($c.B - $Shade) -le 2) { $n++ } } }
    $bmp.Dispose(); $n
}

# How many different colours a top corner of a photograph has: the window
# buttons are at the right when the bar is there, the first tab at the left.
function Get-CornerColours([string]$Path, [switch]$Left) {
    Add-Type -AssemblyName System.Drawing
    $bmp = New-Object Drawing.Bitmap $Path
    $seen = @{}
    $from = if ($Left) { 4 } else { $bmp.Width - 120 }
    for ($y = 2; $y -lt 16; $y++) { for ($x = $from; $x -lt $from + 96; $x++) { $seen[$bmp.GetPixel($x, $y).ToArgb()] = 1 } }
    $bmp.Dispose(); $seen.Count
}

# --- the tests: each returns nothing if it passed, a text saying what is wrong, or "SKIP: why" ---------------------

$select = '{CLIPSET:1}{DRAG:4:34:1075:585}{CTRLSHIFT:67}{CLIPOUT:'   # select the window's text and copy it

$tests = [ordered]@{}

$tests['copy whole lines'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $r = Invoke-Drive 'copy' $ini ('{CLIENT:1089:595}{SLEEP:500}type nl.txt{ENTER}{SLEEP:800}{WHEELUP:3:300:300}{SLEEP:300}' + $select + '1}') -Clip
    $script:last = $r
    Test-WholeLines (Get-Clip $r 1) 8
}

$tests['rewrap history wider and narrower'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $t = '{CLIENT:1089:595}{SLEEP:500}type nl.txt{ENTER}{SLEEP:800}echo x&echo y{ENTER}{SLEEP:500}' +
         '{CLIENT:1449:595}{SLEEP:900}{WHEELUP:4:300:300}{SLEEP:300}{CLIPSET:1}{DRAG:4:34:1435:585}{CTRLSHIFT:67}{CLIPOUT:1}{WHEELDN:20:300:300}' +
         '{CLIENT:729:595}{SLEEP:900}{WHEELUP:16:300:300}{SLEEP:300}{CLIPSET:1}{DRAG:4:34:715:585}{CTRLSHIFT:67}{CLIPOUT:2}'
    $r = Invoke-Drive 'rewrap' $ini $t -Clip
    $script:last = $r
    $bad = Test-WholeLines (Get-Clip $r 1) 12
    if ($bad) { return "wider: $bad" }
    $bad = Test-WholeLines (Get-Clip $r 2) 4
    if ($bad) { return "narrower: $bad" }
}

$tests['search scrolls to the match'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $r = Invoke-Drive 'search' $ini ('{CLIENT:1089:595}{SLEEP:500}type nl.txt{ENTER}{SLEEP:800}{CTRLSHIFT:70}{SLEEP:200}END07{SLEEP:500}{SHOT:1}{ESC}{SLEEP:200}' + $select + '1}') -Clip
    $script:last = $r
    $text = (Get-Clip $r 1) -join "`n"
    if ($text -notmatch 'END07') { return "the window does not show END07 after the search (see $WorkDir\search_s1.png)" }
}

# Every way to draw frames: a double line stays double and a single one single, corners are square or round, and each cell's lines meet those of the cells beside, above and below it.
$tests['frame looks'] = {
    Add-Type -AssemblyName System.Drawing
    $cases = [ordered]@{ normal = '1001', '1'; tight = '101', '1'; wide = '100001', '1'; bold = '110011', '11' }   # a double line and a single one, across
    $bad = @()
    foreach ($lines in $cases.Keys) { foreach ($corners in 'square', 'round') {
        $look = "${lines}_$corners"
        Write-File 'frames.ini' "[update]`r`ncheck = no`r`n[window]`r`ndim = 0`r`n[cursor]`r`nblink = no`r`n[frames]`r`nlines = $lines`r`ncorners = $corners`r`n"
        $script:last += Invoke-Drive "frames_$look" "$WorkDir\frames.ini" '{SHOT:1}{ENTER}' -ChildArgs "cmd.exe /d /c `"$WorkDir\frames.cmd`""
        $bmp = New-Object Drawing.Bitmap "$WorkDir\frames_${look}_s1.png"
        $lit = New-Object 'bool[,]' 108, 95   # twelve cells by five, of 9 x 19 pixels
        for ($y = 0; $y -lt 95; $y++) { for ($x = 0; $x -lt 108; $x++) { $lit[$x, $y] = $bmp.GetPixel(8 + $x, 25 + $y).G -gt 100 } }
        $line = (-join (0..18 | ForEach-Object { [int]$lit[13, $_] })).Trim('0')
        $single = (-join (38..56 | ForEach-Object { [int]$lit[13, $_] })).Trim('0')
        $left = 0..8 | Where-Object { $lit[$_, 28] } | Select-Object -First 1; $top = 0..18 | Where-Object { $lit[13, $_] } | Select-Object -First 1
        $corner = if ($null -eq $left -or $null -eq $top) { 'none' } elseif ($lit[$left, $top]) { 'square' } else { 'round' }
        $want = $cases[$lines]
        if ($line -ne $want[0] -or $single -ne $want[1] -or $corner -ne $corners) { $bad += "${look}: a double line is $line across, a single one $single and the corner $corner; expected $($want[0]), $($want[1]) and $corners" }
        else {   # the top and the bottom line are the same, and both lines of either are equally bright
            $bright = foreach ($row in 0, 4) { $bmp.GetPixel(21, 25 + 19 * $row + $top).G; $bmp.GetPixel(21, 25 + 19 * $row + $top + $line.Length - 1).G }
            if (@($bright | Select-Object -Unique).Count -ne 1) { $bad += "${look}: the lines of the top and the bottom should be equally bright, they are $($bright -join ', ')" }
        }
        $bmp.Dispose()
        # The second frame is of the round characters, which are the font's own unless the look has round corners.
        $cells = if ($corners -eq 'round') { 12 } else { 7 }
        $gaps = @()
        # Lit on one side of a border between cells and not on the other. The inside of a round corner may be a pixel thicker where it starts to turn.
        $slack = if ($corners -eq 'round') { 1 } else { 0 }
        $meets = { param($x1, $y1, $x2, $y2, $dx, $dy)
            if ($lit[$x1, $y1] -eq $lit[$x2, $y2]) { return $true }
            if ($lit[$x2, $y2]) { $x1, $y1, $x2, $y2 = $x2, $y2, $x1, $y1 }
            foreach ($s in -$slack, $slack) { $x = $x2 + $s * $dx; $y = $y2 + $s * $dy; if ($x -ge 0 -and $x -lt 108 -and $y -ge 0 -and $y -lt 95 -and $lit[$x, $y]) { return $true } }
            $false }
        for ($c = 1; $c -lt $cells; $c++) { for ($y = 0; $y -lt 95; $y++) { if (-not (& $meets ($c * 9 - 1) $y ($c * 9) $y 0 1)) { $gaps += "cell $c row $([Math]::Floor($y / 19)), sideways" } } }
        for ($r = 1; $r -lt 5; $r++) { for ($x = 0; $x -lt $cells * 9; $x++) { if (-not (& $meets $x ($r * 19 - 1) $x ($r * 19) 1 0)) { $gaps += "cell $([Math]::Floor($x / 9)) row $r, upwards" } } }
        if ($gaps) { $bad += "${look}: lines do not meet at " + (($gaps | Select-Object -Unique -First 4) -join '; ') }
    } }
    if ($bad) { return ($bad -join '. ') + " (see $WorkDir\frames_*.png)" }
}

# Every look of the cursor, in a colour of its own: how much of a blank cell it fills, and that text under it can still be read.
$tests['cursor looks'] = {
    $cases = [ordered]@{ block = 100, 100; soft = 0, 0; half = 45, 55; outline = 40, 70; underline = 8, 20; bar = 15, 30; none = 100, 100 }   # percent of the cell in the colour itself
    Add-Type -AssemblyName System.Drawing
    $bad = @()
    foreach ($look in $cases.Keys) {
        $ini = "$WorkDir\cursor.ini"
        Write-File 'cursor.ini' "[update]`r`ncheck = no`r`n[window]`r`ndim = 0`r`n[cursor]`r`nblink = no`r`nlook = $look`r`ncolor = #FF8000`r`n"   # 'none' is no look: the block stays
        $script:last += Invoke-Drive "cursor_$look" $ini "{FOCUS:1}{SHOT:1}{ENTER}{SLEEP:500}{SHOT:2}{ENTER}{SLEEP:500}{SHOT:3}{FOCUS:0}{SHOT:4}{ENTER}" -ChildArgs "cmd.exe /d /c `"$WorkDir\cursor.cmd`""
        $n = foreach ($i in 1..4) {
            $bmp = New-Object Drawing.Bitmap "$WorkDir\cursor_${look}_s$i.png"; $full = 0; $tint = 0; $dark = 0
            for ($y = 25; $y -lt 44; $y++) { for ($x = 8 + 9 * 4; $x -lt 8 + 9 * 5; $x++) {
                $c = $bmp.GetPixel($x, $y)
                if ($c.R -gt 250 -and [Math]::Abs($c.G - 128) -le 3 -and $c.B -lt 5) { $full++ } elseif ($c.R -gt $c.B + 80) { $tint++ } elseif ($c.R + $c.G + $c.B -lt 60) { $dark++ } } }
            $bmp.Dispose(); , @([int](100 * $full / 171), [int](100 * $tint / 171), [int](100 * $dark / 171)) }
        $seen = "${look}: " + (($n | ForEach-Object { $_ -join '/' }) -join ' ')
        $low, $high = $cases[$look]
        if ($n[0][0] -lt $low -or $n[0][0] -gt $high) { $bad += "$seen - on a blank cell $low to $high % of it should have the colour" }
        elseif ($look -eq 'soft' -and $n[0][1] -lt 95) { $bad += "$seen - the blank cell should be tinted" }
        elseif ($look -in 'block', 'none' -and ($n[1][0] -lt 40 -or $n[1][2] -lt 5)) { $bad += "$seen - a letter in the block should be black on the colour" }
        elseif ($n[2][0] -lt 8 -or $n[2][0] -gt 30) { $bad += "$seen - a bar the program asks for should be a bar" }
        elseif ($n[3][0] + $n[3][1] -gt 0) { $bad += "$seen - without the keyboard the cursor should have no colour" }
    }
    if ($bad) { return "percent of the cell in the colour / tinted / black, in the four photographs: " + ($bad -join '; ') + " (see $WorkDir\cursor_*.png)" }
}

$tests['full-screen program hides history'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $t = '{CLIENT:1089:595}{SLEEP:500}type nl.txt{ENTER}{SLEEP:800}{WHEELUP:4:300:300}{SLEEP:200}.\alt.cmd{ENTER}{SLEEP:900}' + $select + '1}' +
         '{ENTER}{SLEEP:700}{WHEELUP:5:300:300}{SLEEP:300}' + $select + '2}'
    $r = Invoke-Drive 'alt' $ini $t -Clip
    $script:last = $r
    $in = (Get-Clip $r 1) -join "`n"
    if ($in -notmatch 'ALTSCREEN-TEXT') { return "the full-screen text is not in the window: [$($in.Substring(0, [Math]::Min(80, $in.Length)))]" }
    if ($in -match 'abcdefgh') { return 'history shows through the full-screen program' }
    $after = (Get-Clip $r 2) -join "`n"
    if ($after -notmatch 'abcdefgh') { return 'history cannot be scrolled after the program has left' }
}

# Alt+Shift+Enter: the whole screen without frame and bar, and back to the window as it was.
$tests['full screen and back'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $t = '{CLIENT:1089:595}{SLEEP:500}{STATE:1}{SHOT:1}{ALTSHIFT:13}{SLEEP:900}{STATE:2}{SHOT:2}' +
         'echo typed{CTRLSHIFT:70}{SLEEP:500}{SHOT:3}{ESC}{SLEEP:400}{SHOT:4}{ALTSHIFT:13}{SLEEP:900}{STATE:3}{SHOT:5}'
    $r = Invoke-Drive 'fullscreen' $ini $t
    $script:last = $r
    $state = @{}
    foreach ($line in $r) { if ($line -match '^state(\d): (.*)$') { $state[[int]$Matches[1]] = $Matches[2] } }
    if ($state.Count -ne 3) { return "the window's state was not reported three times: $($r -join '; ')" }
    if ($state[2] -notmatch 'window=(\d+)x(\d+) client=(\d+)x(\d+) client-origin-in-window=0,0') { return "in full screen the window has a frame: $($state[2])" }
    if ($Matches[1] -ne $Matches[3] -or $Matches[2] -ne $Matches[4]) { return "in full screen the window has a frame: $($state[2])" }
    Add-Type -AssemblyName System.Windows.Forms
    $screens = [System.Windows.Forms.Screen]::AllScreens | ForEach-Object { "$($_.Bounds.Width)x$($_.Bounds.Height)" }
    if ($screens -notcontains "$($Matches[1])x$($Matches[2])") { return "full screen is $($Matches[1])x$($Matches[2]), the screens are $($screens -join ', ')" }
    if ($state[3] -ne $state[1]) { return "the window did not come back as it was: [$($state[1])] then [$($state[3])]" }
    $c = 1..5 | ForEach-Object { Get-CornerColours "$WorkDir\fullscreen_s$_.png" }
    if ($c[0] -lt 3) { return "no window buttons seen in the window ($($c[0]) colours, see $WorkDir\fullscreen_s1.png)" }
    if ($c[1] -gt 1) { return "the bar is still there in full screen ($($c[1]) colours in the corner, see $WorkDir\fullscreen_s2.png)" }
    if ($c[2] -lt 2) { return "searching in full screen shows no search box ($($c[2]) colours, see $WorkDir\fullscreen_s3.png)" }
    $tabs = Get-CornerColours "$WorkDir\fullscreen_s3.png" -Left
    if ($tabs -gt 1) { return "searching in full screen shows more than the search box ($tabs colours where the tabs are, see $WorkDir\fullscreen_s3.png)" }
    if ($c[3] -gt 1) { return "the search box stayed after the search ended ($($c[3]) colours, see $WorkDir\fullscreen_s4.png)" }
    if ($c[4] -lt 3) { return "no window buttons after full screen ($($c[4]) colours, see $WorkDir\fullscreen_s5.png)" }
}

# GetConsoleWindow() is a hidden window under a pseudoconsole. farterm lays it
# over the grid, so what a program puts on it (PictureView's picture) is seen.
$tests['a window a program puts on the console window shows'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $t = '{CLIENT:1089:595}{SLEEP:500}type nl.txt{ENTER}{SLEEP:600}powershell -NoProfile -ExecutionPolicy Bypass -File "' + "$PSScriptRoot\conchild.ps1" +
         '" -Ms 6000{ENTER}{SLEEP:4500}{SHOT:1}{SLEEP:5000}{SHOT:2}'
    $r = Invoke-Drive 'conwin' $ini $t
    $script:last = $r
    $during = Get-OrangeCount "$WorkDir\conwin_s1.png"
    $after = Get-OrangeCount "$WorkDir\conwin_s2.png"
    # A quarter of a grid of 1080 x 570 pixels, every third pixel each way counted.
    if ($during -lt 15000 -or $during -gt 18500) { return "the program's window should cover a quarter of the grid: $during orange pixels counted (see $WorkDir\conwin_s1.png)" }
    if ($after -gt 0) { return "the program's window is gone but $after orange pixels are left (see $WorkDir\conwin_s2.png)" }
}

$tests['wheel is arrow keys for a full-screen program'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $t = '{CLIENT:1089:595}{SLEEP:500}powershell -NoProfile -ExecutionPolicy Bypass -File keys.ps1{ENTER}{SLEEP:2500}{WHEELUP:1:300:300}{SLEEP:300}{WHEELDN:2:300:300}{SLEEP:500}' + $select + '1}{ENTER}{SLEEP:500}'
    $r = Invoke-Drive 'wheelkeys' $ini $t -Clip
    $script:last = $r
    $text = (Get-Clip $r 1) -join ' '
    if ($text -notmatch 'KEYS:( UpArrow){3}( DownArrow){6}\s*$') { return "expected three Up and six Down keys, the program got: [$text]" }
}

$tests['reported folder: no network path, any host'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $newtab = '{ENTER}{SLEEP:500}{CTRLSHIFT:84}{SLEEP:300}{ENTER}{SLEEP:1500}cd{ENTER}{SLEEP:600}' + $select + '1}'
    $r = Invoke-Drive 'unc' $ini ('{CLIENT:1089:595}{SLEEP:500}.\unc.cmd' + $newtab) -Clip
    $script:last = $r
    $text = (Get-Clip $r 1) -join "`n"
    if ($text -match 'localhost|UNC') { return "the new tab went to the network folder: [$text]" }
    if ($text -notmatch '(?m)^[A-Za-z]:\\') { return "the new tab shows no folder: [$text]" }
    $r = Invoke-Drive 'uri' $ini ('{CLIENT:1089:595}{SLEEP:500}.\uri.cmd' + $newtab) -Clip
    $script:last = $r
    $text = (Get-Clip $r 1) -join "`n"
    if ($text -notmatch '(?m)^C:\\Windows\\Fonts$') { return "the new tab is not in C:\Windows\Fonts: [$text]" }
}

$tests['three tabs: rename, switch, search'] = {
    $ini = New-Ini 'three.ini' @('c = cmd.exe /k prompt $G') 'c, c, c'
    $t = '{CLIENT:1089:595}{SLEEP:800}{CTRLSHIFT:82}{SLEEP:200}work{ENTER}{SLEEP:300}{CTRLSHIFT:34}{SLEEP:300}type nl.txt{ENTER}{SLEEP:600}' +
         '{CTRLSHIFT:33}{SLEEP:300}echo first-tab{ENTER}{SLEEP:400}' + $select + '1}{CTRLSHIFT:34}{SLEEP:300}' + $select + '2}'
    $r = Invoke-Drive 'tabs' $ini $t -Clip
    $script:last = $r
    $one = (Get-Clip $r 1) -join "`n"
    if ($one -notmatch 'first-tab' -or $one -match 'abcdefgh') { return "the first tab does not hold its own text: [$one]" }
    $bad = Test-WholeLines (Get-Clip $r 2) 8
    if ($bad) { return "second tab: $bad" }
}

$tests['tabs: a name goes before the title'] = {
    # The program's title stays, also one it sets later; an empty name leaves the title alone.
    $ini = New-Ini 'name.ini' @('c = cmd.exe /k "title ONE& prompt $G"') 'c'
    $name = '{CLIENT:1089:595}{SLEEP:500}{CTRLSHIFT:82}{SLEEP:200}work{ENTER}{SLEEP:300}'
    foreach ($case in @(@($name, '^title: work: .*ONE'),
                        @(($name + 'title TWO{ENTER}{SLEEP:500}'), '^title: work: .*TWO'),
                        @(($name + '{CTRLSHIFT:82}{SLEEP:200}{BACK}{BACK}{BACK}{BACK}{ENTER}{SLEEP:300}'), '^title: (?!.*work).*ONE'))) {
        $r = Invoke-Drive 'name' $ini $case[0] -StartTitle 'ONE' -StartWaitMs 500
        $script:last = $r
        if (-not ($r -match $case[1])) { return "expected $($case[1]), got: $($r -match '^title: ')" }
    }
}

# The taskbar's previews: one for every tab as long as there are several, with a picture of a tab that is not in front.
# A click on one is not tested here: it brings the window forward, and with it the keyboard ({PREVIEWCLICK} in drive.ps1).
$tests['tabs: each has a preview on the taskbar'] = {
    $ini = New-Ini 'preview.ini' @("one = cmd.exe /k title AAA& type `"$WorkDir\rgb.txt`"", 'two = cmd.exe /k title BBB') 'one, two'
    $t = '{CLIENT:1089:595}{SLEEP:800}{CTRLSHIFT:34}{SLEEP:400}{PREVIEWS:1}{PREVIEWSHOT:1:0}{SHOT:1}{PREVIEWCLOSE:1}{SLEEP:500}{PREVIEWS:2}{SHOT:2}'
    $r = Invoke-Drive 'preview' $ini $t
    $script:last = $r
    $list = @($r | Where-Object { $_ -match '^previews\d: ' })
    if ($list[0] -notmatch 'AAA.* \| .*BBB') { return "two tabs should have two previews: [$($list[0])]" }
    if ($list[1] -ne 'previews2: ') { return "a single tab should have no preview of its own: [$($list[1])]" }
    $n = 1..2 | ForEach-Object { Get-OrangeCount "$WorkDir\preview_s$_.png" }
    if ($n[0] -gt 0) { return "the second tab should be in front at first (see $WorkDir\preview_s1.png)" }
    if ((Get-OrangeCount "$WorkDir\preview_p1.png") -lt 40) { return "the first tab's preview does not show its orange lines (see $WorkDir\preview_p1.png)" }
    if ($n[1] -lt 1500) { return "the cross of the second preview did not close its tab (see $WorkDir\preview_s2.png)" }
}

$tests['tabs: previews = 0 turns the previews off'] = {
    $ini = New-Ini 'nopreview.ini' @('one = cmd.exe /k title AAA', 'two = cmd.exe /k title BBB') 'one, two' 'previews = 0'
    $r = Invoke-Drive 'nopreview' $ini '{PREVIEWS:1}'
    $script:last = $r
    if (@($r) -notcontains 'previews1: ') { return "there are previews: $(@($r) -match '^previews')" }
}

$tests['closing the last tab ends the program'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $r = Invoke-Drive 'exit' $ini '{CLIENT:1089:595}{SLEEP:500}exit{ENTER}{SLEEP:1200}'
    $script:last = $r
    if (-not ($r -match 'process exited')) { return 'farterm is still running: ' + ($r -join ' | ') }
}

# farterm's own menu and messages. A stock menu or message box would be a
# second window of the program, and would wait for a real key or click.
# The second profile leaves a word in a file when it runs.
$menuProfiles = @('c = cmd.exe /k prompt $G', 'two = cmd.exe /k echo two>>ran.txt& title TAB-TWO', 'bad = no-such-program-farterm-test.exe')
function Clear-Ran { Remove-Item "$WorkDir\ran.txt" -ErrorAction SilentlyContinue }
function Get-Ran { if (Test-Path "$WorkDir\ran.txt") { @(Get-Content "$WorkDir\ran.txt").Count } else { 0 } }

$tests['tabs: closing one whose program does not end'] = {
    # Windows ends it after some seconds; the window goes on at once, with the other tab.
    $ini = New-Ini 'stubborn.ini' @("s = `"$(Get-Child)`" stubborn", 'c = cmd.exe /k "title OTHER& prompt $G"') 's, c'
    $r = Invoke-Drive 'stubborn' $ini '{ANSWERS:1}{CTRLSHIFT:87}{ANSWERS:2}{SLEEP:200}' -StartTitle 'STUBBORN' -StartWaitMs 500
    $script:last = $r
    if ("$r" -notmatch 'answers2: (\d+) ms') { return "no time: $r" }
    if ([int]$Matches[1] -gt 400) { return "the window stood still for $($Matches[1]) ms" }
    if (-not ($r -match '^title: .*OTHER')) { return "the tab is still there: $($r -match '^title: ')" }
}

$tests['paste: several lines are asked about'] = {
    $ini = New-Ini 'paste.ini' @('c = cmd.exe /k prompt $G') 'c'
    Write-File 'paste_set2.txt' "echo one>>pasted.txt`r`necho two>>pasted.txt`r`n"
    Write-File 'paste_set3.txt' "echo three>>pasted.txt`r`n"
    Remove-Item "$WorkDir\pasted.txt" -ErrorAction SilentlyContinue
    # Esc; then Enter, after a right-click; one line with its end is not asked about; the C of Cancel.
    $r = Invoke-Drive 'paste' $ini ('{CLIENT:1089:595}{SLEEP:500}{CLIPSET:2}{CTRLSHIFT:86}{SLEEP:300}{SHOT:1}{ESC}{SLEEP:500}echo zero{KEYDOWN:16}{KEYUP:16}{SLEEP:100}{ESC}' +
        '{RCLICK:300:300}{SLEEP:300}{ENTER}{SLEEP:700}{CLIPSET:3}{CTRLSHIFT:86}{SLEEP:700}{CLIPSET:2}{CTRLSHIFT:86}{SLEEP:300}{VK:67}{SLEEP:500}') -Clip
    $script:last = $r
    $got = if (Test-Path "$WorkDir\pasted.txt") { (Get-Content "$WorkDir\pasted.txt") -join ' ' } else { 'nothing' }
    if ($got -ne 'one two three') { return "what ran: $got (see $WorkDir\paste_s1.png)" }
}

$tests['paste: one block for a program that asks for it'] = {
    $ini = New-Ini 'block.ini' @("b = `"$(Get-Child)`" block `"$WorkDir\block.txt`"") 'b'
    Remove-Item "$WorkDir\block.txt" -ErrorAction SilentlyContinue
    Write-File 'block_set2.txt' "one`r`ntwo$esc[201~`r`nthree"
    $r = Invoke-Drive 'block' $ini '{CLIPSET:2}{CTRLSHIFT:86}{SLEEP:500}q{SLEEP:800}' -Clip -StartTitle 'BLOCK' -StartWaitMs 500
    $script:last = $r
    $got = if (Test-Path "$WorkDir\block.txt") { [IO.File]::ReadAllText("$WorkDir\block.txt") } else { 'nothing' }
    if ($got -ne '<ESC>[200~one<CR>two[201~<CR>three<ESC>[201~q') { return "the program got: $got" }
}

$tests['tabs: Ctrl+Shift+wheel goes through them'] = {
    # Down is the next tab, up the one before, round the ends; the text keeps its size.
    $ini = New-Ini 'tabwheel.ini' @('a = cmd.exe /k "title one& prompt $G"', 'b = cmd.exe /k "title two& prompt $G"', 'd = cmd.exe /k "title three& prompt $G"') 'a, b, d'
    $before = [IO.File]::ReadAllText($ini)
    foreach ($case in @('{TABDOWN:1}', 'two'), @('{TABDOWN:2}', 'three'), @('{TABUP:1}', 'three'), @('{TABDOWN:2}{TABDOWN:2}{TABUP:4}', 'one')) {
        $r = Invoke-Drive 'tabwheel' $ini ('{CTRLSHIFT:33}{SLEEP:200}{CTRLSHIFT:34}{SLEEP:200}' + $case[0] + '{SLEEP:300}')
        $script:last = $r
        $title = "$($r -match '^title: ')"
        if ($title -notlike "*$($case[1])*") { return "$($case[0]): expected the tab '$($case[1])', got [$title]" }
    }
    if ([IO.File]::ReadAllText($ini) -ne $before) { return 'the text size was changed and saved' }
}

$tests['font: the size the wheel gives is saved'] = {
    # In its own line of the file, and nothing else in it changes.
    $before = "; mine`r`n[update]`r`ncheck = no`r`n[font]`r`n;size = 20`r`nfamily = Consolas`r`n  Size=12`r`n; note`r`n[window]`r`ndim = 0`r`n[cursor]`r`nblink = no`r`n[profiles]`r`nc = cmd.exe /k prompt `$G`r`n[tabs]`r`nopen = c"
    Write-File 'font.ini' $before
    $r = Invoke-Drive 'fontwheel' "$WorkDir\font.ini" '{ZOOMIN:3}{ZOOMOUT:1}{SLEEP:1400}{SHOT:1}{ZOOMIN:1}{CLOSE}'   # the last notch just before the window goes
    $script:last = $r
    $now = [IO.File]::ReadAllText("$WorkDir\font.ini")
    if ($now -ne $before.Replace('Size=12', 'size = 15')) { return "the settings file is now: [$now]" }
}

$tests['font: the list shows each one, Esc goes back, Enter saves'] = {
    $ini = New-Ini 'font.ini' @('c = cmd.exe /k prompt $G') 'c'
    $before = [IO.File]::ReadAllText($ini)
    $list = '{CTRLSHIFT:84}{SLEEP:300}{END}{UP}{UP}{ENTER}{SLEEP:700}'
    $r = Invoke-Drive 'font1' $ini ('{COMESBACK:1}{BOUNDS:1}{SHOT:1}' + $list + '{SHOT:2}{HOME}{SLEEP:300}{RIGHT}{RIGHT}{RIGHT}{SLEEP:300}{SHOT:3}{BOUNDS:2}{ESC}{SLEEP:400}{SHOT:4}{BOUNDS:3}' + $list + '{RIGHT}{RIGHT}{RIGHT}{SLEEP:200}{COMESBACK:2}{MINIMIZE}{ESC}{SLEEP:300}{COMESBACK:3}')
    $script:last = $r
    $b = $r | Where-Object { $_ -match '^bounds\d: (.*)$' } | ForEach-Object { $Matches[1] }
    if ($b[0] -eq $b[1]) { return 'a larger font did not show: ' + $b[1] }
    if ($b[0] -ne $b[2] -or (Test-Images "$WorkDir\font1_s1.png" "$WorkDir\font1_s4.png")) { return "Esc did not bring the old font back: $($b -join ', ')" }
    $back = $r | Where-Object { $_ -match '^back\d: (.*)$' } | ForEach-Object { $Matches[1] }
    if ($back[0] -eq $back[1] -or $back[0] -ne $back[2]) { return "minimized, the window kept the size of the other font: $($back -join ', ')" }
    if ([IO.File]::ReadAllText($ini) -ne $before) { return 'the file was written without a font being picked' }
    # Picked: in the file, and a new window looks the same.
    $r = Invoke-Drive 'font2' $ini ($list + '{END}{SLEEP:300}{RIGHT}{ENTER}{SLEEP:500}{BOUNDS:1}')
    $script:last += $r
    $now = [IO.File]::ReadAllText($ini)
    if (-not $now.StartsWith($before.TrimEnd()) -or $now -notmatch '\[font\]\r\nfamily = \S[^\r\n]*\r\nsize = 13\r\n$') { return "the settings file is now: [$now]" }
    $r2 = Invoke-Drive 'font3' $ini '{BOUNDS:1}'
    $script:last += $r2
    $size = { param($x) ("$x" -replace '^.*bounds1: \S+ (\S+) .*$', '$1') }
    if ((& $size $r) -ne (& $size $r2)) { return "another size after a new start: $(& $size $r) and $(& $size $r2)" }
}

$tests['box: size and place'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    Add-Type -AssemblyName System.Windows.Forms
    $bounds = { param($name, $options) $r = Invoke-Drive $name $ini '{BOUNDS:1}{HIT:100:60}{SHOT:1}' -StartWaitMs 700 -ChildArgs "--box $options cmd.exe /k prompt `$G"
        $script:last = $r; if ("$r" -match 'bounds1: (-?\d+),(-?\d+) (\d+)x(\d+) client (\d+)x(\d+)') { , [int[]]$Matches[1..6] } else { , @(0, 0, 0, 0, 0, 0) } }
    $px = & $bounds 'boxpx' '--at 200,150 --size 500x300px'
    if (($px[0..3] -join ' ') -ne '200 150 500 300') { return "asked for 500x300px at 200,150, got $($px -join ' ')" }
    $a = & $bounds 'boxa' '--at 200,150 --size 60x15'; $b = & $bounds 'boxb' '--at 200,150 --size 70x18'
    # Ten more columns and three more rows are whole cells, and nothing but the grid and the scrollbar is in it.
    $cw = ($b[4] - $a[4]) / 10; $ch = ($b[5] - $a[5]) / 3
    if ($a[5] -ne 15 * $ch -or $a[4] -le 60 * $cw -or $a[4] -gt 62 * $cw) { return "60x15 cells of ${cw}x$ch are $($a -join ' ')" }
    $c = & $bounds 'boxc' '--size 40x8 --at right,bottom --top'
    $fits = [Windows.Forms.Screen]::AllScreens | Where-Object { $w = $_.WorkingArea; $w.Right -eq $c[0] + $c[2] -and $w.Bottom -eq $c[1] + $c[3] }
    if (-not $fits) { return "not in the corner of a screen: $($c -join ' ')" }
}

$tests['start: maximized, but not a box or a size that was asked for'] = {
    $ini = New-Ini 'max.ini' @('c = cmd.exe /k prompt $G') 'c'
    Write-File 'max.ini' ([IO.File]::ReadAllText($ini).Replace('dim = 0', "dim = 0`r`nmaximized = yes"))
    Add-Type -AssemblyName System.Windows.Forms
    $size = { param($name, $options) $r = Invoke-Drive $name $ini '{BOUNDS:1}' -StartWaitMs 700 -ChildArgs $options
        $script:last = $r; if ("$r" -match 'bounds1: (\S+) (\d+)x(\d+)') { "$($Matches[2])x$($Matches[3])" } }
    $work = [Windows.Forms.Screen]::AllScreens | ForEach-Object { "$($_.WorkingArea.Width)x$($_.WorkingArea.Height)" }
    $got = & $size 'max1' ''
    if ($work -notcontains $got) { return "not maximized: $got, the screens have $($work -join ', ')" }
    foreach ($options in '--box --size 500x300px cmd.exe', '--size 500x300px', '--size 500x300px --at 200,150') {
        $got = & $size 'max2' $options
        if ($got -ne '500x300') { return "${options}: $got" }
    }
}

$tests['box: a command that ends closes it, and its code comes back'] = {
    $fbox = "$(Split-Path $Exe)\fbox.exe"
    if (-not (Test-Path $fbox)) { return 'SKIP: no fbox.exe beside farterm.exe' }
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G', 'five = cmd.exe /c exit 5') 'c'
    # "start /min" opens the box minimized and without the keyboard.
    $run = { param($options) Write-File 'box.cmd' "@start `"`" /min /wait `"$fbox`" $options`r`n@exit /b %errorlevel%`r`n"
        $env:FARTERM_CONFIG = $ini; $since = Get-Date
        try { & cmd.exe /d /c "$WorkDir\box.cmd" | Out-Null } finally { $env:FARTERM_CONFIG = $null }
        "$LASTEXITCODE after $([int]((Get-Date) - $since).TotalSeconds)" }
    $got = @((& $run 'cmd.exe /c exit 3'), (& $run '-p five'), (& $run '--size 50x10 cmd.exe /c "ping -n 4 127.0.0.1 >nul"'))
    if ($got[0] -notmatch '^3 ' -or $got[1] -notmatch '^5 ' -or $got[2] -notmatch '^0 after [3-9]$') { return 'exit codes: ' + ($got -join ', ') }
}

$tests['box: --keep shows all of the output until Enter'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $r = Invoke-Drive 'keep' $ini '{SHOT:1}x{SLEEP:300}{SHOT:2}{ENTER}{SLEEP:800}' -StartWaitMs 1500 -ChildArgs '--box --keep --size 60x8 cmd.exe /c "for /l %i in (1,1,200) do @echo line %i"'
    $script:last = $r
    if (Test-Images "$WorkDir\keep_s1.png" "$WorkDir\keep_s2.png") { return 'a key changed what is shown' }
    if ("$r" -notmatch 'process exited') { return 'Enter did not close it' }
}

$tests['darker without the keyboard'] = {
    # 1 with the keyboard, 2 without; 3 text that came meanwhile, drawn row by row; 4 the same drawn at once;
    # 5 a message over it: not darker still. The background is 4080C0, and 45% darker 234669.
    $ini = New-Ini 'dim.ini' @('c = cmd.exe /k prompt $G') 'c' "[colors]`r`nbackground = 4080C0`r`n[window]`r`ndim = 45`r`n"
    $r = Invoke-Drive 'dim' $ini '{CLIENT:1089:595}{SLEEP:500}{FOCUS:1}{SHOT:1}{FOCUS:0}{SHOT:2}type nl.txt{ENTER}{SLEEP:800}echo x{ENTER}{SLEEP:500}{SHOT:3}{CLIENT:1089:700}{SLEEP:500}{CLIENT:1089:595}{SLEEP:700}{SHOT:4}{CTRLSHIFT:112}{SLEEP:300}{SHOT:5}{ESC}'
    $script:last = $r
    Add-Type -AssemblyName System.Drawing
    $seen = foreach ($i in 1, 2, 3, 5) { $b = New-Object Drawing.Bitmap "$WorkDir\dim_s$i.png"; $c = $b.GetPixel(1060, 560); $b.Dispose(); "$($c.R) $($c.G) $($c.B)" }
    $bad = foreach ($i in 0..3) { $want = if ($i) { 35, 70, 105 } else { 64, 128, 192 }; $got = -split $seen[$i]; if (0..2 | Where-Object { [Math]::Abs([int]$got[$_] - $want[$_]) -gt 2 }) { $i } }
    if ($null -ne $bad) { return 'the background is ' + ($seen -join ', ') }
    Test-Images "$WorkDir\dim_s3.png" "$WorkDir\dim_s4.png"
}

$tests['menu: arrow keys and Enter open a profile'] = {
    $ini = New-Ini 'menu.ini' $menuProfiles 'c'
    $t = '{CLIENT:1089:595}{SLEEP:500}{SHOT:1}{CLICKPLUS}{SLEEP:300}{SHOT:2}{WINDOWS:1}{DOWN}{ENTER}{SLEEP:1200}'   # the first entry, the default one, is lit
    Clear-Ran
    $r = Invoke-Drive 'menukeys' $ini $t
    $script:last = $r
    if (-not ($r -match '^windows1: 1 ')) { return 'the menu is not drawn in the window: ' + (($r -match '^windows') -join ' | ') }
    if (-not (Test-Images "$WorkDir\menukeys_s1.png" "$WorkDir\menukeys_s2.png")) { return 'the click on "+" drew nothing' }
    if ((Get-Ran) -ne 1) { return "the second profile was opened $(Get-Ran) times" }
}

$tests['menu: a click picks, a click elsewhere puts it away'] = {
    $ini = New-Ini 'menu.ini' $menuProfiles 'c'
    $t = '{CLIENT:1089:595}{SLEEP:500}{SHOT:1}{CLICKPLUS}{SLEEP:300}{CLICK:600:400}{SLEEP:300}{SHOT:2}' +
         '{CLICKPLUS}{SLEEP:300}{MENUITEM:1}{SLEEP:1200}'
    Clear-Ran
    $r = Invoke-Drive 'menumouse' $ini $t
    $script:last = $r
    $bad = Test-Images "$WorkDir\menumouse_s1.png" "$WorkDir\menumouse_s2.png"
    if ($bad) { return "the click elsewhere left something on the screen: $bad" }
    if ((Get-Ran) -ne 1) { return "a click on the second entry opened it $(Get-Ran) times" }
}

$tests['menu: the default profile, by a right-click on "+" and by Enter'] = {
    $ini = New-Ini 'menu.ini' $menuProfiles 'c' 'new = two'
    Clear-Ran
    $r = Invoke-Drive 'menudefault' $ini '{CLIENT:1089:595}{SLEEP:500}{RCLICKPLUS}{SLEEP:1200}{CTRLSHIFT:84}{SLEEP:300}{ENTER}{SLEEP:1200}'
    $script:last = $r
    if ((Get-Ran) -ne 2) { return "it was opened $(Get-Ran) times, expected 2" }
}

$tests['menu: a number picks an entry'] = {
    $ini = New-Ini 'menu.ini' $menuProfiles 'c'
    Clear-Ran   # 2 in the menu of "+", 2 on the number pad in that of Ctrl+Shift+T; 0, the tenth, is no entry, and the menu stays for the 2 after it
    $r = Invoke-Drive 'menunumber' $ini '{CLIENT:1089:595}{SLEEP:500}{CLICKPLUS}{SLEEP:300}2{SLEEP:1000}{CTRLSHIFT:84}{SLEEP:300}{SHOT:1}{VK:98}{SLEEP:1000}{CTRLSHIFT:84}{SLEEP:300}02{SLEEP:1000}'
    $script:last = $r
    if ((Get-Ran) -ne 3) { return "the second profile was opened $(Get-Ran) times, expected 3" }
}

$tests['menu: the profile picked last is lit, in the next window too'] = {
    $ini = New-Ini 'last.ini' $menuProfiles ''
    Clear-Ran   # picked in the menu of the empty window, then Enter in that of Ctrl+Shift+T
    $r = Invoke-Drive 'last1' $ini '{CLIENT:1089:595}{SLEEP:500}{DOWN}{ENTER}{SLEEP:1200}{CTRLSHIFT:84}{SLEEP:300}{ENTER}{SLEEP:1200}'
    $script:last = $r
    if ((Get-Ran) -ne 2) { return "in the first window it was opened $(Get-Ran) times, expected 2" }
    if (-not ((Get-Content $ini) -contains 'last = two')) { return 'the settings file does not keep it: ' + ((Get-Content $ini) -join ' | ') }
    # The next window lights it at once; a right-click on "+" still opens the default profile, the first one.
    $r = Invoke-Drive 'last2' $ini '{CLIENT:1089:595}{SLEEP:500}{ENTER}{SLEEP:1200}{RCLICKPLUS}{SLEEP:1200}'
    $script:last += $r
    if ((Get-Ran) -ne 3) { return "in the second window it was opened $(Get-Ran) times in all, expected 3" }
}

$tests['start: an empty window with the menu in it'] = {
    $ini = New-Ini 'start.ini' $menuProfiles ''
    Clear-Ran
    # A click beside the menu leaves it; a program that does not start leads back to it; then the second profile.
    $t = '{CLIENT:1089:595}{SLEEP:500}{SHOT:1}{WINDOWS:1}{CLICK:60:500}{SLEEP:200}{SHOT:2}{DOWN}{DOWN}{ENTER}{SLEEP:600}{SHOT:3}{ENTER}{SLEEP:300}{SHOT:4}{DOWN}{ENTER}{SLEEP:1500}'
    $r = Invoke-Drive 'start' $ini $t
    $script:last = $r
    if (-not ($r -match '^windows1: 1 ')) { return 'the menu is not drawn in the window: ' + (($r -match '^windows') -join ' | ') }
    if ((Get-CornerColours "$WorkDir\start_s1.png") -lt 3) { return 'the title bar is not there' }
    $bad = Test-Images "$WorkDir\start_s1.png" "$WorkDir\start_s2.png"
    if ($bad) { return "a click beside the menu changed something: $bad" }
    if (-not (Test-Images "$WorkDir\start_s1.png" "$WorkDir\start_s3.png")) { return 'no message about the program that cannot start' }
    $bad = Test-Images "$WorkDir\start_s1.png" "$WorkDir\start_s4.png"
    if ($bad) { return "the menu did not come back after the message: $bad" }
    if ((Get-Ran) -ne 1 -or -not ($r -match '^title: .*TAB-TWO')) { return "the second profile was opened $(Get-Ran) times: " + (($r -match '^title') -join ' ') }
    $r = Invoke-Drive 'startesc' $ini '{SLEEP:300}{ESC}{SLEEP:1000}'
    $script:last += $r
    if (-not ($r -match 'process exited')) { return 'Esc in the empty window did not close it' }
}

$tests['start: -p opens a profile'] = {
    $ini = New-Ini 'start.ini' ($menuProfiles + 'my tab = cmd.exe /k echo mine>>ran.txt& title TAB-MINE') 'c'
    Clear-Ran
    $r = Invoke-Drive 'startp' $ini '{SLEEP:1200}{CTRLSHIFT:34}{SLEEP:500}' -ChildArgs '-p two --profile "my tab"'
    $script:last = $r
    if ((Get-Content "$WorkDir\ran.txt" -ErrorAction SilentlyContinue | Sort-Object) -join ',' -ne 'mine,two') { return 'not both profiles ran: ' + ((Get-Content "$WorkDir\ran.txt" -ErrorAction SilentlyContinue) -join ',') }
    if (-not ($r -match '^title: .*TAB-MINE')) { return 'the tabs are not in the order they were named: ' + (($r -match '^title') -join ' ') }
    Clear-Ran   # a name that is not there: a message, then the menu
    $r = Invoke-Drive 'startpbad' $ini '{CLIENT:1089:595}{SLEEP:300}{SHOT:1}{ENTER}{SLEEP:300}{SHOT:2}{DOWN}{ENTER}{SLEEP:1200}' -ChildArgs '-p no-such-profile'
    $script:last += $r
    if ((Get-Ran) -ne 1) { return "after a name that is not a profile the menu did not open one ($(Get-Ran))" }
}

$tests['profile: its folder, and a .cmd file run in it'] = {
    $dir = "$WorkDir\a folder"
    New-Item -ItemType Directory -Force $dir | Out-Null
    Write-File 'a folder\set up.cmd' "@echo off`r`nset FROM_SETUP=set`r`ntitle SETUP-DONE`r`n"
    $env:FARTERM_TEST_DIR = $WorkDir   # a variable in the folder's name, and no quotes
    $profiles = @('c = cmd.exe /k prompt $G', 'dev = %comspec% /k "set up.cmd"', 'ps = powershell.exe -NoLogo -NoProfile', 'gone = cmd.exe')
    $folders = "[folders]`r`nps = `"$dir`"`r`nDEV = %FARTERM_TEST_DIR%\a folder`r`ngone = $WorkDir\no-such-folder`r`n"
    $ini = New-Ini 'folders.ini' $profiles '' $folders
    try {
        Clear-Ran; Remove-Item "$dir\*.txt" -ErrorAction SilentlyContinue
        # Typed at the prompt that the file left behind: in which folder, and is what it set still there?
        $r = Invoke-Drive 'folder' $ini '{CLIENT:1089:595}{SLEEP:500}2{SLEEP:1200}set from_setup>here.txt{ENTER}{SLEEP:500}{CTRLSHIFT:84}{SLEEP:300}3{SLEEP:3500}ni ps.txt{ENTER}{SLEEP:800}{SHOT:1}{CTRLSHIFT:84}{SLEEP:300}4{SLEEP:500}{SHOT:2}'
        $script:last = $r
    } finally { $env:FARTERM_TEST_DIR = $null }
    if (-not (Test-Path "$dir\here.txt")) { return 'cmd did not start in the folder of its profile' }
    if ((Get-Content "$dir\here.txt") -notmatch 'FROM_SETUP=set') { return 'what the .cmd file set is gone: ' + (Get-Content "$dir\here.txt") }
    if (-not (Test-Path "$dir\ps.txt")) { return 'PowerShell did not start in the folder of its profile' }
    if (-not (Test-Images "$WorkDir\folder_s1.png" "$WorkDir\folder_s2.png")) { return 'no message about the folder that is not there' }
}

$tests['profile: its environment variables'] = {
    # [env] is for every tab, [env e] for that profile only; farterm's own environment, and so the other tab's, stays as it was.
    $dir = "$WorkDir\envdir"
    New-Item -ItemType Directory -Force $dir | Out-Null
    Remove-Item "$WorkDir\env-e.txt", "$WorkDir\env-c.txt" -ErrorAction SilentlyContinue
    $profiles = @("e = cmd.exe /c set FT_>""$WorkDir\env-e.txt""& path>>""$WorkDir\env-e.txt""& echo %FT_B%>>""$WorkDir\env-e.txt""& cd>>""$WorkDir\env-e.txt""",
                  "c = cmd.exe /c set FT_>""$WorkDir\env-c.txt""")
    $more = "[env]`r`nFT_ALL = all`r`n[env e]`r`nFT_A = one`r`nFT_B = %FT_A%-two`r`nFT_GONE =`r`nFT_DIR = $dir`r`nPATH = C:\ft-env-test;%PATH%`r`n[folders]`r`ne = %FT_DIR%"
    $ini = New-Ini 'env.ini' $profiles 'e, c' $more
    $env:FT_GONE = 'there'; $env:FT_KEEP = 'kept'
    try { $r = Invoke-Drive 'env' $ini '{SLEEP:1500}' } finally { $env:FT_GONE = $null; $env:FT_KEEP = $null }
    $script:last = $r
    $e = @(Get-Content "$WorkDir\env-e.txt" -ErrorAction SilentlyContinue)
    $c = @(Get-Content "$WorkDir\env-c.txt" -ErrorAction SilentlyContinue)
    $want = @('FT_A=one', 'FT_ALL=all', 'FT_B=one-two', "FT_DIR=$dir", 'FT_KEEP=kept')
    if ((($e | Select-Object -First 5) -join '|') -ne ($want -join '|') -or $e[5] -notlike 'PATH=C:\ft-env-test;*' -or $e[6] -ne 'one-two' -or $e[7] -ne $dir) {
        return 'the tab of the profile has: ' + ($e -join ' | ') }
    if (($c -join '|') -ne 'FT_ALL=all|FT_GONE=there|FT_KEEP=kept') { return 'the other tab has: ' + ($c -join ' | ') }
}

$tests['profile: a tab saved as one'] = {
    # The folder is the one the program in the tab said it is in. Comments stay, and so does the rest of the file.
    $before = "; my settings`r`n[update]`r`ncheck = no`r`n[cursor]`r`nblink = no`r`n[profiles]`r`nc = cmd.exe /k prompt `$G`r`n; a note`r`n`r`n[tabs]`r`nopen = c"
    Write-File 'save.ini' $before
    $dialog = '{CTRLSHIFT:84}{SLEEP:300}{END}{ENTER}{SLEEP:300}'
    $t = '{CLIENT:1089:595}{SLEEP:500}.\uri.cmd{ENTER}{SLEEP:500}' + $dialog + '{SHOT:1}c{ENTER}{SLEEP:200}{SHOT:2}{BACK}my fonts{ENTER}{SLEEP:500}{SHOT:3}' +   # "c" is taken
         $dialog + 'no{ESC}{SLEEP:300}{CTRLSHIFT:84}{SLEEP:300}2{SLEEP:1200}title %cd%{ENTER}{SLEEP:500}'
    $r = Invoke-Drive 'save' "$WorkDir\save.ini" $t
    $script:last = $r
    $want = "; my settings`r`n[update]`r`ncheck = no`r`n[cursor]`r`nblink = no`r`n[profiles]`r`nc = cmd.exe /k prompt `$G`r`n; a note`r`nmy fonts = cmd.exe /k prompt `$G`r`n`r`n[folders]`r`nmy fonts = C:\Windows\Fonts`r`n`r`n[tabs]`r`nopen = c`r`nlast = my fonts`r`n"
    $now = [IO.File]::ReadAllText("$WorkDir\save.ini")
    if ($now -ne $want) { return "the settings file is now: [$now]" }
    if (-not (Test-Images "$WorkDir\save_s1.png" "$WorkDir\save_s2.png")) { return 'a name that is taken was not refused' }
    if (-not ($r -match '^title: .*C:\\Windows\\Fonts')) { return 'the new profile did not open in its folder: ' + (($r -match '^title') -join ' ') }
}

$tests['settings: reload'] = {
    $ini = New-Ini 'reload.ini' @('c = cmd.exe /k prompt $G') 'c'
    New-Ini 'reload2.ini' @('c = cmd.exe /k prompt $G', 'two = cmd.exe /k echo two>>ran.txt') 'c' "[colors]`r`nbackground = 102030`r`n[font]`r`nsize = 16`r`n" | Out-Null
    Clear-Ran
    $reload = '{CTRLSHIFT:84}{SLEEP:300}{END}{UP}{UP}{UP}{UP}{ENTER}{SLEEP:600}'   # the last entry but four
    $t = '{CLIENT:1089:595}{SLEEP:500}{SHOT:1}copy /y reload2.ini reload.ini{ENTER}{SLEEP:500}' + $reload + '{SHOT:2}{CTRLSHIFT:84}{SLEEP:300}{DOWN}{ENTER}{SLEEP:1200}' +
         'del reload.ini{ENTER}{SLEEP:500}' + $reload + '{SHOT:3}{ENTER}{SLEEP:300}{SHOT:4}'
    $r = Invoke-Drive 'reload' $ini $t
    $script:last = $r
    Add-Type -AssemblyName System.Drawing
    $seen = foreach ($i in 1, 2, 4) { $b = New-Object Drawing.Bitmap "$WorkDir\reload_s$i.png"; "$($b.Width) $($b.GetPixel(500, 400).Name)"; $b.Dispose() }
    $w = $seen | ForEach-Object { [int]($_ -split ' ')[0] }
    if ($seen[0] -notlike '* ff000000' -or $seen[1] -notlike '* ff102030') { return "the new background is not there: $($seen -join ' | ')" }
    if ($w[1] -lt 1.2 * $w[0]) { return "the larger font did not make the window larger: $($w[0]) and $($w[1]) wide" }
    if ((Get-Ran) -ne 1) { return 'the new profile is not in the menu' }
    if (-not (Test-Images "$WorkDir\reload_s3.png" "$WorkDir\reload_s4.png")) { return 'no message about the missing file' }
    if ($seen[2] -ne $seen[1]) { return "a missing file changed the settings: $($seen -join ' | ')" }
}

$tests['settings: a file that cannot be opened'] = {
    # Only what happens when it cannot be opened: an editor would take the keyboard.
    $r = Invoke-Drive 'open' "$WorkDir\no-such-folder\farterm.ini" '{CLIENT:1089:595}{SLEEP:500}{SHOT:1}{CTRLSHIFT:84}{SLEEP:300}{DOWN}{ENTER}{SLEEP:500}{SHOT:2}{WINDOWS:1}{ENTER}{SLEEP:300}{SHOT:3}'
    $script:last = $r
    if (-not ($r -match '^windows1: 1 ')) { return 'the message is not drawn in the window: ' + (($r -match '^windows') -join ' | ') }
    if (-not (Test-Images "$WorkDir\open_s1.png" "$WorkDir\open_s2.png")) { return 'no message was drawn' }
    $bad = Test-Images "$WorkDir\open_s1.png" "$WorkDir\open_s3.png"
    if ($bad) { return "the message left something behind: $bad" }
}

$tests['keys: Ctrl+Shift+F1 shows them and puts them away'] = {
    $f1 = '{CTRLSHIFT:112}{SLEEP:300}'
    $ini = New-Ini 'keys.ini' $menuProfiles 'c'
    $r = Invoke-Drive 'winf1' $ini ('{CLIENT:1089:595}{SLEEP:500}{SHOT:1}' + $f1 + '{SHOT:2}{WINDOWS:1}' + $f1 + '{SHOT:3}{CLICKPLUS}{SLEEP:200}{END}{UP}{UP}{UP}{ENTER}{SLEEP:300}{SHOT:4}{ESC}{SLEEP:300}{SHOT:5}')
    $script:last = $r
    if (-not ($r -match '^windows1: 1 ')) { return 'the list is not drawn in the window: ' + (($r -match '^windows') -join ' | ') }
    if (-not (Test-Images "$WorkDir\winf1_s1.png" "$WorkDir\winf1_s2.png")) { return 'Ctrl+Shift+F1 drew nothing' }
    foreach ($pair in @(1, 3), @(2, 4), @(1, 5)) {
        $bad = Test-Images "$WorkDir\winf1_s$($pair[0]).png" "$WorkDir\winf1_s$($pair[1]).png"
        if ($bad) { return "photographs $($pair -join ' and ') should be the same: $bad" }
    }
    $ini = New-Ini 'keys.ini' $menuProfiles ''   # over the menu of an empty window, which then comes back
    $r = Invoke-Drive 'winf1start' $ini ('{CLIENT:1089:595}{SLEEP:500}{SHOT:1}' + $f1 + '{SHOT:2}' + $f1 + '{SHOT:3}')
    $script:last += $r
    if (-not (Test-Images "$WorkDir\winf1start_s1.png" "$WorkDir\winf1start_s2.png")) { return 'Ctrl+Shift+F1 drew nothing in the empty window' }
    $bad = Test-Images "$WorkDir\winf1start_s1.png" "$WorkDir\winf1start_s3.png"
    if ($bad) { return "the menu did not come back: $bad" }
}

$tests['updates: asked about once, and No is kept'] = {
    # Never answered with Yes here: that would ask GitHub.
    foreach ($open in 'c', '') {   # over a tab, and over the menu of an empty window, which then comes back
        $ini = New-Ini 'ask.ini' $menuProfiles $open
        $asks = [IO.File]::ReadAllText($ini).Replace("[update]`r`ncheck = no`r`n", "; mine`r`n")
        $r = Invoke-Drive 'asknot' $ini '{CLIENT:1089:595}{SLEEP:500}{SHOT:1}'
        Write-File 'ask.ini' $asks
        $r += Invoke-Drive 'ask' $ini '{CLIENT:1089:595}{SLEEP:500}{SHOT:1}{WINDOWS:1}{VK:78}{SLEEP:400}{SHOT:2}'
        $now = [IO.File]::ReadAllText($ini)
        $r += Invoke-Drive 'ask2' $ini '{CLIENT:1089:595}{SLEEP:500}{SHOT:1}'
        $script:last = $r
        if (-not ($r -match '^windows1: 1 ')) { return 'the question is not drawn in the window: ' + (($r -match '^windows') -join ' | ') }
        if (-not (Test-Images "$WorkDir\asknot_s1.png" "$WorkDir\ask_s1.png")) { return 'no question was drawn' }
        if ($now -ne ($asks + "`r`n[update]`r`ncheck = no`r`n")) { return "the settings file is now: [$now]" }
        foreach ($shot in 'ask_s2', 'ask2_s1') {
            $bad = Test-Images "$WorkDir\asknot_s1.png" "$WorkDir\$shot.png"
            if ($bad) { return "something is left of the question: $bad" }
        }
    }
}

$tests['message: a program that cannot start'] = {
    $ini = New-Ini 'menu.ini' $menuProfiles 'c'
    $t = '{CLIENT:1089:595}{SLEEP:500}{SHOT:1}{CLICKPLUS}{SLEEP:300}{MENUITEM:2}{SLEEP:600}{SHOT:2}{WINDOWS:1}xyz{SLEEP:300}{CLIPSET:1}{CTRL:67}{CLIPOUT:2}{SHOT:3}' +
         '{ESC}{SLEEP:400}{SHOT:4}xyz{SLEEP:300}' + $select + '1}'
    $r = Invoke-Drive 'message' $ini $t -Clip
    $script:last = $r
    if (-not ($r -match '^windows1: 1 ')) { return 'the message is not drawn in the window: ' + (($r -match '^windows') -join ' | ') }
    if (-not (Test-Images "$WorkDir\message_s1.png" "$WorkDir\message_s2.png")) { return 'no message was drawn' }
    $bad = Test-Images "$WorkDir\message_s2.png" "$WorkDir\message_s3.png"
    if ($bad) { return "typing or copying changed the screen under the message: $bad" }
    $copied = (Get-Clip $r 2) -join '|'
    if ($copied -ne 'Could not start||no-such-program-farterm-test.exe') { return "Ctrl+C on the message copied: [$copied]" }
    $bad = Test-Images "$WorkDir\message_s1.png" "$WorkDir\message_s4.png"
    if ($bad) { return "Esc did not leave the screen as it was: $bad" }
    $text = (Get-Clip $r 1) -join "`n"
    if ($text -notmatch 'xyz' -or $text -match 'xyzxyz') { return "typing after the message: [$text]" }
}

$tests['message: closing a window with two tabs asks first'] = {
    $ini = New-Ini 'confirm.ini' @('c = cmd.exe /k prompt $G') 'c, c' 'confirm_close = yes'
    $t = '{CLIENT:1089:595}{SLEEP:800}{SHOT:1}{CLOSE}{SHOT:2}{WINDOWS:1}{VK:78}{SLEEP:300}{SHOT:3}{CLOSE}{TAB}{ENTER}{SLEEP:300}{SHOT:4}' +
         'echo still-here{ENTER}{SLEEP:400}' + $select + '1}{CLOSE}{ENTER}{SLEEP:1200}'
    $r = Invoke-Drive 'confirm' $ini $t -Clip
    $script:last = $r
    if (-not ($r -match '^windows1: 1 ')) { return 'the question is not drawn in the window: ' + (($r -match '^windows') -join ' | ') }
    if (-not (Test-Images "$WorkDir\confirm_s1.png" "$WorkDir\confirm_s2.png")) { return 'no question was drawn' }
    $bad = Test-Images "$WorkDir\confirm_s1.png" "$WorkDir\confirm_s3.png"
    if ($bad) { return "the N key did not take the question away: $bad" }
    $bad = Test-Images "$WorkDir\confirm_s1.png" "$WorkDir\confirm_s4.png"
    if ($bad) { return "Tab and Enter did not take the question away: $bad" }
    $text = (Get-Clip $r 1) -join "`n"
    if ($text -notmatch 'still-here') { return "the window did not stay usable: [$text]" }
    if (-not ($r -match 'process exited')) { return 'Enter on the question did not close the window: ' + ($r -join ' | ') }
}

$tests['message: nothing could be started'] = {
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $r = Invoke-Drive 'nostart' $ini '{SLEEP:300}{SHOT:1}{WINDOWS:1}{ENTER}{SLEEP:1000}' -ChildArgs 'no-such-program-farterm-test.exe'
    $script:last = $r
    if (-not ($r -match '^windows1: 1 ')) { return 'no window with the message: ' + ($r -join ' | ') }
    if (-not ($r -match 'process exited')) { return 'Enter on the message did not close the window: ' + ($r -join ' | ') }
}

$tests['far: picture under a dialog repaints the same'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}{DOWN}{CTRL:81}{SLEEP:2000}{SHOT:5}{F7}{SLEEP:900}{SHOT:1}{REPAINT}{SLEEP:300}{SHOT:2}{ESC}{SLEEP:600}' +
         '{UP}{DOWN}{SLEEP:1500}{SHOT:3}{REPAINT}{SLEEP:300}{SHOT:4}{CTRL:81}{SLEEP:500}{F10}{SLEEP:500}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'farpic' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $bad = Test-Images "$WorkDir\farpic_s1.png" "$WorkDir\farpic_s2.png"
    if ($bad) { return "dialog over the picture: $bad" }
    $bad = Test-Images "$WorkDir\farpic_s3.png" "$WorkDir\farpic_s4.png"
    if ($bad) { return "after moving: $bad" }
    $orange = Get-OrangeCount "$WorkDir\farpic_s5.png"
    if ($orange -lt 1000) { return "no picture in the Quick View panel ($orange orange pixels counted, see $WorkDir\farpic_s5.png)" }
}

# A DDS file goes through farterm's own decoder, never Windows' codec; where its alpha is 0 the panel shows through.
$tests['far: a DDS texture shows, clear where it is transparent'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}{DOWN}{DOWN}{DOWN}{CTRL:81}{SLEEP:2000}{SHOT:1}{CTRL:81}{SLEEP:500}{F10}{SLEEP:500}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'fardds' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $orange = Get-OrangeCount "$WorkDir\fardds_s1.png"
    # Every third pixel each way is counted: the half that is there, 200 x 300, is about 6700; all of it would be twice that.
    if ($orange -lt 5700 -or $orange -gt 7700) { return "the left half of the texture should show and the right half be clear ($orange orange pixels counted, see $WorkDir\fardds_s1.png)" }
}

# An SVG says it is 24 x 24 but is drawn as large as the view is, and drawn anew when it is looked at closer.
$tests['far: an SVG fills the view and stays sharp closer up'] = {
    $farCmd = New-FarSetup 'drawings'
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    New-Item -ItemType Directory -Force "$WorkDir\drawings" | Out-Null
    [IO.File]::WriteAllText("$WorkDir\drawings\icon.svg", '<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path fill="#ff8000" d="M0 0H24L0 24z"/></svg>')
    $ini = New-Ini 'farsvg.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}{DOWN}{SLEEP:300}{VK:114}{SLEEP:2000}{SHOT:1}' +   # F3 on icon.svg
         '{VK:107}{VK:107}{VK:107}{SLEEP:1500}{SHOT:2}' +                                 # + three times
         '{ESC}{SLEEP:1200}{F10}{SLEEP:600}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'farsvg' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $n = 1..2 | ForEach-Object { Get-OrangeCount "$WorkDir\farsvg_s$_.png" }
    # Every third pixel each way: half of a square as high as the view, some 500 pixels, is about 14000; at its own size it would be 32.
    if ($n[0] -lt 11000 -or $n[0] -gt 18000) { return "the icon should fill the height of the view ($($n -join ', ') orange pixels counted, see $WorkDir\farsvg_s*.png)" }
    if ($n[1] -lt $n[0] * 1.2) { return "+ should show it larger ($($n -join ', ') orange pixels counted, see $WorkDir\farsvg_s*.png)" }
}

# Photographs for the view: p1.jpg is stored lying on its side - upright it is 900 x 1800, red above, blue below -,
# p2.jpg (green) and p3.jpg (orange) are 48 million pixels each, p4.jpg is magenta.
function New-Photos {
    Add-Type -AssemblyName PresentationCore, WindowsBase
    $dir = "$WorkDir\photos"
    New-Item -ItemType Directory -Force $dir | Out-Null
    $save = {
        param($name, $w, $h, $first, $second, $orientation)
        $row = New-Object byte[] ($w * 3)
        for ($x = 0; $x -lt $w; $x++) { $c = if ($x -lt $w / 2) { $first } else { $second }; $row[3 * $x] = $c[2]; $row[3 * $x + 1] = $c[1]; $row[3 * $x + 2] = $c[0] }
        $px = New-Object byte[] ($w * 3 * $h)
        for ($y = 0; $y -lt $h; $y++) { [Buffer]::BlockCopy($row, 0, $px, $y * $w * 3, $w * 3) }
        $src = [Windows.Media.Imaging.BitmapSource]::Create($w, $h, 96, 96, [Windows.Media.PixelFormats]::Bgr24, $null, $px, $w * 3)
        $meta = New-Object Windows.Media.Imaging.BitmapMetadata 'jpg'
        if ($orientation) { $meta.SetQuery('/app1/ifd/{ushort=274}', [uint16]$orientation) }
        $e = New-Object Windows.Media.Imaging.JpegBitmapEncoder; $e.QualityLevel = 95
        $e.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create($src, $null, $meta, $null))
        $s = [IO.File]::Create("$dir\$name"); $e.Save($s); $s.Close()
    }
    if (-not (Test-Path "$dir\p3.jpg")) {
        & $save 'p1.jpg' 1800 900 @(220, 0, 0) @(0, 0, 220) 6
        & $save 'p2.jpg' 8000 6000 @(0, 180, 0) @(0, 180, 0) 0
        & $save 'p3.jpg' 8000 6000 @(255, 128, 0) @(255, 128, 0) 0
    }
    & $save 'p4.jpg' 800 600 @(200, 0, 200) @(200, 0, 200) 0
}

# The colour in the middle of a photograph, or at a place of it, by name.
function Get-ColourAt([string]$File, [int]$X = 540, [int]$Y = 310) {
    $bmp = New-Object Drawing.Bitmap $File; $c = $bmp.GetPixel($X, $Y); $bmp.Dispose()
    $known = @{ red = @(220, 0, 0); blue = @(0, 0, 220); green = @(0, 180, 0); orange = @(255, 128, 0); magenta = @(200, 0, 200); white = @(255, 255, 255); black = @(0, 0, 0) }
    foreach ($k in $known.Keys) { $v = $known[$k]; if ([Math]::Abs($c.R - $v[0]) + [Math]::Abs($c.G - $v[1]) + [Math]::Abs($c.B - $v[2]) -lt 24) { return $k } }
    "($($c.R) $($c.G) $($c.B))"
}

# How many pixels of a text row of the left panel's first column (0: the first file) or, with -Title, of the view's title are yellow.
function Get-YellowCount([string]$File, [int]$Row, [switch]$Title) {
    $bmp = New-Object Drawing.Bitmap $File; $n = 0
    $top = if ($Title) { 26 } else { 82 + 19 * $Row }
    for ($y = $top; $y -lt $top + 18; $y++) { for ($x = 12; $x -lt 265; $x++) { $c = $bmp.GetPixel($x, $y); if ($c.R -gt 170 -and $c.G -gt 170 -and $c.B -lt 100) { $n++ } } }
    $bmp.Dispose(); $n
}

# How many pixels of text the view's second row has in the cells from $From on, up to $To: the file's size comes first, then what the terminal writes.
function Get-InfoCount([string]$File, [int]$From, [int]$To = 110) {
    $bmp = New-Object Drawing.Bitmap $File; $n = 0
    for ($y = 45; $y -lt 62; $y++) { for ($x = 8 + 9 * $From; $x -lt 8 + 9 * $To; $x++) { if ($bmp.GetPixel($x, $y).G -gt 100) { $n++ } } }
    $bmp.Dispose(); $n
}

# A photo taken on its side stands up; Ins and Del mark files, which the panel shows after Esc.
$tests['far: a photo stands upright, and Ins and Del mark files in the view'] = {
    $farCmd = New-FarSetup 'photos'
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    New-Photos
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}{DOWN}{SLEEP:300}{VK:114}{SLEEP:1800}{SHOT:1}' +  # F3 on p1.jpg
         '{VK:45}{SLEEP:500}{SHOT:2}' +                                                 # Ins: marked
         '{VK:34}{SLEEP:1500}{VK:45}{SLEEP:300}{VK:46}{SLEEP:500}{SHOT:3}' +            # PgDn, Ins and Del: p2.jpg is not
         '{VK:34}{SLEEP:1500}{VK:45}{SLEEP:500}{SHOT:4}' +                              # PgDn, Ins: p3.jpg is
         '{ESC}{SLEEP:1200}{DOWN}{SLEEP:500}{SHOT:5}' +                                 # the panel, the cursor out of the way, on p4.jpg
         '{F10}{SLEEP:600}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'farmark' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    Add-Type -AssemblyName System.Drawing
    $f = "$WorkDir\farmark_s"
    $up = "$(Get-ColourAt "${f}1.png" 540 180) above $(Get-ColourAt "${f}1.png" 540 480), $(Get-ColourAt "${f}1.png" 300 310) beside"
    if ($up -ne 'red above blue, black beside') { return "the photo should stand upright, red above blue, black beside: $up (see ${f}1.png)" }
    $next = "$(Get-ColourAt "${f}3.png"), $(Get-ColourAt "${f}4.png")"
    if ($next -ne 'green, orange') { return "PgDn should show the green picture, then the orange one: $next (see ${f}3.png, ${f}4.png)" }
    $titles = 1..4 | ForEach-Object { Get-YellowCount "$f$_.png" -Title }
    if ($titles[0] -gt 0 -or $titles[1] -lt 50 -or $titles[2] -gt 0 -or $titles[3] -lt 50) { return "the title should be yellow on marked files only, the second and fourth photograph; yellow pixels: $($titles -join ', ') (see ${f}*.png)" }
    # The name starts in cell 7; the size has twelve cells, the rest is the terminal's.
    $info = 1, 3, 4 | ForEach-Object { "$(Get-InfoCount "$f$_.png" 7 19)/$(Get-InfoCount "$f$_.png" 19 60)" }
    foreach ($i in $info) { $a, $b = $i -split '/'; if ([int]$a -lt 40 -or [int]$b -lt 120) { return "the second row should have the file's size and what is known of the picture; pixels of text in either: $($info -join ', ') (see ${f}*.png)" } }
    $rows = 0..3 | ForEach-Object { Get-YellowCount "${f}5.png" $_ }
    if ($rows[0] -lt 30 -or $rows[1] -gt 0 -or $rows[2] -lt 30 -or $rows[3] -gt 0) { return "the panel should show p1.jpg and p3.jpg marked; yellow pixels of the four rows: $($rows -join ', ') (see ${f}5.png)" }
}

# The next picture is decoded ahead; if its file is written anew in the meantime, the new one is shown all the same.
$tests['far: a picture decoded ahead is not shown if its file has changed'] = {
    $farCmd = New-FarSetup 'photos'
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    New-Photos
    $f = "$WorkDir\farahead_s"
    Remove-Item "${f}*.png" -ErrorAction SilentlyContinue
    $swap = Start-Job -ArgumentList "${f}1.png", "$WorkDir\photos" {   # once p3.jpg has been photographed, p4.jpg turns into the picture p1.jpg
        param($shot, $dir)
        $until = (Get-Date).AddSeconds(60)
        while (-not (Test-Path $shot)) { if ((Get-Date) -gt $until) { return 'too late' }; Start-Sleep -Milliseconds 100 }
        [IO.File]::WriteAllBytes("$dir\p4.jpg", [IO.File]::ReadAllBytes("$dir\p1.jpg")); 'changed'
    }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}{DOWN}{DOWN}{DOWN}{SLEEP:300}{VK:114}{SLEEP:2500}{SHOT:1}{SLEEP:2500}' +  # F3 on p3.jpg; p4.jpg is decoded ahead
         '{VK:34}{SLEEP:1500}{SHOT:2}{VK:33}{SLEEP:1500}{SHOT:3}{ESC}{SLEEP:1200}{F10}{SLEEP:600}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'farahead' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $changed = Receive-Job $swap -Wait -AutoRemoveJob
    if ($changed -ne 'changed') { return "the file could not be changed in time: $changed" }
    Add-Type -AssemblyName System.Drawing
    $seen = "$(Get-ColourAt "${f}1.png"); $(Get-ColourAt "${f}2.png" 540 180) above $(Get-ColourAt "${f}2.png" 540 480); $(Get-ColourAt "${f}3.png")"
    if ($seen -ne 'orange; red above blue; orange') { return "expected orange; red above blue; orange - seen: $seen (see ${f}*.png)" }
}

# B in the view: what shows where the picture is transparent - black, white, grey and white squares.
$tests['far: B in the picture view changes what is behind the picture'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}{DOWN}{DOWN}{DOWN}{SLEEP:300}{VK:114}{SLEEP:1800}{SHOT:1}' +   # F3 on c_texture.dds: on black
         '{VK:66}{SLEEP:700}{SHOT:2}{VK:66}{SLEEP:700}{SHOT:3}{VK:66}{SLEEP:700}{SHOT:4}' +           # B: white, squares, black again
         '{VK:66}{VK:33}{SLEEP:1800}{SHOT:5}{VK:66}{VK:66}' +                                         # white, and PgUp: the picture before keeps it
         '{ESC}{SLEEP:1200}{F10}{SLEEP:600}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'farback' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $orange = 1..5 | ForEach-Object { Get-OrangeCount "$WorkDir\farback_s$_.png" }
    $white = 1..5 | ForEach-Object { Get-ShadeCount "$WorkDir\farback_s$_.png" 255 }
    $grey = 1..5 | ForEach-Object { Get-ShadeCount "$WorkDir\farback_s$_.png" 204 }
    $seen = "orange / white / grey pixels counted in the five photographs: $($orange -join ', ') / $($white -join ', ') / $($grey -join ', ') (see $WorkDir\farback_s*.png)"
    # Every third pixel each way: each half of the texture, 200 x 300, is about 6700.
    foreach ($i in 0..3) { if ($orange[$i] -lt 5700 -or $orange[$i] -gt 7700) { return "the half of the texture that is there should show all the time; $seen" } }
    if ($white[0] -gt 300 -or $grey[0] -gt 300) { return "at first the clear half should be black; $seen" }
    if ($white[1] -lt 5700 -or $white[1] -gt 7700 -or $grey[1] -gt 300) { return "after B the clear half should be white; $seen" }
    if ($white[2] -lt 2600 -or $white[2] -gt 4100 -or $grey[2] -lt 2600 -or $grey[2] -gt 4100) { return "after B twice the clear half should be grey and white squares; $seen" }
    if ($white[3] -gt 300 -or $grey[3] -gt 300) { return "after B three times the clear half should be black again; $seen" }
    # b_wide.png has no clear parts and is wider than the window: the white is behind the picture only, not above and below it.
    if ($orange[4] -lt 900 -or $orange[4] -gt 1700 -or $white[4] -gt 300) { return "PgUp should show the picture before, with no white around it; $seen" }
}

# F3 on a picture inside an archive: Far takes the file out for its viewer, and the view opens on that copy.
$tests['far: F3 shows a picture that is inside an archive'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    if (-not (Test-Path (Join-Path (Split-Path $Far) 'Plugins\arclite'))) { return 'SKIP: this Far has no archive plugin (arclite)' }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}{DOWN}{DOWN}{DOWN}{DOWN}{CTRL:34}{SLEEP:1500}{DOWN}{SLEEP:300}' +   # into d_pictures.zip, onto a_picture.png
         '{VK:114}{SLEEP:2000}{SHOT:1}' +                   # F3: the first picture
         '{VK:34}{SLEEP:2500}{SHOT:2}' +                    # PgDn: Far takes out the second
         '{VK:35}{SLEEP:2500}{SHOT:3}' +                    # End: and the last, the texture
         '{ESC}{SLEEP:1500}{SHOT:4}' +                      # Esc: the panels, not Far's viewer
         '{VK:114}{SLEEP:2000}{SHOT:5}{ESC}{SLEEP:1200}' +  # F3 again: the cursor was left on the texture
         '{F10}{SLEEP:600}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'fararc' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $n = 1..5 | ForEach-Object { Get-OrangeCount "$WorkDir\fararc_s$_.png" }
    $black = 1..5 | ForEach-Object { Get-ShadeCount "$WorkDir\fararc_s$_.png" 0 }
    $seen = "orange / black pixels counted in the five photographs: $($n -join ', ') / $($black -join ', ') (see $WorkDir\fararc_s*.png)"
    if ($n[0] -lt 22000 -or $n[0] -gt 27000) { return "F3 should show the first picture of the archive; $seen" }
    if ($n[1] -lt 900 -or $n[1] -gt 1700) { return "PgDn should show the second picture of the archive; $seen" }
    if ($n[2] -lt 5700 -or $n[2] -gt 7700) { return "End should show the last picture of the archive; $seen" }
    # The view is black around the texture (some 50000 of the pixels counted); the panels, and Far's viewer, are not.
    if ($n[3] -gt 0 -or $black[3] -gt 20000) { return "after Esc the panels should be back; $seen" }
    if ($n[4] -lt 5700 -or $n[4] -gt 7700) { return "F3 after Esc should show the texture again: the cursor is left on the picture last seen; $seen" }
}

# F3 in the results of Find File: the pictures found, in two folders, are gone through in the view.
$tests['far: F3 shows a picture in the results of Find File'] = {
    $farCmd = New-FarSetup 'found'
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    New-Item -ItemType Directory -Force "$WorkDir\found\one", "$WorkDir\found\two" | Out-Null
    Copy-Item "$WorkDir\pictures\a_picture.png" "$WorkDir\found\one"
    Copy-Item "$WorkDir\pictures\b_wide.png", "$WorkDir\pictures\c_texture.dds" "$WorkDir\found\two"
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}{ALT:118}{SLEEP:800}*.png,*.dds{ENTER}{SLEEP:2000}{SHOT:1}' +   # Alt+F7
         '{VK:114}{SLEEP:2000}{SHOT:2}' +                   # F3: the first one found
         '{VK:34}{SLEEP:1500}{SHOT:3}' +                    # PgDn: the next, in the other folder
         '{VK:35}{SLEEP:1500}{SHOT:4}' +                    # End: the texture
         '{ESC}{SLEEP:1500}{SHOT:5}' +                      # Esc: the results, not Far's viewer
         '{VK:114}{SLEEP:2000}{SHOT:6}{ESC}{SLEEP:1200}' +  # F3 again: the cursor was left on the texture
         '{ESC}{SLEEP:800}{F10}{SLEEP:600}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'farfound' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $n = 1..6 | ForEach-Object { Get-OrangeCount "$WorkDir\farfound_s$_.png" }
    $black = 1..6 | ForEach-Object { Get-ShadeCount "$WorkDir\farfound_s$_.png" 0 }
    $seen = "orange / black pixels counted in the six photographs: $($n -join ', ') / $($black -join ', ') (see $WorkDir\farfound_s*.png)"
    if ($n[1] -lt 22000 -or $n[1] -gt 27000) { return "F3 should show the first picture found; $seen" }
    if ($n[2] -lt 900 -or $n[2] -gt 1700) { return "PgDn should show the second picture found; $seen" }
    if ($n[3] -lt 5700 -or $n[3] -gt 7700) { return "End should show the last picture found; $seen" }
    if ($n[4] -gt 0 -or $black[4] -gt 20000) { return "after Esc the results should be back; $seen" }
    if ($n[5] -lt 5700 -or $n[5] -gt 7700) { return "F3 after Esc should show the texture again: the cursor is left on the picture last seen; $seen" }
}

# Going back in an archive shows the kept copy; marks made there are in the archive's panel after Esc, and no copy is left behind.
$tests['far: marking and going back in an archive'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    if (-not (Test-Path (Join-Path (Split-Path $Far) 'Plugins\arclite'))) { return 'SKIP: this Far has no archive plugin (arclite)' }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $before = @(Get-ChildItem $env:TEMP -Directory -Filter 'farterm-kept-*').Count
    $t = '{CLIENT:1089:595}{SLEEP:1500}{DOWN}{DOWN}{DOWN}{DOWN}{DOWN}{CTRL:34}{SLEEP:1500}{DOWN}{SLEEP:300}{VK:114}{SLEEP:1500}' +   # into e_many.zip, F3 on its first
         '{VK:45}{SLEEP:400}{VK:34}{SLEEP:1000}{VK:34}{SLEEP:1000}{VK:45}{SLEEP:400}{SHOT:1}' +   # Ins on 1, on to 3, Ins
         '{VK:33}{SLEEP:150}{SHOT:2}{VK:33}{SLEEP:150}{SHOT:3}' +                                 # back to 2 and 1
         '{VK:34}{SLEEP:400}{VK:34}{SLEEP:400}{VK:34}{SLEEP:1000}{SHOT:4}' +                      # over both again to 4, which Far takes out
         '{ESC}{SLEEP:1500}{SHOT:5}{F10}{SLEEP:600}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'farkept' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    Add-Type -AssemblyName System.Drawing
    $f = "$WorkDir\farkept_s"
    $at = 1..4 | ForEach-Object { $bmp = New-Object Drawing.Bitmap "$f$_.png"; $c = $bmp.GetPixel(540, 310); $bmp.Dispose(); if ([Math]::Abs($c.B - 200) -le 2) { [int][Math]::Round($c.R / 6) } else { 0 } }
    if (($at -join ', ') -ne '3, 2, 1, 4') { return "expected the pictures 3, 2, 1, 4 - seen: $($at -join ', ') (see ${f}*.png)" }
    $rows = 0..3 | ForEach-Object { Get-YellowCount "${f}5.png" $_ }
    if ($rows[0] -lt 30 -or $rows[1] -gt 0 -or $rows[2] -lt 30 -or $rows[3] -gt 0) { return "the archive's panel should show its first and third file marked; yellow pixels of the first four rows: $($rows -join ', ') (see ${f}5.png)" }
    $after = @(Get-ChildItem $env:TEMP -Directory -Filter 'farterm-kept-*').Count
    if ($after -gt $before) { return "the copies of the archive's files should be gone, but a folder farterm-kept-* is left in $env:TEMP" }
}

# PgDn held down in an archive goes over the files: the title follows the key, the picture is taken out when the key has rested.
$tests['far: PgDn held in an archive goes over the names, then shows the picture'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    if (-not (Test-Path (Join-Path (Split-Path $Far) 'Plugins\arclite'))) { return 'SKIP: this Far has no archive plugin (arclite)' }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}{DOWN}{DOWN}{DOWN}{DOWN}{DOWN}{CTRL:34}{SLEEP:1500}{DOWN}{SLEEP:300}{VK:114}{SLEEP:1500}' +   # into e_many.zip, F3 on its first
         '{KEYDOWN:34}{SLEEP:400}{SHOT:1}'                     # the first press has its picture at once
    foreach ($i in 2..7) { $t += "{REPEAT:34:4:33}{SHOT:$i}" }  # twenty-four repeats, looked at six times
    $t += '{KEYUP:34}{SLEEP:1200}{SHOT:8}{VK:33}{SLEEP:900}{SHOT:9}{ESC}{SLEEP:1500}{F10}{SLEEP:600}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'farhold' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    Add-Type -AssemblyName System.Drawing
    $titles = @{}
    $at = 1..9 | ForEach-Object {
        $bmp = New-Object Drawing.Bitmap "$WorkDir\farhold_s$_.png"; $c = $bmp.GetPixel(540, 310)
        $title = New-Object Text.StringBuilder
        for ($y = 28; $y -lt 43; $y += 2) { for ($x = 10; $x -lt 200; $x++) { [void]$title.Append($(if ($bmp.GetPixel($x, $y).G -gt 100) { '#' } else { '.' })) } }
        $bmp.Dispose()
        if ($_ -le 7) { $titles[$title.ToString()] = 1 }
        if ([Math]::Abs($c.B - 200) -le 2 -and [Math]::Abs($c.R + $c.G - 255) -le 3) { [int][Math]::Round($c.R / 6) } else { 0 }
    }
    $seen = "pictures seen (0: none): $($at -join ', '); different titles while the key was down: $($titles.Count) (see $WorkDir\farhold_s*.png)"
    if ($at -contains 0) { return "a picture should be on the screen all the time; $seen" }
    if (($at[0..6] | Where-Object { $_ -ne 2 })) { return "the first press should show the second picture, and it should stay while the key is down; $seen" }
    if ($titles.Count -lt 6) { return "the title should follow the key while it is down; $seen" }
    # The size follows the key as the name does; the rest is the picture's, and goes until the next one is there.
    $info = 1, 3, 6, 8 | ForEach-Object { "$(Get-InfoCount "$WorkDir\farhold_s$_.png" 9 21)/$(Get-InfoCount "$WorkDir\farhold_s$_.png" 21 62)" }
    $n = $info | ForEach-Object { , [int[]]($_ -split '/') }
    if (($n | Where-Object { $_[0] -lt 40 }) -or $n[0][1] -lt 120 -or $n[1][1] -ne 0 -or $n[2][1] -ne 0 -or $n[3][1] -lt 120) { return "second row: the size should be there all the time, the rest only with the picture the title names; pixels of text in either, photographs 1, 3, 6, 8: $($info -join ', '); $seen" }
    if ($at[7] -ne 26) { return "a press and twenty-four repeats from the first picture should end on the 26th; $seen" }
    if ($at[8] -ne 25) { return "PgUp should then show the one before; $seen" }
}

# F3 on a picture: the plugin shows it over the whole window; keys and the mouse look closer and move over it.
$tests['far: F3 shows a picture over the whole window'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}{DOWN}{SLEEP:300}{VK:114}{SLEEP:1500}{SHOT:1}' +   # F3 on a_picture.png
         '{VK:34}{SLEEP:1500}{SHOT:2}' +                    # PgDn: b_wide.png, the whole of it
         '{WHEELUP:3:40:80}{SLEEP:1500}{SHOT:3}' +          # the wheel over its orange corner: closer, the corner stays
         '{DRAG:600:300:300:300}{SLEEP:800}{SHOT:4}' +      # dragged to the left: the corner is out of the window
         '{VK:106}{SLEEP:1200}{SHOT:5}' +                   # *: the whole picture again
         '{VK:111}{SLEEP:1500}{VK:39}{VK:39}{VK:39}{VK:39}{VK:39}{VK:39}{VK:39}{VK:39}{VK:39}{VK:39}{VK:39}{VK:39}{SLEEP:800}{SHOT:6}' +   # /: real size, then to the right
         '{VK:106}{SLEEP:600}{CLIENT:900:500}{SLEEP:2500}{SHOT:7}' +   # whole again; the window made smaller
         '{ESC}{SLEEP:1200}{SHOT:8}{F10}{SLEEP:600}{ENTER}{SLEEP:800}'
    $r = Invoke-Drive 'farview' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $n = 1..8 | ForEach-Object { Get-OrangeCount "$WorkDir\farview_s$_.png" }
    $seen = "orange pixels counted in the eight photographs: $($n -join ', ') (see $WorkDir\farview_s*.png)"
    # Every third pixel each way is counted: 640 x 400 less the disc is about 25000; the corner square is 108 pixels a side when the picture is whole.
    if ($n[0] -lt 22000 -or $n[0] -gt 27000) { return "F3 should show the first picture whole, in its own size; $seen" }
    if ($n[1] -lt 900 -or $n[1] -gt 1700) { return "PgDn should show the second picture, whole; $seen" }
    # The point under the pointer stays: the square is 211 pixels a side now, 38 of them left of the window and 17 above it.
    if ($n[2] -lt 3300 -or $n[2] -gt 4100) { return "three steps closer about a point in the corner should keep that point in place; $seen" }
    if ($n[3] -gt 50) { return "dragged 300 pixels to the left, the corner should be out of the window; $seen" }
    if ($n[4] -lt 900 -or $n[4] -gt 1700) { return "* should show the whole picture again; $seen" }
    if ($n[5] -gt 50) { return "at real size and moved to the right there should be no corner; $seen" }
    if ($n[6] -lt 500 -or $n[6] -gt 1700) { return "in the smaller window the picture should be whole; $seen" }
    if ($n[7] -gt 0) { return "after Esc the picture should be gone; $seen" }
}

$tests['far: started from cmd, its screen stays out of history'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    Write-File 'runfar.cmd' "@echo off`r`n$farCmd`r`n"
    $ini = New-Ini 'cmd.ini' @('c = cmd.exe /k prompt $G') 'c'
    $t = '{CLIENT:1089:595}{SLEEP:500}type nl.txt{ENTER}{SLEEP:800}.\runfar.cmd{ENTER}{SLEEP:4000}{F10}{SLEEP:600}{ENTER}{SLEEP:2000}{WHEELUP:6:300:300}{SLEEP:300}' + $select + '1}'
    $r = Invoke-Drive 'farcmd' $ini $t -Clip
    $script:last = $r
    Test-WholeLines (Get-Clip $r 1) 8
}

# Needs the plugin: it tells farterm whether the panels are up.
$tests['far: history hides under the panels and scrolls with them off'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $copy = '{CLIPSET:1}{SDRAG:4:34:1075:585}{CTRLSHIFT:67}{CLIPOUT:'   # Far takes the mouse: Shift selects
    $t = '{CLIENT:1089:595}{SLEEP:1500}type ' + "$WorkDir\nl.txt" + '{ENTER}{SLEEP:2000}' +
         '{WHEELUP:6:1085:300}{SLEEP:400}{SHOT:1}' + $copy + '1}' +                    # panels up: the wheel on the strip finds no history
         '{CTRL:79}{SLEEP:800}{WHEELUP:6:300:300}{SLEEP:400}{SHOT:2}' + $copy + '2}' +  # panels off: the wheel scrolls back
         '{SHIFT:33}{SLEEP:400}{SHOT:3}' + $copy + '3}' +                              # ...and Shift+PgUp a page more
         '{CTRL:79}{SLEEP:800}{SHOT:4}' + $copy + '4}' +                               # panels up again: the screen, no history
         '{F10}{SLEEP:600}{ENTER}{SLEEP:1500}'
    $r = Invoke-Drive 'farscroll' $ini $t -Clip -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $one = (Get-Clip $r 1) -join "`n"
    if ($one -match 'abcdefgh' -or $one -notmatch 'a_picture') { return "with the panels up the window shows: [$($one.Substring(0, [Math]::Min(200, $one.Length)))]" }
    # Far keeps its clock in the top right corner, over the output: the line there is not whole.
    $whole = '^L(\d\d) (\d\dabcdefgh){13} END\1$'
    $two = Get-Clip $r 2
    if (@($two -match $whole).Count -lt 8) { return 'with the panels off, after the wheel: ' + (($two | Select-Object -First 3) -join ' | ') }
    if (($two -join "`n") -notmatch '(?m)^L4[0-4] ') { return 'with the panels off the wheel did not scroll back: ' + (($two | Select-Object -First 2) -join ' | ') }
    # The clock stays in the corner of the window: it does not go down with the row it is on.
    $clock = '\d:\d\d'
    if ($two[0] -notmatch $clock) { return "Far's clock is not in the corner of the scrolled window: [$($two[0])]" }
    $moved = @($two | Select-Object -Skip 1) -match $clock
    if ($moved) { return "Far's clock scrolled with the history: [$($moved[0])]" }
    # ...and its key bar at the bottom.
    $bottom = @($two | Where-Object { $_ }) | Select-Object -Last 1
    if ($bottom -notmatch '^1\w+\s+2\w+\s+3\w+') { return "Far's key bar is not at the bottom of the scrolled window: [$bottom]" }
    $three = Get-Clip $r 3
    if (@($three -match $whole).Count -lt 8) { return 'with the panels off, after Shift+PgUp: ' + (($three | Select-Object -First 3) -join ' | ') }
    if (($three -join "`n") -notmatch '(?m)^L2\d ') { return 'Shift+PgUp did not page back: ' + (($three | Select-Object -First 2) -join ' | ') }
    $four = (Get-Clip $r 4) -join "`n"
    if ($four -match 'abcdefgh' -or $four -notmatch 'a_picture') { return "with the panels up again the window shows: [$($four.Substring(0, [Math]::Min(200, $four.Length)))]" }
}

# Needs the plugin: with the panels off Far has no use for PgUp and PgDn, and they page the history.
$tests['far: PgUp and PgDn page the history with the panels off'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    # pages.txt: its orange lines are more than a window and less than two above the end.
    $t = '{CLIENT:1089:595}{SLEEP:1500}type ' + "$WorkDir\pages.txt" + '{ENTER}{SLEEP:2000}' +
         '{CTRL:79}{SLEEP:1000}{SHOT:1}' +                          # panels off: the end of the output
         '{VK:33}{SLEEP:400}{SHOT:2}' +                             # PgUp: a page back, the orange lines
         '{VK:33}{SLEEP:400}{SHOT:3}' +                             # ...and one more, past them
         '{VK:34}{SLEEP:400}{SHOT:4}' +                             # PgDn: the orange lines again
         '{VK:34}{SLEEP:400}{SHOT:5}{VK:34}{SLEEP:400}{SHOT:6}' +   # the end, and PgDn at the end changes nothing
         '{VK:33}{SLEEP:400}{CTRL:79}{SLEEP:1000}{SHOT:7}' +        # from a page back, the panels: another key is Far's
         '{VK:34}{SLEEP:600}{SHOT:8}' +                             # with the panels up PgDn is Far's too
         '{F10}{SLEEP:600}{ENTER}{SLEEP:1500}'
    $r = Invoke-Drive 'farpage' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $n = 1..8 | ForEach-Object { Get-OrangeCount "$WorkDir\farpage_s$_.png" }
    $seen = "orange pixels: $($n -join ', '); see $WorkDir\farpage_s*.png"
    if ($n[0] -gt 50) { return "the orange lines should be above the window at the end of the output; $seen" }
    if ($n[1] -lt 1500) { return "PgUp did not page back to the orange lines; $seen" }
    if ($n[2] -gt 50) { return "a second PgUp did not page past the orange lines; $seen" }
    if ($n[3] -lt 1500) { return "PgDn did not page forward to the orange lines; $seen" }
    if ($n[4] -gt 50 -or $n[5] -gt 50) { return "PgDn did not come to the end of the output; $seen" }
    if ($n[6] -gt 50) { return "Ctrl+O from a page back should bring the panels; $seen" }
    $moved = & "$PSScriptRoot\imgdiff.ps1" -A "$WorkDir\farpage_s7.png" -B "$WorkDir\farpage_s8.png"
    if ("$moved" -notmatch '(\d+) pixels differ' -or [int]$Matches[1] -lt 2000) { return "with the panels up PgDn should move the panel's cursor: $moved" }
}

# Far reads the output back from the console, which gives it sixteen colours, and
# writes that when the panels go: the terminal has to give the text its colours again.
$tests['far: output keeps its colours when the panels come and go'] = {
    $farCmd = New-FarSetup
    if (-not $farCmd) { return 'SKIP: needs -Far and the plugin in out\farterm' }
    $ini = New-Ini 'far.ini' @("far = $farCmd") 'far'
    $t = '{CLIENT:1089:595}{SLEEP:1500}type ' + "$WorkDir\rgb.txt" + '{ENTER}{SLEEP:2000}{SHOT:1}' +   # panels up, over the output
         '{CTRL:79}{SLEEP:1000}{SHOT:2}' +                                                           # panels off
         '{CTRL:79}{SLEEP:800}{CTRL:79}{SLEEP:1000}{SHOT:3}' +                                       # on and off again
         'echo more{ENTER}{SLEEP:1500}{SHOT:4}echo again{ENTER}{SLEEP:1500}{SHOT:5}' +               # commands with them off: the console host sends its copy again
         '{WHEELUP:2:300:300}{SLEEP:400}{SHOT:6}' +
         '{CTRL:79}{SLEEP:800}{F10}{SLEEP:600}{ENTER}{SLEEP:1500}'
    $r = Invoke-Drive 'farrgb' $ini $t -StartWaitMs 3000 -StartTitle '} - Far'
    $script:last = $r
    $n = 1..6 | ForEach-Object { Get-OrangeCount "$WorkDir\farrgb_s$_.png" }
    if ($n[0] -gt 200) { return "the panels should cover the orange lines ($($n[0]) orange pixels, see $WorkDir\farrgb_s1.png)" }
    foreach ($i in 1..5) {
        if ($n[$i] -lt 1500) { return "the orange lines lost their colour (photograph $($i + 1): $($n[$i]) orange pixels, see $WorkDir\farrgb_s$($i + 1).png)" }
    }
}

# --- run -------------------------------------------------------------------------------------------------------

if ($List) { $tests.Keys; exit 0 }
if ($Only) { $Only = @($Only | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ }) }   # -File passes "a,b" as one word
if (-not (Test-Path $Exe)) { throw "farterm.exe not found: $Exe (build it first)" }
New-Item -ItemType Directory -Force $WorkDir | Out-Null

# What the windows type at: sixty numbered lines that wrap, and small scripts that send sequences.
$chunks = (1..13 | ForEach-Object { '{0:d2}abcdefgh' -f $_ }) -join ''
Write-File 'nl.txt' ((1..60 | ForEach-Object { 'L{0:d2} {1} END{0:d2}' -f $_, $chunks }) -join "`r`n")
Write-File 'alt.cmd' "@echo off`r`necho $esc[?1049h$esc[HALTSCREEN-TEXT`r`nset /p x=`r`necho $esc[?1049l`r`n"
Write-File 'keys.ps1' ("`$e = [char]27; [Console]::Write(`"`$e[?1049h`$e[HKEYS:`")`r`n" +   # a full-screen program that names the keys it gets
    "while (`$true) { `$k = [Console]::ReadKey(`$true); if (`$k.Key -eq 'Enter') { break }; [Console]::Write(' ' + `$k.Key) }`r`n[Console]::Write(`"`$e[?1049l`")`r`n")
Write-File 'rgb.txt' ((1..4 | ForEach-Object { "$esc[48;2;255;128;0m$esc[38;2;0;0;0m  ORANGE LINE $_ $(' ' * 50)$esc[m" }) -join "`r`n")
Write-File 'pages.txt' ((@(1..60 | ForEach-Object { "before $_" }) + @(1..4 | ForEach-Object { "$esc[48;2;255;128;0m$esc[38;2;0;0;0m  ORANGE LINE $_ $(' ' * 50)$esc[m" }) +
    @(1..50 | ForEach-Object { "after $_" })) -join "`r`n")
Write-File 'cursor.cmd' ("@echo off`r`necho $esc[2J$esc[Hfar  Mr$esc[1;5H`r`nset /p x=$esc[1;5H`r`nset /p x=$esc[1;1Hfar Mr $esc[1;5H`r`n" +   # on a blank, on a letter, and a bar asked for
    "set /p x=$esc[6 q$esc[1;1Hfar  Mr$esc[1;5H`r`nset /p x=`r`n")
$u = { -join ($args | ForEach-Object { [char][int]"0x$_" }) }
$double = @((& $u 2554 2550 2550 2566 2550 2550 2557), (& $u 2551 20 20 2551 20 20 2551), (& $u 255F 2500 2500 256B 2500 2500 2562), (& $u 2551 20 20 2551 20 20 2551), (& $u 255A 2550 2550 2569 2550 2550 '255D'))
$arcs = @((& $u '256D' 2500 2500 256E), (& $u 2502 20 20 2502), (& $u 251C 2500 2500 2524), (& $u 2502 20 20 2502), (& $u 2570 2500 2500 256F))
Write-File 'frames.txt' ((0..4 | ForEach-Object { $double[$_] + ' ' + $arcs[$_] }) -join "`r`n")
Write-File 'frames.cmd' "@echo off`r`nchcp 65001 >nul`r`n<nul set /p `"x=$esc[97m$esc[2J$esc[H$esc[?25l`"`r`ntype `"%~dp0frames.txt`"`r`nset /p x=`r`n"
Write-File 'unc.cmd' "@echo $esc]9;9;\\localhost\c`$$esc\`r`n"
Write-File 'uri.cmd' "@echo $esc]7;file://somehost/C:/Windows/Fonts$esc\`r`n"

# With the screen turned off Windows draws nothing and every photograph is black:
# it is kept on for as long as this runs.
Add-Type -Name Screen -Namespace FarTermTests -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint flags);'
[void][FarTermTests.Screen]::SetThreadExecutionState([uint32]2147483651)   # continuous, system and display required

$failed = 0; $passed = 0; $skipped = 0
foreach ($name in $tests.Keys) {
    if ($Only -and -not ($Only | Where-Object { $name -like "*$_*" })) { continue }
    $script:last = @()
    $result = try { & $tests[$name] } catch { "error: $_" }
    $keyboard = @($script:last | Where-Object { $_ -match 'TOOK THE KEYBOARD' })
    if ($keyboard) { $result = ($keyboard -join '; ') + $(if ($result) { "; $result" }) }
    if (-not $result) { $passed++; "ok      $name" }
    elseif ("$result" -like 'SKIP:*') { $skipped++; "skipped $name  ($("$result".Substring(6)))" }
    else { $failed++; "FAILED  $name`n          $result" }
}
"`n$passed passed, $failed failed, $skipped skipped. Screenshots and test files: $WorkDir"
exit $(if ($failed) { 1 } else { 0 })
