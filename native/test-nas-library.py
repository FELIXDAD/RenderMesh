"""End-to-end test of the company NAS mode with a real NAS and real Blender.

Usage: python test-nas-library.py <RenderMesh-dev.exe> <blender.exe> <nas folder> <local folder>
                                  [main|changed|outage|queue|retry|local|stop|versions|foreign|remount] [<other blender.exe>]

<nas folder> needs a mapped drive letter, for example Z:\\_RenderMesh_test. The
test writes only to a new subfolder of it and to a new subfolder of <local
folder>. "queue" checks that a job that cannot start never stops the next one; with
--reproduce it expects the fault of 0.3.0-nas.1 and proves the documented way out.
"retry" keeps the progress file of Blender busy, as a reader of it did in 0.3.0-nas.3,
and starts the full render without anybody who waits for the test frames.
"local" moves the local files of a computer in the middle of a job, and checks that
Blender writes its temporary files there and not to the Windows TEMP folder.
"stop" closes the work of a computer in the middle of a long frame ("pause",
"stop all --now") and checks that Blender ends at once and no frame counts as failed.
"versions" needs a second Blender version for the second node.
"foreign" (Mac only) renders a project of a Windows computer, whose files have drive
letters, \\\\server\\share paths and backslashes; also when Windows submitted it.
"remount" (Mac only) ends the connection to the share in the middle of a job and
mounts it in another folder. It needs RENDERMESH_TEST_MOUNT, for example
"//user:password@server/share", and a share that nobody else uses at that time.

On a Mac, <nas folder> is a folder of a mounted share below /Volumes. A development
build can also use a folder of a local disk; set RENDERMESH_TEST_SHARES to
"<folder>=<server>/<share>" for that, for example "/tmp/nas=nas/media".
Two isolated nodes run on this computer: one selects the library with
the drive letter, the other one with \\\\server\\share. They use their own data
folders, ports and matching ID. The three parts can run at the same time.
"""
import ctypes
import glob
import hashlib
import json
import os
import random
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import wave
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
started = time.time()


def log(text):
    print(f'[{time.time() - started:6.1f}s] {text}', flush=True)


def check(condition, text, details=None):
    if not condition:
        raise SystemExit(f'FAILED: {text}\n{json.dumps(details, ensure_ascii=False, default=str)}')
    log('ok: ' + text)


def free_port():
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


MAC = sys.platform == 'darwin'


def network_form(path):
    if MAC:
        return os.path.abspath(path)
    drive, rest = os.path.splitdrive(os.path.abspath(path))
    if drive.startswith('\\\\'):
        return drive + rest
    buffer, size = ctypes.create_unicode_buffer(1024), ctypes.c_uint32(1024)
    if ctypes.WinDLL('mpr').WNetGetConnectionW(drive, buffer, ctypes.byref(size)):
        raise SystemExit(f'{drive} is not a mapped network drive')
    return buffer.value.rstrip('\\') + rest


def server_form(path):
    """The address of a server file as other computers would write it."""
    if not MAC:
        return network_form(path)
    path = os.path.abspath(path)
    for entry in filter(None, os.environ.get('RENDERMESH_TEST_SHARES', '').split(';')):
        folder, share = entry.split('=')
        if path.startswith(folder + '/'):
            return '\\\\' + share.replace('/', '\\') + path[len(folder):].replace('/', '\\')
    for line in subprocess.run(['mount'], capture_output=True, text=True).stdout.splitlines():
        source, _, rest = line.partition(' on ')
        folder = rest.rpartition(' (')[0]
        if source.startswith('//') and path.startswith(folder + '/'):
            return 'smb:' + source + path[len(folder):]
    raise SystemExit(f'{path} is not on a mounted share')


