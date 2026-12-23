"""Builds a small project for test-nas-library.py. Run inside Blender:

  blender --background --factory-startup --python make_nas_fixtures.py -- <nas folder> <local folder>

The project uses one image of every kind of location:
  red     //tex/red.png                 next to the project, relative
  green   <drive>:\\...\\shared\\green.png on the NAS, absolute with a drive letter
  blue    <local>\\blue.png              only on this computer
  yellow  inside the linked file shared/char.blend, relative to that file
Each image fills one quarter of the picture, so a missing file is visible.

It also builds <local folder>/project/shot.blend, a project that is only on this
computer: a relative image (blue, left half) and an image sequence whose red
value is 20 times the frame number (right half). <nas folder>/batch contains two
projects without external files.
"""
import os
import sys

import bpy

nas, local = sys.argv[sys.argv.index('--') + 1:]
shot, shared = os.path.join(nas, 'shot'), os.path.join(nas, 'shared')


def write_png(path, color):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    image = bpy.data.images.new(os.path.basename(path), width=8, height=8)
    image.pixels = list(color) * 64
    image.filepath_raw = path
    image.file_format = 'PNG'
    image.save()
    bpy.data.images.remove(image)


def new_scene(frames):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = 'CYCLES'
    scene.cycles.device = 'CPU'
    scene.cycles.samples = 1
    scene.cycles.use_denoising = False
    scene.render.resolution_x = scene.render.resolution_y = 64
    scene.render.image_settings.file_format = 'PNG'
    scene.render.image_settings.color_mode = 'RGB'
    scene.render.image_settings.color_depth = '8'
    scene.render.filepath = '//render/shot_####'
    scene.view_settings.view_transform = 'Standard'
    scene.frame_start, scene.frame_end = 1, frames
    camera = bpy.data.objects.new('Camera', bpy.data.cameras.new('Camera'))
    camera.data.type = 'ORTHO'
    camera.data.ortho_scale = 2
    camera.location = (0, 0, 5)
    scene.collection.objects.link(camera)
    scene.camera = camera
    return scene


def card(name, path, x, y):
    material = bpy.data.materials.new(name)
    material.use_nodes = True
    nodes, links = material.node_tree.nodes, material.node_tree.links
    nodes.clear()
    texture = nodes.new('ShaderNodeTexImage')
    texture.image = bpy.data.images.load(path)
    texture.interpolation = 'Closest'
    emission = nodes.new('ShaderNodeEmission')
    output = nodes.new('ShaderNodeOutputMaterial')
    links.new(texture.outputs['Color'], emission.inputs['Color'])
    links.new(emission.outputs['Emission'], output.inputs['Surface'])
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([(x, y, 0), (x + 1, y, 0), (x + 1, y + 1, 0), (x, y + 1, 0)],
                     [], [(0, 1, 2, 3)])
    mesh.materials.append(material)
    item = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(item)
    return texture.image


# The linked file with its own relative image.
bpy.ops.wm.read_factory_settings(use_empty=True)
write_png(os.path.join(shared, 'textures', 'yellow.png'), (1, 1, 0, 1))
character = os.path.join(shared, 'char.blend')
image = card('Character', os.path.join(shared, 'textures', 'yellow.png'), 0, -1)
bpy.ops.wm.save_as_mainfile(filepath=character)
image.filepath = '//textures/yellow.png'
bpy.ops.wm.save_as_mainfile(filepath=character)

scene = new_scene(12)
os.makedirs(shot, exist_ok=True)
project = os.path.join(shot, 'shot.blend')
bpy.ops.wm.save_as_mainfile(filepath=project)

write_png(os.path.join(shot, 'tex', 'red.png'), (1, 0, 0, 1))
write_png(os.path.join(shared, 'green.png'), (0, 1, 0, 1))
write_png(os.path.join(local, 'blue.png'), (0, 0, 1, 1))
card('Red', os.path.join(shot, 'tex', 'red.png'), -1, 0).filepath = '//tex/red.png'
card('Green', os.path.join(shared, 'green.png'), 0, 0)
card('Blue', os.path.join(local, 'blue.png'), -1, -1)
with bpy.data.libraries.load(character, link=True, relative=True) as (source, target):
    target.objects = source.objects
for item in target.objects:
    scene.collection.objects.link(item)

try:
    tree = bpy.data.node_groups.new('Compositing', 'CompositorNodeTree')
    scene.compositing_node_group = tree
    layers = tree.nodes.new('CompositorNodeRLayers')
    layers.scene = scene
    writer = tree.nodes.new('CompositorNodeOutputFile')
    writer.directory = '//render/aov'
    writer.file_name = 'pass_####'
    writer.file_output_items.new('RGBA', 'Image')
    tree.links.new(layers.outputs['Image'], writer.inputs[0])
    tree.interface.new_socket('Image', in_out='OUTPUT', socket_type='NodeSocketColor')
    result = tree.nodes.new('NodeGroupOutput')
    tree.links.new(layers.outputs['Image'], result.inputs[0])
    print('NAS_FIXTURE_COMPOSITOR yes')
except Exception as error:
    scene.compositing_node_group = None
    print(f'NAS_FIXTURE_COMPOSITOR no: {error!r}')
bpy.ops.wm.save_as_mainfile(filepath=project)

# The version an artist saves later: everything is gone, the picture is black.
for item in [value for value in scene.objects if value.type == 'MESH']:
    bpy.data.objects.remove(item, do_unlink=True)
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(shot, 'later.blend'), copy=True)

# A project on a disk of this computer.
new_scene(12)
own = os.path.join(local, 'project')
write_png(os.path.join(own, 'blue.png'), (0, 0, 1, 1))
for number in range(1, 13):
    write_png(os.path.join(own, 'sequence', f'level_{number:04d}.png'),
              (number * 20 / 255, 0, 0, 1))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(own, 'shot.blend'))
for name, path, x in (('Left', 'blue.png', -1), ('Right', 'sequence/level_0001.png', 0)):
    image = card(name, os.path.join(own, *path.split('/')), x, -1)
    image.filepath = '//' + path
    bpy.data.objects[name].scale = (1, 2, 1)
    bpy.data.objects[name].location = (0, 1, 0)
image.source = 'SEQUENCE'
for node in bpy.data.materials['Right'].node_tree.nodes:
    if node.type == 'TEX_IMAGE':
        node.image_user.frame_duration = 12
        node.image_user.frame_start = 1
        node.image_user.use_auto_refresh = True
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(own, 'shot.blend'))

new_scene(2)
for name in ('a.blend', 'b.blend'):
    os.makedirs(os.path.join(nas, 'batch'), exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(nas, 'batch', name), copy=True)
print('NAS_FIXTURES_OK')
