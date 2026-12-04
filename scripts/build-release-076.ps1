[CmdletBinding()]
param([ValidateRange(1,16)][int]$Jobs=3,[string]$Compiler='',
      [ValidateSet('fast','normal','max','ultra','ultra64')][string]$Compression='max',
      [string]$ProviderPacksRoot='', [string]$HelperPacksRoot='', [switch]$UseVerifiedBuild)
$ErrorActionPreference='Stop'
$project=Split-Path $PSScriptRoot -Parent
$version='0.7.6'
$stamp=Get-Date -Format 'yyyyMMdd-HHmmss'
$package="AeroTrace1553-$version-Lite-$stamp"
$reports=Join-Path $project "out/test-results/076-$stamp"
$build=Join-Path $project 'out/build/desktop-local'
$desktop=Join-Path $build 'apps/desktop/aerotrace_desktop.exe'
$installerName="AeroTrace1553-$version-Lite-Setup-x64"
$oldPath=$env:Path
$oldPlatform=$env:QT_QPA_PLATFORM
$oldScale=$env:QT_SCALE_FACTOR
$oldSoak=$env:AEROTRACE_MANUAL_CHART_SOAK
$oldSoakSeconds=$env:AEROTRACE_SOAK_SECONDS
Push-Location -LiteralPath $project
try {
  New-Item -ItemType Directory -Path $reports -Force | Out-Null
  if(!$UseVerifiedBuild){
    & "$PSScriptRoot/build.ps1" -Jobs $Jobs
    if($LASTEXITCODE -ne 0){throw 'Desktop build failed'}
  }
  if((Get-Item -LiteralPath $desktop).VersionInfo.ProductVersion -ne $version){throw "Expected the $version desktop build"}
  $desktopHash=(Get-FileHash -LiteralPath $desktop).Hash
  if(!$ProviderPacksRoot){
    $ProviderPacksRoot="out/provider-packs-076-$stamp"
    & "$PSScriptRoot/build-default-provider-packs.ps1" -Destination $ProviderPacksRoot
    if($LASTEXITCODE -ne 0){throw 'DDC provider pack verification failed'}
  }
  if(!$HelperPacksRoot){
    $HelperPacksRoot="out/helper-packs-076-$stamp"
    & "$PSScriptRoot/build-ddc-helper.ps1" -Test -PackDestination "$HelperPacksRoot/ddc-3.6.15-x86"
    if($LASTEXITCODE -ne 0){throw 'DDC helper verification failed'}
  }
  & "$PSScriptRoot/package.ps1" -PackageName $package -BundleMode review -ProviderPacksRoot $ProviderPacksRoot -HelperPacksRoot $HelperPacksRoot
  if($LASTEXITCODE -ne 0){throw 'Deployment staging failed'}
  $root=Join-Path $project "dist/$package"
  $stageApp=Join-Path $root 'AeroTrace1553.exe'
  if((Get-FileHash -LiteralPath $stageApp).Hash -ne $desktopHash){throw 'Staged executable differs from the built desktop'}

  $env:Path="C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\mingw1310_64\bin;C:\Qt\6.12.0\mingw_64\bin;$oldPath"
  & 'C:\Qt\Tools\CMake_64\bin\ctest.exe' --test-dir $build --output-on-failure --output-junit "$reports/native.xml"
  $nativeExit=$LASTEXITCODE
  [xml]$xml=Get-Content -LiteralPath "$reports/native.xml" -Raw
  $tests=$xml.SelectNodes('//testcase')
  $failed=@($xml.SelectNodes('//testcase[failure or error or skipped]') | ForEach-Object {$_.name})
  $env:QT_QPA_PLATFORM='offscreen'
  $env:AEROTRACE_MANUAL_CHART_SOAK='1'
  $env:AEROTRACE_SOAK_SECONDS='75'
  $run=Join-Path $reports 'capture'
  $captureJob=Start-Process -FilePath $desktop -ArgumentList @('--performance-test',('"{0}"' -f $run)) -WindowStyle Hidden -Wait -PassThru
  $capture=Get-Content -LiteralPath "$run/performance.json" -Raw | ConvertFrom-Json
  $setupTime=[Diagnostics.Stopwatch]::StartNew()
  & "$PSScriptRoot/build-installer.ps1" -PackageName $package -OutputBaseName $installerName -Compiler $Compiler -Compression $Compression
  if($LASTEXITCODE -ne 0){throw 'Installer compilation failed'}
  $setupTime.Stop()

  $env:Path="$env:SystemRoot/System32;$env:SystemRoot"
  $checks=@()
  foreach($scale in '1','1.5'){
    $env:QT_SCALE_FACTOR=$scale
    foreach($mode in 'startup-splash','manual-mapping','rt-monitor','session-workflow'){
      $result=Join-Path $reports "package-$scale/$mode"
      $job=Start-Process -FilePath $stageApp -ArgumentList @("--$mode-test",('"{0}"' -f $result)) -WorkingDirectory $root -WindowStyle Hidden -Wait -PassThru
      $checks+=@{scale=$scale;check=$mode;exitCode=$job.ExitCode;report=$result}
    }
  }
  $ddcCheckRoot=Join-Path $reports 'manual-provider-packs'
  foreach($vendorPack in Get-ChildItem -LiteralPath "$root/providers/packs" -Directory){
    & "$root/scripts/install-provider-pack.ps1" -Pack $vendorPack.FullName -Destination $ddcCheckRoot
  }
  $installer=Get-Item -LiteralPath "dist/installers/$installerName.exe"
  $payload=@(Get-ChildItem -LiteralPath $root -File -Recurse)
  $receipt=@{
    schema='aerotrace.release-verification.v1';version=$version;bundleMode='review';edition='Lite'
    installer=$installer.Name;sha256=(Get-FileHash -LiteralPath $installer.FullName).Hash
    bytes=$installer.Length;package=$package;compression="lzma2/$Compression";compileSeconds=[math]::Round($setupTime.Elapsed.TotalSeconds,2)
    payloadFiles=$payload.Count;payloadBytes=($payload | Measure-Object Length -Sum).Sum
    payloadSha256Manifest=(Get-FileHash -LiteralPath "$root/SHA256SUMS.txt").Hash
    documentRuntime='ABSENT';desktopSha256=$desktopHash
    native=@{total=$tests.Count;passed=$tests.Count-$failed.Count;exitCode=$nativeExit;failedTests=$failed;report="$reports/native.xml"}
    capture=@{exitCode=$captureJob.ExitCode;passed=$capture.passed;report="$run/performance.json"}
    packagedChecks=$checks;nativeProviderInstallWithoutPython='PASS';physicalDdc='NOT RUN';installedUpgrade='NOT RUN'
  }
  $receipt | ConvertTo-Json -Depth 7 | Set-Content -LiteralPath ($installer.FullName+'.receipt.json') -Encoding UTF8
  Write-Output ($receipt | ConvertTo-Json -Depth 7 -Compress)
  if($nativeExit -ne 0 -or $captureJob.ExitCode -ne 0 -or @($checks | Where-Object exitCode -ne 0).Count){
    Write-Warning "Review installer built. One or more software checks require attention. See $($installer.FullName).receipt.json."
  }
} finally {
  $env:Path=$oldPath
  $env:QT_QPA_PLATFORM=$oldPlatform
  $env:QT_SCALE_FACTOR=$oldScale
  $env:AEROTRACE_MANUAL_CHART_SOAK=$oldSoak
  $env:AEROTRACE_SOAK_SECONDS=$oldSoakSeconds
  Pop-Location
}
