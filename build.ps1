[CmdletBinding()]
param([switch]$RebuildStyles)
$ErrorActionPreference='Stop'
Set-Location -LiteralPath $PSScriptRoot
& (Join-Path $PSScriptRoot "scripts\restore-loader.ps1")
$release=Get-Content (Join-Path $PSScriptRoot "release.json") -Raw | ConvertFrom-Json
if ($release.version -notmatch "^\d+\.\d+(\.\d+)?$" -or [int]$release.build -lt 1){throw "Invalid release.json"}
$versionHeader="#pragma once`n#define DICTATOR_VERSION `"$($release.version)`"`n#define DICTATOR_BUILD $([int]$release.build)`n"
[IO.File]::WriteAllText((Join-Path $PSScriptRoot "release_version.h"),$versionHeader,[Text.UTF8Encoding]::new($false))
# index.html carries a base64 copy of web/ultracode.html for the embedded studio.
# Keep it in sync on every build so edits to ultracode.html are never lost.
$indexPath=Join-Path $PSScriptRoot 'web\index.html'
$ultraPath=Join-Path $PSScriptRoot 'web\ultracode.html'
$indexHtml=[IO.File]::ReadAllText($indexPath)
$brandPath=Join-Path $PSScriptRoot 'web\brand-icons.js'
$brandMatch=[regex]::Match($indexHtml,'<script id="dictator-brand-icons">[\s\S]*?</script>')
if(-not $brandMatch.Success){throw 'Missing offline brand icon registry in web/index.html'}
$brandNew='<script id="dictator-brand-icons">'+[IO.File]::ReadAllText($brandPath)+'</script>'
if($brandMatch.Value -ne $brandNew){
    $indexHtml=$indexHtml.Replace($brandMatch.Value,$brandNew)
    [IO.File]::WriteAllText($indexPath,$indexHtml,[Text.UTF8Encoding]::new($false))
}
$ultraB64=[Convert]::ToBase64String([IO.File]::ReadAllBytes($ultraPath))
$embedMatch=[regex]::Match($indexHtml,'<script>window\.__ultraCodeB64 = "[^"]*";</script>')
if(-not $embedMatch.Success){throw 'Embedded UltraCode block not found in web/index.html'}
$embedNew='<script>window.__ultraCodeB64 = "'+$ultraB64+'";</script>'
if($embedMatch.Value -ne $embedNew){
    [IO.File]::WriteAllText($indexPath,$indexHtml.Replace($embedMatch.Value,$embedNew),[Text.UTF8Encoding]::new($false))
    Write-Host 'Synced embedded UltraCode from web/ultracode.html'
}
$dist=Join-Path $PSScriptRoot 'dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null
if($RebuildStyles) {
    & node (Join-Path $PSScriptRoot 'node_modules\tailwindcss\lib\cli.js') -i web/styles.css -c tailwind.config.cjs -o web/vendor/tailwind.css --minify
    if($LASTEXITCODE -ne 0){throw 'Tailwind build failed. Run npm ci first.'}
}
foreach($required in 'deps\webview2\build\native\include\WebView2.h','deps\json\json.hpp','web\vendor\tailwind.css','web\vendor\fflate.js','web\vendor\pdf.min.mjs','web\vendor\pdf.worker.min.mjs') {
    if(-not(Test-Path -LiteralPath (Join-Path $PSScriptRoot $required))){throw "Missing build dependency: $required"}
}
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){throw 'Visual Studio C++ Build Tools not found'}
$vcvars=Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$command=@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
cd /d "$PSScriptRoot"
rc /nologo /fo dist\resource.res resource.rc
if errorlevel 1 exit /b 1
cl /nologo /utf-8 /O2 /EHsc /std:c++17 /DUNICODE /D_UNICODE /experimental:deterministic /pathmap:"$PSScriptRoot"=. /I"deps\webview2\build\native\include" main.cpp dist\resource.res /Fo"dist\main.obj" /Fe:"dist\Dictator.exe" /link /SUBSYSTEM:WINDOWS ws2_32.lib winhttp.lib comdlg32.lib shell32.lib ole32.lib user32.lib gdi32.lib advapi32.lib crypt32.lib
if errorlevel 1 exit /b 1
exit /b 0
"@
$cmdFile=Join-Path $dist 'compile.cmd'
[IO.File]::WriteAllText($cmdFile,$command,[Text.Encoding]::Default)
& $env:ComSpec /d /c $cmdFile
if($LASTEXITCODE -ne 0){throw 'Native build failed'}
$loaderSource=Join-Path $PSScriptRoot 'deps\webview2\build\native\x64\WebView2Loader.dll'
$loaderTarget=Join-Path $dist 'WebView2Loader.dll'
$loaderMatches=$false
if (Test-Path -LiteralPath $loaderTarget) {
    $hasher=[Security.Cryptography.SHA256]::Create()
    try {
        $sourceHash=[Convert]::ToBase64String($hasher.ComputeHash([IO.File]::ReadAllBytes($loaderSource)))
        $targetHash=[Convert]::ToBase64String($hasher.ComputeHash([IO.File]::ReadAllBytes($loaderTarget)))
        $loaderMatches=$sourceHash -eq $targetHash
    } finally { $hasher.Dispose() }
}
if (!$loaderMatches) {
    Copy-Item -LiteralPath $loaderSource -Destination $loaderTarget -Force
}
try { Copy-Item -LiteralPath (Join-Path $dist 'Dictator.exe') -Destination (Join-Path $PSScriptRoot 'Dictator.exe') -Force } catch [System.IO.IOException] { Write-Warning 'Running desktop copy is locked; the fresh build is in dist/Dictator.exe.' }
Write-Host "Built: $dist\Dictator.exe"
