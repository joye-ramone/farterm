param([string]$OutDir)
$ErrorActionPreference = 'Stop'

$childSrc = @'
using System; using System.Runtime.InteropServices; using System.Diagnostics;
public static class Child {
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern IntPtr CreateFileW(string n, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr t);
  [DllImport("kernel32.dll")] static extern bool GetConsoleMode(IntPtr h, out uint m);
  [DllImport("kernel32.dll")] static extern bool SetConsoleMode(IntPtr h, uint m);
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode)] static extern bool WriteConsoleW(IntPtr h, string s, int n, out int w, IntPtr r);
  [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr h, uint ms);
  [StructLayout(LayoutKind.Explicit, Size=20)] struct INPUT_RECORD {
    [FieldOffset(0)] public ushort EventType;
    [FieldOffset(4)] public int bKeyDown; [FieldOffset(8)] public ushort wRepeat; [FieldOffset(10)] public ushort wVk; [FieldOffset(12)] public ushort wSc; [FieldOffset(14)] public ushort uChar; [FieldOffset(16)] public uint dwCtrl;
    [FieldOffset(4)] public short mX; [FieldOffset(6)] public short mY; [FieldOffset(8)] public uint mButtons; [FieldOffset(12)] public uint mCtrl; [FieldOffset(16)] public uint mFlags;
  }
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode)] static extern bool ReadConsoleInputW(IntPtr h, [Out] INPUT_RECORD[] buf, int len, out int read);
  static IntPtr o;
  static void W(string s){ int w; WriteConsoleW(o, s, s.Length, out w, IntPtr.Zero); }
  public static void Main(){
    o = CreateFileW("CONOUT$", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
    IntPtr i = CreateFileW("CONIN$", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
    uint om, im; GetConsoleMode(o, out om); GetConsoleMode(i, out im);
    SetConsoleMode(o, om | 4 | 1);
    SetConsoleMode(i, 0x0008 | 0x0010 | 0x0080);
    W("START outmode=" + om + " inmode=" + im + "\r\n");
    W("A\u001b]9999;img;1;2;30;10;C:\\tmp\\x.png\u001b\\B\r\n");
    W("C\u001b]9999;clear\u0007D\r\n");
    W("E\u001b_Gapc-test\u001b\\F\r\n");
    W("G\u001bPq\"1;1;2;2#0;2;100;0;0#0~~\u001b\\H\r\n");              // sixel (DCS)
    W("I\u001b_Gf=24,s=1,v=1,a=T;AAAA\u001b\\J\r\n");                  // kitty graphics (APC)
    W("K\u001b]1337;File=inline=1:AAAA\u0007L\r\n");                   // iTerm inline image (OSC)
    W("READY\r\n");
    Stopwatch sw = Stopwatch.StartNew();
    INPUT_RECORD[] buf = new INPUT_RECORD[16];
    while (sw.ElapsedMilliseconds < 2500) {
      if (WaitForSingleObject(i, 200) != 0) continue;
      int n; ReadConsoleInputW(i, buf, 16, out n);
      for (int k = 0; k < n; k++) {
        if (buf[k].EventType == 1) W("KEY vk=" + buf[k].wVk + " sc=" + buf[k].wSc + " uc=" + buf[k].uChar + " kd=" + buf[k].bKeyDown + " cs=" + buf[k].dwCtrl + "\r\n");
        else if (buf[k].EventType == 2) W("MOUSE x=" + buf[k].mX + " y=" + buf[k].mY + " btn=" + buf[k].mButtons + " flags=" + buf[k].mFlags + "\r\n");
        else W("EVT type=" + buf[k].EventType + "\r\n");
      }
    }
    W("DONE\r\n");
  }
}
'@

$hostSrc = @'
using System; using System.IO; using System.Runtime.InteropServices; using System.Text; using System.Threading; using System.Diagnostics; using Microsoft.Win32.SafeHandles;
public static class Pty {
  [StructLayout(LayoutKind.Sequential)] struct COORD { public short X, Y; }
  [StructLayout(LayoutKind.Sequential)] struct STARTUPINFO { public int cb; public IntPtr lpReserved, lpDesktop, lpTitle; public int dwX,dwY,dwXSize,dwYSize,dwXCountChars,dwYCountChars,dwFillAttribute,dwFlags; public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError; }
  [StructLayout(LayoutKind.Sequential)] struct STARTUPINFOEX { public STARTUPINFO StartupInfo; public IntPtr lpAttributeList; }
  [StructLayout(LayoutKind.Sequential)] struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }
  [DllImport("kernel32.dll", SetLastError=true)] static extern bool CreatePipe(out IntPtr r, out IntPtr w, IntPtr sa, int size);
  [DllImport("kernel32.dll", SetLastError=true)] static extern int CreatePseudoConsole(COORD size, IntPtr hIn, IntPtr hOut, uint flags, out IntPtr hpc);
  [DllImport("kernel32.dll")] static extern void ClosePseudoConsole(IntPtr hpc);
  [DllImport("kernel32.dll", SetLastError=true)] static extern bool InitializeProcThreadAttributeList(IntPtr l, int count, int flags, ref IntPtr size);
  [DllImport("kernel32.dll", SetLastError=true)] static extern bool UpdateProcThreadAttribute(IntPtr l, uint flags, IntPtr attr, IntPtr value, IntPtr cbSize, IntPtr prev, IntPtr ret);
  [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateProcessW(string app, StringBuilder cmd, IntPtr pa, IntPtr ta, bool inherit, uint flags, IntPtr env, string cwd, ref STARTUPINFOEX si, out PROCESS_INFORMATION pi);
  [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
  [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr h, uint ms);

  static string Esc(byte[] b, int n) {
    StringBuilder sb = new StringBuilder();
    string s = Encoding.UTF8.GetString(b, 0, n);
    foreach (char ch in s) {
      if (ch == 27) sb.Append("\\e"); else if (ch == 7) sb.Append("\\a"); else if (ch == 13) sb.Append("\\r"); else if (ch == 10) sb.Append("\\n");
      else if (ch < 32) sb.Append("\\x" + ((int)ch).ToString("x2")); else sb.Append(ch);
    }
    return sb.ToString();
  }

  public static string Run(string cmdline, bool answer) {
    IntPtr inR, inW, outR, outW;
    CreatePipe(out inR, out inW, IntPtr.Zero, 0); CreatePipe(out outR, out outW, IntPtr.Zero, 0);
    COORD c; c.X = 80; c.Y = 25; IntPtr hpc;
    int hr = CreatePseudoConsole(c, inR, outW, 0, out hpc);
    if (hr != 0) return "CreatePseudoConsole failed hr=" + hr;
    CloseHandle(inR); CloseHandle(outW);
    IntPtr size = IntPtr.Zero; InitializeProcThreadAttributeList(IntPtr.Zero, 1, 0, ref size);
    IntPtr list = Marshal.AllocHGlobal(size); InitializeProcThreadAttributeList(list, 1, 0, ref size);
    UpdateProcThreadAttribute(list, 0, (IntPtr)0x00020016, hpc, (IntPtr)IntPtr.Size, IntPtr.Zero, IntPtr.Zero);
    STARTUPINFOEX si = new STARTUPINFOEX(); si.StartupInfo.cb = Marshal.SizeOf(typeof(STARTUPINFOEX)); si.lpAttributeList = list;
    PROCESS_INFORMATION pi;
    StringBuilder log = new StringBuilder();
    StringBuilder raw = new StringBuilder();
    FileStream fin = new FileStream(new SafeFileHandle(inW, true), FileAccess.Write, 1);
    Stopwatch sw = Stopwatch.StartNew();
    if (!CreateProcessW(null, new StringBuilder(cmdline), IntPtr.Zero, IntPtr.Zero, false, 0x00080000, IntPtr.Zero, null, ref si, out pi))
      return "CreateProcess failed " + Marshal.GetLastWin32Error();
    Thread t = new Thread(delegate() {
      try {
        FileStream fout = new FileStream(new SafeFileHandle(outR, true), FileAccess.Read, 1);
        byte[] buf = new byte[4096];
        while (true) {
          int n = fout.Read(buf, 0, buf.Length); if (n <= 0) break;
          string chunk = Encoding.UTF8.GetString(buf, 0, n);
          lock (log) { log.Append("[" + sw.ElapsedMilliseconds + "ms] " + Esc(buf, n) + "\n"); raw.Append(chunk); }
          if (answer) {
            if (chunk.Contains("\u001b[c")) { byte[] r = Encoding.ASCII.GetBytes("\u001b[?61c"); fin.Write(r, 0, r.Length); fin.Flush(); lock (log) log.Append("[" + sw.ElapsedMilliseconds + "ms] >> answered DA1\n"); }
            if (chunk.Contains("\u001b[6n")) { byte[] r = Encoding.ASCII.GetBytes("\u001b[1;1R"); fin.Write(r, 0, r.Length); fin.Flush(); lock (log) log.Append("[" + sw.ElapsedMilliseconds + "ms] >> answered CPR\n"); }
          }
        }
      } catch (Exception e) { lock (log) log.Append("reader ended: " + e.GetType().Name + "\n"); }
    });
    t.IsBackground = true; t.Start();
    for (int k = 0; k < 100; k++) { Thread.Sleep(100); lock (log) { if (raw.ToString().Contains("READY")) break; } }
    lock (log) log.Append("[" + sw.ElapsedMilliseconds + "ms] >> sending win32-input Ctrl+Shift+F7 down/up, then SGR mouse click\n");
    byte[] keys = Encoding.ASCII.GetBytes("\u001b[118;65;0;1;24;1_\u001b[118;65;0;0;24;1_");
    fin.Write(keys, 0, keys.Length); fin.Flush();
    Thread.Sleep(300);
    byte[] mouse = Encoding.ASCII.GetBytes("\u001b[<0;10;5M\u001b[<0;10;5m");
    fin.Write(mouse, 0, mouse.Length); fin.Flush();
    WaitForSingleObject(pi.hProcess, 8000);
    Thread.Sleep(300);
    ClosePseudoConsole(hpc);
    t.Join(2000);
    lock (log) return log.ToString();
  }
}
'@

$childExe = Join-Path $OutDir 'ptychild.exe'
if (Test-Path $childExe) { Remove-Item $childExe -Force }
Add-Type -TypeDefinition $childSrc -OutputAssembly $childExe -OutputType ConsoleApplication
Add-Type -TypeDefinition $hostSrc

"=== run 1: terminal answers DA1/CPR ==="
[Pty]::Run("`"$childExe`"", $true)
"=== run 2: terminal answers nothing ==="
[Pty]::Run("`"$childExe`"", $false)
