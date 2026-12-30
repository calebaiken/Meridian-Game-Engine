# Windows PowerShell 5.1. Use a trusted local build with its player and licenses.
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Cli)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$utf8 = [Text.UTF8Encoding]::new($false,$true)
$checks = $calls = 0

function Assert-Detail([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message (line $($MyInvocation.ScriptLineNumber))" }
    $script:checks++
}

function Get-DetailHash([string]$Path) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        $stream = [IO.File]::OpenRead($Path)
        try { return [BitConverter]::ToString($hash.ComputeHash($stream)).Replace('-','') }
        finally { $stream.Dispose() }
    } finally { $hash.Dispose() }
}

function Assert-DetailTree([string]$Path,[string]$Parent) {
    $dir = Get-Item -LiteralPath $Path -Force
    if (!$dir.PSIsContainer -or $dir.FullName -ne $Path -or $dir.Parent.FullName -ne $Parent -or
        ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected detail test directory' }
    foreach ($item in Get-ChildItem -LiteralPath $Path -Force) {
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Link in detail test directory' }
        if ($item.PSIsContainer) { Assert-DetailTree $item.FullName $Path }
    }
}

function Invoke-Detail([string[]]$Words, [string]$Player, [switch]$Reject) {
    if ($Player) {
        Assert-Detail ($Words -contains '--snapshot' -and (Get-DetailHash $Player) -ceq $playerHash) 'Refusing an unverified or interactive player'
    }
    $proc = [Diagnostics.Process]::new()
    try {
        $info = $proc.StartInfo
        $info.FileName = if ($Player) { $Player } else { $console }
        $info.Arguments = '"' + ($Words -join '" "') + '"'
        $info.WorkingDirectory = $root
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
        $info.RedirectStandardOutput = $info.RedirectStandardError = $true
        $info.StandardOutputEncoding = $info.StandardErrorEncoding = $utf8
        [void]$proc.Start()
        $script:calls++
        $out = $proc.StandardOutput.ReadToEndAsync()
        $err = $proc.StandardError.ReadToEndAsync()
        if (!$proc.WaitForExit(20000)) {
            $proc.Kill()
            [void]$proc.WaitForExit(2000)
            throw "Timeout in detail call $calls"
        }
        if (![Threading.Tasks.Task]::WaitAll([Threading.Tasks.Task[]]@($out,$err),2000)) { throw 'Detail output streams did not close' }
        $status = $proc.ExitCode
        $stdout = $out.Result
        $stderr = $err.Result
    } finally { $proc.Dispose() }
    if ($Reject) {
        Assert-Detail ($status -eq 1 -and !$stdout -and $stderr.Trim().Length -gt 0) "Expected rejection in detail call $calls"
        $failure = ConvertFrom-Json -InputObject $stderr
        Assert-Detail ($failure.ok -is [bool] -and !$failure.ok -and $failure.error.Length -gt 0) 'Invalid CLI error'
        return
    }
    Assert-Detail ($status -eq 0 -and !$stderr) "Exit $status in detail call $calls. $stderr"
    if ($Player) { return }
    $doc = ConvertFrom-Json -InputObject $stdout
    Assert-Detail ($doc.ok -is [bool] -and $doc.ok) "Invalid CLI report in detail call $calls"
    return $doc
}

function Assert-Pixels($Value,[double]$Expected) {
    Assert-Detail (($Value -is [int] -or $Value -is [long] -or $Value -is [decimal] -or
        $Value -is [double]) -and [double]$Value -eq $Expected) "Expected detail $Expected, got $Value"
}

function Assert-Integer($Value,[int]$Expected,[string]$Field) {
    Assert-Detail (($Value -is [int] -or $Value -is [long]) -and $Value -eq $Expected) "$Field expected $Expected, got $Value"
}

function New-DetailScene([string]$Name,[string]$Text) {
    $file = "$root\$Name.meridian"
    [IO.File]::WriteAllText($file,$Text,$utf8)
    return $file
}

function Save-DetailEdit([string]$Source,[string]$Tag,[string]$Json,[switch]$Reject) {
    $target = "$root\$Tag.meridian"
    $before = Get-DetailHash $Source
    [IO.File]::WriteAllText($edit,$Json,$utf8)
    $report = Invoke-Detail @('patch',$Source,$edit,'--out',$target) -Reject:$Reject
    Assert-Detail ((Get-DetailHash $Source) -ceq $before) "Patch changed the source in $Tag"
    if ($Reject) {
        Assert-Detail (!(Test-Path -LiteralPath $target)) "Rejected $Tag created a file"
        return
    }
    Assert-Detail ($report.output -ceq $target -and (Test-Path -LiteralPath $target -PathType Leaf)) "Patch $Tag did not save a new file"
    return $target
}

function Get-DetailFrame([string]$Scene,[string]$Tag,[int]$Width,[int]$Height,[int]$Triangles,
                         [int[]]$Expected,[switch]$Panel,[switch]$Sun) {
    $file = "$root\$Tag.png"
    $report = Invoke-Detail @('render',$Scene,'--warp','--width',"$Width",'--height',"$Height",'--out',$file)
    Assert-Detail ($report.software -and $report.frames -eq 1) "$Tag expected a WARP still"
    $last = $report.lastFrame
    Assert-Integer $last.shadowDraws ([int]$Sun.IsPresent) "$Tag shadow draws"
    if ($Sun) { Assert-Integer $last.shadowSize 1024 "$Tag sun map size" }
    Assert-Integer $last.triangles $Triangles "$Tag triangles"
    $keys = 'meshes','clipped','saturated','minSegments','maxSegments'
    for ($i=0; $i -lt $keys.Length; $i++) {
        $key = $keys[$i]
        Assert-Integer $last.curves.$key $Expected[$i] "$Tag curves.$key"
    }
    $image = [Drawing.Bitmap]::new($file)
    try {
        Assert-Detail ($image.Width -eq $Width -and $image.Height -eq $Height -and
            $image.RawFormat.Guid -eq [Drawing.Imaging.ImageFormat]::Png.Guid) "$Tag invalid PNG"
        if ($Panel) {
            $y = [int]($Height/2)
            Assert-Detail (($image.GetPixel($Width/4,$y).ToArgb() -band 0xffffff) -eq 0x0000ff -and
                ($image.GetPixel($Width/2,$y).ToArgb() -band 0xffffff) -eq 0 -and
                ($image.GetPixel(3*$Width/4,$y).ToArgb() -band 0xffffff) -eq 0xff0000) "$Tag calibration colors or placement"
        }
    } finally { $image.Dispose() }
    if (!$Sun) { return Get-DetailHash $file }
}

$console = (Get-Item -LiteralPath $Cli).FullName
if ($console -notmatch '^[A-Za-z]:\\.*\\meridian-cli\.exe$') { throw 'Supply a trusted local meridian-cli.exe' }
$bin = [IO.Path]::GetDirectoryName($console)
$player = "$bin\MeridianPlayer.exe"
$editor = "$bin\Meridian.exe"
foreach ($path in $console,$player,$editor) {
    $item = Get-Item -LiteralPath $path
    Assert-Detail (!$item.PSIsContainer -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) 'Expected regular executables'
}
$cliHash = Get-DetailHash $console
$editorHash = Get-DetailHash $editor
$playerHash = Get-DetailHash $player
Write-Output "SHA256 launcher, editor and player $cliHash $editorHash $playerHash"
$leaf = 'Meridian detail ' + [char]0x0394 + ' ' + [guid]::NewGuid().ToString('N')
$parent = Split-Path -Parent (Join-Path ([IO.Path]::GetTempPath()) $leaf)
$root = (New-Item -Path $parent -Name $leaf -ItemType Directory).FullName
try {
    Add-Type -AssemblyName System.Drawing
    $edit = "$root\edit.json"
    $schema = Invoke-Detail @('schema')
    $limits = $schema.curveDetail
    Assert-Pixels $limits.minimumPixels 0.125
    Assert-Pixels $limits.maximumPixels 16
    Assert-Pixels $limits.defaultPixels 0
    Assert-Pixels $schema.entityDefaults.detailPixels 0
    Assert-Integer $schema.entityDefaults.segments 32 'default segments'
    $levels = 6,8,12,16,20,24,32,40,48,64,96,128
    Assert-Detail ($limits.levels -is [array] -and $limits.levels.Length -eq $levels.Length) 'Missing detail levels'
    for ($i=0; $i -lt $levels.Length; $i++) { Assert-Integer $limits.levels[$i] $levels[$i] "level $i" }

    # Version 1 without detailPixels. Odd fixed segment counts intentionally
    # lie between automatic levels. The black ground covers the whole frame.
    $panel = @'
{"version":1,"dimension":"3D","style":"clean","camera":{"view":"topDown","span":8,"position":[0,0,-12]},
 "environment":{"shadows":false,"background":[0,0,0]},"materials":[{"id":1,"unlit":true}],
 "entities":[{"id":1,"size":[18,1,10],"position":[0,-4,0],"material":1,"color":[0,0,0]},
 {"id":2,"shape":"cylinder","segments":9,"position":[-4,0,0],"size":[4,4,4],"material":1,"color":[0,0,1]},
 {"id":3,"shape":"sphere","segments":7,"position":[4,0,0],"size":[4,4,4],"material":1,"color":[1,0,0]}]}
'@
    $legacy = New-DetailScene 'legacy' $panel
    $legacyHash = Get-DetailHash $legacy
    $expanded = (Invoke-Detail @('inspect',$legacy)).scene
    Assert-Integer $expanded.version 1 'legacy version'
    foreach ($entity in $expanded.entities) { Assert-Pixels $entity.detailPixels 0 }
    $enable = @'
[{"op":"test","path":"/entities/1/id","value":2},
 {"op":"test","path":"/entities/1/detailPixels","value":0},
 {"op":"test","path":"/entities/2/segments","value":7},
 {"op":"replace","path":"/entities/1/detailPixels","value":1},
 {"op":"replace","path":"/entities/2/detailPixels","value":1}]
'@
    $adaptive = Save-DetailEdit $legacy 'adaptive' $enable
    $adaptiveHash = Get-DetailHash $adaptive
    $disk = ConvertFrom-Json -InputObject ([IO.File]::ReadAllText($adaptive,$utf8))
    Assert-Integer $disk.version 1 'adaptive version'
    Assert-Detail (!$disk.entities[0].PSObject.Properties['detailPixels']) 'Fixed object retained a redundant detail budget'
    Assert-Integer $disk.entities[1].segments 9 'authored cylinder'
    Assert-Integer $disk.entities[2].segments 7 'authored sphere'
    Assert-Pixels $disk.entities[1].detailPixels 1
    Assert-Pixels $disk.entities[2].detailPixels 1
    Assert-Integer (Invoke-Detail @('validate',$adaptive)).entityCount 3 'valid objects'
    $disable = @'
[{"op":"replace","path":"/entities/1/detailPixels","value":0},
 {"op":"remove","path":"/entities/2/detailPixels"}]
'@
    $undo = Save-DetailEdit $adaptive 'undo' $disable
    $saved = ConvertFrom-Json -InputObject ([IO.File]::ReadAllText($undo,$utf8))
    foreach ($entity in $saved.entities) {
        Assert-Detail (!$entity.PSObject.Properties['detailPixels']) 'Compact save retained a default detail budget'
    }
    $restored = (Invoke-Detail @('inspect',$undo)).scene
    Assert-Detail ((ConvertTo-Json $restored -Depth 24 -Compress) -ceq
        (ConvertTo-Json $expanded -Depth 24 -Compress)) 'Disabling automatic detail changed the authored scene'
    Invoke-Detail @('patch',$adaptive,$edit,'--out',$legacy) -Reject
    Assert-Detail ((Get-DetailHash $legacy) -ceq $legacyHash) 'Patch overwrote the original'
    Save-DetailEdit $adaptive 'stale' $enable -Reject
    foreach ($value in '-1','0.124','16.01','"1"','false','null','[]') {
        Save-DetailEdit $adaptive 'bad' ('[{"op":"replace","path":"/entities/1/detailPixels","value":'+$value+'}]') -Reject
    }
    foreach ($value in '5','129','6.5','"8"') {
        Save-DetailEdit $adaptive 'bad' ('[{"op":"replace","path":"/entities/2/segments","value":'+$value+'}]') -Reject
    }
    Save-DetailEdit $legacy 'bad' '[{"op":"replace","path":"/entities/0/detailPixels","value":1}]' -Reject
    Save-DetailEdit $adaptive 'bad' '[{"op":"replace","path":"/entities/1/shape","value":"plane"}]' -Reject
    Save-DetailEdit $legacy 'bad' '[{"op":"add","path":"/entities/1/detailpixels","value":1}]' -Reject
    Write-Output 'Version 1 defaults, compact round trip, patch guards and validation passed.'

    # n cylinder segments give 4n triangles, a sphere has 2n(ceil(n/2)-1).
    # Include the twelve ground triangles in every panel total.
    $none = 0,0,0,0,0
    $original = Get-DetailFrame $legacy 'legacy' 256 128 90 $none -Panel
    $unchanged = Get-DetailFrame $undo 'undo' 256 128 90 $none -Panel
    Assert-Detail ($original -ceq $unchanged) 'Returning to fixed detail changed pixels'

    # Match a relocated package against independently fixed meshes at three
    # projected radii. Run the packaged player with no explicit scene argument.
    $stage = "$root\stage"
    $project = "$root\moved project"
    $package = Invoke-Detail @('package',$adaptive,'--out',$stage)
    Assert-Detail ($package.mode -ceq 'simulation' -and $package.output -ceq $stage -and
        $package.assets -eq 0 -and $package.references -eq 0) 'Unexpected package report'
    Assert-DetailTree $stage $root
    Assert-Detail ([IO.Path]::GetDirectoryName($project) -ceq $root -and
        !(Test-Path -LiteralPath $project)) 'Unexpected relocation destination'
    Move-Item -LiteralPath $stage -Destination $project
    Assert-DetailTree $project $root
    Assert-Detail (!(Test-Path -LiteralPath $stage)) 'Old package location remains accessible'
    $main = "$project\main.meridian"
    $packageHash = Get-DetailHash $main
    $portable = (Invoke-Detail @('inspect',$main)).scene
    Assert-Pixels $portable.entities[1].detailPixels 1
    Assert-Pixels $portable.entities[2].detailPixels 1
    Assert-Integer $portable.entities[1].segments 9 'portable cylinder'
    Assert-Integer $portable.entities[2].segments 7 'portable sphere'

    # Height, cylinder n, sphere n, total triangles. At span 8 each radius
    # is one quarter of the output height. The pixel budget is one.
    foreach ($row in @(64,12,16,284),@(128,16,20,436),@(256,20,32,1052)) {
        $h,$c,$s,$triangles = $row
        $w = 2*$h
        $fixedJson = $panel.Replace('"segments":9',('"segments":'+$c)).Replace('"segments":7',('"segments":'+$s))
        $fixed = New-DetailScene "fixed-$h" $fixedJson
        $control = Get-DetailFrame $fixed "fixed-$h" $w $h $triangles $none -Panel
        $actual = Get-DetailFrame $adaptive "auto-$h" $w $h $triangles @(2,0,0,$c,$s) -Panel
        Assert-Detail ($control -ceq $actual) "Adaptive and fixed output differ at height $h"
        if ($h -eq 128) { Assert-Detail ($actual -cne $original) 'Adaptive detail retained the coarse mesh' }
        $png = "$root\portable-$h.png"
        $options = @('--ticks','0','--mute','--warp','--width',"$w",'--height',"$h")
        Invoke-Detail (@('--snapshot',$png) + $options) -Player "$project\MeridianPlayer.exe"
        Assert-Detail ((Get-DetailHash $png) -ceq $control) "Relocated player mismatch at height $h"
        if ($h -eq 128) {
            $direct = "$root\explicit.png"
            Invoke-Detail (@($adaptive,'--snapshot',$direct) + $options) -Player $player
            Assert-Detail ((Get-DetailHash $direct) -ceq $control) 'Explicit player mismatch'
        }
        Write-Output "Height $h, cylinder $c, sphere $s, $triangles triangles. Fixed, adaptive and packaged PNGs matched."
    }

    # A 32 px orthographic radius and a perspective sphere at four radii
    # from the eye both select 20 segments for the one-pixel budget.
    $single = @'
{"version":1,"dimension":"DIM","style":"clean","camera":{"view":"VIEW","position":[0,0,-4],"fov":90,"span":8},
 "environment":{"shadows":false},"materials":[{"id":1,"unlit":true}],
 "entities":[{"id":1,"shape":"sphere","size":[D,D,D],"detailPixels":1,"segments":8,"color":[1,0,0],"material":1}]}
'@
    foreach ($row in @('2D','free','4'),@('2.5D','isometric','4'),@('3D','free','2')) {
        $dim,$view,$diameter = $row
        $json = $single.Replace('DIM',$dim).Replace('VIEW',$view).Replace('[D,D,D]',"[$diameter,$diameter,$diameter]")
        $source = New-DetailScene "sphere-$dim" $json
        $control = New-DetailScene "reference-$dim" ($json.Replace('"detailPixels":1,"segments":8','"segments":20'))
        $a = Get-DetailFrame $source "sphere-$dim" 128 128 360 @(1,0,0,20,20)
        $b = Get-DetailFrame $control "reference-$dim" 128 128 360 $none
        Assert-Detail ($a -ceq $b) "$dim $view sphere differs from the fixed 20-segment mesh"
        if ($dim -eq '3D') {
            # Counters only. At 90 degrees and distance 4, the sun covers
            # 12 world units. Its 85.33-texel radius needs 32 segments.
            # The same sphere must count once and use 32 in the camera too.
            $caster = New-DetailScene 'sun' ($json.Replace('"shadows":false','"shadows":true'))
            Get-DetailFrame $caster 'sun' 128 128 960 @(1,0,0,32,32) -Sun
        }
    }

    # A lateral crop alone is not depth clipping. The 256 px radius sphere
    # exceeds 0.125 px even at 128 segments. A second sphere straddles the
    # near plane. The small cylinder reaches the floor of six segments.
    $limitsScene = New-DetailScene 'limits' @'
{"version":1,"dimension":"3D","style":"clean","camera":{"view":"topDown","position":[0,0,-32],"span":8},
 "environment":{"shadows":false},"entities":[
 {"id":1,"shape":"sphere","position":[14,0,0],"size":[32,32,32],"segments":6,"detailPixels":0.125},
 {"id":2,"shape":"sphere","position":[-5,31,0],"size":[2,2,2],"detailPixels":16},
 {"id":3,"shape":"cylinder","position":[-3,0,0],"segments":128,"detailPixels":16},
 {"id":4,"shape":"sphere","position":[100,0,0],"detailPixels":1},
 {"id":5,"shape":"cylinder","enabled":false,"detailPixels":1}]}
'@
    $null = Get-DetailFrame $limitsScene 'warnings' 256 128 32280 @(3,1,1,6,128)
    $isolated = ConvertFrom-Json -InputObject ([IO.File]::ReadAllText($limitsScene,$utf8))
    $objects = $isolated.entities
    foreach ($row in @(0,'saturated',0,1),@(1,'clipped',1,0)) {
        $index,$tag,$clipped,$saturated = $row
        $isolated.entities = @($objects[$index])
        $one = New-DetailScene $tag (ConvertTo-Json $isolated -Depth 12 -Compress)
        $null = Get-DetailFrame $one $tag 256 128 16128 @(1,$clipped,$saturated,128,128)
    }
    Write-Output 'Separate clipped and saturated curves, six-segment floor and 128-segment cap verified.'
    Assert-Detail ((Get-DetailHash $legacy) -ceq $legacyHash -and (Get-DetailHash $adaptive) -ceq $adaptiveHash -and
        (Get-DetailHash $main) -ceq $packageHash) 'Rendering or playback changed an authored scene'
    Assert-Detail ((Get-DetailHash $console) -ceq $cliHash -and (Get-DetailHash $editor) -ceq $editorHash -and
        (Get-DetailHash $player) -ceq $playerHash) 'Build changed during acceptance'
} finally {
    Assert-DetailTree $root $parent
    Remove-Item -LiteralPath $root -Recurse -Force
}
Write-Output "$checks curve detail checks passed across $calls launches"
