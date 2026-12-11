<#
.SYNOPSIS
  直前のコンパイル結果をアプリに同梱する形に写す（app\src-tauri\firmware\）。

.DESCRIPTION
  tools\build.ps1 compile の出力（build\<スケッチ名>\）から 4 つの書き込み用ファイルを写し、manifest.json を書く。
    bootloader.bin  ← ir_ac.ino.bootloader.bin
    partitions.bin  ← ir_ac.ino.partitions.bin
    boot_app0.bin   ← ESP32 Arduino コアの tools\partitions\boot_app0.bin（ビルドが使ったコア）
    app.bin         ← ir_ac.ino.bin
  番地はビルドが書く flash_args（arduino-cli の書き込みと同じ番地）から取る。
  版の文字列は firmware\ir_ac\build_config.h の FW_VERSION（system.info の version と同じ出どころ）。
  ビルドの出力が無い・足りないときは何も写さずに止まる。アプリをビルドする前に走らせる。
  文字コード：UTF-8（BOM 付き）で保存すること（Windows PowerShell 5.1 で日本語が化けないように）。

.EXAMPLE
  .\tools\build.ps1 compile; .\tools\bundle_firmware.ps1
#>
[CmdletBinding()]
param(
  [string] $Sketch = 'firmware\ir_ac'
)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$OutputEncoding = [System.Text.Encoding]::UTF8

$root = Split-Path -Parent $PSScriptRoot
$sketchPath = Join-Path $root $Sketch
$name = Split-Path -Leaf $sketchPath
$buildPath = Join-Path $root "build\$name"
$outDir = Join-Path $root 'app\src-tauri\firmware'

function Need-File([string] $path, [string] $what) {
  if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
    throw "$what がありません：$path（先に .\tools\build.ps1 compile を走らせてください）"
  }
  if ((Get-Item -LiteralPath $path).Length -eq 0) { throw "$what が空です：$path" }
}

# 版の文字列
$config = Join-Path $sketchPath 'build_config.h'
Need-File $config 'build_config.h'
$m = [regex]::Match((Get-Content -LiteralPath $config -Raw -Encoding UTF8), '#define\s+FW_VERSION\s+"([^"]+)"')
if (-not $m.Success) { throw "FW_VERSION が見つかりません：$config" }
$version = $m.Groups[1].Value

# 番地（flash_args の「0x… ファイル名」の行）
$flashArgs = Join-Path $buildPath 'flash_args'
Need-File $flashArgs 'flash_args'
$offsets = @{}
foreach ($line in Get-Content -LiteralPath $flashArgs -Encoding UTF8) {
  $f = [regex]::Match($line.Trim(), '^(0x[0-9a-fA-F]+)\s+(\S+)$')
  if ($f.Success) { $offsets[$f.Groups[2].Value] = [Convert]::ToUInt32($f.Groups[1].Value, 16) }
}

# boot_app0.bin はビルドが使ったコアのもの（build.options.json の hardwareFolders）
$options = Join-Path $buildPath 'build.options.json'
Need-File $options 'build.options.json'
$hw = ((Get-Content -LiteralPath $options -Raw -Encoding UTF8 | ConvertFrom-Json).hardwareFolders -split ',')[0]
$bootApp0 = Join-Path $hw 'tools\partitions\boot_app0.bin'

# 写す元・写す先の名前・flash_args の上の名前
$files = @(
  @{ src = Join-Path $buildPath "$name.ino.bootloader.bin"; dst = 'bootloader.bin'; key = "$name.ino.bootloader.bin" },
  @{ src = Join-Path $buildPath "$name.ino.partitions.bin"; dst = 'partitions.bin'; key = "$name.ino.partitions.bin" },
  @{ src = $bootApp0; dst = 'boot_app0.bin'; key = 'boot_app0.bin' },
  @{ src = Join-Path $buildPath "$name.ino.bin"; dst = 'app.bin'; key = "$name.ino.bin" }
)
foreach ($f in $files) {
  Need-File $f.src $f.dst
  if (-not $offsets.ContainsKey($f.key)) { throw "flash_args に $($f.key) の番地がありません：$flashArgs" }
}

# ここまで揃ってから写す
New-Item -ItemType Directory -Force $outDir | Out-Null
foreach ($f in $files) {
  Copy-Item -LiteralPath $f.src -Destination (Join-Path $outDir $f.dst) -Force
}
$manifest = [ordered]@{
  version = $version
  files   = @($files | ForEach-Object { [ordered]@{ name = $_.dst; offset = $offsets[$_.key] } })
}
$json = $manifest | ConvertTo-Json -Depth 4
[System.IO.File]::WriteAllText((Join-Path $outDir 'manifest.json'), $json + "`n", (New-Object System.Text.UTF8Encoding $false))

Write-Host "同梱しました（版 $version）：$outDir" -ForegroundColor Green
foreach ($f in $files) {
  Write-Host ("  0x{0:x5}  {1}  {2:N0} バイト" -f $offsets[$f.key], $f.dst, (Get-Item -LiteralPath (Join-Path $outDir $f.dst)).Length)
}
