# MaritimeSim - imports the third-party models (see CREDITS.txt) and builds their materials.
#
# Run headless (editor closed):
#   UnrealEditor-Cmd.exe MaritimeSim.uproject -run=pythonscript -script="Scripts/Editor/import_models.py"
#
# Doc Ricketts ROV (MBARI, CC BY 4.0): FBX + textures made for Unity 4's legacy "diffuse + gloss" shader:
# colour in RGB, glossiness (smoothness) in the alpha channel. Unreal's PBR wants roughness, the opposite:
# roughness = 1 - gloss. A small master material does that conversion; one Material Instance per texture set.

import os
import unreal

PROJECT = unreal.Paths.project_dir()
RICKETTS_SRC = os.path.join(PROJECT, "SourceArt/Models/doc_ricketts")
RICKETTS_DEST = "/Game/Models/DocRicketts"

assets = unreal.EditorAssetLibrary
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
mel = unreal.MaterialEditingLibrary


def log(msg):
    unreal.log_warning("[import_models] " + msg)  # warning level: always shows in the commandlet output


def try_set(obj, prop, value):
    """Interchange option names change between engine versions: set what exists, report what doesn't."""
    try:
        obj.set_editor_property(prop, value)
        return True
    except Exception as e:  # noqa: BLE001
        log("option %s.%s not set: %s" % (type(obj).__name__, prop, e))
        return False


