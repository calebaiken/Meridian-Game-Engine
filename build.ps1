param([switch]$SkipTests)
$ErrorActionPreference='Stop'
Set-Location -LiteralPath $PSScriptRoot
cmake -S . -B build -A x64
if($LASTEXITCODE){throw 'Configuration failed'}
cmake --build build --config Release --parallel 1
if($LASTEXITCODE){throw 'Build failed'}
if(-not $SkipTests) {
  ctest --test-dir build -C Release --output-on-failure
  if($LASTEXITCODE){throw 'Tests failed'}
}
cmake --install build --config Release --prefix bin
if($LASTEXITCODE){throw 'Installation failed'}
Get-ChildItem bin -File -Recurse | Measure-Object -Property Length -Sum
