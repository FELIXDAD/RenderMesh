"""End-to-end farm test on one Mac: two isolated nodes and the real Blender.

Usage: python3 test-mac-farm.py <RenderMesh> <Blender.app or Blender executable>

Both nodes use their own data folder, free ports, a private discovery port and
a random matching ID, so the test never joins a real farm. Node "worker" shares
its computer; node "origin" submits. The test covers discovery, pairing,
project transfer, test frames, the full render, File Output results, the
mapping of Windows output folders and the refusal of LAN updates.

A development build ignores keyboard and mouse activity during the test. With a
release build, do not touch the Mac while the test runs.
"""
import json
import os
import random
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unicodedata
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))


def free_port(kind=socket.SOCK_STREAM):
    with socket.socket(socket.AF_INET, kind) as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


class Node:
    def __init__(self, exe, root, name, config, environment):
        self.exe, self.name, self.environment = exe, name, environment
        self.data = os.path.join(root, name)
        self.port = free_port()
        os.makedirs(self.data)
        with open(os.path.join(self.data, 'config.json'), 'w', encoding='utf-8') as handle:
            json.dump({'node_name': name, 'http_port': self.port, **config}, handle)
        self.output = open(os.path.join(root, name + '.out'), 'wb')
        self.process = subprocess.Popen([exe, 'serve', '--data-dir', self.data],
                                        stdout=self.output, stderr=subprocess.STDOUT,
                                        env=environment)

    def run(self, *args, expect=0):
        result = subprocess.run([self.exe, *args, '--json', '--data-dir', self.data],
                                capture_output=True, timeout=120, env=self.environment)
        text = result.stdout.decode('utf-8', 'replace').strip()
        if result.returncode != expect:
            raise SystemExit(f'{self.name} {args}: exit {result.returncode}: {text}')
        return json.loads(text) if text else {}

    def wait(self, what, check, *args, timeout=60):
        deadline = time.time() + timeout
        value = None
        while time.time() < deadline:
            result = subprocess.run([self.exe, *args, '--json', '--data-dir', self.data],
                                    capture_output=True, timeout=60, env=self.environment)
            if result.returncode == 0:
                value = json.loads(result.stdout.decode('utf-8'))
                if check(value):
                    return value
            time.sleep(0.25)
        raise SystemExit(f'{self.name}: no {what} within {timeout} s: {json.dumps(value)[:3000]}')

    def log(self):
        folder = os.path.join(self.data, 'logs')
        return ''.join(open(os.path.join(folder, name), encoding='utf-8').read()
                       for name in sorted(os.listdir(folder)))

    def stop(self):
        self.process.terminate()
        self.process.wait(timeout=30)
        self.output.close()


def png_size(path):
    with open(path, 'rb') as handle:
        header = handle.read(24)
    assert header[:8] == b'\x89PNG\r\n\x1a\n', path
    return int.from_bytes(header[16:20], 'big'), int.from_bytes(header[20:24], 'big')


def render(origin, project, frames, package):
    started = time.time()
    submitted = origin.run('submit', project, '--wait')
    job_id = submitted['job']['id']
    transfers = submitted['job']['transfers']
    assert [t['state'] for t in transfers] in (['completed'], ['cached']), transfers
    origin.run('test', job_id, '--package', str(package), '--test-frames', '1')
    finished = {'test_completed', 'test_failed'}
    job = origin.wait('test result', lambda v: v['job']['stage'] in finished, 'job', job_id,
                      timeout=120)['job']
    assert job['stage'] == 'test_completed', job
    origin.run('start', job_id)
    job = origin.wait('final result', lambda v: v['job']['stage'] in {'completed', 'failed'},
                      'job', job_id, timeout=180)['job']
    assert job['stage'] == 'completed' and job['frames_completed'] == frames, job
    print(f'  {job["render_engine"]}: {frames} frames in {time.time() - started:.1f} s, by ' +
          ', '.join(f'{f["frame"]}:{f["node"]}' for f in job['frames']))
    for frame in job['frames']:
        assert png_size(frame['output']) == (96, 96), frame
        assert frame['ended_at'] >= frame['started_at'] > 0, frame
    return submitted, job