def import_file(path, dest, name, options=None):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", path)
    task.set_editor_property("destination_path", dest)
    task.set_editor_property("destination_name", name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    if options is not None:
        task.set_editor_property("options", options)
    asset_tools.import_asset_tasks([task])
    return [str(p) for p in task.get_editor_property("imported_object_paths")]


def import_textures():
    folder = os.path.join(RICKETTS_SRC, "textures")
    names = {
        "doc_ricketts_frame_unity4_diffgloss.png": "T_DR_Frame_DG",
        "doc_ricketts_float_unity4_diffgloss.png": "T_DR_Float_DG",
        "doc_ricketts_float_normal.png": "T_DR_Float_N",
        "doc_ricketts_equipment_unity4_diffgloss.png": "T_DR_Equipment_DG",
        "doc_ricketts_equipment_emissive.png": "T_DR_Equipment_E",
        "doc_ricketts_thrusters_robot_arm_unity4_di.png": "T_DR_ThrustersArm_DG",
        "doc-ricketts-rov-logo.png": "T_DR_Logo",
    }
    result = {}
    for filename, asset in names.items():
        full = RICKETTS_DEST + "/Textures/" + asset
        if not assets.does_asset_exist(full):
            import_file(os.path.join(folder, filename), RICKETTS_DEST + "/Textures", asset)
        tex = assets.load_asset(full)
        if asset.endswith("_N"):
            tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            tex.set_editor_property("srgb", False)
            assets.save_loaded_asset(tex)
        result[asset] = tex
    log("textures ready: %d" % len(result))
    return result


def flat_normal_texture():
    """A 4x4 image of (128, 128, 255): in a normal map that colour means 'pointing straight out', i.e. no bumps.
    Used as the default of the Normal parameter so parts without a normal map look right."""
    full = RICKETTS_DEST + "/Textures/T_FlatNormal"
    if not assets.does_asset_exist(full):
        import_file(os.path.join(PROJECT, "SourceArt/Textures/flat_normal.png"), RICKETTS_DEST + "/Textures", "T_FlatNormal")
    tex = assets.load_asset(full)
    tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
    tex.set_editor_property("srgb", False)
    assets.save_loaded_asset(tex)
    return tex


def build_master_material():
    """M_DocRicketts: DiffGloss (RGB colour, A gloss) -> base colour + roughness; optional normal and emissive."""
    full = RICKETTS_DEST + "/M_DocRicketts"
    if assets.does_asset_exist(full):
        assets.delete_asset(full)
    mat = asset_tools.create_asset("M_DocRicketts", RICKETTS_DEST, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("used_with_nanite", True)  # the mesh is imported with Nanite

    dg = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSampleParameter2D, -700, -200)
    dg.set_editor_property("parameter_name", "DiffGloss")
    dg.set_editor_property("texture", assets.load_asset("/Engine/EngineResources/WhiteSquareTexture"))
    mel.connect_material_property(dg, "RGB", unreal.MaterialProperty.MP_BASE_COLOR)

    rough = mel.create_material_expression(mat, unreal.MaterialExpressionOneMinus, -350, 0)
    mel.connect_material_expressions(dg, "A", rough, "")
    mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)

    nrm = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSampleParameter2D, -700, 200)
    nrm.set_editor_property("parameter_name", "Normal")
    nrm.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    nrm.set_editor_property("texture", flat_normal_texture())  # default: no bumps
    mel.connect_material_property(nrm, "RGB", unreal.MaterialProperty.MP_NORMAL)

    emi = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSampleParameter2D, -700, 450)
    emi.set_editor_property("parameter_name", "Emissive")
    emi.set_editor_property("texture", assets.load_asset("/Engine/EngineResources/Black"))
    strength = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -700, 650)
    strength.set_editor_property("parameter_name", "EmissiveStrength")
    strength.set_editor_property("default_value", 5.0)
    mul = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -350, 500)
    mel.connect_material_expressions(emi, "RGB", mul, "A")
    mel.connect_material_expressions(strength, "", mul, "B")
    mel.connect_material_property(mul, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    mel.recompile_material(mat)
    assets.save_loaded_asset(mat)
    return mat


def make_instance(name, parent, textures):
    full = RICKETTS_DEST + "/" + name
    if assets.does_asset_exist(full):
        assets.delete_asset(full)
    mi = asset_tools.create_asset(name, RICKETTS_DEST, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    mel.set_material_instance_parent(mi, parent)
    for param, tex in textures.items():
        mel.set_material_instance_texture_parameter_value(mi, param, tex)
    assets.save_loaded_asset(mi)
    return mi


def import_ricketts():
    tex = import_textures()
    master = build_master_material()
    mis = {
        "frame": make_instance("MI_DR_Frame", master, {"DiffGloss": tex["T_DR_Frame_DG"]}),
        "float": make_instance("MI_DR_Float", master, {"DiffGloss": tex["T_DR_Float_DG"], "Normal": tex["T_DR_Float_N"]}),
        "equipment": make_instance("MI_DR_Equipment", master, {"DiffGloss": tex["T_DR_Equipment_DG"], "Emissive": tex["T_DR_Equipment_E"]}),
        "thrusters": make_instance("MI_DR_ThrustersArm", master, {"DiffGloss": tex["T_DR_ThrustersArm_DG"]}),
        "decal": make_instance("MI_DR_Logo", master, {"DiffGloss": tex["T_DR_Logo"]}),
    }
    mis["robotic_arm"] = mis["thrusters"]  # the arm shares the thrusters' texture sheet

    # One static mesh for the whole vehicle (no skeleton, no animation, no imported materials: ours are set below).
    pipeline = unreal.InterchangeGenericAssetsPipeline()
    try_set(pipeline.get_editor_property("common_meshes_properties"), "force_all_mesh_as_type", unreal.InterchangeForceMeshType.IFMT_STATIC_MESH)
    mesh_pipe = pipeline.get_editor_property("mesh_pipeline")
    try_set(mesh_pipe, "combine_static_meshes_behavior", unreal.InterchangeCombineStaticMeshesBehavior.ALL)
    try_set(mesh_pipe, "import_skeletal_meshes", False)
    try_set(pipeline.get_editor_property("animation_pipeline"), "import_animations", False)
    mat_pipe = pipeline.get_editor_property("material_pipeline")
    try_set(mat_pipe, "import_materials", False)  # ours are assigned below; if this option doesn't exist the imported ones are just replaced

    # Interchange takes its options as a pipeline stack: passing the pipeline object alone is silently ignored.
    stack = unreal.InterchangePipelineStackOverride()
    stack.add_pipeline(pipeline)

    # Clear a previous import (meshes, skeleton, animation, materials) but keep textures and our materials.
    for path in assets.list_assets(RICKETTS_DEST, recursive=False):
        asset = assets.load_asset(path)
        if not isinstance(asset, (unreal.Texture, unreal.MaterialInstanceConstant)) and asset.get_name() != "M_DocRicketts":
            assets.delete_asset(path)

    fbx = os.path.join(RICKETTS_SRC, "source/doc_ricketts_rov.fbx")
    imported = import_file(fbx, RICKETTS_DEST, "SM_DocRicketts", stack)
    log("imported: " + ", ".join(imported))

    meshes = [assets.load_asset(p) for p in assets.list_assets(RICKETTS_DEST, recursive=False)]
    meshes = [m for m in meshes if isinstance(m, unreal.StaticMesh)]
    if not meshes:
        log("NO STATIC MESH IMPORTED - check the Interchange options above")
        return
    sm = meshes[0]
    if sm.get_name() != "SM_DocRicketts":
        assets.rename_asset(sm.get_path_name(), RICKETTS_DEST + "/SM_DocRicketts")
        sm = assets.load_asset(RICKETTS_DEST + "/SM_DocRicketts")

    # Assign our materials by slot name.
    slots = sm.get_editor_property("static_materials")
    for index, slot in enumerate(slots):
        slot_name = str(slot.get_editor_property("material_slot_name")).lower()
        for key, mi in mis.items():
            if key in slot_name:
                sm.set_material(index, mi)
                break
        log("slot %d '%s'" % (index, slot_name))
    assets.save_loaded_asset(sm)

    box = sm.get_bounding_box()
    mn, mx = box.min, box.max
    log("SM_DocRicketts bounds (cm): min (%.1f, %.1f, %.1f) max (%.1f, %.1f, %.1f) size (%.1f, %.1f, %.1f)" % (
        mn.x, mn.y, mn.z, mx.x, mx.y, mx.z, mx.x - mn.x, mx.y - mn.y, mx.z - mn.z))
    log("meshes in folder: " + ", ".join(m.get_name() for m in meshes))


ARM_DEST = RICKETTS_DEST + "/Arm"
ARM_SEGMENTS = ["Base", "Turret", "Upper", "Forearm", "Wrist", "Gripper", "JawA", "JawB"]


def ricketts_pipeline():
    pipeline = unreal.InterchangeGenericAssetsPipeline()
    try_set(pipeline.get_editor_property("common_meshes_properties"), "force_all_mesh_as_type", unreal.InterchangeForceMeshType.IFMT_STATIC_MESH)
    mesh_pipe = pipeline.get_editor_property("mesh_pipeline")
    try_set(mesh_pipe, "combine_static_meshes_behavior", unreal.InterchangeCombineStaticMeshesBehavior.ALL)
    try_set(mesh_pipe, "import_skeletal_meshes", False)
    try_set(pipeline.get_editor_property("animation_pipeline"), "import_animations", False)
    try_set(pipeline.get_editor_property("material_pipeline"), "import_materials", False)
    stack = unreal.InterchangePipelineStackOverride()
    stack.add_pipeline(pipeline)
    return stack


RICKETTS_NOCAM = os.path.join(RICKETTS_SRC, "source/doc_ricketts_rov_noarm_nocam.fbx")   # Tools/split_rov_camera.py
CAMERA_DEST = RICKETTS_DEST + "/Camera"


def reimport_ricketts_without_arm():
    """The vehicle mesh again, from the FBX copy without the manipulator (Tools/split_rov_arm.py): the arm is now
    separate jointed meshes, so a frozen copy inside the vehicle mesh must go. Materials are kept. When the copy without
    the main camera's pan-and-tilt exists (Tools/split_rov_camera.py), that one: the camera moves on its own now."""
    fbx = RICKETTS_NOCAM if os.path.exists(RICKETTS_NOCAM) else os.path.join(RICKETTS_SRC, "source/doc_ricketts_rov_noarm.fbx")
    import_file(fbx, RICKETTS_DEST, "SM_DocRicketts", ricketts_pipeline())
    sm = assets.load_asset(RICKETTS_DEST + "/SM_DocRicketts")
    mis = {key: assets.load_asset(RICKETTS_DEST + "/" + name) for key, name in (
        ("frame", "MI_DR_Frame"), ("float", "MI_DR_Float"), ("equipment", "MI_DR_Equipment"),
        ("thrusters", "MI_DR_ThrustersArm"), ("decal", "MI_DR_Logo"))}
    for index, slot in enumerate(sm.get_editor_property("static_materials")):
        slot_name = str(slot.get_editor_property("material_slot_name")).lower()
        for key, mi in mis.items():
            if key in slot_name and mi:
                sm.set_material(index, mi)
                break
    assets.save_loaded_asset(sm)
    # Interchange may leave extra assets from the FBX next to the mesh (it names them after the scene nodes).
    for path in assets.list_assets(RICKETTS_DEST, recursive=False):
        asset = assets.load_asset(path)
        if isinstance(asset, unreal.StaticMesh) and asset.get_name() != "SM_DocRicketts":
            assets.delete_asset(path)
    box = sm.get_bounding_box()
    log("SM_DocRicketts without arm: min (%.1f, %.1f, %.1f) max (%.1f, %.1f, %.1f)" % (
        box.min.x, box.min.y, box.min.z, box.max.x, box.max.y, box.max.z))


def import_arm():
    """Manipulator segments (one glb each, origin on its joint) as small static meshes with the arm's material."""
    mi = assets.load_asset(RICKETTS_DEST + "/MI_DR_ThrustersArm")
    folder = os.path.join(RICKETTS_SRC, "arm")
    for seg in ARM_SEGMENTS:
        pipeline = unreal.InterchangeGenericAssetsPipeline()
        try_set(pipeline.get_editor_property("common_meshes_properties"), "force_all_mesh_as_type", unreal.InterchangeForceMeshType.IFMT_STATIC_MESH)
        mesh_pipe = pipeline.get_editor_property("mesh_pipeline")
        try_set(mesh_pipe, "build_nanite", False)            # a few hundred triangles: Nanite gains nothing
        try_set(mesh_pipe, "generate_lightmap_u_vs", False)
        try_set(mesh_pipe, "import_collision", False)
        try_set(pipeline.get_editor_property("material_pipeline"), "import_materials", False)
        stack = unreal.InterchangePipelineStackOverride()
        stack.add_pipeline(pipeline)
        name = "SM_Arm_" + seg
        imported = import_file(os.path.join(folder, "arm_%s.glb" % seg.lower()), ARM_DEST, name, stack)
        meshes = [assets.load_asset(p) for p in imported]
        meshes = [m for m in meshes if isinstance(m, unreal.StaticMesh)]
        if not meshes:
            log("NO STATIC MESH from arm_%s.glb" % seg.lower())
            continue
        sm = meshes[0]
        if sm.get_name() != name:
            assets.rename_asset(sm.get_path_name(), ARM_DEST + "/" + name)
            sm = assets.load_asset(ARM_DEST + "/" + name)
        sm.set_material(0, mi)
        assets.save_loaded_asset(sm)
        box = sm.get_bounding_box()
        log("%s: min (%.1f, %.1f, %.1f) max (%.1f, %.1f, %.1f)" % (name, box.min.x, box.min.y, box.min.z, box.max.x, box.max.y, box.max.z))
    # Materials the glTF importer may have created anyway: ours are assigned above.
    for path in assets.list_assets(ARM_DEST, recursive=False):
        asset = assets.load_asset(path)
        if isinstance(asset, unreal.MaterialInterface):
            assets.delete_asset(path)


GUNNERUS_SRC = os.path.join(PROJECT, "SourceArt/Models/gunnerus")
GUNNERUS_DEST = "/Game/Models/Gunnerus"


def import_gunnerus():
    """R/V Gunnerus (NTNU open data, CC BY-NC 4.0): hull and stern A-frame as two static meshes (made by
    Tools/split_gunnerus.js from the open-data glTF), keeping the glTF's coloured materials."""
    for filename, name in (("gunnerus_hull.glb", "SM_Gunnerus_Hull"), ("gunnerus_aframe.glb", "SM_Gunnerus_AFrame")):
        pipeline = unreal.InterchangeGenericAssetsPipeline()
        try_set(pipeline.get_editor_property("common_meshes_properties"), "force_all_mesh_as_type", unreal.InterchangeForceMeshType.IFMT_STATIC_MESH)
        mesh_pipe = pipeline.get_editor_property("mesh_pipeline")
        try_set(mesh_pipe, "combine_static_meshes_behavior", unreal.InterchangeCombineStaticMeshesBehavior.ALL)
        # A second UV set for baked lighting ("lightmap UVs") is generated by default. On a ~1 million triangle hull
        # that takes tens of minutes, and the scene uses only dynamic light, so it is switched off.
        try_set(mesh_pipe, "generate_lightmap_u_vs", False)
        # Nanite: UE5's virtualised geometry, built for exactly this kind of heavy mesh (draws only the detail
        # each pixel can show).
        try_set(mesh_pipe, "build_nanite", True)
        stack = unreal.InterchangePipelineStackOverride()
        stack.add_pipeline(pipeline)
        imported = import_file(os.path.join(GUNNERUS_SRC, filename), GUNNERUS_DEST, name, stack)
        meshes = [assets.load_asset(p) for p in imported]
        meshes = [m for m in meshes if isinstance(m, unreal.StaticMesh)]
        if not meshes:
            log("NO STATIC MESH from " + filename)
            continue
        sm = meshes[0]
        if sm.get_name() != name:
            assets.rename_asset(sm.get_path_name(), GUNNERUS_DEST + "/" + name)
            sm = assets.load_asset(GUNNERUS_DEST + "/" + name)
        # The glTF materials are created without the Nanite usage flag (the editor then patches them in memory
        # on every load and asks for a re-save): set it here once.
        for slot in sm.get_editor_property("static_materials"):
            mat = slot.get_editor_property("material_interface")
            base = mat.get_base_material() if mat else None
            if base and not base.get_editor_property("used_with_nanite"):
                base.set_editor_property("used_with_nanite", True)
                mel.recompile_material(base)
                assets.save_loaded_asset(base)
        box = sm.get_bounding_box()
        mn, mx = box.min, box.max
        log("%s bounds (cm): min (%.0f, %.0f, %.0f) max (%.0f, %.0f, %.0f) size (%.0f, %.0f, %.0f) slots %d" % (
            name, mn.x, mn.y, mn.z, mx.x, mx.y, mx.z, mx.x - mn.x, mx.y - mn.y, mx.z - mn.z,
            len(sm.get_editor_property("static_materials"))))


def fix_nanite_materials():
    """A Nanite mesh can only use materials flagged "Used with Nanite"; otherwise the engine silently swaps in
    the default grey material (it only logs a warning). The ROV mesh was imported with Nanite on."""
    full = RICKETTS_DEST + "/M_DocRicketts"
    if assets.does_asset_exist(full):
        mat = assets.load_asset(full)
        if not mat.get_editor_property("used_with_nanite"):
            mat.set_editor_property("used_with_nanite", True)
            mel.recompile_material(mat)
            assets.save_loaded_asset(mat)
            log("M_DocRicketts: Used with Nanite turned on")


if not assets.does_asset_exist(RICKETTS_DEST + "/SM_DocRicketts"):
    import_ricketts()
fix_nanite_materials()
if not assets.does_asset_exist(ARM_DEST + "/SM_Arm_Base"):
    reimport_ricketts_without_arm()
    import_arm()
def source_is_newer(asset_path, source_files):
    """True if the asset is missing or older than any of its source files (re-run Tools/split_gunnerus.js and
    this script picks the new geometry up)."""
    package = os.path.join(PROJECT, "Content", asset_path[len("/Game/"):] + ".uasset")
    if not os.path.exists(package):
        return True
    return any(os.path.getmtime(s) > os.path.getmtime(package) for s in source_files)


SNOW_SRC = os.path.join(PROJECT, "SourceArt/Models/marine_snow/snow_flake.glb")   # made by Tools/make_snow_flake.py
SNOW_DEST = "/Game/Models/Environment"


def import_snow_flake():
    """The marine snow flake: an 80-triangle lumpy icosphere, drawn thousands of times (instanced), so no
    Nanite, collision, lightmap UVs or materials (the ocean assigns M_MarineSnow)."""
    pipeline = unreal.InterchangeGenericAssetsPipeline()
    try_set(pipeline.get_editor_property("common_meshes_properties"), "force_all_mesh_as_type", unreal.InterchangeForceMeshType.IFMT_STATIC_MESH)
    mesh_pipe = pipeline.get_editor_property("mesh_pipeline")
    try_set(mesh_pipe, "build_nanite", False)
    try_set(mesh_pipe, "generate_lightmap_u_vs", False)
    try_set(mesh_pipe, "import_collision", False)
    try_set(pipeline.get_editor_property("material_pipeline"), "import_materials", False)
    stack = unreal.InterchangePipelineStackOverride()
    stack.add_pipeline(pipeline)
    imported = [assets.load_asset(p) for p in import_file(SNOW_SRC, SNOW_DEST, "SM_SnowFlake", stack)]
    meshes = [m for m in imported if isinstance(m, unreal.StaticMesh)]
    if not meshes:
        log("NO STATIC MESH from snow_flake.glb")
        return
    sm = meshes[0]
    if sm.get_name() != "SM_SnowFlake":
        assets.rename_asset(sm.get_path_name(), SNOW_DEST + "/SM_SnowFlake")
        sm = assets.load_asset(SNOW_DEST + "/SM_SnowFlake")
    assets.save_loaded_asset(sm)
    box = sm.get_bounding_box()
    log("SM_SnowFlake: %.1f x %.1f x %.1f cm" % (box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z))
    for path in assets.list_assets(SNOW_DEST, recursive=False):
        if not path.split(".")[0].endswith("SM_SnowFlake") and isinstance(assets.load_asset(path), unreal.MaterialInterface):
            assets.delete_asset(path)


if source_is_newer(SNOW_DEST + "/SM_SnowFlake", [SNOW_SRC]):
    import_snow_flake()

if source_is_newer(GUNNERUS_DEST + "/SM_Gunnerus_AFrame", [os.path.join(GUNNERUS_SRC, n) for n in ("gunnerus_hull.glb", "gunnerus_aframe.glb")]):
    import_gunnerus()


def import_camera():
    """The main camera's pan-and-tilt (Tools/split_rov_camera.py): the tilt axle (turns with the pan) and the camera
    (clamp, housing, port: tilts as well), each with its origin on the pivot, with the equipment's material."""
    mi = assets.load_asset(RICKETTS_DEST + "/MI_DR_Equipment")
    folder = os.path.join(RICKETTS_SRC, "camera")
    for part in ("Pan", "Tilt"):
        pipeline = unreal.InterchangeGenericAssetsPipeline()
        try_set(pipeline.get_editor_property("common_meshes_properties"), "force_all_mesh_as_type", unreal.InterchangeForceMeshType.IFMT_STATIC_MESH)
        mesh_pipe = pipeline.get_editor_property("mesh_pipeline")
        try_set(mesh_pipe, "build_nanite", False)
        try_set(mesh_pipe, "generate_lightmap_u_vs", False)
        try_set(mesh_pipe, "import_collision", False)
        try_set(pipeline.get_editor_property("material_pipeline"), "import_materials", False)
        stack = unreal.InterchangePipelineStackOverride()
        stack.add_pipeline(pipeline)
        name = "SM_Cam_" + part
        imported = import_file(os.path.join(folder, "cam_%s.glb" % part.lower()), CAMERA_DEST, name, stack)
        meshes = [m for m in (assets.load_asset(p) for p in imported) if isinstance(m, unreal.StaticMesh)]
        if not meshes:
            log("NO STATIC MESH from cam_%s.glb" % part.lower())
            continue
        sm = meshes[0]
        if sm.get_name() != name:
            assets.rename_asset(sm.get_path_name(), CAMERA_DEST + "/" + name)
            sm = assets.load_asset(CAMERA_DEST + "/" + name)
        sm.set_material(0, mi)
        assets.save_loaded_asset(sm)
        box = sm.get_bounding_box()
        log("%s: min (%.1f, %.1f, %.1f) max (%.1f, %.1f, %.1f)" % (name, box.min.x, box.min.y, box.min.z, box.max.x, box.max.y, box.max.z))
    for path in assets.list_assets(CAMERA_DEST, recursive=False):
        if isinstance(assets.load_asset(path), unreal.MaterialInterface):
            assets.delete_asset(path)


if os.path.exists(RICKETTS_NOCAM):
    if source_is_newer(CAMERA_DEST + "/SM_Cam_Tilt", [os.path.join(RICKETTS_SRC, "camera", n) for n in ("cam_pan.glb", "cam_tilt.glb")]):
        import_camera()
    if source_is_newer(RICKETTS_DEST + "/SM_DocRicketts", [RICKETTS_NOCAM]):
        reimport_ricketts_without_arm()
log("done")
