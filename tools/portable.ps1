# Assemble a portable copy without modifying any existing installation.
# Windows PowerShell 5.1 and PowerShell 7 both support the .NET ZIP APIs.
[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..')).FullName
$build = Join-Path $root 'build'
$source = Get-Content -LiteralPath (Join-Path $root 'CMakeLists.txt') -Raw
if ($source -notmatch 'project\(Meridian VERSION ([0-9]+\.[0-9]+\.[0-9]+) ') {
    throw 'Could not identify the Meridian release version.'
}
$version = $Matches[1]
$staging = Join-Path $root "bin-$version"
$archive = Join-Path $root "Meridian-$version-win64.zip"
if ((Test-Path -LiteralPath $archive) -or (Test-Path -LiteralPath $staging)) {
    throw "Version $version already has an archive or staging folder. Both were left intact."
}
$originals = [ordered]@{
    'Meridian.exe' = 'build/out/Release/Meridian.exe'
    'MeridianPlayer.exe' = 'build/out/Release/MeridianPlayer.exe'
    'meridian-cli.exe' = 'build/out/Release/meridian-cli.exe'
    'licenses/cgltf-LICENSE.txt' = 'vendor/cgltf-LICENSE.txt'
    'licenses/imgui.txt' = 'vendor/imgui/LICENSE.txt'
    'licenses/ProggyClean-LICENSE.txt' = 'vendor/ProggyClean-LICENSE.txt'
    'licenses/json-LICENSE.txt' = 'vendor/json-LICENSE.txt'
}
foreach ($component in 'Meridian.exe','MeridianPlayer.exe') {
    $binary = Get-Item -LiteralPath (Join-Path $root $originals[$component])
    if ($binary.VersionInfo.ProductVersion -ne $version -or $binary.VersionInfo.FileVersion -ne $version) {
        throw "Build $component matching the current source version first."
    }
    # A version stamp alone cannot detect a missed link after a library update.
    $libraries = @('meridian.lib')
    if ($component -eq 'Meridian.exe') { $libraries += @('editor_core.lib','studio_ui.lib') }
    foreach ($name in $libraries) {
        $library = Get-Item -LiteralPath (Join-Path $build "Release/$name")
        if ($binary.LastWriteTimeUtc -lt $library.LastWriteTimeUtc) {
            throw "$component predates $name. Relink and retest before packaging."
        }
    }
}
$expected = @{}
foreach ($key in $originals.Keys) {
    $expected[$key] = (Get-FileHash -LiteralPath (Join-Path $root $originals[$key]) -Algorithm SHA256).Hash
}
cmake --install $build --config Release --prefix $staging
if ($LASTEXITCODE -ne 0) { throw 'Portable installation failed' }
$files = @(Get-ChildItem -LiteralPath $staging -File -Recurse -Force)
if ($files.Count -ne $originals.Count) { throw 'Unexpected number of portable files' }

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$part = $archive + '.' + [Guid]::NewGuid().ToString('N') + '.part'
$stream = [System.IO.File]::Open($part, [System.IO.FileMode]::CreateNew, [System.IO.FileAccess]::Write)
try {
    $zip = [System.IO.Compression.ZipArchive]::new($stream,[System.IO.Compression.ZipArchiveMode]::Create,$true)
    try {
        foreach ($key in $originals.Keys) {
            $item = Get-Item -LiteralPath (Join-Path $staging $key)
            if (($item.Attributes -band ([IO.FileAttributes]::Directory -bor [IO.FileAttributes]::ReparsePoint)) -or
                (Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash -ne $expected[$key]) {
                throw "Unexpected file in portable copy: $key"
            }
            $entry = $zip.CreateEntry($key, [System.IO.Compression.CompressionLevel]::Optimal)
            # The same executable bytes produce the same ZIP on this toolchain.
            $entry.LastWriteTime = [DateTimeOffset]::new(2000,1,1,0,0,0,[TimeSpan]::Zero)
            $writer = $entry.Open()
            try {
                $inputFile = $item.OpenRead()
                try { $inputFile.CopyTo($writer) } finally { $inputFile.Dispose() }
            } finally { $writer.Dispose() }
        }
    } finally { $zip.Dispose() }
} finally { $stream.Dispose() }

$check = [IO.Compression.ZipFile]::OpenRead($part)
try {
    if ($check.Entries.Count -ne $originals.Count) { throw 'Incomplete archive' }
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        foreach ($key in $originals.Keys) {
            $reader = $check.GetEntry($key).Open()
            try {
                $digest = [BitConverter]::ToString($sha.ComputeHash($reader)).Replace('-','')
                if ($expected[$key] -ne $digest) { throw "Archive verification failed: $key" }
            } finally { $reader.Dispose() }
        }
    } finally { $sha.Dispose() }
} finally { $check.Dispose() }
[IO.File]::Move($part,$archive)
[ordered]@{
    file = [IO.Path]::GetFileName($archive)
    bytes = (Get-Item -LiteralPath $archive).Length
    installedBytes = ($files | Measure-Object -Property Length -Sum).Sum
    sha256 = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash
    entries = $expected
} | ConvertTo-Json
