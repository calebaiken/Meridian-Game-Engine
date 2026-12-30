# Windows PowerShell 5.1. Use -Cli with a trusted build or installed console launcher.
# All models are synthetic GLB 2.0 documents with embedded data. No Blender installation,
# scene, graphics device, external image or third-party PowerShell module is required.
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Cli)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$utf8 = [Text.UTF8Encoding]::new($false, $true)
$checks = $calls = $rejected = 0
$tag = [string][char]0x0394 + [char]0x6C34
$clipName = "Move $tag"

function Assert-Model([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message (line $($MyInvocation.ScriptLineNumber), call $script:calls)" }
    $script:checks++
}

function Get-ModelDigest([string]$Path) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        $file = [IO.File]::OpenRead($Path)
        try { return [BitConverter]::ToString($sha.ComputeHash($file)).Replace('-','') }
        finally { $file.Dispose() }
    } finally { $sha.Dispose() }
}

function Add-MaterialPointers([hashtable]$Doc, [IO.BinaryWriter]$Writer) {
    # The declaration order deliberately differs from alphabetical order.
    $Doc.extensionsUsed = @('KHR_materials_anisotropy','KHR_materials_emissive_strength','KHR_animation_pointer')
    $Doc.materials = @(@{
        pbrMetallicRoughness=@{metallicFactor=0.25;roughnessFactor=0.5}
        emissiveFactor=@(1,1,1)
        extensions=@{
            KHR_materials_anisotropy=@{anisotropyStrength=0.5}
            KHR_materials_emissive_strength=@{emissiveStrength=2}
        }
    })
    $Doc.meshes[0].primitives[0].material = 0
    # Two optional scalar channels share a six-second sampler. The retained
    # scale uses the existing [0,2] timeline. Translation runs through t=3.
    foreach ($v in @(0,6, 0.125,0.875, 1,1,1, 2,1,0.5)) { $Writer.Write([single]$v) }
    $Doc.bufferViews += @(
        @{buffer=0;byteOffset=140;byteLength=8}
        @{buffer=0;byteOffset=148;byteLength=8}
        @{buffer=0;byteOffset=156;byteLength=24}
    )
    $Doc.accessors += @(
        @{bufferView=6;componentType=5126;type='SCALAR';count=2;min=@(0);max=@(6)}
        @{bufferView=7;componentType=5126;type='SCALAR';count=2}
        @{bufferView=8;componentType=5126;type='VEC3';count=2}
    )
    $targets = foreach ($property in 'metallicFactor','roughnessFactor') {
        $pointer = "/materials/0/pbrMetallicRoughness/$property"
        @{path='pointer';extensions=@{KHR_animation_pointer=@{pointer=$pointer}}}
    }
    $scalar = @{input=6;output=7;interpolation='LINEAR'}
    $mixed = $Doc.animations[0]
    $mixed.samplers += @($scalar, @{input=4;output=8;interpolation='LINEAR'})
    $mixed.channels = @(
        @{sampler=1;target=$targets[0]}
        $mixed.channels[0]
        @{sampler=1;target=$targets[1]}
        @{sampler=2;target=@{node=0;path='scale'}}
    )
    # A completely skipped clip still has a stable index and a bind pose.
    $only = @{name='Material';channels=@(@{sampler=0;target=$targets[0]});samplers=@($scalar)}
    $Doc.animations = @($mixed,$only,$Doc.animations[1])
}

