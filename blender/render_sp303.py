#!/usr/bin/env python3
"""
Headless Blender 4.0.2 Cycles script that constructs a 1:1 3D BOSS SP-303 Dr. Sample
and renders:
  - assets/sp303_base.png  (unlit chassis, knobs omitted for dynamic compositing)
  - assets/sp303_lit.png   (all LEDs/pads physically lit in Cycles for exact per-pad glow)
  - assets/knob_strip.png  (65-frame 3D fluted BOSS knob sprite strip, transparent RGBA)
  - assets/sp303_match_preview.png (composited reference-state preview for visual QC)
"""
import os
import sys
import math
import bpy
import bmesh
from mathutils import Vector

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, SCRIPT_DIR)
from sp303_spec import CANVAS_W, CANVAS_H, KNOBS, PEAK_LED, DISPLAY_RECT, CONTROLS

TEX_DIR = os.path.join(SCRIPT_DIR, "textures")
ASSETS_DIR = os.path.join(SCRIPT_DIR, "..", "assets")
os.makedirs(ASSETS_DIR, exist_ok=True)

WORLD_W = 1.70
WORLD_H = WORLD_W * (CANVAS_H / CANVAS_W)

def nx_to_x(nx): return (nx - 0.5) * WORLD_W
def ny_to_y(ny): return (0.5 - ny) * WORLD_H

def clear_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)

def configure_cycles(samples=24, res_x=CANVAS_W, res_y=CANVAS_H, transparent=False):
    scene = bpy.context.scene
    scene.render.engine = 'CYCLES'
    scene.cycles.device = 'CPU'
    scene.cycles.samples = samples
    scene.cycles.use_adaptive_sampling = True
    scene.cycles.adaptive_threshold = 0.03
    scene.cycles.max_bounces = 4
    scene.cycles.diffuse_bounces = 2
    scene.cycles.glossy_bounces = 2
    scene.cycles.transmission_bounces = 2
    scene.cycles.use_denoising = False
    scene.render.resolution_x = res_x
    scene.render.resolution_y = res_y
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = transparent
    scene.render.image_settings.file_format = 'PNG'
    scene.render.image_settings.color_mode = 'RGBA' if transparent else 'RGB'
    scene.view_settings.view_transform = 'Standard'
    scene.view_settings.look = 'None'
    scene.view_settings.exposure = -0.15

def setup_camera(ortho_scale=WORLD_W, loc=(0.0, 0.0, 3.0)):
    cam_data = bpy.data.cameras.new("OrthoCam")
    cam_data.type = 'ORTHO'
    cam_data.sensor_fit = 'HORIZONTAL'  # CRITICAL: ortho_scale always matches width!
    cam_data.ortho_scale = ortho_scale
    cam_data.clip_start = 0.1
    cam_data.clip_end = 20.0
    cam_obj = bpy.data.objects.new("OrthoCam", cam_data)
    bpy.context.collection.objects.link(cam_obj)
    cam_obj.location = loc
    cam_obj.rotation_euler = (0.0, 0.0, 0.0)
    bpy.context.scene.camera = cam_obj
    return cam_obj

def setup_lighting(is_knob=False):
    world = bpy.data.worlds.new("StudioWorld")
    bpy.context.scene.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    bg.inputs["Color"].default_value = (0.94, 0.93, 0.90, 1.0)
    bg.inputs["Strength"].default_value = 0.34 if not is_knob else 0.06

    def add_area(name, loc, rot_deg, size_x, size_y, energy, color=(1.0, 1.0, 1.0)):
        ld = bpy.data.lights.new(name, type='AREA')
        ld.shape = 'RECTANGLE'
        ld.size = size_x
        ld.size_y = size_y
        ld.energy = energy
        ld.color = color
        lo = bpy.data.objects.new(name, ld)
        bpy.context.collection.objects.link(lo)
        lo.location = loc
        lo.rotation_euler = tuple(math.radians(a) for a in rot_deg)
        return lo

    # Even natural overhead daylight/studio lighting matching Screenshot_(394).png (no blown-out center glare!)
    if not is_knob:
        add_area("KeyTop",      (0.05,  2.10, 3.10), (-34.0,  2.0, 0.0), 3.6, 2.2, 115.0, (1.0, 0.99, 0.97))
        add_area("FillLeft",    (-2.10, 0.25, 2.50), ( -6.0, -38.0, 0.0), 2.4, 3.2,  58.0, (0.97, 0.97, 0.96))
        add_area("FillRight",   (2.10,  0.25, 2.50), ( -6.0,  38.0, 0.0), 2.4, 3.2,  52.0, (1.0, 0.99, 0.96))
        add_area("BottomSoft",  (0.0,  -2.20, 2.30), ( 40.0,  0.0, 0.0), 3.2, 1.6,  24.0, (0.96, 0.95, 0.92))
    else:
        add_area("KeyTop",      (0.15,  1.05, 1.35), (-38.0,  8.0, 0.0), 0.75, 0.65, 22.0, (1.0, 0.99, 0.96))
        add_area("RimLeft",     (-1.05, 0.40, 0.85), (-18.0, -52.0, 0.0), 0.55, 0.90, 12.0, (0.98, 0.98, 1.0))
        add_area("RimRight",    (1.05, -0.25, 0.85), ( 12.0,  52.0, 0.0), 0.55, 0.90, 10.0, (1.0, 0.98, 0.95))

