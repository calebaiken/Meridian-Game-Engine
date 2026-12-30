# Windows PowerShell 5.1. Use a trusted local build with its player and licenses.
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Cli)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$utf8 = [Text.UTF8Encoding]::new($false,$true)
$checks = $calls = 0

function Assert-Box([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message (line $($MyInvocation.ScriptLineNumber))" }
    $script:checks++
}

function Get-BoxHash([string]$Path) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        $stream = [IO.File]::OpenRead($Path)
        try { return [BitConverter]::ToString($hash.ComputeHash($stream)).Replace('-','') }
        finally { $stream.Dispose() }
    } finally { $hash.Dispose() }
}

function Assert-BoxTree([string]$Path,[string]$Parent) {
    $dir = Get-Item -LiteralPath $Path -Force
    if (!$dir.PSIsContainer -or $dir.FullName -ne $Path -or $dir.Parent.FullName -ne $Parent -or
        ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected box test directory' }
    foreach ($item in Get-ChildItem -LiteralPath $Path -Force) {
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Link in box test directory' }
        if ($item.PSIsContainer) { Assert-BoxTree $item.FullName $Path }
    }
}

function Invoke-Box([string[]]$Words, [string]$Player, [switch]$Reject) {
    if ($Player) {
        Assert-Box ($Words -contains '--snapshot' -and (Get-BoxHash $Player) -ceq $playerHash) 'Refusing an unverified or interactive player'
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
            throw "Timeout in box call $calls"
        }
        if (![Threading.Tasks.Task]::WaitAll([Threading.Tasks.Task[]]@($out,$err),2000)) { throw 'Box output streams did not close' }
        $status = $proc.ExitCode
        $stdout = $out.Result
        $stderr = $err.Result
    } finally { $proc.Dispose() }
    if ($Reject) {
        Assert-Box ($status -eq 1 -and !$stdout -and $stderr.Trim().Length -gt 0) "Expected rejection in box call $calls"
        $failure = ConvertFrom-Json -InputObject $stderr
        Assert-Box ($failure.ok -is [bool] -and !$failure.ok -and $failure.error.Length -gt 0) 'Invalid CLI error'
        return
    }
    Assert-Box ($status -eq 0 -and !$stderr) "Exit $status in box call $calls. $stderr"
    if ($Player) { return }
    $doc = ConvertFrom-Json -InputObject $stdout
    if ($Words[0] -eq 'step') {
        Assert-Box ($doc.version -eq 1 -and $doc.entities.Count -eq 3) 'Expected a scene on step stdout'
    } else {
        Assert-Box ($doc.ok -is [bool] -and $doc.ok) "Invalid CLI report in box call $calls"
    }
    return $doc
}

function Assert-Scale($Value,[single]$Expected) {
    # 0.05 may round-trip as its full binary32 expansion. Reject text and booleans.
    Assert-Box (($Value -is [decimal] -or $Value -is [double] -or $Value -is [int] -or
        $Value -is [long]) -and [single]$Value -eq $Expected) "Expected scale $Expected, got $Value"
}

function Assert-Taper($Entity,[string]$Face,[single]$Scale) {
    Assert-Box ($Entity.taper.face -ceq $Face) "Expected $Face, got $($Entity.taper.face)"
    Assert-Scale $Entity.taper.scale $Scale
}

function Save-BoxEdit([string]$Source,[string]$Tag,[string]$Json,[switch]$Reject) {
    $target = "$root\$Tag.meridian"
    $before = Get-BoxHash $Source
    [IO.File]::WriteAllText($edit,$Json,$utf8)
    $report = Invoke-Box @('patch',$Source,$edit,'--out',$target) -Reject:$Reject
    Assert-Box ((Get-BoxHash $Source) -ceq $before) "Patch changed the source in $Tag"
    if ($Reject) {
        Assert-Box (!(Test-Path -LiteralPath $target)) "Rejected $Tag created a file"
        return
    }
    Assert-Box ($report.output -ceq $target -and (Test-Path -LiteralPath $target -PathType Leaf)) "Patch $Tag did not save a new file"
    return $target
}