function New-ModelBytes([switch]$Animated, [switch]$DuplicateKey, [switch]$BadImage,
                        [switch]$Extensions, [string]$RequiredExtension='',
                        [switch]$EscapeDeclarations, [switch]$Overflow) {
    # The same asymmetric triangle is either planar, exercising the minimum size
    # floor, or 6 x 4 x 8 metres. A nonindexed triangle imports as three indices.
    if ($Animated) {
        $xyz = @(-2,1,-6, 4,1,2, -1,5,-2)
        $lo = @(-2,1,-6)
        $hi = @(4,5,2)
    } else {
        $xyz = @(-2,1,3, 4,1,3, -1,5,3)
        $lo = @(-2,1,3)
        $hi = @(4,5,3)
    }
    $primitive = @{ attributes = @{ POSITION=0; TEXCOORD_0=1 } }
    $doc = @{
        asset=@{version='2.0'}
        scene=0
        scenes=@(@{nodes=@(0)})
        nodes=@(@{mesh=0})
        meshes=@(@{primitives=@($primitive)})
        bufferViews=@(
            @{buffer=0;byteOffset=0;byteLength=36}
            @{buffer=0;byteOffset=36;byteLength=24}
        )
        accessors=@(
            @{bufferView=0;componentType=5126;type='VEC3';count=3;min=$lo;max=$hi}
            @{bufferView=1;componentType=5126;type='VEC2';count=3}
        )
    }
    $raw = [IO.MemoryStream]::new()
    $writer = [IO.BinaryWriter]::new($raw)
    try {
        foreach ($v in ($xyz + @(0,0, 1,0, 0,1))) { $writer.Write([single]$v) }
        if ($Animated) {
            $last = 3
            if ($DuplicateKey) { $last = 1 }
            foreach ($v in @(0,1,$last, 0,0,0, 3,-1,4, -6,4,-8, 0,2, -3,2,-4, 6,-4,8)) {
                $writer.Write([single]$v)
            }
            $doc.bufferViews += @(
                @{buffer=0;byteOffset=60;byteLength=12}
                @{buffer=0;byteOffset=72;byteLength=36}
                @{buffer=0;byteOffset=108;byteLength=8}
                @{buffer=0;byteOffset=116;byteLength=24}
            )
            $doc.accessors += @(
                @{bufferView=2;componentType=5126;type='SCALAR';count=3;min=@(0);max=@($last)}
                @{bufferView=3;componentType=5126;type='VEC3';count=3}
                @{bufferView=4;componentType=5126;type='SCALAR';count=2;min=@(0);max=@(2)}
                @{bufferView=5;componentType=5126;type='VEC3';count=2}
            )
            $channel = @{sampler=0;target=@{node=0;path='translation'}}
            $doc.animations = @(
                @{name=$clipName;channels=@($channel);samplers=@(@{input=2;output=3;interpolation='LINEAR'})}
                @{name='Hold';channels=@($channel);samplers=@(@{input=4;output=5;interpolation='STEP'})}
            )
            if ($Extensions) {
                Add-MaterialPointers $doc $writer
                if ($RequiredExtension) { $doc.extensionsRequired = @($RequiredExtension) }
            }
        } else {
            # A 2 x 1 RGBA PNG containing one red and one green pixel. Two
            # distinct texture bindings share this one decoded eight-byte image.
            $png = [Convert]::FromBase64String('iVBORw0KGgoAAAANSUhEUgAAAAIAAAABCAYAAAD0In+KAAAAFElEQVR4AQEJAPb/AP8AAP8A/wD/EPgD/dlkvFMAAAAASUVORK5CYII=')
            if ($BadImage) { $png[0] = 0 }
            $writer.Write($png)
            $doc.bufferViews += @(@{buffer=0;byteOffset=60;byteLength=$png.Length})
            $doc.images = @(@{bufferView=2;mimeType='image/png'})
            $doc.textures = @(@{source=0},@{source=0})
            $doc.materials = @(@{
                pbrMetallicRoughness=@{baseColorTexture=@{index=0}}
                emissiveTexture=@{index=1}
                emissiveFactor=@(1,1,1)
            })
            $primitive.material = 0
            if ($Extensions) {
                $doc.extensionsUsed = @('KHR_texture_transform','KHR_materials_unlit','KHR_materials_emissive_strength')
                $doc.extensionsRequired = $doc.extensionsUsed
                $base = $doc.materials[0].pbrMetallicRoughness.baseColorTexture
                $base.extensions = @{KHR_texture_transform=@{offset=@(0.125,0.375)}}
                $doc.materials[0].extensions = @{KHR_materials_emissive_strength=@{emissiveStrength=2}}
                $doc.materials += @(@{extensions=@{KHR_materials_unlit=@{}}})
                if ($EscapeDeclarations) {
                    $doc.extensionsUsed += 'KHR_materials_anisotropy'
                    $doc.materials[0].extensions.KHR_materials_anisotropy = @{anisotropyStrength=0.5}
                }
                if ($Overflow) {
                    # Supported names precede the 258 vendor declarations and
                    # must consume none of the 256 available diagnostic slots.
                    $doc.extensions = @{}
                    $doc.extensionsUsed += @(foreach ($i in 0..257) {
                        $name = "MERIDIAN_qa_$i"
                        $doc.extensions[$name] = @{}
                        $name
                    })
                }
            }
        }
        $doc.buffers = @(@{byteLength=$raw.Length})
        while ($raw.Length % 4) { $writer.Write([byte]0) }
        $bin = $raw.ToArray()
    } finally { $writer.Dispose() }

    # Lengths in the GLB header count encoded bytes, including chunk padding.
    $json = ConvertTo-Json -InputObject $doc -Compress -Depth 16
    if ($EscapeDeclarations) {
        # Only array entries end in a comma or closing bracket. The actual
        # extension object keys retain ordinary ASCII spelling.
        $json = $json -creplace '"KHR_texture_transform"(?=\s*[,\]])','"KHR_\u0074exture_transform"'
        $json = $json -creplace '"KHR_materials_anisotropy"(?=\s*[,\]])','"KHR_materials_\u0061nisotropy"'
        $json = $json -creplace '"KHR_animation_pointer"(?=\s*[,\]])','"KHR_animation_\u0070ointer"'
    }
    while ($utf8.GetByteCount($json) % 4) { $json += ' ' }
    $text = $utf8.GetBytes($json)
    $body = [IO.MemoryStream]::new()
    $writer = [IO.BinaryWriter]::new($body)
    try {
        $writer.Write([uint32]0x46546c67)
        $writer.Write([uint32]2)
        $writer.Write([uint32](28 + $text.Length + $bin.Length))
        $writer.Write([uint32]$text.Length)
        $writer.Write([uint32]0x4e4f534a)
        $writer.Write($text)
        $writer.Write([uint32]$bin.Length)
        $writer.Write([uint32]0x004e4942)
        $writer.Write($bin)
        return ,$body.ToArray()
    } finally { $writer.Dispose() }
}