def load_image(path, colorspace='sRGB'):
    img = bpy.data.images.load(path, check_existing=True)
    img.colorspace_settings.name = colorspace
    return img

def create_rounded_box(name, x0, y0, x1, y1, z_bot, z_top, bevel_w=0.008, segments=4, uv_full_canvas=False):
    wx0, wx1 = nx_to_x(x0), nx_to_x(x1)
    wy1, wy0 = ny_to_y(y0), ny_to_y(y1)
    cx, cy, cz = (wx0 + wx1) * 0.5, (wy0 + wy1) * 0.5, (z_bot + z_top) * 0.5
    sx, sy, sz = (wx1 - wx0), (wy1 - wy0), (z_top - z_bot)

    mesh = bpy.data.meshes.new(name)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)

    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=(sx, sy, sz), verts=bm.verts)
    bmesh.ops.translate(bm, vec=(cx, cy, cz), verts=bm.verts)
    if bevel_w > 0.0:
        bmesh.ops.bevel(bm, geom=bm.edges[:], offset=bevel_w, segments=segments, affect='EDGES', clamp_overlap=True)

    uv_layer = bm.loops.layers.uv.new("UVMap")
    for face in bm.faces:
        for loop in face.loops:
            v = loop.vert.co
            if uv_full_canvas:
                u = (v.x / WORLD_W) + 0.5
                w_v = (v.y / WORLD_H) + 0.5
            else:
                u = (v.x - wx0) / max(1e-6, (wx1 - wx0))
                w_v = (v.y - wy0) / max(1e-6, (wy1 - wy0))
            loop[uv_layer].uv = (u, w_v)

    bm.to_mesh(mesh)
    bm.free()
    for p in mesh.polygons:
        p.use_smooth = True
    return obj

