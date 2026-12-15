<#
    Dictator -> Antigravity local server launcher.
    Starts the local HTTP bridge (`server.js`) wrapping `agy.exe` in the background.
    The server listens only on 127.0.0.1 and is used by Dictator's built-in chat.
#>
[CmdletBinding()]
param(
    [int]$Port = 4196,
    [int]$MaxPort = 4216
)

$ErrorActionPreference = 'Stop'
$Root       = Split-Path -Parent $MyInvocation.MyCommand.Path
$ProjectDir = Split-Path -Parent $Root
$ServerJs   = Join-Path $Root 'server.js'
$DataDir    = Join-Path $Root 'data'
$LogDir     = Join-Path $Root 'logs'
$PortFile   = Join-Path $DataDir 'server.port'
$PidFile    = Join-Path $DataDir 'server.pid'
$OutLog     = Join-Path $LogDir 'server.out.log'
$ErrLog     = Join-Path $LogDir 'server.err.log'
$LaunchLog  = Join-Path $LogDir 'launcher.log'

New-Item -ItemType Directory -Force -Path $DataDir, $LogDir | Out-Null

function Write-Result {
    param([bool]$Running, [int]$ListenPort, [string]$Version = '', [string]$ErrorText = '', [bool]$Reused = $false, [int]$ProcessId = 0)
    $result = [ordered]@{
        running   = $Running
        port      = $ListenPort
        url       = if ($ListenPort -gt 0) { "http://127.0.0.1:$ListenPort" } else { '' }
        version   = $Version
        reused    = $Reused
        pid       = $ProcessId
        project   = $ProjectDir
        error     = $ErrorText
    }
    $result | ConvertTo-Json -Compress
}

function Get-Health {
    param([int]$ListenPort)
    try {
        $h = Invoke-RestMethod -Uri "http://127.0.0.1:$ListenPort/global/health" -TimeoutSec 2
        if ($h -and $h.healthy) { return $h }
    } catch { }
    return $null
}

function Test-PortFree {
    param([int]$ListenPort)
    try {
        $client = New-Object System.Net.Sockets.TcpClient
        $client.Connect('127.0.0.1', $ListenPort)
        $client.Close()
        return $false
    } catch {
        return $true
    }
}

# 1. Already running? Reuse it.
$existingPort = 0
if (Test-Path $PortFile) {
    $raw = (Get-Content $PortFile -Raw -ErrorAction SilentlyContinue).Trim()
    if ($raw -match '^\d+$') { $existingPort = [int]$raw }
}
if ($existingPort -gt 0) {
    $health = Get-Health -ListenPort $existingPort
    if ($health) {
        Write-Result -Running $true -ListenPort $existingPort -Version ([string]$health.version) -Reused $true
        exit 0
    }
}
$health = Get-Health -ListenPort $Port
if ($health) {
    Set-Content -Path $PortFile -Value $Port -Encoding ASCII
    Write-Result -Running $true -ListenPort $Port -Version ([string]$health.version) -Reused $true
    exit 0
}

# 2. Locate node.exe and agy.exe.
$nodeCmd = Get-Command node -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $nodeCmd) {
    $err = "Node.js not found in PATH. Install Node.js LTS to run the Antigravity bridge."
    Add-Content -Path $LaunchLog -Value ("[{0}] {1}" -f (Get-Date -Format s), $err)
    Write-Result -Running $false -ListenPort 0 -ErrorText $err
    exit 1
}