function Add-ModelInput([string]$Leaf, [byte[]]$Bytes) {
    $path = [IO.Path]::Combine($root,$Leaf)
    $file = [IO.File]::Open($path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write)
    try { $file.Write($Bytes,0,$Bytes.Length) }
    finally { $file.Dispose() }
    $owned[$path] = @((Get-ModelDigest $path), [IO.File]::GetLastWriteTimeUtc($path).Ticks)
    return $path
}

function Assert-ModelInputs {
    $entries = [IO.Directory]::GetFileSystemEntries($root)
    Assert-Model ($entries.Length -eq $owned.Count) 'Unexpected output or lost source'
    foreach ($path in $entries) {
        Assert-Model ($owned.ContainsKey($path) -and [IO.File]::Exists($path) -and
            !([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint)) 'Unexpected scratch entry'
        Assert-Model ((Get-ModelDigest $path) -ceq $owned[$path][0] -and
            [IO.File]::GetLastWriteTimeUtc($path).Ticks -eq $owned[$path][1]) 'Model content or timestamp changed'
    }
}

function Invoke-ModelTool([string[]]$Words, [switch]$Reject, [string]$RequiredName='') {
    $process = [Diagnostics.Process]::new()
    try {
        $info = $process.StartInfo
        $info.FileName = $console
        # Local fixture arguments contain neither quotes nor trailing backslashes.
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
            throw "Timeout in inspect-model call $calls"
        }
        if (![Threading.Tasks.Task]::WaitAll([Threading.Tasks.Task[]]@($stdout,$stderr),2000)) {
            throw "Timed out draining inspect-model call $calls"
        }
        $status = $process.ExitCode
        $outText = $stdout.Result
        $errText = $stderr.Result
    } finally { $process.Dispose() }
    Assert-ModelInputs
    if ($Reject) {
        Assert-Model ($status -eq 1 -and !$outText -and $errText.Trim().StartsWith('{')) 'Expected stderr-only JSON rejection'
        $problem = ConvertFrom-Json -InputObject $errText
        Assert-Model ($problem.ok -is [bool] -and !$problem.ok -and $problem.error -is [string] -and
            ![string]::IsNullOrWhiteSpace($problem.error)) 'Expected one JSON error with a message'
        if ($RequiredName) {
            Assert-Model ($problem.error.Contains($RequiredName)) "Missing required extension name $RequiredName"
        }
        $script:rejected++
        return
    }
    Assert-Model ($status -eq 0 -and !$errText -and $outText.Trim().StartsWith('{')) "Unexpected CLI status $status $errText"
    $doc = ConvertFrom-Json -InputObject $outText
    Assert-Model ($doc.ok -is [bool] -and $doc.ok) 'Expected JSON success'
    return $doc
}

