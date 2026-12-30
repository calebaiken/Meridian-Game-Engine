# Windows PowerShell 5.1. Pass a trusted local Meridian installation or build.
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Cli)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$utf8 = [Text.UTF8Encoding]::new($false, $true)
$checks = $calls = $pairs = 0
$codecMissing = ''

function Assert-View([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message (line $($MyInvocation.ScriptLineNumber))" }
    $script:checks++
}

function Get-ViewHash([string]$Path) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        $stream = [IO.File]::OpenRead($Path)
        try { return [BitConverter]::ToString($hash.ComputeHash($stream)).Replace('-','') }
        finally { $stream.Dispose() }
    } finally { $hash.Dispose() }
}

function Invoke-View([string[]]$Words, [switch]$Player, [switch]$Reject, [switch]$OptionalCodec) {
    $process = [Diagnostics.Process]::new()
    try {
        $info = $process.StartInfo
        $info.FileName = $console
        if ($Player) {
            Assert-View ($Words -contains '--snapshot' -and (Get-ViewHash $playerExe) -ceq $playerHash) 'Expected trusted snapshot player'
            $info.FileName = $playerExe
        }
        # All arguments come from this fixture and have no quotes or trailing separators.
        $info.Arguments = '"' + ($Words -join '" "') + '"'
        $info.WorkingDirectory = $root
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
        $info.RedirectStandardOutput = $info.RedirectStandardError = $true
        $info.StandardOutputEncoding = $info.StandardErrorEncoding = $utf8
        [void]$process.Start()
        $script:calls++
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(20000)) {
            $process.Kill()
            [void]$process.WaitForExit(2000)
            throw "Timeout in camera call $calls"
        }
        if (![Threading.Tasks.Task]::WaitAll([Threading.Tasks.Task[]]@($stdout,$stderr),2000)) {
            throw 'Timed out draining camera process output'
        }
        $status = $process.ExitCode
        $outText = $stdout.Result
        $errText = $stderr.Result
    } finally { $process.Dispose() }
    if ($Reject -or ($OptionalCodec -and $status -ne 0)) {
        Assert-View ($status -ne 0 -and !$outText -and $errText.Trim().Length -gt 0) "Expected rejection in camera call $calls"
        if (!$Player) {
            $errorDoc = ConvertFrom-Json -InputObject $errText
            Assert-View ($status -eq 1 -and $errorDoc.ok -eq $false -and $errorDoc.error.Length -gt 0) 'Expected CLI JSON error'
            if ($OptionalCodec) {
                Assert-View ($errorDoc.error -match '^(Configure|Add) H\.264 .*\(0x(C00D5212|80040154)\)$') "Movie failed. $errText"
                $script:codecMissing = $errorDoc.error
                return
            }
            if ($Words[0] -eq 'movie') {
                Assert-View ($errorDoc.error -match 'view|camera') 'Movie failed for a reason unrelated to the view'
            }
        }
        return
    }
    Assert-View ($status -eq 0 -and !$errText) "Exit $status in camera call $calls. $errText"
    if ($Player) { return }
    $doc = ConvertFrom-Json -InputObject $outText
    if ($Words[0] -eq 'new' -and $Words -notcontains '--out') {
        Assert-View ($doc.version -eq 1 -and !$doc.PSObject.Properties['ok']) 'Expected a scene on stdout'
    } else {
        Assert-View ($doc.ok -eq $true) 'Expected a CLI success report'
    }
    return $doc
}

function New-ViewPatch([string]$Source, [string]$Tag, [string]$Json) {
    $target = "$root\$Tag.meridian"
    [IO.File]::WriteAllText($edit, $Json, $utf8)
    $report = Invoke-View @('patch',$Source,$edit,'--out',$target)
    Assert-View ($report.output -ceq $target) "Incorrect patch output for $Tag"
    return $target
}

