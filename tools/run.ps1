# Plays a script in a fresh game process and waits for it to finish.
# Usage: tools\run.ps1 -Script tas\test.fdnytas [-Copy out.log] [-Timeout 600] [-NoExit]
# With -NoExit the game stays open (e.g. a script ending in `pause`); the script returns after -Timeout.
param([Parameter(Mandatory)][string]$Script, [string]$Copy, [int]$Timeout = 600, [switch]$NoExit)
$game = 'D:\Games\FDNY'
Get-Process FDNYFirefighter -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep 1
$env:FDNYTAS_MODE = 'play'; $env:FDNYTAS_FILE = $Script; $env:FDNYTAS_EXIT = $(if ($NoExit) { '0' } else { '1' })
$p = Start-Process -FilePath "$game\FDNYFirefighter.exe" -WorkingDirectory $game -PassThru
Remove-Item Env:FDNYTAS_MODE, Env:FDNYTAS_FILE, Env:FDNYTAS_EXIT
if (-not $p.WaitForExit($Timeout * 1000)) {
    if (-not $NoExit) { Stop-Process -Id $p.Id -Force; "TIMEOUT" }
}
Get-Content "$game\fdnytas.log" | Select-String 'Loaded|Playback|Session|error|Warning|Could not|Status' | ForEach-Object { $_.Line }
$name = [IO.Path]::GetFileNameWithoutExtension($Script)
$log = Get-ChildItem "$game\tas\*.log" | Sort-Object LastWriteTime -Descending | Select-Object -First 1
if ($log) {
    $lines = Get-Content $log.FullName
    "statelog $($log.Name): $($lines.Count - 1) frames, last: $($lines[-1])"
    if ($Copy) { Copy-Item $log.FullName $Copy -Force }
}
