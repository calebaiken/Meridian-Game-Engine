# Windows PowerShell 5.1. Use the console from a trusted local build or distribution.
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Cli)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$utf8 = [Text.UTF8Encoding]::new($false, $true)
$checks = $calls = 0
$codecMissing = ''

function Assert-Shutter([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message (line $($MyInvocation.ScriptLineNumber))" }
    $script:checks++
}

function Assert-Numbers($Row, [hashtable]$Expected) {
    # Windows PowerShell 5.1 parses decimal JSON literals as System.Decimal.
    foreach ($key in $Expected.Keys) {
        $value = $Row.$key
        Assert-Shutter (($value -is [int] -or $value -is [long] -or $value -is [double] -or $value -is [decimal]) -and
            $value -eq $Expected[$key]) "$key should be $($Expected[$key]), got $value in call $calls"
    }
}

function Get-ShutterHash([string]$Path) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        $stream = [IO.File]::OpenRead($Path)
        try { return [BitConverter]::ToString($hash.ComputeHash($stream)).Replace('-','') }
        finally { $stream.Dispose() }
    } finally { $hash.Dispose() }
}

function Invoke-Shutter([string[]]$Words, [switch]$Reject, [switch]$OptionalCodec) {
    $process = [Diagnostics.Process]::new()
    try {
        $info = $process.StartInfo
        $info.FileName = $console
        $info.WorkingDirectory = $root
        $info.Arguments = '"' + ($Words -join '" "') + '"'
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.RedirectStandardOutput = $info.RedirectStandardError = $true
        $info.StandardOutputEncoding = $info.StandardErrorEncoding = $utf8
        [void]$process.Start()
        $script:calls++
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(20000)) {
            $process.Kill()
            [void]$process.WaitForExit(2000)
            throw "Timeout during shutter call $calls"
        }
        if (![Threading.Tasks.Task]::WaitAll([Threading.Tasks.Task[]]@($stdout,$stderr),2000)) {
            throw 'Shutter output streams did not close'
        }
        $status = $process.ExitCode
        $outText = $stdout.Result
        $errText = $stderr.Result
    } finally { $process.Dispose() }
    if ($Reject -or ($OptionalCodec -and $status -ne 0)) {
        Assert-Shutter ($status -eq 1 -and !$outText -and $errText.Trim().Length -gt 0) "Expected rejection in call $calls"
        $doc = ConvertFrom-Json -InputObject $errText
        Assert-Shutter ($doc.ok -is [bool] -and !$doc.ok -and $doc.error.Length -gt 0) "Invalid CLI error in call $calls"
        if ($OptionalCodec) {
            Assert-Shutter ($doc.error -match '^(Configure|Add) (H\.264|AAC) .*\(0x(C00D5212|80040154)\)$') "Movie failed. $errText"
            $script:codecMissing = $doc.error
        } elseif ($doc.error -match 'H\.264|AAC|encoder') { throw "Invalid options reached the encoder. $errText" }
        return
    }
    Assert-Shutter ($status -eq 0 -and !$errText) "Exit $status in shutter call $calls. $errText"
    $doc = ConvertFrom-Json -InputObject $outText
    Assert-Shutter ($doc.ok -is [bool] -and $doc.ok) "Invalid CLI success in call $calls"
    return $doc
}

function New-Sweep([string]$Tag, [string]$Extra='', [string]$Actor='', [int]$Radius=3) {
    $path = "$root\$Tag.meridian"
    # Cover the procedural backdrop with an unlit black card under the sweep.
    $text = @'
{"version":1,"dimension":"3D","style":"clean","duration":0.25,
 "environment":{"shadows":false,"background":[0,0,0]},
 "camera":{"view":"topDown","position":[0,0,-12],"span":4},
 "materials":[{"id":1,"unlit":true}],
 "entities":[{"id":1,"material":1,"color":[1,0,0],"keys":[
 {"time":0,"position":[-RADIUS,0,0],"size":[1,1,2]},
 {"time":0.25,"position":[RADIUS,0,0],"size":[1,1,2]}]},
 {"id":3,"material":1,"color":[0,0,0],"position":[0,-2,0],"size":[12,1,8]}ACTOR]EXTRA}
'@
    $text = $text.Replace('RADIUS',[string]$Radius).Replace('ACTOR',$Actor).Replace('EXTRA',$Extra)
    [IO.File]::WriteAllText($path,$text,$utf8)
    return $path
}

