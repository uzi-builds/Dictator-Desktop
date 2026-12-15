#requires -Version 5.1
<#
    Собирает чистый дистрибутив Dictator и установщик Inno Setup.
    В пакет НЕ попадают: чаты, API-ключи, OAuth-токены, сессии и логи
    opencode/antigravity, профиль WebView2 и прочие личные данные.
#>
[CmdletBinding()]
param(
    [string]$Version = '',
    [switch]$Offline,
    [string]$WebRuntime,
    [string]$IsccPath = '',
    [switch]$PortableZip
)

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent $PSScriptRoot
$release=Get-Content (Join-Path $ProjectRoot 'release.json') -Raw | ConvertFrom-Json
if (!$Version) { $Version=$release.version }
if($Version -ne $release.version){throw 'Installer and desktop version mismatch'}
if (!$WebRuntime) {
  $WebRuntime=Join-Path $ProjectRoot ('dist\WebView-'+$Offline.IsPresent+'.exe')
  $id=if($Offline){2124701}else{2124703}
  Invoke-WebRequest -UseBasicParsing -Uri "https://go.microsoft.com/fwlink/p/?LinkId=$id" -OutFile $WebRuntime
}
$WebRuntime=(Resolve-Path -LiteralPath $WebRuntime).Path
$sig=Get-AuthenticodeSignature -LiteralPath $WebRuntime
if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch '^CN=Microsoft Corporation,'){throw 'Invalid Microsoft runtime signature'}
$webHash=(Get-FileHash -LiteralPath $WebRuntime).Hash
$Staging     = Join-Path $PSScriptRoot 'staging'
$OutputDir   = Join-Path $PSScriptRoot 'Output'
$Iscc        = $IsccPath
if (-not $Iscc) {
    $candidates = @(
        (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
        (Join-Path $env:USERPROFILE 'AppData\Local\Programs\Inno Setup 6\ISCC.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe')
    )
    $Iscc = $candidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
}

function Assert-File([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Не найден обязательный файл: $Path"
    }
}

function Copy-Required([string]$Source, [string]$Destination) {
    Assert-File $Source
    $dir = Split-Path -Parent $Destination
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
}

Write-Host '[1/4] Проверка исходников...'
$appBinary = Join-Path $ProjectRoot 'dist\Dictator.exe'
Assert-File $appBinary
# Reject old builds containing the native App Check debug-token exchange.
$appBytes = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($appBinary))
if ($appBytes.Contains(':exchangeDebugToken') -or $appBytes.Contains('exchangeDebugToken?key=')) {
    throw 'Unsafe desktop binary: rebuild the app without the legacy App Check debug exchange.'
}
Assert-File (Join-Path $ProjectRoot 'dist\WebView2Loader.dll')
Assert-File (Join-Path $ProjectRoot 'opencode\runtime\node_modules\opencode-ai\bin\opencode.exe')
Assert-File (Join-Path $ProjectRoot 'opencode\start-opencode.ps1')
Assert-File (Join-Path $ProjectRoot 'antigravity\start-antigravity.ps1')
Assert-File $Iscc

Write-Host '[2/4] Подготовка чистого staging...'
if (Test-Path -LiteralPath $Staging) {
    $resolvedStaging = [IO.Path]::GetFullPath($Staging)
    $expectedStaging = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot 'staging'))
    if ($resolvedStaging -ne $expectedStaging -or (Get-Item -LiteralPath $Staging).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Unsafe staging path: $resolvedStaging"
    }
    Remove-Item -LiteralPath $Staging -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $Staging | Out-Null
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null

# Ядро приложения (web/index.html и иконка уже встроены в exe).
Copy-Required (Join-Path $ProjectRoot 'dist\Dictator.exe')          (Join-Path $Staging 'Dictator.exe')
Copy-Required (Join-Path $ProjectRoot 'dist\WebView2Loader.dll')    (Join-Path $Staging 'WebView2Loader.dll')
foreach ($license in 'LICENSE-fflate.txt','LICENSE-pdfjs.txt','LICENSE-tailwindcss.txt') {
    Copy-Required (Join-Path $ProjectRoot "web\vendor\$license") (Join-Path $Staging "licenses\$license")
}
Copy-Required (Join-Path $ProjectRoot 'deps\json\LICENSE.MIT') (Join-Path $Staging 'licenses\LICENSE-nlohmann-json.txt')

# OpenCode: только скрипты и один standalone-бинарник (203 МБ вместо 609 МБ).
$oc = Join-Path $Staging 'opencode'
New-Item -ItemType Directory -Force -Path $oc | Out-Null
foreach ($name in 'start-opencode.ps1', 'stop-opencode.ps1', 'status-opencode.ps1') {
    Copy-Required (Join-Path $ProjectRoot "opencode\$name") (Join-Path $oc $name)
}

