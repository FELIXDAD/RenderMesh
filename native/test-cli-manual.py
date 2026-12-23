"""Runs every PowerShell example of docs/CLI.md, in the order of the manual.

Usage: python test-cli-manual.py <older RenderMesh.exe> <newer RenderMesh.exe> <blender.exe>
                                 <nas folder> <local folder>

The two programs are developer builds with numeric versions (build-mac.sh
--dev-tools --test-version),
so that the example of the LAN update really installs a new version. The older
program is the computer of the manual; the newer one runs as RENDER-02. Both use
new data folders, private ports and copies of the program. The auto-start entry
of Windows is not changed. Paths of the manual are replaced by test folders.

It also compares the options of the manual with the built-in help, and checks
exit codes, the hidden matching ID and the access rules of the control API.
"""
import http.client
import json
import os
import random
import re
import shutil
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
MANUAL = os.path.join(HERE, '..', 'docs', 'CLI.md')

HOOKS = {
    'wait-for-peer': r'''
for ($i = 0; $i -lt 60; ++$i) {
    $peers = @((& $exe peers --json | ConvertFrom-Json).peers)
    if ($peers.Count -and $peers[0].library_ready -and $peers[0].idle_ready) { break }
    Start-Sleep -Seconds 1
}
if (-not $peers.Count -or -not $peers[0].library_ready) { throw 'RENDER-02 did not connect' }''',
    'failed-job': r'''
$texture = "$nas\Projects\shot010\tex\red.png"
Copy-Item $texture "$nas\red.saved.png"
$jobId = (& $exe submit "$nas\Projects\shot010\shot.blend" --name broken --wait --json | ConvertFrom-Json).job.id
& $exe test $jobId --frames 1-4 --test-frames 1 --wait --json | Out-Null
Copy-Item "$nas\Projects\shared\green.png" $texture -Force
(Get-Item $texture).LastWriteTime = Get-Date
& $exe start $jobId --wait --json | Out-Null
if ($LASTEXITCODE -ne 1) { throw 'the job with a changed texture did not fail' }''',
    'repair-job': r'''
Copy-Item "$nas\red.saved.png" $texture -Force''',
}


def check(condition, text, details=None):
    if not condition:
        raise SystemExit(f'FAILED: {text}\n{details}')
    print('ok: ' + text, flush=True)


def network_form(path):
    sys.path.insert(0, HERE)
    import ctypes
    drive, rest = os.path.splitdrive(os.path.abspath(path))
    if drive.startswith('\\\\'):
        return drive + rest
    buffer, size = ctypes.create_unicode_buffer(1024), ctypes.c_uint32(1024)
    if ctypes.WinDLL('mpr').WNetGetConnectionW(drive, buffer, ctypes.byref(size)):
        raise SystemExit(f'{drive} is not a mapped network drive')
    return buffer.value.rstrip('\\') + rest


def free_port():
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


def blocks(text):
    """(line number, hook name, code) of every PowerShell block."""
    found, lines, index = [], text.splitlines(), 0
    while index < len(lines):
        if lines[index].strip() == '```powershell':
            hook = re.match(r'<!-- check: ([a-z-]+) -->', lines[index - 1])
            end = lines.index('```', index + 1)
            found.append((index + 2, hook.group(1) if hook else '', '\n'.join(lines[index + 1:end])))
            index = end
        index += 1
    return found


def compare_with_help(exe, manual):
    text = json.loads(subprocess.run([exe, 'help', '--json'], capture_output=True).stdout)['help']
    commands = re.findall(r'^  ([a-z]+)(?: [\[<].*?)?  +[A-Z]', text, re.MULTILINE)
    check(len(commands) >= 24, 'the general help lists all commands', commands)
    for command in commands:
        result = subprocess.run([exe, 'help', command, '--json'], capture_output=True)
        if command == 'help':
            continue
        check(result.returncode == 0 and re.search(rf'`{command}`|^{command}\b', manual, re.MULTILINE),
              f'"{command}" has a help text and is in the manual')
        for option in sorted(set(re.findall(r'--[a-z][a-z-]+', json.loads(result.stdout)['help']))):
            check(option in manual, f'manual has {command} {option}')
    known = text + ''.join(json.loads(subprocess.run(
        [exe, 'help', command, '--json'], capture_output=True).stdout)['help']
        for command in commands if command != 'help')
    for option in sorted(set(re.findall(r'(?<![-\w])--[a-z][a-z-]+', manual))):
        check(option in known, f'help has {option}')


