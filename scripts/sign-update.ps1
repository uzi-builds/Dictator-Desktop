[CmdletBinding()]
param([string]$Installer,[string]$Output,[switch]$Initialize)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$settings=Get-Content "$root/release.json" -Raw | ConvertFrom-Json
$name='Dictator-Release-RSA-01'
$pin=Join-Path $root 'release_public.h'
if(-not [Security.Cryptography.CngKey]::Exists($name)){
 if(!$Initialize -or (Test-Path $pin)){ throw 'Signing key missing. Never replace a released public key silently.' }
 $options=[Security.Cryptography.CngKeyCreationParameters]::new()
 $options.ExportPolicy=[Security.Cryptography.CngExportPolicies]::None
 $options.KeyUsage=[Security.Cryptography.CngKeyUsages]::Signing
 $options.Parameters.Add([Security.Cryptography.CngProperty]::new('Length',[BitConverter]::GetBytes([int]3072),[Security.Cryptography.CngPropertyOptions]::None))
 [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::Rsa,$name,$options).Dispose()
}
$key=[Security.Cryptography.CngKey]::Open($name)
$rsa=[Security.Cryptography.RSACng]::new($key)
try {
 $blob=$key.Export([Security.Cryptography.CngKeyBlobFormat]::GenericPublicBlob)
 $header='static const unsigned char ReleasePublicKey[] = {'+($blob -join ',')+'};'
 if($Initialize -and !(Test-Path $pin)){[IO.File]::WriteAllText($pin,$header)}
 if(([IO.File]::ReadAllText($pin)).Trim() -cne $header){throw 'Wrong signing key'}
 if($Initialize){return}
 $file=Get-Item -LiteralPath $Installer
 if($file.Name -ne "Dictator-Setup-$($settings.version).exe"){throw 'Unexpected file name'}
 $meta=[ordered]@{app='Dictator';version=$settings.version;build=[int]$settings.build;size=$file.Length;sha256=(Get-FileHash $file.FullName).Hash.ToLowerInvariant()}
 $payload=$meta | ConvertTo-Json -Compress
 $sig=$rsa.SignData([Text.Encoding]::UTF8.GetBytes($payload),[Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.RSASignaturePadding]::Pkcs1)
 $envelope=@{payload=$payload;signature=([BitConverter]::ToString($sig).Replace('-','').ToLowerInvariant())} | ConvertTo-Json -Compress
 [IO.File]::WriteAllText($Output,$envelope,[Text.UTF8Encoding]::new($false))
}finally{$rsa.Dispose();$key.Dispose()}