$runtimeSrc = Join-Path $ProjectRoot 'opencode\runtime'
$runtimeDst = Join-Path $oc 'runtime'
New-Item -ItemType Directory -Force -Path (Join-Path $runtimeDst 'node_modules\opencode-ai\bin') | Out-Null
Copy-Required (Join-Path $runtimeSrc 'package.json')      (Join-Path $runtimeDst 'package.json')
Copy-Required (Join-Path $runtimeSrc 'package-lock.json') (Join-Path $runtimeDst 'package-lock.json')
Copy-Required (Join-Path $runtimeSrc 'node_modules\opencode-ai\package.json')    (Join-Path $runtimeDst 'node_modules\opencode-ai\package.json')
Copy-Required (Join-Path $runtimeSrc 'node_modules\opencode-ai\LICENSE')         (Join-Path $runtimeDst 'node_modules\opencode-ai\LICENSE')
Copy-Required (Join-Path $runtimeSrc 'node_modules\opencode-ai\postinstall.mjs') (Join-Path $runtimeDst 'node_modules\opencode-ai\postinstall.mjs')
Copy-Required (Join-Path $runtimeSrc 'node_modules\opencode-ai\bin\opencode.exe') (Join-Path $runtimeDst 'node_modules\opencode-ai\bin\opencode.exe')
New-Item -ItemType Directory -Force -Path (Join-Path $oc 'data'), (Join-Path $oc 'logs') | Out-Null

# Antigravity: мост и скрипты. Требует Node.js LTS и agy.exe у пользователя.
$ag = Join-Path $Staging 'antigravity'
New-Item -ItemType Directory -Force -Path $ag | Out-Null
foreach ($name in 'server.js', 'start-antigravity.ps1', 'stop-antigravity.ps1', 'status-antigravity.ps1') {
    Copy-Required (Join-Path $ProjectRoot "antigravity\$name") (Join-Path $ag $name)
}
New-Item -ItemType Directory -Force -Path (Join-Path $ag 'data'), (Join-Path $ag 'logs') | Out-Null

# Чистый opencode.json без личных провайдеров и ключей.
$config = [ordered]@{
    '$schema'        = 'https://opencode.ai/config.json'
    model            = 'opencode/deepseek-v4.1-flash-free'
    default_agent    = 'build'
    autoupdate       = $false
    share            = 'disabled'
    permission       = [ordered]@{
        edit               = 'ask'
        bash               = 'ask'
        webfetch           = 'allow'
        external_directory = 'ask'
    }
} | ConvertTo-Json -Depth 5
[IO.File]::WriteAllText((Join-Path $Staging 'opencode.json'), $config + "`r`n", (New-Object Text.UTF8Encoding($false)))

Copy-Required (Join-Path $ProjectRoot 'licenses\lobehub-icons.txt') (Join-Path $Staging 'licenses\lobehub-icons.txt')
Copy-Required (Join-Path $ProjectRoot 'licenses\xterm.txt') (Join-Path $Staging 'licenses\xterm.txt')
Copy-Required (Join-Path $ProjectRoot 'licenses\xterm-fit.txt') (Join-Path $Staging 'licenses\xterm-fit.txt')
Copy-Required (Join-Path $PSScriptRoot 'README-dist.txt') (Join-Path $Staging 'README.txt')

# Страховка: в staging не должно быть ничего похожего на секреты/сессии.
$forbidden = Get-ChildItem -LiteralPath $Staging -Recurse -File | Where-Object {
    $_.Name -match '(?i)^(state\.json|sessions\.json|auth\.json|subscriptions\.dpapi|\.credentials\.json|server\.(pid|port))$' -or
    $_.FullName -match '(?i)\\(data|logs)\\.+'
}
if ($forbidden) {
    throw "В staging попали личные файлы: $($forbidden.FullName -join ', ')"
}

Write-Host '[3/4] Компиляция установщика...'
$defs=@("/DMyAppVersion=$Version","/DWebRuntime=$WebRuntime","/DWebHash=$webHash")
if($Offline){$defs+='/DOffline=1'}
& $Iscc @defs (Join-Path $PSScriptRoot 'Dictator.iss')
if ($LASTEXITCODE -ne 0) { throw "ISCC завершился с кодом $LASTEXITCODE" }

Write-Host '[4/4] Готово.'
$suffix=if($Offline){'-Offline'}else{''}
Get-ChildItem -LiteralPath $OutputDir -Filter "Dictator-Setup-$Version$suffix.exe" | ForEach-Object {
    '{0}  ({1:N1} МБ)' -f $_.FullName, ($_.Length / 1MB)
}

if ($PortableZip) {
    $zip = Join-Path $OutputDir "Dictator-$Version-portable.zip"
    if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
    Compress-Archive -Path (Join-Path $Staging '*') -DestinationPath $zip -CompressionLevel Optimal
    '{0}  ({1:N1} МБ)' -f $zip, ((Get-Item $zip).Length / 1MB)
}
