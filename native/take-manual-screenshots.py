"""Takes the screenshots of the user manual with real windows and a real render.

Usage: python take-manual-screenshots.py <RenderMesh-dev.exe> <blender.exe> <nas folder>
                                         <local folder> <screenshot folder> [--automation]

--automation presses the buttons with BM_CLICK, as accessibility tools do. Without
it, the script sends the messages of a mouse click. --company takes only the pictures
of new installations, which needs less than a minute.

Two isolated nodes run on this computer: the desktop program RENDER-01 and a node
without a window, RENDER-02. They use a new library below <nas folder>, new data
folders below <local folder>, private ports and the matching ID of the examples.
Needs an interactive desktop. The auto-start entry of Windows is not changed.
New installations with and without the file RenderMesh.company.ini follow at the end.
Next to each picture a .json file lists the controls with their positions, so that
marks can be drawn on the picture later.
"""
import ctypes
import json
import os
import random
import shutil
import socket
import struct
import subprocess
import sys
import time
import zlib
from ctypes import wintypes as w

DEMO = r'''
import math, os, sys
import bpy
target = sys.argv[sys.argv.index('--') + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.engine = 'CYCLES'
scene.cycles.device = 'CPU'
scene.cycles.samples = 48
scene.render.resolution_x, scene.render.resolution_y = 1280, 720
scene.render.image_settings.file_format = 'PNG'
scene.render.filepath = '//render/' + os.path.splitext(os.path.basename(target))[0] + '_####'
scene.frame_start, scene.frame_end = 1, 24
world = bpy.data.worlds.new('World')
scene.world = world
world.use_nodes = True
world.node_tree.nodes['Background'].inputs[0].default_value = (0.05, 0.08, 0.14, 1)

def material(name, color, metallic, roughness):
    value = bpy.data.materials.new(name)
    value.use_nodes = True
    shader = value.node_tree.nodes['Principled BSDF']
    shader.inputs['Base Color'].default_value = color
    shader.inputs['Metallic'].default_value = metallic
    shader.inputs['Roughness'].default_value = roughness
    return value

bpy.ops.mesh.primitive_plane_add(size=40)
bpy.context.object.data.materials.append(material('Floor', (0.10, 0.12, 0.16, 1), 0, 0.35))
bpy.ops.mesh.primitive_monkey_add(size=2, location=(0, 0, 1.05))
head = bpy.context.object
head.modifiers.new('Subdivision', 'SUBSURF').render_levels = 2
bpy.ops.object.shade_smooth()
head.data.materials.append(material('Copper', (0.95, 0.38, 0.16, 1), 1, 0.25))
head.rotation_euler = (-0.35, 0, -0.7)
head.keyframe_insert('rotation_euler', frame=1)
head.rotation_euler = (-0.35, 0, 0.7)
head.keyframe_insert('rotation_euler', frame=24)
for index, (x, color) in enumerate(((-3, (0.1, 0.45, 0.9, 1)), (3, (0.9, 0.75, 0.2, 1)))):
    bpy.ops.mesh.primitive_uv_sphere_add(radius=0.7, location=(x, 1.4, 0.7))
    bpy.ops.object.shade_smooth()
    bpy.context.object.data.materials.append(material(f'Ball {index}', color, 0, 0.2))
for location, energy, size in (((-4, -4, 6), 700, 3), ((5, -2, 4), 260, 2), ((0, 6, 5), 500, 4)):
    light = bpy.data.objects.new('Light', bpy.data.lights.new('Light', 'AREA'))
    light.data.energy, light.data.size, light.location = energy, size, location
    scene.collection.objects.link(light)
    goal = light.constraints.new('TRACK_TO')
    goal.target, goal.track_axis, goal.up_axis = head, 'TRACK_NEGATIVE_Z', 'UP_Y'
camera = bpy.data.objects.new('Camera', bpy.data.cameras.new('Camera'))
camera.location, camera.data.lens = (0, -8, 2.6), 45
camera.rotation_euler = (math.radians(79), 0, 0)
scene.collection.objects.link(camera)
scene.camera = camera
os.makedirs(os.path.dirname(target), exist_ok=True)
bpy.ops.wm.save_as_mainfile(filepath=target)
scene.render.filepath = '//render/shot020_####'
scene.frame_end = 8
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(os.path.dirname(target), 'shot020.blend'),
                            copy=True)
print('DEMO_OK')
'''

