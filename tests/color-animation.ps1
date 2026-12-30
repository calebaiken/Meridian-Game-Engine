# Windows PowerShell 5.1. Use a trusted local build with its player and licenses.
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Cli)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$utf8 = [Text.UTF8Encoding]::new($false,$true)
$checks = $calls = 0

function Assert-Color([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message (line $($MyInvocation.ScriptLineNumber))" }
    $script:checks++
}

function Get-ColorHash([string]$Path) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        $stream = [IO.File]::OpenRead($Path)
        try { return [BitConverter]::ToString($hash.ComputeHash($stream)).Replace('-','') }
        finally { $stream.Dispose() }
    } finally { $hash.Dispose() }
}

function Assert-ColorTree([string]$Path,[string]$Parent) {
    $dir = Get-Item -LiteralPath $Path -Force
    if (!$dir.PSIsContainer -or $dir.FullName -ne $Path -or $dir.Parent.FullName -ne $Parent -or
        ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected color test directory' }
    foreach ($item in Get-ChildItem -LiteralPath $Path -Force) {
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Link in color test directory' }
        if ($item.PSIsContainer) { Assert-ColorTree $item.FullName $Path }
    }
}

function Invoke-Color([string[]]$Words, [string]$Player, [switch]$Reject, [switch]$Required) {
    if ($Player) {
        Assert-Color ($Words -contains '--snapshot' -and (Get-ColorHash $Player) -ceq $playerHash) 'Refusing an unverified or interactive player'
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
            throw "Timeout in color call $calls"
        }
        if (![Threading.Tasks.Task]::WaitAll([Threading.Tasks.Task[]]@($out,$err),2000)) { throw 'Color output streams did not close' }
        $status = $proc.ExitCode
        $stdout = $out.Result
        $stderr = $err.Result
    } finally { $proc.Dispose() }
    if ($Reject) {
        Assert-Color ($status -eq 1 -and !$stdout -and $stderr.Trim().Length -gt 0) "Expected rejection in color call $calls"
        $failure = ConvertFrom-Json -InputObject $stderr
        Assert-Color ($failure.ok -is [bool] -and !$failure.ok -and $failure.error.Length -gt 0) 'Invalid CLI error'
        if ($Required) { Assert-Color ($failure.error -cmatch 'KHR_animation_pointer') 'Required pointer not diagnosed' }
        return
    }
    Assert-Color ($status -eq 0 -and !$stderr) "Exit $status in color call $calls. $stderr"
    if ($Player) { return }
    $doc = ConvertFrom-Json -InputObject $stdout
    Assert-Color ($doc.ok -is [bool] -and $doc.ok) "Invalid CLI report in color call $calls"
    return $doc
}