def main():
    exe, blender = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    if blender.endswith('.app'):
        blender = os.path.join(blender, 'Contents', 'MacOS', 'Blender')
    root = os.path.realpath(tempfile.mkdtemp(prefix='RenderMesh-farm-'))
    environment = {**os.environ, 'BLENDER_USER_RESOURCES': os.path.join(root, 'blender-user'),
                   'RENDERMESH_TEST_IDLE_SECONDS': '600'}
    nodes = []
    ok = False
    try:
        projects = os.path.join(root, 'projects')
        subprocess.run([blender, '--background', '--factory-startup', '--python-exit-code', '9',
                        '--python', os.path.join(HERE, 'tests', 'make_mac_fixtures.py'), '--',
                        projects], check=True, capture_output=True, timeout=120, env=environment)
        shared = {'blender_path': blender, 'discovery_port': free_port(socket.SOCK_DGRAM),
                  'invite_code': f'{random.randrange(1000000):06d}', 'pairing_pending': True,
                  'idle_after_seconds': 1}
        worker = Node(exe, root, 'worker', {**shared, 'share_enabled': True}, environment)
        nodes.append(worker)
        origin = Node(exe, root, 'origin', {**shared, 'share_enabled': False}, environment)
        nodes.append(origin)

        ready = lambda v: any(p['trusted'] and p['share'] and p['renderer_ready'] and
                              p['idle_ready'] for p in v['peers'])
        started = time.time()
        status = origin.wait('ready worker', ready, 'status')
        assert len(status['peers']) == 1, status
        print(f'  discovered and paired in {time.time() - started:.1f} s; worker hardware: '
              f'{status["peers"][0]["cpu_model"]}, {status["peers"][0]["gpu_models"]}')

        with open(os.path.join(worker.data, 'config.json'), encoding='utf-8') as handle:
            token = json.load(handle)['cluster_token']
        for route in ('manifest', 'package'):
            request = urllib.request.Request(
                f'http://127.0.0.1:{worker.port}/v1/update/{route}', headers={'X-RM-Token': token})
            try:
                urllib.request.urlopen(request, timeout=5)
                raise SystemExit('a macOS node offered an update package')
            except urllib.error.HTTPError as error:
                assert error.code == 404, error
        assert os.stat(os.path.join(worker.data, 'config.json')).st_mode & 0o077 == 0

        # Windows project: Cycles on Metal, File Output, tex bundle.
        folder = os.path.join(projects, 'windows')
        submitted, job = render(origin, os.path.join(folder, 'shot.blend'), 6, 3)
        assert submitted['report']['requires_gpu'], submitted
        names = {frame['node'] for frame in job['frames']}
        assert 'worker' in names, names
        output = os.path.join(folder, 'RenderMesh Output')
        for frame in range(1, 7):
            assert os.path.isfile(f'{output}/C/renders/shot/beauty_{frame:04d}.png'), frame
        passes = sorted(name for _, _, files in os.walk(os.path.join(output, 'D', 'Comp', 'shot'))
                        for name in files)
        assert len(passes) == 6, passes
        assert not [name for _, _, files in os.walk(folder) for name in files
                    if name.endswith(('.tmp', '.bak'))]
        bundle = open(os.path.join(origin.data, 'jobs', job['id'], 'project.rmp'), 'rb').read()
        composed = unicodedata.normalize('NFC', 'tex/caf\u00e9 \u8d34\u56fe.png').encode()
        assert composed in bundle[:4096] or composed in bundle, 'bundle name is not composed'

        logs = ''
        for name in os.listdir(os.path.join(origin.data, 'jobs', job['id'], 'logs')):
            logs += open(os.path.join(origin.data, 'jobs', job['id'], 'logs', name),
                         encoding='utf-8').read()
        assert 'RenderMesh Cycles GPU: METAL:' in logs, logs[:2000]
        assert 'CPU:' not in logs.split('RenderMesh Cycles GPU:')[1].splitlines()[0], logs[:2000]

        # Mac project: Eevee.
        _, job = render(origin, os.path.join(projects, 'mac', 'shot.blend'), 4, 2)
        assert 'worker' in {frame['node'] for frame in job['frames']}, job
        assert len(os.listdir(os.path.join(projects, 'mac', 'render'))) == 4

        for job in origin.run('jobs')['jobs']:
            origin.run('delete', job['id'])
        cache = os.path.join(worker.data, 'cache', 'projects')
        deadline = time.time() + 75
        while os.path.isdir(cache) and os.listdir(cache) and time.time() < deadline:
            time.sleep(0.5)
        assert not os.path.isdir(cache) or not os.listdir(cache), 'the worker kept the project'
        for node in nodes:
            problems = [line for line in node.log().splitlines() if '[ERROR]' in line]
            assert not problems, problems
        ok = True
        print('MAC_FARM_OK')
    finally:
        for node in nodes:
            node.stop()
        if ok or '--keep' not in sys.argv:
            shutil.rmtree(root, ignore_errors=True)
        else:
            print('kept', root)


if __name__ == '__main__':
    main()
