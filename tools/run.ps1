# Plays (or records) a script in a fresh game process and waits for it to finish.
# Usage: tools\run.ps1 -Script tas\test.fdnytas [-Copy out.log] [-Timeout 600] [-NoExit]
#        tools\run.ps1 -Script tas\rec.fdnytas -Record -Sim tas\human.sim
# With -NoExit the game stays open (e.g. a script ending in `pause`); the script returns after -Timeout.
# -Fast plays in fast-forward (no real-time pacing). -Record records to -Script; -Sim feeds simulated keyboard/mouse input (src/siminput.cpp) and ends the
# recording at the file's `end` event.
param([Parameter(Mandatory)][string]$Script, [string]$Copy, [int]$Timeout = 600, [switch]$NoExit,
      [switch]$Record, [string]$Sim, [switch]$Fast)
$game = 'D:\Games\FDNY'
if (-not $Record -and -not (Test-Path (Join-Path $game $Script))) { throw "No such script: $game\$Script" }
Get-Process FDNYFirefighter -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep 1
$env:FDNYTAS_MODE = $(if ($Record) { 'record' } else { 'play' }); $env:FDNYTAS_FILE = $Script
$env:FDNYTAS_EXIT = $(if ($NoExit) { '0' } else { '1' })
if ($Sim) { $env:FDNYTAS_SIMINPUT = $Sim }
if ($Fast) { $env:FDNYTAS_FASTFORWARD = '1' }
$p = Start-Process -FilePath "$game\FDNYFirefighter.exe" -WorkingDirectory $game -PassThru
Remove-Item Env:FDNYTAS_MODE, Env:FDNYTAS_FILE, Env:FDNYTAS_EXIT, Env:FDNYTAS_SIMINPUT, Env:FDNYTAS_FASTFORWARD -ErrorAction SilentlyContinue
if (-not $p.WaitForExit($Timeout * 1000)) {
    if (-not $NoExit) { Stop-Process -Id $p.Id -Force; "TIMEOUT" }
}
Get-Content "$game\fdnytas.log" | Select-String 'Loaded|Playback|Recording|Session|siminput|error|Warning|Could not|Status' | ForEach-Object { $_.Line }
$log = Get-ChildItem "$game\tas\*.log" | Sort-Object LastWriteTime -Descending | Select-Object -First 1
if ($log) {
    $lines = @(Get-Content $log.FullName)
    if ($lines.Count) { "statelog $($log.Name): $($lines.Count - 1) frames, last: $($lines[-1])" }
    if ($Copy) { Copy-Item $log.FullName $Copy -Force }
}
