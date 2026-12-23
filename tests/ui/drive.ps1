# Drives one farterm window for a test: starts it behind the other windows and
# never activated (so it cannot take the keyboard from whoever is typing),
# posts keys and mouse messages to it, and photographs it. run.ps1 uses this;
# by itself:
#
#   powershell -File drive.ps1 -Exe ..\..\out\farterm.exe -Out shot.png -Type 'dir{ENTER}{SLEEP:500}{SHOT:1}'
#
# -Type is text to type, with commands in braces:
#   {ENTER} {ESC} {TAB} {BACK} {UP} {DOWN} {LEFT} {RIGHT} {PGUP} {PGDN} {HOME} {END} {F1}..{F12}
#   {CTRL:vk} {ALT:vk} {SHIFT:vk} {CTRLSHIFT:vk} {ALTSHIFT:vk}   a key with modifiers, by virtual-key number
#   {SLEEP:ms}
#   {CLIENT:w:h}                                    resize so the client area is w x h pixels
#   {CLICK:x:y} {DBLCLICK:x:y} {RCLICK:x:y} {MCLICK:x:y} {DRAG:x1:y1:x2:y2}   (client pixels)
#   {WHEELUP:n:x:y} {WHEELDN:n:x:y} {ZOOMIN:n} {ZOOMOUT:n}
#   {MINIMIZE}    out of sight for good: coming back would take the keyboard
#   {COMESBACK:n} print the size a minimized window will come back with as "back<n>: wxh"
#   {TABDOWN:n} {TABUP:n}                             the wheel with Ctrl and Shift
#   {SHOT:n}      save the window as <Out>_s<n>.png      {SCREEN:n}  the same from the screen, frame included
#   {REPAINT}     make the window draw itself again in full
#   {FOCUS:1|0}   the look of the active / inactive window, without the keyboard
#   {CLIPSET:n}   put the text of <Out>_set<n>.txt on the clipboard   (needs -UseClipboard)
#   {CLIPOUT:n}   print the clipboard's text as "clip<n>: [...]"       (needs -UseClipboard)
#   {HIT:x:y} {STATE:n} {ICON:n} {CLOSE} {NCMOVE:ht} {NCDOWN:ht} {NCUP:ht} {NCDBL:ht:x:y}
#   {VK:n}        a plain key, by virtual-key number
#   {KEYDOWN:n} {REPEAT:n:times:ms} {KEYUP:n}   a key held down: pressed, repeating every so many ms, let go
#   {CLICKPLUS}   click the "+" of the title bar, wherever it is: its menu opens      {RCLICKPLUS}  right-click it
#   {MENUITEM:n}  click entry n (from 0) of the menu {CLICKPLUS} opened: one of the profiles
#   {BOUNDS:n}    print the window's visible bounds and the grid's area as "bounds<n>: x,y wxh client wxh"
#   {ANSWERS:n}   print how long the window takes to answer, as "answers<n>: <ms> ms"
#   {WINDOWS:n}   print the visible windows of the program as "windows<n>: <count> <classes>"
#   {PREVIEWS:n}  print the titles of the tabs' previews on the taskbar as "previews<n>: a | b", sorted
#   {PREVIEWSHOT:n:i}   save what Windows shows as the preview of number i of those (from 0) as <Out>_p<n>.png
#   {PREVIEWCLICK:i} {PREVIEWCLOSE:i}   what the taskbar sends when that preview, or its cross, is clicked.
#                 A click brings the window forward and so TAKES THE KEYBOARD: not for run.ps1
#
# The keys are posted, not pressed. {CTRL:vk} and the like therefore reach the
# program with the right key and modifiers but with the plain key's character:
# enough for Far and for farterm's own shortcuts, not for a program that reads
# Ctrl+R as the character 0x12.
#
# -StartTitle waits, before the first step, until the window's title holds that text.
# -UseClipboard saves what is on the clipboard and puts it back at the end.
# A line "TEST WINDOW TOOK THE KEYBOARD after: <step>" means a step activated the window.
param(
    [string]$Exe,
    [string]$ChildArgs = '',
    [string]$Type = '',
    [string]$Out,
    [int]$StartWaitMs = 2000,
    [string]$StartTitle = '',
    [int]$EndWaitMs = 1200,
    [int]$Width = 0,
    [int]$Height = 0,
    [int]$GpuSeconds = 0,
    [switch]$UseClipboard,
    [switch]$Keep,
    [string]$WorkDir = ''
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Drawing; using System.Runtime.InteropServices;
public static class W {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr ctx);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll")] public static extern short VkKeyScanW(char c);
  [DllImport("user32.dll")] public static extern uint MapVirtualKeyW(uint code, uint type);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool RedrawWindow(IntPtr h, IntPtr rect, IntPtr rgn, uint flags);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, System.Text.StringBuilder s, int n);
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool IsZoomed(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  public static long ScreenLParam(IntPtr h, int x, int y) {
    POINT p; p.X = x; p.Y = y; ClientToScreen(h, ref p);
    return (long)(((uint)(ushort)(short)p.Y << 16) | (uint)(ushort)(short)p.X);
  }
  delegate bool EnumProc(IntPtr h, IntPtr lp);
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr lp);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, System.Text.StringBuilder s, int n);
  // The visible top-level windows of a process: a stock menu or message box would be one more.
  public static string Windows(uint pid) {
    int count = 0; string classes = "";
    EnumWindows(delegate(IntPtr w, IntPtr lp) {
      uint owner; GetWindowThreadProcessId(w, out owner);
      if (owner == pid && IsWindowVisible(w)) { var s = new System.Text.StringBuilder(128); GetClassNameW(w, s, 128); count++; classes += " " + s; }
      return true; }, IntPtr.Zero);
    return count + classes;
  }
  // The windows that stand for the tabs in the taskbar's previews, by title.
  public static IntPtr[] Previews(uint pid) {
    var found = new System.Collections.Generic.List<IntPtr>();
    EnumWindows(delegate(IntPtr w, IntPtr lp) {
      uint owner; GetWindowThreadProcessId(w, out owner);
      if (owner == pid) { var s = new System.Text.StringBuilder(128); GetClassNameW(w, s, 128); if (s.ToString() == "FarTermTab") found.Add(w); }
      return true; }, IntPtr.Zero);
    found.Sort(delegate(IntPtr a, IntPtr b) { return string.CompareOrdinal(Title(a), Title(b)); });
    return found.ToArray();
  }
  public static string Title(IntPtr h) { var s = new System.Text.StringBuilder(512); GetWindowTextW(h, s, 512); return s.ToString(); }
  [StructLayout(LayoutKind.Sequential)] struct THUMB { public int flags; public RECT dest, source; public byte opacity; public int visible, clientOnly; }
  [DllImport("dwmapi.dll")] static extern int DwmRegisterThumbnail(IntPtr dest, IntPtr source, out IntPtr thumb);
  [DllImport("dwmapi.dll")] static extern int DwmUnregisterThumbnail(IntPtr thumb);
  [DllImport("dwmapi.dll")] static extern int DwmUpdateThumbnailProperties(IntPtr thumb, ref THUMB p);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr CreateWindowExW(uint ex, string cls, string name, uint style, int x, int y, int w, int h, IntPtr parent, IntPtr menu, IntPtr inst, IntPtr p);
  [DllImport("user32.dll")] static extern bool DestroyWindow(IntPtr h);
  // Has Windows show the preview in a small window of ours, as the taskbar does, and photographs that.
  public static string PreviewShot(IntPtr preview, string path, int width, int height) {
    IntPtr w = CreateWindowExW(0x08000088, "Static", "", 0x80000000, 40, 40, width, height, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);   // topmost, no taskbar button, never active
    IntPtr thumb; int hr = DwmRegisterThumbnail(w, preview, out thumb);
    if (hr == 0) {
      THUMB p = new THUMB(); p.flags = 1 | 4 | 8; p.dest.R = width; p.dest.B = height; p.opacity = 255; p.visible = 1;
      hr = DwmUpdateThumbnailProperties(thumb, ref p);
      ShowWindow(w, 4); System.Threading.Thread.Sleep(900);
      using (Bitmap bmp = new Bitmap(width, height)) {
        using (Graphics g = Graphics.FromImage(bmp)) g.CopyFromScreen(40, 40, 0, 0, bmp.Size);
        bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
      }
      DwmUnregisterThumbnail(thumb);
    }
    DestroyWindow(w); return "previewshot 0x" + hr.ToString("x");
  }
  public static long Hit(IntPtr h, int x, int y) { return (long)SendMessageW(h, 0x84, IntPtr.Zero, (IntPtr)ScreenLParam(h, x, y)); }
  public static string State(IntPtr h) {
    RECT w, c; GetWindowRect(h, out w); GetClientRect(h, out c); POINT o; o.X = 0; o.Y = 0; ClientToScreen(h, ref o);
    return "zoomed=" + IsZoomed(h) + " iconic=" + IsIconic(h) + " window=" + (w.R - w.L) + "x" + (w.B - w.T) + " client=" + c.R + "x" + c.B +
           " client-origin-in-window=" + (o.X - w.L) + "," + (o.Y - w.T) + " client-top-on-screen=" + o.Y;
  }
  public static void Key(IntPtr h, uint vk, bool ext) {
    uint sc = MapVirtualKeyW(vk, 0);
    long down = 1 | ((long)sc << 16) | (ext ? (1L << 24) : 0);
    long up = down | (1L << 30) | (1L << 31);
    PostMessageW(h, 0x100, (IntPtr)vk, (IntPtr)down);
    System.Threading.Thread.Sleep(15);
    PostMessageW(h, 0x101, (IntPtr)vk, (IntPtr)up);
    System.Threading.Thread.Sleep(15);
  }
  public static void KeyEdge(IntPtr h, uint vk, bool down, bool again) {
    long lp = 1 | ((long)MapVirtualKeyW(vk, 0) << 16) | (again || !down ? (1L << 30) : 0) | (down ? 0 : (1L << 31));
    PostMessageW(h, down ? 0x100u : 0x101u, (IntPtr)vk, (IntPtr)lp);
  }
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] static extern bool AttachThreadInput(uint a, uint b, bool attach);
  [DllImport("user32.dll")] static extern bool GetKeyboardState(byte[] s);
  [DllImport("user32.dll")] static extern bool SetKeyboardState(byte[] s);
  // Posts vk while the target thread believes a modifier is held (shared key state via AttachThreadInput).
  public static string Chord(IntPtr h, uint modVk, uint modVkSided, uint vk, bool sys) {
    uint pid; uint tid = GetWindowThreadProcessId(h, out pid);
    bool attached = AttachThreadInput(GetCurrentThreadId(), tid, true);
    byte[] s = new byte[256]; GetKeyboardState(s);
    s[modVk] = 0x80; s[modVkSided] = 0x80; SetKeyboardState(s);
    uint sc = MapVirtualKeyW(vk, 0);
    long lp = 1 | ((long)sc << 16) | (sys ? (1L << 29) : 0);
    PostMessageW(h, sys ? 0x104u : 0x100u, (IntPtr)vk, (IntPtr)lp);
    System.Threading.Thread.Sleep(80);
    PostMessageW(h, sys ? 0x105u : 0x101u, (IntPtr)vk, (IntPtr)(lp | (1L << 30) | (1L << 31)));
    System.Threading.Thread.Sleep(80);
    s[modVk] = 0; s[modVkSided] = 0; SetKeyboardState(s);
    AttachThreadInput(GetCurrentThreadId(), tid, false);
    return "attached=" + attached;
  }
  // Alt+Shift+vk: a system key, as Alt makes it.
  public static string Chord3(IntPtr h, uint vk) {
    uint pid; uint tid = GetWindowThreadProcessId(h, out pid);
    bool attached = AttachThreadInput(GetCurrentThreadId(), tid, true);
    byte[] s = new byte[256]; GetKeyboardState(s);
    s[0x12] = 0x80; s[0xA4] = 0x80; s[0x10] = 0x80; s[0xA0] = 0x80; SetKeyboardState(s);
    uint sc = MapVirtualKeyW(vk, 0);
    long lp = 1 | ((long)sc << 16) | (1L << 29);
    PostMessageW(h, 0x104u, (IntPtr)vk, (IntPtr)lp);
    System.Threading.Thread.Sleep(80);
    PostMessageW(h, 0x105u, (IntPtr)vk, (IntPtr)(lp | (1L << 30) | (1L << 31)));
    System.Threading.Thread.Sleep(80);
    s[0x12] = 0; s[0xA4] = 0; s[0x10] = 0; s[0xA0] = 0; SetKeyboardState(s);
    AttachThreadInput(GetCurrentThreadId(), tid, false);
    return "attached=" + attached;
  }
  public static string Chord2(IntPtr h, uint vk) {
    uint pid; uint tid = GetWindowThreadProcessId(h, out pid);
    bool attached = AttachThreadInput(GetCurrentThreadId(), tid, true);
    byte[] s = new byte[256]; GetKeyboardState(s);
    s[0x11] = 0x80; s[0xA2] = 0x80; s[0x10] = 0x80; s[0xA0] = 0x80; SetKeyboardState(s);
    uint sc = MapVirtualKeyW(vk, 0);
    long lp = 1 | ((long)sc << 16);
    PostMessageW(h, 0x100u, (IntPtr)vk, (IntPtr)lp);
    System.Threading.Thread.Sleep(80);
    PostMessageW(h, 0x101u, (IntPtr)vk, (IntPtr)(lp | (1L << 30) | (1L << 31)));
    System.Threading.Thread.Sleep(80);
    s[0x11] = 0; s[0xA2] = 0; s[0x10] = 0; s[0xA0] = 0; SetKeyboardState(s);
    AttachThreadInput(GetCurrentThreadId(), tid, false);
    return "attached=" + attached;
  }
  [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] public struct STARTUPINFO { public int cb; public string lpReserved, lpDesktop, lpTitle; public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags; public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError; }
  [StructLayout(LayoutKind.Sequential)] public struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int pid, tid; }
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool CreateProcessW(string app, System.Text.StringBuilder cmd, IntPtr pa, IntPtr ta, bool inherit, uint flags, IntPtr env, string dir, ref STARTUPINFO si, out PROCESS_INFORMATION pi);
  [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
  // Starts the program with its first window shown but not activated, so it never takes the keyboard.
  public static int StartQuiet(string exe, string args, string dir) {
    STARTUPINFO si = new STARTUPINFO(); si.cb = Marshal.SizeOf(typeof(STARTUPINFO)); si.dwFlags = 1; si.wShowWindow = 7;
    PROCESS_INFORMATION pi;
    System.Text.StringBuilder cmd = new System.Text.StringBuilder("\"" + exe + "\"" + (string.IsNullOrEmpty(args) ? "" : " " + args));
    if (!CreateProcessW(null, cmd, IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero, string.IsNullOrEmpty(dir) ? null : dir, ref si, out pi)) throw new System.ComponentModel.Win32Exception();
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); return pi.pid;
  }
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h, int attr, out RECT r, int size);
  public static string Bounds(IntPtr h) {
    RECT r, c; if (DwmGetWindowAttribute(h, 9, out r, 16) != 0) return "none";
    GetClientRect(h, out c); return r.L + "," + r.T + " " + (r.R - r.L) + "x" + (r.B - r.T) + " client " + c.R + "x" + c.B;
  }
  // Photographs the window as it is on screen, frame line included: puts it on top without activating it,
  // copies its visible bounds plus a margin, then puts it back behind everything.
  public static string Screen(IntPtr h, string path, int margin) {
    RECT r; if (DwmGetWindowAttribute(h, 9, out r, 16) != 0) return "no frame bounds";
    SetWindowPos(h, (IntPtr)(-1), 0, 0, 0, 0, 0x13); System.Threading.Thread.Sleep(350);
    using (Bitmap bmp = new Bitmap(r.R - r.L + 2 * margin, r.B - r.T + 2 * margin)) {
      using (Graphics g = Graphics.FromImage(bmp)) g.CopyFromScreen(r.L - margin, r.T - margin, 0, 0, bmp.Size);
      bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
    }
    SetWindowPos(h, (IntPtr)(-2), 0, 0, 0, 0, 0x13); SetWindowPos(h, (IntPtr)1, 0, 0, 0, 0, 0x13);
    return "screen " + (r.R - r.L) + "x" + (r.B - r.T);
  }
  [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
  // Hands the keyboard back to the window that had it before a test window took it.
  [StructLayout(LayoutKind.Sequential)] public struct PLACE { public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal; }
  [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref PLACE p);
  public static string ComesBack(IntPtr h) {
    PLACE p = new PLACE(); p.length = Marshal.SizeOf(typeof(PLACE)); GetWindowPlacement(h, ref p);
    return (p.normal.R - p.normal.L) + "x" + (p.normal.B - p.normal.T);
  }
  public static bool GiveBack(IntPtr h, IntPtr prev) {
    uint pid; uint tid = GetWindowThreadProcessId(h, out pid);
    // Minimizing the foreground window hands the keyboard to the window that had it before.
    ShowWindow(h, 6); System.Threading.Thread.Sleep(60); ShowWindow(h, 4);
    SetWindowPos(h, (IntPtr)1, 0, 0, 0, 0, 0x13); return GetForegroundWindow() != h;
  }
  public static void Capture(IntPtr h, string path) {
    RECT r; GetWindowRect(h, out r);
    using (Bitmap bmp = new Bitmap(r.R - r.L, r.B - r.T)) {
      using (Graphics g = Graphics.FromImage(bmp)) { IntPtr dc = g.GetHdc(); PrintWindow(h, dc, 2); g.ReleaseHdc(dc); }
      bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
    }
  }
}
'@
[void][W]::SetThreadDpiAwarenessContext([IntPtr](-4))