def build_chassis_and_faceplate():
    bg_plane = create_rounded_box("Backdrop", -0.1, -0.1, 1.1, 1.1, -0.45, -0.40, bevel_w=0.0, segments=1)
    mat_bg = bpy.data.materials.new("Mat_Backdrop")
    mat_bg.use_nodes = True
    bbg = mat_bg.node_tree.nodes["Principled BSDF"]
    bbg.inputs["Base Color"].default_value = (0.04, 0.04, 0.045, 1.0)
    bbg.inputs["Roughness"].default_value = 0.95
    bg_plane.data.materials.append(mat_bg)

    # 1. Outer Deep Pebbled Charcoal-Black Molded ABS Chassis (matching Screenshot_(394).png)
    chassis = create_rounded_box("SP303_Chassis", 0.008, 0.010, 0.992, 0.960, -0.35, 0.0, bevel_w=0.018, segments=5, uv_full_canvas=True)
    mat_c = bpy.data.materials.new("Mat_Chassis_ABS")
    mat_c.use_nodes = True
    nt = mat_c.node_tree
    bsdf = nt.nodes["Principled BSDF"]
    bsdf.inputs["Roughness"].default_value = 0.62
    bsdf.inputs["Specular IOR Level"].default_value = 0.34

    tex_c = nt.nodes.new("ShaderNodeTexImage")
    tex_c.image = load_image(os.path.join(TEX_DIR, "bezel_albedo.png"), 'sRGB')
    nt.links.new(tex_c.outputs["Color"], bsdf.inputs["Base Color"])

    tex_b = nt.nodes.new("ShaderNodeTexImage")
    tex_b.image = load_image(os.path.join(TEX_DIR, "bezel_bump.png"), 'Non-Color')
    bump = nt.nodes.new("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.28
    bump.inputs["Distance"].default_value = 0.003
    nt.links.new(tex_b.outputs["Color"], bump.inputs["Height"])
    nt.links.new(bump.outputs["Normal"], bsdf.inputs["Normal"])
    chassis.data.materials.append(mat_c)

    # 2. Recessed dark channel rim around the aluminum faceplate
    rim = create_rounded_box("Faceplate_Rim", 0.057, 0.040, 0.936, 0.900, -0.010, 0.004, bevel_w=0.004, segments=2)
    mat_dark = bpy.data.materials.new("Mat_DarkRecess")
    mat_dark.use_nodes = True
    mat_dark.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.008, 0.008, 0.009, 1.0)
    mat_dark.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.72
    rim.data.materials.append(mat_dark)

    # 3. Warm Brushed Aluminum Faceplate + Satin Black Polycarbonate Upper Overlay
    plate = create_rounded_box("Faceplate_Metal", 0.062, 0.044, 0.931, 0.896, 0.0, 0.010, bevel_w=0.005, segments=3, uv_full_canvas=True)
    mat_p = bpy.data.materials.new("Mat_Faceplate")
    mat_p.use_nodes = True
    nt = mat_p.node_tree
    bsdf = nt.nodes["Principled BSDF"]
    bsdf.inputs["Specular IOR Level"].default_value = 0.50
    bsdf.inputs["Coat Weight"].default_value = 0.22
    bsdf.inputs["Coat Roughness"].default_value = 0.28

    t_alb = nt.nodes.new("ShaderNodeTexImage")
    t_alb.image = load_image(os.path.join(TEX_DIR, "faceplate_albedo.png"), 'sRGB')
    t_rgh = nt.nodes.new("ShaderNodeTexImage")
    t_rgh.image = load_image(os.path.join(TEX_DIR, "faceplate_roughness.png"), 'Non-Color')
    t_met = nt.nodes.new("ShaderNodeTexImage")
    t_met.image = load_image(os.path.join(TEX_DIR, "faceplate_metallic.png"), 'Non-Color')

    nt.links.new(t_alb.outputs["Color"], bsdf.inputs["Base Color"])
    nt.links.new(t_rgh.outputs["Color"], bsdf.inputs["Roughness"])
    nt.links.new(t_met.outputs["Color"], bsdf.inputs["Metallic"])
    plate.data.materials.append(mat_p)

    # Soft upper-left plastic sheen card so the black polycarbonate upper panel catches a gentle satin sheen
    ld_pl = bpy.data.lights.new("PlasticSheen", type='AREA')
    ld_pl.shape = 'RECTANGLE'
    ld_pl.size = 1.25
    ld_pl.size_y = 0.45
    ld_pl.energy = 11.0
    ld_pl.color = (0.98, 0.98, 0.96)
    lo_pl = bpy.data.objects.new("PlasticSheen", ld_pl)
    bpy.context.collection.objects.link(lo_pl)
    lo_pl.location = (-0.20, 0.92, 1.95)
    lo_pl.rotation_euler = (math.radians(-18.0), math.radians(-8.0), math.radians(-10.0))

    # 4. Top RCA LINE IN / OUT Connectors peeking out from top rear edge
    mat_chrome = bpy.data.materials.new("Mat_Chrome")
    mat_chrome.use_nodes = True
    bsdf_ch = mat_chrome.node_tree.nodes["Principled BSDF"]
    bsdf_ch.inputs["Base Color"].default_value = (0.76, 0.77, 0.78, 1.0)
    bsdf_ch.inputs["Metallic"].default_value = 0.92
    bsdf_ch.inputs["Roughness"].default_value = 0.24

    for rca_x in (0.135, 0.220):
        bpy.ops.mesh.primitive_cylinder_add(vertices=28, radius=0.036, depth=0.055,
                                            location=(nx_to_x(rca_x), ny_to_y(0.006), -0.05),
                                            rotation=(math.radians(90), 0, 0))
        o = bpy.context.active_object
        o.data.materials.append(mat_chrome)

    # 5. Bottom SmartMedia slot dust flap + MIC LEVEL ridged wheel
    flap = create_rounded_box("SmartMedia_Flap", 0.232, 0.954, 0.600, 0.974, -0.18, -0.02, bevel_w=0.005, segments=2)
    flap.data.materials.append(mat_dark)
    wheel = create_rounded_box("MicLevel_Wheel", 0.714, 0.954, 0.742, 0.974, -0.16, -0.02, bevel_w=0.004, segments=2)
    wheel.data.materials.append(mat_dark)

    # 6. Recessed 7-Segment Display Window (deep anti-glare smoked dark acrylic — minimal reflection!)
    d = DISPLAY_RECT
    disp_bezel = create_rounded_box("Display_Bezel", d["x0"]-0.004, d["y0"]-0.003, d["x1"]+0.004, d["y1"]+0.003, 0.006, 0.013, bevel_w=0.002, segments=2)
    disp_bezel.data.materials.append(mat_dark)

    disp_glass = create_rounded_box("Display_Acrylic", d["x0"], d["y0"], d["x1"], d["y1"], 0.008, 0.0132, bevel_w=0.001, segments=1)
    mat_disp = bpy.data.materials.new("Mat_DisplayAcrylic")
    mat_disp.use_nodes = True
    bd = mat_disp.node_tree.nodes["Principled BSDF"]
    bd.inputs["Base Color"].default_value = (0.006, 0.005, 0.0045, 1.0)
    bd.inputs["Roughness"].default_value = 0.56
    bd.inputs["Specular IOR Level"].default_value = 0.015
    bd.inputs["Coat Weight"].default_value = 0.0
    disp_glass.data.materials.append(mat_disp)

    return mat_dark

