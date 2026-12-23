# Checks and photographs the windows of the company NAS mode:
#   setup.png     first-run question
#   settings.png  settings page after the NAS library was selected
#   output.png    render settings of a NAS job with its output folder
#   offline.png   job list while the library is away
# Needs an interactive desktop, a mapped NAS folder and a Blender project.
# It writes only to new folders below -NasFolder and -LocalFolder.
param(
    [Parameter(Mandatory)][string]$DevExe,
    [Parameter(Mandatory)][string]$Blender,
    [Parameter(Mandatory)][string]$NasFolder,
    [Parameter(Mandatory)][string]$LocalFolder,
    [Parameter(Mandatory)][string]$ScreenshotFolder
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
if (-not ('RenderMeshNasUi.Native' -as [type])) {
    Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
namespace RenderMeshNasUi {
    public static class Native {
        public delegate bool EnumProc(IntPtr window, IntPtr parameter);
        [StructLayout(LayoutKind.Sequential)]
        public struct Rect { public int Left, Top, Right, Bottom; }
        [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc callback, IntPtr parameter);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder value, int capacity);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr window, StringBuilder value, int capacity);
        [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr window, int id);
        [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr w, StringBuilder l);
        [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out Rect rect);
        [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
        [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr window, IntPtr dc, uint flags);
        public static IntPtr Find(int process, string className) {
            IntPtr found = IntPtr.Zero;
            EnumWindows(delegate(IntPtr window, IntPtr parameter) {
                uint owner; GetWindowThreadProcessId(window, out owner);
                if (owner != (uint)process) return true;
                StringBuilder name = new StringBuilder(64);
                GetClassName(window, name, 64);
                if (name.ToString() != className) return true;
                found = window; return false;
            }, IntPtr.Zero);
            return found;
        }
        public static string Text(IntPtr window) {
            StringBuilder value = new StringBuilder(2048);
            SendMessage(window, 0x000D, (IntPtr)2048, value);
            return value.ToString();
        }
    }
}
'@
}
$native = [RenderMeshNasUi.Native]
# Without this, Windows reports smaller window sizes on a scaled display.
[void]$native::SetProcessDPIAware()