def check_embedded_manual(exe, manual, environment):
    def show(*arguments):
        result = subprocess.run([exe, *arguments, '--json'], env=environment, capture_output=True)
        check(result.returncode == 0, 'manual: ' + ' '.join(arguments), result.stdout)
        return json.loads(result.stdout.decode('utf-8'))['help']

    whole = show('-help')
    for option in ('--help', '-h', '/?', '/help'):
        check(show(option) == whole, f'{option} shows the whole manual')
    marks = re.findall(r'^#+ (.+)$', manual, re.MULTILINE)
    check(all(mark.replace('`', '') in whole for mark in marks),
          f'the program contains all {len(marks)} chapters of docs/CLI.md')
    lines = [line for _, _, code in blocks(manual) for line in code.splitlines() if line.strip()]
    check(all(line in whole for line in lines), f'and all {len(lines)} lines of the examples')
    check('<!--' not in whole and '](' not in whole and '**' not in whole, 'without markup')
    text = json.loads(subprocess.run([exe, 'help', '--json'], capture_output=True).stdout)['help']
    for command in re.findall(r'^  ([a-z]+)(?: [\[<].*?)?  +[A-Z]', text, re.MULTILINE):
        section = show(command, '-help')
        check(len(section) < len(whole) / 4 and command in section.splitlines()[0],
              f'"{command} -help" shows only its section', section[:300])
    unknown = subprocess.run([exe, 'nonsense', '-help', '--json'], capture_output=True)
    check(unknown.returncode == 2, 'an unknown command has exit code 2')
    # A console with the Chinese code page must get readable text from a pipe.
    shell = shutil.which('pwsh') or shutil.which('powershell')
    for page in (936, 65001):
        script = (f'chcp {page} | Out-Null; '
                  f'[Console]::OutputEncoding = [Text.Encoding]::GetEncoding({page}); '
                  f'$text = & "{exe}" -help | Out-String; '
                  'if ($text.Contains([string][char]0x547D + [char]0x4EE4 + [char]0x884C)) '
                  '{ exit 0 } else { exit 9 }')
        result = subprocess.run([shell, '-NoProfile', '-Command', script], capture_output=True,
                                creationflags=subprocess.CREATE_NEW_CONSOLE)
        check(result.returncode == 0, f'the manual is readable in PowerShell with code page {page}',
              result.stdout[-500:] + result.stderr[-500:])