def build_buttons_and_peak(mat_dark):
    emission_nodes = []

    for ctrl in CONTROLS:
        x0 = ctrl["cx"] - ctrl["w"] * 0.5
        x1 = ctrl["cx"] + ctrl["w"] * 0.5
        y0 = ctrl["cy"] - ctrl["h"] * 0.5
        y1 = ctrl["cy"] + ctrl["h"] * 0.5
        is_pad = ctrl["kind"] in ("pad", "hold", "ext")

        pad_gap_x = 0.0044 if is_pad else 0.0034
        pad_gap_y = 0.0032 if is_pad else 0.0024
        well = create_rounded_box(f"Well_{ctrl['id']}", x0 - pad_gap_x, y0 - pad_gap_y, x1 + pad_gap_x, y1 + pad_gap_y,
                                  0.007, 0.014, bevel_w=0.002, segments=2)
        well.data.materials.append(mat_dark)

        z_top = 0.038 if is_pad else 0.026
        bev = 0.0078 if is_pad else 0.0046
        cap = create_rounded_box(f"Cap_{ctrl['id']}", x0, y0, x1, y1, 0.011, z_top, bevel_w=bev, segments=4)

        mat = bpy.data.materials.new(f"Mat_{ctrl['id']}")
        mat.use_nodes = True
        nt = mat.node_tree
        bsdf = nt.nodes["Principled BSDF"]
        # Matte vintage tactile silicone rubber matching Screenshot_(394).png
        bsdf.inputs["Roughness"].default_value = 0.62 if is_pad else 0.58
        bsdf.inputs["Specular IOR Level"].default_value = 0.28

        t_cap = nt.nodes.new("ShaderNodeTexImage")
        t_cap.image = load_image(os.path.join(TEX_DIR, "caps", f"{ctrl['id']}.png"), 'sRGB')
        t_cap.extension = 'EXTEND'

        t_mask = nt.nodes.new("ShaderNodeTexImage")
        t_mask.image = load_image(os.path.join(TEX_DIR, "caps", f"{ctrl['id']}_mask.png"), 'Non-Color')
        t_mask.extension = 'EXTEND'

        # Preserve exact warm vintage olive-tan rubber tone (no cool blue tint!)
        unlit_mul = nt.nodes.new("ShaderNodeMix")
        unlit_mul.data_type = 'RGBA'
        unlit_mul.blend_type = 'MULTIPLY'
        unlit_mul.inputs["Factor"].default_value = 1.0
        nt.links.new(t_cap.outputs["Color"], unlit_mul.inputs["A"])
        unlit_mul.inputs["B"].default_value = (0.94, 0.90, 0.80, 1.0)

        # Radial warm red-amber LED backlight inside vintage olive-tan silicone
        tex_coord = nt.nodes.new("ShaderNodeTexCoord")
        mapping = nt.nodes.new("ShaderNodeMapping")
        mapping.inputs["Location"].default_value = (-1.0, -1.0, 0.0)
        mapping.inputs["Scale"].default_value = (2.0, 2.0, 1.0)
        nt.links.new(tex_coord.outputs["UV"], mapping.inputs["Vector"])

        grad = nt.nodes.new("ShaderNodeTexGradient")
        grad.gradient_type = 'SPHERICAL'
        nt.links.new(mapping.outputs["Vector"], grad.inputs["Vector"])

        ramp = nt.nodes.new("ShaderNodeValToRGB")
        ramp.color_ramp.elements[0].position = 0.0
        ramp.color_ramp.elements[1].position = 0.90
        if is_pad:
            # Authentic SP-303 glowing warm amber-orange/red LED through vintage olive-tan pad!
            ramp.color_ramp.elements[0].color = (0.58, 0.34, 0.16, 1.0)
            ramp.color_ramp.elements[1].color = (1.00, 0.34, 0.14, 1.0)
        else:
            # Authentic SP-303 glowing crimson-orange LED through vintage olive-tan button!
            ramp.color_ramp.elements[0].color = (0.72, 0.22, 0.14, 1.0)
            ramp.color_ramp.elements[1].color = (1.00, 0.28, 0.16, 1.0)
        nt.links.new(grad.outputs["Fac"], ramp.inputs["Fac"])

        inv = nt.nodes.new("ShaderNodeInvert")
        nt.links.new(t_mask.outputs["Color"], inv.inputs["Color"])

        lit_mix = nt.nodes.new("ShaderNodeMix")
        lit_mix.data_type = 'RGBA'
        lit_mix.inputs["Factor"].default_value = 0.0
        nt.links.new(unlit_mul.outputs["Result"], lit_mix.inputs["A"])

        ink_mix = nt.nodes.new("ShaderNodeMix")
        ink_mix.data_type = 'RGBA'
        nt.links.new(t_mask.outputs["Color"], ink_mix.inputs["Factor"])
        nt.links.new(ramp.outputs["Color"], ink_mix.inputs["A"])
        ink_mix.inputs["B"].default_value = (0.020, 0.018, 0.018, 1.0)
        nt.links.new(ink_mix.outputs["Result"], lit_mix.inputs["B"])
        nt.links.new(lit_mix.outputs["Result"], bsdf.inputs["Base Color"])

        em_mul = nt.nodes.new("ShaderNodeMix")
        em_mul.data_type = 'RGBA'
        em_mul.blend_type = 'MULTIPLY'
        em_mul.inputs["Factor"].default_value = 1.0
        nt.links.new(ramp.outputs["Color"], em_mul.inputs["A"])
        nt.links.new(inv.outputs["Color"], em_mul.inputs["B"])
        nt.links.new(em_mul.outputs["Result"], bsdf.inputs["Emission Color"])
        bsdf.inputs["Emission Strength"].default_value = 0.0

        cap.data.materials.append(mat)
        emission_nodes.append((ctrl["id"], is_pad, lit_mix, bsdf))

    # PEAK Red LED
    px_w, py_w = nx_to_x(PEAK_LED["cx"]), ny_to_y(PEAK_LED["cy"])
    pr = PEAK_LED["r"] * WORLD_W
    bpy.ops.mesh.primitive_uv_sphere_add(segments=24, ring_count=12, radius=pr, location=(px_w, py_w, 0.011))
    peak = bpy.context.active_object
    peak.name = "PEAK_LED"
    peak.scale = (1.0, 1.0, 0.55)
    mat_pk = bpy.data.materials.new("Mat_PeakLED")
    mat_pk.use_nodes = True
    bpk = mat_pk.node_tree.nodes["Principled BSDF"]
    bpk.inputs["Base Color"].default_value = (0.16, 0.018, 0.015, 1.0)
    bpk.inputs["Roughness"].default_value = 0.16
    bpk.inputs["Emission Color"].default_value = (1.0, 0.08, 0.04, 1.0)
    bpk.inputs["Emission Strength"].default_value = 0.0
    peak.data.materials.append(mat_pk)

    return emission_nodes, bpk

