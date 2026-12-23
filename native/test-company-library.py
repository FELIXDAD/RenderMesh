"""Checks the company file next to the program: new computers connect by themselves.

Usage: python test-company-library.py <RenderMesh.exe> <nas folder> <local folder>

Uses a copy of the program in <local folder>\\programs\\company, because the file
RenderMesh.company.ini belongs next to it, and new folders below <nas folder>.
Runs only nodes without a window; private ports and data folders.
"""
import json
import os
import random
import shutil
import socket
import subprocess
import sys
import time

started = time.time()


def log(text):
    print(f'[{time.time() - started:6.1f}s] {text}', flush=True)


def check(condition, text, details=None):
    if not condition:
        raise SystemExit(f'FAILED: {text}\n{json.dumps(details, ensure_ascii=False)}')
    log('ok: ' + text)


def free_port():
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


class Computer:
    """A data folder and the company file that is there when its node starts."""

    def __init__(self, name, company=None, mode=None):
        self.folder = os.path.join(local, name)
        self.data = os.path.join(self.folder, 'data')
        os.makedirs(self.data)
        self.exe, self.company = os.path.join(program, 'RenderMesh.exe'), company
        config = {'discovery_port': random.randrange(30000, 39000),
                  'storage_mode': '' if mode is None else mode}
        if mode == 'earlier release':
            del config['storage_mode']
        with open(os.path.join(self.data, 'config.json'), 'w', encoding='utf-8') as handle:
            json.dump(config, handle)
        self.process = None
        computers.append(self)

    def write_company_file(self):
        # A node reads the file once, when it starts, so all computers can use
        # one program. Windows Firewall asks once for each place of a program.
        path = os.path.join(program, 'RenderMesh.company.ini')
        if os.path.exists(path):
            os.remove(path)
        if self.company is not None:
            with open(path, 'w', encoding='utf-8') as handle:
                handle.write(f'; written by the test\n[RenderMesh]\nshared_library = {self.company}\n')

    def run(self, *arguments, expect=0):
        result = subprocess.run([self.exe, *arguments, '--json', '--data-dir', self.data],
                                capture_output=True, timeout=120)
        text = result.stdout.decode('utf-8', 'replace').strip()
        value = json.loads(text.splitlines()[-1]) if text else {}
        if expect is not None and result.returncode != expect:
            raise SystemExit(f'FAILED: {arguments}: exit {result.returncode}: {value}')
        return value

    def start(self):
        # Other tests run at the same time and can take a free port first.
        for _ in range(4):
            path = os.path.join(self.data, 'config.json')
            with open(path, encoding='utf-8') as handle:
                config = json.load(handle)
            config['http_port'] = free_port()
            with open(path, 'w', encoding='utf-8') as handle:
                json.dump(config, handle)
            self.write_company_file()
            self.process = subprocess.Popen([self.exe, 'serve', '--data-dir', self.data],
                                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            deadline = time.time() + 15
            while time.time() < deadline and self.process.poll() is None:
                if subprocess.run([self.exe, 'status', '--json', '--data-dir', self.data],
                                  capture_output=True, timeout=30).returncode == 0:
                    return self
                time.sleep(0.3)
            log('start again with another port: ' + self.folder)
            self.stop()
        raise SystemExit('FAILED: the node does not start: ' + self.folder)

    def stop(self):
        if self.process:
            if self.process.poll() is None:
                self.process.terminate()
            self.process.wait(timeout=30)
            self.process = None

    def wait(self, condition, what, seconds=45):
        deadline = time.time() + seconds
        while time.time() < deadline:
            value = condition()
            if value:
                return value
            time.sleep(0.3)
        raise SystemExit(f'FAILED: timeout: {what}: {self.run("storage", expect=None)}')

    def connected(self):
        value = self.run('storage')
        return value if value['library'].get('state') == 'online' else None

    def mode(self):
        with open(os.path.join(self.data, 'config.json'), encoding='utf-8') as handle:
            return json.load(handle).get('storage_mode')


def main():
    library, wrong = os.path.join(nas, '公司共享库'), os.path.join(nas, 'Not a library')
    later = os.path.join(nas, 'Later')
    for folder in (library, wrong):
        os.makedirs(folder)
    admin = Computer('admin', mode='local').start()
    check('RenderMesh.company.ini' in admin.run('storage', 'nas', expect=1)['error'],
          'without the file, "storage nas" needs a folder')
    first = admin.run('storage', 'nas', library)
    shutil.copytree(library, later + '-away')

    machines = {
        'new': Computer('new', library),
        'slashes': Computer('slashes', library.replace('\\', '/')),
        'wrong': Computer('wrong', wrong),
        'late': Computer('late', later),
        'broken': Computer('broken', ''),
        'local': Computer('local', library, 'local'),
        'earlier': Computer('earlier', library, 'earlier release'),
        'refused': Computer('refused', wrong),
    }
    for machine in machines.values():
        machine.start()

    new = machines['new'].wait(machines['new'].connected, 'the new computer')
    check(new['storage_mode'] == 'nas' and new['library']['id'] == first['library']['id'] and
          new['library']['path'].lower() == first['library']['path'].lower(),
          'a new computer connects to the company library by itself', new)
    check(machines['new'].mode() == 'nas', 'the choice is stored')
    machines['slashes'].wait(machines['slashes'].connected, 'the path with slashes')
    log('ok: a path with forward slashes works')

    def problem(name, text):
        value = machines[name].wait(
            lambda: (lambda row: row if row['company_library_error'] else None)(
                machines[name].run('storage')), 'the reason')
        check(text in value['company_library_error'] and value['storage_mode'] == 'local' and
              machines[name].mode() == '', f'{name}: the reason is reported', value)
    problem('wrong', '不是 RenderMesh 共享库')
    check(os.listdir(wrong) == [], 'a wrong path never becomes a library', os.listdir(wrong))
    problem('broken', 'shared_library')
    problem('late', '找不到')
    os.rename(later + '-away', later)
    machines['late'].wait(machines['late'].connected, 'the library that appeared later')
    log('ok: the computer connects when the library appears later')

    for name in ('local', 'earlier'):
        value = machines[name].run('storage')
        check(value['storage_mode'] == 'local' and machines[name].mode() in ('local', None) and
              value['company_library'] and not value['company_library_error'],
              f'{name}: a computer that already has a storage mode does not change', value)
    value = machines['local'].run('storage', 'nas')
    check(value['library']['id'] == first['library']['id'],
          '"storage nas" without a folder uses the company library', value)

    problem('refused', '不是 RenderMesh 共享库')
    machines['refused'].run('storage', 'local')
    machines['refused'].stop()
    machines['refused'].company = library
    machines['refused'].start()
    time.sleep(8)
    check(machines['refused'].run('storage')['storage_mode'] == 'local',
          'the answer "local" stays, also after a new start')
    log('COMPANY_LIBRARY_OK')


if __name__ == '__main__':
    source, nas_root, local_root = (os.path.abspath(value) for value in sys.argv[1:4])
    name = 'company-' + time.strftime('%H%M%S') + f'-{random.randrange(1000):03d}'
    nas, local = os.path.join(nas_root, name), os.path.join(local_root, name)
    program = os.path.join(local_root, 'programs', 'company')
    shutil.rmtree(program, ignore_errors=True)
    for folder in (nas, local, program):
        os.makedirs(folder)
    shutil.copyfile(source, os.path.join(program, 'RenderMesh.exe'))
    computers = []
    try:
        main()
    finally:
        for computer in computers:
            computer.stop()
        time.sleep(1)
        # Both folders were created by this run.
        for folder in (nas, local):
            shutil.rmtree(folder, ignore_errors=True)
