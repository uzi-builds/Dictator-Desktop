<#
    Stops only the OpenCode server that was started for Dictator.
    Other OpenCode installations (e.g. the desktop app) are left untouched.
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
        if ($proc -and $proc.ProcessName -match '^opencode') {
            Stop-Process -Id $serverPid -Force -ErrorAction SilentlyContinue
            Start-Sleep -Milliseconds 400
            if (Get-Process -Id $serverPid -ErrorAction SilentlyContinue) {
                & taskkill.exe /PID $serverPid /T /F 2>$null | Out-Null
            }
            $stopped = $true
            Add-Content -Path (Join-Path $LogDir 'launcher.log') -Value ("[{0}] Stopped opencode server pid {1}" -f (Get-Date -Format s), $serverPid)
        }
    }
}

Remove-Item -Force -ErrorAction SilentlyContinue $PidFile, $PortFile
[ordered]@{ stopped = $stopped } | ConvertTo-Json -Compress
exit 0
