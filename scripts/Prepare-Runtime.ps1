param([string]$OcctArchive)

$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess) { throw 'Run this script in 64-bit PowerShell.' }
Add-Type -AssemblyName System.IO.Compression.FileSystem

$hash = 'AFE36B6ABCC7964D0F8B0404CCB16E7C1F6DDD8E43B450C865F7E7F092440E9D'
$url = 'https://github.com/Open-Cascade-SAS/OCCT/releases/download/V8.0.1/occt-combined-release-no-pch.zip'
$scratch = Join-Path ([IO.Path]::GetTempPath()) ('STEPPreview-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $scratch
$download = Join-Path $scratch 'occt.zip'
$inner = Join-Path $scratch 'sdk.zip'
$manifest = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'runtime-files.txt')
$staged = [System.Collections.Generic.List[string]]::new()

try {
    if (-not $OcctArchive) {
        Write-Host 'Downloading the Open CASCADE 8.0.1 SDK from its publisher (246 MB)...'
        $ProgressPreference = 'SilentlyContinue'
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $download
        $OcctArchive = $download
    }
    $OcctArchive = (Resolve-Path -LiteralPath $OcctArchive).Path
    if ((Get-FileHash -LiteralPath $OcctArchive -Algorithm SHA256).Hash -ne $hash) {
        throw 'The Open CASCADE archive does not match the expected SHA-256 digest.'
    }
    $outer = [IO.Compression.ZipFile]::OpenRead($OcctArchive)
    try {
        $entry = $outer.GetEntry('opencascade-8.0.1-vc14-64-combined.zip')
        if (-not $entry) { throw 'The expected SDK archive is missing.' }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $inner)
    } finally { $outer.Dispose() }

    $sdk = [IO.Compression.ZipFile]::OpenRead($inner)
    try {
        foreach ($path in $manifest) {
            $entry = $sdk.GetEntry($path)
            if (-not $entry -or $entry.Name -notmatch '^[A-Za-z0-9_.-]+\.dll$') {
                throw "Runtime DLL is missing from the verified SDK: $path"
            }
            $target = Join-Path $scratch $entry.Name
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $target)
            $staged.Add($target)
        }
    } finally { $sdk.Dispose() }
    foreach ($file in $staged) { Copy-Item -LiteralPath $file -Destination $PSScriptRoot -Force }
    Write-Host 'STEPPreview runtime is ready.'
} finally {
    foreach ($file in (@($download, $inner) + $staged.ToArray())) {
        if (Test-Path -LiteralPath $file -PathType Leaf) { Remove-Item -LiteralPath $file -Force }
    }
    if (Test-Path -LiteralPath $scratch -PathType Container) {
        [IO.Directory]::Delete($scratch)
    }
}
