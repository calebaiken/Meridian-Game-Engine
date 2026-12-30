# Windows PowerShell 5.1. Supply a trusted local build or installed tool directory.
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Cli)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$checks = 0
$calls = 0

function Assert-Player([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message (line $($MyInvocation.ScriptLineNumber))" }
    $script:checks++
}

# Get-FileHash may be unavailable under the CTest PowerShell module path.
function Get-PlayerDigest([string]$Path) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        $file = [IO.File]::OpenRead($Path)
        try { return [BitConverter]::ToString($hash.ComputeHash($file)).Replace('-','') }
        finally { $file.Dispose() }
    } finally { $hash.Dispose() }
}

function Assert-OwnedFolder([string]$Path, [string]$Parent) {
    $item = Get-Item -LiteralPath $Path -Force
    if (!$item.PSIsContainer -or $item.FullName -ne $Path -or $item.Parent.FullName -ne $Parent -or
        ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected scratch directory' }
    foreach ($child in Get-ChildItem -LiteralPath $Path -Force) {
        if ($child.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Unexpected link in scratch directory' }
        if ($child.PSIsContainer) { Assert-OwnedFolder $child.FullName $Path }
    }
}

function Invoke-PlayerCheck([string]$Exe, [string[]]$Words, [switch]$Reject, [string]$Reason) {
    $command = $Exe -eq $console
    if (!$command) {
        Assert-Player ($Words -contains '--snapshot' -and (Get-PlayerDigest $Exe) -ceq $playerHash) 'Refusing an interactive or unverified player'
    }
    $proc = [Diagnostics.Process]::new()
    try {
        $info = $proc.StartInfo
        $info.FileName = $Exe
        # Generated paths have neither literal quotes nor trailing separators.
        $info.Arguments = '"' + ($Words -join '" "') + '"'
        $info.WorkingDirectory = $away
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
        $info.RedirectStandardOutput = $info.RedirectStandardError = $true
        $info.StandardOutputEncoding = $info.StandardErrorEncoding = [Text.UTF8Encoding]::new($false)
        [void]$proc.Start()
        $script:calls++
        $out = $proc.StandardOutput.ReadToEndAsync()
        $err = $proc.StandardError.ReadToEndAsync()
        if (!$proc.WaitForExit(20000)) {
            $proc.Kill()
            [void]$proc.WaitForExit(2000)
            throw "Timeout in $($Words[0])"
        }
        if (![Threading.Tasks.Task]::WaitAll([Threading.Tasks.Task[]]@($out,$err),2000)) {
            throw 'Timed out draining process output'
        }
        $stdout = $out.Result
        $stderr = $err.Result
        $status = $proc.ExitCode
    } finally { $proc.Dispose() }
    if ($Reject) {
        Assert-Player ($status -ne 0 -and $stderr.Trim().Length -gt 0) "Expected a diagnosed failure for $($Words[0])"
        if ($Reason) { Assert-Player ($stderr -match $Reason) "Wrong rejection for $Reason. $stderr" }
        if ($command) {
            $result = ConvertFrom-Json -InputObject $stderr
            Assert-Player ($status -eq 1 -and !$stdout -and !$result.ok -and $result.error.Length -gt 0) 'Malformed CLI error'
        }
        return
    }
    Assert-Player ($status -eq 0 -and !$stderr) "Exit $status from $($Words[0]) $stderr"
    if ($command) {
        $result = ConvertFrom-Json -InputObject $stdout
        Assert-Player ($result.ok -eq $true) 'Expected a CLI success report'
        if ($Words[0] -eq 'render') {
            Assert-Player ($result.software -and $result.frames -eq 1) 'Reference must be a WARP still'
        }
        return $result
    }
}

function Test-Export([string]$Target, [string]$Mode) {
    $words = @('package',$inputScene,'--out',$Target)
    if ($Mode -eq 'sequence') { $words += @('--mode','sequence') }
    $report = Invoke-PlayerCheck $console $words
    Assert-Player ($report.output -ceq $Target -and $report.mode -ceq $Mode) 'Wrong package destination or mode'
    Assert-OwnedFolder $Target $root
    $files = @(Get-ChildItem -LiteralPath $Target -File -Recurse -Force)
    $assets = @(Get-ChildItem -LiteralPath "$Target\assets" -File -Recurse -Force)
    Assert-Player ($files.Count -eq 9 -and $report.bytes -eq ($files | Measure-Object Length -Sum).Sum) 'Unexpected package inventory or byte count'
    Assert-Player ($assets.Count -eq 4 -and $report.assets -eq 4 -and $report.references -eq 9 -and
        $report.assetBytes -eq ($assets | Measure-Object Length -Sum).Sum) 'Wrong asset deduplication, references or bytes'
    foreach ($relative in 'MeridianPlayer.exe','licenses\cgltf-LICENSE.txt','licenses\json-LICENSE.txt') {
        Assert-Player ((Get-PlayerDigest "$Target\$relative") -ceq (Get-PlayerDigest "$bin\$relative")) "$relative changed"
    }
    Assert-Player ((Get-Content -LiteralPath "$Target\playback.txt" -Raw) -ceq ($Mode + [char]10)) 'Incorrect saved mode'
    $doc = Get-Content -LiteralPath "$Target\main.meridian" -Encoding UTF8 -Raw | ConvertFrom-Json
    $m = $doc.materials[0]
    $uses = @($doc.entities[0].path,$doc.entities[1].path,$doc.entities[2].path,$m.albedo,$m.normal,
              $m.orm,$m.emissive,$doc.environment.sky,$doc.audio[0].path)
    $sources = @($left,$right,$left,$left,$right,$left,$right,$sky,$wave)
    for ($i = 0; $i -lt $uses.Count; $i++) {
        $ref = $uses[$i]
        Assert-Player ($ref -cmatch '^assets[\\/][^:\\/]+$' -and $ref -notmatch '[\\/]\.{1,2}$' -and
            (Get-PlayerDigest "$Target\$ref") -ceq (Get-PlayerDigest $sources[$i])) "Relocated reference $i is wrong"
    }
    Write-Output "$Mode package, $($report.bytes) bytes, $($report.assetBytes) asset bytes"
}

function Test-Frame([string]$Exe, [string]$Name, [string[]]$Options, [string]$Reference, [int]$X, [int]$Color, [int]$BlueY) {
    $png = "$root\$Name.png"
    Invoke-PlayerCheck $Exe ($Options + @('--snapshot',$png) + $render)
    Assert-Player ((Get-PlayerDigest $png) -ceq (Get-PlayerDigest $Reference)) "$Name differs from CLI"
    $image = [Drawing.Bitmap]::new($png)
    try {
        Assert-Player ($image.RawFormat.Guid -eq [Drawing.Imaging.ImageFormat]::Png.Guid -and
            $image.Width -eq 128 -and $image.Height -eq 64 -and
            ($image.GetPixel($X,32).ToArgb() -band 0xffffff) -eq $Color -and
            ($image.GetPixel(96,$BlueY).ToArgb() -band 0xffffff) -eq 255) "$Name has wrong sprite cell or pose"
    } finally { $image.Dispose() }
    Write-Output "$Name matched the CLI and two independent pixel probes"
}

$console = (Get-Item -LiteralPath $Cli).FullName
$bin = [IO.Path]::GetDirectoryName($console)
if ($console -notmatch '^[A-Za-z]:\\.*\\meridian-cli\.exe$') { throw 'Supply a trusted local meridian-cli.exe' }
$player = "$bin\MeridianPlayer.exe"
foreach ($path in $console,$player,"$bin\Meridian.exe") {
    $item = Get-Item -LiteralPath $path
    Assert-Player (!$item.PSIsContainer -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) 'Expected adjacent regular executables'
}
$playerHash = Get-PlayerDigest $player
$hostHash = Get-PlayerDigest "$bin\Meridian.exe"
$cliHash = Get-PlayerDigest $console
Write-Output "SHA256 player $playerHash"
Write-Output "SHA256 launcher and editor $cliHash $hostHash"
$leaf = 'Meridian ' + [char]0x0394 + [char]0x6C34 + ' ' + [guid]::NewGuid().ToString('N')
$base = Split-Path -Parent (Join-Path ([IO.Path]::GetTempPath()) $leaf)
$root = (New-Item -Path $base -Name $leaf -ItemType Directory).FullName
try {
    $source = "$root\author"
    $away = "$root\unrelated cwd"
    $inputScene = "$source\project.meridian"
    $left = "$source\left\tile.png"
    $right = "$source\right\tile.png"
    $sky = "$source\sky.hdr"
    $wave = "$source\silence.wav"
    $render = @('--warp','--width','128','--height','64')
    $null = New-Item -ItemType Directory -Path $away,$source,"$source\left","$source\right"
    Add-Type -AssemblyName System.Drawing
    $bitmap = [Drawing.Bitmap]::new(2,1)
    try {
        $bitmap.SetPixel(0,0,[Drawing.Color]::Red)
        $bitmap.SetPixel(1,0,[Drawing.Color]::Lime)
        $bitmap.Save($left,[Drawing.Imaging.ImageFormat]::Png)
        $bitmap.SetPixel(0,0,[Drawing.Color]::Blue)
        $bitmap.SetPixel(1,0,[Drawing.Color]::Blue)
        $bitmap.Save($right,[Drawing.Imaging.ImageFormat]::Png)
    } finally { $bitmap.Dispose() }
    $alias = './left/tile.png'
    if ([IO.DriveInfo]::new([IO.Path]::GetPathRoot($source)).DriveFormat -eq 'NTFS') {
        $alias = 'alias.png'
        $null = New-Item -ItemType HardLink -Path "$source\$alias" -Target $left
        Write-Output 'Checking source identity through an NTFS hard link'
    }
    $hdr = '#?RADIANCE','FORMAT=32-bit_rle_rgbe','','-Y 1 +X 2','~~~~~~~~' -join [char]10
    Set-Content -LiteralPath $sky -Encoding Ascii -NoNewline -Value $hdr
    # Mono 16-bit PCM at 48 kHz, 0.01 s of silence.
    $writer = [IO.BinaryWriter]::new([IO.File]::Open($wave,[IO.FileMode]::CreateNew))
    try {
        $writer.Write([Text.Encoding]::ASCII.GetBytes('RIFF'))
        $writer.Write([int]996)
        $writer.Write([Text.Encoding]::ASCII.GetBytes('WAVEfmt '))
        $writer.Write([int]16)
        $writer.Write([int16]1)
        $writer.Write([int16]1)
        $writer.Write([int]48000)
        $writer.Write([int]96000)
        $writer.Write([int16]2)
        $writer.Write([int16]16)
        $writer.Write([Text.Encoding]::ASCII.GetBytes('data'))
        $writer.Write([int]960)
        $writer.Write([byte[]]::new(960))
    } finally { $writer.Dispose() }
    $scene = @'
{"version":1,"dimension":"2D","style":"clean","duration":1,"environment":{"sky":"sky.hdr","shadows":false},
 "physics":{"hz":4,"gravity":[0,0,0],"damping":0},"audio":[{"path":"silence.wav","duration":0.01}],
 "materials":[{"id":8,"albedo":"left/tile.png","normal":"right/tile.png","orm":"left/tile.png","emissive":"right/tile.png"}],
 "spriteClips":[{"id":7,"columns":2,"fps":100,"frames":[{"ticks":29},{"cell":1}]}],
 "entities":[{"id":1,"shape":"sprite","path":"left/tile.png","spriteClip":7,"color":[1,1,1],"size":[2,2,1],
              "body":"dynamic","position":[-5,0,0],"velocity":[20,0,0]},
             {"id":2,"shape":"sprite","path":"right/tile.png","color":[1,1,1],"position":[5,0,0],"size":[2,2,1],
              "keys":[{"time":0,"position":[5,0,0],"size":[2,2,1]},{"time":0.28,"cut":true,"position":[5,2,0],"size":[2,2,1]}]},
             {"id":3,"shape":"sprite","path":"./left/tile.png","enabled":false}]}
'@
    $scene = $scene.Replace('./left/tile.png',$alias)
    Set-Content -LiteralPath $inputScene -Encoding Ascii -Value $scene
    # Generate references while the authoring folder is still available.
    $playback = (Invoke-PlayerCheck $console @('schema')).playback
    Assert-Player (($playback.modes -join ',') -ceq 'simulation,sequence' -and
        $playback.defaultMode -ceq 'simulation' -and $playback.startOptions.simulation -ceq '--ticks' -and
        $playback.startOptions.sequence -ceq '--time' -and $playback.player -ceq 'MeridianPlayer.exe' -and
        $playback.snapshot -ceq '--snapshot') 'Playback schema differs from the launch contract'
    $stepped = "$source\stepped.meridian"
    $null = Invoke-PlayerCheck $console @('step',$inputScene,'1','--out',$stepped)
    $null = Invoke-PlayerCheck $console (@('render',$stepped,'--time','0.25','--out',"$root\pose.png") + $render)
    foreach ($time in '0.289999999','0.29') {
        $null = Invoke-PlayerCheck $console (@('render',$inputScene,'--time',$time,'--out',"$root\$time.png") + $render)
    }
    Test-Frame $player 'explicit' @($inputScene,'--mode','sequence','--time','0.29') "$root\0.29.png" 32 0x00ff00 19
    Test-Export "$root\sim" 'simulation'
    Test-Export "$root\seq" 'sequence'
    $savedHash = Get-PlayerDigest "$root\sim\main.meridian"
    $savedMode = Get-PlayerDigest "$root\sim\playback.txt"
    Invoke-PlayerCheck $console @('package',$inputScene,'--mode','sequence','--out',"$root\sim") -Reject -Reason 'exist'
    Assert-Player ((Get-PlayerDigest "$root\sim\main.meridian") -ceq $savedHash -and
        (Get-PlayerDigest "$root\sim\playback.txt") -ceq $savedMode) 'Existing package overwritten'
    $invalidExport = @('package',$inputScene,'--out',"$root\invalid")
    Invoke-PlayerCheck $console ($invalidExport + @('--mode','auto')) -Reject -Reason 'mode|simulation'
    Invoke-PlayerCheck $console ($invalidExport + @('--mode','simulation','--mode','sequence')) -Reject -Reason 'repeated|duplicate'
    Assert-Player (!(Test-Path -LiteralPath "$root\invalid")) 'Invalid options published a package'
    # A missing dependency on a disabled sprite must still prevent publication.
    $broken = "$source\broken.meridian"
    Set-Content -LiteralPath $broken -Encoding Ascii -Value ($scene.Replace($alias,'missing.png'))
    $before = @(Get-ChildItem -LiteralPath $root -Force).Count
    Invoke-PlayerCheck $console @('package',$broken,'--out',"$root\broken") -Reject -Reason 'missing\.png'
    Assert-Player (!(Test-Path -LiteralPath "$root\broken") -and @(Get-ChildItem -LiteralPath $root -Force).Count -eq $before) 'Partial package left behind'

    $sim = "$root\moved simulation"
    $seq = "$root\moved sequence"
    Assert-OwnedFolder $root $base
    Move-Item -LiteralPath "$root\sim" -Destination $sim
    Move-Item -LiteralPath "$root\seq" -Destination $seq
    Remove-Item -LiteralPath $source -Recurse -Force
    Assert-Player (!(Test-Path -LiteralPath $source)) 'Original project still available'
    Test-Frame "$sim\MeridianPlayer.exe" 'physics' @('--ticks','1') "$root\pose.png" 64 0xff0000 32
    Test-Frame "$seq\MeridianPlayer.exe" 'before' @('--time','0.289999999') "$root\0.289999999.png" 32 0xff0000 19
    Test-Frame "$seq\MeridianPlayer.exe" 'boundary' @('--time','0.29') "$root\0.29.png" 32 0x00ff00 19
    Test-Frame "$seq\MeridianPlayer.exe" 'override' @('--mode','simulation','--ticks','1') "$root\pose.png" 64 0xff0000 32
    $existing = Get-PlayerDigest "$root\physics.png"
    Invoke-PlayerCheck "$sim\MeridianPlayer.exe" @('--snapshot',"$root\physics.png",'--warp','--ticks','0') -Reject -Reason 'new|exist'
    Assert-Player ((Get-PlayerDigest "$root\physics.png") -ceq $existing) 'Existing snapshot overwritten'
    $blocked = "$root\blocked.png"
    $invalid = @('--snapshot',$blocked,'--warp')
    Invoke-PlayerCheck "$sim\MeridianPlayer.exe" ($invalid + @('--ticks','1.5')) -Reject -Reason 'number|integer'
    Invoke-PlayerCheck "$sim\MeridianPlayer.exe" ($invalid + @('--time','0')) -Reject -Reason 'sequence'
    Invoke-PlayerCheck "$seq\MeridianPlayer.exe" ($invalid + @('--ticks','0')) -Reject -Reason 'simulation'
    Invoke-PlayerCheck "$seq\MeridianPlayer.exe" ($invalid + @('--time','0.25','--ticks','1')) -Reject -Reason 'ticks'
    Invoke-PlayerCheck "$seq\MeridianPlayer.exe" ($invalid + @('--time','1.01')) -Reject -Reason 'length|duration'
    # Even a silent snapshot must reject an incomplete published project.
    Assert-OwnedFolder $seq $root
    $audio = Get-ChildItem -LiteralPath "$seq\assets" -Filter '*.wav' -File
    Move-Item -LiteralPath $audio.FullName -Destination "$root\missing.wav"
    Invoke-PlayerCheck "$seq\MeridianPlayer.exe" ($invalid + @('--time','0')) -Reject -Reason 'missing|\.wav'
    # The external PNG is real and owned. A general scene can reference it.
    $outside = '{"version":1,"dimension":"2D","entities":[{"id":1,"shape":"sprite","path":"../physics.png"}]}'
    Set-Content -LiteralPath "$sim\main.meridian" -Encoding Ascii -Value $outside
    $null = Invoke-PlayerCheck $console @('validate',"$sim\main.meridian")
    Invoke-PlayerCheck "$sim\MeridianPlayer.exe" ($invalid + @('--ticks','0')) -Reject -Reason 'assets'
    Assert-Player (!(Test-Path -LiteralPath $blocked)) 'Rejected snapshot left an output'
    Assert-Player ((Get-PlayerDigest $player) -ceq $playerHash -and (Get-PlayerDigest $console) -ceq $cliHash -and
        (Get-PlayerDigest "$bin\Meridian.exe") -ceq $hostHash) 'Binaries changed during acceptance'
} finally {
    Assert-OwnedFolder $root $base
    Remove-Item -LiteralPath $root -Recurse -Force
}
Write-Output "$checks checks passed across $calls launches"
