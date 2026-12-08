# MaritimeSim - builds M_ZoneMarker, the glowing see-through marker of the ROV recovery zone (a game-style checkpoint).
# Run with the editor CLOSED:
#   UnrealEditor-Cmd.exe C:\Dev\MaritimeSim\MaritimeSim.uproject -run=pythonscript -script=<this file>
# The vertex alpha of the mesh (ALarsSystem's RecoveryMarker) sets how see-through each part is; the colour and glow are
# parameters, changed at run time (yellow = go there, green = the ROV is inside).
import unreal

PATH = "/Game/Materials"
NAME = "M_ZoneMarker"
mel = unreal.MaterialEditingLibrary
assets = unreal.EditorAssetLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()


def log(msg):
    unreal.log_warning("[make_zone_marker_material] " + msg)


def node(mat, cls, x, y):
    return mel.create_material_expression(mat, cls, x, y)


def connect(src, src_out, dst, names):
    """Connects src to the first input of dst whose name is accepted (pin names differ between engine versions)."""
    for name in names:
        if mel.connect_material_expressions(src, src_out, dst, name):
            log("connected to input '%s' of %s" % (name, dst.get_class().get_name()))
            return True
    log("ERROR: could not connect to %s (tried %s)" % (dst.get_class().get_name(), names))
    return False


full = PATH + "/" + NAME
if assets.does_asset_exist(full):
    assets.delete_asset(full)
mat = tools.create_asset(NAME, PATH, unreal.Material, unreal.MaterialFactoryNew())
# Masked with a temporal dither instead of translucent: each pixel is either drawn or not, in a pattern that changes every
# frame, and the anti-aliasing averages it into see-through. Unlike a translucent surface it writes the depth buffer, so
# the underwater fog (a post-process material that works from the depth) treats it as an object at its real distance.
# (Stage 21: translucent "after DOF" got fogged as if it were the far water behind it; "after motion blur" didn't show.)
mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
mat.set_editor_property("two_sided", True)
mat.set_editor_property("opacity_mask_clip_value", 0.5)

vcol = node(mat, unreal.MaterialExpressionVertexColor, -900, 200)
color = node(mat, unreal.MaterialExpressionVectorParameter, -900, -200)
color.set_editor_property("parameter_name", "Color")
color.set_editor_property("default_value", unreal.LinearColor(1.0, 0.7, 0.08, 1.0))
glow = node(mat, unreal.MaterialExpressionScalarParameter, -900, -20)
glow.set_editor_property("parameter_name", "Glow")
glow.set_editor_property("default_value", 1.5)
opacity = node(mat, unreal.MaterialExpressionScalarParameter, -900, 380)
opacity.set_editor_property("parameter_name", "Opacity")
opacity.set_editor_property("default_value", 1.0)

light = node(mat, unreal.MaterialExpressionMultiply, -620, -120)
connect(color, "", light, ["A"])
connect(glow, "", light, ["B"])
# The same brightness on screen whatever the camera's exposure (sunny deck or dark seabed): undo the eye adaptation.
inverse = node(mat, unreal.MaterialExpressionEyeAdaptationInverse, -380, -120)
connect(light, "", inverse, ["LightValue", "Light Value", "LightValueInput", ""])
one = node(mat, unreal.MaterialExpressionConstant, -620, 40)
one.set_editor_property("r", 1.0)
connect(one, "", inverse, ["Alpha", "AlphaInput"])
mel.connect_material_property(inverse, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

see_through = node(mat, unreal.MaterialExpressionMultiply, -380, 260)
connect(vcol, "A", see_through, ["A"])
connect(opacity, "", see_through, ["B"])
# DitherTemporalAA is an engine material function (not a node): call it.
dither = node(mat, unreal.MaterialExpressionMaterialFunctionCall, -180, 260)
dither.set_editor_property("material_function", unreal.load_asset("/Engine/Functions/Engine_MaterialFunctions02/Utility/DitherTemporalAA"))
connect(see_through, "", dither, ["Alpha Threshold", "AlphaThreshold", "Alpha", ""])
mel.connect_material_property(dither, "", unreal.MaterialProperty.MP_OPACITY_MASK)

mel.recompile_material(mat)
assets.save_loaded_asset(mat)
log("built " + mat.get_path_name())