function Get-BoxFrame([string]$Path,[string]$Tag,[int]$Direction) {
    $png = "$root\$Tag.png"
    $report = Invoke-Box (@('render',$Path,'--out',$png) + $format)
    Assert-Box ($report.software -and $report.frames -eq 1) "Expected one WARP still for $Tag"
    $image = [Drawing.Bitmap]::new($png)
    try {
        Assert-Box ($image.Width -eq 128 -and $image.Height -eq 128 -and
            $image.RawFormat.Guid -eq [Drawing.Imaging.ImageFormat]::Png.Guid) "Bad $Tag frame"
        # At 16 px/m a quarter-scale top has half-width 8 at row 32
        # and 32 at row 96. Mirror for a tapered bottom.
        foreach ($y in 20,40,64,88,108) {
            $half = if (!$Direction) { 32 } else { 20 + $Direction * 0.375 * ($y + 0.5 - 64) }
            foreach ($offset in 4,15,24,36) {
                $red = $y -ge 32 -and $y -lt 96 -and $offset + 0.5 -lt $half
                $expected = if ($red) { 0xff0000 } else { 0 }
                foreach ($x in (63-$offset),(64+$offset)) {
                    $c = $image.GetPixel($x,$y)
                    Assert-Box ($c.A -eq 255 -and ($c.ToArgb() -band 0xffffff) -eq $expected) "$Tag at ($x,$y) expected red=$red, got $c"
                }
            }
        }
    } finally { $image.Dispose() }
    return Get-BoxHash $png
}

