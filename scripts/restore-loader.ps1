$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$folder=Join-Path $root 'deps\webview2\build\native\x64'
$loader=Join-Path $folder 'WebView2Loader.dll'
$expected='37996D81F0F3A13E93549F74F722FCE25D70B00E93E4A470C34B75D7231BFD1D'
if((Test-Path $loader) -and (Get-FileHash $loader).Hash -eq $expected){return}
$dist=Join-Path $root 'dist'
New-Item $dist,$folder -ItemType Directory -Force | Out-Null
$zip=Join-Path $dist 'WebView2.zip'
Invoke-WebRequest -UseBasicParsing 'https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.4370.26/microsoft.web.webview2.1.0.4370.26.nupkg' -OutFile $zip
Add-Type -AssemblyName System.IO.Compression.FileSystem
$package=[IO.Compression.ZipFile]::OpenRead($zip)
try {
 $entry=$package.GetEntry('build/native/x64/WebView2Loader.dll')
 $tmp=Join-Path $dist 'loader.tmp'
 [IO.Compression.ZipFileExtensions]::ExtractToFile($entry,$tmp,$true)
 if((Get-FileHash $tmp).Hash -ne $expected){throw 'WebView2 loader verification failed'}
 Copy-Item $tmp $loader -Force
} finally {$package.Dispose()}