def read_png(path):
    """Pixels of an 8-bit RGB or RGBA image as rows of tuples."""
    with open(path, 'rb') as handle:
        data = handle.read()
    position, chunks, header = 8, b'', None
    while position < len(data):
        size, kind = struct.unpack('>I4s', data[position:position + 8])
        body = data[position + 8:position + 8 + size]
        if kind == b'IHDR':
            header = struct.unpack('>IIBBBBB', body)
        elif kind == b'IDAT':
            chunks += body
        position += size + 12
    width, height, depth, color = header[:4]
    assert depth == 8 and color in (2, 6), header
    channels = 3 if color == 2 else 4
    raw, stride, previous, rows = zlib.decompress(chunks), width * channels, None, []
    previous = bytearray(stride)
    for row in range(height):
        kind = raw[row * (stride + 1)]
        line = bytearray(raw[row * (stride + 1) + 1:(row + 1) * (stride + 1)])
        for index in range(stride):
            left = line[index - channels] if index >= channels else 0
            up = previous[index]
            corner = previous[index - channels] if index >= channels else 0
            if kind == 1:
                line[index] = (line[index] + left) & 255
            elif kind == 2:
                line[index] = (line[index] + up) & 255
            elif kind == 3:
                line[index] = (line[index] + (left + up) // 2) & 255
            elif kind == 4:
                base = left + up - corner
                a, b, c = abs(base - left), abs(base - up), abs(base - corner)
                line[index] = (line[index] + (left if a <= b and a <= c
                                              else up if b <= c else corner)) & 255
        rows.append([tuple(line[i:i + 3]) for i in range(0, stride, channels)])
        previous = line
    return rows


def check_picture(path):
    rows = read_png(path)
    expected = {(16, 16): (255, 0, 0), (48, 16): (0, 255, 0),
                (16, 48): (0, 0, 255), (48, 48): (255, 255, 0)}
    for (x, y), color in expected.items():
        found = rows[y][x]
        if any(abs(a - b) > 12 for a, b in zip(found, color)):
            raise SystemExit(f'FAILED: wrong color in {path} at {x},{y}: {found}, expected {color}')


def wait_until(condition, text, seconds=120):
    deadline = time.time() + seconds
    while not condition():
        if time.time() > deadline:
            raise SystemExit('FAILED: ' + text)
        time.sleep(0.2)
    log('ok: ' + text)


def tree(path):
    rows = {}
    for current, _, names in os.walk(path):
        for name in names:
            full = os.path.join(current, name)
            try:
                rows[os.path.relpath(full, path).replace('\\', '/')] = os.path.getsize(full)
            except OSError:
                pass
    return rows


class Node:
    def __init__(self, exe, data, config):
        self.exe, self.data, self.process = exe, data, None
        os.makedirs(data)
        with open(os.path.join(data, 'config.json'), 'w', encoding='utf-8') as handle:
            json.dump(config, handle)

    def run(self, *args, expect=0, timeout=300):
        result = subprocess.run([self.exe, *args, '--json', '--data-dir', self.data],
                                capture_output=True, timeout=timeout)
        text = result.stdout.decode('utf-8', 'replace').strip()
        value = json.loads(text.splitlines()[-1]) if text else {}
        if expect is not None and result.returncode != expect:
            raise SystemExit(f'FAILED: {args}: exit {result.returncode}, expected {expect}: {value}')
        return value

    def start(self, temp):
        # Developer builds then ignore the mouse and keyboard of this computer.
        environment = dict(os.environ, TEMP=temp, TMP=temp, RENDERMESH_TEST_IDLE='1')
        if MAC:
            environment['TMPDIR'] = temp + '/'
        self.process = subprocess.Popen(
            [self.exe, 'serve', '--data-dir', self.data], env=environment,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            time.sleep(0.3)
            if subprocess.run([self.exe, 'status', '--json', '--data-dir', self.data],
                              capture_output=True, timeout=30).returncode == 0:
                return
        raise SystemExit('FAILED: a node did not start')

    def stop(self):
        if self.process:
            self.process.terminate()
            self.process.wait(timeout=60)
            self.process = None


class Farm:
    def __init__(self, exe, blender, nas, local, part, other_blender=None):
        name = f'{part}-{time.strftime("%H%M%S")}-{random.randrange(1000):03d}'
        self.nas, self.local = os.path.join(nas, name), os.path.join(local, name)
        self.library = os.path.join(self.nas, 'Library')
        self.temp = os.path.join(self.local, 'temp')
        for folder in (self.library, self.temp):
            os.makedirs(folder)
        result = subprocess.run(
            [blender, '--background', '--factory-startup', '--python-exit-code', '9', '--python',
             os.path.join(HERE, 'tests', 'make_nas_fixtures.py'), '--', self.nas,
             os.path.join(self.local, 'textures')], capture_output=True, timeout=300)
        text = result.stdout.decode('utf-8', 'replace')
        if 'NAS_FIXTURES_OK' not in text:
            raise SystemExit('FAILED: fixtures\n' + text[-3000:] +
                             result.stderr.decode('utf-8', 'replace')[-2000:])
        self.compositor = 'NAS_FIXTURE_COMPOSITOR yes' in text
        self.blender = blender
        log('fixtures ready; compositor output: ' + str(self.compositor))
        ports = [free_port(), free_port()]
        shared = {'cluster_token': f'{random.getrandbits(128):032x}', 'invite_code': '735193',
                  'pairing_pending': False, 'discovery_port': random.randrange(40000, 49000),
                  'share_enabled': True, 'idle_after_seconds': 1, 'blender_path': blender}
        self.origin = Node(exe, os.path.join(self.local, 'origin'), dict(
            shared, node_id=f'nas-origin-{ports[0]}', node_name='NAS-ORIGIN', http_port=ports[0],
            manual_peer_endpoint=f'127.0.0.1:{ports[1]}'))
        self.worker = Node(exe, os.path.join(self.local, 'worker'), dict(
            shared, node_id=f'nas-worker-{ports[1]}', node_name='NAS-WORKER', http_port=ports[1],
            blender_path=other_blender or blender))
        self.peak_temp, self.measuring = 0, True
        threading.Thread(target=self.measure, daemon=True).start()

    def measure(self):
        while self.measuring:
            self.peak_temp = max(self.peak_temp, sum(tree(self.temp).values()))
            time.sleep(0.2)

    def start(self):
        self.origin.start(self.temp)
        self.worker.start(self.temp)
        check(self.origin.run('storage')['storage_mode'] == 'local',
              'settings of an earlier release start in local mode')
        first = self.origin.run('storage', 'nas', self.library)
        second = self.worker.run('storage', 'nas', server_form(self.library))
        check(first['library']['id'] == second['library']['id'],
              'drive letter and UNC path open the same library',
              [first['library'], second['library']])
        check(first['library']['path'] == network_form(self.library) if MAC
              else first['library']['path'].startswith('\\\\'),
              'the drive letter is stored as UNC path' if not MAC
              else 'the server address became the folder of the mounted share',
              first['library']['path'])
        deadline = time.time() + 40
        while True:
            peers = self.origin.run('status')['peers']
            if peers and peers[0]['library_ready'] and peers[0]['idle_ready']:
                break
            if time.time() > deadline:
                raise SystemExit(f'FAILED: the second node is not ready: {peers}')
            time.sleep(0.5)

    def job(self, key):
        return self.origin.run('job', key)['job']

    def wait(self, key, stages, seconds=240):
        deadline = time.time() + seconds
        while time.time() < deadline:
            job = self.job(key)
            if job['stage'] in stages:
                return job
            time.sleep(0.4)
        raise SystemExit(f'FAILED: job did not reach {stages}: {json.dumps(self.job(key))}')

    def submit(self, name):
        result = self.origin.run('submit', os.path.join(self.nas, 'shot', 'shot.blend'),
                                 '--name', name, '--wait')
        job = result['job']
        check(job['stage'] == 'ready' and job['storage'] == 'nas', f'job {name} is ready', result)
        check([row['state'] for row in job['transfers']] == ['completed'],
              'the second node can read the project from the NAS', job['transfers'])
        return job

    def test(self, key, frames, *extra):
        self.origin.run('test', key, '--frames', f'1-{frames}', '--package', '2',
                        '--test-frames', '1', *extra)
        job = self.wait(key, {'test_completed', 'test_failed'})
        check(job['stage'] == 'test_completed', 'the test frame is complete', job)

    def variant(self, name, expression):
        """Saves the project again after a change."""
        source, target = (os.path.join(self.nas, 'shot', value) for value in ('shot.blend', name))
        result = subprocess.run(
            [self.blender, '--background', source, '--python-exit-code', '9', '--python-expr',
             f'import bpy\nscene = bpy.context.scene\n{expression}\n'
             f'bpy.ops.wm.save_as_mainfile(filepath={target!r}, copy=True)\nprint("VARIANT_OK")'],
            capture_output=True, timeout=300)
        if b'VARIANT_OK' not in result.stdout:
            raise SystemExit('FAILED: variant ' + name + '\n' +
                             (result.stdout + result.stderr).decode('utf-8', 'replace')[-2000:])
        return target

    def add(self, project, name, frames, test):
        key = self.origin.run('submit', project, '--name', name, '--wait')['job']['id']
        self.begin(key, frames, test)
        return key

    def begin(self, key, frames, test):
        self.origin.run('test', key, '--frames', frames, '--package', '2', '--test-frames', test)

    def no_local_copies(self):
        for node in (self.origin, self.worker):
            files = tree(node.data)
            copies = [name for name in files if name.lower().endswith(
                ('.blend', '.png', '.exr', '.rmp', '.rmbundle', '.jpg'))]
            check(not copies, f'{os.path.basename(node.data)} keeps no project or image; '
                  f'{len(files)} small files, {sum(files.values()) // 1024} KiB', copies)

    def close(self):
        self.measuring = False
        for node in (self.origin, self.worker):
            node.stop()


def part_main(farm):
    job = farm.submit('shot 010')
    folder = os.path.join(farm.library, 'jobs', job['id'])
    files = tree(folder)
    log('job folder on the NAS: ' + json.dumps(files))
    check({name for name in files if not name.endswith('.json') and not name.startswith('work/')}
          == {'shot.blend'} | {name for name in files if name.startswith('assets/')},
          'only the project copy is in the library', files)
    check([name.split('/')[-1] for name in files if name.startswith('assets/')] == ['blue.png'],
          'only the image of the local disk was copied to the NAS', files)
    with open(os.path.join(folder, 'project.json'), encoding='utf-8') as handle:
        manifest = json.load(handle)
    references = [row['ref'] for row in manifest['assets']]
    log('references: ' + json.dumps(references))
    check(all(ref.startswith(('library://', 'share://')) for ref in references) and
          sum(ref.endswith(('red.png', 'green.png', 'yellow.png')) for ref in references) == 3,
          'images on the NAS are used in place', references)
    farm.test(job['id'], 6)
    # The artist saves a new version while the job runs.
    original = os.path.join(farm.nas, 'shot', 'shot.blend')
    shutil.copyfile(os.path.join(farm.nas, 'shot', 'later.blend'), original)
    result = farm.origin.run('start', job['id'])
    check(result.get('notice'), 'the changed original is reported', result)
    job = farm.wait(job['id'], {'completed', 'failed'})
    check(job['stage'] == 'completed', 'the job is complete', job)
    for frame in job['frames']:
        check_picture(frame['output'])
    check(True, 'all images show the submitted version with every texture')
    nodes = sorted({frame['node'] for frame in job['frames']})
    log('rendered by: ' + ', '.join(nodes))
    check('NAS-WORKER' in nodes, 'the second node rendered frames', nodes)
    images = tree(job['output_directory'])
    check(not [name for folder in (farm.library, job['output_directory']) for name in tree(folder)
               if '/._' in '/' + name and '/work/' not in name],
          'macOS left no "._" files', [tree(farm.library), images])
    log('output folder: ' + json.dumps(images))
    check(sum(name.endswith('.png') and '/' not in name for name in images) == 6 and
          not any('.rendermesh-' in name for name in images), 'the output folder is complete', images)
    if farm.compositor:
        check(sum(name.startswith('aov/') for name in images) == 6,
              'File Output images are in their own folder', images)
    farm.no_local_copies()
    log(f'largest size of the Blender temp folder: {farm.peak_temp / 1048576:.1f} MiB')
    # A job with its own output location.
    shutil.copyfile(os.path.join(farm.nas, 'shot', 'later.blend'), original)
    renders = os.path.join(farm.nas, 'Renders')
    os.makedirs(renders)
    second = farm.submit('own output')
    farm.test(second['id'], 2, '--output', renders)
    second = farm.job(second['id'])
    check(os.path.dirname(second['output_directory']).lower() == network_form(renders).lower() and
          second['frames'][0]['output'].startswith(second['output_directory']),
          'the job writes to its own output location', second['output_directory'])
    refused = farm.origin.run('test', second['id'], '--output', farm.local, expect=1)
    log('refused: ' + refused['error'])
    # A project that is only on this computer goes to the library once.
    result = farm.origin.run('submit', os.path.join(farm.local, 'textures', 'project', 'shot.blend'),
                             '--name', 'local project', '--wait')
    local = result['job']
    files = tree(os.path.join(farm.library, 'jobs', local['id']))
    check(sum('/level_' in name for name in files) == 12 and
          sum(name.endswith('/blue.png') for name in files) == 1,
          'a local image and all files of a local sequence were copied', files)
    farm.test(local['id'], 6)
    farm.origin.run('start', local['id'], '--wait')
    for frame in farm.job(local['id'])['frames']:
        rows = read_png(frame['output'])
        blue, level = rows[32][16], rows[32][48]
        check(blue[2] > 240 and blue[0] < 12 and abs(level[0] - 20 * frame['frame']) <= 12,
              f'frame {frame["frame"]} shows both local files', [blue, level])
    # Deleting removes the project copy only.
    farm.origin.run('delete', second['id'])
    time.sleep(5)
    check(not os.path.exists(os.path.join(farm.library, 'jobs', second['id'])),
          'the deleted job is gone from the library')
    check(os.path.isfile(second['frames'][0]['output']) and os.path.isfile(original) and
          os.path.isdir(folder), 'images, original and other jobs stay')


def part_changed(farm):
    key = farm.submit('changed')['id']
    farm.test(key, 12)
    farm.origin.run('start', key)
    deadline = time.time() + 120
    while farm.job(key)['frames_completed'] < 2 and time.time() < deadline:
        time.sleep(0.2)
    texture = os.path.join(farm.nas, 'shot', 'tex', 'red.png')
    shutil.copyfile(os.path.join(farm.nas, 'shared', 'green.png'), texture)
    os.utime(texture)
    log('red.png was replaced while the job runs')
    job = farm.wait(key, {'failed', 'completed'})
    errors = [frame['error'] for frame in job['frames'] if frame['error']]
    check(job['stage'] == 'failed' and any('修改' in error for error in errors),
          'the job stops and names the changed file', job)
    log('message: ' + errors[0])
    log(f'complete frames before the change: {job["frames_completed"]} of 12')


def part_queue(farm, reproduce=False):
    zero = farm.variant('zero.blend', 'scene.frame_start = 0; scene.frame_end = 4')
    first = farm.add(zero, 'frame zero', '0-4', '0,1,3')
    second = farm.add(os.path.join(farm.nas, 'shot', 'shot.blend'), 'behind it', '1-4', '2')
    if reproduce:
        time.sleep(20)
        jobs = [farm.job(key) for key in (first, second)]
        check(all(job['stage'] == 'testing' and not job['frames_completed'] for job in jobs),
              'the fault is reproduced: no frame of both jobs starts', jobs)
        farm.origin.run('stop', first)
        check(farm.wait(second, {'test_completed', 'test_failed'}, 90)['stage'] ==
              'test_completed', 'way out: "stop" releases the jobs behind it')
        farm.origin.run('workers', first, '--remove', 'NAS-WORKER')
        farm.origin.run('resume', first)
        job = farm.wait(first, {'test_completed', 'test_failed'}, 90)
        check(job['stage'] == 'test_completed',
              'way out: without the other computers, this computer renders frame 0', job)
        farm.origin.run('workers', first, '--add', 'NAS-WORKER')
        farm.origin.run('start', first)
        job = farm.wait(first, {'completed', 'failed'})
        check(job['stage'] == 'completed' and
              'NAS-WORKER' in {frame['node'] for frame in job['frames']},
              'the job completes with the other computer', job)
        return
    for key in (first, second):
        job = farm.wait(key, {'test_completed', 'test_failed'}, 90)
        check(job['stage'] == 'test_completed', f'{job["name"]}: the test frames are complete', job)
    # The other computer stops sharing: the reason is visible, and a job that
    # this computer may render alone goes on.
    third, fourth = (farm.origin.run('submit', zero, '--name', name, '--wait')['job']['id']
                     for name in ('waits', 'goes on'))
    farm.worker.run('settings', 'set', '--share', 'off')
    deadline = time.time() + 30
    while farm.origin.run('peers')['peers'][0]['share'] and time.time() < deadline:
        time.sleep(0.5)
    farm.begin(third, '0-4', '0,1')
    farm.origin.run('workers', fourth, '--remove', 'NAS-WORKER')
    farm.begin(fourth, '0-4', '1')
    job = farm.wait(fourth, {'test_completed', 'test_failed'}, 90)
    check(job['stage'] == 'test_completed', 'a job behind a waiting job is rendered', job)
    waiting = farm.job(third)
    check(waiting['stage'] == 'testing' and '共享' in waiting['waiting'],
          'the job tells why it waits', waiting)
    log('reason: ' + waiting['waiting'])
    rows = farm.origin.run('workers', third)['workers']
    check(rows[0]['dispatch'] == 'unavailable' and rows[0]['dispatch_detail'],
          '"workers" tells the reason for each computer', rows)
    farm.worker.run('settings', 'set', '--share', 'on')
    job = farm.wait(third, {'test_completed', 'test_failed'}, 90)
    check(job['stage'] == 'test_completed' and not job['waiting'],
          'the job continues when the computer comes back', job)


def part_retry(farm):
    """0.3.0-nas.3 gave up a package when somebody read its progress file."""
    stop, held = threading.Event(), [0]

    def reader():
        while not stop.is_set():
            for node in (farm.origin, farm.worker):
                for path in glob.glob(os.path.join(node.data, '**', 'render-package.json'),
                                      recursive=True):
                    try:
                        with open(path, 'rb') as handle:
                            handle.read()
                            held[0] += 1
                            time.sleep(0.01)
                    except OSError:
                        pass
            time.sleep(0.002)

    thread = threading.Thread(target=reader, daemon=True)
    thread.start()
    key = farm.submit('unattended')['id']
    # Nobody waits for the test frame, and nobody runs "start".
    farm.origin.run('test', key, '--frames', '1-12', '--package', '4', '--test-frames', '1',
                    '--then-start')
    check(farm.job(key)['start_after_test'], 'the job starts after its test frame')
    second = farm.origin.run('submit', os.path.join(farm.nas, 'shot', 'shot.blend'),
                             '--name', 'start early', '--wait')['job']['id']
    farm.begin(second, '1-4', '1')
    early = farm.origin.run('start', second)
    check('自动' in early.get('notice', ''), '"start" is accepted during the test frame', early)
    for name in (key, second):
        job = farm.wait(name, {'completed', 'failed', 'test_failed', 'test_completed'})
        check(job['stage'] == 'completed' and all(frame['retries'] == 0 for frame in job['frames']),
              f'{job["name"]}: all frames are complete without a failure', job)
        for frame in job['frames']:
            check_picture(frame['output'])
    stop.set()
    thread.join()
    lines = []
    for node in (farm.origin, farm.worker):
        for path in glob.glob(os.path.join(node.data, 'logs', '*.log')):
            with open(path, encoding='utf-8', errors='replace') as handle:
                lines += [line for line in handle if 'ended early' in line or 'rendered again' in line]
    check(held[0] > 20 and not lines, f'no package ended early; the file was held {held[0]} times',
          lines)


def part_local(farm):
    """The local files of a computer can go to another disk while it renders."""
    before, after = farm.origin.data, os.path.join(farm.local, 'local files')
    stop, seen = threading.Event(), {'before': 0, 'after': 0, 'windows': []}

    def watch():
        while not stop.is_set():
            for name, folder in (('before', before), ('after', after)):
                seen[name] += len(glob.glob(os.path.join(folder, 'temp', '*', 'blender_*')))
            seen['windows'] += glob.glob(os.path.join(farm.temp, 'blender_*'))
            time.sleep(0.02)

    thread = threading.Thread(target=watch, daemon=True)
    thread.start()
    refused = farm.origin.run('storage', 'move', os.path.join(farm.nas, 'local'), expect=1)
    check('NAS' in refused.get('error', ''), 'the local files cannot go to the NAS', refused)
    key = farm.submit('local files')['id']
    farm.origin.run('test', key, '--frames', '1-12', '--package', '4', '--test-frames', '1',
                    '--then-start')
    wait_until(lambda: seen['before'] and farm.origin.run('status')['node']['assigned'],
               'the computer renders')
    began = time.time()
    farm.origin.run('storage', 'move', after)
    log(f'the local files moved after {time.time() - began:.1f} s')
    state = farm.origin.run('storage')
    check(state['storage_mode'] == 'nas' and state['project_storage'].lower() == after.lower(),
          'the computer uses the new folder and stays in NAS mode', state)
    check(os.path.isdir(os.path.join(after, 'jobs')) and
          not os.path.exists(os.path.join(before, 'jobs')), 'the frame logs moved too')
    job = farm.wait(key, {'completed', 'failed', 'test_failed', 'test_completed'})
    check(job['stage'] == 'completed' and all(frame['retries'] == 0 for frame in job['frames']),
          'the job is complete without a failed frame', job)
    for frame in job['frames']:
        check_picture(frame['output'])
    key = farm.add(os.path.join(farm.nas, 'shot', 'shot.blend'), 'after the move', '1-8', '1-8')
    farm.wait(key, {'test_completed'})
    wait_until(lambda: seen['after'], 'Blender uses the new folder')
    stop.set()
    thread.join()
    check(seen['before'] and seen['after'] and not seen['windows'],
          'Blender keeps its temporary files in the local folder', seen)
    left = [name for name in tree(after) if name.startswith('temp/')]
    check(not left and not os.listdir(os.path.join(after, 'temp')),
          'no temporary file is left', left)
    farm.origin.data = after
    farm.no_local_copies()


def part_stop(farm):
    """Nobody waits for the current frame when a computer must be free now."""
    slow = farm.variant('slow.blend', "scene.render.engine = 'CYCLES'\nscene.cycles.device = 'CPU'\n"
                        'scene.cycles.use_adaptive_sampling = False\nscene.cycles.samples = 1000000\n'
                        'scene.cycles.time_limit = 12\nscene.render.threads_mode = "FIXED"\n'
                        'scene.render.threads = 2')
    key = farm.add(slow, 'long frames', '1-5', '1')
    farm.wait(key, {'test_completed'})
    names = {'NAS-ORIGIN': farm.origin, 'NAS-WORKER': farm.worker}

    def both_render():
        rows = farm.job(key)['frames']
        return {row['node'] for row in rows if row['state'] == 'rendering'} == set(names)

    def blenders(node):
        if MAC:
            text = subprocess.run(['ps', '-Axo', 'command='], capture_output=True).stdout
            return sum('--background' in line and node.data + os.sep in line
                       for line in text.decode('utf-8', 'replace').splitlines())
        text = subprocess.run(
            ['powershell', '-NoProfile', '-Command', 'Get-CimInstance Win32_Process -Filter '
             '"name=\'blender.exe\'" | ForEach-Object CommandLine'],
            capture_output=True, timeout=60).stdout.decode('utf-8', 'replace')
        return text.lower().count((os.path.basename(farm.local) + os.sep +
                                   os.path.basename(node.data)).lower())

    def pause(node, name):
        check(blenders(node) > 0, f'Blender runs on {name}')
        began = time.time()
        state = node.run('pause')
        seconds = time.time() - began
        check(state['paused'] and not state['share'] and not state['rendering'] and seconds < 5,
              f'{name} is free after {seconds:.1f} s', state)
        check(blenders(node) == 0, f'no Blender is left on {name}')

    farm.origin.run('start', key)
    wait_until(both_render, 'both computers are in the middle of a frame')
    pause(farm.worker, 'NAS-WORKER')
    pause(farm.origin, 'NAS-ORIGIN')
    job = farm.job(key)
    check(job['stage'] == 'rendering' and job['frames_failed'] == 0 and
          sum(row['state'] == 'pending' for row in job['frames']) >= 3,
          'the frames went back to the queue', job)
    wait_until(lambda: '本机已停止渲染' in farm.job(key).get('waiting', ''),
               'the job tells why it waits')
    for node in names.values():
        state = node.run('unpause')
        check(state['share'] and not state['paused'], 'the computer renders and shares again', state)
    wait_until(both_render, 'both computers render again')
    began = time.time()
    check(farm.origin.run('stop', 'all', '--now')['stopped'] == [key], 'the job is stopped')
    wait_until(lambda: not any(node.run('status')['node']['assigned'] for node in names.values()),
               'both computers are free')
    check(time.time() - began < 6, f'this took {time.time() - began:.1f} s')
    # "stop" lets the current frames complete. Somebody who then needs the
    # computer does not have to wait for them.
    farm.origin.run('resume', key)
    wait_until(both_render, 'both computers go on after "resume"')
    farm.origin.run('stop', key)
    time.sleep(1)
    pause(farm.worker, 'NAS-WORKER, which completes its last frame,')
    pause(farm.origin, 'NAS-ORIGIN, which completes its last frame,')
    for node in names.values():
        node.run('unpause')
    farm.origin.run('resume', key)
    job = farm.wait(key, {'completed', 'failed'})
    check(job['stage'] == 'completed' and all(row['retries'] == 0 for row in job['frames']),
          'the stopped job goes on and completes', job)


def part_versions(farm):
    # The second node has another Blender version. The audio file exists only
    # until the submission, as on a disk of the artist's computer.
    sound = os.path.join(farm.local, 'track.wav')
    with wave.open(sound, 'wb') as handle:
        handle.setnchannels(1)
        handle.setsampwidth(2)
        handle.setframerate(8000)
        handle.writeframes(b'\0\0' * 8000)
    # A packed texture keeps the old path of the artist's computer.
    packed = os.path.join(farm.local, 'only here', 'packed.png')
    os.makedirs(os.path.dirname(packed))
    shutil.copyfile(os.path.join(farm.nas, 'shared', 'green.png'), packed)
    project = farm.variant('sound.blend', f'item = bpy.data.sounds.load({sound!r})\n'
                                          'item.use_fake_user = True\n'
                                          f'image = bpy.data.images.load({packed!r})\n'
                                          'image.pack()\nimage.use_fake_user = True')
    key = farm.origin.run('submit', project, '--name', 'other version', '--wait')['job']['id']
    os.remove(sound)
    shutil.rmtree(os.path.dirname(packed))
    farm.origin.run('test', key, '--frames', '1-8', '--package', '2', '--test-frames', '1')
    job = farm.wait(key, {'test_completed', 'test_failed'})
    rows = farm.origin.run('workers', key)['workers']
    check(job['stage'] == 'test_completed' and job['frames'][0]['node'] == 'NAS-WORKER',
          'the computer with the other Blender version rendered the test frame', [job, rows])
    text = farm.origin.run('log', key, '--frame', '1')['log']
    line = next((row for row in text.splitlines() if 'renders a project of Blender' in row), '')
    check(line, 'the log names both versions', text[:1500])
    log(line)
    farm.origin.run('start', key)
    job = farm.wait(key, {'completed', 'failed'})
    check(job['stage'] == 'completed', 'the job is complete', job)
    log('rendered by: ' + ', '.join(sorted({frame['node'] for frame in job['frames']})))
    for frame in job['frames']:
        check_picture(frame['output'])
    # A sound file that is missing already at the submission does not stop it.
    key = farm.origin.run('submit', project, '--name', 'no sound', '--wait')['job']['id']
    check(farm.job(key)['stage'] == 'ready', 'a missing sound file does not stop the submission')


def part_foreign(farm):
    """A Mac opens the files that a Windows project names on the server."""
    share = next(entry.split('=')[0] for entry in
                 os.environ['RENDERMESH_TEST_SHARES'].split(';'))
    below = os.path.relpath(farm.nas, share).replace('/', '\\')
    server = server_form(farm.nas)
    # Red stays relative, but with backslashes. The linked file has an address.
    windows = farm.variant('windows.blend', f"""
def named(text): return next(value for value in bpy.data.images if text in value.filepath)
named('red.png').filepath = '//tex\\\\red.png'
named('green.png').filepath = {'Z:' + chr(92) + below + chr(92) + 'shared' + chr(92) + 'green.png'!r}
named('blue.png').pack()
bpy.data.libraries[0].filepath = {server + chr(92) + 'shared' + chr(92) + 'char.blend'!r}
strips = scene.sequence_editor_create()
strips = strips.strips if hasattr(strips, 'strips') else strips.sequences
strip = strips.new_image('Strip', {os.path.join(farm.nas, 'shared', 'green.png')!r}, 1, 1)
strip.directory = {server + chr(92) + 'shared' + chr(92)!r}
strip.mute = True
scene.render.use_sequencer = False
scene.render.filepath = {'Z:' + chr(92) + below + chr(92) + 'render' + chr(92) + 'shot_####'!r}
""")
    result = farm.origin.run('submit', windows, '--name', 'windows', '--wait')
    job = result['job']
    check(job['stage'] == 'ready', 'the Windows project is ready', result)
    with open(os.path.join(farm.library, 'jobs', job['id'], 'project.json'),
              encoding='utf-8') as handle:
        manifest = json.load(handle)
    references = [row['ref'] for row in manifest['assets']]
    check(all(ref.startswith(('library://', 'share://')) for ref in references) and
          sum(ref.endswith(('red.png', 'green.png', 'char.blend', 'yellow.png'))
              for ref in references) >= 4, 'its files on the NAS are used in place', references)
    # Other computers must be able to open every path of the stored copy.
    stored = os.path.join(farm.library, 'jobs', job['id'], 'windows.blend')
    text = subprocess.run(
        [farm.blender, '--background', stored, '--python-expr',
         'import bpy, json\nprint("PATHS " + json.dumps(bpy.utils.blend_paths(absolute=False, '
         'packed=False, local=True)))'], capture_output=True, timeout=120).stdout.decode()
    paths = json.loads(next(row for row in text.splitlines() if row.startswith('PATHS '))[6:])
    check(paths and all(path.startswith('//') and '\\' not in path for path in paths),
          'the stored copy has only relative paths', paths)
    farm.test(job['id'], 4)
    farm.origin.run('start', job['id'])
    job = farm.wait(job['id'], {'completed', 'failed'})
    check(job['stage'] == 'completed', 'the job is complete', job)
    for frame in job['frames']:
        check_picture(frame['output'])
    check('NAS-WORKER' in {frame['node'] for frame in job['frames']},
          'the second computer rendered too', job)
    # The copy that Windows stores keeps the address of a file on another share.
    key = farm.submit('from windows')['id']
    folder = os.path.join(farm.library, 'jobs', key)
    changed = subprocess.run(
        [farm.blender, '--background', os.path.join(folder, 'shot.blend'), '--python-expr',
         f"import bpy\nnext(value for value in bpy.data.images if 'green.png' in value.filepath)"
         f".filepath = {server + chr(92) + 'shared' + chr(92) + 'green.png'!r}\n"
         'bpy.ops.wm.save_mainfile()'], capture_output=True, timeout=120)
    check(changed.returncode == 0, 'the stored copy now names the server', changed.stdout[-500:])
    # The submitter knows the file by its size and time: describe the new copy.
    path, stamp = os.path.join(folder, 'project.json'), os.stat(os.path.join(folder, 'shot.blend'))
    with open(path, encoding='utf-8') as handle:
        manifest = json.load(handle)
    for row in manifest['assets']:
        if row['ref'].endswith('/shot.blend') and row['ref'].startswith('library://'):
            row['size'] = stamp.st_size
            row['modified'] = stamp.st_mtime_ns // 100 + 116444736000000000
    text = json.dumps(manifest, ensure_ascii=False)
    farm.origin.stop()
    with open(path, 'w', encoding='utf-8') as handle:
        handle.write(text)
    for name in glob.glob(os.path.join(farm.origin.data, 'jobdb', key + '.json')):
        with open(name, encoding='utf-8') as handle:
            record = json.load(handle)
        if 'project_hash' in record:
            record['project_hash'] = hashlib.sha256(text.encode()).hexdigest()
            with open(name, 'w', encoding='utf-8') as handle:
                json.dump(record, handle)
    farm.origin.start(farm.temp)
    wait_until(lambda: farm.origin.run('storage')['library']['state'] == 'online' and any(
        row['library_ready'] for row in farm.origin.run('status')['peers']), 'the farm is back')
    farm.test(key, 4)
    farm.origin.run('start', key)
    job = farm.wait(key, {'completed', 'failed'})
    check(job['stage'] == 'completed', 'a Mac renders the project that Windows stored', job)
    for frame in job['frames']:
        check_picture(frame['output'])


def part_remount(farm):
    """The share goes away and comes back as another folder, as after a restart."""
    address, mounted = os.environ['RENDERMESH_TEST_MOUNT'], farm.nas
    while not os.path.ismount(mounted):
        mounted = os.path.dirname(mounted)
    moved = mounted + '-1'
    os.makedirs(moved, exist_ok=True)
    key = farm.submit('remount')['id']
    farm.test(key, 12)
    farm.origin.run('start', key)
    wait_until(lambda: farm.job(key)['frames_completed'] >= 2, 'the job renders')
    subprocess.run(['umount', '-f', mounted], check=True, capture_output=True, timeout=30)
    log('the share is not mounted any more')
    nodes = (farm.origin, farm.worker)
    states = lambda: [node.run('storage')['library'] for node in nodes]
    wait_until(lambda: all(row['state'] == 'offline' for row in states()),
               'both computers report that the NAS is away', 60)
    log('message: ' + states()[0]['message'])
    wait_until(lambda: 'NAS' in farm.job(key)['waiting'], 'the job tells why it waits', 60)
    job = farm.job(key)
    check(job['stage'] == 'rendering' and job['frames_failed'] == 0,
          'no frame counts as failed', job)
    subprocess.run(['mount_smbfs', '-N', '-o', 'nobrowse', address, moved], check=True,
                   capture_output=True, timeout=30)
    log('the share is mounted in another folder')
    try:
        wait_until(lambda: all(row['state'] == 'online' and row['path'].startswith(moved)
                               for row in states()), 'both computers follow the share', 60)
        job = farm.wait(key, {'completed', 'failed'})
        check(job['stage'] == 'completed', 'the job completes by itself', job)
        for frame in job['frames']:
            check(frame['output'].startswith(moved), 'the image is in the new folder', frame)
            check_picture(frame['output'])
        farm.no_local_copies()
    finally:
        farm.close()
        shutil.rmtree(farm.nas.replace(mounted, moved, 1), ignore_errors=True)
        subprocess.run(['umount', moved], capture_output=True, timeout=30)
        os.rmdir(moved)
        subprocess.run(['mount_smbfs', '-N', '-o', 'nobrowse', address, mounted], check=True,
                       capture_output=True, timeout=30)


def part_outage(farm):
    key = farm.submit('outage')['id']
    farm.test(key, 12)
    farm.origin.run('start', key)
    # What the nodes do at the moment of the outage is a matter of chance:
    # opening the project, rendering, saving or publishing. Try three times.
    for number, frames in enumerate((1, 3, 6), 1):
        log(f'outage {number}')
        library_goes_away(farm, key, frames, number == 1)
    job = farm.wait(key, {'completed', 'failed'})
    check(job['stage'] == 'completed', 'the job continues by itself and completes', job)
    for frame in job['frames']:
        check_picture(frame['output'])
    farm.no_local_copies()


def library_goes_away(farm, key, frames, thorough):
    deadline = time.time() + 120
    while farm.job(key)['frames_completed'] < frames and time.time() < deadline:
        time.sleep(0.1)
    time.sleep(random.random() * 2)
    if farm.job(key)['stage'] == 'completed':
        raise SystemExit('FAILED: the job was complete before the outage; use more frames')
    away = farm.library + '-away'
    for attempt in range(200):
        try:
            os.rename(farm.library, away)
            break
        except OSError:
            time.sleep(0.1)
    else:
        raise SystemExit('FAILED: the library folder could not be renamed')
    log('the library folder is away')
    try:
        for _ in range(60):
            state = farm.origin.run('storage')['library']
            if state['state'] != 'online':
                break
            time.sleep(0.5)
        check(state['state'] != 'online' and state['message'], 'the outage is reported', state)
        log('message: ' + state['message'])
        gone = time.time() + 15
        while os.path.exists(farm.library) and time.time() < gone:
            time.sleep(0.5)
        check(not os.path.exists(farm.library), 'nothing stays in the old place',
              tree(farm.library))
        time.sleep(8 if thorough else 1)
        job = farm.job(key)
        check(job['stage'] == 'rendering' and job['frames_failed'] == 0,
              f'the job waits; {job["frames_completed"]} of 12 frames are complete', job)
        if not thorough:
            return
        refused = farm.origin.run('submit', os.path.join(farm.nas, 'shot', 'shot.blend'), expect=1)
        log('new submission: ' + refused['error'])
        check(not os.path.exists(farm.library), 'nothing was written to the old place later')
        farm.no_local_copies()
    finally:
        os.rename(away, farm.library)
        log('the library folder is back')


def main():
    exe, blender, nas, local = (os.path.abspath(value) for value in sys.argv[1:5])
    extra = [value for value in sys.argv[5:] if value != '--reproduce']
    part = extra[0] if extra else 'main'
    farm = Farm(exe, blender, nas, local, part, extra[1] if len(extra) > 1 else None)
    try:
        farm.start()
        if part == 'queue':
            part_queue(farm, '--reproduce' in sys.argv)
        else:
            {'main': part_main, 'changed': part_changed, 'outage': part_outage,
             'retry': part_retry, 'local': part_local, 'stop': part_stop, 'versions': part_versions,
             'foreign': part_foreign, 'remount': part_remount}[part](farm)
        print(f'NAS_LIBRARY_OK {part}', flush=True)
        done = True
    except BaseException:
        done = False
        raise
    finally:
        farm.close()
        if done:
            # Both folders were created by this run.
            shutil.rmtree(farm.nas, ignore_errors=True)
            shutil.rmtree(farm.local, ignore_errors=True)
        else:
            log(f'files kept for analysis: {farm.nas} and {farm.local}')


if __name__ == '__main__':
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8')
    main()