function Assert-Exposure($Row, [int]$Samples, [double]$Degrees, [int]$Frames, [int]$Fps) {
    $count = if ($Degrees -eq 0) { 1 } else { $Samples }
    $bytes = if ($count -eq 1) { 0 } else { $Row.width * $Row.height * 16 }
    Assert-Shutter ($Row.software -and $Row.bytes -gt 0) "Expected WARP output in call $calls"
    Assert-Numbers $Row @{samples=$Samples; shutter=$Degrees; frames=$Frames; sampleFrames=($count*$Frames)}
    if ($Fps) { Assert-Numbers $Row @{fps=$Fps} }
    else { Assert-Shutter (!$Row.PSObject.Properties['fps']) 'Legacy still unexpectedly reported a frame rate' }
    Assert-Numbers $Row.lastFrame @{exposureSamples=$count; accumulationBytes=$bytes}
}

function Get-Sweep([string]$Tag,[string]$Scene,[string]$Time,[string[]]$Options,
                   [int]$Samples,[double]$Degrees,[int]$Fps,[int]$Visible=2) {
    $path = "$root\$Tag.png"
    $report = Invoke-Shutter (@('render',$Scene,'--out',$path,'--warp','--width','128','--height','64','--time',$Time) + $Options)
    Assert-Exposure $report $Samples $Degrees 1 $Fps
    Assert-Numbers $report @{time=[double]$Time; width=128; height=64; bytes=([IO.FileInfo]::new($path).Length)}
    Assert-Numbers $report.lastFrame @{visible=$Visible}
    if ($Visible -eq 1) { Assert-Numbers $report.lastFrame @{culled=1} }
    return $path
}

# Each probe lies well inside or outside the box. Linear red fractions of
# 1, 1/2 and 1/4 become sRGB display levels 255, 188 and 137 respectively.
function Assert-Bands([string]$Path, [int[]]$Lit, [int]$Code) {
    $image = [Drawing.Bitmap]::new($Path)
    try {
        Assert-Shutter ($image.Width -eq 128 -and $image.Height -eq 64) 'Unexpected sweep dimensions'
        foreach ($x in 20,31,46,64,82,97,108) {
            $expected = if ($Lit -contains $x) { $Code } else { 0 }
            $c = $image.GetPixel($x,32)
            Assert-Shutter ($c.R -eq $expected -and !$c.G -and !$c.B -and $c.A -eq 255) "$([IO.Path]::GetFileName($Path)) column $x expected red $expected, got $c"
        }
    } finally { $image.Dispose() }
}

function Write-ShutterWave([string]$Path) {
    # One quarter-second of 48 kHz mono PCM16, with a short pulse at 1/8 s.
    $writer = [IO.BinaryWriter]::new([IO.File]::Open($Path,[IO.FileMode]::CreateNew))
    try {
        $writer.Write([Text.Encoding]::ASCII.GetBytes('RIFF'))
        $writer.Write([int]24036)
        $writer.Write([Text.Encoding]::ASCII.GetBytes('WAVEfmt '))
        $writer.Write([int]16)
        $writer.Write([int16]1)
        $writer.Write([int16]1)
        $writer.Write([int]48000)
        $writer.Write([int]96000)
        $writer.Write([int16]2)
        $writer.Write([int16]16)
        $writer.Write([Text.Encoding]::ASCII.GetBytes('data'))
        $writer.Write([int]24000)
        $data = [byte[]]::new(24000)
        for ($i=12001; $i -lt 12193; $i+=2) { $data[$i] = 48 }
        $writer.Write($data)
    } finally { $writer.Dispose() }
}

# Inspect this fixture's tiny Media Foundation MP4 sample and time tables.
function Read-Word([byte[]]$Data,[int]$Offset) {
    return [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($Data,$Offset))
}

function Find-MovieBox([byte[]]$Data,$Parent,[string]$Name) {
    $at = $Parent.Start
    while ($at -lt $Parent.End) {
        if ($at + 8 -gt $Parent.End) { throw 'Truncated MP4 box' }
        $size = Read-Word $Data $at
        $tag = [Text.Encoding]::ASCII.GetString($Data,$at+4,4)
        $payload = $at + 8
        if ($size -eq 1) {
            $size = [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt64($Data,$payload))
            $payload += 8
        } elseif (!$size) { $size = $Parent.End - $at }
        if ($size -lt ($payload - $at) -or $size -gt ($Parent.End - $at)) { throw "Invalid $tag extent" }
        $at += $size
        if ($tag -ceq $Name) { [pscustomobject]@{Start=$payload; End=$at} }
    }
}

