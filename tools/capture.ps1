# Captures the FDNY window to a PNG (screen copy of the window's client area).
# Usage: tools\capture.ps1 -Out shot.png [-Launch] [-Wait 15]
param([string]$Out = "$env:TEMP\fdny.png", [switch]$Launch, [int]$Wait = 15)
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public class FdnyWin {
  [StructLayout(LayoutKind.Sequential)] public struct R { public int l,t,r,b; }
  [StructLayout(LayoutKind.Sequential)] public struct P { public int x,y; }
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref P p);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
}
'@
if ($Launch) {
  Start-Process -FilePath D:\Games\FDNY\FDNYFirefighter.exe -WorkingDirectory D:\Games\FDNY | Out-Null
  Start-Sleep $Wait
}
$p = Get-Process FDNYFirefighter -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $p) { "not running"; exit 1 }
$h = $p.MainWindowHandle
$r = New-Object FdnyWin+R; [FdnyWin]::GetClientRect($h, [ref]$r) | Out-Null
$pt = New-Object FdnyWin+P; [FdnyWin]::ClientToScreen($h, [ref]$pt) | Out-Null
$w = $r.r - $r.l; $hh = $r.b - $r.t
$bmp = New-Object System.Drawing.Bitmap $w, $hh
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($pt.x, $pt.y, 0, 0, $bmp.Size)
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
"pid $($p.Id) title='$($p.MainWindowTitle)' client=${w}x${hh} at $($pt.x),$($pt.y) -> $Out"
