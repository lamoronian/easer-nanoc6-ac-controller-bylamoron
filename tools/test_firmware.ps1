# Build and run the firmware PC tests (clang++, C++17). Run from anywhere; tests run with the repo root as cwd.
# Builds core/src {model,codec,rules,wave}.cpp + firmware/ir_ac/src/app/*.cpp, runs firmware/ir_ac/test/test_*.cpp.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$clang = 'C:/Program Files/LLVM/bin/clang++.exe'
if (-not (Test-Path $clang)) { Write-Error "clang++ not found: $clang"; exit 1 }

$ajson = Join-Path $root 'core/third_party/ArduinoJson'
$buildDir = Join-Path $root 'build'
New-Item -ItemType Directory -Force $buildDir | Out-Null

$flags = @('-std=c++17', '-Wall', '-Wextra', '-g0', '-D_CRT_SECURE_NO_WARNINGS',
  '-isystem', "$ajson/src", "-I$root/core/src", "-I$root/core/include", "-I$root/core/test", "-I$root/firmware/ir_ac/src")

function Invoke-Compile($jobs) {
  # jobs: list of @{src; obj}. Compiled up to 8 at a time. Returns $true on success.
  $ok = $true
  $running = @()
  $queue = [System.Collections.Queue]::new($jobs)
  while ($queue.Count -gt 0 -or $running.Count -gt 0) {
    while ($queue.Count -gt 0 -and $running.Count -lt 8) {
      $j = $queue.Dequeue()
      $cargs = $flags + @('-c', $j.src, '-o', $j.obj)
      $p = Start-Process -FilePath $clang -ArgumentList $cargs -NoNewWindow -PassThru
      $null = $p.Handle; $running += [pscustomobject]@{ proc = $p; src = $j.src }
    }
    Start-Sleep -Milliseconds 50
    $still = @()
    foreach ($r in $running) {
      if ($r.proc.HasExited) {
        if ($r.proc.ExitCode -ne 0) { Write-Host "BUILD FAILED: $($r.src)"; $ok = $false }
      } else { $still += $r }
    }
    $running = $still
  }
  return $ok
}

# 1. Convert the Daikin model definition to the JSON the smoke test loads (UTF-8 without BOM).
$modelYaml = Join-Path $root 'models/daikin/arc469a19/model.yaml'
$modelJson = Join-Path $buildDir 'arc469a19.json'
$convErr = Join-Path $buildDir 'arc469a19.convert.err'
# Start-Process redirection keeps the raw UTF-8 bytes (PowerShell's own pipeline would re-encode them).
$conv = Start-Process -FilePath 'cargo' -ArgumentList @('run', '--quiet', '--manifest-path', (Join-Path $root 'tools/irdef/Cargo.toml'), '--', 'convert', $modelYaml) `
  -NoNewWindow -Wait -PassThru -RedirectStandardOutput $modelJson -RedirectStandardError $convErr
if ($conv.ExitCode -ne 0) {
  Write-Host 'CONVERT FAILED: irdef convert models/daikin/arc469a19/model.yaml'
  Get-Content $convErr | Write-Host
  exit 1
}

# 2. Sources and tests (always rebuilt; they are small).
$objDir = Join-Path $buildDir 'firmware_tests'
if (Test-Path $objDir) { Remove-Item -Recurse -Force $objDir }
New-Item -ItemType Directory -Force $objDir | Out-Null
$jobs = @()
foreach ($n in @('model', 'codec', 'rules', 'wave')) {
  $jobs += @{ src = (Join-Path $root "core/src/$n.cpp"); obj = (Join-Path $objDir "c_$n.o") }
}
foreach ($f in @(Get-ChildItem (Join-Path $root 'firmware/ir_ac/src/app') -Filter *.cpp -ErrorAction SilentlyContinue)) {
  $jobs += @{ src = $f.FullName; obj = (Join-Path $objDir ('a_' + $f.BaseName + '.o')) }
}
foreach ($f in @(Get-ChildItem (Join-Path $root 'firmware/ir_ac/test') -Filter test_*.cpp)) {
  $jobs += @{ src = $f.FullName; obj = (Join-Path $objDir ('t_' + $f.BaseName + '.o')) }
}
$jobs += @{ src = (Join-Path $root 'core/test/minitest_main.cpp'); obj = (Join-Path $objDir 'm_minitest_main.o') }
if (-not (Invoke-Compile $jobs)) { exit 1 }

# 3. Link and run.
$exe = Join-Path $buildDir 'firmware_tests.exe'
$objs = @(Get-ChildItem $objDir -Filter *.o | ForEach-Object { $_.FullName })
& $clang -o $exe @objs
if ($LASTEXITCODE -ne 0) { Write-Host 'LINK FAILED'; exit 1 }

Push-Location $root
try { & $exe; $code = $LASTEXITCODE } finally { Pop-Location }
if ($code -ne 0) { exit 1 }
exit 0