function Assert-ModelNumber($Actual, [double]$Expected, [string]$Label, [double]$Tolerance = 0) {
    Assert-Model (($Actual -is [int] -or $Actual -is [long] -or $Actual -is [double] -or
        $Actual -is [decimal]) -and [Math]::Abs([double]$Actual - $Expected) -le $Tolerance) "Incorrect $Label. Expected $Expected, got $Actual"
}
function Assert-ModelXYZ($Actual, [double[]]$Expected, [string]$Label) {
    Assert-Model ($Actual -is [array] -and $Actual.Length -eq 3) "Missing XYZ array for $Label"
    for ($i = 0; $i -lt 3; $i++) {
        # Binary32 transformed coordinates, including the 0.001 metre lower bound.
        Assert-ModelNumber $Actual[$i] $Expected[$i] "$Label axis $i" 0.000002
    }
}
function Assert-ModelCount($Actual, [int]$Expected, [string]$Label) {
    Assert-Model (($Actual -is [int] -or $Actual -is [long]) -and $Actual -eq $Expected) "Incorrect $Label. Expected integer $Expected, got $Actual"
}
function Assert-ModelClip($Clip, [int]$Index, [string]$Name, [double]$Duration, [int]$Kept, [int]$Skipped) {
    Assert-ModelNumber $Clip.index $Index 'clip index'
    Assert-Model ($Clip.name -ceq $Name) "Clip $Index name or order changed"
    Assert-ModelNumber $Clip.duration $Duration "duration of clip $Index"
    Assert-ModelCount $Clip.channels $Kept "kept channels for clip $Index"
    Assert-ModelCount $Clip.skippedChannels $Skipped "skipped channels for clip $Index"
}
function Assert-ModelSummary($Doc, [bool]$Animated, [switch]$Mixed,
                             [string[]]$ExpectedUnsupported=@(), [int]$Unlisted=0) {
    Assert-ModelNumber $Doc.meshCount 1 'mesh count'
    Assert-ModelNumber $Doc.vertices 3 'vertex count'
    Assert-ModelNumber $Doc.triangles 1 'triangle count'
    # Vertex has fourteen floats and one uint32. The three indices are uint32.
    Assert-ModelNumber $Doc.geometryBytes (3 * 60 + 3 * 4) 'decoded geometry bytes'
    Assert-Model ($Doc.clips -is [array]) 'Expected clips to be a JSON array'
    $unsupported = $Doc.unsupportedExtensions
    Assert-Model ($unsupported -is [array]) 'Expected unsupportedExtensions to be a JSON array'
    if ($Mixed) { $ExpectedUnsupported = @('KHR_materials_anisotropy','KHR_animation_pointer') }
    Assert-Model ($unsupported.Length -eq $ExpectedUnsupported.Length) 'Incorrect unsupported extension count'
    for ($i = 0; $i -lt $ExpectedUnsupported.Length; $i++) {
        Assert-Model ($unsupported[$i] -is [string] -and $unsupported[$i] -ceq $ExpectedUnsupported[$i]) "Unexpected extension name at index $i"
    }
    Assert-ModelCount $Doc.unlistedExtensions $Unlisted 'unlisted extension count'
    $skipped = if ($Mixed) { 3 } else { 0 }
    Assert-ModelCount $Doc.skippedChannels $skipped 'total skipped channels'
    if ($Animated) {
        Assert-ModelXYZ $Doc.size @(6,4,8) 'rest metres'
        Assert-ModelNumber $Doc.textureCount 0 'animated texture count'
        Assert-ModelNumber $Doc.textureBytes 0 'animated texture bytes'
        Assert-Model (($Doc.rigBytes -is [long] -or $Doc.rigBytes -is [int]) -and $Doc.rigBytes -gt 0) 'Missing retained animation data'
        if ($Mixed) {
            Assert-ModelCount $Doc.clipCount 3 'mixed animation count'
            Assert-Model ($Doc.clips.Length -eq 3) 'Incomplete mixed clip list'
            Assert-ModelClip $Doc.clips[0] 0 $clipName 3 2 2
            Assert-ModelClip $Doc.clips[1] 1 'Material' 0 0 1
            Assert-ModelClip $Doc.clips[2] 2 'Hold' 2 1 0
        } else {
            Assert-ModelCount $Doc.clipCount 2 'animation count'
            Assert-Model ($Doc.clips.Length -eq 2) 'Incomplete clip list'
            Assert-ModelClip $Doc.clips[0] 0 $clipName 3 1 0
            Assert-ModelClip $Doc.clips[1] 1 'Hold' 2 1 0
        }
    } else {
        Assert-ModelXYZ $Doc.size @(6,4,0.001) 'planar metres'
        Assert-ModelNumber $Doc.textureCount 1 'shared image count'
        Assert-ModelNumber $Doc.textureBytes 8 'unique RGBA image bytes'
        Assert-ModelNumber $Doc.rigBytes 0 'static rig bytes'
        Assert-ModelNumber $Doc.clipCount 0 'static clip count'
        Assert-Model ($Doc.clips.Length -eq 0) 'Unexpected static clips'
    }
}
function Test-ModelPose([string[]]$Options, [int]$Index, [double]$Time, [double[]]$Offset) {
    $doc = Invoke-ModelTool (@('inspect-model',$animatedPath) + $Options)
    Assert-ModelSummary $doc $true
    Assert-ModelNumber $doc.pose.clip $Index 'sampled index'
    Assert-ModelNumber $doc.pose.time $Time 'clamped time' 1e-12
    # Original bounding box is normalized once. Transform translation (x,y,z)
    # to Meridian space as (x/6,y/4,-z/8), without recentering the posed mesh.
    $lo = @()
    $hi = @()
    foreach ($x in $Offset) { $lo += ($x - 0.5); $hi += ($x + 0.5) }
    Assert-ModelXYZ $doc.pose.min $lo 'pose minimum'
    Assert-ModelXYZ $doc.pose.max $hi 'pose maximum'
}
function Test-FallbackPose([int]$Index, [double]$Time, [double[]]$Lo, [double[]]$Hi) {
    $doc = Invoke-ModelTool @('inspect-model',$mixedPath,'--clip',"$Index",'--time','6')
    Assert-ModelSummary $doc $true -Mixed
    Assert-ModelNumber $doc.pose.clip $Index 'fallback clip index'
    Assert-ModelNumber $doc.pose.time $Time 'retained duration'
    Assert-ModelXYZ $doc.pose.min $Lo 'fallback pose minimum'
    Assert-ModelXYZ $doc.pose.max $Hi 'fallback pose maximum'
}

