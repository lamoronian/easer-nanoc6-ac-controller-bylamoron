<#
.SYNOPSIS
  連続稼働の記録：本体を USB につないだまま、本体のログをすべて残し、一定間隔で状態を CSV に残す。
.DESCRIPTION
  ・本体の出力は、届いたその場で時刻つきで .log に書く（JSON-RPC の応答は書かない）
  ・IntervalSeconds ごとに system.info・matter.status・ac.get を読んで .csv に 1 行書く
  ・起動からの時間が減ったら「再起動」として数える。ポートが消えたら開き直す
  ・赤外線は送らない（読むだけ）。DTR／RTS は上げない（本体を再起動させない）
  ・ペアリングコードに見える文字列（11 桁の数字・MT: で始まるもの）は <code> に置き換えて書く
  出力：artifacts\soak\<日時>_soak_<Port>.csv と .log。Ctrl+C か Hours で終わる。
  文字コード：UTF-8（BOM 付き）
.EXAMPLE
  .\tools\soak_monitor.ps1 -Port COM3 -Hours 24
#>
[CmdletBinding()]
param([string] $Port = 'COM3', [double] $Hours = 24, [int] $IntervalSeconds = 300)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dir = Join-Path $root 'artifacts\soak'
New-Item -ItemType Directory -Force $dir | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$csv = Join-Path $dir "${stamp}_soak_$Port.csv"
$txt = Join-Path $dir "${stamp}_soak_$Port.log"
$utf8 = New-Object System.Text.UTF8Encoding($false)
function Mask([string] $s) { ($s -replace 'MT:[0-9A-Z.\-]+', 'MT:<code>') -replace '\d{4}-?\d{3}-?\d{4}', '<code>' }
function W([string] $s) { [System.IO.File]::AppendAllText($txt, "$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss.fff') $(Mask $s)`n", $utf8) }

$header = 'time,uptime_s,reboot,heap_free,heap_min,model,commissioned,connected,thread,role,thread_lost,parent_rssi,subs_active,subs_established,subs_terminated,mac_tx,mac_tx_retry,mac_tx_fail,mac_tx_err_cca,home_events,tx_ok,tx_err,echo_same,echo_diff,echo_missing,rx_remote,rx_command,rx_unknown,nvs_writes,power,mode,temp,fan'
[System.IO.File]::WriteAllText($csv, $header + "`n", $utf8)

$sp = New-Object System.IO.Ports.SerialPort $Port, 115200
$sp.Encoding = $utf8; $sp.NewLine = "`n"; $sp.ReadTimeout = 200; $sp.DtrEnable = $false; $sp.RtsEnable = $false
$script:nextId = 1
$script:responses = @{}

function Pump {
  try { $l = $sp.ReadLine().TrimEnd("`r") } catch [System.TimeoutException] { return }
  if ($l.StartsWith('{')) {
    try { $m = $l | ConvertFrom-Json; if ($null -ne $m.id) { $script:responses[[int]$m.id] = $m } } catch { W $l }
  } elseif ($l) { W $l }
}

function Call([string] $method) {
  $id = $script:nextId++
  $sp.WriteLine("{""id"":$id,""method"":""$method"",""params"":{}}")
  $until = (Get-Date).AddSeconds(4)
  while ((Get-Date) -lt $until) {
    Pump
    if ($script:responses.ContainsKey($id)) { $m = $script:responses[$id]; $script:responses.Remove($id); return $m.result }
  }
  return $null
}

$end = (Get-Date).AddHours($Hours)
$next = Get-Date
$lastUp = -1; $reboots = 0; $samples = 0; $gaps = 0
W "[SOAK] 記録を開始：$Port、$Hours 時間、$IntervalSeconds 秒ごと → $csv"
while ((Get-Date) -lt $end) {
  try {
    if (-not $sp.IsOpen) { $sp.Open(); W "[SOAK] $Port を開いた" }
    Pump
    if ((Get-Date) -ge $next) {
      $next = (Get-Date).AddSeconds($IntervalSeconds)
      $s = Call 'system.info'; $m = Call 'matter.status'; $a = Call 'ac.get'
      if (-not $s -or -not $m -or -not $a) { $gaps++; W '[SOAK] 状態を読めなかった'; continue }
      $up = [math]::Round($s.uptime_ms / 1000)
      $rb = 0
      if ($lastUp -ge 0 -and $up -lt $lastUp) { $rb = 1; $reboots++; W "[SOAK] 再起動を検出（起動から $up 秒、前回 $lastUp 秒）" }
      $lastUp = $up
      $t = $a.stats; $st = $a.state
      $row = @((Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $up, $rb, $s.heap_free, $s.heap_min, $s.model.name,
        [int][bool]$m.commissioned, [int][bool]$m.connected, [int][bool]$m.thread, $m.role, $m.thread_lost, $m.parent_rssi,
        $m.subs.active, $m.subs.established, $m.subs.terminated,
        $m.mac.tx, $m.mac.tx_retry, $m.mac.tx_fail, $m.mac.tx_err_cca, $m.home_events,
        $t.txOk, $t.txErr, $t.echoSame, $t.echoDiff, $t.echoMissing, $t.rxRemote, $t.rxCommand, $t.rxUnknown, $t.nvsWrites,
        [int][bool]$st.power, $st.mode, $st.temp, $st.fan) -join ','
      [System.IO.File]::AppendAllText($csv, $row + "`n", $utf8)
      $samples++
    }
  } catch {
    W "[SOAK] ポートの読み書きに失敗（$($_.Exception.Message)）。開き直す"
    try { $sp.Close() } catch {}
    Start-Sleep -Seconds 3
  }
}
$sp.Close()
W "[SOAK] 終了：記録 $samples 回、読めなかった $gaps 回、再起動 $reboots 回"