$console = (Get-Item -LiteralPath $Cli).FullName
if ($console -notmatch '^[A-Za-z]:\\.*\\meridian-cli\.exe$') { throw 'Supply a trusted local meridian-cli.exe' }
$bin = [IO.Path]::GetDirectoryName($console)
$player = "$bin\MeridianPlayer.exe"
$editor = "$bin\Meridian.exe"
foreach ($path in $console,$player,$editor) {
    $item = Get-Item -LiteralPath $path
    Assert-Box (!$item.PSIsContainer -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) 'Expected regular executables'
}
$cliHash = Get-BoxHash $console
$editorHash = Get-BoxHash $editor
$playerHash = Get-BoxHash $player
Write-Output "SHA256 launcher, editor and player $cliHash $editorHash $playerHash"
$leaf = 'Meridian box ' + [char]0x0394 + ' ' + [guid]::NewGuid().ToString('N')
$parent = Split-Path -Parent (Join-Path ([IO.Path]::GetTempPath()) $leaf)
$root = (New-Item -Path $parent -Name $leaf -ItemType Directory).FullName
try {
    Add-Type -AssemblyName System.Drawing
    $edit = "$root\edit.json"
    $legacy = "$root\legacy.meridian"
    $format = @('--warp','--width','128','--height','128')
    $schema = Invoke-Box @('schema')
    $faces = 'negativeX','positiveX','negativeY','positiveY','negativeZ','positiveZ'
    Assert-Box ($schema.boxTaper.faces -is [array] -and ($schema.boxTaper.faces -join ',') -ceq ($faces -join ',')) 'Unexpected taper face tokens'
    Assert-Scale $schema.boxTaper.minimumScale 0.05
    Assert-Scale $schema.boxTaper.maximumScale 1
    Assert-Taper $schema.entityDefaults 'positiveY' 1

    # An unlit card covers the procedural backdrop. A small off-axis support
    # under the removed corner tests whether physics keeps the full box collider.
    $objects = @'
[{"id":1,"material":1,"color":[1,0,0],"size":[4,2,4],"body":"dynamic","velocity":[0,-1,0],"restitution":0},
 {"id":2,"material":1,"color":[0,0,0],"position":[0,-3,0],"size":[12,1,12]},
 {"id":3,"material":1,"color":[0,0,0],"position":[1.5,-1.5,1.5],"size":[0.25,0.5,0.25],"body":"static","restitution":0}]
'@
    $scene = @'
{"version":1,"dimension":"3D","style":"clean","camera":{"view":"topDown","span":8,"position":[0,0,-12]},
 "environment":{"background":[0,0,0],"shadows":false},"materials":[{"id":1,"unlit":true}],
 "physics":{"gravity":[0,0,0],"damping":0,"hz":120},"entities":OBJECTS}
'@
    [IO.File]::WriteAllText($legacy,$scene.Replace('OBJECTS',$objects),$utf8)
    $legacyHash = Get-BoxHash $legacy
    $original = (Invoke-Box @('inspect',$legacy)).scene
    Assert-Taper $original.entities[0] 'positiveY' 1

    # Merge patch replaces the entities array. Supply the complete authored array.
    $changed = $objects.Replace('"id":1,','"id":1,"taper":{"face":"positiveZ","scale":0.25},')
    $tapered = Save-BoxEdit $legacy 'tapered' ('{"entities":'+$changed+'}')
    $taperHash = Get-BoxHash $tapered
    $disk = ConvertFrom-Json -InputObject ([IO.File]::ReadAllText($tapered,$utf8))
    Assert-Taper $disk.entities[0] 'positiveZ' 0.25
    Assert-Box (!$disk.entities[1].PSObject.Properties['taper']) 'Default taper serialized on the card'
    $undo = Save-BoxEdit $tapered 'restored' ('{"entities":'+$objects+'}')
    $disk = ConvertFrom-Json -InputObject ([IO.File]::ReadAllText($undo,$utf8))
    Assert-Box (!$disk.entities[0].PSObject.Properties['taper']) 'Undo retained a redundant taper'
    $restored = (Invoke-Box @('inspect',$undo)).scene
    Assert-Box ((ConvertTo-Json $original -Depth 24 -Compress) -ceq
        (ConvertTo-Json $restored -Depth 24 -Compress)) 'Merge undo changed the expanded scene'

    # JSON Patch sees expanded paths even on a compact scene.
    $guarded = @'
[{"op":"test","path":"/entities/0/id","value":1},
 {"op":"test","path":"/entities/0/taper","value":{"face":"positiveY","scale":1}},
 {"op":"replace","path":"/entities/0/taper/face","value":"negativeZ"},
 {"op":"replace","path":"/entities/0/taper/scale","value":0.25}]
'@
    $mirror = Save-BoxEdit $undo 'mirror' $guarded
    $mirrored = (Invoke-Box @('inspect',$mirror)).scene
    Assert-Taper $mirrored.entities[0] 'negativeZ' 0.25
    Save-BoxEdit $tapered 'stale' '[{"op":"replace","path":"/entities/0/taper/scale","value":0.5},{"op":"test","path":"/entities/0/id","value":9}]' -Reject
    [IO.File]::WriteAllText($edit,$guarded,$utf8)
    Invoke-Box @('patch',$legacy,$edit,'--out',$tapered) -Reject
    Assert-Box ((Get-BoxHash $tapered) -ceq $taperHash) 'Patch overwrote a prior revision'

    # Exercise every signed axis in all dimensions, including partial defaults.
    $matrix = @'
[{"id":1,"taper":{"face":"negativeX","scale":0.05}},
 {"id":2,"taper":{"face":"positiveX","scale":0.25}},
 {"id":3,"taper":{"face":"negativeY","scale":0.5}},
 {"id":4,"taper":{"scale":0.75}},
 {"id":5,"taper":{"face":"negativeZ","scale":1}},
 {"id":6,"taper":{"face":"positiveZ"}},
 {"id":7,"shape":"sphere","taper":{"face":"positiveY","scale":1}}]
'@
    $scales = 0.05,0.25,0.5,0.75,1,1
    foreach ($dimension in '2D','2.5D','3D') {
        $full = Save-BoxEdit $legacy $dimension ('{"dimension":"'+$dimension+'","entities":'+$matrix+'}')
        $saved = (Invoke-Box @('inspect',$full)).scene
        Assert-Box ($saved.dimension -ceq $dimension -and $saved.entities.Count -eq 7) "Lost $dimension entities"
        for ($i=0; $i -lt 6; $i++) { Assert-Taper $saved.entities[$i] $faces[$i] $scales[$i] }
        Assert-Taper $saved.entities[6] 'positiveY' 1
    }
    Write-Output 'Six taper faces survived compact saves in 2D, 2.5D and 3D. Guarded edit and merge undo passed.'

    $bad = 'null','[]','false','{"face":3}','{"face":"PositiveY"}','{"face":"up"}','{"axis":"X"}',
        '{"scale":"0.5"}','{"scale":false}','{"scale":null}','{"scale":0.049}','{"scale":1.001}'
    foreach ($value in $bad) {
        Save-BoxEdit $tapered 'invalid' ('[{"op":"replace","path":"/entities/0/taper","value":'+$value+'}]') -Reject
    }
    foreach ($shape in 'sphere','cylinder','plane') {
        Save-BoxEdit $tapered 'invalid' ('[{"op":"replace","path":"/entities/0/shape","value":"'+$shape+'"}]') -Reject
    }
    Save-BoxEdit $legacy 'invalid' '{"entities":[{"id":1,"shape":"sphere","taper":{"face":"negativeX"}}]}' -Reject

    # The support's top is y=-1.25. The box should stop near y=-0.25
    # instead of free flight to y=-0.75 over 90/120 s.
    $plainStep = (Invoke-Box @('step',$legacy,'90')).entities[0]
    $taperStep = (Invoke-Box @('step',$tapered,'90')).entities[0]
    Assert-Taper $taperStep 'positiveZ' 0.25
    Assert-Box ($plainStep.id -eq 1 -and $taperStep.id -eq 1 -and
        $plainStep.position[1] -gt -0.3 -and $plainStep.position[1] -lt -0.2 -and
        $plainStep.velocity[1] -eq 0) 'Box did not stop on the corner support'
    foreach ($key in 'position','velocity','rotation','angularVelocity') {
        Assert-Box ($plainStep.$key.Count -eq 3 -and $taperStep.$key.Count -eq 3) "Missing $key"
        for ($j=0; $j -lt 3; $j++) {
            Assert-Box ($plainStep.$key[$j] -eq $taperStep.$key[$j]) "Visual taper changed $key axis $j"
        }
    }
    Write-Output "Corner support stopped both shapes at y=$($plainStep.position[1]) with identical poses and velocities."

    $fullHash = Get-BoxFrame $legacy 'box' 0
    $frameHash = Get-BoxFrame $tapered 'toward' 1
    $mirrorHash = Get-BoxFrame $mirror 'away' -1
    $undoHash = Get-BoxFrame $undo 'undo' 0
    Assert-Box ($undoHash -ceq $fullHash -and $frameHash -cne $fullHash -and
        $frameHash -cne $mirrorHash -and $mirrorHash -cne $fullHash) 'Taper, mirror or undo produced the wrong frame'

    # Reuse the profile in XY. In 2.5D the 90-degree lens gives 16 px/m
    # at z=0. The thin box shifts each projected corner by at most 0.51 px
    # per axis, well inside the four-pixel margin around the probes.
    $upright = @'
{"version":1,"dimension":"DIM","style":"clean","camera":{"span":8,"fov":90,"position":[0,0,-4]},
 "environment":{"background":[0,0,0],"shadows":false},"materials":[{"id":1,"unlit":true}],
 "entities":[{"id":1,"material":1,"color":[0,0,0],"position":[0,0,1],"size":[12,12,0.125]},
 {"id":2,"material":1,"color":[1,0,0],"size":[4,4,0.125],"taper":{"scale":0.25}}]}
'@
    foreach ($dimension in '2D','2.5D') {
        $path = "$root\upright-$dimension.meridian"
        [IO.File]::WriteAllText($path,$upright.Replace('DIM',$dimension),$utf8)
        $null = Get-BoxFrame $path "upright-$dimension" 1
    }

    $standalone = "$root\standalone.png"
    Invoke-Box (@($tapered,'--snapshot',$standalone,'--ticks','0','--mute') + $format) -Player $player
    Assert-Box ((Get-BoxHash $standalone) -ceq $frameHash) 'Standalone player differs from CLI'
    $package = "$root\portable project"
    $published = Invoke-Box @('package',$tapered,'--out',$package)
    Assert-Box ($published.output -ceq $package -and $published.mode -ceq 'simulation' -and
        $published.assets -eq 0 -and $published.references -eq 0 -and $published.assetBytes -eq 0) 'Unexpected project report'
    Assert-BoxTree $package $root
    $main = "$package\main.meridian"
    $project = (Invoke-Box @('inspect',$main)).scene
    Assert-Taper $project.entities[0] 'positiveZ' 0.25
    $portable = "$root\portable.png"
    Invoke-Box (@('--snapshot',$portable,'--ticks','0','--mute') + $format) -Player "$package\MeridianPlayer.exe"
    Assert-Box ((Get-BoxHash $portable) -ceq $frameHash) 'Portable player differs from CLI'
    Assert-Box ((Get-BoxHash $legacy) -ceq $legacyHash -and (Get-BoxHash $tapered) -ceq $taperHash) 'Scene input changed'
    Assert-Box ((Get-BoxHash $console) -ceq $cliHash -and (Get-BoxHash $editor) -ceq $editorHash -and
        (Get-BoxHash $player) -ceq $playerHash) 'Build changed during test'
    Write-Output '240 silhouette probes passed in three dimensions. Both player snapshots matched the CLI PNG byte for byte.'
} finally {
    Assert-BoxTree $root $parent
    Remove-Item -LiteralPath $root -Recurse -Force
}
Write-Output "$checks box checks passed across $calls launches"
