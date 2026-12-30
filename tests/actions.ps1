# Windows PowerShell 5.1. Supply a trusted local build or installation.
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Cli)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$checks = 0
$calls = 0
$utf8 = [Text.UTF8Encoding]::new($false, $true)

function Assert-Replay([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message (line $($MyInvocation.ScriptLineNumber))" }
    $script:checks++
}

function Get-ReplayDigest([string]$Path) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        $file = [IO.File]::OpenRead($Path)
        try { return [BitConverter]::ToString($hash.ComputeHash($file)).Replace('-','') }
        finally { $file.Dispose() }
    } finally { $hash.Dispose() }
}

function Invoke-Replay([string[]]$Words, [switch]$Player, [switch]$Reject) {
    $process = [Diagnostics.Process]::new()
    try {
        $info = $process.StartInfo
        $info.FileName = $console
        if ($Player) {
            Assert-Replay ($Words -contains '--snapshot' -and (Get-ReplayDigest $hostExe) -ceq $playerHash) 'Expected a verified snapshot player'
            $info.FileName = $hostExe
        }
        # Generated paths contain no quotes or trailing path separators.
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
            throw "Timeout in replay call $calls"
        }
        if (![Threading.Tasks.Task]::WaitAll([Threading.Tasks.Task[]]@($stdout,$stderr),2000)) {
            throw 'Timed out draining replay output'
        }
        $status = $process.ExitCode
        $outText = $stdout.Result
        $errText = $stderr.Result
    } finally { $process.Dispose() }
    if ($Reject) {
        Assert-Replay ($status -ne 0 -and !$outText -and $errText.Trim().Length -gt 0) "Expected diagnosed rejection in call $calls"
        if (!$Player) {
            $errorDoc = ConvertFrom-Json -InputObject $errText
            Assert-Replay ($status -eq 1 -and $errorDoc.ok -eq $false -and $errorDoc.error.Length -gt 0) 'Expected CLI JSON error'
        }
        return
    }
    Assert-Replay ($status -eq 0 -and !$errText) "Exit $status in call $calls. $errText"
    if ($Player) { return }
    $doc = ConvertFrom-Json -InputObject $outText
    if ($Words[0] -eq 'step' -and $Words -notcontains '--out') {
        Assert-Replay ($doc.version -eq 1 -and !$doc.PSObject.Properties['ok']) 'Expected a scene on stdout'
    } else {
        Assert-Replay ($doc.ok -eq $true) 'Expected a CLI success report'
    }
    return $doc
}

function Assert-Counts($Report) {
    Assert-Replay ($Report.actionCount -eq 2 -and $Report.responseCount -eq 4) 'Authored action or response count changed'
}

function Assert-Pose($Scene, [double]$X, [double]$Y, [double]$Vx, [double]$Vy) {
    $body = $Scene.entities[0]
    Assert-Replay ($Scene.entities.Count -eq 1 -and $body.id -eq 1 -and $Scene.actions[0].id -eq 107 -and
        $Scene.actions[1].id -eq 3 -and ($body.responses.action -join ',') -ceq '107,107,107,3') 'Replay changed authored IDs'
    foreach ($field in 'position','velocity') {
        Assert-Replay ($body.PSObject.Properties[$field] -and $body.$field -is [array] -and
            $body.$field.Count -eq 3) "Missing or incomplete $field"
        foreach ($component in $body.$field) {
            Assert-Replay (($component -is [decimal] -or $component -is [double] -or
                $component -is [long] -or $component -is [int]) -and
                ![double]::IsNaN($component) -and ![double]::IsInfinity($component)) "Missing or non-finite $field component"
        }
    }
    # The 1 m box can take three or five float substeps. Bound the position norm only.
    $dx = [double]$body.position[0] - $X
    $dy = [double]$body.position[1] - $Y
    $distance = [Math]::Sqrt($dx*$dx + $dy*$dy)
    Assert-Replay ($distance -le 1e-6 -and $body.position[2] -eq 0 -and $body.velocity[0] -eq $Vx -and
        $body.velocity[1] -eq $Vy -and $body.velocity[2] -eq 0) "Expected ($X,$Y) at ($Vx,$Vy), got ($($body.position -join ',')) at ($($body.velocity -join ',')), error $distance m"
}

