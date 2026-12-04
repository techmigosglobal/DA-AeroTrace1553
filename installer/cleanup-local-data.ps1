param(
    [Parameter(Mandatory)]
    [ValidateSet('Upgrade', 'Uninstall')]
    [string]$Mode,
    [switch]$ResetConfig
)

$ErrorActionPreference = 'Stop'
if ($Mode -eq 'Uninstall') {
    $session = [Diagnostics.Process]::GetCurrentProcess().SessionId
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $shell = Get-CimInstance Win32_Process -Filter "Name = 'explorer.exe' AND SessionId = $session" |
        Select-Object -First 1
    if (!$shell -or (Invoke-CimMethod -InputObject $shell -MethodName GetOwnerSid).Sid -ne $identity) {
        throw 'Uninstall cleanup requires the same Windows account as the desktop session.'
    }
}
$localRoot = [Environment]::GetFolderPath([Environment+SpecialFolder]::LocalApplicationData)
if ([string]::IsNullOrWhiteSpace($localRoot)) { throw 'Windows did not return a local application data folder.' }
$dataRoot = Join-Path $localRoot 'AeroTrace/AeroTrace1553'

function Get-SafeItem([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force -ErrorAction SilentlyContinue
    if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "AeroTrace cleanup skipped a redirected path: $Path"
    }
    return $item
}

function Assert-PlainTree([System.IO.FileSystemInfo]$Item) {
    if ($Item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "AeroTrace cleanup skipped a redirected path: $($Item.FullName)"
    }
    if ($Item.PSIsContainer) {
        foreach ($child in Get-ChildItem -LiteralPath $Item.FullName -Force) { Assert-PlainTree $child }
    }
}

if (!(Get-SafeItem (Join-Path $localRoot 'AeroTrace')) -or !(Get-SafeItem $dataRoot)) { exit 0 }
$dataRoot = (Resolve-Path -LiteralPath $dataRoot).Path

function Remove-OwnedPath([string]$RelativePath) {
    $path = [IO.Path]::GetFullPath((Join-Path $dataRoot $RelativePath))
    if (!$path.StartsWith($dataRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'AeroTrace cleanup refused a path outside its data directory.'
    }
    $item = Get-SafeItem $path
    if (!$item) { return }
    Assert-PlainTree $item
    if ($item.PSIsContainer) { Remove-Item -LiteralPath $path -Recurse -Force }
    else { Remove-Item -LiteralPath $path -Force }
}

$configNames = @('preferences.ini', 'active-profile.json', 'manual-mapping-drafts.json')
if ($ResetConfig) {
    if (Get-SafeItem (Join-Path $dataRoot 'pending-icd-deletion.json')) {
        throw 'Finish or recover the pending mapping change before resetting the AeroTrace configuration.'
    }
    $configFiles = @($configNames | ForEach-Object { Get-SafeItem (Join-Path $dataRoot $_) })
    if ($configFiles.Count) {
        $documents = [Environment]::GetFolderPath([Environment+SpecialFolder]::MyDocuments)
        if ([string]::IsNullOrWhiteSpace($documents)) { throw 'Windows did not return a Documents folder for the profile backup.' }
        $backup = Join-Path $documents ('AeroSpace/Profile Backups/' + [Guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $backup -Force | Out-Null
        foreach ($file in $configFiles) {
            if ($file.PSIsContainer) { throw "Expected a configuration file: $($file.Name)" }
            Copy-Item -LiteralPath $file.FullName -Destination $backup
            $copy = Join-Path $backup $file.Name
            if ((Get-FileHash -LiteralPath $file.FullName).Hash -ne (Get-FileHash -LiteralPath $copy).Hash) {
                throw "Could not verify the backup of $($file.Name)"
            }
        }
        foreach ($name in $configNames) { Remove-OwnedPath $name }
        Write-Output "AeroTrace configuration backup: $backup"
    }
}

foreach ($name in @('Cache', 'ExportLocks', 'connection-latest.json')) { Remove-OwnedPath $name }
$assistantRoot = Get-SafeItem (Join-Path $dataRoot 'DocIntel')
if ($assistantRoot -and $assistantRoot.PSIsContainer) {
    Remove-OwnedPath 'DocIntel/cache'
    foreach ($folder in Get-ChildItem -LiteralPath $assistantRoot.FullName -Directory -Force) {
        if ($folder.Name -match '^install-[A-Za-z0-9]+$' -or
            ($Mode -eq 'Uninstall' -and $folder.Name -match '^[0-9a-f]{32}$')) {
            Remove-OwnedPath ('DocIntel/' + $folder.Name)
        }
    }
    if ($Mode -eq 'Uninstall') { Remove-OwnedPath 'DocIntel/current' }
}
