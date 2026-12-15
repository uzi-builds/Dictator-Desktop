$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $projectRoot
& (Join-Path $projectRoot 'build.ps1')
$results=Join-Path $PSScriptRoot 'results'
New-Item -ItemType Directory -Force -Path $results | Out-Null
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){throw 'Visual Studio C++ Build Tools not found'}
$vcvars=Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$command=@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
cd /d "$projectRoot"
cl /nologo /utf-8 /O1 /EHsc /std:c++17 /DUNICODE /D_UNICODE /I"deps\webview2\build\native\include" tests\native-tests.cpp dist\resource.res /Fo"tests\results\native-tests.obj" /Fe:"tests\results\native-tests.exe" /link /SUBSYSTEM:CONSOLE ws2_32.lib winhttp.lib comdlg32.lib shell32.lib ole32.lib user32.lib gdi32.lib advapi32.lib crypt32.lib
if errorlevel 1 exit /b 1
tests\results\native-tests.exe
exit /b %errorlevel%
"@
$cmdFile=Join-Path $results 'compile-tests.cmd'
[IO.File]::WriteAllText($cmdFile,$command,[Text.Encoding]::Default)
& $env:ComSpec /d /c $cmdFile
if($LASTEXITCODE -ne 0){throw 'Native regression tests failed'}
