# Checks the pause / frame-advance / resume hotkeys on a running playback.
# Brings the game window to the front and sends each key only while it is the foreground window.
param([string]$Script = 'tas\wait300.fdnytas')
Add-Type @'
using System; using System.Text; using System.Runtime.InteropServices;
public class HK {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll", CharSet=CharSet.Auto)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  public static string Title(IntPtr h) { var s = new StringBuilder(256); GetWindowText(h, s, 256); return s.ToString(); }
}
'@
$game = 'D:\Games\FDNY'
Get-Process FDNYFirefighter -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep 1
$env:FDNYTAS_MODE = 'play'; $env:FDNYTAS_FILE = $Script; $env:FDNYTAS_EXIT = '0'
$p = Start-Process "$game\FDNYFirefighter.exe" -WorkingDirectory $game -PassThru
Remove-Item Env:FDNYTAS_MODE, Env:FDNYTAS_FILE, Env:FDNYTAS_EXIT
$h = [IntPtr]::Zero
for ($i = 0; $i -lt 60 -and $h -eq [IntPtr]::Zero; $i++) { Start-Sleep 1; $p.Refresh(); $h = $p.MainWindowHandle; if ((-not [HK]::Title($h).Contains('frame'))) { $h = [IntPtr]::Zero } }
function Send-Key([byte]$vk, [int]$holdMs = 60) {
    [void][HK]::SetForegroundWindow($h); Start-Sleep -Milliseconds 300
    if ([HK]::GetForegroundWindow() -ne $h) { "game is not in front; key $vk not sent"; return }
    [HK]::keybd_event($vk, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds $holdMs
    [HK]::keybd_event($vk, 0, 2, [UIntPtr]::Zero); Start-Sleep -Milliseconds 400
}
function Frame { if ([HK]::Title($h) -match 'frame (\d+)') { [int]$Matches[1] } else { -1 } }
"start:            $([HK]::Title($h))"
Send-Key 0x74; $a = Frame; Start-Sleep 1; $b = Frame
"F5 pause:         frame $a -> $b after 1 s  ($([HK]::Title($h)))"
Send-Key 0x75; $c = Frame
"F6 advance:       frame $b -> $c"
Send-Key 0x75; $d = Frame
"F6 advance:       frame $c -> $d"
Send-Key 0x76; Start-Sleep 1; $e = Frame
"F7 resume:        frame $d -> $e after 1 s"
$t0 = Frame; Send-Key 0x77 1500; $t1 = Frame
"F8 fast-forward:  $($t1 - $t0) frames in ~1.5 s held (real time would be ~105)"
Stop-Process -Id $p.Id -Force