ID_NODES, ID_JOBS, ID_ADD = 116, 117, 409
NAVIGATION = {'server': 126, 'tasks': 127, 'settings': 129}
UPLOAD_NEXT, CONFIG_SUBMIT, DIALOG, FILE_NAME = 506, 517, 600, 1148
MAIN, UPLOAD, CONFIG, DETAIL = ('RenderMeshNativeWindow', 'RenderMeshUploadProgress',
                                'RenderMeshSubmitConfig', 'RenderMeshJobDetail')
WM_CLOSE, WM_SETTEXT, BM_CLICK, WM_CANCELMODE = 0x0010, 0x000C, 0x00F5, 0x001F

started = time.time()


def log(text):
    print(f'[{time.time() - started:6.1f}s] {text}', flush=True)


def wait_for(condition, seconds, what):
    deadline = time.time() + seconds
    while time.time() < deadline:
        value = condition()
        if value:
            return value
        time.sleep(0.2)
    raise SystemExit('FAILED: timeout: ' + what)


# ----------------------------------------------------------------- windows

user32, gdi32 = (ctypes.WinDLL(name, use_last_error=True) for name in ('user32', 'gdi32'))
ENUM = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
for name, result, arguments in (
        ('EnumWindows', w.BOOL, (ENUM, w.LPARAM)),
        ('EnumChildWindows', w.BOOL, (w.HWND, ENUM, w.LPARAM)),
        ('GetWindowThreadProcessId', w.DWORD, (w.HWND, ctypes.POINTER(w.DWORD))),
        ('GetClassNameW', ctypes.c_int, (w.HWND, w.LPWSTR, ctypes.c_int)),
        ('GetWindowTextW', ctypes.c_int, (w.HWND, w.LPWSTR, ctypes.c_int)),
        ('GetDlgItem', w.HWND, (w.HWND, ctypes.c_int)),
        ('GetDlgCtrlID', ctypes.c_int, (w.HWND,)),
        ('GetParent', w.HWND, (w.HWND,)),
        ('IsWindowVisible', w.BOOL, (w.HWND,)),
        ('IsWindowEnabled', w.BOOL, (w.HWND,)),
        ('GetWindowRect', w.BOOL, (w.HWND, ctypes.POINTER(w.RECT))),
        ('PostMessageW', w.BOOL, (w.HWND, w.UINT, w.WPARAM, w.LPARAM)),
        ('SendMessageW', w.LPARAM, (w.HWND, w.UINT, w.WPARAM, w.LPVOID)),
        ('PrintWindow', w.BOOL, (w.HWND, w.HDC, w.UINT)),
        ('GetDC', w.HDC, (w.HWND,)),
        ('ReleaseDC', ctypes.c_int, (w.HWND, w.HDC)),
        ('SetForegroundWindow', w.BOOL, (w.HWND,)),
        ('GetForegroundWindow', w.HWND, ()),
        ('AttachThreadInput', w.BOOL, (w.DWORD, w.DWORD, w.BOOL)),
        ('SetWindowPos', w.BOOL, (w.HWND, w.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                  ctypes.c_int, w.UINT)),
        ('GetDpiForWindow', w.UINT, (w.HWND,))):
    function = getattr(user32, name)
    function.restype, function.argtypes = result, arguments