def build_3d_boss_knob(name="BOSS_Knob"):
    """Sculpts an authentic glossy jet-black 3D fluted BOSS SP-303 rotary knob with aged olive-gold cap matching Screenshot_(394).png."""
    root = bpy.data.objects.new(name, None)
    bpy.context.collection.objects.link(root)

    mat_body = bpy.data.materials.new(f"Mat_{name}_Body")
    mat_body.use_nodes = True
    bb = mat_body.node_tree.nodes["Principled BSDF"]
    bb.inputs["Base Color"].default_value = (0.002, 0.002, 0.0025, 1.0)  # Deep jet-black ABS
    bb.inputs["Roughness"].default_value = 0.20
    bb.inputs["Specular IOR Level"].default_value = 0.45
    bb.inputs["Coat Weight"].default_value = 0.45
    bb.inputs["Coat Roughness"].default_value = 0.14

    mat_skirt = bpy.data.materials.new(f"Mat_{name}_Skirt")
    mat_skirt.use_nodes = True
    bs = mat_skirt.node_tree.nodes["Principled BSDF"]
    bs.inputs["Base Color"].default_value = (0.0015, 0.0015, 0.002, 1.0)
    bs.inputs["Roughness"].default_value = 0.30
    bs.inputs["Coat Weight"].default_value = 0.25

    # Muted vintage aged gold-tan center cap & pointer matching Screenshot_(394).png RGB=(164, 136, 77)
    mat_goldcap = bpy.data.materials.new(f"Mat_{name}_GoldCap")
    mat_goldcap.use_nodes = True
    bw = mat_goldcap.node_tree.nodes["Principled BSDF"]
    bw.inputs["Base Color"].default_value = (0.44, 0.31, 0.10, 1.0)
    bw.inputs["Roughness"].default_value = 0.42
    bw.inputs["Specular IOR Level"].default_value = 0.35

    # 1. Stepped lower base skirt
    bpy.ops.mesh.primitive_cylinder_add(vertices=48, radius=0.104, depth=0.024, location=(0, 0, 0.012))
    skirt = bpy.context.active_object
    skirt.parent = root
    skirt.data.materials.append(mat_skirt)

    # 2. Inner stepped glossy conical collar
    bpy.ops.mesh.primitive_cone_add(vertices=48, radius1=0.094, radius2=0.072, depth=0.044, location=(0, 0, 0.044))
    collar = bpy.context.active_object
    collar.parent = root
    collar.data.materials.append(mat_body)

    # 3. 8-flute glossy black scalloped BOSS grip barrel
    mesh = bpy.data.meshes.new(f"{name}_FlutedBody")
    body = bpy.data.objects.new(f"{name}_FlutedBody", mesh)
    bpy.context.collection.objects.link(body)
    body.parent = root

    bm = bmesh.new()
    segs = 64
    rings = [
        (0.054, 0.072, 0.0046),
        (0.084, 0.064, 0.0062),
        (0.114, 0.054, 0.0054),
        (0.132, 0.048, 0.0028),
        (0.138, 0.042, 0.0005),
    ]
    ring_verts = []
    for z, rad, flute_amp in rings:
        verts = []
        for i in range(segs):
            ang = 2.0 * math.pi * i / segs
            r = rad + flute_amp * math.cos(8.0 * ang)
            verts.append(bm.verts.new((r * math.cos(ang), r * math.sin(ang), z)))
        ring_verts.append(verts)

    for ri in range(len(ring_verts) - 1):
        r0, r1 = ring_verts[ri], ring_verts[ri + 1]
        for i in range(segs):
            ni = (i + 1) % segs
            bm.faces.new((r0[i], r0[ni], r1[ni], r1[i]))
    bm.faces.new(ring_verts[-1])
    bm.to_mesh(mesh)
    bm.free()
    for p in mesh.polygons:
        p.use_smooth = True
    body.data.materials.append(mat_body)

    # 4. Authentic vintage olive-gold center cap + slim indicator bar toward +Y (12 o'clock)
    bpy.ops.mesh.primitive_cylinder_add(vertices=40, radius=0.025, depth=0.014, location=(0, 0, 0.141))
    wcap = bpy.context.active_object
    wcap.parent = root
    wcap.data.materials.append(mat_goldcap)

    bpy.ops.mesh.primitive_cube_add(size=1.0, location=(0.0, 0.036, 0.143))
    ptr = bpy.context.active_object
    ptr.scale = (0.0075, 0.044, 0.010)
    ptr.parent = root
    ptr.data.materials.append(mat_goldcap)

    bpy.ops.mesh.primitive_torus_add(major_radius=0.026, minor_radius=0.0022, major_segments=36, minor_segments=12, location=(0, 0, 0.143))
    ring = bpy.context.active_object
    ring.parent = root
    ring.data.materials.append(mat_skirt)

    return root

