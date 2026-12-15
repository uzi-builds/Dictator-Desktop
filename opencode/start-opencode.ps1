<#
    Dictator -> OpenCode local server launcher.
    Starts `opencode serve` in the background, isolated inside this folder.
    The server listens only on 127.0.0.1 and is used by Dictator's built-in chat.
#>
[CmdletBinding()]
param(
    [int]$Port = 4096,
    [int]$MaxPort = 4116
)

$ErrorActionPreference = 'Stop'
$Root       = Split-Path -Parent $MyInvocation.MyCommand.Path
$ProjectDir = Split-Path -Parent $Root
$RuntimeDir = Join-Path $Root 'runtime'
$Exe        = Join-Path $RuntimeDir 'node_modules\opencode-ai\bin\opencode.exe'
$DataDir    = Join-Path $Root 'data'
$LogDir     = Join-Path $Root 'logs'
$PortFile   = Join-Path $DataDir 'server.port'
$PidFile    = Join-Path $DataDir 'server.pid'
$OutLog     = Join-Path $LogDir 'server.out.log'
$ErrLog     = Join-Path $LogDir 'server.err.log'
$InstallLog = Join-Path $LogDir 'npm-install.log'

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

# Runs a helper process and appends its output to the install log.
function Invoke-LoggedProcess {
    param([string]$FilePath, [string[]]$Arguments, [string]$LogPath)
    $tmpOut = Join-Path $env:TEMP ("dictator-runtime-" + [guid]::NewGuid().ToString('N') + ".out")
    $tmpErr = Join-Path $env:TEMP ("dictator-runtime-" + [guid]::NewGuid().ToString('N') + ".err")
    $exitCode = -1
    try {
        $proc = Start-Process -FilePath $FilePath -ArgumentList $Arguments `
            -WorkingDirectory $RuntimeDir -NoNewWindow -Wait -PassThru `
            -RedirectStandardOutput $tmpOut -RedirectStandardError $tmpErr
        $exitCode = $proc.ExitCode
        if (Test-Path $tmpOut) { Get-Content -Path $tmpOut -ErrorAction SilentlyContinue | Out-File -FilePath $LogPath -Append -Encoding utf8 }
        if (Test-Path $tmpErr) { Get-Content -Path $tmpErr -ErrorAction SilentlyContinue | Out-File -FilePath $LogPath -Append -Encoding utf8 }
    } catch {
        Add-Content -Path $LogPath -Value ("[{0}] {1} failed: {2}" -f (Get-Date -Format s), $FilePath, $_.Exception.Message)
    } finally {
        Remove-Item -Force -ErrorAction SilentlyContinue $tmpOut, $tmpErr
    }
    return $exitCode
}