function Test-ReplayPose([string]$Name, [string]$Events, [double]$X, [double]$Y, [double]$Vx, [double]$Vy) {
    $file = "$root\$Name.json"
    $saved = "$root\$Name.meridian"
    $reference = "$root\$Name-cli.png"
    $snapshot = "$root\$Name-player.png"
    [IO.File]::WriteAllText($file, $Events, $utf8)
    $step = @('step',$source,'4','--input',$file)
    $direct = Invoke-Replay $step
    Assert-Pose $direct $X $Y $Vx $Vy
    $report = Invoke-Replay ($step + @('--out',$saved))
    Assert-Counts $report
    Assert-Replay ($report.ticks -eq 4 -and $report.seconds -eq 1 -and $report.inputEvents -eq 7 -and
        $report.output -ceq $saved) 'Step timing, event count or destination changed'
    $inspect = Invoke-Replay @('inspect',$saved)
    Assert-Counts $inspect
    Assert-Pose $inspect.scene $X $Y $Vx $Vy
    foreach ($field in 'position','velocity') {
        for ($axis = 0; $axis -lt 3; $axis++) {
            Assert-Replay ($direct.entities[0].$field[$axis] -eq $inspect.scene.entities[0].$field[$axis]) "$Name $field axis $axis differs after saving"
        }
    }
    $render = @('--width','160','--height','80','--warp')
    $frame = Invoke-Replay (@('render',$saved,'--out',$reference) + $render)
    Assert-Replay ($frame.software -and $frame.frames -eq 1) 'Expected a single WARP reference'
    $play = @($source,'--snapshot',$snapshot,'--ticks','4','--input',$file,'--mute') + $render
    Invoke-Replay $play -Player
    $hash = Get-ReplayDigest $snapshot
    Assert-Replay ($hash -ceq (Get-ReplayDigest $reference)) "$Name player frame differs from stepped CLI scene"
    $image = [Drawing.Bitmap]::new($snapshot)
    try {
        # A 10 m vertical span gives 8 pixels per metre. Probe both the new and vacated centers.
        $center = $image.GetPixel([int](80 + 8*$X),[int](40 - 8*$Y))
        Assert-Replay ($image.Width -eq 160 -and $image.Height -eq 80 -and $center.R -gt 200 -and
            $center.G -lt 30 -and $center.B -lt 30 -and $image.GetPixel(48,40).R -lt 30) "$Name body did not reach the expected pixel"
    } finally { $image.Dispose() }
    if ($Name -eq 'tap') {
        $before = Get-ReplayDigest $saved
        Invoke-Replay ($step + @('--out',$saved)) -Reject
        Invoke-Replay $play -Player -Reject
        Assert-Replay ($before -ceq (Get-ReplayDigest $saved) -and $hash -ceq (Get-ReplayDigest $snapshot)) 'Existing outputs changed'
    }
    Assert-Replay ([IO.File]::ReadAllText($file,$utf8) -ceq $Events) 'Replay file modified'
    Write-Output "$Name within 1e-6 m of ($X,$Y), velocity ($Vx,$Vy) exact, frame matched CLI"
}

function Test-InvalidReplay([string]$Case, [string]$Text, [switch]$Both) {
    [IO.File]::WriteAllText($eventsFile, $Text, $utf8)
    try {
        Invoke-Replay @('step',$source,'4','--input',$eventsFile,'--out',$blockedScene) -Reject
        if ($Both) {
            Invoke-Replay @($source,'--snapshot',$blockedPng,'--input',$eventsFile,'--ticks','4','--warp','--mute') -Player -Reject
        }
        Assert-Replay (!(Test-Path -LiteralPath $blockedScene) -and !(Test-Path -LiteralPath $blockedPng)) 'Rejected replay created output'
    } catch { throw "$Case failed. $($_.Exception.Message)" }
}

