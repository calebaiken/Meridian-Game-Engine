# Windows PowerShell 5.1 or later. Run from a build directory or the project root.
[CmdletBinding()]
param([string]$Cli = (Join-Path $PSScriptRoot '..\build\out\Release\meridian-cli.exe'))

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# CTest can inherit a PowerShell module path without Get-FileHash.
function Get-MeridianDigest([string]$Path) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        $stream = [IO.File]::OpenRead($Path)
        try { return [BitConverter]::ToString($hash.ComputeHash($stream)).Replace('-', '') }
        finally { $stream.Dispose() }
    } finally { $hash.Dispose() }
}

$console = (Get-Item -LiteralPath $Cli).FullName
$studio = [IO.Path]::Combine([IO.Path]::GetDirectoryName($console), 'Meridian.exe')
$binaries = (Get-MeridianDigest $console) + ' ' + (Get-MeridianDigest $studio)
Write-Output "SHA256 launcher and editor $binaries"
$utf8 = [Text.UTF8Encoding]::new($false, $true)
$working = (Get-Location).ProviderPath
if ($working -eq [IO.Directory]::GetParent($PSScriptRoot).FullName) {
    $working = Join-Path $working 'build'
}
$tag = 'Meridian ' + [char]0x0394 + [char]0x6C34
$scratch = Join-Path $working ($tag + ' ' + [guid]::NewGuid().ToString('N'))
$inputs = Join-Path $scratch 'inputs'
$owned = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
$failures = [Collections.Generic.List[string]]::new()
$codecMissing = ''
$calls = 0
$checks = 0