function Get-MovieClock([string]$Path) {
    $data = [IO.File]::ReadAllBytes($Path)
    $top = @{Start=0; End=$data.Length}
    $movie = Find-MovieBox $data $top 'moov'
    $tracks = @(Find-MovieBox $data $movie 'trak')
    Assert-Shutter ($tracks.Count -eq 2) 'Movie requires video and audio'
    $clocks = @{}
    foreach ($track in $tracks) {
        $media = Find-MovieBox $data $track 'mdia'
        $head = Find-MovieBox $data $media 'mdhd'
        $skip = if ($data[$head.Start]) { 20 } else { 12 }
        $hz = Read-Word $data ($head.Start+$skip)
        $info = Find-MovieBox $data $media 'minf'
        $table = Find-MovieBox $data $info 'stbl'
        $desc = Find-MovieBox $data $table 'stsd'
        $codec = [Text.Encoding]::ASCII.GetString($data,$desc.Start+12,4)
        $sizes = Find-MovieBox $data $table 'stsz'
        $count = Read-Word $data ($sizes.Start+8)
        $times = Find-MovieBox $data $table 'stts'
        $rows = Read-Word $data ($times.Start+4)
        Assert-Shutter ($hz -gt 0 -and $count -gt 0 -and $rows -gt 0 -and
            ($times.Start + 8 + 8*$rows) -eq $times.End) "Invalid $codec clock table"
        $samples = $units = 0
        for ($pos=$times.Start+8; $pos -lt $times.End; $pos+=8) {
            $n = Read-Word $data $pos
            $dt = Read-Word $data ($pos+4)
            if ($n -lt 1 -or $dt -lt 1) { throw "Invalid $codec duration" }
            $samples += $n
            $units += $n * $dt
        }
        Assert-Shutter ($samples -eq $count) "Inconsistent $codec timing and sample counts"
        if ($codec -ceq 'avc1') {
            Assert-Shutter ($count -eq 6 -and [Math]::Abs($units-0.25*$hz) -le 1) 'Expected six video frames covering 0.25 s'
        }
        $clock = [Convert]::ToBase64String($data,$times.Start,$times.End-$times.Start)
        if ($codec -ceq 'mp4a') {
            $clock += [Convert]::ToBase64String($data,$sizes.Start,$sizes.End-$sizes.Start)
        }
        $clocks[$codec] = "$hz/$clock"
    }
    Assert-Shutter ($clocks.ContainsKey('avc1') -and $clocks.ContainsKey('mp4a')) 'Missing H.264 or AAC'
    return $clocks
}

function Test-ShutterMovies {
    $wave = "$root\pulse.wav"
    Write-ShutterWave $wave
    $source = New-Sweep 'clip' ',"audio":[{"path":"pulse.wav","duration":0.25}]'
    $sceneHash = Get-ShutterHash $source
    $waveHash = Get-ShutterHash $wave
    $clock = $null
    foreach ($mode in 'legacy','off','active') {
        $name = "$root\$mode.mp4"
        $words = @('movie',$source,'--width','320','--height','180','--fps','24','--warp','--out',$name)
        $taps = 1
        $degrees = 180
        if ($mode -ne 'legacy') {
            $taps = 4
            if ($mode -eq 'off') { $degrees = 0 }
            $words += @('--samples','4','--shutter',[string]$degrees)
        }
        $before = @(Get-ChildItem -LiteralPath $root -Force).Count
        $report = Invoke-Shutter $words -OptionalCodec:($mode -eq 'legacy')
        $added = @(Get-ChildItem -LiteralPath $root -Force).Count - $before
        if ($codecMissing) {
            Assert-Shutter ($added -eq 0 -and !(Test-Path -LiteralPath $name)) 'Unavailable encoder left partial files'
            return
        }
        Assert-Shutter ($added -eq 1) "Unexpected $mode movie side files"
        Assert-Exposure $report $taps $degrees 6 24
        Assert-Numbers $report @{audioClips=1; width=320; height=180; bytes=([IO.FileInfo]::new($name).Length)}
        $actual = Get-MovieClock $name
        if (!$clock) { $clock = $actual }
        Assert-Shutter ($actual.avc1 -ceq $clock.avc1 -and $actual.mp4a -ceq $clock.mp4a) "Changed $mode track timing or AAC packet sizes"
    }
    Assert-Shutter ((Get-ShutterHash $source) -ceq $sceneHash -and (Get-ShutterHash $wave) -ceq $waveHash) 'Movie inputs changed'
    Write-Output 'Three H.264/AAC exports preserved six video samples, both timing tables and AAC packet sizes.'
}

