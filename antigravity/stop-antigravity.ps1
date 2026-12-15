<#
    Stops only the Antigravity bridge server that was started for Dictator.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'SilentlyContinue'
$Root     = Split-Path -Parent $MyInvocation.MyCommand.Path
$DataDir  = Join-Path $Root 'data'
$PidFile  = Join-Path $DataDir 'server.pid'
$PortFile = Join-Path $DataDir 'server.port'
$LogDir   = Join-Path $Root 'logs'

$stopped = $false
if (Test-Path $PidFile) {
    $raw = (Get-Content $PidFile -Raw).Trim()
    if ($raw -match '^\d+$') {
        $serverPid = [int]$raw
        $proc = Get-Process -Id $serverPid -ErrorAction SilentlyContinue
        if ($proc -and $proc.ProcessName -match '^node') {
            & taskkill.exe /PID $serverPid /T /F 2>$null | Out-Null
            $stopped = $true
            Add-Content -Path (Join-Path $LogDir 'launcher.log') -Value ("[{0}] Stopped antigravity bridge pid {1}" -f (Get-Date -Format s), $serverPid)
        }
    }
}

Remove-Item -Force -ErrorAction SilentlyContinue $PidFile, $PortFile
[ordered]@{ stopped = $stopped } | ConvertTo-Json -Compress
exit 0