def render_chassis_passes():
    clear_scene()
    configure_cycles(samples=24, res_x=CANVAS_W, res_y=CANVAS_H, transparent=False)
    setup_camera(ortho_scale=WORLD_W, loc=(0.0, 0.0, 3.0))
    setup_lighting(is_knob=False)
    mat_dark = build_chassis_and_faceplate()
    emission_nodes, peak_bsdf = build_buttons_and_peak(mat_dark)

    # Dark subtle recessed shadow sockets under the 4 knobs
    for kb in KNOBS:
        kx, ky = nx_to_x(kb["cx"]), ny_to_y(kb["cy"])
        bpy.ops.mesh.primitive_cylinder_add(vertices=36, radius=0.106, depth=0.004, location=(kx, ky, 0.009))
        sock = bpy.context.active_object
        sock.data.materials.append(mat_dark)

    base_path = os.path.join(ASSETS_DIR, "sp303_base.png")
    bpy.context.scene.render.filepath = base_path
    print("Rendering Cycles Pass 1: sp303_base.png ...")
    bpy.ops.render.render(write_still=True)

    # Pass 2: All LEDs/Pads physically illuminated in Cycles (rich warm peach-red without blowing out!)
    for cid, is_pad, lit_mix, bsdf in emission_nodes:
        lit_mix.inputs["Factor"].default_value = 1.0
        bsdf.inputs["Emission Strength"].default_value = 0.52 if is_pad else 0.62
    peak_bsdf.inputs["Base Color"].default_value = (1.0, 0.10, 0.06, 1.0)
    peak_bsdf.inputs["Emission Strength"].default_value = 3.2

    lit_path = os.path.join(ASSETS_DIR, "sp303_lit.png")
    bpy.context.scene.render.filepath = lit_path
    print("Rendering Cycles Pass 2: sp303_lit.png ...")
    bpy.ops.render.render(write_still=True)

