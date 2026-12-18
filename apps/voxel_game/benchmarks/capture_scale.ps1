# Captures the fixed-seed/fixed-camera scale benchmark and process memory.
# Run from any directory with Windows PowerShell 5.1 or later; no build is
# started here. Each distance/run has independent logs and a bounded timeout.
[CmdletBinding()]
param(
  [string]$Executable = "build\release\bin\voxel_game.exe",
  [ValidateRange(16, 512)]
  [int[]]$Distances = @(128, 256, 512),
  [ValidateRange(1, 20)]
  [int]$Runs = 1,
  [ValidateRange(0, 1000)]
  [int]$RunOffset = 0,
  [ValidateRange(4, 86400)]
  [int]$Seconds = 23,
  [ValidateRange(320, 7680)]
  [int]$Width = 1920,
  [ValidateRange(240, 4320)]
  [int]$Height = 1080,
  [string]$OutputDirectory = "build\release\voxel-scale",
  [ValidateSet("auto", "off")]
  [string]$Occlusion = "auto",
  [ValidateSet("terrain", "sealed")]
  [string]$Scene = "terrain",
  [ValidateRange(30, 86400)]
  [int]$TimeoutSeconds = 600
)

$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
$exePath = (Resolve-Path (Join-Path $repoRoot $Executable)).Path
$outRoot = Join-Path $repoRoot $OutputDirectory
New-Item -ItemType Directory -Force -Path $outRoot | Out-Null

$names = @(
  "WS_VOXEL_BENCH", "WS_VOXEL_BENCH_MODE", "WS_VOXEL_BENCH_VSYNC",
  "WS_VOXEL_BENCH_DISTANCE", "WS_VOXEL_BENCH_SHADOW_MODE",
  "WS_VOXEL_BENCH_WIDTH", "WS_VOXEL_BENCH_HEIGHT",
  "WS_VOXEL_OCCLUSION", "WS_VOXEL_BENCH_SCENE",
  "WS_VOXEL_TERRAIN_PNG", "WS_VOXEL_TERRAIN_META", "WS_VOXEL_TERRAIN_VOXELS"
)
$oldEnvironment = @{}
foreach ($name in $names) {
  $oldEnvironment[$name] = [Environment]::GetEnvironmentVariable($name)
}

try {
  $env:WS_VOXEL_BENCH = [string]$Seconds
  $env:WS_VOXEL_BENCH_MODE = "scale"
  $env:WS_VOXEL_BENCH_VSYNC = "off"
  $env:WS_VOXEL_BENCH_SHADOW_MODE = "off"
  $env:WS_VOXEL_BENCH_WIDTH = [string]$Width
  $env:WS_VOXEL_BENCH_HEIGHT = [string]$Height
  $env:WS_VOXEL_OCCLUSION = $Occlusion
  $env:WS_VOXEL_BENCH_SCENE = $Scene
  foreach ($name in @("WS_VOXEL_TERRAIN_PNG", "WS_VOXEL_TERRAIN_META",
                      "WS_VOXEL_TERRAIN_VOXELS")) {
    Remove-Item -Path "Env:$name" -ErrorAction SilentlyContinue
  }

  foreach ($distance in $Distances) {
    $env:WS_VOXEL_BENCH_DISTANCE = [string]$distance
    for ($run = 0; $run -lt $Runs; ++$run) {
      $runNumber = $run + $RunOffset
      $out = Join-Path $outRoot ("distance-{0}\run-{1}" -f $distance, $runNumber)
      New-Item -ItemType Directory -Force -Path $out | Out-Null
      $stdout = Join-Path $out "scale.log"
      $stderr = Join-Path $out "scale.stderr.log"
      $memory = Join-Path $out "memory.csv"
      $process = $null
      $writer = $null
      try {
        Write-Host "voxel scale: distance=$distance run $runNumber"
        $process = Start-Process -FilePath $exePath -WorkingDirectory $repoRoot `
          -RedirectStandardOutput $stdout -RedirectStandardError $stderr -PassThru
        $writer = New-Object System.IO.StreamWriter($memory, $false,
                                                     [Text.Encoding]::UTF8)
        $writer.WriteLine("elapsed_s,working_set_bytes,private_bytes")
        $clock = [Diagnostics.Stopwatch]::StartNew()
        while (-not $process.HasExited) {
          $process.Refresh()
          if (-not $process.HasExited) {
            $elapsed = $clock.Elapsed.TotalSeconds.ToString(
              "F3", [CultureInfo]::InvariantCulture)
            $writer.WriteLine("{0},{1},{2}" -f @(
                              $elapsed, $process.WorkingSet64,
                              $process.PrivateMemorySize64))
            $writer.Flush()
          }
          if ($clock.Elapsed.TotalSeconds -gt $TimeoutSeconds) {
            $process.Kill()
            $process.WaitForExit()
            throw "voxel_game distance $distance run ${runNumber} exceeded the $TimeoutSeconds second capture timeout"
          }
          Start-Sleep -Milliseconds 250
        }
        $process.WaitForExit()
        $exitCode = $process.ExitCode
        if ($null -ne $exitCode -and $exitCode -ne 0) {
          throw "voxel_game distance $distance run ${runNumber} exited with code $exitCode; see $stderr"
        }
        if ($null -eq $exitCode) {
          Write-Warning "voxel_game distance $distance run ${runNumber} returned no process exit code; validating the complete benchmark output instead"
        }
        if (-not (Select-String -Path $stdout -Pattern "^bench:percentiles,scale," -Quiet) -or
            -not (Select-String -Path $stdout -Pattern "^bench: done " -Quiet)) {
          throw "voxel_game distance $distance run ${runNumber} produced no complete scale result; see $stdout"
        }
        Write-Host "voxel scale complete: $out"
      } finally {
        if ($null -ne $writer) { $writer.Dispose() }
        if ($null -ne $process) { $process.Dispose() }
      }
    }
  }
} finally {
  foreach ($name in $names) {
    [Environment]::SetEnvironmentVariable($name, $oldEnvironment[$name])
  }
}