function New-ColorBytes([string]$Kind) {
    # glTF material 1 belongs to mesh part 0. The optional passive second part
    # makes emitting an unchanged material or confusing part and material visible.
    $index = if ($Kind -eq 'bad-index') { 2 } else { 1 }
    $base = "/materials/$index/pbrMetallicRoughness/"
    $pointer = @{path='pointer';extensions=@{KHR_animation_pointer=@{pointer=($base+'baseColorFactor')}}}
    $color = @{sampler=0;target=$pointer}
    $linear = @{input=1;output=2;interpolation='LINEAR'}
    $hold = @{input=1;output=2;interpolation='STEP'}
    $motion = @{input=3;output=4;interpolation='LINEAR'}
    $mixed = @{
        name='Mixed'; samplers=@($linear,$motion)
        channels=@($color,@{sampler=1;target=@{node=0;path='translation'}})
    }
    $doc = @{
        asset=@{version='2.0'}; scene=0; scenes=@(@{nodes=@(0)}); nodes=@(@{mesh=0})
        extensionsUsed=@('KHR_materials_unlit','KHR_animation_pointer')
        materials=@(
            @{name='Passive'}
            @{name='Calibration';doubleSided=$true;alphaMode='OPAQUE';extensions=@{KHR_materials_unlit=@{}}
              pbrMetallicRoughness=@{baseColorFactor=@(0.25,0.125,0.25,0.25);metallicFactor=0.25}}
        )
        meshes=@(@{primitives=@(@{attributes=@{POSITION=0};material=1})})
        animations=@(
            @{name='Ramp';channels=@($color);samplers=@($linear)}
            @{name='Hold';channels=@($color);samplers=@($hold)}
            $mixed
        )
        buffers=@(@{byteLength=144})
        bufferViews=@(
            @{buffer=0;byteOffset=0;byteLength=36}
            @{buffer=0;byteOffset=36;byteLength=12}
            @{buffer=0;byteOffset=48;byteLength=48}
            @{buffer=0;byteOffset=96;byteLength=8}
            @{buffer=0;byteOffset=104;byteLength=24}
            @{buffer=0;byteOffset=128;byteLength=8}
            @{buffer=0;byteOffset=136;byteLength=8}
        )
        accessors=@(
            @{bufferView=0;componentType=5126;type='VEC3';count=3;min=@(-1,-1,0);max=@(1,1,0)}
            @{bufferView=1;componentType=5126;type='SCALAR';count=3;min=@(0);max=@(1)}
            @{bufferView=2;componentType=5126;type='VEC4';count=3}
            @{bufferView=3;componentType=5126;type='SCALAR';count=2;min=@(0);max=@(2)}
            @{bufferView=4;componentType=5126;type='VEC3';count=2}
            @{bufferView=5;componentType=5126;type='SCALAR';count=2;min=@(0);max=@(6)}
            @{bufferView=6;componentType=5126;type='SCALAR';count=2}
        )
    }
    if ($Kind -in 'scalar','required-scalar') {
        # A skipped six-second channel must not extend the two-second mixed clip.
        $other = @{path='pointer';extensions=@{KHR_animation_pointer=@{pointer=($base+'metallicFactor')}}}
        $scalar = @{input=5;output=6;interpolation='LINEAR'}
        $mixed.samplers += $scalar
        $mixed.channels += @{sampler=2;target=$other}
        $doc.animations += @{name='Scalar';channels=@(@{sampler=0;target=$other});samplers=@($scalar)}
    }
    if ($Kind -in 'required-color','required-scalar') { $doc.extensionsRequired = @('KHR_animation_pointer') }
    if ($Kind -eq 'passive') { $doc.meshes[0].primitives += @{attributes=@{POSITION=0};material=0} }
    if ($Kind -eq 'bad-vector') { $doc.animations[0].samplers[0] = $motion }
    $values = @(
        -1,-1,0, 1,-1,0, 0,1,0
        0,0.5,1
        1,0,0,1, 0,1,0,0.75, 0,0,1,0.5
        0,2, 0,0,0, 1,0.5,0
        0,6, 0.25,0.75
    )
    $json = ConvertTo-Json -InputObject $doc -Compress -Depth 18
    while ($utf8.GetByteCount($json) % 4) { $json += ' ' }
    $text = $utf8.GetBytes($json)
    $stream = [IO.MemoryStream]::new()
    $writer = [IO.BinaryWriter]::new($stream)
    try {
        $writer.Write([uint32]0x46546c67)
        $writer.Write([uint32]2)
        $writer.Write([uint32](28+$text.Length+144))
        $writer.Write([uint32]$text.Length)
        $writer.Write([uint32]0x4e4f534a)
        $writer.Write($text)
        $writer.Write([uint32]144)
        $writer.Write([uint32]0x004e4942)
        foreach ($value in $values) { $writer.Write([single]$value) }
        Assert-Color ($stream.Length -eq 28+$text.Length+144) 'Incorrect GLB byte length'
        return ,$stream.ToArray()
    } finally { $writer.Dispose() }
}

function Assert-Count($Value,[int]$Expected,[string]$Label) {
    Assert-Color (($Value -is [int] -or $Value -is [long]) -and $Value -eq $Expected) "Expected $Label $Expected, got $Value"
}

function Assert-Scalar($Value,[double]$Expected,[string]$Label) {
    # Every expected value, including the time just before a STEP key, is
    # exactly representable in binary32. Windows PowerShell also returns Decimal.
    Assert-Color (($Value -is [decimal] -or $Value -is [double] -or $Value -is [long] -or
        $Value -is [int]) -and [double]$Value -eq $Expected) "Expected $Label $Expected, got $Value"
}

