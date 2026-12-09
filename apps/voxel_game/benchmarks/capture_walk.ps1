# Captures a production walk and process memory without adding platform SDK
# dependencies to the app. The default two-minute regression run is shorter
# than the production plan's separate ten-minute acceptance gate. Run from any
# directory with Windows PowerShell 5.1 or later; no build is started here.
[CmdletBinding()]
param(
  [string]$Executable = "build\release\bin\voxel_game.exe",
  [ValidateRange(1, 86400)]
  [int]$Seconds = 120,
  [string]$OutputDirectory = "benchmark-results\walk",
  [ValidateRange(30, 86400)]
  [int]$TimeoutSeconds = 300
)

$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
$exePath = (Resolve-Path (Join-Path $repoRoot $Executable)).Path
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$outRoot = Join-Path $repoRoot $OutputDirectory
$out = Join-Path $outRoot $stamp
New-Item -ItemType Directory -Force -Path $out | Out-Null
$stdout = Join-Path $out "walk.log"
$stderr = Join-Path $out "walk.stderr.log"
$memory = Join-Path $out "memory.csv"

$names = @(
  "WS_VOXEL_BENCH", "WS_VOXEL_BENCH_MODE", "WS_VOXEL_BENCH_VSYNC",
  "WS_VOXEL_BENCH_WIDTH", "WS_VOXEL_BENCH_HEIGHT",
  "WS_VOXEL_TERRAIN_PNG", "WS_VOXEL_TERRAIN_META", "WS_VOXEL_TERRAIN_VOXELS"
)
$oldEnvironment = @{}
foreach ($name in $names) {
  $oldEnvironment[$name] = [Environment]::GetEnvironmentVariable($name)
}

$process = $null
$writer = $null
try {
  $env:WS_VOXEL_BENCH = [string]$Seconds
  $env:WS_VOXEL_BENCH_MODE = "walk"
  $env:WS_VOXEL_BENCH_VSYNC = "off"
  $env:WS_VOXEL_BENCH_WIDTH = "1920"
  $env:WS_VOXEL_BENCH_HEIGHT = "1080"
  foreach ($name in @("WS_VOXEL_TERRAIN_PNG", "WS_VOXEL_TERRAIN_META",
                      "WS_VOXEL_TERRAIN_VOXELS")) {
    Remove-Item -Path "Env:$name" -ErrorAction SilentlyContinue
  }

  $process = Start-Process -FilePath $exePath -WorkingDirectory $repoRoot `
    -RedirectStandardOutput $stdout -RedirectStandardError $stderr -PassThru
  Write-Host "voxel_game PID: $($process.Id)"
  $writer = New-Object System.IO.StreamWriter($memory, $false,
                                               [Text.Encoding]::UTF8)
  $writer.WriteLine("elapsed_s,working_set_bytes,private_bytes")
  $clock = [Diagnostics.Stopwatch]::StartNew()
  while (-not $process.HasExited) {
    $process.Refresh()
    if (-not $process.HasExited) {
      $writer.WriteLine(("{0:F3},{1},{2}" -f $clock.Elapsed.TotalSeconds, $process.WorkingSet64, $process.PrivateMemorySize64))
      $writer.Flush()
    }
    if ($clock.Elapsed.TotalSeconds -gt $TimeoutSeconds) {
      $process.Kill()
      $process.WaitForExit()
      throw "voxel_game walk exceeded the $TimeoutSeconds second capture timeout"
    }
    Start-Sleep -Milliseconds 1000
  }
  $process.WaitForExit()
  $exitCode = $process.ExitCode
  if ($null -eq $exitCode) {
    Write-Host "voxel_game exit code: unavailable"
  } else {
    Write-Host "voxel_game exit code: $exitCode"
  }
  if ($null -ne $exitCode -and $exitCode -ne 0) {
    throw "voxel_game exited with code $exitCode; see $stderr"
  }
  if (-not (Select-String -Path $stdout -Pattern "^walk:summary," -Quiet)) {
    throw "voxel_game produced no walk:summary line; see $stdout"
  }
  Write-Host "Walk capture complete: $out"
  Write-Host "Frame/queue log: $stdout"
  Write-Host "Process memory: $memory"
} finally {
  if ($null -ne $writer) { $writer.Dispose() }
  foreach ($name in $names) {
    [Environment]::SetEnvironmentVariable($name, $oldEnvironment[$name])
  }
}