def render_knob_sprite_strip():
    from PIL import Image
    clear_scene()
    frame_sz = 148
    n_frames = 65
    configure_cycles(samples=14, res_x=frame_sz, res_y=frame_sz, transparent=True)
    setup_camera(ortho_scale=0.255, loc=(0.0, 0.0, 1.5))
    setup_lighting(is_knob=True)

    bpy.ops.mesh.primitive_plane_add(size=1.0, location=(0, 0, 0.0))
    catcher = bpy.context.active_object
    catcher.is_shadow_catcher = True

    knob = build_3d_boss_knob("BOSS_Knob_Render")

    tmp_frame = os.path.join(TEX_DIR, "_knob_frame.png")
    strip = Image.new("RGBA", (frame_sz * n_frames, frame_sz), (0, 0, 0, 0))

    print(f"Rendering {n_frames} 3D Cycles jet-black BOSS knob frames ({frame_sz}x{frame_sz})...")
    for i in range(n_frames):
        deg = 135.0 - (270.0 * i / (n_frames - 1))
        knob.rotation_euler = (0.0, 0.0, math.radians(deg))
        bpy.context.scene.render.filepath = tmp_frame
        bpy.ops.render.render(write_still=True)
        im = Image.open(tmp_frame).convert("RGBA")
        strip.paste(im, (i * frame_sz, 0))

    out_path = os.path.join(ASSETS_DIR, "knob_strip.png")
    strip.save(out_path)
    if os.path.exists(tmp_frame):
        os.remove(tmp_frame)
    print(f"Saved 65-frame 3D knob sprite strip: {out_path}")