function Assert-Vector($Value,[double[]]$Expected,[string]$Label) {
    Assert-Color ($Value -is [array] -and $Value.Length -eq $Expected.Length) "Unexpected $Label length"
    for ($i=0; $i -lt $Expected.Length; $i++) { Assert-Scalar $Value[$i] $Expected[$i] "$Label axis $i" }
}

function Assert-Clip($Clip,[int]$Index,[string]$Name,[double]$Duration,[int]$Kept,[int]$Skipped,[int]$Colors) {
    Assert-Count $Clip.index $Index 'clip index'
    Assert-Color ($Clip.name -ceq $Name) "Missing $Name clip"
    Assert-Scalar $Clip.duration $Duration "$Name duration"
    Assert-Count $Clip.channels $Kept "$Name channels"
    Assert-Count $Clip.skippedChannels $Skipped "$Name skipped"
    Assert-Count $Clip.colorChannels $Colors "$Name color channels"
}

function Assert-Overview($Doc,[bool]$Skipped) {
    $n = [int]$Skipped
    Assert-Color ($Doc.unsupportedExtensions -is [array] -and $Doc.unsupportedExtensions.Count -eq $n) 'Unsupported extension list'
    if ($Skipped) { Assert-Color ($Doc.unsupportedExtensions[0] -ceq 'KHR_animation_pointer') 'Missing partial support warning' }
    Assert-Count $Doc.unlistedExtensions 0 'unlisted extensions'
    Assert-Count $Doc.skippedChannels (2*$n) 'total skipped channels'
    Assert-Count $Doc.clipCount (3+$n) 'clip count'
    Assert-Color ($Doc.clips -is [array] -and $Doc.clips.Length -eq 3+$n) 'Incomplete clip list'
    Assert-Clip $Doc.clips[0] 0 'Ramp' 1 1 0 1
    Assert-Clip $Doc.clips[1] 1 'Hold' 1 1 0 1
    Assert-Clip $Doc.clips[2] 2 'Mixed' 2 2 $n 1
    if ($Skipped) { Assert-Clip $Doc.clips[3] 3 'Scalar' 0 0 1 0 }
}

function Test-ColorPose([string]$Path,[int]$Clip,[string]$Time,[double]$Local,[double[]]$Rgba,
                        [double]$DX=0,[double]$DY=0,[int]$Parts=1) {
    $doc = Invoke-Color @('inspect-model',$Path,'--clip',"$Clip",'--time',$Time)
    Assert-Count $doc.meshCount $Parts 'mesh parts'
    Assert-Count $doc.pose.clip $Clip 'pose clip'
    Assert-Scalar $doc.pose.time $Local 'local time'
    $colors = $doc.pose.baseColors
    Assert-Color ($colors -is [array] -and $colors.Count -eq 1) 'Only the animated part should appear in baseColors'
    Assert-Count $colors[0].mesh 0 'mesh index'
    Assert-Vector $colors[0].baseColorFactor $Rgba 'linear RGBA'
    Assert-Vector $doc.pose.min @(($DX-0.5),($DY-0.5),0) 'minimum'
    Assert-Vector $doc.pose.max @(($DX+0.5),($DY+0.5),0) 'maximum'
}

function Assert-Triangle([string]$Path,[int]$Expected) {
    $png = [Drawing.Bitmap]::new($Path)
    try {
        Assert-Color ($png.Width -eq 128 -and $png.Height -eq 128 -and
            $png.RawFormat.Guid -eq [Drawing.Imaging.ImageFormat]::Png.Guid) 'Expected a 128 by 128 PNG'
        # A 90 degree camera at z=-4 projects the normalized triangle to
        # (32,96), (96,96), (64,32). OPAQUE keeps the animated alpha out of RGB.
        foreach ($xy in @(56,64),@(71,64),@(64,48),@(64,80),@(40,48),@(87,48),@(64,24),@(64,104)) {
            $x,$y = $xy
            $inside = $y -ge 32 -and $y -lt 96 -and [Math]::Abs($x+0.5-64) -lt ($y+0.5-32)/2
            $wanted = if ($inside) { $Expected } else { 0 }
            $pixel = $png.GetPixel($x,$y)
            Assert-Color ($pixel.A -eq 255 -and ($pixel.ToArgb() -band 0xffffff) -eq $wanted) (
                'At ({0},{1}) expected {2:X6}, got {3}' -f $x,$y,$wanted,$pixel)
        }
    } finally { $png.Dispose() }
}