for name, result, arguments in (
        ('CreateCompatibleDC', w.HDC, (w.HDC,)),
        ('CreateCompatibleBitmap', w.HBITMAP, (w.HDC, ctypes.c_int, ctypes.c_int)),
        ('SelectObject', w.HGDIOBJ, (w.HDC, w.HGDIOBJ)),
        ('DeleteObject', w.BOOL, (w.HGDIOBJ,)),
        ('DeleteDC', w.BOOL, (w.HDC,)),
        ('GetDIBits', ctypes.c_int, (w.HDC, w.HBITMAP, w.UINT, w.UINT, w.LPVOID, w.LPVOID,
                                     w.UINT))):
    function = getattr(gdi32, name)
    function.restype, function.argtypes = result, arguments


def class_name(window):
    buffer = ctypes.create_unicode_buffer(128)
    user32.GetClassNameW(window, buffer, 128)
    return buffer.value


def title(window):
    buffer = ctypes.create_unicode_buffer(1024)
    user32.GetWindowTextW(window, buffer, 1024)
    return buffer.value


def bounds(window):
    rect = w.RECT()
    user32.GetWindowRect(window, ctypes.byref(rect))
    return rect.left, rect.top, rect.right, rect.bottom


def windows_of(process, name):
    found = []

    def visit(window, _):
        owner = w.DWORD()
        user32.GetWindowThreadProcessId(window, ctypes.byref(owner))
        if owner.value == process.pid and class_name(window) == name and \
                user32.IsWindowVisible(window):
            found.append(window)
        return True
    user32.EnumWindows(ENUM(visit), 0)
    return found


def children(window):
    found = []

    def visit(child, _):
        found.append(child)
        return True
    user32.EnumChildWindows(window, ENUM(visit), 0)
    return found


def window_of(process, name, seconds=30):
    return wait_for(lambda: (windows_of(process, name) or [None])[0], seconds, 'window ' + name)


def pixels(window):
    """Size and BGRX rows of a window, also when other windows cover it."""
    left, top, right, bottom = bounds(window)
    width, height = right - left, bottom - top
    screen = user32.GetDC(None)
    memory = gdi32.CreateCompatibleDC(screen)
    bitmap = gdi32.CreateCompatibleBitmap(screen, width, height)
    previous = gdi32.SelectObject(memory, bitmap)
    user32.PrintWindow(window, memory, 2)
    gdi32.SelectObject(memory, previous)
    header = struct.pack('<IiiHHIIiiII', 40, width, -height, 1, 32, 0, 0, 0, 0, 0, 0)
    info = ctypes.create_string_buffer(header, 64)
    data = ctypes.create_string_buffer(width * height * 4)
    gdi32.GetDIBits(memory, bitmap, 0, height, data, info, 0)
    gdi32.DeleteObject(bitmap)
    gdi32.DeleteDC(memory)
    user32.ReleaseDC(None, screen)
    return width, height, bytearray(data.raw)


def write_png(path, width, height, data):
    rows = bytearray()
    for row in range(height):
        line = data[row * width * 4:(row + 1) * width * 4]
        rgb = bytearray(width * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = line[2::4], line[1::4], line[0::4]
        rows += b'\0' + rgb

    def chunk(kind, body):
        return (struct.pack('>I', len(body)) + kind + body +
                struct.pack('>I', zlib.crc32(kind + body)))
    with open(path, 'wb') as handle:
        handle.write(b'\x89PNG\r\n\x1a\n' +
                     chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) +
                     chunk(b'IDAT', zlib.compress(bytes(rows), 6)) + chunk(b'IEND', b''))