$agyBin = ''
if ($env:AGY_BIN -and [IO.Path]::IsPathRooted($env:AGY_BIN) -and (Test-Path -LiteralPath $env:AGY_BIN -PathType Leaf)) { $agyBin = $env:AGY_BIN }
if (-not $agyBin) {
    $agyCmd = Get-Command agy.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($agyCmd) { $agyBin = $agyCmd.Source }
}
if (-not $agyBin) {
    $candidates = @(
        "$env:LOCALAPPDATA\agy\bin\agy.exe"
        if ($env:GEMINI_HOME) { "$env:GEMINI_HOME\bin\agy.exe" }
        "$env:USERPROFILE\.gemini\bin\agy.exe"
        "$env:USERPROFILE\.local\bin\agy.exe"
        "$env:LOCALAPPDATA\Programs\antigravity\bin\agy.exe"
    )
    $agyBin = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (-not $agyBin) {
    $err = "agy.exe not found. Connect Gemini in UltraCode settings."
    Add-Content -Path $LaunchLog -Value ("[{0}] {1}" -f (Get-Date -Format s), $err)
    Write-Result -Running $false -ListenPort 0 -ErrorText $err
    exit 1
}
$env:AGY_BIN = $agyBin

# 3. Do not import credentials or preferences from the unassigned legacy state.
$proxyUrl = ''
if (-not $proxyUrl) { $proxyUrl = $env:HTTPS_PROXY }
if (-not $proxyUrl) { $proxyUrl = $env:HTTP_PROXY }
if (-not $proxyUrl) {
    try {
        $ie = Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Internet Settings' -ErrorAction Stop
        if ($ie.ProxyEnable -eq 1 -and $ie.ProxyServer) {
            $proxyUrl = [string]$ie.ProxyServer
            if ($proxyUrl -notmatch '^https?://') { $proxyUrl = "http://$proxyUrl" }
        }
    } catch { }
}
if ($proxyUrl) {
    $env:HTTP_PROXY  = $proxyUrl
    $env:HTTPS_PROXY = $proxyUrl
    $env:ALL_PROXY   = $proxyUrl
    $env:NO_PROXY    = 'localhost,127.0.0.1,::1'
    Add-Content -Path $LaunchLog -Value ("[{0}] Using configured proxy" -f (Get-Date -Format s))
}

# 4. Pick a free local port.
$chosenPort = 0
for ($p = $Port; $p -le $MaxPort; $p++) {
    if (Test-PortFree -ListenPort $p) { $chosenPort = $p; break }
}
if ($chosenPort -eq 0) {
    Write-Result -Running $false -ListenPort 0 -ErrorText "No free port in range $Port..$MaxPort"
    exit 1
}

# 5. Start the bridge server.
$proc = Start-Process -FilePath $nodeCmd.Source `
    -ArgumentList @("`"$ServerJs`"", '--port', "$chosenPort", '--project', "`"$ProjectDir`"") `
    -WorkingDirectory $ProjectDir `
    -WindowStyle Hidden `
    -RedirectStandardOutput $OutLog `
    -RedirectStandardError $ErrLog `
    -PassThru

Set-Content -Path $PidFile -Value $proc.Id -Encoding ASCII
Set-Content -Path $PortFile -Value $chosenPort -Encoding ASCII
Add-Content -Path $LaunchLog -Value ("[{0}] Started antigravity bridge on port {1} (pid {2}, agy={3})" -f (Get-Date -Format s), $chosenPort, $proc.Id, $agyBin)

# 6. Wait for the HTTP API.
$version = ''
for ($i = 0; $i -lt 40; $i++) {
    Start-Sleep -Milliseconds 250
    if ($proc.HasExited) { break }
    $health = Get-Health -ListenPort $chosenPort
    if ($health) { $version = [string]$health.version; break }
}

if (-not $version) {
    $errText = "Antigravity bridge did not become ready on port $chosenPort"
    if (Test-Path $ErrLog) {
        $tail = (Get-Content $ErrLog -Tail 8 -ErrorAction SilentlyContinue) -join ' | '
        if ($tail) { $errText = "$errText. $tail" }
    }
    Write-Result -Running $false -ListenPort $chosenPort -ErrorText $errText -ProcessId $proc.Id
    exit 1
}

Write-Result -Running $true -ListenPort $chosenPort -Version $version -ProcessId $proc.Id
exit 0
