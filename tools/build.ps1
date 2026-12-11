<#
.SYNOPSIS
  ファームのビルド・書込み・モニタ（arduino-cli、esp32 3.3.12）。

.DESCRIPTION
  compile  コンパイルだけ
  upload   直前のコンパイル結果を書き込む（フラッシュは消さない：EraseFlash=none）
  flash    compile → upload
  monitor  シリアルモニタ（DTR／RTS を切って開き、NanoC6 を再起動させない）
  ports    接続中のポート一覧
  erase    フラッシュを全部消す（Matter の登録・Thread の情報・保存した状態がすべて消える。ERASE の入力で確認）
  ビルドの出力は build\<スケッチ名>\、ログは artifacts\build_logs\。
  文字コード：UTF-8（BOM 付き）で保存すること（Windows PowerShell 5.1 で日本語が化けないように）。

.EXAMPLE
  .\tools\build.ps1 compile
.EXAMPLE
  .\tools\build.ps1 flash -Port COM3
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory, Position = 0)]
  [ValidateSet('compile', 'upload', 'flash', 'monitor', 'ports', 'erase')]
  [string] $Action,
  [string] $Sketch = 'firmware\ir_ac',
  [string] $Port,
  [ValidateSet('none', 'error', 'warn', 'info', 'debug', 'verbose')]
  [string] $DebugLevel = 'error',
  [switch] $Yes   # erase の確認を省く（利用者が会話で同意したときだけ使う）
)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$OutputEncoding = [System.Text.Encoding]::UTF8

$root = Split-Path -Parent $PSScriptRoot
$cli = Join-Path $PSScriptRoot 'bin\arduino-cli.exe'
if (-not (Test-Path $cli)) { throw "arduino-cli がありません：$cli" }
$logDir = Join-Path $root 'artifacts\build_logs'
New-Item -ItemType Directory -Force $logDir | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'

$fqbn = "esp32:esp32:m5stack_nanoc6:CDCOnBoot=cdc,PartitionScheme=huge_app,EraseFlash=none,DebugLevel=$DebugLevel"
$sketchPath = (Resolve-Path (Join-Path $root $Sketch)).Path
$name = Split-Path -Leaf $sketchPath
$buildPath = Join-Path $root "build\$name"

# 利用者のスケッチブックのライブラリを拾わないよう、空のフォルダを指す
$sketchbook = Join-Path $root 'build\sketchbook'
New-Item -ItemType Directory -Force $sketchbook | Out-Null
$env:ARDUINO_DIRECTORIES_USER = $sketchbook

# 中核（core/）のヘッダと ArduinoJson を探す場所
$rootFwd = $root -replace '\\', '/'
$extraFlags = "-I$rootFwd/core/include -I$rootFwd/core/src -I$rootFwd/core/third_party/ArduinoJson/src"

# 手元のパス（利用者名を含む）を、ファームに埋まる __FILE__ などから外す
$arduinoData = Join-Path $env:LOCALAPPDATA 'Arduino15'
$mapFlags = (@($arduinoData, ($arduinoData -replace '\\', '/'), $root, $rootFwd) |
  ForEach-Object { "-ffile-prefix-map=$_=." }) -join ' '
$extraFlags = "$extraFlags $mapFlags"

function Run([string[]] $cliArgs, [string] $log) {
  Write-Host "> arduino-cli $($cliArgs -join ' ')" -ForegroundColor Cyan
  $prev = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
  try {
    & $cli @cliArgs 2>&1 | ForEach-Object { $t = "$_"; Write-Host $t; if ($log) { Add-Content -Path $log -Value $t -Encoding UTF8 } }
    $code = $LASTEXITCODE
  } finally { $ErrorActionPreference = $prev }
  if ($code -ne 0) { throw "失敗しました（exit $code）。ログ：$log" }
}

function Need-Port { if (-not $Port) { & $cli board list; throw '-Port を指定してください' } }

function Do-Compile {
  $log = Join-Path $logDir "${stamp}_${name}_compile.log"
  Set-Content -Path $log -Value "FQBN: $fqbn" -Encoding UTF8
  Run @('compile', '--fqbn', $fqbn, '--build-path', $buildPath, '--warnings', 'default', '--build-property', "compiler.cpp.extra_flags=$extraFlags", '--build-property', "compiler.c.extra_flags=$mapFlags", $sketchPath) $log
  $text = Get-Content -Path $log -Raw -Encoding UTF8
  $m = [regex]::Match($text, '(?:Sketch uses (\d+) bytes.*?Maximum is (\d+)|最大(\d+)バイトのフラッシュメモリのうち、スケッチが(\d+)バイト)', 'Singleline')
  if ($m.Success) {
    $used = if ($m.Groups[1].Success) { [int64]$m.Groups[1].Value } else { [int64]$m.Groups[4].Value }
    $max = if ($m.Groups[2].Success) { [int64]$m.Groups[2].Value } else { [int64]$m.Groups[3].Value }
    $csv = Join-Path $logDir 'sizes.csv'
    if (-not (Test-Path $csv)) { Set-Content -Path $csv -Value 'date,sketch,used_bytes,max_bytes,percent' -Encoding UTF8 }
    $pct = [math]::Round(100.0 * $used / $max, 1)
    Add-Content -Path $csv -Value "$(Get-Date -Format s),$name,$used,$max,$pct" -Encoding UTF8
    Write-Host ("サイズ：{0:N0} / {1:N0} バイト（{2}%）" -f $used, $max, $pct) -ForegroundColor Green
  }
}

function Do-Upload {
  Need-Port
  $log = Join-Path $logDir "${stamp}_${name}_upload.log"
  Run @('upload', '--fqbn', $fqbn, '--input-dir', $buildPath, '-p', $Port, $sketchPath) $log
}

function Do-Erase {
  Need-Port
  if (-not $Yes) {
    $a = Read-Host 'フラッシュを全部消します（Matter の登録・Thread・保存した状態が消える）。続けるなら ERASE と入力'
    if ($a -ne 'ERASE') { Write-Host '取りやめました'; return }
  }
  $esptool = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Arduino15\packages\esp32\tools\esptool_py') -Recurse -Filter esptool.exe | Select-Object -First 1
  if (-not $esptool) { throw 'esptool.exe が見つかりません' }
  $log = Join-Path $logDir "${stamp}_erase_flash.log"
  & $esptool.FullName --chip esp32c6 --port $Port erase_flash 2>&1 | ForEach-Object { $t = "$_"; Write-Host $t; Add-Content -Path $log -Value $t -Encoding UTF8 }
  if ($LASTEXITCODE -ne 0) { throw "全消去に失敗しました。ログ：$log" }
}

switch ($Action) {
  'compile' { Do-Compile }
  'upload' { Do-Upload }
  'flash' { Do-Compile; Do-Upload }
  'monitor' { Need-Port; & $cli monitor -p $Port --config 'baudrate=115200,dtr=off,rts=off' }
  'ports' { & $cli board list }
  'erase' { Do-Erase }
}