$named = @{ BACK = 0x08; ENTER = 0x0D; TAB = 0x09; ESC = 0x1B; UP = 0x26; DOWN = 0x28; LEFT = 0x25; RIGHT = 0x27; PGUP = 0x21; PGDN = 0x22; HOME = 0x24; END = 0x23 }
1..12 | ForEach-Object { $named["F$_"] = 0x6F + $_ }
$extended = 'UP','DOWN','LEFT','RIGHT','PGUP','PGDN','HOME','END'

$savedClip = $null; $hadClip = $false
if ($UseClipboard) {
    # Keep whatever the user has on the clipboard and put it back at the end.
    Add-Type -AssemblyName System.Windows.Forms
    $savedClip = New-Object System.Windows.Forms.DataObject
    $d = [System.Windows.Forms.Clipboard]::GetDataObject()
    if ($d) { foreach ($f in $d.GetFormats($false)) { try { $v = $d.GetData($f, $false); if ($null -ne $v) { $savedClip.SetData($f, $false, $v); $hadClip = $true } } catch {} } }
}
$prevFg = [W]::GetForegroundWindow()
$lastStep = 'start'
$p = Get-Process -Id ([W]::StartQuiet($Exe, $ChildArgs, $WorkDir))
try {
    $h = [IntPtr]::Zero
    for ($i = 0; $i -lt 50 -and $h -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 100; $p.Refresh(); if ($p.HasExited) { throw "process exited early with code $($p.ExitCode)" }; $h = $p.MainWindowHandle }
    if ($h -eq [IntPtr]::Zero) { throw 'no window' }
    [void][W]::ShowWindow($h, 4); [void][W]::SetWindowPos($h, [IntPtr]1, 0, 0, 0, 0, 0x13)   # started minimized; shown behind everything, not activated
    if ($Width -gt 0) { [void][W]::SetWindowPos($h, [IntPtr]::Zero, 0, 0, $Width, $Height, 0x16) }
    if ($StartTitle) {
        # A program that is slow to start now and then (a virus scan of a new file, a cold disk):
        # wait until its title is on the window, then the usual time for it to draw.
        $sb = New-Object System.Text.StringBuilder 512
        for ($i = 0; $i -lt 300; $i++) {
            [void]$sb.Clear(); [void][W]::GetWindowTextW($h, $sb, 512)
            if ($sb.ToString() -like "*$StartTitle*") { break }
            Start-Sleep -Milliseconds 100
        }
        if ($i -ge 300) { "the program did not start in 30 seconds: no '$StartTitle' in the title [$($sb.ToString())]" }
    }
    Start-Sleep -Milliseconds $StartWaitMs
    $gpuJob = $null
    if ($GpuSeconds -gt 0) {
        $gpuJob = Start-Job -ArgumentList $p.Id, $GpuSeconds -ScriptBlock { param($id, $n)
            Get-Counter "\GPU Engine(pid_$($id)_*)\Utilization Percentage" -SampleInterval 1 -MaxSamples $n -ErrorAction SilentlyContinue |
                ForEach-Object { ($_.CounterSamples | Where-Object { $_.InstanceName -match 'engtype_3d' } | Measure-Object CookedValue -Sum).Sum } }
        Start-Sleep -Milliseconds 1500
    }

    $rest = $Type + '{FOCUSCHECK}'
    while ($rest.Length -gt 0) {
        $fgNow = [W]::GetForegroundWindow()
        if ($fgNow -eq $h) { "TEST WINDOW TOOK THE KEYBOARD after: $lastStep (given back: " + [W]::GiveBack($h, $prevFg) + ')' } elseif ($fgNow -ne [IntPtr]::Zero) { $prevFg = $fgNow }
        $lastStep = $rest.Substring(0, [Math]::Min(24, $rest.Length))
        if ($rest -match '^\{([A-Z0-9]+)(?::(\d+))?(?::(\d+))?(?::(\d+))?(?::(\d+))?\}') {
            $name = $Matches[1]; $arg = $Matches[2]; $arg2 = $Matches[3]; $arg3 = $Matches[4]; $arg4 = $Matches[5]; $rest = $rest.Substring($Matches[0].Length)
            if ($name -eq 'SLEEP') { Start-Sleep -Milliseconds ([int]$arg) }
            elseif ($name -eq 'SCREEN') { [W]::Screen($h, ($Out -replace '\.png$', "_scr$arg.png"), 3) }
            elseif ($name -eq 'FOCUS') { [void][W]::PostMessageW($h, $(if ([int]$arg) { 7 } else { 8 }), [IntPtr]::Zero, [IntPtr]::Zero); Start-Sleep -Milliseconds 150 }   # the look of the active window, without the keyboard
            elseif ($name -eq 'FOCUSCHECK') { }
            elseif ($name -eq 'SHOT') { [W]::Capture($h, ($Out -replace '\.png$', "_s$arg.png")) }
            elseif ($name -eq 'REPAINT') { [void][W]::RedrawWindow($h, [IntPtr]::Zero, [IntPtr]::Zero, 1); Start-Sleep -Milliseconds 300 }
            elseif ($name -eq 'DRAG' -or $name -eq 'SDRAG') {
                $mk = if ($name -eq 'SDRAG') { 5 } else { 1 }
                $x1 = [int]$arg; $y1 = [int]$arg2; $x2 = [int]$arg3; $y2 = [int]$arg4
                [void][W]::PostMessageW($h, 0x201, [IntPtr]$mk, [IntPtr](($y1 -shl 16) -bor $x1)); Start-Sleep -Milliseconds 40
                foreach ($t in 1..6) { $x = [int]($x1 + ($x2 - $x1) * $t / 6); $y = [int]($y1 + ($y2 - $y1) * $t / 6)
                    [void][W]::PostMessageW($h, 0x200, [IntPtr]$mk, [IntPtr](($y -shl 16) -bor $x)); Start-Sleep -Milliseconds 25 }
                [void][W]::PostMessageW($h, 0x202, [IntPtr]($mk - 1), [IntPtr](($y2 -shl 16) -bor $x2)); Start-Sleep -Milliseconds 60 }
            elseif ($name -eq 'DBLCLICK') { $lp = [IntPtr](([int]$arg2 -shl 16) -bor [int]$arg)
                [void][W]::PostMessageW($h, 0x201, [IntPtr]1, $lp); [void][W]::PostMessageW($h, 0x202, [IntPtr]::Zero, $lp)
                [void][W]::PostMessageW($h, 0x203, [IntPtr]1, $lp); [void][W]::PostMessageW($h, 0x202, [IntPtr]::Zero, $lp); Start-Sleep -Milliseconds 80 }
            elseif ($name -eq 'RCLICK' -or $name -eq 'SRCLICK') { $lp = [IntPtr](([int]$arg2 -shl 16) -bor [int]$arg); $mk = if ($name -eq 'SRCLICK') { 6 } else { 2 }
                [void][W]::PostMessageW($h, 0x204, [IntPtr]$mk, $lp); Start-Sleep -Milliseconds 30; [void][W]::PostMessageW($h, 0x205, [IntPtr]($mk - 2), $lp); Start-Sleep -Milliseconds 80 }
            elseif ($name -eq 'MCLICK') { $lp = [IntPtr](([int]$arg2 -shl 16) -bor [int]$arg)
                [void][W]::PostMessageW($h, 0x207, [IntPtr]16, $lp); Start-Sleep -Milliseconds 30; [void][W]::PostMessageW($h, 0x208, [IntPtr]::Zero, $lp); Start-Sleep -Milliseconds 80 }
            elseif ($name -eq 'CLIPOUT') { Start-Sleep -Milliseconds 150; "clip$($arg): [" + ([System.Windows.Forms.Clipboard]::GetText() -replace "`r`n", '<CRLF>') + "]" }
            elseif ($name -eq 'CLIPSET') { [System.Windows.Forms.Clipboard]::SetText([IO.File]::ReadAllText(($Out -replace '\.png$', "_set$arg.txt"))); Start-Sleep -Milliseconds 100 }
            elseif ($name -eq 'HIT') { "hit($arg,$arg2) = " + [W]::SendMessageW($h, 0x84, [IntPtr]::Zero, [IntPtr][W]::ScreenLParam($h, [int]$arg, [int]$arg2)) }
            elseif ($name -eq 'KEYDOWN') { [W]::KeyEdge($h, [uint32]$arg, $true, $false) }
            elseif ($name -eq 'KEYUP') { [W]::KeyEdge($h, [uint32]$arg, $false, $true) }
            elseif ($name -eq 'REPEAT') { for ($q = 0; $q -lt [int]$arg2; $q++) { [W]::KeyEdge($h, [uint32]$arg, $true, $true); Start-Sleep -Milliseconds ([int]$arg3) } }
            elseif ($name -eq 'VK') { [W]::Key($h, [uint32]$arg, $false) }
            elseif ($name -eq 'BOUNDS') { "bounds$($arg): " + [W]::Bounds($h) }
            elseif ($name -eq 'ANSWERS') { $sw = [Diagnostics.Stopwatch]::StartNew(); [void][W]::SendMessageW($h, 0, [IntPtr]::Zero, [IntPtr]::Zero); "answers$($arg): $($sw.ElapsedMilliseconds) ms" }
            elseif ($name -eq 'PREVIEWS') { "previews$($arg): " + (([W]::Previews([uint32]$p.Id) | ForEach-Object { [W]::Title($_) }) -join ' | ') }
            elseif ($name -eq 'PREVIEWSHOT') { [W]::PreviewShot(@([W]::Previews([uint32]$p.Id))[[int]$arg2], ($Out -replace '\.png$', "_p$arg.png"), 400, 300) }
            elseif ($name -eq 'PREVIEWCLICK') { [void][W]::PostMessageW(@([W]::Previews([uint32]$p.Id))[[int]$arg], 0x6, [IntPtr]1, [IntPtr]::Zero); Start-Sleep -Milliseconds 400 }
            elseif ($name -eq 'PREVIEWCLOSE') { [void][W]::PostMessageW(@([W]::Previews([uint32]$p.Id))[[int]$arg], 0x112, [IntPtr]0xF060, [IntPtr]::Zero); Start-Sleep -Milliseconds 400 }
            elseif ($name -eq 'WINDOWS') { "windows$($arg): " + [W]::Windows([uint32]$p.Id) }
            elseif ($name -eq 'RCLICKPLUS' -or $name -eq 'CLICKPLUS') {
                # The bar ends where a point in the middle of the window stops being "caption";
                # the tabs and the "+" (as wide as the bar is high) end where "client" does.
                $cr1 = New-Object W+RECT; [void][W]::GetClientRect($h, [ref]$cr1)
                $barH = 4; while ($barH -lt 200 -and [W]::Hit($h, [int]($cr1.R / 2), $barH) -eq 2) { $barH++ }
                $plusEnd = 0; while ($plusEnd -lt $cr1.R -and [W]::Hit($h, $plusEnd, [int]($barH / 2)) -eq 1) { $plusEnd++ }
                "plus: bar=$barH end=$plusEnd"
                $rest = "{$($name -replace 'PLUS'):$($plusEnd - [int]($barH / 2)):$([int]($barH / 2))}" + $rest
            }
            elseif ($name -eq 'MENUITEM') { $rest = "{CLICK:$($plusEnd):$($barH + 1 + [int]$arg * $barH + [int]($barH / 2))}" + $rest }
            elseif ($name -eq 'STATE') { "state$($arg): " + [W]::State($h) }
            elseif ($name -eq 'NCMOVE') { [void][W]::PostMessageW($h, 0xA0, [IntPtr][int]$arg, [IntPtr]::Zero); Start-Sleep -Milliseconds 120 }
            elseif ($name -eq 'NCDOWN') { [void][W]::PostMessageW($h, 0xA1, [IntPtr][int]$arg, [IntPtr]::Zero); Start-Sleep -Milliseconds 120 }
            elseif ($name -eq 'NCUP') { [void][W]::PostMessageW($h, 0xA2, [IntPtr][int]$arg, [IntPtr]::Zero); Start-Sleep -Milliseconds 400 }
            elseif ($name -eq 'NCDBL') { [void][W]::PostMessageW($h, 0xA3, [IntPtr][int]$arg, [IntPtr][W]::ScreenLParam($h, [int]$arg2, [int]$arg3)); Start-Sleep -Milliseconds 600 }
            elseif ($name -eq 'ICON') { $hi = [W]::SendMessageW($h, 0x7F, [IntPtr]1, [IntPtr]::Zero); $hs = [W]::SendMessageW($h, 0x7F, [IntPtr]::Zero, [IntPtr]::Zero)
                "icon$($arg): big=$hi small=$hs"
                if ($hi -ne [IntPtr]::Zero) { $ic = [System.Drawing.Icon]::FromHandle($hi); $bm = $ic.ToBitmap(); $bm.Save(($Out -replace '\.png$', "_icon$arg.png")); $bm.Dispose() } }
            elseif ($name -eq 'CLOSE') { [void][W]::PostMessageW($h, 0x10, [IntPtr]::Zero, [IntPtr]::Zero); Start-Sleep -Milliseconds 800 }
            elseif ($name -eq 'ALTSHIFT') { "chord alt+shift+$arg " + [W]::Chord3($h, [uint32]$arg) }
            elseif ($name -eq 'CTRLSHIFT') { "chord ctrl+shift+$arg " + [W]::Chord2($h, [uint32]$arg) }
            elseif ($name -eq 'RESTORE') { [void][W]::ShowWindow($h, 9); Start-Sleep -Milliseconds 400 }
            elseif ($name -eq 'MAXIMIZE') { throw 'MAXIMIZE would activate the window: use CLIENT'; Start-Sleep -Milliseconds 400 }
            elseif ($name -eq 'CLIENT') { $wr = New-Object W+RECT; $cr0 = New-Object W+RECT; [void][W]::GetWindowRect($h, [ref]$wr); [void][W]::GetClientRect($h, [ref]$cr0); [void][W]::SetWindowPos($h, [IntPtr]::Zero, 0, 0, [int]$arg + ($wr.R - $wr.L - $cr0.R), [int]$arg2 + ($wr.B - $wr.T - $cr0.B), 0x16); Start-Sleep -Milliseconds 400 }
            elseif ($name -eq 'CTRL') { "chord ctrl+$arg " + [W]::Chord($h, 0x11, 0xA2, [uint32]$arg, $false) }
            elseif ($name -eq 'ALT') { "chord alt+$arg " + [W]::Chord($h, 0x12, 0xA4, [uint32]$arg, $true) }
            elseif ($name -eq 'SHIFT') { "chord shift+$arg " + [W]::Chord($h, 0x10, 0xA0, [uint32]$arg, $false) }
            elseif ($name -eq 'ZOOMIN') { [void][W]::PostMessageW($h, 0x20A, [IntPtr](((120 * [int]$arg) -shl 16) -bor 8), [IntPtr]::Zero); Start-Sleep -Milliseconds 300 }
            elseif ($name -eq 'ZOOMOUT') { [void][W]::PostMessageW($h, 0x20A, [IntPtr]([int64](((-120 * [int]$arg) -shl 16) -bor 8)), [IntPtr]::Zero); Start-Sleep -Milliseconds 300 }
            elseif ($name -eq 'MINIMIZE') { [void][W]::ShowWindow($h, 7); Start-Sleep -Milliseconds 200 }
            elseif ($name -eq 'COMESBACK') { "back${arg}: " + [W]::ComesBack($h) }
            elseif ($name -eq 'TABDOWN' -or $name -eq 'TABUP') { $by = if ($name -eq 'TABUP') { 120 } else { -120 }; [void][W]::PostMessageW($h, 0x20A, [IntPtr]([int64]((($by * [int]$arg) -shl 16) -bor 12)), [IntPtr]::Zero); Start-Sleep -Milliseconds 200 }
            elseif ($name -eq 'WHEELUP') { $wx = if ($arg2) { [int]$arg2 } else { 300 }; $wy = if ($arg3) { [int]$arg3 } else { 300 }; [void][W]::PostMessageW($h, 0x20A, [IntPtr]((120 * [int]$arg) -shl 16), [IntPtr][W]::ScreenLParam($h, $wx, $wy)); Start-Sleep -Milliseconds 50 }
            elseif ($name -eq 'WHEELDN') { $wx = if ($arg2) { [int]$arg2 } else { 300 }; $wy = if ($arg3) { [int]$arg3 } else { 300 }; [void][W]::PostMessageW($h, 0x20A, [IntPtr]([int64]((-120 * [int]$arg) -shl 16)), [IntPtr][W]::ScreenLParam($h, $wx, $wy)); Start-Sleep -Milliseconds 50 }
            elseif ($name -eq 'CLICK') { $lp = [IntPtr](([int]$arg2 -shl 16) -bor [int]$arg); [void][W]::PostMessageW($h, 0x200, [IntPtr]::Zero, $lp); Start-Sleep -Milliseconds 30; [void][W]::PostMessageW($h, 0x201, [IntPtr]1, $lp); Start-Sleep -Milliseconds 30; [void][W]::PostMessageW($h, 0x202, [IntPtr]::Zero, $lp); Start-Sleep -Milliseconds 30 }
            else { [W]::Key($h, [uint32]$named[$name], ($extended -contains $name)) }
        } else {
            $scan = [W]::VkKeyScanW($rest[0])
            if ($scan -eq -1 -or ($scan -band 0xFF00) -ne 0) {
                # no plain key for it in the current layout: send it as a character
                [void][W]::PostMessageW($h, 0x102, [IntPtr][int]$rest[0], [IntPtr]1); Start-Sleep -Milliseconds 12
            } else { [W]::Key($h, [uint32]($scan -band 0xFF), $false) }
            $rest = $rest.Substring(1)
        }
    }
    Start-Sleep -Milliseconds $EndWaitMs
    if ($gpuJob) { $g = @(Receive-Job $gpuJob -Wait); Remove-Job $gpuJob -Force
        if ($g.Count) { "gpu 3D engine use by this process: avg {0:N1}%  max {1:N1}%  ({2} one-second samples)" -f ($g | Measure-Object -Average).Average, ($g | Measure-Object -Maximum).Maximum, $g.Count } else { 'gpu: no samples' } }
    $p.Refresh()
    if ($p.HasExited) { "process exited with code $($p.ExitCode) before capture" }
    else {
        if (-not $Keep) { [W]::Capture($h, $Out) }
        $sb = New-Object System.Text.StringBuilder 512; [void][W]::GetWindowTextW($h, $sb, 512)
        $cr = New-Object W+RECT; [void][W]::GetClientRect($h, [ref]$cr)
        "title: $($sb.ToString())"
        "client: $($cr.R)x$($cr.B)"
        "working set MB: " + [math]::Round($p.WorkingSet64 / 1MB, 1) + "  private MB: " + [math]::Round($p.PrivateMemorySize64 / 1MB, 1)
        "cpu seconds so far: " + [math]::Round($p.TotalProcessorTime.TotalSeconds, 2)
    }
} finally {
    if ($UseClipboard) { try { if ($hadClip) { [System.Windows.Forms.Clipboard]::SetDataObject($savedClip, $true) } else { [System.Windows.Forms.Clipboard]::Clear() } } catch { "clipboard restore failed: $_" } }
    if (-not $Keep -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force }
    if ($Keep) { "left running: pid $($p.Id)" }
}