function Get-FramePair([string]$Scene, [string]$Tag, [string]$View, [string]$Time, [int[]]$Pixels) {
    $png = "$root\$Tag-cli.png"
    $snapshot = "$root\$Tag-player.png"
    $before = Get-ViewHash $Scene
    $common = @('--warp','--width','160','--height','80')
    if ($View) { $common += @('--view',$View) }
    if ($Time) { $common += @('--time',$Time) }
    $reference = Invoke-View (@('render',$Scene,'--out',$png) + $common)
    Assert-View ($reference.software -and $reference.frames -eq 1) "$Tag must be a single WARP frame"
    $play = @($Scene,'--snapshot',$snapshot,'--mute') + $common
    if ($Time) { $play += @('--mode','sequence') } else { $play += @('--ticks','0') }
    Invoke-View $play -Player
    $digest = Get-ViewHash $png
    Assert-View ($digest -ceq (Get-ViewHash $snapshot)) "$Tag player and CLI images differ"
    Assert-View ($before -ceq (Get-ViewHash $Scene)) "$Tag mutated the authored scene"
    if ($Pixels) {
        $image = [Drawing.Bitmap]::new($png)
        try {
            $red = $image.GetPixel($Pixels[0],$Pixels[1]).ToArgb() -band 0xffffff
            $blue = $image.GetPixel($Pixels[2],$Pixels[3]).ToArgb() -band 0xffffff
            Assert-View ($image.Width -eq 160 -and $image.Height -eq 80 -and
                $red -eq 0xff0000 -and $blue -eq 0x0000ff) ("{0} +X and +Z RGB were {1:X6} and {2:X6}" -f $Tag,$red,$blue)
        } finally { $image.Dispose() }
    }
    $script:pairs++
    return $digest
}

function Test-InvalidView([string]$Scene, [string[]]$Options, [string]$Dimension) {
    if ($Dimension) {
        Invoke-View (@('new',$Dimension,'--out',$blockedScene) + $Options) -Reject
    }
    $before = Get-ViewHash $Scene
    Invoke-View (@('render',$Scene,'--warp','--out',$blockedPng) + $Options) -Reject
    Invoke-View (@($Scene,'--snapshot',$blockedPng,'--mute','--warp') + $Options) -Player -Reject
    Assert-View (!(Test-Path -LiteralPath $blockedScene) -and !(Test-Path -LiteralPath $blockedPng) -and
        $before -ceq (Get-ViewHash $Scene)) "Rejected $Options wrote an output or changed the scene"
}

# Inspect the silent MP4 independently of the CLI frame count. This is not a decode.
function Read-ViewU32([byte[]]$Bytes, [int]$At) {
    return [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($Bytes,$At))
}

function Read-ViewBoxes([byte[]]$Bytes, [int]$At, [int]$End) {
    while ($At -lt $End) {
        if ($End - $At -lt 8) { throw 'Truncated movie box' }
        $size = Read-ViewU32 $Bytes $At
        $kind = [Text.Encoding]::ASCII.GetString($Bytes,$At + 4,4)
        $payload = $At + 8
        if ($size -eq 1) {
            $size = [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt64($Bytes,$payload))
            $payload += 8
        } elseif ($size -eq 0) { $size = $End - $At }
        if ($size -lt ($payload - $At) -or $size -gt ($End - $At)) { throw "Invalid $kind box size" }
        $At += $size
        [pscustomobject]@{Kind=$kind; Payload=$payload; End=$At}
    }
}

function Assert-ViewMovie([string]$File) {
    $bytes = [IO.File]::ReadAllBytes($File)
    $boxes = @(Read-ViewBoxes $bytes 0 $bytes.Length)
    $media = @($boxes | Where-Object Kind -eq 'mdat')
    Assert-View ($boxes[0].Kind -eq 'ftyp' -and $media.Count -eq 1) 'Expected one MP4 media block'
    foreach ($kind in 'moov','trak','mdia','minf','stbl') {
        $matched = @($boxes | Where-Object Kind -eq $kind)
        Assert-View ($matched.Count -eq 1) "Expected one $kind for silent video"
        $boxes = @(Read-ViewBoxes $bytes $matched[0].Payload $matched[0].End)
    }
    $desc = $boxes | Where-Object Kind -eq 'stsd'
    $sizes = $boxes | Where-Object Kind -eq 'stsz'
    Assert-View ([Text.Encoding]::ASCII.GetString($bytes,$desc.Payload + 12,4) -ceq 'avc1' -and
        (Read-ViewU32 $bytes ($sizes.Payload + 8)) -eq 6) 'Expected six H.264 video samples'
    $fixed = Read-ViewU32 $bytes ($sizes.Payload + 4)
    $total = 0
    for ($i = 0; $i -lt 6; $i++) {
        $size = if ($fixed) { $fixed } else { Read-ViewU32 $bytes ($sizes.Payload + 12 + 4*$i) }
        Assert-View ($size -gt 0) "Empty movie sample $i"
        $total += $size
    }
    Assert-View ($total -le ($media[0].End - $media[0].Payload)) 'Movie samples exceed the media block'
}

