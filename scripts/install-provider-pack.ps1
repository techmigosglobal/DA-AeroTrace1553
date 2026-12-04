param([Parameter(Mandatory=$true)][string]$Pack, [string]$Destination='')
$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'ddc-prerequisites.psm1') -Force

function Assert-ProviderPe64([string]$Path) {
  $reader=[IO.BinaryReader]::new([IO.File]::OpenRead($Path))
  try {
    if($reader.BaseStream.Length -lt 64 -or $reader.ReadUInt16() -ne 0x5A4D){throw "Not a PE file: $Path"}
    $reader.BaseStream.Position=60
    $offset=$reader.ReadUInt32()
    if($offset -lt 64 -or $offset -gt $reader.BaseStream.Length-6){throw "Invalid PE header: $Path"}
    $reader.BaseStream.Position=$offset
    if($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664){throw "Expected x64 PE file: $Path"}
  } finally {
    $reader.Dispose()
  }
}

function Get-VerifiedProviderPack([string]$Root) {
  $manifest=Resolve-DdcManifestFile $Root 'provider-pack.json'
  if((Get-Item -LiteralPath $manifest).Length -gt 1MB){throw 'Provider manifest exceeds 1 MiB'}
  $pack=Get-Content -LiteralPath $manifest -Raw -Encoding UTF8 | ConvertFrom-Json
  if($pack.schema -cne 'aerotrace.provider-pack.v1' -or $pack.id -isnot [string] -or
     $pack.id -cnotmatch '^[A-Za-z0-9][A-Za-z0-9._-]{0,95}$' -or
     $pack.architecture -cne 'x64' -or ($pack.provider.abi -isnot [int] -and $pack.provider.abi -isnot [long]) -or $pack.provider.abi -ne 1){
    throw 'Invalid provider-pack identity, architecture, or ABI'
  }
  if(!$pack.sdk.identity -or $pack.sdk.header_sha256 -notmatch '^[0-9a-f]{64}$' -or !$pack.runtime.file_version){
    throw 'SDK header identity or runtime version is missing'
  }
  foreach($field in 'provider','runtime','license'){
    $entry=$pack.$field
    if($field -eq 'license' -and !$pack.PSObject.Properties['license']){continue}
    if($entry.path -isnot [string] -or $entry.path.Contains('\') -or $entry.sha256 -notmatch '^[0-9a-f]{64}$'){
      throw "Invalid $field path or fingerprint"
    }
    $file=Resolve-DdcManifestFile $Root $entry.path
    if((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $entry.sha256){throw "$field fingerprint mismatch"}
    if($field -ne 'license'){Assert-ProviderPe64 $file}
  }
  foreach($flag in 'compiled','contract_tested','runtime_inspected'){
    if($pack.receipts.$flag -isnot [bool] -or !$pack.receipts.$flag){throw 'Actual software verification receipts required'}
  }
  if($pack.compatibility.matrix -isnot [array]){throw 'Explicit finite compatibility matrix required'}
  foreach($row in $pack.compatibility.matrix){
    if($row.physical_qualified -isnot [bool] -or !$row.physical_qualified -or !$row.receipt -or
       ($row.windows_min_build -isnot [int] -and $row.windows_min_build -isnot [long]) -or
       ($row.windows_max_build -isnot [int] -and $row.windows_max_build -isnot [long]) -or
       $row.windows_min_build -gt $row.windows_max_build -or !$row.driver_version -or !$row.hardware_id -or
       $row.driver_version -match '[*?]' -or $row.hardware_id -match '[*?]'){
      throw 'Invalid physical qualification row'
    }
  }
  return $pack
}

function Copy-ProviderPackTree([string]$Source,[string]$Target) {
  foreach($item in Get-ChildItem -LiteralPath $Source -Force){
    if($item.Attributes -band [IO.FileAttributes]::ReparsePoint){throw "Provider pack reparse point rejected: $($item.Name)"}
    $child=Join-Path $Target $item.Name
    if($item -is [IO.DirectoryInfo]){
      [void][IO.Directory]::CreateDirectory($child)
      Copy-ProviderPackTree $item.FullName $child
    } else {
      [IO.File]::Copy($item.FullName,$child)
    }
  }
}

$source=Get-Item -LiteralPath $Pack
if($source -isnot [IO.DirectoryInfo] -or ($source.Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'Select a real provider pack directory'}
$packInfo=Get-VerifiedProviderPack $source.FullName
if(!$Destination){$Destination=Join-Path $env:LOCALAPPDATA 'AeroTrace1553/provider-packs'}
$destinationRoot=[IO.Path]::GetFullPath($Destination)
$sourcePrefix=$source.FullName.TrimEnd('\')+'\'
if(($destinationRoot.TrimEnd('\')+'\').StartsWith($sourcePrefix,[StringComparison]::OrdinalIgnoreCase)){
  throw 'The destination cannot be inside the source pack'
}
$target=Join-Path $destinationRoot $packInfo.id
if(Test-Path -LiteralPath $target){throw 'Pack already exists; use the explicit update workflow'}
# Work in a sibling directory and never overwrite an installed pack.
$staging=Join-Path $destinationRoot ('.staging-'+[Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($staging)
try {
  Copy-ProviderPackTree $source.FullName $staging
  $verified=Get-VerifiedProviderPack $staging
  if($verified.id -cne $packInfo.id){throw 'Provider pack identity changed while copying'}
  [IO.Directory]::Move($staging,$target)
} finally {
  if(Test-Path -LiteralPath $staging){[IO.Directory]::Delete($staging,$true)}
}
@{installed_pack=$target;restart_application=$true} | ConvertTo-Json -Compress