function Test-ShutterErrors {
    $badOptions = @(
        @('--samples','0'), @('--samples','33'), @('--samples','1.5'), @('--samples'),
        @('--shutter','-0.1'), @('--shutter','360.1'), @('--shutter','nan'), @('--shutter','1e999'), @('--shutter'),
        @('--samples','1','--samples','2'), @('--shutter','0','--shutter','180'),
        @('--samples','2','--fps','0'), @('--shutter','90','--fps','241'),
        @('--samples','2','--fps','1.5'), @('--samples','2','--fps','24','--fps','24'))
    $before = @(Get-ChildItem -LiteralPath $root -Force).Count
    foreach ($command in 'render','movie') {
        $ext = if ($command -eq 'movie') { 'mp4' } else { 'png' }
        $output = "$root\blocked.$ext"
        $prefix = @($command,$base,'--warp','--width','128','--height','64','--out',$output)
        foreach ($options in $badOptions) {
            Invoke-Shutter ($prefix + $options) -Reject
        }
        if ($command -eq 'render') {
            Invoke-Shutter ($prefix + @('--fps','24')) -Reject
            Invoke-Shutter ($prefix + @('--time','0.3')) -Reject
            Invoke-Shutter ($prefix + @('--time','0.3','--samples','2')) -Reject
        } else {
            Invoke-Shutter ($prefix + @('--time','0.125','--samples','4')) -Reject
        }
        Assert-Shutter (!(Test-Path -LiteralPath $output)) "Bad $command options wrote an output"
        [IO.File]::WriteAllText($output,'keep',$utf8)
        Invoke-Shutter ($prefix + @('--samples','4','--shutter','90')) -Reject
        Assert-Shutter ([IO.File]::ReadAllText($output,$utf8) -ceq 'keep') "$command overwrote existing output"
    }
    Assert-Shutter (@(Get-ChildItem -LiteralPath $root -Force).Count -eq $before+2) 'Rejected export left partial output'
}