function Test-ViewMovie {
    # The final authored key is Free. Its frustum includes both markers. Top-down
    # spans only +/-4 m in Z and must cull the blue marker at +8 m throughout.
    $patch = @'
[{"op":"replace","path":"/duration","value":0.25},
 {"op":"replace","path":"/entities/1/position","value":[0,0,8]},
 {"op":"replace","path":"/keys","value":[
   {"time":0,"camera":{"view":"topDown","position":[0,0,-12],"fov":90,"span":8}},
   {"time":0.125,"camera":{"view":"free","position":[0,0,-12],"fov":90,"span":8}}]}]
'@
    $clip = New-ViewPatch $source 'clip' $patch
    $hash = Get-ViewHash $clip
    $path = "$root\camera.mp4"
    $format = @('--warp','--width','320','--height','180')
    $last = Invoke-View (@('render',$clip,'--time','0.20833333333333334','--out',"$root\last.png") + $format)
    Assert-View ($last.lastFrame.visible -eq 2 -and $last.lastFrame.culled -eq 0) 'Free reference must see both markers'
    $before = @(Get-ChildItem -LiteralPath $root -Force).Count
    $result = Invoke-View (@('movie',$clip,'--view','topDown','--fps','24','--out',$path) + $format) -OptionalCodec
    Assert-View ((Get-ViewHash $clip) -ceq $hash) 'Movie override changed the authored scene'
    $added = @(Get-ChildItem -LiteralPath $root -Force).Count - $before
    if ($codecMissing) {
        Assert-View ($added -eq 0 -and !(Test-Path -LiteralPath $path)) 'Unavailable encoder left partial files'
        return
    }
    Assert-View ($added -eq 1 -and $result.software -and $result.frames -eq 6 -and $result.fps -eq 24 -and
        $result.audioClips -eq 0 -and $result.bytes -eq [IO.FileInfo]::new($path).Length) 'Movie report inconsistent'
    Assert-View ($result.lastFrame.visible -eq 1 -and $result.lastFrame.culled -eq 1) 'Movie override did not survive the Free key'
    Assert-ViewMovie $path
    Write-Output "Movie contains six H.264 samples and $($result.bytes) bytes. The final view culled one marker."
}

