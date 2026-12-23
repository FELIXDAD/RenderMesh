"""Builds the Blender projects of test-mac-farm.py. Run inside Blender:

  Blender --background --factory-startup --python make_mac_fixtures.py -- <folder>

Creates:
  windows/shot.blend   Cycles GPU project with the paths of a Windows user: a
                       drive-letter output, a File Output node on another drive,
                       backslashes in relative paths, and a texture whose file
                       name is stored decomposed (as some macOS programs do)
  mac/shot.blend       Eevee project with an ordinary relative output folder
  slow/shot.blend      Cycles GPU project with frames of a few seconds
"""
import math
import os
import sys
import unicodedata

import bpy

root = os.path.abspath(sys.argv[sys.argv.index('--') + 1:][0])


def write_png(path, color):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    image = bpy.data.images.new('texture', width=8, height=8)
    image.pixels = list(color) * 64
    image.filepath_raw = path
    image.file_format = 'PNG'
    image.save()
    bpy.data.images.remove(image)


def build_scene(engine, last_frame):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = engine
    scene.render.resolution_x = scene.render.resolution_y = 96
    scene.render.image_settings.file_format = 'PNG'
    scene.frame_start, scene.frame_end = 1, last_frame
    camera = bpy.data.objects.new('Camera', bpy.data.cameras.new('Camera'))
    camera.location = (0, -5, 0)
    camera.rotation_euler = (math.pi / 2, 0, 0)
    scene.collection.objects.link(camera)
    scene.camera = camera
    light = bpy.data.objects.new('Sun', bpy.data.lights.new('Sun', 'SUN'))
    light.data.energy = 4
    light.rotation_euler = (0.6, 0.3, 0)
    scene.collection.objects.link(light)
    bpy.ops.mesh.primitive_cube_add(size=2)
    cube = bpy.context.object
    cube.rotation_euler = (0, 0, 0)
    cube.keyframe_insert('rotation_euler', frame=1)
    cube.rotation_euler = (0, 0, math.pi / 2)
    cube.keyframe_insert('rotation_euler', frame=last_frame + 1)
    material = bpy.data.materials.new('Surface')
    material.use_nodes = True
    cube.data.materials.append(material)
    return scene, material


def save(path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=path, compress=False)


def add_file_output(scene, directory):
    if hasattr(scene, 'compositing_node_group'):
        tree = bpy.data.node_groups.new('Compositing', 'CompositorNodeTree')
        scene.compositing_node_group = tree
        tree.interface.new_socket('Image', in_out='OUTPUT', socket_type='NodeSocketColor')
        group_output = tree.nodes.new('NodeGroupOutput')
    else:
        scene.use_nodes = True
        tree = scene.node_tree
        tree.nodes.clear()
        group_output = tree.nodes.new('CompositorNodeComposite')
    layers = tree.nodes.new('CompositorNodeRLayers')
    tree.links.new(layers.outputs['Image'], group_output.inputs[0])
    node = tree.nodes.new('CompositorNodeOutputFile')
    node.name = 'Passes'
    if hasattr(node, 'directory'):
        node.directory = directory
        node.file_name = 'pass_'
        node.format.media_type = 'IMAGE'
        node.format.file_format = 'PNG'
        node.file_output_items.new('RGBA', 'Beauty')
    else:
        node.base_path = directory
        node.format.file_format = 'PNG'
    tree.links.new(layers.outputs['Image'], node.inputs[0])


# 1. Project from a Windows computer.
scene, material = build_scene('CYCLES', 6)
scene.cycles.device = 'GPU'
scene.cycles.samples = 8
folder = os.path.join(root, 'windows')
save(os.path.join(folder, 'shot.blend'))
texture = unicodedata.normalize('NFD', 'caf\u00e9 \u8d34\u56fe.png')
write_png(os.path.join(folder, 'tex', texture), (0.9, 0.1, 0.1, 1))
write_png(os.path.join(folder, 'other', 'decal.png'), (0.1, 0.1, 0.9, 1))
nodes = material.node_tree.nodes
shader = next(node for node in nodes if node.type == 'BSDF_PRINCIPLED')
image_node = nodes.new('ShaderNodeTexImage')
image_node.image = bpy.data.images.load(os.path.join(folder, 'tex', texture))
image_node.image.name = 'in-tex'
image_node.image.filepath = '//tex\\' + texture
material.node_tree.links.new(image_node.outputs['Color'], shader.inputs['Base Color'])
decal = nodes.new('ShaderNodeTexImage')
decal.image = bpy.data.images.load(os.path.join(folder, 'other', 'decal.png'))
decal.image.name = 'outside'
decal.image.filepath = '//other\\decal.png'
material.node_tree.links.new(decal.outputs['Color'], shader.inputs['Emission Color'])
add_file_output(scene, 'D:\\Comp\\shot')
scene.render.filepath = 'C:\\renders\\shot\\beauty_'
save(os.path.join(folder, 'shot.blend'))

# 2. Project from this Mac.
scene, material = build_scene('BLENDER_EEVEE', 4)
scene.render.filepath = '//render/frame_'
save(os.path.join(root, 'mac', 'shot.blend'))

# 3. Longer frames for tests that interrupt a computer.
scene, material = build_scene('CYCLES', 8)
scene.cycles.device = 'GPU'
scene.cycles.samples = 1024
scene.cycles.use_adaptive_sampling = False
scene.render.resolution_x = scene.render.resolution_y = 320
scene.render.filepath = '//render/frame_'
save(os.path.join(root, 'slow', 'shot.blend'))
print('FIXTURES_OK')
