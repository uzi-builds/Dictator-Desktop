<#
    Prints the current status of the Dictator Antigravity bridge server as JSON.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'SilentlyContinue'
$Root       = Split-Path -Parent $MyInvocation.MyCommand.Path
$ProjectDir = Split-Path -Parent $Root
$DataDir    = Join-Path $Root 'data'
$PortFile   = Join-Path $DataDir 'server.port'
$PidFile    = Join-Path $DataDir 'server.pid'

$port = 0
if (Test-Path $PortFile) {
    $raw = (Get-Content $PortFile -Raw).Trim()
    if ($raw -match '^\d+$') { $port = [int]$raw }
}

$running = $false
$version = ''
if ($port -gt 0) {
    try {
        $h = Invoke-RestMethod -Uri "http://127.0.0.1:$port/global/health" -TimeoutSec 2
        if ($h -and $h.healthy) { $running = $true; $version = [string]$h.version }
    } catch { }
}

$serverPid = 0
if (Test-Path $PidFile) {
    $raw = (Get-Content $PidFile -Raw).Trim()
    if ($raw -match '^\d+$') { $serverPid = [int]$raw }
}

[ordered]@{
    running = $running
    port    = $port
    url     = if ($port -gt 0) { "http://127.0.0.1:$port" } else { '' }
    version = $version
    pid     = $serverPid
    project = $ProjectDir
} | ConvertTo-Json -Compress