$console = (Get-Item -LiteralPath $Cli).FullName
if ($console -notmatch '^[A-Za-z]:\\.*\\meridian-cli\.exe$') { throw 'Supply a trusted local meridian-cli.exe' }
$editor = Join-Path ([IO.Path]::GetDirectoryName($console)) 'Meridian.exe'
foreach ($file in $console,$editor) {
    $entry = Get-Item -LiteralPath $file
    Assert-Shutter (!$entry.PSIsContainer -and !($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) 'Expected regular files'
}
$cliHash = Get-ShutterHash $console
$editorHash = Get-ShutterHash $editor
Write-Output "SHA256 launcher and editor $cliHash $editorHash"
$leaf = 'Meridian shutter ' + [char]0x0394 + ' ' + [guid]::NewGuid().ToString('N')
$parent = Split-Path -Parent (Join-Path ([IO.Path]::GetTempPath()) $leaf)
$root = (New-Item -Path $parent -Name $leaf -ItemType Directory).FullName
try {
    Add-Type -AssemblyName System.Drawing
    $schema = Invoke-Shutter @('schema')
    Assert-Numbers $schema.shutter @{minSamples=1; maxSamples=32; defaultSamples=1; minDegrees=0; maxDegrees=360
        defaultDegrees=180; minFps=1; maxFps=240; defaultFps=24}
    $base = New-Sweep 'sweep'
    $baseHash = Get-ShutterHash $base
    $t = '0.125'
    $legacy = Get-Sweep 'legacy' $base $t @() 1 180 0
    Assert-Bands $legacy @(64) 255
    $single = Get-Sweep 'one' $base $t @('--samples','1','--shutter','360','--fps','4') 1 360 4
    $zero = Get-Sweep 'zero' $base $t @('--samples','32','--shutter','0') 32 0 24
    $singleDefault = Get-Sweep 'angle' $base $t @('--shutter','12.5') 1 12.5 24
    foreach ($path in $single,$zero,$singleDefault) {
        Assert-Shutter ((Get-ShutterHash $path) -ceq (Get-ShutterHash $legacy)) 'Disabled shutter changed the nominal frame'
    }
    Write-Output 'One sample and zero-degree exposure reproduced the legacy PNG byte for byte.'

    # The marker follows x = -3 + 6 u^2 (3 - 2u), u = time / 0.25.
    # World to screen is X = 64 + 16 x. Four full-frame taps at u =
    # 1/8, 3/8, 5/8, 7/8 have centers 20.125, 46.375, 81.625 and 107.875.
    $two = @('--samples','2','--fps','4','--shutter','360')
    $whole = Get-Sweep 'whole' $base $t $two 2 360 4
    Assert-Bands $whole @(31,97) 188
    $four = Get-Sweep 'quarter' $base $t @('--fps','4','--samples','4','--shutter','360') 4 360 4
    Assert-Bands $four @(20,46,82,108) 137
    $half = Get-Sweep 'half' $base $t @('--fps','4','--samples','2') 2 180 4
    Assert-Bands $half @(46,82) 188
    $short = Get-Sweep 'short' $base $t @('--samples','2','--fps','8','--shutter','360') 2 360 8
    Assert-Shutter ((Get-ShutterHash $short) -ceq (Get-ShutterHash $half)) 'Equivalent exposure durations differ'
    $low = Get-Sweep 'slow' $base $t @('--shutter','90','--fps','1','--samples','2') 2 90 1
    Assert-Shutter ((Get-ShutterHash $low) -ceq (Get-ShutterHash $whole)) 'Low FPS altered the exposure interval'
    $high = Get-Sweep 'fast' $base $t @('--samples','32','--shutter','0.5','--fps','240') 32 0.5 240
    Assert-Bands $high @(64) 255
    $wide = New-Sweep 'wide' -Radius 6
    $outside = Get-Sweep 'outside' $wide $t @('--samples','4','--fps','4','--shutter','360') 4 360 4 1
    Write-Output 'Linear red measured 188 at half coverage and 137 at quarter coverage. Geometry describes the last tap.'

    # Clip first, then redistribute both midpoints. A clamp per tap would leave
    # a different pattern. An exact incoming cut belongs to the right interval.
    $first = Get-Sweep 'start' $base '0' $two 2 360 4
    $last = Get-Sweep 'end' $base '0.25' $two 2 360 4
    Assert-Bands $first @(20,46) 188
    Assert-Bands $last @(82,108) 188
    $keys = ',"keys":[{"time":0,"camera":{"view":"topDown","span":4}},{"time":0.125,"camera":{"view":"topDown","span":4},"cut":true}]'
    $actor = ',{"id":2,"enabled":true,"keys":[{"time":0,"position":[20,0,0]},{"time":0.125,"position":[20,0,0],"cut":true}]}'
    $cameraCut = New-Sweep 'camera' $keys
    $entityCut = New-Sweep 'entity' -Actor $actor
    $inactive = New-Sweep 'disabled' -Actor ($actor.Replace('"enabled":true','"enabled":false'))
    $viewCut = New-Sweep 'switch' ($keys.Replace('"topDown","span":4},"cut":true','"isometric","span":4}'))
    foreach ($scene in $cameraCut,$entityCut,$viewCut) {
        $tag = [IO.Path]::GetFileNameWithoutExtension($scene)
        $options = $two + @('--view','topDown')
        $left = Get-Sweep "$tag-left" $scene '0.124999999' $options 2 360 4
        $right = Get-Sweep "$tag-right" $scene $t $options 2 360 4
        Assert-Shutter ((Get-ShutterHash $left) -ceq (Get-ShutterHash $first) -and
            (Get-ShutterHash $right) -ceq (Get-ShutterHash $last)) "Incorrect clipping around $tag cut"
    }
    $ignored = Get-Sweep 'ignored' $inactive $t $two 2 360 4
    Assert-Shutter ((Get-ShutterHash $ignored) -ceq (Get-ShutterHash $whole)) 'Disabled actor split the exposure'
    Write-Output 'Timeline ends, explicit camera cuts, view changes and enabled actor cuts clipped the exposure.'
    Test-ShutterErrors
    Test-ShutterMovies
    Assert-Shutter ((Get-ShutterHash $base) -ceq $baseHash) 'Authored scene changed'
    Assert-Shutter ((Get-ShutterHash $console) -ceq $cliHash -and (Get-ShutterHash $editor) -ceq $editorHash) 'Executables changed during test'
} finally {
    $folder = Get-Item -LiteralPath $root -Force
    if ($folder.FullName -ne $root -or $folder.Name -cne $leaf -or $folder.Parent.FullName -ne $parent -or
        ($folder.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected shutter scratch directory' }
    foreach ($entry in Get-ChildItem -LiteralPath $root -Force) {
        if ($entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected shutter scratch entry' }
        Remove-Item -LiteralPath $entry.FullName -Force
    }
    Remove-Item -LiteralPath $root
}
if ($codecMissing) { Write-Output "Shutter movie skipped, encoder unavailable - $codecMissing"; exit 77 }
Write-Output "$checks shutter checks passed across $calls launches"