$console = (Get-Item -LiteralPath $Cli).FullName
if ($console -notmatch '^[A-Za-z]:\\.*\\meridian-cli\.exe$') { throw 'Supply a trusted local meridian-cli.exe' }
$bin = [IO.Path]::GetDirectoryName($console)
$player = "$bin\MeridianPlayer.exe"
$editor = "$bin\Meridian.exe"
foreach ($path in $console,$player,$editor) {
    $item = Get-Item -LiteralPath $path
    Assert-Color (!$item.PSIsContainer -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) 'Expected regular executables'
}
$cliHash = Get-ColorHash $console
$editorHash = Get-ColorHash $editor
$playerHash = Get-ColorHash $player
Write-Output "SHA256 launcher, editor and player $cliHash $editorHash $playerHash"
$leaf = 'Meridian color ' + [char]0x0394 + ' ' + [guid]::NewGuid().ToString('N')
$parent = Split-Path -Parent (Join-Path ([IO.Path]::GetTempPath()) $leaf)
$root = (New-Item -Path $parent -Name $leaf -ItemType Directory).FullName
try {
    Add-Type -AssemblyName System.Drawing
    $source = (New-Item -Path $root -Name 'source' -ItemType Directory).FullName
    foreach ($kind in 'ramp','passive','scalar','required-color','required-scalar','bad-vector','bad-index') {
        [IO.File]::WriteAllBytes("$source\$kind.glb",(New-ColorBytes $kind))
    }
    $glb = "$source\ramp.glb"
    $glbHash = Get-ColorHash $glb
    $summary = Invoke-Color @('inspect-model',$glb)
    Assert-Overview $summary $false
    Assert-Count $summary.meshCount 1 'mesh count'
    Assert-Count $summary.triangles 1 'triangle count'
    Assert-Color (!$summary.PSObject.Properties['pose']) 'Pose appeared without a clip'
    Test-ColorPose $glb 0 '0' 0 @(1,0,0,1)
    Test-ColorPose $glb 0 '0.25' 0.25 @(0.5,0.5,0,0.875)
    Test-ColorPose $glb 0 '0.75' 0.75 @(0,0.5,0.5,0.625)
    Test-ColorPose $glb 0 '3' 1 @(0,0,1,0.5)
    Test-ColorPose $glb 1 '0.4990234375' 0.4990234375 @(1,0,0,1)
    Test-ColorPose $glb 1 '0.5' 0.5 @(0,1,0,0.75)
    # Translation goes from (0,0,0) to (1,0.5,0) in two seconds.
    # Both axes are normalized by the two-metre rest extents.
    Test-ColorPose $glb 2 '0.25' 0.25 @(0.5,0.5,0,0.875) 0.0625 0.03125
    Test-ColorPose $glb 2 '1.5' 1.5 @(0,0,1,0.5) 0.375 0.1875
    Test-ColorPose "$source\passive.glb" 0 '0.5' 0.5 @(0,1,0,0.75) -Parts 2
    Write-Output 'LINEAR, STEP and mixed translation matched linear RGBA, normalized bounds and zero-based part indices.'

    $partial = "$source\scalar.glb"
    Assert-Overview (Invoke-Color @('inspect-model',$partial)) $true
    Test-ColorPose $partial 2 '6' 2 @(0,0,1,0.5) 0.5 0.25
    $bind = (Invoke-Color @('inspect-model',$partial,'--clip','3','--time','6')).pose
    Assert-Scalar $bind.time 0 'unsupported clip time'
    Assert-Color ($bind.baseColors -is [array] -and $bind.baseColors.Length -eq 0) 'Skipped scalar changed a part'
    foreach ($kind in 'required-color','required-scalar','bad-vector','bad-index') {
        Invoke-Color @('inspect-model',"$source\$kind.glb") -Reject -Required:($kind -like 'required-*')
    }
    Write-Output 'Optional scalar channels were skipped. Required pointers, a VEC3 output and a dangling material were rejected.'

    # The model uses its imported material. The black card has a separate scene
    # material and covers the whole background. Every nonzero RGB channel is
    # linear 0.5 at the two sample times, which maps to display code 188.
    $scene = "$source\triangle.meridian"
    $text = @'
{"version":1,"dimension":"3D","style":"clean","duration":1,
 "camera":{"position":[0,0,-4],"target":[0,0,0],"fov":90},
 "environment":{"shadows":false,"background":[0,0,0]},"materials":[{"id":1,"unlit":true}],
 "entities":[{"id":1,"shape":"model","path":"ramp.glb","size":[4,4,1],"color":[1,1,1],"animation":{"clip":0,"loop":false}},
 {"id":2,"size":[12,12,0.125],"position":[0,0,1],"color":[0,0,0],"material":1}]}
'@
    [IO.File]::WriteAllText($scene,$text,$utf8)
    $sceneHash = Get-ColorHash $scene
    $format = @('--warp','--width','128','--height','128')
    $expected = [ordered]@{'0.25'=0xbcbc00; '0.75'=0x00bcbc}
    $frames = @{}
    foreach ($t in $expected.Keys) {
        $render = "$root\cli-$t.png"
        $snap = "$root\player-$t.png"
        $report = Invoke-Color (@('render',$scene,'--time',$t,'--out',$render) + $format)
        Assert-Color ($report.software -and $report.frames -eq 1) 'Expected one WARP still'
        Assert-Triangle $render $expected[$t]
        $frames[$t] = Get-ColorHash $render
        Invoke-Color (@($scene,'--mode','sequence','--time',$t,'--snapshot',$snap,'--mute') + $format) -Player $player
        Assert-Color ((Get-ColorHash $snap) -ceq $frames[$t]) "Standalone snapshot differs at $t s"
    }
    Assert-Color ($frames['0.25'] -cne $frames['0.75']) 'Triangle color did not change'

    $stage = "$root\stage"
    $moved = "$root\relocated project"
    $package = Invoke-Color @('package',$scene,'--mode','sequence','--out',$stage)
    Assert-Color ($package.output -ceq $stage -and $package.mode -ceq 'sequence' -and $package.assets -eq 1 -and
        $package.references -eq 1 -and $package.assetBytes -eq [IO.FileInfo]::new($glb).Length) 'Wrong packaged model inventory'
    Assert-Color ((Get-ColorHash $scene) -ceq $sceneHash -and (Get-ColorHash $glb) -ceq $glbHash) 'Source changed'
    Assert-ColorTree $root $parent
    Assert-ColorTree $stage $root
    Assert-ColorTree $source $root
    Assert-Color (!(Test-Path -LiteralPath $moved) -and [IO.Path]::GetDirectoryName($moved) -ceq $root) 'Unexpected relocation target'
    Move-Item -LiteralPath $stage -Destination $moved
    Rename-Item -LiteralPath $source -NewName 'offline'
    Assert-ColorTree $moved $root
    Assert-Color (!(Test-Path -LiteralPath $stage) -and !(Test-Path -LiteralPath $source)) 'Old paths remain accessible'
    $saved = ConvertFrom-Json -InputObject ([IO.File]::ReadAllText("$moved\main.meridian",$utf8))
    $ref = $saved.entities[0].path
    Assert-Color ($ref -cmatch '^assets[\\/][^:\\/]+\.glb$' -and (Get-ColorHash "$moved\$ref") -ceq $glbHash) 'Relocated GLB differs'
    foreach ($t in $expected.Keys) {
        $png = "$root\project-$t.png"
        Invoke-Color (@('--snapshot',$png,'--mute','--time',$t) + $format) -Player "$moved\MeridianPlayer.exe"
        Assert-Color ((Get-ColorHash $png) -ceq $frames[$t]) "Packaged snapshot differs at $t s"
    }
    Assert-Color ((Get-ColorHash $console) -ceq $cliHash -and (Get-ColorHash $editor) -ceq $editorHash -and
        (Get-ColorHash $player) -ceq $playerHash) 'Build changed during test'
    Write-Output 'CLI, direct player and relocated project PNGs matched at 0.25 and 0.75 s. Expected RGB BCBC00 and 00BCBC.'
} finally {
    Assert-ColorTree $root $parent
    Remove-Item -LiteralPath $root -Recurse -Force
}
Write-Output "$checks color animation checks passed across $calls launches"
