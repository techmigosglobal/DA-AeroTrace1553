param(
  [string]$SourceDir = '',
  [string]$OutputPath = '',
  [string]$Version = ''
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path $PSScriptRoot -Parent

if (!$Version) {
  $versionMatch = [regex]::Match((Get-Content -LiteralPath (Join-Path $projectRoot 'CMakeLists.txt') -Raw), 'project\(AeroTrace1553\s+VERSION\s+([0-9.]+)')
  $Version = if ($versionMatch.Success) { $versionMatch.Groups[1].Value } else { '0.9.3' }
}

if (!$SourceDir) {
  $candidates = @(
    (Join-Path $projectRoot 'modules\pdf ai assisstant\dist\IntelligentPDFAssistant'),
    (Join-Path $projectRoot 'pdf ai assisstant\dist\IntelligentPDFAssistant')
  )
  $SourceDir = ($candidates | Where-Object { Test-Path -LiteralPath (Join-Path $_ 'IntelligentPDFAssistant.exe') } | Select-Object -First 1)
  if (!$SourceDir) { $SourceDir = $candidates[0] }
}
if (![IO.Path]::IsPathRooted($SourceDir)) {
  $SourceDir = Join-Path $projectRoot $SourceDir
}
$entryExe = Join-Path $SourceDir 'IntelligentPDFAssistant.exe'
if (!(Test-Path -LiteralPath $entryExe)) {
  throw "PDF Assistant executable not found: $entryExe. Run 'python ""pdf ai assisstant\build_exe.py""' first."
}

if (!$OutputPath) {
  $OutputPath = Join-Path $projectRoot ("dist\extensions\AeroTrace-PDF-RAG-Assistant-$Version.ragpack")
}
if (![IO.Path]::IsPathRooted($OutputPath)) {
  $OutputPath = Join-Path $projectRoot $OutputPath
}
$outDir = Split-Path $OutputPath -Parent
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$python = (Get-Command python -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source

$pyScript = @'
import json
import os
import sys
import zipfile
from pathlib import Path

source_dir = Path(sys.argv[1]).resolve()
output_path = Path(sys.argv[2]).resolve()
version = sys.argv[3]

manifest = {
    "schema": "aerotrace.ragpack.v1",
    "id": "pdf-rag-assistant",
    "name": "Intelligent PDF Assistant",
    "version": version,
    "description": "Offline Python PDF RAG Assistant with local BGE embeddings and Qwen2.5 LLM",
    "entry_executable": "IntelligentPDFAssistant.exe",
}

tmp_path = output_path.with_suffix(output_path.suffix + ".tmp")
if tmp_path.exists():
    tmp_path.unlink()

count = 0
with zipfile.ZipFile(tmp_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as zf:
    zf.writestr("ragpack.json", json.dumps(manifest, indent=2) + "\n")
    for root, _, files in os.walk(source_dir):
        root_path = Path(root)
        for name in sorted(files):
            file_path = root_path / name
            rel = file_path.relative_to(source_dir).as_posix()
            if rel == "ragpack.json":
                continue
            zf.write(file_path, arcname=rel)
            count += 1

if output_path.exists():
    output_path.unlink()
tmp_path.replace(output_path)
print(f"Packaged {count} files into {output_path}")
'@

$tempPy = Join-Path ([IO.Path]::GetTempPath()) ("aerotrace_pack_rag_" + [guid]::NewGuid().ToString('N') + ".py")
try {
  Set-Content -LiteralPath $tempPy -Value $pyScript -Encoding UTF8
  & $python $tempPy $SourceDir $OutputPath $Version
  if ($LASTEXITCODE -ne 0) { throw "Failed to build .ragpack archive" }
} finally {
  Remove-Item -LiteralPath $tempPy -Force -ErrorAction SilentlyContinue
}
