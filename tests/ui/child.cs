// Programs for the window tests, made into child.exe by run.ps1.
//   child stubborn      does not end when its console is closed, until Windows ends it
//   child block <file>  asks for pasted text as one block and writes what it gets to the file, until a "Q"
using System; using System.IO; using System.Runtime.InteropServices; using System.Text; using System.Threading;
public static class Child {
  delegate bool Handler(int why);
  static Handler stay;
  [DllImport("kernel32.dll")] static extern bool SetConsoleCtrlHandler(Handler h, bool add);
  [DllImport("kernel32.dll")] static extern IntPtr GetStdHandle(int n);
  [DllImport("kernel32.dll")] static extern bool GetConsoleMode(IntPtr h, out uint mode);
  [DllImport("kernel32.dll")] static extern bool SetConsoleMode(IntPtr h, uint mode);
  [DllImport("kernel32.dll")] static extern bool ReadFile(IntPtr h, byte[] buf, int len, out int read, IntPtr o);
  [DllImport("kernel32.dll")] static extern bool WriteFile(IntPtr h, byte[] buf, int len, out int written, IntPtr o);
  static void Say(string s) { int n; byte[] b = Encoding.ASCII.GetBytes(s); WriteFile(GetStdHandle(-11), b, b.Length, out n, IntPtr.Zero); }
  public static void Main(string[] args) {
    uint mode; IntPtr input = GetStdHandle(-10), output = GetStdHandle(-11);
    GetConsoleMode(output, out mode); SetConsoleMode(output, mode | 4);
    if (args[0] == "stubborn") {
      stay = delegate(int why) { Thread.Sleep(20000); return true; };
      SetConsoleCtrlHandler(stay, true);
      Say("\u001b]0;STUBBORN\u0007");
      Thread.Sleep(60000);
      return;
    }
    SetConsoleMode(input, 0x200); // the keys as the bytes a terminal sends
    Say("\u001b[?2004h\u001b]0;BLOCK\u0007");
    var got = new StringBuilder(); var buf = new byte[4096]; int read;
    while (ReadFile(input, buf, buf.Length, out read, IntPtr.Zero) && read > 0) {
      got.Append(Encoding.UTF8.GetString(buf, 0, read));
      if (got.ToString().ToUpperInvariant().EndsWith("Q")) break;
    }
    File.WriteAllText(args[1], got.ToString().Replace("\u001b", "<ESC>").Replace("\r", "<CR>").Replace("\n", "<LF>"));
  }
}