$console = (Get-Item -LiteralPath $Cli).FullName
$studio = [IO.Path]::Combine([IO.Path]::GetDirectoryName($console),'Meridian.exe')
$cliHash = Get-ModelDigest $console
$studioHash = Get-ModelDigest $studio
Write-Output "SHA256 launcher $cliHash"
Write-Output "SHA256 editor $studioHash"
$leaf = "mi $tag " + [guid]::NewGuid().ToString('N').Substring(0,16)
$root = [IO.Path]::GetFullPath([IO.Path]::Combine([IO.Path]::GetTempPath(),$leaf))
$parent = [IO.Path]::GetDirectoryName($root)
$owned = @{}
$null = New-Item -Path $root -ItemType Directory -ErrorAction Stop
try {
    $animatedPath = Add-ModelInput "Moving $tag.GlB" (New-ModelBytes -Animated)
    $staticPath = Add-ModelInput "Panel $tag.glb" (New-ModelBytes)
    $supported = Add-ModelInput 'supported.glb' (New-ModelBytes -Extensions)
    $escaped = Add-ModelInput 'escaped.glb' (New-ModelBytes -Extensions -EscapeDeclarations)
    $overflow = Add-ModelInput 'overflow.glb' (New-ModelBytes -Extensions -Overflow)
    $mixedPath = Add-ModelInput 'mixed.glb' (New-ModelBytes -Animated -Extensions)
    $required = @{}
    foreach ($name in 'KHR_materials_anisotropy','KHR_animation_pointer') {
        $required[$name] = Add-ModelInput "$name.glb" (New-ModelBytes -Animated -Extensions -RequiredExtension $name)
    }
    $escapedRequired = Add-ModelInput 'required-escaped.glb' (New-ModelBytes -Animated -Extensions -EscapeDeclarations -RequiredExtension 'KHR_animation_pointer')
    $badKeys = Add-ModelInput 'duplicate.glb' (New-ModelBytes -Animated -DuplicateKey)
    $badImage = Add-ModelInput 'image.glb' (New-ModelBytes -BadImage)
    $truncated = Add-ModelInput 'truncated.glb' ([byte[]]@(103,108,84,70,2))
    $wrongType = Add-ModelInput 'panel.bin' (New-ModelBytes)
    $absent = [IO.Path]::Combine($root,'absent.glb')
    $forbidden = [IO.Path]::Combine($root,'unexpected.json')

    $schema = Invoke-ModelTool @('schema')
    $usage = @($schema.usage | Where-Object { $_ -cmatch '\binspect-model\b' })
    Assert-Model ($usage.Length -ge 1 -and ($usage -join ' ') -cmatch '--clip' -and
        ($usage -join ' ') -cmatch '--time') 'Missing inspect-model usage'
    $plain = Invoke-ModelTool @('inspect-model',$staticPath)
    Assert-ModelSummary $plain $false
    $animated = Invoke-ModelTool @('inspect-model',$animatedPath)
    Assert-ModelSummary $animated $true
    Assert-Model (!$plain.PSObject.Properties['pose'] -and !$animated.PSObject.Properties['pose']) 'Pose requires --clip'

    Test-ModelPose @('--clip','0') 0 0 @(0,0,0)
    Test-ModelPose @('--time','0.5','--clip','0') 0 0.5 @(0.25,-0.125,-0.25)
    Test-ModelPose @('--clip','0','--time','1.0000000001') 0 1.0000000001 @(0.5,-0.25,-0.5)
    Test-ModelPose @('--clip','0','--time','2') 0 2 @(-0.25,0.375,0.25)
    Test-ModelPose @('--clip','0','--time','3') 0 3 @(-1,1,1)
    Test-ModelPose @('--clip','0','--time','86400') 0 3 @(-1,1,1)
    Test-ModelPose @('--clip','1','--time','0') 1 0 @(-0.5,0.5,0.5)
    Test-ModelPose @('--clip','1','--time','1.999') 1 1.999 @(-0.5,0.5,0.5)
    Test-ModelPose @('--time','2','--clip','1') 1 2 @(1,-1,-1)
    Test-ModelPose @('--clip','1','--time','3') 1 2 @(1,-1,-1)
    Write-Output 'Static image sharing, metre extents, two clips and ten normalized poses matched.'

    Assert-ModelSummary (Invoke-ModelTool @('inspect-model',$supported)) $false
    Assert-ModelSummary (Invoke-ModelTool @('inspect-model',$escaped)) $false -ExpectedUnsupported @('KHR_materials_anisotropy')
    $first256 = 0..255 | ForEach-Object { "MERIDIAN_qa_$_" }
    Assert-ModelSummary (Invoke-ModelTool @('inspect-model',$overflow)) $false -ExpectedUnsupported $first256 -Unlisted 2
    $mixed = Invoke-ModelTool @('inspect-model',$mixedPath)
    Assert-ModelSummary $mixed $true -Mixed
    Assert-Model (!$mixed.PSObject.Properties['pose']) 'Optional tracks produced an unsolicited pose'
    # At t=3 the scale (2,1,1/2) precedes translation (-6,4,-8). For example
    # X spans [-10,2] before subtracting the rest centre 1 and dividing by 6.
    Test-FallbackPose 0 3 @((-11/6),0.5,0.625) @((1/6),1.5,1.125)
    Test-FallbackPose 1 0 @(-0.5,-0.5,-0.5) @(0.5,0.5,0.5)
    Test-FallbackPose 2 2 @(0.5,-1.5,-1.5) @(1.5,-0.5,-0.5)
    foreach ($name in 'KHR_materials_anisotropy','KHR_animation_pointer') {
        Invoke-ModelTool @('inspect-model',$required[$name]) -Reject -RequiredName $name
    }
    Invoke-ModelTool @('inspect-model',$escapedRequired) -Reject -RequiredName 'KHR_animation_pointer'
    Write-Output 'Supported declarations, ordered fallback names, skipped channels, retained poses and required failures matched.'

    Invoke-ModelTool @('inspect-model') -Reject
    Invoke-ModelTool @('inspect-model','--clip','0') -Reject
    Invoke-ModelTool @('inspect-model','') -Reject
    foreach ($file in $absent,$truncated,$badKeys,$badImage,$wrongType,$root) {
        Invoke-ModelTool @('inspect-model',$file) -Reject
    }
    Invoke-ModelTool @('inspect-model',$staticPath,'--clip','0') -Reject
    foreach ($options in @(
        @('--clip'), @('--clip','0','--time'), @('--time','0'), @('--clip','--time','1'),
        @('--clip','0','--clip','1'), @('--clip','0','--time','1','--time','1'),
        @('--clip','-1'), @('--clip','1.0'), @('--clip','2'), @('--clip','4294967296'),
        @('--clip','unknown'), @('--clip','0','--time','-0.01'), @('--clip','0','--time','86400.1'),
        @('--clip','0','--time','1s'), @('--clip','0','--time','NaN'), @('--clip','1','--time','Infinity'),
        @('--unknown','1'), @('--warp'), @('extra'), @('--out',$forbidden), @('--out',$staticPath)
    )) {
        Invoke-ModelTool (@('inspect-model',$animatedPath) + $options) -Reject
    }
    Assert-ModelInputs
    Assert-Model ((Get-ModelDigest $console) -ceq $cliHash -and (Get-ModelDigest $studio) -ceq $studioHash) 'Binaries changed during test'
} finally {
    # Delete only the unchanged files this test created. Preserve unexpected
    # entries or changed input for diagnosis and never recursively delete.
    $folder = Get-Item -LiteralPath $root -Force
    if ($folder.FullName -ne $root -or $folder.Name -cne $leaf -or $folder.Parent.FullName -ne $parent -or
        ($folder.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected GLB fixture folder' }
    foreach ($path in $owned.Keys) {
        if ([IO.File]::Exists($path) -and !([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint) -and
            (Get-ModelDigest $path) -ceq $owned[$path][0] -and
            [IO.File]::GetLastWriteTimeUtc($path).Ticks -eq $owned[$path][1]) {
            Remove-Item -LiteralPath $path -Force
        }
    }
    if (![IO.Directory]::GetFileSystemEntries($root).Length) { [IO.Directory]::Delete($root) }
}
Write-Output "$checks model inspection checks passed across $calls launches with $rejected JSON rejections"
