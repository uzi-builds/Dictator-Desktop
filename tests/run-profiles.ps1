param([string]$Manifest,[string]$Package,[switch]$LiveUpdateCheck)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$vswhere=Join-Path $([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$vs){throw 'Visual Studio x64 required'}
$fixture=Join-Path ([IO.Path]::GetTempPath()) ('DictatorProfileCheck'+[Guid]::NewGuid().ToString('N'))
New-Item $fixture -ItemType Directory | Out-Null
Copy-Item "$root/dist/WebView2Loader.dll" $fixture
$bat=Join-Path $fixture 'test.cmd'
[IO.File]::WriteAllLines($bat,@(
 '@echo off',
 ('call "'+$vs+'\VC\Auxiliary\Build\vcvars64.bat" >nul'),
 'if errorlevel 1 exit /b 1',
 ('cd /d "'+$root+'"'),
 ('rc /nologo /fo"'+$fixture+'\test.res" resource.rc'),
 'if errorlevel 1 exit /b 1',
 ('cl /nologo /utf-8 /O1 /EHsc /std:c++17 /DUNICODE /D_UNICODE /I"deps\webview2\build\native\include" tests\desktop-profile-tests.cpp "'+$fixture+'\test.res" /Fo"'+$fixture+'\test.obj" /Fe:"'+$fixture+'\test.exe" /link /SUBSYSTEM:CONSOLE ws2_32.lib winhttp.lib comdlg32.lib shell32.lib ole32.lib user32.lib gdi32.lib advapi32.lib crypt32.lib'),
 'exit /b %errorlevel%'
))
& $env:ComSpec /d /c $bat
if($LASTEXITCODE){throw 'Profile test build failed'}
$argsList=@()
if ($Manifest -and $Package){$argsList=@((Resolve-Path $Manifest).Path,(Resolve-Path $Package).Path)}
if ($LiveUpdateCheck){$argsList=@('--live-update-check')}
Push-Location $fixture
try {& "$fixture/test.exe" @argsList; if($LASTEXITCODE){throw 'Profile test failed'}}finally{Pop-Location}