def save(window, name, overlay=None):
    width, height, data = pixels(window)
    left, top, _, _ = bounds(window)
    controls = []
    for child in children(window):
        if user32.IsWindowVisible(child):
            a, b, c, d = bounds(child)
            controls.append({'id': user32.GetDlgCtrlID(child), 'class': class_name(child),
                             'text': title(child), 'rect': [a - left, b - top, c - left, d - top]})
    if overlay:
        # The menu is a window of its own; put it where it is on the screen.
        menu_width, menu_height, menu = pixels(overlay)
        a, b, c, d = bounds(overlay)
        x, y = a - left, b - top
        for row in range(menu_height):
            if not 0 <= y + row < height or x < 0:
                continue
            count = min(menu_width, width - x)
            if count > 0:
                start = ((y + row) * width + x) * 4
                source = row * menu_width * 4
                data[start:start + count * 4] = menu[source:source + count * 4]
        controls.append({'id': 0, 'class': 'menu', 'text': '', 'rect': [x, y, c - left, d - top]})
    write_png(os.path.join(shots, name + '.png'), width, height, data)
    with open(os.path.join(shots, name + '.json'), 'w', encoding='utf-8') as handle:
        json.dump({'width': width, 'height': height, 'dpi': user32.GetDpiForWindow(window),
                   'title': title(window), 'controls': controls}, handle,
                  ensure_ascii=False, indent=1)
    log(f'saved {name}.png {width}x{height}')


def click(window, control, automation=None):
    item = user32.GetDlgItem(window, control)
    if not item:
        raise SystemExit(f'FAILED: control {control} not found')
    if automation or (automation is None and '--automation' in sys.argv):
        user32.PostMessageW(item, BM_CLICK, 0, 0)
    else:
        user32.PostMessageW(item, 0x0201, 1, point_at(12, 12))
        user32.PostMessageW(item, 0x0202, 0, point_at(12, 12))


def click_until(condition, window, control, what):
    for _ in range(4):
        click(window, control)
        deadline = time.time() + 12
        while time.time() < deadline:
            value = condition()
            if value:
                return value
            time.sleep(0.2)
    raise SystemExit('FAILED: no reaction to the button: ' + what)


def point_at(x, y):
    return (y << 16) | (x & 0xFFFF)


def click_first_row(items, button, double=False):
    """Clicks the first row of a table, just below its header."""
    header = user32.SendMessageW(items, 0x101F, 0, None)
    _, top, _, bottom = bounds(header)
    place = point_at(40, bottom - top + 12)
    down, up = (0x0204, 0x0205) if button == 'right' else (0x0201, 0x0202)
    user32.PostMessageW(items, down, 2 if button == 'right' else 1, place)
    user32.PostMessageW(items, up, 0, place)
    if double:
        user32.PostMessageW(items, 0x0203, 1, place)
        user32.PostMessageW(items, 0x0202, 0, place)


def bring_to_front(window):
    process = w.DWORD()
    thread = user32.GetWindowThreadProcessId(window, ctypes.byref(process))
    user32.SetWindowPos(window, None, 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0040)
    front = user32.GetForegroundWindow()
    other = user32.GetWindowThreadProcessId(front, ctypes.byref(process)) if front else 0
    attached = other and other != thread and user32.AttachThreadInput(thread, other, True)
    user32.SetForegroundWindow(window)
    return lambda: attached and user32.AttachThreadInput(thread, other, False)


# ------------------------------------------------------------------- nodes

def free_port():
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


def configure(folder, **values):
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, 'config.json'), 'w', encoding='utf-8') as handle:
        json.dump(values, handle, ensure_ascii=False)
    return folder


def cli(folder, *arguments, timeout=900):
    result = subprocess.run([exe, *arguments, '--json', '--data-dir', folder],
                            capture_output=True, timeout=timeout)
    text = result.stdout.decode('utf-8', 'replace').strip()
    value = json.loads(text.splitlines()[-1]) if text else {}
    if result.returncode:
        raise SystemExit(f'FAILED: {arguments}: exit {result.returncode}: {value}')
    return value


def answers(folder):
    return subprocess.run([exe, 'status', '--json', '--data-dir', folder],
                          capture_output=True, timeout=30).returncode == 0