$console = (Get-Item -LiteralPath $Cli).FullName
if ($console -notmatch '^[A-Za-z]:\\.*\\meridian-cli\.exe$') { throw 'Supply a trusted local meridian-cli.exe' }
$bin = [IO.Path]::GetDirectoryName($console)
$playerExe = "$bin\MeridianPlayer.exe"
foreach ($exe in $console,"$bin\Meridian.exe",$playerExe) {
    $item = Get-Item -LiteralPath $exe
    Assert-View (!$item.PSIsContainer -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) 'Expected adjacent regular executables'
}
$playerHash = Get-ViewHash $playerExe
$editorHash = Get-ViewHash "$bin\Meridian.exe"
Write-Output "SHA256 player $playerHash"
Write-Output "SHA256 editor $editorHash"
$leaf = 'Meridian camera ' + [char]0x0394 + ' ' + [guid]::NewGuid().ToString('N')
$parent = Split-Path -Parent (Join-Path ([IO.Path]::GetTempPath()) $leaf)
$root = (New-Item -Path $parent -Name $leaf -ItemType Directory).FullName
try {
    Add-Type -AssemblyName System.Drawing
    $edit = "$root\patch.json"
    $source = "$root\axis.meridian"
    $blockedScene = "$root\blocked.meridian"
    $blockedPng = "$root\blocked.png"
    $blockedMovie = "$root\blocked.mp4"
    $movie = @('--warp','--fps','1','--width','160','--height','80','--out',$blockedMovie)
    $schema = Invoke-View @('schema')
    Assert-View (($schema.views -join ',') -ceq 'free,isometric,topDown' -and
        $schema.sceneDefaults.camera.view -ceq 'free') 'Unexpected view contract'
    foreach ($view in 'free','isometric','topDown') {
        $direct = Invoke-View @('new','3D','--view',$view)
        $newFile = "$root\new-$view.meridian"
        $null = Invoke-View @('new','3D','--view',$view,'--out',$newFile)
        $saved = (Invoke-View @('inspect',$newFile)).scene
        Assert-View ($direct.camera.view -ceq $view -and $saved.camera.view -ceq $view -and
            $saved.dimension -ceq '3D') "$view was lost from new or inspect"
    }
    Assert-View ((Invoke-View @('new','2D','--view','free')).camera.view -ceq 'free') '2D Free unavailable'
    Assert-View ((Invoke-View @('new','2.5D','--view','isometric')).camera.view -ceq 'isometric') '2.5D isometric unavailable'
    $implicit = Invoke-View @('new','--view','topDown')
    Assert-View ($implicit.dimension -ceq '3D' -and $implicit.camera.view -ceq 'topDown') 'Missing dimension must default to 3D'
    $layerFile = "$root\new-layered.meridian"
    $null = Invoke-View @('new','2.5D','--out',$layerFile,'--view','isometric')
    $savedLayer = (Invoke-View @('inspect',$layerFile)).scene
    Assert-View ($savedLayer.dimension -ceq '2.5D' -and $savedLayer.camera.view -ceq 'isometric') 'Flag order changed the saved camera'

    # The two unlit markers lie two metres along +X (red) and +Z (blue).
    $fixture = @'
{"version":1,"dimension":"3D","style":"clean","duration":1,
 "environment":{"shadows":false,"background":[0,0,0]},
 "camera":{"position":[0,0,-12],"target":[0,0,0],"fov":90,"span":8},
 "materials":[{"id":1,"unlit":true}],"entities":[
  {"id":1,"position":[2,0,0],"material":1,"color":[1,0,0],"size":[1.5,1.5,1.5]},
  {"id":2,"position":[0,0,2],"material":1,"color":[0,0,1],"size":[1.5,1.5,1.5]}]}
'@
    [IO.File]::WriteAllText($source, $fixture, $utf8)
    Assert-View ((Invoke-View @('inspect',$source)).scene.camera.view -ceq 'free') 'Legacy camera changed'
    $iso = New-ViewPatch $source 'iso' '{"camera":{"view":"isometric"}}'
    $top = New-ViewPatch $source 'top' '{"camera":{"view":"topDown"}}'
    $topWide = New-ViewPatch $top 'wide' '{"camera":{"span":10}}'
    $orbit = (Invoke-View @('inspect',$iso)).scene.camera
    Assert-View ($orbit.view -ceq 'isometric' -and $orbit.position[2] -eq -12 -and
        $orbit.position[0] -eq 0 -and $orbit.position[1] -eq 0 -and $orbit.fov -eq 90 -and $orbit.span -eq 8) 'View patch replaced the stored orbit'

    # At 10 px/m the two isometric markers share column 80+20/sqrt(2).
    # Their row offsets are +20/sqrt(6) and -20/sqrt(6).
    $freeHash = Get-FramePair $source 'free' -Pixels @(86,40,80,40)
    $isoHash = Get-FramePair $iso 'iso' -Pixels @(94,48,94,32)
    $topHash = Get-FramePair $top 'top' -Pixels @(100,40,80,20)
    $wideHash = Get-FramePair $topWide 'wide' -Pixels @(96,40,80,24)
    Assert-View ($freeHash -cne $isoHash -and $freeHash -cne $topHash -and $isoHash -cne $topHash -and
        $wideHash -cne $topHash) 'Different cameras produced identical frames'
    Assert-View ((Get-FramePair $source 'override-iso' -View isometric) -ceq $isoHash) 'Isometric override disagrees with saved mode'
    Assert-View ((Get-FramePair $source 'override-top' -View topDown) -ceq $topHash) 'Top-down override disagrees with saved mode'
    Assert-View ((Get-FramePair $iso 'restore' -View free) -ceq $freeHash) 'Free did not restore the original orbit'
    # A vertical eye is valid for the fixed projection. Free needs horizontal separation.
    $vertical = New-ViewPatch $top 'vertical' '{"camera":{"position":[0,12,0]}}'
    Assert-View ((Get-FramePair $vertical 'vertical') -ceq $topHash) 'Vertical top-down projection changed'
    Test-InvalidView $vertical @('--view','free')

    # Omit the cut property deliberately. A projection change itself cuts at the incoming key.
    $keyPatch = @'
{"keys":[
 {"time":0,"camera":{"view":"isometric","position":[0,0,-12],"fov":90,"span":8}},
 {"time":0.5,"camera":{"view":"topDown","position":[0,0,-12],"fov":90,"span":10}}]}
'@
    $shot = New-ViewPatch $source 'shot' $keyPatch
    $track = (Invoke-View @('inspect',$shot)).scene
    Assert-View ($track.camera.view -ceq 'free' -and $track.keys.Count -eq 2 -and
        $track.keys[0].camera.view -ceq 'isometric' -and $track.keys[1].camera.view -ceq 'topDown') 'Camera keys lost during patch'
    Assert-View ((Get-FramePair $shot 'before' -Time '0.499999999') -ceq $isoHash) 'View changed before the incoming key'
    Assert-View ((Get-FramePair $shot 'edge' -Time '0.5') -ceq $wideHash) 'Incoming view did not start at its key'
    Assert-View ((Get-FramePair $shot 'held-cut' -View topDown -Time '0.25') -ceq $topHash) 'Override interpolated across a projection cut'
    Assert-View ((Get-FramePair $shot 'forced-free' -View free -Time '0.5') -ceq $freeHash) 'Key overrode the explicit Free view'

    # Recognized views survive dimension changes. Unsupported modes project like Free.
    foreach ($dimension in '2D','2.5D') {
        $base = New-ViewPatch $source $dimension ('{"dimension":"' + $dimension + '"}')
        $baseline = Get-FramePair $base "$dimension-free"
        $stored = if ($dimension -eq '2D') { 'isometric' } else { 'topDown' }
        $fallback = '{"camera":{"view":"' + $stored + '"},"keys":[{"time":0,"camera":{"view":"topDown","position":[0,0,-12],"fov":90,"span":8}}]}'
        $retained = New-ViewPatch $base "$dimension-stored" $fallback
        $parsed = (Invoke-View @('inspect',$retained)).scene
        Assert-View ($parsed.camera.view -ceq $stored -and $parsed.keys[0].camera.view -ceq 'topDown') "$dimension lost a recognized view"
        Assert-View ((Get-FramePair $retained "$dimension-default") -ceq $baseline) "$dimension stored view did not fall back"
        Assert-View ((Get-FramePair $retained "$dimension-key" -Time '0.25') -ceq $baseline) "$dimension key did not fall back"
        Test-InvalidView $base @('--view','topDown') $dimension
        if ($dimension -eq '2D') {
            Test-InvalidView $base @('--view','isometric') $dimension
            Invoke-View (@('movie',$base,'--view','isometric') + $movie) -Reject
            $flatShot = New-ViewPatch $base 'flat-shot' $keyPatch
            Assert-View ((Get-FramePair $flatShot 'flat-iso' -Time '0.25') -ceq $baseline) '2D isometric key did not fall back'
            $restored = New-ViewPatch $flatShot 'restore-shot' '{"dimension":"3D"}'
            Assert-View ((Get-FramePair $restored 'restored-iso' -Time '0.25') -ceq $isoHash) 'Returning to 3D lost a camera key'
        } else {
            # Layered +Z recedes. Its row is 40 + 40/sqrt(6), while +X stays in the same column and row.
            $layered = Get-FramePair $base 'layered' -View isometric -Pixels @(94,32,80,56)
            Assert-View ($layered -cne $baseline) 'Layered isometric remained Free'
        }
    }
    Test-InvalidView $source @('--view','topdown') '3D'
    Test-InvalidView $source @('--view') '3D'
    $repeated = @('--view','free','--view','isometric')
    Test-InvalidView $source $repeated '3D'
    Invoke-View (@('movie',$source) + $movie + $repeated) -Reject
    Assert-View (!(Test-Path -LiteralPath $blockedMovie)) 'Rejected view created a movie'
    $invalid = "$root\invalid.meridian"
    foreach ($fragment in '"camera":{"view":"TopDown"}','"keys":[{"time":0,"camera":{"view":1}}]') {
        [IO.File]::WriteAllText($invalid, ('{"version":1,"entities":[],' + $fragment + '}'), $utf8)
        Invoke-View @('inspect',$invalid) -Reject
    }
    $before = Get-ViewHash $shot
    foreach ($path in '/camera/view','/keys/1/camera/view') {
        foreach ($value in '"TopDown"','1','null') {
            $change = '[{"op":"replace","path":"' + $path + '","value":' + $value + '}]'
            [IO.File]::WriteAllText($edit, $change, $utf8)
            Invoke-View @('patch',$shot,$edit,'--out',$blockedScene) -Reject
            Assert-View (!(Test-Path -LiteralPath $blockedScene)) "Invalid $path created a scene"
        }
    }
    Assert-View ($before -ceq (Get-ViewHash $shot)) 'Rejected view edit changed the input'
    Test-ViewMovie
    Assert-View ($playerHash -ceq (Get-ViewHash $playerExe) -and $editorHash -ceq
        (Get-ViewHash "$bin\Meridian.exe")) 'Binaries changed during camera tests'
} finally {
    $folder = Get-Item -LiteralPath $root -Force
    if ($folder.FullName -ne $root -or $folder.Name -cne $leaf -or $folder.Parent.FullName -ne $parent -or
        ($folder.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected camera scratch directory' }
    foreach ($file in Get-ChildItem -LiteralPath $root -Force) {
        if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected camera scratch entry' }
        Remove-Item -LiteralPath $file.FullName -Force
    }
    Remove-Item -LiteralPath $root
}
if ($codecMissing) { Write-Output "Camera movie skipped, encoder unavailable - $codecMissing"; exit 77 }
Write-Output "$checks camera checks passed across $calls launches and $pairs WARP image pairs"
