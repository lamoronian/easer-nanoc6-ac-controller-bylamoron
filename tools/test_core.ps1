# Build and run the C++ core tests (clang++, C++17). Run from anywhere; tests run with the repo root as cwd.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$clang = 'C:/Program Files/LLVM/bin/clang++.exe'
if (-not (Test-Path $clang)) { Write-Error "clang++ not found: $clang"; exit 1 }

$irlib = Join-Path $root 'core/third_party/IRremoteESP8266'
$ajson = Join-Path $root 'core/third_party/ArduinoJson'
$buildDir = Join-Path $root 'build'
$irObjDir = Join-Path $buildDir 'irlib'
New-Item -ItemType Directory -Force $irObjDir | Out-Null

$defs = @('-DUNIT_TEST', '-D_IR_LOCALE_=en-AU', '-Dstrcasecmp=_stricmp', '-D_CRT_SECURE_NO_WARNINGS')
$libFlags = @('-std=c++17', '-w', '-g0') + $defs + @("-I$irlib/src", "-I$irlib/test")
# Project code: warnings on; third-party headers via -isystem so their warnings stay hidden.
$projFlags = @('-std=c++17', '-Wall', '-Wextra', '-g0') + $defs + @("-isystem", "$irlib/src", "-isystem", "$irlib/test", "-isystem", "$ajson/src", "-I$root/core/src", "-I$root/core/include")

function Invoke-Compile($jobs, $flags) {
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

# 1. IRremoteESP8266 objects (cached; rebuilt only when the source is newer than the object).
$irJobs = @()
foreach ($f in Get-ChildItem "$irlib/src" -Filter *.cpp) {
  $obj = Join-Path $irObjDir ($f.BaseName + '.o')
  if (-not (Test-Path $obj) -or (Get-Item $obj).LastWriteTime -lt $f.LastWriteTime) {
    $irJobs += @{ src = $f.FullName; obj = $obj }
  }
}
if ($irJobs.Count -gt 0) {
  Write-Host "Building IRremoteESP8266 ($($irJobs.Count) files)..."
  if (-not (Invoke-Compile $irJobs $libFlags)) { exit 1 }
}

# 1b. Convert the Daikin model definition to the JSON the parity test loads (UTF-8 without BOM).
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

# 2. Project sources and tests (always rebuilt; they are small).
$objDir = Join-Path $buildDir 'core'
if (Test-Path $objDir) { Remove-Item -Recurse -Force $objDir }
New-Item -ItemType Directory -Force $objDir | Out-Null
$srcs = @()
$srcs += @(Get-ChildItem (Join-Path $root 'core/src') -Filter *.cpp -ErrorAction SilentlyContinue)
$srcs += @(Get-ChildItem (Join-Path $root 'core/test') -Filter test_*.cpp)
$srcs += @(Get-Item (Join-Path $root 'core/test/minitest_main.cpp'))
$srcs += @(Get-ChildItem (Join-Path $root 'core/test/reference') -Filter *.cpp -ErrorAction SilentlyContinue)
$jobs = @()
foreach ($f in $srcs) {
  $prefix = if ($f.DirectoryName -like '*test') { 't_' } else { 's_' }
  $jobs += @{ src = $f.FullName; obj = (Join-Path $objDir ($prefix + $f.BaseName + '.o')) }
}
if (-not (Invoke-Compile $jobs $projFlags)) { exit 1 }

# 3. Link and run.
$exe = Join-Path $buildDir 'core_tests.exe'
$objs = @(Get-ChildItem $objDir -Filter *.o | ForEach-Object { $_.FullName }) + @(Get-ChildItem $irObjDir -Filter *.o | ForEach-Object { $_.FullName })
& $clang -o $exe @objs
if ($LASTEXITCODE -ne 0) { Write-Host 'LINK FAILED'; exit 1 }

Push-Location $root
try { & $exe; $code = $LASTEXITCODE } finally { Pop-Location }
if ($code -ne 0) { exit 1 }
exit 0