def main():
    older, newer, blender, nas_root, local_root = (os.path.abspath(v) for v in sys.argv[1:6])
    # Developer builds then ignore the mouse and keyboard of this computer.
    os.environ['RENDERMESH_TEST_IDLE'] = '1'
    name = f'manual-{time.strftime("%H%M%S")}-{random.randrange(1000):03d}'
    nas, local = network_form(os.path.join(nas_root, name)), os.path.join(local_root, name)
    projects = os.path.join(nas, 'Projects')
    for folder in (os.path.join(nas, 'RenderMesh'), os.path.join(nas, 'Renders'), projects,
                   os.path.join(local, 'Deliveries')):
        os.makedirs(folder)
    result = subprocess.run(
        [blender, '--background', '--factory-startup', '--python-exit-code', '9', '--python',
         os.path.join(HERE, 'tests', 'make_nas_fixtures.py'), '--', projects,
         os.path.join(local, 'Projects')], capture_output=True, timeout=300)
    check(b'NAS_FIXTURES_OK' in result.stdout, 'fixtures are ready',
          result.stdout[-2000:] + result.stderr[-2000:])
    os.rename(os.path.join(projects, 'shot'), os.path.join(projects, 'shot010'))
    programs = []
    for number, source in enumerate((older, newer), 1):
        # The same place in every run: Windows Firewall asks once for each place.
        folder = os.path.join(os.path.dirname(local), 'programs', f'cli-{number}')
        shutil.rmtree(folder, ignore_errors=True)
        os.makedirs(folder)
        programs.append(shutil.copy(source, os.path.join(folder, 'RenderMesh.exe')))
    exe = programs[0]
    with open(MANUAL, encoding='utf-8') as handle:
        manual = handle.read()
    compare_with_help(exe, manual)
    check_embedded_manual(exe, manual, os.environ)

    ports, discovery = [free_port(), free_port()], random.randrange(40000, 49000)
    data = [os.path.join(local, 'data1'), os.path.join(local, 'data2')]
    for index in range(2):
        os.makedirs(data[index])
        # The first computer starts with nothing but private ports.
        config = {'http_port': ports[index], 'discovery_port': discovery}
        if index:
            config.update(node_name='RENDER-02', invite_code='246810', share_enabled=True,
                          idle_after_seconds=1, blender_path=blender, storage_mode='local',
                          cluster_token=f'{random.getrandbits(128):032x}')
        with open(os.path.join(data[index], 'config.json'), 'w', encoding='utf-8') as handle:
            json.dump(config, handle)
    other = subprocess.Popen([programs[1], 'serve', '--data-dir', data[1],
                              '--no-autostart-registration'])
    environment = dict(os.environ, RENDERMESH_DATA_DIR=data[0])
    done = False
    try:
        for _ in range(60):
            if subprocess.run([programs[1], 'status', '--json', '--data-dir', data[1]],
                              capture_output=True).returncode == 0:
                break
            time.sleep(0.5)
        joined = subprocess.run([programs[1], 'storage', 'nas', os.path.join(nas, 'RenderMesh'),
                                 '--json', '--data-dir', data[1]], capture_output=True)
        check(joined.returncode == 0, 'RENDER-02 uses the library', joined.stdout)

        replacements = [
            ('Start-Process .\\RenderMesh.exe -ArgumentList \'serve\'',
             'Start-Process $exe -ArgumentList \'serve\',\'--no-autostart-registration\''),
            ('.\\RenderMesh.exe', 'Invoke-RenderMesh'),
            ('C:\\Program Files\\Blender Foundation\\Blender 5.2\\blender.exe', blender),
            ('\\\\nas\\media\\Projects\\batch', os.path.join(projects, 'batch')),
            ('\\\\nas\\media', nas),
            ('D:\\Projects\\shot.blend', os.path.join(local, 'Projects', 'project', 'shot.blend')),
            ('D:\\Deliveries', os.path.join(local, 'Deliveries')),
            ('D:\\RenderMeshStorage', os.path.join(local, 'RenderMeshStorage')),
            ('192.168.1.20:8391', f'127.0.0.1:{ports[1]}'),
        ]
        script = [r'''
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.UTF8Encoding]::new()
$exe = '%s'; $nas = '%s'; $log = '%s'
function Invoke-RenderMesh {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    # PowerShell waits for a windowed program only when its output is piped.
    $text = & $exe @args | ForEach-Object { $_ }
    $code = $LASTEXITCODE
    $entry = @{ arguments = ($args -join ' '); exit = $code; seconds = [int]$watch.Elapsed.TotalSeconds }
    [IO.File]::AppendAllText($log, ($entry | ConvertTo-Json -Compress) + "`n")
    if ($code -ne 0) { Write-Host "UNEXPECTED EXIT $code"; $text | Out-Host }
    $text
    $global:LASTEXITCODE = $code
}''' % (exe, nas, os.path.join(local, 'commands.log'))]
        found = blocks(manual)
        for line, hook, code in found:
            if hook:
                script.append(HOOKS[hook])
            for old, new in replacements:
                code = code.replace(old, new)
            script.append(f'Write-Host "`n### docs/CLI.md line {line}"\n{code}')
        path = os.path.join(local, 'manual.ps1')
        with open(path, 'w', encoding='utf-8-sig') as handle:
            handle.write('\n'.join(script))
        shell = shutil.which('pwsh') or shutil.which('powershell')
        result = subprocess.run([shell, '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', path],
                                env=environment, capture_output=True, timeout=1500)
        output = result.stdout.decode('utf-8', 'replace')
        print(output)
        check(result.returncode == 0, f'all {len(found)} examples ran to the end',
              result.stderr.decode('utf-8', 'replace')[-3000:])
        with open(os.path.join(local, 'commands.log'), encoding='utf-8') as handle:
            commands = [json.loads(line) for line in handle]
        failed = [row for row in commands if row['exit']]
        check(not failed, f'{len(commands)} commands had exit code 0', failed)
        # The manual itself, shown by the first example, contains the sample ID.
        shown = output.count('246810') - manual.count('246810')
        check(shown == 1, 'the matching ID is only in the output of --show-matching-id', shown)

        def run(*arguments, expect):
            value = subprocess.run([exe, *arguments, '--json'], env=environment, capture_output=True)
            check(value.returncode == expect, f'exit code {expect}: {" ".join(arguments)}', value.stdout)
            return json.loads(value.stdout.decode('utf-8').splitlines()[-1])

        check(run('version', expect=0)['version'] == '0.3.902', 'the update replaced the program')
        settings = run('settings', expect=0)['settings']
        check(settings['name'] == 'RENDER-01' and settings['idle_after_seconds'] == 600 and
              'matching_id' not in settings, 'the settings are kept after the update', settings)
        check(settings['project_storage'].lower() ==
              os.path.join(local, 'RenderMeshStorage').lower(), 'the storage folder was moved')
        run('settings', 'set', '--idle', '0', expect=1)
        run('settings', 'set', '--share', 'maybe', expect=2)
        run('settings', 'set', '--matching-id', '12', expect=1)
        run('settings', 'set', expect=2)
        run('settings', 'set', '--blender', 'C:\\missing\\blender.exe', expect=1)
        run('storage', 'nas', local, expect=1)
        run('job', 'missing', expect=1)
        run('wait', expect=2)
        run('priority', 'x', 'urgent', expect=2)
        run('status', '--port', '1', expect=2)
        check(run('settings', expect=0)['settings'] == settings, 'a refused change changes nothing')

        with open(os.path.join(data[0], 'config.json'), encoding='utf-8') as handle:
            token = json.load(handle)['cluster_token']

        def request(host, secret):
            connection = http.client.HTTPConnection(host, ports[0], timeout=10)
            connection.request('GET', '/v5/local/settings', headers={'X-RM-Local-Token': secret})
            return connection.getresponse().status

        check(request('127.0.0.1', token) == 200, 'the control API answers on this computer')
        check(request('127.0.0.1', 'wrong') == 401, 'the control API refuses a wrong secret')
        address = next((row[4][0] for row in socket.getaddrinfo(socket.gethostname(), None,
                        socket.AF_INET) if not row[4][0].startswith('127.')), None)
        if address:
            check(request(address, token) == 401, 'the control API refuses the network address')
        print(f'CLI_MANUAL_OK examples={len(found)} commands={len(commands)}')
        done = True
    finally:
        # The update started the first computer again as a new process.
        for index, program in enumerate(programs):
            subprocess.run(['powershell', '-NoProfile', '-Command',
                            f"Get-CimInstance Win32_Process | Where-Object ExecutablePath -eq '{program}' | "
                            'ForEach-Object { Stop-Process -Id $_.ProcessId -Force }'],
                           capture_output=True)
        other.wait(timeout=30)
        if done:
            shutil.rmtree(nas, ignore_errors=True)
            shutil.rmtree(local, ignore_errors=True)
        else:
            print(f'files kept for analysis: {nas} and {local}')


if __name__ == '__main__':
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8')
    main()