function Assert-Meridian([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message (assertion at line $($MyInvocation.ScriptLineNumber))" }
    $script:checks++
}

function Test-InterfaceCase([string]$Name, [scriptblock]$Body) {
    try {
        $priorSkip = $codecMissing
        & $Body
        if ($codecMissing -ne $priorSkip) { Write-Output "Skipped $Name" }
        else { Write-Output "Checked $Name" }
    } catch {
        $failures.Add("$Name - $($_.Exception.Message)")
    }
}

function New-FixtureFile([string]$Name, [string]$Text) {
    $path = [IO.Path]::GetFullPath((Join-Path $scratch $Name))
    if ([IO.Path]::GetDirectoryName($path) -notin @($scratch, $inputs) -or !$owned.Add($path)) {
        throw "Unexpected fixture path $path"
    }
    if ($PSBoundParameters.ContainsKey('Text')) { [IO.File]::WriteAllText($path, $Text, $utf8) }
    return $path
}

function Get-FixtureInventory {
    return (([IO.Directory]::GetFiles($scratch) + [IO.Directory]::GetFiles($inputs)) | Sort-Object) -join '|'
}

# Drain both pipes concurrently. 'inspect' can exceed the pipe capacity as well
# as the native sender's 32 KiB chunk size.
function Invoke-MeridianCommand {
    param([string[]]$Words, [switch]$Reject, [switch]$Direct, [switch]$OptionalCodec)
    $command = $Words[0]
    $before = Get-FixtureInventory
    $proc = [Diagnostics.Process]::new()
    try {
        $start = $proc.StartInfo
        $start.FileName = $console
        if ($Direct) {
            $start.FileName = $studio
            $Words = @('--cli') + $Words
        }
        # Quote these literal arguments without invoking a shell or splitting Unicode paths.
        $start.Arguments = ($Words | ForEach-Object {
            '"' + ($_ -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
        }) -join ' '
        $start.WorkingDirectory = $scratch
        $start.UseShellExecute = $false
        $start.CreateNoWindow = $true
        $start.RedirectStandardInput = $true
        $start.RedirectStandardOutput = $true
        $start.RedirectStandardError = $true
        $start.StandardOutputEncoding = $utf8
        $start.StandardErrorEncoding = $utf8
        [void]$proc.Start()
        $script:calls++
        $proc.StandardInput.Close()
        $stdout = $proc.StandardOutput.ReadToEndAsync()
        $stderr = $proc.StandardError.ReadToEndAsync()
        if (!$proc.WaitForExit(30000)) {
            $proc.Kill()
            throw "$command timed out"
        }
        $outText = $stdout.GetAwaiter().GetResult()
        $errText = $stderr.GetAwaiter().GetResult()
        $code = $proc.ExitCode
    } finally {
        $proc.Dispose()
    }
    if ($code -ne 0) {
        Assert-Meridian ($before -ceq (Get-FixtureInventory)) "$command left a partial file"
        Assert-Meridian ($code -eq 1 -and !$outText -and $errText.TrimStart().StartsWith('{')) "$command exited $code with invalid error streams"
        $result = ConvertFrom-Json -InputObject $errText
        Assert-Meridian ($result -is [pscustomobject] -and $result.ok -is [bool] -and !$result.ok -and
            $result.error -is [string] -and $result.error.Trim().Length -gt 0) "$command returned an invalid JSON error"
        if ($OptionalCodec -and $result.error -match '^(Configure|Add) (H\.264|AAC) .*\(0x(C00D5212|80040154)\)$') {
            $script:codecMissing = $result.error
            return
        }
        if (!$Reject) { throw "$command failed - $($result.error)" }
        return $result
    }
    Assert-Meridian (!$Reject) "$command unexpectedly succeeded"
    Assert-Meridian (!$errText -and $outText.TrimStart().StartsWith('{')) "$command returned invalid success streams"
    $result = ConvertFrom-Json -InputObject $outText
    Assert-Meridian ($result -is [pscustomobject]) "$command did not emit one JSON object"
    if ($result.PSObject.Properties['ok']) {
        Assert-Meridian ($result.ok -is [bool] -and $result.ok) "$command reported failure on stdout"
    } else {
        Assert-Meridian ($command -in @('new','patch','step') -and $Words -notcontains '--out' -and
            $result.version -eq 1 -and $result.entities -is [array]) "$command omitted its success flag"
    }
    return $result
}

function Assert-Preserved([string]$Path, [string[]]$Words) {
    $before = Get-MeridianDigest $Path
    $null = Invoke-MeridianCommand ($Words + @('--out', $Path)) -Reject
    Assert-Meridian ($before -ceq (Get-MeridianDigest $Path)) "$($Words[0]) changed an existing output"
}

function Assert-FieldCounts($Stats, [int]$Bodies, [int]$Contributions, [int]$Limited, [int]$AggregateLimits) {
    $expected = @{ bodies=$Bodies; contributions=$Contributions; limited=$Limited; aggregateLimits=$AggregateLimits }
    foreach ($key in $expected.Keys) {
        $value = $Stats.$key
        Assert-Meridian (($value -is [int] -or $value -is [long]) -and $value -eq $expected[$key]) "Field $key expected $($expected[$key]), got $value"
    }
}

function Write-SilentWave([string]$Path) {
    # 0.25 s of 48 kHz, mono PCM16.
    $writer = [IO.BinaryWriter]::new([IO.File]::Open($Path, [IO.FileMode]::CreateNew))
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
        $writer.Write([byte[]]::new(24000))
    } finally { $writer.Dispose() }
}

# Read the MP4 sample tables independently of the CLI report. The native
# cinematic test separately decodes H.264 and checks individual frame pixels.
function Read-BigEndian32([byte[]]$Bytes, [int]$At) {
    return [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($Bytes, $At))
}

function Read-MovieBoxes([byte[]]$Bytes, [int]$At, [int]$End) {
    while ($At -lt $End) {
        $size = Read-BigEndian32 $Bytes $At
        $type = [Text.Encoding]::ASCII.GetString($Bytes, $At + 4, 4)
        $payload = $At + 8
        if ($size -eq 1) {
            $size = [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt64($Bytes, $payload))
            $payload += 8
        } elseif ($size -eq 0) { $size = $End - $At }
        $next = $At + $size
        if ($next -gt $End -or $next -lt $payload) { throw "Invalid MP4 box size for $type" }
        [pscustomobject]@{ Kind=$type; Payload=$payload; End=$next }
        $At = $next
    }
}

function Assert-MovieTracks([string]$File) {
    $bytes = [IO.File]::ReadAllBytes($File)
    $top = @(Read-MovieBoxes $bytes 0 $bytes.Length)
    Assert-Meridian ($top[0].Kind -eq 'ftyp' -and $top.Kind -contains 'mdat') 'MP4 header or media data absent'
    $moov = $top | Where-Object Kind -eq 'moov'
    $tracks = @(Read-MovieBoxes $bytes $moov.Payload $moov.End | Where-Object Kind -eq 'trak')
    Assert-Meridian ($tracks.Count -eq 2) 'MP4 must contain separate video and audio tracks'
    $samples = @{}
    foreach ($track in $tracks) {
        $box = $track
        foreach ($kind in @('mdia','minf','stbl')) {
            $box = Read-MovieBoxes $bytes $box.Payload $box.End | Where-Object Kind -eq $kind
        }
        $tables = @(Read-MovieBoxes $bytes $box.Payload $box.End)
        $description = $tables | Where-Object Kind -eq 'stsd'
        $sizes = $tables | Where-Object Kind -eq 'stsz'
        $codec = [Text.Encoding]::ASCII.GetString($bytes, $description.Payload + 12, 4)
        $samples[$codec] = Read-BigEndian32 $bytes ($sizes.Payload + 8)
    }
    Assert-Meridian ($samples['avc1'] -eq 6 -and $samples['mp4a'] -gt 0) 'Missing H.264 frames or audio samples'
}

if ([IO.Directory]::Exists($scratch)) { throw 'Fixture directory already exists' }
[void][IO.Directory]::CreateDirectory($scratch)
try {
    [void][IO.Directory]::CreateDirectory($inputs)
    $seed = New-FixtureFile 'inputs\compact scene.meridian' ('{"version":1,"name":"' + $tag + '","entities":[{"id":42}]}')
    $movieScene = New-FixtureFile 'inputs\red box.meridian' @'
{"version":1,"dimension":"2D","style":"clean","duration":0.25,"environment":{"shadows":false},
 "entities":[{"id":1,"color":[1,0,0],"size":[3,3,1]}],"audio":[{"path":"silent.wav","duration":0.25}]}
'@
    Write-SilentWave (New-FixtureFile 'inputs\silent.wav')
    $spriteScene = New-FixtureFile 'inputs\sheet.meridian' @'
{"version":1,"dimension":"2D","style":"clean","duration":1,"environment":{"shadows":false},
 "spriteClips":[{"id":47,"columns":2,"fps":100,"frames":[{"ticks":29},{"cell":1}]}],
 "entities":[{"id":1,"shape":"sprite","path":"sheet.png","color":[1,1,1],"size":[7.5,7.5,0.1],
              "spriteClip":47,"flipX":true,"flipY":true}]}
'@

    Test-InterfaceCase 'bridge, schema and default scene' {
        $schema = Invoke-MeridianCommand @('schema')
        $direct = Invoke-MeridianCommand @('schema') -Direct
        Assert-Meridian ((ConvertTo-Json $schema -Compress -Depth 16) -ceq (ConvertTo-Json $direct -Compress -Depth 16)) 'Console differs from sibling --cli'
        $new = Invoke-MeridianCommand @('new')
        Assert-Meridian ((ConvertTo-Json $schema.sceneDefaults -Compress -Depth 16) -ceq (ConvertTo-Json $new -Compress -Depth 16)) 'schema.sceneDefaults differs from new'
        Assert-Meridian ($new.dimension -eq '3D' -and $new.entities.Count -eq 0 -and $new.physics.hz -eq 120) 'Unexpected initial scene'
        Assert-Meridian ($schema.entityDefaults.animation.clip -eq -1 -and $schema.entityDefaults.light.kind -eq 'off' -and
            !$schema.entityDefaults.PSObject.Properties['id'] -and $schema.maxTicks -eq 1000000) 'Unexpected entity defaults or tick limit'
        Assert-Meridian ($schema.PSObject.Properties.Name -contains 'materialDefaults' -and
            !$schema.materialDefaults.PSObject.Properties['id'] -and $schema.materialDefaults.alpha -eq 'opaque' -and
            ($schema.lightKinds -join ',') -eq 'off,point,spot' -and ($schema.alphaModes -join ',') -eq 'opaque,mask,blend') 'Missing or incorrect material and light schema'
        Assert-Meridian ($schema.maxFields -eq 64 -and $schema.maxFieldAcceleration -eq 10000 -and
            $schema.fieldKinds -is [array] -and ($schema.fieldKinds -join ',') -ceq 'inverseSquare,radial,directional,vortex' -and
            $new.fields -is [array] -and $new.fields.Count -eq 0) 'Missing or incorrect field schema'
        $defaults = $schema.fieldDefaults
        Assert-Meridian (!$defaults.PSObject.Properties['id'] -and $defaults.kind -ceq 'inverseSquare' -and
            $defaults.enabled -and $defaults.mask -eq 2147483647 -and $defaults.accelerationLimit -eq 100 -and
            $defaults.strength -eq 10 -and $defaults.softening -eq 0.5) 'Unexpected field defaults'
        $clip = $schema.spriteClipDefaults
        $limits = $schema.spriteLimits
        Assert-Meridian ($new.spriteClips -is [array] -and !$new.spriteClips.Count -and
            $schema.entityDefaults.spriteClip -eq 0 -and !$schema.entityDefaults.flipX -and !$schema.entityDefaults.flipY) 'Sprites must default to the full unmirrored image'
        Assert-Meridian (!$clip.PSObject.Properties['id'] -and $clip.name -ceq 'Clip' -and $clip.columns -eq 1 -and
            $clip.rows -eq 1 -and $clip.fps -eq 12 -and $clip.frames -is [array] -and !$clip.frames.Count -and
            $schema.spriteFrameDefaults.cell -eq 0 -and $schema.spriteFrameDefaults.ticks -eq 1) 'Unexpected sprite clip or frame defaults'
        Assert-Meridian ($limits.clips -eq 4096 -and $limits.framesPerClip -eq 4096 -and $limits.totalFrames -eq 65536 -and
            $limits.axisCells -eq 256 -and $limits.fps -eq 1000 -and $limits.ticks -eq 1000000) 'Unexpected sprite limits'
        $lit = New-FixtureFile 'lit.meridian' @'
{"version":1,"spriteClips":[{"id":1},{"id":2,"frames":[{}]}],"fields":[{"id":1},{"id":2,"enabled":false}],
 "materials":[{"id":8}],"entities":[{"id":1,"material":8,"light":{"kind":"spot"}},
 {"id":2,"enabled":false,"light":{"kind":"point"}}]}
'@
        $report = Invoke-MeridianCommand @('inspect',$lit)
        Assert-Meridian ($report.lightCount -eq 1 -and $report.materialCount -eq 1) 'Expected one active light and one material'
        $material = $report.scene.materials[0]
        $material.PSObject.Properties.Remove('id')
        Assert-Meridian ((ConvertTo-Json $material -Compress) -ceq (ConvertTo-Json $schema.materialDefaults -Compress)) 'schema.materialDefaults differs from inspect'
        Assert-Meridian ($report.fieldCount -eq 2 -and !$report.scene.fields[1].enabled) 'Inspect dropped a disabled field'
        $field = $report.scene.fields[0]
        $field.PSObject.Properties.Remove('id')
        Assert-Meridian ((ConvertTo-Json $field -Compress) -ceq (ConvertTo-Json $defaults -Compress)) 'schema.fieldDefaults differs from inspect'
        $source = $report.scene.spriteClips[0]
        $source.PSObject.Properties.Remove('id')
        $first = $report.scene.spriteClips[1].frames[0]
        Assert-Meridian ($report.spriteClipCount -eq 2 -and (ConvertTo-Json $source -Compress) -ceq (ConvertTo-Json $clip -Compress) -and
            (ConvertTo-Json $first -Compress) -ceq (ConvertTo-Json $schema.spriteFrameDefaults -Compress)) 'Sprite defaults differ from inspect'
    }

    Test-InterfaceCase 'Unicode paths, nonoverwrite and large redirected JSON' {
        $blank = New-FixtureFile "$tag new.meridian"
        $saved = Invoke-MeridianCommand @('new','2.5D','--out',$blank)
        Assert-Meridian ($saved.output -ceq $blank -and $saved.entityCount -eq 0) 'Unicode output path changed'
        Assert-Preserved $blank @('new','2D')
        $inspection = Invoke-MeridianCommand @('inspect',$blank)
        Assert-Meridian ($inspection.scene.dimension -eq '2.5D' -and $inspection.scene.camera.fov -eq 42) 'Layered camera defaults missing'
        $items = (1..64 | ForEach-Object { '{"id":' + $_ + '}' }) -join ','
        $many = New-FixtureFile 'many.meridian' ('{"version":1,"entities":[' + $items + ']}')
        $large = Invoke-MeridianCommand @('inspect',$many)
        Assert-Meridian ($large.scene.entities.Count -eq 64 -and $large.scene.entities[63].id -eq 64) 'Truncated redirected stdout'
    }

    Test-InterfaceCase 'omitted fields, guarded patch, relative asset rebasing' {
        $valid = Invoke-MeridianCommand @('validate',$seed)
        Assert-Meridian ($valid.name -ceq $tag -and $valid.entityCount -eq 1) 'UTF-8 source name not preserved'
        Assert-Meridian ($valid.fieldCount -eq 0) 'Legacy scene gained a force field'
        Assert-Meridian ($valid.spriteClipCount -eq 0) 'Legacy scene gained a sprite clip'
        $edits = New-FixtureFile 'edits.json' @'
[{"op":"test","path":"/entities/0/id","value":42},
 {"op":"replace","path":"/entities/0/friction","value":0.25},
 {"op":"replace","path":"/entities/0/animation/speed","value":2},
 {"op":"add","path":"/fields/-","value":{"id":42}},
 {"op":"add","path":"/audio/-","value":{"path":"silent.wav","duration":0.25}}]
'@
        $patched = New-FixtureFile 'patched.meridian'
        $report = Invoke-MeridianCommand @('patch',$seed,$edits,'--out',$patched)
        Assert-Meridian ($report.audioClips -eq 1) 'Added audio missing from patch result'
        $after = (Invoke-MeridianCommand @('inspect',$patched)).scene
        Assert-Meridian ($after.fields.Count -eq 1 -and $after.fields[0].id -eq 42 -and
            $after.fields[0].kind -ceq 'inverseSquare') 'Cannot add a source to a legacy scene'
        Assert-Meridian ($after.entities[0].friction -eq 0.25 -and $after.entities[0].animation.speed -eq 2) 'Default fields not patched'
        Assert-Meridian ($after.audio[0].path -ceq (Join-Path $inputs 'silent.wav')) 'Relative audio resolved against the wrong folder'
        $merge = New-FixtureFile 'merge.json' '{"physics":{"hz":60},"name":null,"fields":null}'
        $merged = Invoke-MeridianCommand @('patch',$patched,$merge)
        Assert-Meridian ($merged.name -eq 'Untitled' -and $merged.physics.hz -eq 60 -and $merged.entities[0].id -eq 42) 'Merge patch did not restore default and preserve other fields'
        Assert-Meridian ($merged.fields -is [array] -and !$merged.fields.Count) 'Removing fields did not restore the empty list'
        Assert-Preserved $seed @('patch',$seed,$edits)
    }

    Test-InterfaceCase 'errors, guarded edits and invalid tick counts' {
        $wrong = New-FixtureFile 'wrong.json' '[{"op":"test","path":"/entities/0/id","value":999}]'
        $blocked = New-FixtureFile 'blocked.meridian'
        $null = Invoke-MeridianCommand @('patch',$seed,$wrong,'--out',$blocked) -Reject
        $null = Invoke-MeridianCommand @('unknown-command') -Reject
        $null = Invoke-MeridianCommand @('new','4D') -Reject
        foreach ($bad in @('-1','1.5','1000001')) {
            $null = Invoke-MeridianCommand @('step',$seed,$bad,'--out',$blocked) -Reject
        }
    }

    Test-InterfaceCase 'fixed ticks and a transient motion limit' {
        # Speeds 3, 6, 3 m/s give attempted travel 0.3, 0.6, 0.3 m.
        # Only tick two exceeds 0.45 m. The floor arrests the fall on that tick.
        $drop = New-FixtureFile 'drop.meridian' @'
{"version":1,"physics":{"hz":10,"gravity":[0,-30,0],"damping":0,"maxSubsteps":1},
 "entities":[{"id":1,"body":"static","position":[0,-0.5,0],"restitution":0},
             {"id":2,"body":"dynamic","position":[0,1.25,0],"restitution":0}]}
'@
        $zero = Invoke-MeridianCommand @('step',$drop,'0')
        $one = Invoke-MeridianCommand @('step',$drop,'1')
        Assert-Meridian ($zero.entities[1].position[1] -eq 1.25 -and [Math]::Abs($one.entities[1].position[1] - 0.95) -lt 1e-5) 'Zero or one tick produced the wrong position'
        $state = New-FixtureFile 'state.meridian'
        $run = Invoke-MeridianCommand @('step',$drop,'3','--out',$state)
        Assert-Meridian ($run.ticks -eq 3 -and $run.seconds -eq 0.3 -and !$run.lastTick.substepLimit) 'Final tick count or timing incorrect'
        Assert-Meridian ($run.contacts.Count -eq 1 -and $run.contacts[0].a -eq 1 -and $run.contacts[0].b -eq 2 -and
            [math]::Abs($run.contacts[0].normalImpulse - 3) -lt 1e-5) 'Last-tick support impulse incorrect'
        Assert-Meridian ((Invoke-MeridianCommand @('inspect',$state)).scene.entities[1].position[1] -eq 0.5) 'Saved physics pose incorrect'
        Assert-Meridian ($run.PSObject.Properties.Name -contains 'limits' -and $run.limits.firstTick -eq 2 -and
            $run.limits.substepTicks -eq 1 -and $run.limits.sweepTicks -eq 0 -and $run.limits.spinTicks -eq 0) 'Earlier substep limit missing from step report'
        Assert-FieldCounts $run.fieldTotals 0 0 0 0
        Assert-FieldCounts $run.lastTick.fields 0 0 0 0
        Assert-Meridian ($run.fieldCount -eq 0 -and $null -eq $run.fieldTotals.firstLimitTick) 'Solver limits leaked into field diagnostics'
        $clean = Invoke-MeridianCommand @('step',$drop,'1','--out',(New-FixtureFile 'clean.meridian'))
        Assert-Meridian ($null -eq $clean.limits.firstTick -and $clean.limits.substepTicks -eq 0) 'Clean run reported a limit'
    }

    Test-InterfaceCase 'field count boundary, strict input and atomic rejection' {
        $items = (1..64 | ForEach-Object { '{"id":' + $_ + '}' }) -join ','
        $prefix = '{"version":1,"dimension":"2D","entities":[],"fields":'
        $full = New-FixtureFile 'full-fields.meridian' ($prefix + '[' + $items + ']}')
        $zero = Invoke-MeridianCommand @('step',$full,'0','--out',(New-FixtureFile 'full-copy.meridian'))
        Assert-Meridian ($zero.fieldCount -eq 64 -and $null -eq $zero.fieldTotals.firstLimitTick) '64 fields or zero ticks mishandled'
        Assert-FieldCounts $zero.fieldTotals 0 0 0 0
        Assert-FieldCounts $zero.lastTick.fields 0 0 0 0
        $invalid = [ordered]@{
            overflow = '[' + $items + ',{"id":65}]'
            duplicate = '[{"id":1},{"id":1,"enabled":false}]'
            missingId = '[{"kind":"radial"}]'
            wrongType = '{"id":1}'
            unknownKind = '[{"id":1,"kind":"gravity"}]'
            unknownKey = '[{"id":1,"strenght":2}]'
            fractionalMask = '[{"id":1,"mask":1.5}]'
            overwideMask = '[{"id":1,"mask":2147483648}]'
            shortVector = '[{"id":1,"center":[0,0]}]'
            outOfPlane = '[{"id":1,"kind":"directional","direction":[0,0,1]}]'
            oversizedFeather = '[{"id":1,"radius":1,"feather":2}]'
        }
        $blocked = New-FixtureFile 'rejected-field.meridian'
        foreach ($key in $invalid.Keys) {
            $bad = New-FixtureFile "$key.meridian" ($prefix + $invalid[$key] + '}')
            try { $null = Invoke-MeridianCommand @('step',$bad,'1','--out',$blocked) -Reject }
            catch { throw "$key - $($_.Exception.Message)" }
        }
        $edits = New-FixtureFile 'invalid-fields.json' @'
[{"op":"replace","path":"/name","value":"must not persist"},
 {"op":"add","path":"/fields/-","value":{"id":1,"enabled":false,"accelerationLimit":10001}}]
'@
        $original = Get-MeridianDigest $seed
        $null = Invoke-MeridianCommand @('patch',$seed,$edits,'--out',$blocked) -Reject
        Assert-Meridian ($original -ceq (Get-MeridianDigest $seed) -and ![IO.File]::Exists($blocked)) 'Invalid source partially committed a patch'
    }

    Test-InterfaceCase 'planar force laws, sensor eligibility and category masks' {
        # Co-located targets have collisions disabled. Fields select by category.
        $scene = New-FixtureFile 'layered-fields.meridian' @'
{"version":1,"dimension":"2.5D","physics":{"hz":8,"gravity":[0,0,0],"damping":0},"fields":[
 {"id":1,"mask":2,"strength":125,"softening":3},
 {"id":2,"mask":4,"kind":"radial","strength":-8,"softening":8},
 {"id":3,"mask":8,"kind":"vortex","direction":[0,0,0],"strength":4,"speedLimit":8,"response":2},
 {"id":4,"enabled":false,"kind":"directional"},
 {"id":5,"mask":0,"kind":"directional"}],"entities":[
 {"id":1,"body":"dynamic","category":3,"mask":0,"sensor":true,"mass":20,"position":[4,0,90],"velocity":[0,0,7]},
 {"id":2,"body":"dynamic","category":4,"mask":0,"position":[4,0,-40]},
 {"id":3,"body":"dynamic","category":8,"mask":0,"position":[4,0,0]},
 {"id":4,"body":"dynamic","category":16,"mask":0,"position":[4,0,0]},
 {"id":5,"body":"kinematic","category":2,"mask":0,"position":[4,0,0]},
 {"id":6,"body":"dynamic","category":2,"mask":0,"position":[4,0,0],"enabled":false}]}
'@
        $valid = Invoke-MeridianCommand @('validate',$scene)
        Assert-Meridian ($valid.fieldCount -eq 5) 'Validate must include disabled and empty-mask fields'
        $state = Invoke-MeridianCommand @('step',$scene,'1')
        Assert-Meridian ($state.version -eq 1 -and $state.fields.Count -eq 5 -and
            !$state.PSObject.Properties['fieldTotals'] -and !$state.PSObject.Properties['ok']) 'Step stdout must remain a scene'
        $bodies = $state.entities
        # At r=4 the softened well gives -125*4/5^3 and the radial core gives +8*4/8.
        Assert-Meridian ($bodies[0].velocity[0] -eq -0.5 -and $bodies[0].position[2] -eq 90 -and
            $bodies[0].velocity[2] -eq 7 -and $bodies[1].velocity[0] -eq 0.5) 'Wrong central kick or changed Z layer'
        $flow = 8 * (1 - [math]::Exp(-2.0/8))
        Assert-Meridian ([math]::Abs($bodies[2].velocity[1] - $flow) -lt 1e-6) 'Vortex did not relax toward the capped flow'
        foreach ($body in $bodies[3..5]) {
            $v = $body.velocity
            Assert-Meridian ($v[0] -eq 0 -and $v[1] -eq 0 -and $v[2] -eq 0) "Unexpected acceleration on body $($body.id)"
        }
        $run = Invoke-MeridianCommand @('step',$scene,'1','--out',(New-FixtureFile 'layers-out.meridian'))
        Assert-FieldCounts $run.fieldTotals 3 3 0 0
        Assert-FieldCounts $run.lastTick.fields 3 3 0 0
        Assert-Meridian ($null -eq $run.fieldTotals.firstLimitTick) 'A speed-limited vortex target is not an acceleration clip'
    }

    Test-InterfaceCase 'delayed field, smooth rise, feather and clock reset' {
        # At 2 m onset is 3/8 s. The 1/8 s smooth rise ends with tick two.
        # Mean rise 1/2 and spatial weight 1/2 give 16 * (1/8) / 4 = 0.5 m/s.
        $scene = New-FixtureFile 'delayed.meridian' @'
{"version":1,"physics":{"hz":4,"gravity":[0,0,0],"damping":0},
 "fields":[{"id":1,"kind":"directional","direction":[0,4,0],"strength":40,"accelerationLimit":16,
            "radius":3,"feather":2,"start":0.125,"propagationSpeed":8,"rise":0.125}],
 "entities":[{"id":1,"body":"dynamic","position":[2,0,0]}]}
'@
        $saved = New-FixtureFile 'delayed-out.meridian'
        $run = Invoke-MeridianCommand @('step',$scene,'2','--out',$saved)
        Assert-FieldCounts $run.fieldTotals 1 1 1 0
        Assert-FieldCounts $run.lastTick.fields 1 1 1 0
        Assert-Meridian ($run.fieldCount -eq 1 -and $run.fieldTotals.firstLimitTick -eq 2 -and
            !$run.lastTick.fields.PSObject.Properties['firstLimitTick'] -and $null -eq $run.limits.firstTick) 'Source limit attributed to the wrong tick or solver'
        $end = (Invoke-MeridianCommand @('inspect',$saved)).scene
        Assert-Meridian ($end.entities[0].velocity[1] -eq 0.5 -and $end.entities[0].position[1] -eq 0.125 -and
            $end.fields[0].propagationSpeed -eq 8 -and $end.fields[0].rise -eq 0.125) 'Delayed kick or source did not survive saving'
        $reset = Invoke-MeridianCommand @('step',$saved,'1')
        Assert-Meridian ($reset.entities[0].velocity[1] -eq 0.5 -and $reset.entities[0].position[1] -eq 0.25) 'Reload did not restart field time at zero'
        Assert-Preserved $scene @('step',$scene,'2')
    }

    Test-InterfaceCase 'late aggregate field limit survives a clean final tick' {
        # Two aligned drives clip to (6000,8000,0) on tick two. The body leaves
        # both regions. A second body at a radial center counts on every tick.
        $scene = New-FixtureFile 'aggregate.meridian' @'
{"version":1,"physics":{"hz":128,"gravity":[0,0,0],"damping":0},"fields":[
 {"id":1,"kind":"directional","direction":[3,4,0],"radius":0.25,"feather":0,"strength":8000,"accelerationLimit":10000,"start":0.0078125},
 {"id":2,"kind":"directional","direction":[6,8,0],"radius":0.25,"feather":0,"strength":8000,"accelerationLimit":10000,"start":0.0078125},
 {"id":3,"kind":"radial","center":[100,0,0]}],"entities":[
 {"id":1,"body":"dynamic","size":[2,2,2]},{"id":2,"body":"dynamic","position":[100,0,0]}]}
'@
        $saved = New-FixtureFile 'aggregate-out.meridian'
        $run = Invoke-MeridianCommand @('step',$scene,'3','--out',$saved)
        Assert-FieldCounts $run.fieldTotals 4 5 0 1
        Assert-FieldCounts $run.lastTick.fields 1 1 0 0
        Assert-Meridian ($run.fieldTotals.firstLimitTick -eq 2 -and $null -eq $run.limits.firstTick) 'Earlier aggregate clipping lost or counted as a solver limit'
        $end = ConvertFrom-Json -InputObject ([IO.File]::ReadAllText($saved,$utf8))
        Assert-Meridian ($end.entities[0].velocity[0] -eq 46.875 -and $end.entities[0].velocity[1] -eq 62.5) 'Combined kick must preserve direction and cap vector magnitude'
    }

    Test-InterfaceCase 'impact limits count affected ticks' {
        # 200 m of travel per tick between walls 1.7 m apart exceeds 64 impacts.
        $scene = New-FixtureFile 'corridor.meridian' @'
{"version":1,"physics":{"hz":30,"gravity":[0,0,0],"damping":0,"continuous":true},"entities":[
 {"id":1,"body":"static","position":[-1,0,0],"size":[0.1,1,1],"restitution":1},
 {"id":2,"body":"static","position":[1,0,0],"size":[0.1,1,1],"restitution":1},
 {"id":3,"body":"dynamic","collider":"sphere","size":[0.2,0.2,0.2],"velocity":[6000,0,0],"restitution":1}]}
'@
        $run = Invoke-MeridianCommand @('step',$scene,'2','--out',(New-FixtureFile 'corridor-out.meridian'))
        Assert-Meridian ($run.limits.firstTick -eq 1 -and $run.limits.sweepTicks -eq 2 -and
            $run.limits.substepTicks -eq 0 -and $run.lastTick.sweepLimit -and
            $run.lastTick.sweepEvents -eq 64) 'Impact cap conflated events, ticks or substeps'
    }

    Test-InterfaceCase 'support reaction with and without a distant rotated collider' {
        # Two resting 1 kg boxes transmit 2*g*dt to the floor. A distant
        # rotated collider selects the rigid solver without touching either.
        $stack = @'
{"version":1,"physics":{"hz":120,"gravity":[0,-9.81,0],"damping":0},"entities":[
 {"id":1,"body":"static","position":[0,-0.5,0],"friction":0,"restitution":0},
 {"id":2,"body":"dynamic","position":[0,0.5,0],"friction":0,"restitution":0},
 {"id":3,"body":"dynamic","position":[0,1.5,0],"friction":0,"restitution":0}
'@
        foreach ($mode in @('locked','rigid')) {
            $extra = ''
            if ($mode -eq 'rigid') {
                $extra = ',{"id":4,"body":"static","position":[12,0,0],"rotateBody":true,"rotation":[0,45,0]}'
            }
            $scene = New-FixtureFile "$mode.meridian" ($stack + $extra + ']}')
            $out = New-FixtureFile "$mode-out.meridian"
            $run = Invoke-MeridianCommand @('step',$scene,'1','--out',$out)
            Assert-Meridian ($run.contacts.Count -eq 2 -and $run.contacts[0].a -eq 1 -and
                [Math]::Abs($run.contacts[0].normalImpulse - 2*9.81/120) -lt 1e-5 -and
                [Math]::Abs($run.contacts[1].normalImpulse - 9.81/120) -lt 1e-5) "$mode solver reported incorrect load"
        }
    }

    Test-InterfaceCase 'sprite defaults, guarded edits and sheet path round-trip' {
        $valid = Invoke-MeridianCommand @('validate',$spriteScene)
        Assert-Meridian ($valid.spriteClipCount -eq 1) 'Validate missed the referenced clip'
        $patch = New-FixtureFile 'sprite-edits.json' @'
[{"op":"test","path":"/spriteClips/0/frames/1/ticks","value":1},
 {"op":"replace","path":"/spriteClips/0/name","value":"Meridian \u0394\u6c34"},
 {"op":"replace","path":"/entities/0/animation/speed","value":-1},
 {"op":"replace","path":"/entities/0/animation/offset","value":0.125},
 {"op":"replace","path":"/entities/0/animation/loop","value":false}]
'@
        $saved = New-FixtureFile 'sheet-copy.meridian'
        $report = Invoke-MeridianCommand @('patch',$spriteScene,$patch,'--out',$saved)
        $scene = (Invoke-MeridianCommand @('inspect',$saved)).scene
        $clip = $scene.spriteClips[0]
        $sprite = $scene.entities[0]
        Assert-Meridian ($report.spriteClipCount -eq 1 -and $clip.id -eq 47 -and $clip.name -ceq $tag -and
            $clip.columns -eq 2 -and $clip.rows -eq 1 -and $clip.fps -eq 100 -and $clip.frames.Count -eq 2 -and
            $clip.frames[0].cell -eq 0 -and $clip.frames[0].ticks -eq 29 -and $clip.frames[1].cell -eq 1 -and
            $clip.frames[1].ticks -eq 1) 'Saved clip lost its name, layout or frame timing'
        Assert-Meridian ($sprite.path -ceq (Join-Path $inputs 'sheet.png') -and $sprite.spriteClip -eq 47 -and
            $sprite.flipX -and $sprite.flipY -and $sprite.animation.clip -eq -1 -and $sprite.animation.speed -eq -1 -and
            $sprite.animation.offset -eq 0.125 -and !$sprite.animation.loop -and !$scene.PSObject.Properties['sampleTime']) 'Saved sprite lost its source, mirrors or playback settings'
    }

    Test-InterfaceCase 'invalid sprite references and frame data leave no output' {
        $invalid = [ordered]@{
            missing = '{"spriteClips":[]}'
            disabled = '{"entities":[{"id":1,"shape":"sprite","path":"sheet.png","enabled":false,"spriteClip":48}]}'
            modelTrack = '{"entities":[{"id":1,"shape":"sprite","path":"sheet.png","animation":{"clip":0}}]}'
            duplicate = '{"spriteClips":[{"id":47},{"id":47}]}'
            wrongShape = '{"entities":[{"id":1,"spriteClip":47}]}'
            wrongMirror = '{"entities":[{"id":1,"flipY":true}]}'
            cell = '{"spriteClips":[{"id":47,"columns":2,"frames":[{"cell":2}]}]}'
            duration = '{"spriteClips":[{"id":47,"frames":[{"ticks":0}]}]}'
            fraction = '{"spriteClips":[{"id":47,"frames":[{"ticks":1.5}]}]}'
            typo = '{"spriteClips":[{"id":47,"frames":[{"tick":2}]}]}'
        }
        $before = Get-MeridianDigest $spriteScene
        $blocked = New-FixtureFile 'blocked-sprite.meridian'
        foreach ($key in $invalid.Keys) {
            $patch = New-FixtureFile "sprite-$key.json" $invalid[$key]
            try { $null = Invoke-MeridianCommand @('patch',$spriteScene,$patch,'--out',$blocked) -Reject }
            catch { throw "$key - $($_.Exception.Message)" }
        }
        Assert-Meridian ($before -ceq (Get-MeridianDigest $spriteScene) -and ![IO.File]::Exists($blocked)) 'Invalid sprite patch changed the input or created a file'
    }

    Test-InterfaceCase 'WARP frame pixels and PNG nonoverwrite' {
        Add-Type -AssemblyName System.Drawing
        $png = New-FixtureFile "$tag.png"
        $words = @('render',$movieScene,'--width','320','--height','180','--time','0.125','--warp')
        $frame = Invoke-MeridianCommand ($words + @('--out',$png))
        Assert-Meridian ($frame.software -and $frame.frames -eq 1 -and $frame.time -eq 0.125 -and
            $frame.lastFrame.draws -eq 1 -and $frame.bytes -eq [IO.FileInfo]::new($png).Length) 'Frame report inconsistent'
        $image = [Drawing.Bitmap]::new($png)
        try {
            $center = $image.GetPixel(160,90)
            Assert-Meridian ($image.RawFormat.Guid -eq [Drawing.Imaging.ImageFormat]::Png.Guid -and
                $image.Width -eq 320 -and $image.Height -eq 180 -and $center.R -gt 230 -and
                $center.G -lt 30 -and $center.B -lt 30 -and $image.GetPixel(2,2).R -lt 150) 'Wrong PNG format, dimensions or colors'
        } finally { $image.Dispose() }
        Assert-Preserved $png $words
    }

    Test-InterfaceCase 'WARP sprite tick boundaries, mirrored cells and loop' {
        Add-Type -AssemblyName System.Drawing
        # Two 4x4 cells. The first is red. The second has four distinct corners.
        $sheet = [Drawing.Bitmap]::new(8,4)
        try {
            $paint = [Drawing.Graphics]::FromImage($sheet)
            try {
                $paint.Clear([Drawing.Color]::Red)
                $paint.FillRectangle([Drawing.Brushes]::Blue,4,0,2,2)
                $paint.FillRectangle([Drawing.Brushes]::Lime,6,0,2,2)
                $paint.FillRectangle([Drawing.Brushes]::Yellow,4,2,2,2)
                $paint.FillRectangle([Drawing.Brushes]::Magenta,6,2,2,2)
            } finally { $paint.Dispose() }
            $sheet.Save((New-FixtureFile 'inputs\sheet.png'),[Drawing.Imaging.ImageFormat]::Png)
        } finally { $sheet.Dispose() }

        # Both first timestamps become the same float. Even as a double,
        # 0.29 * 100 rounds below 29. The exact boundary selects the second cell.
        $red = @(0xff0000,0xff0000,0xff0000,0xff0000)
        $probes = [ordered]@{
            '0.289999999' = $red
            '0.29' = @(0xff00ff,0xffff00,0x00ff00,0x0000ff)
            '0.30' = $red
        }
        foreach ($time in $probes.Keys) {
            $out = New-FixtureFile "sprite-$time.png"
            $frame = Invoke-MeridianCommand @('render',$spriteScene,'--width','64','--height','64','--time',$time,'--warp','--out',$out)
            $seconds = [double]::Parse($time,[Globalization.CultureInfo]::InvariantCulture)
            Assert-Meridian ($frame.software -and $frame.spriteClipCount -eq 1 -and
                [math]::Abs([double]$frame.time - $seconds) -lt 1e-14) "Sprite timestamp changed at $time s"
            $image = [Drawing.Bitmap]::new($out)
            try {
                for ($i = 0; $i -lt 4; $i++) {
                    $rgb = $image.GetPixel(20 + 24 * ($i % 2),20 + 24 * ($i -shr 1)).ToArgb() -band 0xffffff
                    Assert-Meridian ($rgb -eq $probes[$time][$i]) "Sprite at $time s, quadrant $i returned RGB $($rgb.ToString('X6'))"
                }
            } finally { $image.Dispose() }
        }
        # The document is valid, but the decoded image is eight pixels wide.
        $badGrid = New-FixtureFile 'inputs\bad-grid.meridian' @'
{"version":1,"dimension":"2D","spriteClips":[{"id":47,"columns":3}],
 "entities":[{"id":1,"shape":"sprite","path":"sheet.png","spriteClip":47}]}
'@
        $blocked = New-FixtureFile 'bad-grid.png'
        $failure = Invoke-MeridianCommand @('render',$badGrid,'--width','64','--height','64','--warp','--out',$blocked) -Reject
        Assert-Meridian ($failure.error -match 'divisible|clip grid') 'Image dimensions failed without a sprite-grid diagnostic'
    }

    Test-InterfaceCase 'WARP movie, PCM fixture and MP4 sample tables' {
        $mp4 = New-FixtureFile "$tag.mp4"
        $words = @('movie',$movieScene,'--width','320','--height','180','--fps','24','--warp')
        $movie = Invoke-MeridianCommand ($words + @('--out',$mp4)) -OptionalCodec
        if ($codecMissing) { return }
        Assert-Meridian ($movie.software -and $movie.frames -eq 6 -and $movie.fps -eq 24 -and
            $movie.audioClips -eq 1 -and $movie.bytes -eq [IO.FileInfo]::new($mp4).Length) 'Movie report inconsistent'
        Assert-MovieTracks $mp4
        Assert-Preserved $mp4 $words
    }

    Test-InterfaceCase 'missing asset mid-export leaves no files' {
        $lost = New-FixtureFile 'lost.meridian' @'
{"version":1,"dimension":"2D","duration":0.25,"entities":[
 {"id":1,"shape":"sprite","path":"absent.png","keys":[{"time":0,"position":[999,0,0]},{"time":0.125,"cut":true}]}]}
'@
        $null = Invoke-MeridianCommand @('validate',$lost)
        $common = @($lost,'--width','320','--height','180','--warp')
        $first = Invoke-MeridianCommand (@('render') + $common + @('--time','0','--out',(New-FixtureFile 'early.png')))
        Assert-Meridian ($first.lastFrame.culled -eq 1) 'Missing asset must start offscreen for the mid-export test'
        $result = Invoke-MeridianCommand (@('render') + $common + @('--time','0.2','--out',(New-FixtureFile 'bad.png'))) -Reject
        Assert-Meridian ($result.error -match 'absent\.png') 'Frame failure omitted the missing asset'
        if (!$codecMissing) {
            $result = Invoke-MeridianCommand (@('movie') + $common + @('--fps','24','--out',(New-FixtureFile 'bad.mp4'))) -Reject
            Assert-Meridian ($result.error -match 'absent\.png') 'Movie failed for an unexpected reason'
        }
    }
} finally {
    # No recursive deletion. Remove registered test files and native staging
    # files in our two private directories. Leave unexpected files untouched.
    foreach ($dir in @($inputs, $scratch)) {
        if (![IO.Directory]::Exists($dir)) { continue }
        foreach ($file in [IO.Directory]::GetFiles($dir)) {
            if ($owned.Contains($file)) {
                [IO.File]::Delete($file)
            } elseif ([IO.Path]::GetFileName($file) -match '^(\{[0-9a-f-]{36}\}\.mp4|.+\.\d+\.\d+\.part)$') {
                $failures.Add("Orphan export staging file $file")
                [IO.File]::Delete($file)
            }
        }
        [IO.Directory]::Delete($dir, $false)
    }
}
Assert-Meridian (((Get-MeridianDigest $console) + ' ' + (Get-MeridianDigest $studio)) -ceq $binaries) 'Binaries changed during the test'
Write-Output "$checks checks across $calls process invocations"
if ($failures.Count) { throw ($failures -join [Environment]::NewLine) }
if ($codecMissing) { Write-Output "Movie check skipped, encoder unavailable - $codecMissing"; exit 77 }
