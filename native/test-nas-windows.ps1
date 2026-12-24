# Runs the checks of a build on a Windows computer without installing it.
# Every check uses its own data folder, ports and matching ID and leaves the
# auto-start setting alone. Independent checks run side by side; the checks
# that need the desktop follow one after the other.
# Results: <LocalFolder>\results\summary.txt and one log for each check.
param(
    [Parameter(Mandatory)][string]$Blender,
    [Parameter(Mandatory)][string]$Python,
    [Parameter(Mandatory)][string]$NasFolder,
    [Parameter(Mandatory)][string]$LocalFolder,
    # A second Blender version; without it, "nas-versions" is not run.
    [string]$OtherBlender = '',
    # Also run the checks that open windows. Not on a computer somebody uses.
    [switch]$Desktop,
    [string[]]$Only = @()
)

$ErrorActionPreference = 'Stop'
$Only = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$native = $PSScriptRoot
$exe = Join-Path $native 'build\Release\RenderMesh.exe'
$dev = Join-Path $native 'build\Release\RenderMesh-dev.exe'
$results = Join-Path $LocalFolder 'results'
New-Item -ItemType Directory -Force -Path $results | Out-Null
$shell = (Get-Process -Id $PID).Path
$script = { param($file) @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $native $file)) }
$nas = Join-Path $native 'test-nas-library.py'

$background = [ordered]@{
    'self-test' = @($dev, @('--self-test', '--no-dialog', '--report', (Join-Path $results 'self-test.report.txt')))
    'nas-main' = @($Python, @($nas, $dev, $Blender, $NasFolder, $LocalFolder, 'main'))
    'nas-changed' = @($Python, @($nas, $dev, $Blender, $NasFolder, $LocalFolder, 'changed'))
    'nas-queue' = @($Python, @($nas, $dev, $Blender, $NasFolder, $LocalFolder, 'queue'))
    'nas-retry' = @($Python, @($nas, $dev, $Blender, $NasFolder, $LocalFolder, 'retry'))
    'nas-local-files' = @($Python, @($nas, $dev, $Blender, $NasFolder, $LocalFolder, 'local'))
    'nas-stop' = @($Python, @($nas, $dev, $Blender, $NasFolder, $LocalFolder, 'stop'))
    # Three farms at once: the moment of an outage is a matter of chance.
    'nas-outage' = @($Python, @($nas, $dev, $Blender, $NasFolder, $LocalFolder, 'outage'))
    'nas-outage-2' = @($Python, @($nas, $dev, $Blender, $NasFolder, $LocalFolder, 'outage'))
    'nas-outage-3' = @($Python, @($nas, $dev, $Blender, $NasFolder, $LocalFolder, 'outage'))
    'company-library' = @($Python, @((Join-Path $native 'test-company-library.py'), $exe, $NasFolder, $LocalFolder))
    'cli-manual' = @($Python, @((Join-Path $native 'test-cli-manual.py'),
        (Join-Path $native 'build\test-901\RenderMesh-dev.exe'),
        (Join-Path $native 'build\test-902\RenderMesh-dev.exe'), $Blender, $NasFolder, $LocalFolder))
    'local-mode-cli' = @($Python, @((Join-Path $native 'test-cli-import.py'), $exe, $Blender))
    'legacy-jobs' = @($Python, @((Join-Path $native 'test-legacy-job-import.py'), $exe))
    'auto-pairing' = @($shell, ((& $script 'test-auto-pairing.ps1') + @('-ExePath', $exe, '-RunSeconds', '8')))
    'peer-exchange' = @($shell, ((& $script 'test-peer-exchange.ps1') + @('-ExePath', $exe, '-RunSeconds', '7')))
    'peer-state' = @($shell, ((& $script 'test-peer-state-refresh.ps1') + @('-ExePath', $exe)))
    'discovery' = @($shell, ((& $script 'test-decentralized-discovery.ps1') + @('-ExePath', $exe)))
    'idle-readiness' = @($shell, ((& $script 'test-peer-idle-readiness.ps1') + @('-ExePath', $exe)))
    'transfer-policy' = @($shell, (& $script 'test-large-project-transfer.ps1'))
    'update-apply' = @($shell, ((& $script 'test-update-apply.ps1') + @('-ExePath', $exe)))
    'update-package' = @($shell, ((& $script 'test-lan-update-package.ps1') + @('-ExePath', $exe)))
}
if ($OtherBlender) {
    $background['nas-versions'] = @($Python, @($nas, $dev, $Blender, $NasFolder, $LocalFolder, 'versions', $OtherBlender))
    $background['nas-versions-2'] = @($Python, @($nas, $dev, $OtherBlender, $NasFolder, $LocalFolder, 'versions', $Blender))
}
$windows = [ordered]@{
    'single-instance' = @($shell, ((& $script 'test-single-instance.ps1') + @('-ExePath', $exe)))
    'ui-regression' = @($shell, ((& $script 'verify-ui.ps1') + @('-SkipBuild', '-Executable', $dev)))
    'nas-setup-ui' = @($shell, ((& $script 'test-nas-setup-ui.ps1') + @(
        '-DevExe', $dev, '-Blender', $Blender, '-NasFolder', $NasFolder, '-LocalFolder', $LocalFolder,
        '-ScreenshotFolder', (Join-Path $results 'screenshots'))))
    # BM_CLICK is how accessibility and automation tools press a button.
    'company-ui' = @($Python, @((Join-Path $native 'take-manual-screenshots.py'), $dev, $Blender,
        $NasFolder, $LocalFolder, (Join-Path $results 'manual'), '--company'))
    'automation-ui' = @($Python, @((Join-Path $native 'take-manual-screenshots.py'), $dev, $Blender,
        $NasFolder, $LocalFolder, (Join-Path $results 'manual'), '--automation'))
}

