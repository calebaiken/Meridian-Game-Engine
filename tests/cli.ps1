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
        $lit = New-FixtureFile 'lit.meridian' @'
{"version":1,"materials":[{"id":8}],"entities":[{"id":1,"material":8,"light":{"kind":"spot"}},
 {"id":2,"enabled":false,"light":{"kind":"point"}}]}
'@
        $report = Invoke-MeridianCommand @('inspect',$lit)
        Assert-Meridian ($report.lightCount -eq 1 -and $report.materialCount -eq 1) 'Expected one active light and one material'
        $material = $report.scene.materials[0]
        $material.PSObject.Properties.Remove('id')
        Assert-Meridian ((ConvertTo-Json $material -Compress) -ceq (ConvertTo-Json $schema.materialDefaults -Compress)) 'schema.materialDefaults differs from inspect'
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
        $edits = New-FixtureFile 'edits.json' @'
[{"op":"test","path":"/entities/0/id","value":42},
 {"op":"replace","path":"/entities/0/friction","value":0.25},
 {"op":"replace","path":"/entities/0/animation/speed","value":2},
 {"op":"add","path":"/audio/-","value":{"path":"silent.wav","duration":0.25}}]
'@
        $patched = New-FixtureFile 'patched.meridian'
        $report = Invoke-MeridianCommand @('patch',$seed,$edits,'--out',$patched)
        Assert-Meridian ($report.audioClips -eq 1) 'Added audio missing from patch result'
        $after = (Invoke-MeridianCommand @('inspect',$patched)).scene
        Assert-Meridian ($after.entities[0].friction -eq 0.25 -and $after.entities[0].animation.speed -eq 2) 'Default fields not patched'
        Assert-Meridian ($after.audio[0].path -ceq (Join-Path $inputs 'silent.wav')) 'Relative audio resolved against the wrong folder'
        $merge = New-FixtureFile 'merge.json' '{"physics":{"hz":60},"name":null}'
        $merged = Invoke-MeridianCommand @('patch',$patched,$merge)
        Assert-Meridian ($merged.name -eq 'Untitled' -and $merged.physics.hz -eq 60 -and $merged.entities[0].id -eq 42) 'Merge patch did not restore default and preserve other fields'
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
        $clean = Invoke-MeridianCommand @('step',$drop,'1','--out',(New-FixtureFile 'clean.meridian'))
        Assert-Meridian ($null -eq $clean.limits.firstTick -and $clean.limits.substepTicks -eq 0) 'Clean run reported a limit'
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
