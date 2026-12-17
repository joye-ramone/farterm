param([string]$A, [string]$B, [string]$Label = '')
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
public static class ImgDiff {
  public static string Run(string a, string b) {
    using (Bitmap x = new Bitmap(a)) using (Bitmap y = new Bitmap(b)) {
      if (x.Width != y.Width || x.Height != y.Height) return "sizes differ: " + x.Width + "x" + x.Height + " vs " + y.Width + "x" + y.Height;
      Rectangle r = new Rectangle(0, 0, x.Width, x.Height);
      BitmapData dx = x.LockBits(r, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
      BitmapData dy = y.LockBits(r, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
      int n = x.Width * x.Height; int[] px = new int[n], py = new int[n];
      Marshal.Copy(dx.Scan0, px, 0, n); Marshal.Copy(dy.Scan0, py, 0, n);
      x.UnlockBits(dx); y.UnlockBits(dy);
      long diff = 0; int l = int.MaxValue, t = int.MaxValue, rr = -1, bb = -1;
      for (int i = 0; i < n; i++) if ((px[i] & 0xFFFFFF) != (py[i] & 0xFFFFFF)) {
        diff++; int cx = i % x.Width, cy = i / x.Width;
        if (cx < l) l = cx; if (cx > rr) rr = cx; if (cy < t) t = cy; if (cy > bb) bb = cy;
      }
      return diff == 0 ? "identical (" + x.Width + "x" + x.Height + ")" : diff + " pixels differ, inside x " + l + ".." + rr + ", y " + t + ".." + bb + " of " + x.Width + "x" + x.Height;
    }
  }
}
'@
"$Label $([ImgDiff]::Run($A, $B))"