$console = (Get-Item -LiteralPath $Cli).FullName
if ($console -notmatch '^[A-Za-z]:\\.*\\meridian-cli\.exe$') { throw 'Supply a trusted local meridian-cli.exe' }
$bin = [IO.Path]::GetDirectoryName($console)
$hostExe = "$bin\MeridianPlayer.exe"
foreach ($exe in $console,"$bin\Meridian.exe",$hostExe) {
    $item = Get-Item -LiteralPath $exe
    Assert-Replay (!$item.PSIsContainer -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) 'Expected adjacent regular executables'
}
$playerHash = Get-ReplayDigest $hostExe
$editorHash = Get-ReplayDigest "$bin\Meridian.exe"
Write-Output "SHA256 player $playerHash"
Write-Output "SHA256 editor $editorHash"
$delta = [char]0x0394
$leaf = "Meridian replay $delta " + [guid]::NewGuid().ToString('N')
$parent = Split-Path -Parent (Join-Path ([IO.Path]::GetTempPath()) $leaf)
$root = (New-Item -Path $parent -Name $leaf -ItemType Directory).FullName
try {
    Add-Type -AssemblyName System.Drawing
    $source = "$root\probe.meridian"
    $eventsFile = "$root\events $delta.json"
    $blockedScene = "$root\blocked.meridian"
    $blockedPng = "$root\blocked.png"
    $scene = @'
{"version":1,"dimension":"2D","style":"clean","duration":1,
 "environment":{"background":[0,0,0],"shadows":false},"physics":{"hz":4,"gravity":[0,0,0],"damping":0},
 "actions":[{"id":107,"name":"Thrust","bindings":[]},{"id":3,"name":"Trim\u0394","bindings":["E"]}],
 "entities":[{"id":1,"shape":"box","size":[1,1,1],"color":[1,0,0],"body":"dynamic","position":[-4,0,0],
   "responses":[{"action":107,"kind":"accelerate","vector":[8,0,0]},
                {"action":107,"kind":"onPress","vector":[0,2,0]},
                {"action":107,"kind":"onRelease","vector":[0,-1,0]},
                {"action":3,"kind":"onPress","vector":[2,0,0]}]}]}
'@
    [IO.File]::WriteAllText($source, $scene, $utf8)
    $original = Get-ReplayDigest $source

    $contract = (Invoke-Replay @('schema')).input
    Assert-Replay ($contract.maxEvents -eq 16384 -and $contract.maxBytes -eq 1048576 -and $contract.tickOrigin -eq 0) 'Unexpected replay limits or tick origin'
    $tokens = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789'.ToCharArray() | ForEach-Object { [string]$_ }
    $tokens += 'Space Left Right Up Down Enter Tab Backspace Shift Ctrl Alt PadA PadB PadX PadY PadUp PadDown PadLeft PadRight PadLB PadRB PadStart PadBack'.Split(' ')
    Assert-Replay ($contract.bindings.Count -eq $tokens.Count -and
        !($tokens | Where-Object { $contract.bindings -cnotcontains $_ })) 'Incorrect physical binding tokens'
    Assert-Replay ($contract.responses.Count -eq 3 -and
        !(@('accelerate','onPress','onRelease') | Where-Object { $contract.responses -cnotcontains $_ })) 'Unexpected response kinds'
    Assert-Counts (Invoke-Replay @('validate',$source))
    $details = Invoke-Replay @('inspect',$source)
    Assert-Counts $details
    Assert-Replay ($details.scene.actions[0].bindings.Count -eq 0 -and $details.scene.actions[1].name -ceq "Trim$delta" -and
        $details.scene.entities[0].responses[3].action -eq 3) 'Lost the unbound action, Unicode name or sparse action ID'
    $patch = "$root\patch.json"
    [IO.File]::WriteAllText($patch, '{"name":"Action probe"}', $utf8)
    Assert-Counts (Invoke-Replay @('patch',$source,$patch,'--out',"$root\patched.meridian"))

    [IO.File]::WriteAllText($eventsFile, '[]', $utf8)
    Assert-Pose (Invoke-Replay @('step',$source,'0','--input',$eventsFile)) -4 0 0 0
    Assert-Pose (Invoke-Replay @('step',$source,'4','--input',$eventsFile)) -4 0 0 0
    Assert-Pose (Invoke-Replay @('step',$source,'4')) -4 0 0 0
    Invoke-Replay @($source,'--snapshot',$blockedPng,'--mode','sequence','--time','0','--input',$eventsFile,'--mute','--warp') -Player -Reject
    Assert-Replay (!(Test-Path -LiteralPath $blockedPng)) 'Sequence accepted simulation input'

    # A repeated down fires one press. Holding through tick 1 adds a second velocity increment.
    # Tick 2 releases Thrust and taps Trim. At its end the body is at (-1,1.25) with v=(6,1).
    $prefix = @'
[{"tick":0,"action":"Thrust","down":true},{"tick":0,"action":"Thrust","down":true},
 {"tick":2,"action":"Thrust","down":false},
 {"tick":2,"action":"Trim\u0394","down":true},{"tick":2,"action":"Trim\u0394","down":false},
'@
    $prefix = $prefix.Replace('\u0394',[string]$delta)
    $down = '{"tick":3,"action":"Thrust","down":true}'
    $up = '{"tick":3,"action":"Thrust","down":false}'
    Test-ReplayPose 'tap' ($prefix + $down + ',' + $up + ']') 0.5 1.75 6 2
    Test-ReplayPose 'hold' ($prefix + $up + ',' + $down + ']') 1 2 8 3
    Assert-Replay ((Get-ReplayDigest "$root\tap-player.png") -cne (Get-ReplayDigest "$root\hold-player.png")) 'Reversing input order had no visual effect'
    Assert-Pose (Invoke-Replay @('step',"$root\hold.meridian",'1','--input',$eventsFile)) 3 2.75 8 3

    $beforeErrors = @(Get-ChildItem -LiteralPath $root -Force).Count
    $bad = [ordered]@{
        root = '{}'
        record = '[false]'
        missing = '[{"tick":0,"action":"Thrust"}]'
        extra = '[{"tick":0,"action":"Thrust","down":true,"typo":0}]'
        duplicate = '[{"tick":0,"action":"Thrust","down":true,"d\u006fwn":false}]'
        overflow = '[{"tick":1e999,"action":"Thrust","down":true}]'
        fraction = '[{"tick":0.5,"action":"Thrust","down":true}]'
        negative = '[{"tick":-1,"action":"Thrust","down":true}]'
        quoted = '[{"tick":"0","action":"Thrust","down":true}]'
        actionType = '[{"tick":0,"action":107,"down":true}]'
        downType = '[{"tick":0,"action":"Thrust","down":1}]'
        binding = '[{"tick":0,"action":"E","down":true}]'
        case = '[{"tick":0,"action":"thrust","down":true}]'
        end = '[{"tick":4,"action":"Thrust","down":true}]'
        order = '[{"tick":1,"action":"Thrust","down":true},{"tick":0,"action":"Thrust","down":false}]'
        late = '[{"tick":0,"action":"Thrust","down":true},{"tick":3,"action":"Unknown","down":false}]'
    }
    foreach ($name in $bad.Keys) {
        Test-InvalidReplay $name $bad[$name] -Both:($name -in 'end','order','late','downType')
    }
    Invoke-Replay @('step',$source,'4','--input',"$root\absent.json",'--out',$blockedScene) -Reject
    Invoke-Replay @($source,'--snapshot',$blockedPng,'--ticks','4','--input',"$root\absent.json",'--warp','--mute') -Player -Reject
    Invoke-Replay @('step',$source,'4','--input',"$root\tap.json",'--input',"$root\hold.json",'--out',$blockedScene) -Reject

    # Both caps are tested independently. The last byte matters even when it is whitespace.
    $event = '{"tick":0,"action":"Thrust","down":true}'
    $batch = '[' + (($event + ',') * 16383) + $event + ']'
    [IO.File]::WriteAllText($eventsFile, $batch, $utf8)
    Assert-Pose (Invoke-Replay @('step',$source,'1','--input',$eventsFile)) -3.5 0.5 2 2
    Test-InvalidReplay 'event count' ('[' + $event + ',' + $batch.Substring(1)) -Both
    $wide = '[{"tick":0,"action":"Trim' + $delta + '","down":true}]'
    $full = $wide + (' ' * (1048576 - $utf8.GetByteCount($wide)))
    [IO.File]::WriteAllText($eventsFile, $full, $utf8)
    Assert-Replay ((Get-Item -LiteralPath $eventsFile).Length -eq 1048576) 'Bad 1 MiB fixture'
    Assert-Pose (Invoke-Replay @('step',$source,'1','--input',$eventsFile)) -3.5 0 2 0
    Test-InvalidReplay 'byte count' ($full + ' ') -Both
    Assert-Replay (!(Test-Path -LiteralPath $blockedScene) -and !(Test-Path -LiteralPath $blockedPng) -and
        @(Get-ChildItem -LiteralPath $root -Force).Count -eq $beforeErrors) 'Unexpected replay output or staging file'
    Assert-Replay ((Get-ReplayDigest $source) -ceq $original -and (Get-ReplayDigest $hostExe) -ceq $playerHash -and
        (Get-ReplayDigest "$bin\Meridian.exe") -ceq $editorHash) 'Input scene or binary changed during replay tests'
} finally {
    $folder = Get-Item -LiteralPath $root -Force
    if ($folder.FullName -ne $root -or $folder.Name -cne $leaf -or $folder.Parent.FullName -ne $parent -or
        ($folder.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected replay scratch directory' }
    foreach ($file in Get-ChildItem -LiteralPath $root -Force) {
        if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected replay scratch entry' }
        Remove-Item -LiteralPath $file.FullName -Force
    }
    Remove-Item -LiteralPath $root
}
Write-Output "$checks replay checks passed across $calls launches"
