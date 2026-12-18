# What a program like Far's PictureView does: asks for the console's window and
# puts a child window of its own on it - here an orange one over the lower
# right quarter, for -Ms milliseconds. Run inside the terminal by run.ps1.
param([int]$Ms = 4000)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class CC {
  public delegate IntPtr WndProc(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("kernel32.dll")] public static extern IntPtr GetConsoleWindow();
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] public struct WNDCLASS { public uint style; public WndProc proc; public int a, b; public IntPtr inst, icon, cursor, brush; public string menu, name; }
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern ushort RegisterClassW(ref WNDCLASS c);
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern IntPtr CreateWindowExW(uint ex, string cls, string name, uint style, int x, int y, int w, int h, IntPtr parent, IntPtr menu, IntPtr inst, IntPtr p);
  [DllImport("user32.dll")] public static extern IntPtr DefWindowProcW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool DestroyWindow(IntPtr h);
  [DllImport("gdi32.dll")] public static extern IntPtr CreateSolidBrush(uint c);
  [StructLayout(LayoutKind.Sequential)] public struct MSG { public IntPtr h; public uint m; public IntPtr w, l; public uint t; public int x, y; }
  [DllImport("user32.dll")] public static extern bool PeekMessageW(out MSG m, IntPtr h, uint a, uint b, uint r);
  [DllImport("user32.dll")] public static extern IntPtr DispatchMessageW(ref MSG m);
  static WndProc keep = (h, m, w, l) => DefWindowProcW(h, m, w, l);
  public static string Run(int ms) {
    IntPtr con = GetConsoleWindow(); RECT r; GetClientRect(con, out r);
    string d = "CONWIN visible=" + IsWindowVisible(con) + " client=" + r.R + "x" + r.B;
    var c = new WNDCLASS(); c.proc = keep; c.name = "ConChild"; c.brush = CreateSolidBrush(0x000080FF);
    RegisterClassW(ref c);
    IntPtr h = CreateWindowExW(0, c.name, "", 0x50000000, r.R / 2, r.B / 2, r.R - r.R / 2, r.B - r.B / 2, con, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
    if (h == IntPtr.Zero) return d + " no child, error " + Marshal.GetLastWin32Error();
    var end = DateTime.Now.AddMilliseconds(ms); MSG m;
    while (DateTime.Now < end) { while (PeekMessageW(out m, IntPtr.Zero, 0, 0, 1)) DispatchMessageW(ref m); System.Threading.Thread.Sleep(10); }
    DestroyWindow(h); return d + " child-shown";
  }
}
"@
[CC]::Run($Ms)
