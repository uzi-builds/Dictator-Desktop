$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$vswhere=Join-Path $([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$vs){throw 'Visual Studio x64 required'}
$fixture=Join-Path ([IO.Path]::GetTempPath()) ('DictatorGitHubCheck'+[Guid]::NewGuid().ToString('N'))
New-Item $fixture -ItemType Directory | Out-Null
$bat=Join-Path $fixture 'test.cmd'
[IO.File]::WriteAllLines($bat,@(
 '@echo off',
 ('call "'+$vs+'\VC\Auxiliary\Build\vcvars64.bat" >nul'),
 'if errorlevel 1 exit /b 1',
 ('cl /nologo /utf-8 /EHsc /std:c++17 "'+(Join-Path $root 'tests\github-workspace-tests.cpp')+'" /Fo"'+$fixture+'\test.obj" /Fe:"'+$fixture+'\test.exe"'),
 'exit /b %errorlevel%'
))
& $env:ComSpec /d /c $bat
if($LASTEXITCODE){throw 'GitHub fixture build failed'}
& (Join-Path $fixture 'test.exe') $fixture
if($LASTEXITCODE){throw 'GitHub fixture failed'}
