param([string]$QtRoot='',[string]$PackageName='AeroTrace1553',[string]$BuildDirectory='out\build\desktop-local',[string]$ProviderPacksRoot='out\provider-packs-062',[string]$HelperPacksRoot='out\helper-packs-062',[ValidateSet('review','complete')][string]$BundleMode='review',[string]$PrerequisiteManifest='')
$ErrorActionPreference='Stop'
$projectRoot=Split-Path $PSScriptRoot -Parent
if(![IO.Path]::IsPathRooted($BuildDirectory)){$BuildDirectory=Join-Path $projectRoot $BuildDirectory}
if($PackageName -notmatch '^[A-Za-z0-9._-]+$' -or $PackageName -in @('.','..')){throw 'Choose a simple deployment folder name'}
$versionMatch=[regex]::Match((Get-Content -LiteralPath (Join-Path $projectRoot 'CMakeLists.txt') -Raw),'project\(AeroTrace1553\s+VERSION\s+([0-9.]+)')
if(!$versionMatch.Success){throw 'Project version is unavailable'}
$projectVersion=$versionMatch.Groups[1].Value
$includeDocuments=[version]$projectVersion -lt [version]'0.7.6'
$buildPython=(Get-Command python -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
if(!$QtRoot){
  $kit=Get-ChildItem 'C:\Qt' -Directory | Where-Object {$_.Name -match '^6\.\d+\.\d+$' -and (Test-Path (Join-Path $_.FullName 'mingw_64\bin\windeployqt.exe'))} | Sort-Object {[version]$_.Name} -Descending | Select-Object -First 1
  if(!$kit){throw 'No Qt 6 MinGW x64 kit found under C:\Qt'}
  $QtRoot=Join-Path $kit.FullName 'mingw_64'
}
$packageRoot=Join-Path $projectRoot ('dist\'+$PackageName)
if((Test-Path $packageRoot) -and @(Get-ChildItem -LiteralPath $packageRoot -Force).Count){throw "Choose a fresh PackageName; deployment folder is not empty: $packageRoot"}
New-Item -ItemType Directory -Force $packageRoot | Out-Null
$cache=Join-Path $BuildDirectory 'CMakeCache.txt'
if(!(Test-Path $cache)){throw "Build cache missing: $cache"}
$cacheLines=Get-Content -LiteralPath $cache
$docIntelSetting=$cacheLines | Where-Object {$_ -match '^AEROTRACE_DOCINTEL_SOURCE:PATH=.+$'} | Select-Object -First 1
$docIntelSource=if($docIntelSetting){$docIntelSetting.Substring('AEROTRACE_DOCINTEL_SOURCE:PATH='.Length)}else{''}
$sdkLine=Get-Content $cache | Where-Object {$_ -match '^DDC_SDK_ROOT:PATH='} | Select-Object -First 1
$sdkRoot=if($sdkLine){$sdkLine.Substring('DDC_SDK_ROOT:PATH='.Length)}else{''}
if(![IO.Path]::IsPathRooted($ProviderPacksRoot)){$ProviderPacksRoot=Join-Path $projectRoot $ProviderPacksRoot}
$packs=@(Get-ChildItem -LiteralPath $ProviderPacksRoot -Directory | Where-Object {Test-Path -LiteralPath (Join-Path $_.FullName 'provider-pack.json')})
if(!$packs.Count){throw 'Build verified private SDK/provider packs before packaging'}
$sourceExe=Join-Path $BuildDirectory 'apps/desktop/aerotrace_desktop.exe'
if((Get-Item -LiteralPath $sourceExe).VersionInfo.ProductVersion -ne $projectVersion){throw 'Executable version does not match the project; rebuild before packaging'}
$sourceStatus=@(& git -C $projectRoot status --porcelain --untracked-files=normal)
@{schema='aerotrace.deployment.v1';version=$projectVersion;sourceCommit=(& git -C $projectRoot rev-parse HEAD).Trim();sourceTreeDirty=($sourceStatus.Count -gt 0);architecture='x64';documentRuntime=$includeDocuments;docIntelExtension=[bool]$docIntelSource;minimumWindows='Windows 10 1809';builtUtc=(Get-Date).ToUniversalTime().ToString('o');developmentFallbacks=$false;hardwareQualified=$false;bundleMode=$BundleMode;providerPacks=@($packs.Name);qtVersion=(& "$QtRoot\bin\qmake.exe" -query QT_VERSION).Trim()} | ConvertTo-Json | Set-Content -LiteralPath "$packageRoot\deployment.json" -Encoding UTF8
'[Paths]','Prefix=.' | Set-Content -LiteralPath "$packageRoot\qt.conf" -Encoding ASCII
Copy-Item -LiteralPath $sourceExe -Destination "$packageRoot\AeroTrace1553.exe" -Force
$inspector=Join-Path $BuildDirectory 'aerotrace_provider_info.exe'
if(!(Test-Path -LiteralPath $inspector)){throw 'Build the bounded SDK inspector before packaging'}
Copy-Item -LiteralPath $inspector -Destination $packageRoot
$qwtRuntime=Join-Path $projectRoot 'out\build\qwt-local\lib\qwt.dll'
if(!(Test-Path -LiteralPath $qwtRuntime)){throw "Qt-matched Qwt runtime missing: $qwtRuntime"}
Copy-Item -LiteralPath $qwtRuntime -Destination $packageRoot
$env:PATH="C:\Qt\Tools\mingw1310_64\bin;$QtRoot\bin;"+$env:PATH
& "$QtRoot\bin\windeployqt.exe" --release --no-translations --no-opengl-sw --no-system-d3d-compiler "$packageRoot\AeroTrace1553.exe"
if($LASTEXITCODE -ne 0){throw 'Qt deployment failed'}
Copy-Item -LiteralPath "$QtRoot\plugins\platforms\qoffscreen.dll" -Destination "$packageRoot\platforms" -Force
if(Test-Path -LiteralPath "$packageRoot\qwt.dll"){
  & "$QtRoot\bin\windeployqt.exe" --release --no-translations --no-opengl-sw --no-system-d3d-compiler "$packageRoot\qwt.dll"
  if($LASTEXITCODE -ne 0){throw 'Qwt runtime deployment failed'}
}
if($includeDocuments){Copy-Item -LiteralPath "$projectRoot\README.md" -Destination $packageRoot}
else{Copy-Item -LiteralPath "$projectRoot/docs/Release-$projectVersion.md" -Destination "$packageRoot/README.md"}
Copy-Item -LiteralPath "$projectRoot\apps\desktop\icons\aerotrace.ico" -Destination "$packageRoot\aerotrace.ico" -Force
Copy-Item -LiteralPath "$projectRoot\installer\Install-Notes.txt" -Destination "$packageRoot\Install-Notes.txt" -Force
New-Item -ItemType Directory -Path "$packageRoot/scripts" -Force | Out-Null
Copy-Item -LiteralPath "$projectRoot/installer/cleanup-local-data.ps1" -Destination "$packageRoot/scripts/cleanup-local-data.ps1"
New-Item -ItemType Directory -Force "$packageRoot/docs","$packageRoot/examples" | Out-Null
$guideFiles=@('Operator-Guide.html','assets',"Release-$projectVersion.md",'sdk-compatibility.md','provider-contract.md','card-time-and-diagnostics.md','SES-Bench-Checklist.md')
if($includeDocuments){$guideFiles+=@('Operator-Guide.pdf','Phase-Two.md','icd-documents.md')}
foreach($name in $guideFiles){
  Copy-Item -LiteralPath (Join-Path "$projectRoot/docs" $name) -Destination "$packageRoot/docs" -Recurse
}
if($docIntelSource){
  Copy-Item -LiteralPath (Join-Path $docIntelSource 'docs/AEROTRACE_EXTENSION.md') -Destination "$packageRoot/docs/AeroTrace-Assistant.md"
  Add-Content -LiteralPath "$packageRoot/Install-Notes.txt" -Encoding UTF8 -Value @(
    '',
    'AeroTrace Assistant is available as a separate extension. In AeroTrace, open Help & Diagnostics, select AeroTrace Assistant, and choose Install extension. Select the .ragpack file.'
  )
}
if($includeDocuments){
  Copy-Item -LiteralPath "$projectRoot/examples/offline-icd/Offline-Simulation-ICD.pdf" -Destination "$packageRoot/examples"
  Copy-Item -LiteralPath "$projectRoot/examples/thermal-bench" -Destination "$packageRoot/examples" -Recurse
}
'<!doctype html><html lang="en"><meta charset="utf-8"><meta http-equiv="refresh" content="0;url=docs/Operator-Guide.html"><title>AeroTrace guide</title><a href="docs/Operator-Guide.html">Open the AeroTrace operator guide</a></html>' | Set-Content -LiteralPath "$packageRoot/START-HERE.html" -Encoding UTF8
New-Item -ItemType Directory -Force "$packageRoot\scripts" | Out-Null
Copy-Item -LiteralPath "$projectRoot\scripts\collect-diagnostics.ps1" -Destination "$packageRoot\scripts" -Force
'@echo off', 'powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\collect-diagnostics.ps1"' | Set-Content -LiteralPath "$packageRoot\Collect Diagnostics.cmd" -Encoding ASCII
Copy-Item -LiteralPath "$projectRoot\scripts\check-ddc.ps1" -Destination "$packageRoot\scripts" -Force
New-Item -ItemType Directory -Force "$packageRoot\licenses" | Out-Null
if($includeDocuments){& "$PSScriptRoot/package-documents.ps1" -PackageRoot $packageRoot}
if([version]$projectVersion -lt [version]'0.7.1'){
  & "$PSScriptRoot/package-assistant.ps1" -PackageRoot $packageRoot
}
$privatePacks=Join-Path $packageRoot 'providers/packs'
if(![IO.Path]::IsPathRooted($HelperPacksRoot)){$HelperPacksRoot=Join-Path $projectRoot $HelperPacksRoot}
if(!(Test-Path -LiteralPath $HelperPacksRoot)){throw 'Build the x86 helper with scripts/build-ddc-helper.ps1 -Test before packaging'}
foreach($helperPack in (Get-ChildItem -LiteralPath $HelperPacksRoot -Directory)){
  & $buildPython (Join-Path $PSScriptRoot 'helper-packs.py') $helperPack.FullName (Join-Path $packageRoot 'helpers/packs')
  if($LASTEXITCODE -ne 0){throw 'Helper pack validation/staging failed'}
}
foreach($pack in $packs){
  & $buildPython (Join-Path $PSScriptRoot 'provider-packs.py') stage --source $pack.FullName --destination $privatePacks
  if($LASTEXITCODE -ne 0){throw "Provider pack validation/staging failed: $($pack.Name)"}
}
foreach($script in @('ddc-prerequisites.ps1','ddc-prerequisites.psm1','install-provider-pack.ps1')){Copy-Item -LiteralPath (Join-Path $PSScriptRoot $script) -Destination "$packageRoot/scripts"}
if(!$PrerequisiteManifest){$PrerequisiteManifest=Join-Path $projectRoot 'installer/ddc-prerequisites.template.json'}
# Approved external payload files must already be rooted in the supplied
# manifest directory. The template contains no driver-install authorization.
$prereqRoot=Split-Path ([IO.Path]::GetFullPath($PrerequisiteManifest)) -Parent
$prereq=Get-Content -LiteralPath $PrerequisiteManifest -Raw | ConvertFrom-Json
if($prereq.schema -ne 'aerotrace.ddc-prerequisites.v1'){throw 'Invalid prerequisite manifest'}
if(@($prereq.driver_packages).Count){
  Import-Module (Join-Path $PSScriptRoot 'ddc-prerequisites.psm1') -Force
  foreach($driver in @($prereq.driver_packages)){
    foreach($relative in @($driver.files.PSObject.Properties.Name)+@($driver.rights_receipt,$driver.qualification_receipt,$driver.signature_receipt)){
      $inputFile=Resolve-DdcManifestFile $prereqRoot $relative
      $target=Join-Path $packageRoot $relative
      New-Item -ItemType Directory -Force (Split-Path $target -Parent) | Out-Null
      Copy-Item -LiteralPath $inputFile -Destination $target
    }
  }
}
if($prereq.card_manager.recipe){
  Import-Module (Join-Path $PSScriptRoot 'ddc-prerequisites.psm1') -Force
  foreach($relative in @($prereq.card_manager.files.PSObject.Properties.Name)+@($prereq.card_manager.redistribution_receipt,$prereq.card_manager.qualification_receipt,$prereq.card_manager.dependency_verification_receipt)){
    $inputFile=Resolve-DdcManifestFile $prereqRoot $relative
    $target=Join-Path $packageRoot $relative
    New-Item -ItemType Directory -Force (Split-Path $target -Parent) | Out-Null
    Copy-Item -LiteralPath $inputFile -Destination $target
  }
}
Copy-Item -LiteralPath $PrerequisiteManifest -Destination "$packageRoot/ddc-prerequisites.json"
Copy-Item -LiteralPath (Join-Path $packs[0].FullName 'DDC-SDK-LICENSE.txt') -Destination "$packageRoot\licenses\DDC-SDK-LICENSE.txt"
Copy-Item -LiteralPath "$projectRoot\third_party\qwt\COPYING" -Destination "$packageRoot\licenses\Qwt-LICENSE.txt"
Get-ChildItem -LiteralPath "$QtRoot\..\..\Licenses" -File -ErrorAction SilentlyContinue | Copy-Item -Destination "$packageRoot\licenses"
if(Test-Path -LiteralPath "$QtRoot\..\..\Docs\Qt-6.12.0\qtdoc\lgpl.html"){
  Copy-Item -LiteralPath "$QtRoot\..\..\Docs\Qt-6.12.0\qtdoc\lgpl.html" -Destination "$packageRoot\licenses\Qt-LGPL.html"
}
$packagePrefix=[IO.Path]::GetFullPath($packageRoot).TrimEnd('\')+'\'
& $buildPython "$projectRoot\scripts\audit-pe-dependencies.py" $packageRoot (Join-Path $packageRoot 'dependency-audit.json')
if($LASTEXITCODE -ne 0){throw 'Package contains missing native imports; see dependency-audit.json'}
& $buildPython (Join-Path $PSScriptRoot 'provider-packs.py') release-gate --package-root $packageRoot --mode $BundleMode
if($LASTEXITCODE -ne 0){throw 'Complete offline bundle is BLOCKED; see release-gate.json. A review build can still be packaged explicitly.'}
if(!$includeDocuments){
  $documentPayload=Get-ChildItem -LiteralPath $packageRoot -Recurse -Force | Where-Object {
    $_.Name -in @('document-runtime','document-worker','assistant-runtime','site-packages','cv2.pyd') -or
    $_.Name -match '^(python|onnxruntime|opencv|rapidocr|llama-server)' -or
    $_.Extension -in @('.pdf','.py','.pyc','.pyd','.onnx','.gguf','.ragpack')
  } | Select-Object -First 1
  if($documentPayload){throw "Unexpected document payload: $($documentPayload.FullName)"}
}
$hashLines=Get-ChildItem -LiteralPath $packageRoot -File -Recurse | Where-Object {$_.Name -notin @('SHA256SUMS.txt','preferences.ini') -and $_.FullName -notmatch '\\(Sessions|Diagnostics|Logs|test-results|__pycache__)\\' -and $_.Extension -ne '.atd'} | Get-FileHash -Algorithm SHA256 | ForEach-Object {"$($_.Hash)  $($_.Path.Substring($packagePrefix.Length))"}
$hashLines | Set-Content "$packageRoot\SHA256SUMS.txt"
$fileCount=@(Get-ChildItem -LiteralPath $packageRoot -File -Recurse).Count
if($fileCount -gt 2140){throw "Staged file count $fileCount exceeds the installer budget of 2140"}
Write-Output "Staged installer payload files: $fileCount"
Write-Output "Launch: $packageRoot\AeroTrace1553.exe"