function Start-Check([string]$Name, $Command) {
    $arguments = $Command[1] | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }
    # A hidden console for each check. With -NoNewWindow, a caller without a
    # console got an empty window on the desktop for every check.
    $process = Start-Process -FilePath $Command[0] -ArgumentList $arguments -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput (Join-Path $results "$Name.log") `
        -RedirectStandardError (Join-Path $results "$Name.err.log")
    [void]$process.Handle   # keeps the exit code readable
    return [pscustomobject]@{ Name = $Name; Process = $process; Started = Get-Date }
}

$summary = @()
function Complete-Check($Check, [int]$Minutes = 25) {
    $left = [int](($Check.Started.AddMinutes($Minutes) - (Get-Date)).TotalMilliseconds)
    $timedOut = -not $Check.Process.WaitForExit([Math]::Max(1, $left))
    if ($timedOut) {
        taskkill.exe /PID $Check.Process.Id /T /F | Out-Null
        [void]$Check.Process.WaitForExit(10000)
    }
    $seconds = [int]($Check.Process.ExitTime - $Check.Started).TotalSeconds
    $result = if ($timedOut) { 'TIMEOUT' } elseif ($Check.Process.ExitCode -eq 0) { 'PASS' }
        else { "FAIL (exit $($Check.Process.ExitCode))" }
    $line = '{0,-16} {1,-14} {2,4} s' -f $Check.Name, $result, $seconds
    Write-Host $line
    $script:summary += $line
}

$selected = { param($name) -not $Only -or $Only -contains $name }
$running = @($background.Keys | Where-Object { & $selected $_ } |
    ForEach-Object { Start-Check $_ $background[$_] })
foreach ($check in $running) { Complete-Check $check }
if (-not $Desktop) { $windows = [ordered]@{} }
foreach ($name in @($windows.Keys | Where-Object { & $selected $_ })) {
    Complete-Check (Start-Check $name $windows[$name])
}
$summary | Set-Content -LiteralPath (Join-Path $results 'summary.txt') -Encoding UTF8