# Installs the local OpenCode runtime when node_modules is missing (fresh copy,
# antivirus cleanup, manual deletion). Requires Node.js/npm only on first run.
function Install-Runtime {
    $pkg = Join-Path $RuntimeDir 'package.json'
    if (-not (Test-Path $pkg)) {
        Add-Content -Path (Join-Path $LogDir 'launcher.log') -Value ("[{0}] Runtime package.json not found: {1}" -f (Get-Date -Format s), $pkg)
        return $false
    }

    $npm = $null
    foreach ($name in @('npm.cmd', 'npm')) {
        $cmd = Get-Command $name -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($cmd) { $npm = $cmd.Source; break }
    }
    if (-not $npm) {
        Add-Content -Path (Join-Path $LogDir 'launcher.log') -Value ("[{0}] npm not found. Install Node.js LTS to bootstrap the OpenCode runtime." -f (Get-Date -Format s))
        return $false
    }

    Add-Content -Path (Join-Path $LogDir 'launcher.log') -Value ("[{0}] Installing OpenCode runtime into {1}" -f (Get-Date -Format s), $RuntimeDir)
    Add-Content -Path $InstallLog -Value ("[{0}] npm ci ({1})" -f (Get-Date -Format s), $npm)

    $code = -1
    if (Test-Path (Join-Path $RuntimeDir 'package-lock.json')) {
        $code = Invoke-LoggedProcess -FilePath $npm -Arguments @('ci', '--no-audit', '--no-fund') -LogPath $InstallLog
    }
    if ($code -ne 0 -or -not (Test-Path $Exe)) {
        Add-Content -Path $InstallLog -Value ("[{0}] falling back to npm install" -f (Get-Date -Format s))
        $code = Invoke-LoggedProcess -FilePath $npm -Arguments @('install', '--no-audit', '--no-fund') -LogPath $InstallLog
    }

    # Newer npm versions may block install scripts; run the downloader explicitly.
    $postinstall = Join-Path $RuntimeDir 'node_modules\opencode-ai\postinstall.mjs'
    if (-not (Test-Path $Exe) -and (Test-Path $postinstall)) {
        $nodeCmd = Get-Command node -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($nodeCmd) {
            Add-Content -Path $InstallLog -Value ("[{0}] running opencode-ai postinstall" -f (Get-Date -Format s))
            [void](Invoke-LoggedProcess -FilePath $nodeCmd.Source -Arguments @(('"{0}"' -f $postinstall)) -LogPath $InstallLog)
        }
    }

    return (Test-Path $Exe)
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

if (-not (Test-Path $Exe)) {
    Add-Content -Path (Join-Path $LogDir 'launcher.log') -Value ("[{0}] opencode.exe not found, installing runtime automatically" -f (Get-Date -Format s))
    if (-not (Install-Runtime)) {
        Write-Result -Running $false -ListenPort 0 -ErrorText "opencode.exe not found: $Exe. Automatic install failed; install Node.js LTS and run 'npm ci' in $RuntimeDir (see logs\npm-install.log)."
        exit 1
    }
}

# 2. Isolated data/config/cache for this Dictator installation.
$env:XDG_DATA_HOME   = Join-Path $DataDir 'share'
$env:XDG_CONFIG_HOME = Join-Path $DataDir 'config'
$env:XDG_CACHE_HOME  = Join-Path $DataDir 'cache'
$env:XDG_STATE_HOME  = Join-Path $DataDir 'state'
New-Item -ItemType Directory -Force -Path $env:XDG_DATA_HOME, $env:XDG_CONFIG_HOME, $env:XDG_CACHE_HOME, $env:XDG_STATE_HOME | Out-Null

$env:OPENCODE_DISABLE_UPDATE = '1'
$env:OPENCODE_DISABLE_AUTOUPDATE = '1'

$env:OPENCODE_DB = Join-Path $env:XDG_DATA_HOME 'opencode\opencode.db'
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $env:OPENCODE_DB) | Out-Null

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
    Add-Content -Path (Join-Path $LogDir 'launcher.log') -Value ("[{0}] Using configured proxy" -f (Get-Date -Format s))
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

# 5. Start the server. Start-Process inherits the environment configured above.
Set-Location -LiteralPath $ProjectDir
$proc = Start-Process -FilePath $Exe `
    -ArgumentList @('serve', '--hostname', '127.0.0.1', '--port', "$chosenPort", '--cors', '*') `
    -WorkingDirectory $ProjectDir `
    -WindowStyle Hidden `
    -RedirectStandardOutput $OutLog `
    -RedirectStandardError $ErrLog `
    -PassThru

Set-Content -Path $PidFile -Value $proc.Id -Encoding ASCII
Set-Content -Path $PortFile -Value $chosenPort -Encoding ASCII
Add-Content -Path (Join-Path $LogDir 'launcher.log') -Value ("[{0}] Started opencode serve on port {1} (pid {2})" -f (Get-Date -Format s), $chosenPort, $proc.Id)

# 6. Wait for the HTTP API.
$version = ''
for ($i = 0; $i -lt 60; $i++) {
    Start-Sleep -Milliseconds 500
    if ($proc.HasExited) { break }
    $health = Get-Health -ListenPort $chosenPort
    if ($health) { $version = [string]$health.version; break }
}

if (-not $version) {
    $errText = "OpenCode did not become ready on port $chosenPort"
    if (Test-Path $ErrLog) {
        $tail = (Get-Content $ErrLog -Tail 8 -ErrorAction SilentlyContinue) -join ' | '
        if ($tail) { $errText = "$errText. $tail" }
    }
    Write-Result -Running $false -ListenPort $chosenPort -ErrorText $errText -ProcessId $proc.Id
    exit 1
}

Write-Result -Running $true -ListenPort $chosenPort -Version $version -ProcessId $proc.Id
exit 0