def start(folder, *arguments):
    environment = dict(os.environ, TEMP=temporary, TMP=temporary, RENDERMESH_TEST_IDLE='1')
    return subprocess.Popen([exe, *arguments, '--data-dir', folder], env=environment,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def desktop(folder, *arguments):
    return start(folder, '--no-update-check', '--no-autostart-registration', *arguments)


def job_named(folder, name):
    return next((job for job in cli(folder, 'jobs')['jobs'] if job['name'] == name), None)


def stage_of(folder, name):
    job = job_named(folder, name)
    return job['stage'] if job else ''


def stop(process):
    if process and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            process.kill()


def main():
    ports = [free_port(), free_port()]
    discovery = random.randrange(40000, 49000)
    # Two connected computers with the same library.
    shared = dict(cluster_token=f'{random.getrandbits(128):032x}', invite_code='246810',
                  pairing_pending=False, discovery_port=discovery, share_enabled=True,
                  blender_path=blender, theme='dark', storage_mode='local',
                  idle_after_seconds=180)
    origin = configure(os.path.join(local, 'origin'), node_id=f'manual-a-{ports[0]}',
                       node_name='RENDER-01', http_port=ports[0], close_behavior='tray',
                       auto_start=True, silent_auto_start=True,
                       manual_peer_endpoint=f'127.0.0.1:{ports[1]}', **shared)
    worker = configure(os.path.join(local, 'worker'), node_id=f'manual-b-{ports[1]}',
                       node_name='RENDER-02', http_port=ports[1], **shared)
    running.append(start(worker, 'serve'))
    wait_for(lambda: answers(worker), 40, 'RENDER-02')
    process = desktop(origin, '--page', '1')
    running.append(process)
    window = window_of(process, MAIN)
    wait_for(lambda: answers(origin), 40, 'RENDER-01')
    for node in (origin, worker):
        cli(node, 'storage', 'nas', library)

    def connected():
        peers = cli(origin, 'status')['peers']
        return peers and peers[0]['library_ready'] and peers[0]['idle_ready']
    wait_for(connected, 60, 'the second computer')
    log('two computers are connected')

    # An older job, so that the table looks like in daily use.
    job = cli(origin, 'submit', os.path.join(projects, 'shot020.blend'), '--wait')['job']
    cli(origin, 'test', job['id'], '--test-frames', '1', '--wait')
    cli(origin, 'start', job['id'], '--wait')
    log('shot020 is complete')

    click(window, NAVIGATION['settings'])
    time.sleep(3)
    save(window, 'settings')
    click(window, NAVIGATION['server'])
    time.sleep(4)
    save(window, 'server')
    click(window, NAVIGATION['tasks'])
    time.sleep(2)
    save(window, 'tasks')

    # Add a project with the button, as a user does.
    dialog = click_until(lambda: (windows_of(process, '#32770') or [None])[0], window, ID_ADD,
                         'add project')
    # The address bar has the same classes; only the file name field has this number.
    field = wait_for(lambda: next((item for item in children(dialog)
                                   if class_name(item) == 'Edit' and
                                   user32.GetDlgCtrlID(item) == FILE_NAME), None),
                     20, 'the file name field')
    time.sleep(1)
    path = ctypes.create_unicode_buffer(os.path.join(projects, 'shot010.blend'))
    for _ in range(3):
        user32.SendMessageW(field, WM_SETTEXT, 0, ctypes.cast(path, w.LPVOID))
        time.sleep(0.5)
        click(dialog, 1, automation=True)
        time.sleep(3)
        if not windows_of(process, '#32770'):
            break
    else:
        details = [(user32.GetDlgCtrlID(item), class_name(item), title(item))
                   for item in children(dialog)]
        user32.PostMessageW(dialog, WM_CLOSE, 0, 0)
        raise SystemExit(f'FAILED: the file dialog stays open: {details}')
    log('the project file is selected')
    try:
        upload = window_of(process, UPLOAD, 120)
    except SystemExit:
        save(window, 'problem')
        raise
    wait_for(lambda: user32.IsWindowEnabled(user32.GetDlgItem(upload, UPLOAD_NEXT)), 180,
             'the computers to read the project')
    time.sleep(1.5)
    save(upload, 'sync')
    settings = click_until(lambda: (windows_of(process, CONFIG) or [None])[0], upload,
                           UPLOAD_NEXT, 'next')
    time.sleep(2)
    save(settings, 'config')
    click_until(lambda: not windows_of(process, CONFIG), settings, CONFIG_SUBMIT, 'start test')
    time.sleep(2)
    if process.poll() is not None:
        raise SystemExit(f'FAILED: RenderMesh ended with code {process.returncode & 0xFFFFFFFF:08x}')
    log('the button "start test" works')
    wait_for(lambda: stage_of(origin, 'shot010') == 'test_completed', 600, 'the test frames')
    log('the test frames are complete')
    time.sleep(2)

    # The menu opens where the row was clicked.
    items = user32.GetDlgItem(window, ID_JOBS)
    release = bring_to_front(window)
    try:
        click_first_row(items, 'right')
        menu = window_of(process, '#32768', 10)
        time.sleep(0.6)
        save(window, 'menu', overlay=menu)
    finally:
        user32.PostMessageW(window, WM_CANCELMODE, 0, 0)
        for menu in windows_of(process, '#32768'):
            user32.PostMessageW(menu, 0x0100, 0x1B, 0)
        release()
    wait_for(lambda: not windows_of(process, '#32768'), 10, 'the menu to close')

    click_first_row(items, 'left', double=True)
    detail = window_of(process, DETAIL)
    time.sleep(2)
    click_first_row(user32.GetDlgItem(detail, 300), 'left')
    time.sleep(4)
    save(detail, 'detail')
    user32.PostMessageW(detail, WM_CLOSE, 0, 0)

    job = job_named(origin, 'shot010')
    cli(origin, 'start', job['id'])
    wait_for(lambda: job_named(origin, 'shot010')['frames_completed'] >= 8, 600, 'some frames')
    time.sleep(1)
    save(window, 'rendering')
    cli(origin, 'wait', job['id'], '--timeout', '900')
    time.sleep(2)
    save(window, 'completed')
    job = job_named(origin, 'shot010')
    log(f'shot010: {job["stage"]}, {job["frames_completed"]} of {job["frames_total"]} frames')
    frames = cli(origin, 'job', job['id'])['job']['frames']
    log('rendered by: ' + ', '.join(sorted({frame['node'] for frame in frames})))
    log('output folder: ' + job['output_directory'])
    company()
    log('MANUAL_SCREENSHOTS_OK')


def new_computer(name, company_library):
    """A new installation: no settings yet, and the company file next to the program."""
    folder = configure(os.path.join(local, name, 'data'), storage_mode='', node_name='RENDER-03',
                       http_port=free_port(), discovery_port=random.randrange(30000, 39000),
                       blender_path=blender, theme='dark', close_behavior='exit',
                       invite_code='246810')
    # The program reads the file once, when it starts. No copy of the program:
    # Windows Firewall would ask for every new place.
    company_file = os.path.join(os.path.dirname(exe), 'RenderMesh.company.ini')
    try:
        if company_library:
            with open(company_file, 'w', encoding='utf-8') as handle:
                handle.write(f'shared_library = {company_library}\n')
        process = desktop(folder)
        running.append(process)
        window = window_of(process, MAIN)
        wait_for(lambda: user32.GetDlgItem(window, DIALOG), 60, 'the first message of ' + name)
    finally:
        if company_library:
            os.remove(company_file)
    time.sleep(1.5)
    return folder, process, window


def only_company():
    node = configure(os.path.join(local, 'admin'), storage_mode='local', http_port=free_port(),
                     discovery_port=random.randrange(30000, 39000), blender_path=blender)
    running.append(start(node, 'serve'))
    wait_for(lambda: answers(node), 40, 'the node that creates the library')
    cli(node, 'storage', 'nas', library)
    company()
    log('MANUAL_SCREENSHOTS_OK')


def company():
    # Without the file, a new computer asks.
    _, process, window = new_computer('question', None)
    save(window, 'setup')
    stop(process)
    # With the file, it connects without a question.
    folder, process, window = new_computer('connected', library)
    check_mode(folder, 'nas')
    save(window, 'company-connected')
    stop(process)
    # The library is not there: the reason, then the answer "local mode".
    away = library + '-later'
    folder, process, window = new_computer('problem', away)
    check_mode(folder, 'local')
    save(window, 'company-problem')
    click(user32.GetDlgItem(window, DIALOG), 601)
    wait_for(lambda: not user32.GetDlgItem(window, DIALOG), 20, 'the question to close')
    # The settings page connects later.
    shutil.copytree(library, away, ignore=shutil.ignore_patterns('jobs', 'outputs', 'preflight'))
    click(window, NAVIGATION['settings'])
    time.sleep(1.5)
    # Somebody who uses this computer can close the menu or point at another item.
    for attempt in range(1, 5):
        release = bring_to_front(window)
        try:
            click(window, 728)
            menu = window_of(process, '#32768', 10)
            time.sleep(0.6)
            if attempt == 1:
                save(window, 'storage-menu', overlay=menu)
            user32.SendMessageW(menu, 0x01E5, 0, None)  # MN_SELECTITEM: the first one
            user32.PostMessageW(menu, 0x0100, 0x0D, 0)
            time.sleep(1)
        finally:
            release()
        deadline = time.time() + 20
        while time.time() < deadline and not user32.GetDlgItem(window, DIALOG) and \
                not windows_of(process, '#32770') and \
                cli(folder, 'storage')['storage_mode'] != 'nas':
            time.sleep(0.5)
        others = windows_of(process, '#32770')
        if not others and cli(folder, 'storage')['storage_mode'] == 'nas':
            break
        log(f'attempt {attempt}: the menu item was not used; other window: {bool(others)}; '
            f'in front: {class_name(user32.GetForegroundWindow() or 0)}')
        for other in others:
            user32.PostMessageW(other, WM_CLOSE, 0, 0)
        time.sleep(1)
    wait_for(lambda: user32.GetDlgItem(window, DIALOG), 30, 'the result of the menu')
    check_mode(folder, 'nas')
    log('the menu connected the company library')
    stop(process)


def check_mode(folder, expected):
    mode = cli(folder, 'storage')['storage_mode']
    if mode != expected:
        raise SystemExit(f'FAILED: storage mode {mode}, expected {expected}')


if __name__ == '__main__':
    exe, blender, nas_root, local_root, shots = (os.path.abspath(value) for value in sys.argv[1:6])
    name = 'manual-' + time.strftime('%H%M%S') + f'-{random.randrange(1000):03d}'
    nas, local = os.path.join(nas_root, name), os.path.join(local_root, name)
    library, projects = os.path.join(nas, 'RenderMesh共享库'), os.path.join(nas, 'Projects')
    temporary = os.path.join(local, 'temp')
    for folder in (library, projects, temporary, shots):
        os.makedirs(folder, exist_ok=True)
    try:
        user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    except AttributeError:
        user32.SetProcessDPIAware()
    running = []
    try:
        if '--company' in sys.argv:
            only_company()
            sys.exit()
        script = os.path.join(local, 'demo.py')
        with open(script, 'w', encoding='utf-8') as handle:
            handle.write(DEMO)
        result = subprocess.run([blender, '--background', '--factory-startup',
                                 '--python-exit-code', '9', '--python', script, '--',
                                 os.path.join(projects, 'shot010.blend')],
                                capture_output=True, timeout=300)
        if b'DEMO_OK' not in result.stdout:
            raise SystemExit('FAILED: demo project\n' +
                             result.stdout.decode('utf-8', 'replace')[-3000:] +
                             result.stderr.decode('utf-8', 'replace')[-2000:])
        log('demo projects ready')
        main()
    finally:
        for process in running:
            stop(process)
        time.sleep(2)
        # Both folders were created by this run.
        for folder in (nas, local):
            shutil.rmtree(folder, ignore_errors=True)
        log('removed: ' + ', '.join(folder for folder in (nas, local)
                                    if not os.path.exists(folder)))