function Save-Window([IntPtr]$Window, [string]$Name) {
    $rect = New-Object RenderMeshNasUi.Native+Rect
    [void]$native::GetWindowRect($Window, [ref]$rect)
    $bitmap = New-Object Drawing.Bitmap ($rect.Right - $rect.Left), ($rect.Bottom - $rect.Top)
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    $dc = $graphics.GetHdc()
    [void]$native::PrintWindow($Window, $dc, 2)
    $graphics.ReleaseHdc($dc)
    $graphics.Dispose()
    $path = Join-Path $ScreenshotFolder $Name
    $bitmap.Save($path, [Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
    "screenshot: $path"
}

function Wait-For([scriptblock]$Condition, [int]$Seconds, [string]$What) {
    $deadline = [DateTime]::UtcNow.AddSeconds($Seconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        $value = & $Condition
        if ($value) { return $value }
        Start-Sleep -Milliseconds 200
    }
    throw "Timeout: $What"
}

function Find-Window($Process, [string]$Class) {
    $window = $native::Find($Process.Id, $Class)
    if ($window -ne [IntPtr]::Zero) { return $window }
}

function Invoke-Cli([string[]]$Arguments) {
    $text = & $DevExe @Arguments --json --data-dir $data | Out-String
    $line = @($text.Trim() -split "`n")[-1]
    $value = $line | ConvertFrom-Json
    if (-not $value.ok) { throw "$($Arguments -join ' '): $line" }
    return $value
}

function Start-Gui([string[]]$Extra) {
    return Start-Process -FilePath $DevExe -PassThru -ArgumentList (@(
        '--data-dir', $data, '--no-update-check', '--no-autostart-registration') + $Extra)
}

function Stop-Gui($Process) {
    if (-not $Process -or $Process.HasExited) { return }
    $main = $native::Find($Process.Id, 'RenderMeshNativeWindow')
    if ($main -ne [IntPtr]::Zero) {
        [void]$native::PostMessage($main, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
        try { $Process | Wait-Process -Timeout 15 } catch {}
    }
    if (-not $Process.HasExited) { Stop-Process -Id $Process.Id }
}

$name = 'ui-' + [guid]::NewGuid().ToString('N').Substring(0, 8)
$nas = Join-Path $NasFolder $name
$local = Join-Path $LocalFolder $name
$data = Join-Path $local 'data'
$library = Join-Path $nas 'Library'
New-Item -ItemType Directory -Force -Path $library, $data, $ScreenshotFolder | Out-Null
# storage_mode '' is what a new installation stores until the user answers.
$config = @{
    storage_mode = ''; http_port = Get-Random -Minimum 50000 -Maximum 59000
    discovery_port = Get-Random -Minimum 40000 -Maximum 49000
    blender_path = $Blender; close_behavior = 'exit'; share_enabled = $false
}
[IO.File]::WriteAllText((Join-Path $data 'config.json'), ($config | ConvertTo-Json),
    [Text.UTF8Encoding]::new($false))
$readMode = { (Get-Content -Raw -Encoding UTF8 (Join-Path $data 'config.json') | ConvertFrom-Json).storage_mode }

$gui = $null
try {
    # First start: the question appears by itself.
    $gui = Start-Gui @()
    $main = Wait-For { Find-Window $gui 'RenderMeshNativeWindow' } 20 'main window'
    $dialog = Wait-For {
        $value = $native::GetDlgItem($main, 600)
        if ($value -ne [IntPtr]::Zero) { $value }
    } 20 'first-run question'
    Start-Sleep -Milliseconds 800
    Save-Window $main 'setup.png'
    'local button: ' + $native::Text($native::GetDlgItem($dialog, 601))
    'nas button: ' + $native::Text($native::GetDlgItem($dialog, 602))
    [void]$native::PostMessage($native::GetDlgItem($dialog, 601), 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)
    [void](Wait-For { (& $readMode) -eq 'local' } 10 'local mode was not saved')
    'the answer "local" is saved'
    Stop-Gui $gui

    # Second start: no question; then switch to the NAS.
    $gui = Start-Gui @('--page', '3')
    $main = Wait-For { Find-Window $gui 'RenderMeshNativeWindow' } 20 'main window'
    Start-Sleep -Seconds 4
    if ($native::GetDlgItem($main, 600) -ne [IntPtr]::Zero) { throw 'The question appeared again.' }
    Save-Window $main 'settings-local.png'
    $status = Invoke-Cli @('storage', 'nas', $library)
    Start-Sleep -Seconds 4
    Save-Window $main 'settings.png'
    # A setting from the command line shows up and is not written over later.
    [void](Invoke-Cli @('settings', 'set', '--name', 'CLI-NAME', '--idle', '77'))
    Start-Sleep -Seconds 2
    if ($native::Text($native::GetDlgItem($main, 101)) -ne 'CLI-NAME') {
        throw 'The settings page does not show the new computer name.'
    }
    [void](Invoke-Cli @('settings', 'set', '--share', 'off'))
    Start-Sleep -Seconds 2
    $stored = (Invoke-Cli @('settings')).settings
    if ($stored.name -ne 'CLI-NAME' -or $stored.idle_after_seconds -ne 77) {
        throw 'The window wrote over a setting from the command line.'
    }
    'settings from the command line are kept'
    'storage field: ' + $native::Text($native::GetDlgItem($main, 727))
    'output field: ' + $native::Text($native::GetDlgItem($main, 729))

    # A job that waits for its render settings.
    & $Blender --background --factory-startup --python (
        Join-Path $PSScriptRoot 'tests\make_nas_fixtures.py') -- $nas (Join-Path $local 'textures') |
        Select-String 'NAS_FIXTURE' | ForEach-Object Line
    $job = (Invoke-Cli @('submit', (Join-Path $nas 'shot\shot.blend'), '--name', 'shot 010', '--wait')).job
    Stop-Gui $gui
    $gui = Start-Gui @('--page', '1', '--preview-config-window')
    $window = Wait-For { Find-Window $gui 'RenderMeshSubmitConfig' } 20 'render settings window'
    Start-Sleep -Seconds 2
    Save-Window $window 'output.png'
    $output = $native::Text($native::GetDlgItem($window, 732))
    'job output: ' + $output
    if ($output -notlike '\\*') { throw 'The render settings do not show the NAS output folder.' }

    # The library goes away while a job is active.
    [void](Invoke-Cli @('test', $job.id, '--frames', '1-12', '--package', '1', '--test-frames', '1-12'))
    [void](Wait-For {
        try { Rename-Item -LiteralPath $library -NewName 'Library-away'; $true } catch { $false }
    } 30 'library rename')
    try {
        Start-Sleep -Seconds 8
        $main = $native::Find($gui.Id, 'RenderMeshNativeWindow')
        Save-Window $main 'offline.png'
        'status line: ' + $native::Text($native::GetDlgItem($main, 115))
    } finally {
        Rename-Item -LiteralPath (Join-Path $nas 'Library-away') -NewName 'Library'
    }
    'NAS_SETUP_UI_OK'
}
finally {
    Stop-Gui $gui
    # Both folders were created by this run.
    foreach ($folder in $nas, $local) {
        if ((Split-Path -Leaf $folder) -eq $name -and (Test-Path -LiteralPath $folder)) {
            Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}