def build_screenshot_match_preview():
    from PIL import Image, ImageDraw
    base = Image.open(os.path.join(ASSETS_DIR, "sp303_base.png")).convert("RGBA")
    lit  = Image.open(os.path.join(ASSETS_DIR, "sp303_lit.png")).convert("RGBA")
    kstrip = Image.open(os.path.join(ASSETS_DIR, "knob_strip.png")).convert("RGBA")

    w, h = base.size
    out = base.copy()

    # Exact lit buttons matching Screenshot_(391).png: MFX, LOOP, BANK A, PAD 1
    lit_ids = {"BTN_MFX", "BTN_LOOP", "BTN_BANK_A", "PAD_1"}
    for c in CONTROLS:
        if c["id"] in lit_ids:
            m = 0.006
            x0 = int((c["cx"] - c["w"]*0.5 - m) * w)
            y0 = int((c["cy"] - c["h"]*0.5 - m) * h)
            x1 = int((c["cx"] + c["w"]*0.5 + m) * w)
            y1 = int((c["cy"] + c["h"]*0.5 + m) * h)
            crop = lit.crop((x0, y0, x1, y1))
            out.paste(crop, (x0, y0))

    # Composite 4 jet-black 3D BOSS knobs at 12 o'clock (frame 32 of 65)
    frame_sz = 148
    knob_mid = kstrip.crop((32 * frame_sz, 0, 33 * frame_sz, frame_sz))
    for kb in KNOBS:
        ksz = int(kb["r"] * 2.0 * w * 1.02)
        k_rs = knob_mid.resize((ksz, ksz), Image.Resampling.LANCZOS)
        kx = int(kb["cx"] * w - ksz / 2)
        ky = int(kb["cy"] * h - ksz / 2)
        out.alpha_composite(k_rs, (kx, ky))

    # Slanted 7-segment LED "120" inside display window
    d = ImageDraw.Draw(out)
    rx0, ry0 = DISPLAY_RECT["x0"] * w, DISPLAY_RECT["y0"] * h
    rx1, ry1 = DISPLAY_RECT["x1"] * w, DISPLAY_RECT["y1"] * h
    rw, rh = rx1 - rx0, ry1 - ry0

    def draw_7seg(dx, dy, dw, dh, mask):
        skew = 0.14
        def pt(u, v):
            return (dx + u * dw + (1.0 - v) * dh * skew, dy + v * dh)
        segs = {
            'a': [pt(0.16, 0.08), pt(0.84, 0.08), pt(0.74, 0.19), pt(0.26, 0.19)],
            'b': [pt(0.86, 0.10), pt(0.92, 0.16), pt(0.88, 0.47), pt(0.80, 0.49), pt(0.76, 0.44), pt(0.80, 0.18)],
            'c': [pt(0.80, 0.52), pt(0.88, 0.54), pt(0.84, 0.85), pt(0.76, 0.90), pt(0.72, 0.82), pt(0.75, 0.57)],
            'd': [pt(0.22, 0.81), pt(0.72, 0.81), pt(0.76, 0.92), pt(0.14, 0.92)],
            'e': [pt(0.16, 0.52), pt(0.24, 0.56), pt(0.20, 0.82), pt(0.12, 0.88), pt(0.08, 0.83), pt(0.12, 0.55)],
            'f': [pt(0.18, 0.11), pt(0.26, 0.19), pt(0.23, 0.45), pt(0.15, 0.49), pt(0.10, 0.46), pt(0.14, 0.16)],
            'g': [pt(0.18, 0.50), pt(0.26, 0.45), pt(0.75, 0.45), pt(0.82, 0.50), pt(0.74, 0.56), pt(0.25, 0.56)],
        }
        for name, poly in segs.items():
            on = name in mask
            col = (242, 34, 24, 255) if on else (52, 16, 18, 255)
            d.polygon(poly, fill=col)
        dp = pt(0.98, 0.89)
        d.ellipse([dp[0]-3, dp[1]-3, dp[0]+3, dp[1]+3], fill=(52, 16, 18, 255))

    dw = rw * 0.28
    dh = rh * 0.82
    dy = ry0 + rh * 0.09
    draw_7seg(rx0 + rw * 0.04, dy, dw, dh, "bc")
    draw_7seg(rx0 + rw * 0.35, dy, dw, dh, "abged")
    draw_7seg(rx0 + rw * 0.66, dy, dw, dh, "abcdef")

    preview_path = os.path.join(ASSETS_DIR, "sp303_match_preview.png")
    out.convert("RGB").save(preview_path)
    print(f"Saved visual QC preview: {preview_path}")

if __name__ == "__main__":
    args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else ["all"]
    if "all" in args or "chassis" in args:
        render_chassis_passes()
    if "all" in args or "knobs" in args:
        render_knob_sprite_strip()
    if "all" in args or "preview" in args or "chassis" in args:
        build_screenshot_match_preview()
