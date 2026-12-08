# MaritimeSim - builds the water/seabed materials and sets up L_Ocean.
#
# Editor scripting: the Unreal editor embeds Python (PythonScriptPlugin), with almost everything the editor UI
# can do exposed under the "unreal" module. Studios use it for content pipelines: creating and fixing assets
# in bulk, importing, validating names, building levels. A script is repeatable and reviewable; clicking is not.
#
# Run headless (editor closed):
#   UnrealEditor-Cmd.exe MaritimeSim.uproject -run=pythonscript -script="Scripts/Editor/setup_water_scene.py"
# or inside the editor: Tools > Execute Python Script.
#
# Safe to run again: existing materials are kept (set REBUILD_MATERIALS = True to regenerate them; that would
# break Material Instances made from them), actors are reused if present.

import os
import unreal

MATERIALS_PATH = "/Game/Materials"
LEVEL_PATH = "/Game/Maps/L_Ocean"
REBUILD_MATERIALS = False
# ~90 m of water: deep enough for the ROV work, still in sight of the shelf.
VESSEL_START = unreal.Vector(45000, 0, 100)

mel = unreal.MaterialEditingLibrary
assets = unreal.EditorAssetLibrary
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()


def log(msg):
    unreal.log("[setup_water_scene] " + msg)


def new_material(name):
    """Creates an empty material, replacing a previous generated one with the same name."""
    full = MATERIALS_PATH + "/" + name
    if assets.does_asset_exist(full):
        assets.delete_asset(full)
    return asset_tools.create_asset(name, MATERIALS_PATH, unreal.Material, unreal.MaterialFactoryNew())


def node(mat, cls, x, y):
    """Adds a node to the material graph at (x, y). Position only matters for readability in the editor."""
    return mel.create_material_expression(mat, cls, x, y)


def scalar_param(mat, name, value, x, y):
    p = node(mat, unreal.MaterialExpressionScalarParameter, x, y)
    p.set_editor_property("parameter_name", name)
    p.set_editor_property("default_value", value)
    return p


def color_param(mat, name, rgb, x, y):
    p = node(mat, unreal.MaterialExpressionVectorParameter, x, y)
    p.set_editor_property("parameter_name", name)
    p.set_editor_property("default_value", unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
    return p


def link(src, dst, dst_input, src_output=""):
    mel.connect_material_expressions(src, src_output, dst, dst_input)


# Wind on the water surface: what makes a sea LOOK calm or rough. The mesh only carries waves of 10 m and longer;
# the short wind waves (and their slopes, which catch the sun and sky) are added per pixel here.
# Slope variance from Cox & Munk (1954, sun glitter photographed from a B-17): s^2 = 0.003 + 0.00512 U (U = wind,
# m/s). 60 % of it goes into these normals, the rest into roughness (slopes too small to draw). A slow noise makes
# the ripples stronger in some patches than others, drifting downwind (gusts, the "cat's paws" sailors look for).
WIND_NORMAL_HLSL = """
float2 xy = P.xy / 100.0;
float2 d = Dir.xy / max(length(Dir.xy), 1e-4);
float L[14] = {7.3, 6.1, 5.0, 4.2, 3.5, 2.9, 2.4, 2.0, 1.7, 1.4, 1.2, 1.0, 0.85, 0.7};
float A[14] = {0.0, 41.0, -33.0, 67.0, -58.0, 17.0, -9.0, 84.0, -79.0, 29.0, -46.0, 55.0, -21.0, 6.0};
float2 slope = 0.0;
for (int i = 0; i < 14; i++)
{
    float a = A[i] * 0.0174533;
    float2 di = float2(d.x * cos(a) - d.y * sin(a), d.x * sin(a) + d.y * cos(a));
    float k = 6.28318 / L[i];
    float ph = k * dot(di, xy) - sqrt(9.81 * k) * T + i * 2.399;
    slope += di * cos(ph);
}
float gust = 0.5;
    {
        float2 nq = xy * 0.025 - d * T * 0.4;
        float2 ni = floor(nq);
        float2 nf = frac(nq);
        nf = nf * nf * (3.0 - 2.0 * nf);
        float a00 = frac(sin(dot(ni, float2(127.1, 311.7))) * 43758.5453);
        float a10 = frac(sin(dot(ni + float2(1.0, 0.0), float2(127.1, 311.7))) * 43758.5453);
        float a01 = frac(sin(dot(ni + float2(0.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
        float a11 = frac(sin(dot(ni + float2(1.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
        gust = lerp(lerp(a00, a10, nf.x), lerp(a01, a11, nf.x), nf.y);
    }
float patch = 0.55 + 0.9 * gust;
float ka = sqrt(0.6 * (0.003 + 0.00512 * max(U, 0.0)) / 7.0) * patch;
float fade = saturate(1.0 - distance(P, Cam) / 30000.0);
slope *= ka * fade;
return normalize(N - float3(slope, 0.0));
"""

# Whitecaps (breaking crests): area covered from Monahan & O'Muircheartaigh (1980), W = 3.84e-6 U^3.41: none below
# ~3 m/s, ~0.5 % at 8 m/s, ~2 % at 12 m/s (24 kn), ~5 % at 16 m/s (32 kn). Patches from a drifting value noise
# stretched along the wind (streaks), cut at the level that leaves about W of the surface white, favouring the
# wave crests, soft-edged and broken up inside by a finer noise (foam is lace, not a sheet).
WHITECAP_HLSL = """
float W = 3.84e-6 * pow(max(U, 0.0), 3.41);
if (W < 1e-4) return 0.0;
float2 d = Dir.xy / max(length(Dir.xy), 1e-4);
float2 e = float2(-d.y, d.x);
float2 xy = P.xy / 100.0 - d * T * 1.5;
float2 w = float2(dot(xy, d) * 0.4, dot(xy, e));
float n1 = 0.5;
float n2 = 0.5;
float lace = 0.5;
    {
        float2 nq = w * 0.22 + float2(0.0, T * 0.05);
        float2 ni = floor(nq);
        float2 nf = frac(nq);
        nf = nf * nf * (3.0 - 2.0 * nf);
        float a00 = frac(sin(dot(ni, float2(127.1, 311.7))) * 43758.5453);
        float a10 = frac(sin(dot(ni + float2(1.0, 0.0), float2(127.1, 311.7))) * 43758.5453);
        float a01 = frac(sin(dot(ni + float2(0.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
        float a11 = frac(sin(dot(ni + float2(1.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
        n1 = lerp(lerp(a00, a10, nf.x), lerp(a01, a11, nf.x), nf.y);
    }
    {
        float2 nq = w * 0.68 + 17.3 + float2(0.0, T * 0.1);
        float2 ni = floor(nq);
        float2 nf = frac(nq);
        nf = nf * nf * (3.0 - 2.0 * nf);
        float a00 = frac(sin(dot(ni, float2(127.1, 311.7))) * 43758.5453);
        float a10 = frac(sin(dot(ni + float2(1.0, 0.0), float2(127.1, 311.7))) * 43758.5453);
        float a01 = frac(sin(dot(ni + float2(0.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
        float a11 = frac(sin(dot(ni + float2(1.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
        n2 = lerp(lerp(a00, a10, nf.x), lerp(a01, a11, nf.x), nf.y);
    }
    {
        float2 nq = xy * 1.7 + e * T * 0.3;
        float2 ni = floor(nq);
        float2 nf = frac(nq);
        nf = nf * nf * (3.0 - 2.0 * nf);
        float a00 = frac(sin(dot(ni, float2(127.1, 311.7))) * 43758.5453);
        float a10 = frac(sin(dot(ni + float2(1.0, 0.0), float2(127.1, 311.7))) * 43758.5453);
        float a01 = frac(sin(dot(ni + float2(0.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
        float a11 = frac(sin(dot(ni + float2(1.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
        lace = lerp(lerp(a00, a10, nf.x), lerp(a01, a11, nf.x), nf.y);
    }
float n = (0.65 * n1 + 0.2275 * n2) / 0.8775;
float crest = saturate((P.z - SeaZ) / max(Hs * 50.0, 1.0));
n += 0.2 * crest - 0.1;
float thr = 0.5 + 0.095 * sqrt(-2.0 * log(W));
float foam = smoothstep(thr - 0.01, thr + 0.10, n);
foam *= saturate(0.4 + 1.0 * lace);
return foam * 0.85;
"""


def build_water_material():
    """
    Translucent water whose color and opacity depend on how much water the view ray crosses:
        thickness = SceneDepth (distance to the floor behind) - PixelDepth (distance to the water surface)
        t = saturate(thickness / MaxVisibleDepth)          0 = very shallow, 1 = deep
        BaseColor = lerp(ShallowColor, DeepColor, t)
        Opacity   = lerp(ShallowOpacity, DeepOpacity, t)
    All the numbers are parameters, so a Material Instance can tweak them without recompiling the shader.
    """
    mat = new_material("M_Water_Depth")
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    # "Surface ForwardShading": translucent surfaces get proper specular highlights and reflections.
    mat.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
    # The normal is computed in world space (the procedural ocean mesh has no tangents for a normal map).
    mat.set_editor_property("tangent_space_normal", False)

    # Wind: short-wave normals and whitecaps (parameters set every frame by AOceanSurface from the sea state).
    wpos = node(mat, unreal.MaterialExpressionWorldPosition, -1500, 500)
    wcam = node(mat, unreal.MaterialExpressionCameraPositionWS, -1500, 600)
    wnorm = node(mat, unreal.MaterialExpressionVertexNormalWS, -1500, 700)
    wtime = node(mat, unreal.MaterialExpressionTime, -1500, 800)
    wind = scalar_param(mat, "WindSpeed", 0.0, -1500, 900)               # m/s, mean at 10 m
    wdir = color_param(mat, "WindToward", (1.0, 0.0, 0.0), -1500, 1000)  # unit vector the wind blows toward
    sea_z = scalar_param(mat, "SeaLevelZ", 0.0, -1500, 1100)             # cm
    hs = scalar_param(mat, "WaveHs", 1.0, -1500, 1200)                   # m
    wn = custom_node(mat, WIND_NORMAL_HLSL, ["P", "T", "U", "Dir", "N", "Cam"], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -1200, 600)
    link(wpos, wn, "P")
    link(wtime, wn, "T")
    link(wind, wn, "U")
    link(wdir, wn, "Dir")
    link(wnorm, wn, "N")
    link(wcam, wn, "Cam")
    mel.connect_material_property(wn, "", unreal.MaterialProperty.MP_NORMAL)
    foam = custom_node(mat, WHITECAP_HLSL, ["P", "T", "U", "Dir", "SeaZ", "Hs"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, -1200, 900)
    link(wpos, foam, "P")
    link(wtime, foam, "T")
    link(wind, foam, "U")
    link(wdir, foam, "Dir")
    link(sea_z, foam, "SeaZ")
    link(hs, foam, "Hs")

    scene_depth = node(mat, unreal.MaterialExpressionSceneDepth, -1100, -100)
    pixel_depth = node(mat, unreal.MaterialExpressionPixelDepth, -1100, 20)
    thickness = node(mat, unreal.MaterialExpressionSubtract, -900, -60)
    link(scene_depth, thickness, "A")
    link(pixel_depth, thickness, "B")

    max_depth = scalar_param(mat, "MaxVisibleDepth", 1500.0, -900, 80)   # cm: fully "deep" look after 15 m
    ratio = node(mat, unreal.MaterialExpressionDivide, -700, -20)
    link(thickness, ratio, "A")
    link(max_depth, ratio, "B")

    depth01 = node(mat, unreal.MaterialExpressionSaturate, -550, -20)    # clamp to 0..1
    link(ratio, depth01, "")

    shallow = color_param(mat, "ShallowColor", (0.02, 0.22, 0.20), -550, -360)   # turquoise
    deep = color_param(mat, "DeepColor", (0.002, 0.018, 0.045), -550, -200)      # dark ocean blue
    color = node(mat, unreal.MaterialExpressionLinearInterpolate, -300, -260)
    link(shallow, color, "A")
    link(deep, color, "B")
    link(depth01, color, "Alpha")
    foam_color = color_param(mat, "FoamColor", (0.62, 0.66, 0.68), -300, -420)
    foamed = node(mat, unreal.MaterialExpressionLinearInterpolate, -150, -300)
    link(color, foamed, "A")
    link(foam_color, foamed, "B")
    link(foam, foamed, "Alpha")
    mel.connect_material_property(foamed, "", unreal.MaterialProperty.MP_BASE_COLOR)

    op_shallow = scalar_param(mat, "ShallowOpacity", 0.35, -550, 140)
    op_deep = scalar_param(mat, "DeepOpacity", 0.97, -550, 240)
    opacity = node(mat, unreal.MaterialExpressionLinearInterpolate, -300, 160)
    link(op_shallow, opacity, "A")
    link(op_deep, opacity, "B")
    link(depth01, opacity, "Alpha")
    opaque_foam = node(mat, unreal.MaterialExpressionConstant, -450, 200)
    opaque_foam.set_editor_property("r", 1.0)
    opacity_foam = node(mat, unreal.MaterialExpressionLinearInterpolate, -200, 120)
    link(opacity, opacity_foam, "A")
    link(opaque_foam, opacity_foam, "B")
    link(foam, opacity_foam, "Alpha")
    # Seen from below (camera under water, set by AOceanSurface) the surface is mostly see-through: the
    # underwater post-process already fades the water between the camera and the surface, so the surface
    # must not darken it a second time.
    below = scalar_param(mat, "ViewFromBelow", 0.0, -550, 330)
    clear_from_below = node(mat, unreal.MaterialExpressionLinearInterpolate, -300, 300)
    one = node(mat, unreal.MaterialExpressionConstant, -450, 260)
    one.set_editor_property("r", 1.0)
    faint = node(mat, unreal.MaterialExpressionConstant, -450, 300)
    faint.set_editor_property("r", 0.0)   # from below the post-process draws the surface (Snell's window)
    link(one, clear_from_below, "A")
    link(faint, clear_from_below, "B")
    link(below, clear_from_below, "Alpha")
    final_opacity = node(mat, unreal.MaterialExpressionMultiply, -150, 200)
    link(opacity_foam, final_opacity, "A")
    link(clear_from_below, final_opacity, "B")
    mel.connect_material_property(final_opacity, "", unreal.MaterialProperty.MP_OPACITY)

    # Roughness: glassy in a calm, rougher with the wind (the slopes too small for the normals), matte on foam.
    rough = scalar_param(mat, "Roughness", 0.06, -300, 360)
    rough_wind = scalar_param(mat, "RoughnessPerWind", 0.008, -450, 420)
    wind_rough = node(mat, unreal.MaterialExpressionMultiply, -300, 440)
    link(wind, wind_rough, "A")
    link(rough_wind, wind_rough, "B")
    rough_sum = node(mat, unreal.MaterialExpressionAdd, -200, 400)
    link(rough, rough_sum, "A")
    link(wind_rough, rough_sum, "B")
    foam_rough = node(mat, unreal.MaterialExpressionConstant, -200, 480)
    foam_rough.set_editor_property("r", 0.6)
    rough_final = node(mat, unreal.MaterialExpressionLinearInterpolate, -100, 420)
    link(rough_sum, rough_final, "A")
    link(foam_rough, rough_final, "B")
    link(foam, rough_final, "Alpha")
    mel.connect_material_property(rough_final, "", unreal.MaterialProperty.MP_ROUGHNESS)

    mel.layout_material_expressions(mat)
    mel.recompile_material(mat)
    assets.save_loaded_asset(mat)
    log("built " + mat.get_path_name())
    return mat


SAND_SOURCE = "SourceArt/Textures/coast_sand_01"   # Poly Haven, CC0
TEXTURES_PATH = "/Game/Textures"

# Caustics: the bright, moving web of light on a shallow seabed, made by the wavy surface acting as a
# lens. Real ones come from refraction; this is the usual cheap shader imitation: a few layers of warped
# sine waves drifting in different directions, sharpened with pow() into thin bright lines.
CAUSTICS_HLSL = """
float2 p = UV * 10.0;              // UV repeats every 5 m -> cells of ~0.5 m
float c = 0.0;
for (int i = 0; i < 3; i++)
{
    float s = 1.0 + i * 0.7;
    float2 q = p * s + float2(T * (0.25 + 0.1 * i), -T * (0.18 + 0.12 * i));
    c += abs(sin(q.x + sin(q.y * 1.3 + T))) * abs(sin(q.y + sin(q.x * 1.1 - T)));
}
return pow(saturate(1.0 - c / 3.0), 3.0);
"""

# Underwater view. Runs BEFORE tone mapping, on real luminance (cd/m2, times the engine's pre-exposure), so
# every term below is in consistent units and the camera exposure applies to all of them afterwards.
# Light through water: I = I0 * exp(-c * distance), c = absorption a + scattering b (1/m, per colour).
#  1) Light ARRIVING at the surface point: daylight (its depth fade is already in the dimmed sun and sky, see
#     AOceanSurface) plus the lamps, whose light also crosses water on the way in: exp(-c * r_lamp). Each source
#     is weighted by how much it lights that point (cone, 1/r^2, angle to the surface normal).
#  2) Point to camera: exp(-c * d).
#  3) The water's own glow: daylight scattered toward the camera (fills in what the distance takes away),
#     brighter looking up than down, gone where there is no daylight left.
#  4) Lamp light scattered toward the camera by the water along the view ray (single scattering), times the
#     turbidity b: that is the visible beam and the veil near the camera. Phase function with two
#     Henyey-Greenstein lobes: forward peak g = 0.92 (Petzold's ocean measurements) + a small backward lobe.
#  5) Looking up with nothing in the way: the sea surface from below. The whole sky is squeezed into a cone of
#     ~97 deg overhead (Snell's window, critical angle 48.6 deg), the sun a bright spot with a halo inside it,
#     and outside the cone the surface is a dark mirror (total internal reflection of the water below). The
#     waves ripple its edge. Attenuated by the water between camera and surface like everything else.
#  6) Sun shafts (god rays): along the view ray, the sunlight at each point carries the caustic pattern of
#     the surface it came through (Crysis-style, the same Voronoi net as the caustics on the seabed); scattered
#     toward the camera with the same phase function, so they show best looking toward the sun. Two parts:
#     the MEAN direct-sun scattering along the view in closed form (the bright side of the water toward the
#     sun; smooth at every depth, it never switches off), and the caustic pattern as a correction with mean
#     1 that only redistributes it into bright curtains and dimmer gaps (never below zero). The pattern's
#     contrast fades with the depth of each point (the waves' focusing spreads out), and sunlight that entered
#     the sea inside a ship's footprint is missing (the hull's shadow in the water). No history, no trails.
#  7) Deep daylight is a narrow band (~480-500 nm) that a camera's green channel also sees: part of the blue
#     channel's daylight is counted as green (DeepGreenShare), so deep water is navy blue, not RGB-primary blue.
#  Pixels with no surface (open water) have no normal: guarded, because normalize(0) is NaN and a NaN turns
#  the whole pixel black.
# Lamp positions come relative to the camera, w = luminous intensity in candela (0 = off). At this point of the
# frame the scene colour is absolute luminance and the camera exposure is applied afterwards (checked with the
# test bench: a constant written here comes out scaled by the exposure), so added light is plain cd/m2.
UNDERWATER_HLSL = """
float PE = 1.0;
float3 rd = -normalize(CamVec);
float dist = (Depth.r / 100.0) / max(dot(rd, CamFwd.xyz), 0.05);
float3 C = Absorption.rgb + Scat;
float3 Day = exp(-Kd.rgb * CamDepth);
Day.g = max(Day.g, lerp(Day.g, Day.b, DeepMix));
float DayLum = dot(Day, float3(0.2126, 0.7152, 0.0722));
float3 SunW = normalize(SunDir.xyz);
float MuS = dot(SunW, -rd);

float3 P = rd * dist;
float NLen = length(Normal.rgb);
float3 Nrm = NLen > 1e-3 ? Normal.rgb / NLen : -rd;
float EDay = SurfLux * AmbScale * DayLum * (0.35 + 0.65 * saturate(Nrm.z));
float3 EIn = EDay.xxx;
float ETot = EDay;
[unroll] for (int k = 0; k < 4; k++)
{
    float4 LP = (k == 0) ? B0P : (k == 1) ? B1P : (k == 2) ? B2P : B3P;
    float3 LD = (k == 0) ? B0D.xyz : (k == 1) ? B1D.xyz : (k == 2) ? B2D.xyz : B3D.xyz;
    if (LP.w <= 0.0) continue;
    float3 V = P - LP.xyz / 100.0;
    float R = max(length(V), 0.05);
    float3 L = V / R;
    float E = LP.w * smoothstep(BP.y, BP.x, dot(L, LD)) * saturate(dot(Nrm, -L)) / (R * R);
    EIn += E * exp(-C * R);
    ETot += E;
}
float3 TIn = (ETot > 1e-6) ? EIn / ETot : float3(1, 1, 1);
float3 T = exp(-C * dist);

float Up = saturate(rd.z * 0.5 + 0.5);
float3 Glow = Water.rgb * AmbScale * SurfLux * Day * (0.3183 * lerp(0.12, 2.2, Up * Up));
float3 Col = Scene.rgb * TIn * T + Glow * (1.0 - T);

float tSurf = (rd.z > 0.02 && RealDepth > 0.0) ? RealDepth / rd.z : 1.0e9;
if (tSurf < dist)
{
    float2 sp = (CamPos.xy + rd.xy * tSurf) * 0.6;
    float Rip = (sin(sp.x * 1.7 + Time * 1.3) + sin(sp.y * 2.3 - Time * 1.1) + sin((sp.x + sp.y) * 3.1 + Time * 2.0)) * 0.012;
    float Cz = rd.z + Rip;
    float Window = smoothstep(0.63, 0.69, Cz);
    float SunDot = saturate(dot(rd, -SunW));
    float SunGlow = pow(SunDot, 300.0) * 70.0 + pow(SunDot, 12.0) * 2.0;
    float2 wp = sp * 1.5 + 0.45 * float2(sin(sp.y * 2.0 + Time * 0.5), sin(sp.x * 1.7 - Time * 0.4));
    float2 wg = floor(wp);
    float2 wf = frac(wp);
    float w1 = 8.0;
    float w2 = 8.0;
    for (int wy = -1; wy <= 1; wy++)
    {
        for (int wx = -1; wx <= 1; wx++)
        {
            float2 o = float2(wx, wy);
            float2 h = frac(sin(float2(dot(wg + o, float2(127.1, 311.7)), dot(wg + o, float2(269.5, 183.3)))) * 43758.5453);
            h = 0.5 + 0.42 * sin(Time * 0.9 + 6.2831 * h);
            float d = length(o + h - wf);
            if (d < w1) { w2 = w1; w1 = d; } else if (d < w2) { w2 = d; }
        }
    }
    float Wave = 0.85 + 0.45 * exp(-(w2 - w1) * 6.0);
    float3 Sky = SkyLum * ((1.0 + 1.5 * saturate((Cz - 0.66) / 0.34)) * Wave * float3(0.72, 0.88, 1.0) + SunGlow * float3(1.0, 0.97, 0.9));
    float3 Mirror = Water.rgb * AmbScale * SurfLux * Day * (0.3183 * 0.10);
    float3 Ts = exp(-C * tSurf);
    Col = lerp(Mirror, Sky, Window) * Ts + Glow * (1.0 - Ts);
    dist = tSurf;
}

float Range = min(dist, BP.w);
bool bLamps = (B0P.w + B1P.w + B2P.w + B3P.w) > 0.0;
float CosS = max(-SunW.z, 0.2);
float SFwd = 0.1536 / pow(max(1.8464 - 1.84 * MuS, 1e-4), 1.5);
float SBack = 0.75 / pow(max(1.25 + MuS, 1e-4), 1.5);
float SunPhase = min((0.98 * SFwd + 0.02 * SBack) * 0.0796, 5.0);
float3 ESun0 = SunLux * exp(-Kd.rgb * CamDepth / CosS);
ESun0.g = max(ESun0.g, lerp(ESun0.g, ESun0.b, DeepMix));
// Mean direct-sun scattering along the view, in closed form: sunlight grows toward the surface (exp(+Kd z))
// while the path back to the camera fades (exp(-c t)). Smooth at every depth: no switch-off anywhere.
float RangeSun = min(dist, 120.0);
float3 KSun = C - Kd.rgb * rd.z / CosS;
KSun = (step(0.0, KSun) * 2.0 - 1.0) * max(abs(KSun), 1e-4);
float3 SunMean = (SunLux * DayLum > 1.0) ? ESun0 * (1.0 - exp(-KSun * RangeSun)) / KSun : float3(0, 0, 0);
float Shallowest = max(RealDepth - Range * saturate(rd.z), 0.0);
bool bShafts = Shaft > 0.0 && RealDepth > 0.0 && SunLux * DayLum > 1.0 && Shallowest < 4.5 * ShaftFade;
float3 Beam = 0;
float3 SunCorr = 0;
if (Scat > 0.0 && Range > 0.05 && (bLamps || bShafts))
{
    const int Steps = 32;
    float dt = Range / Steps;
    float Jitter = frac(sin(dot(rd, float3(12.9898, 78.233, 37.719))) * 43758.5453);
    [loop] for (int i = 0; i < Steps; i++)
    {
        float t = (i + Jitter) * dt;
        float3 X = rd * t;
        float3 Att = exp(-C * t);
        if (bLamps)
        {
            [unroll] for (int k = 0; k < 4; k++)
            {
                float4 LP = (k == 0) ? B0P : (k == 1) ? B1P : (k == 2) ? B2P : B3P;
                float3 LD = (k == 0) ? B0D.xyz : (k == 1) ? B1D.xyz : (k == 2) ? B2D.xyz : B3D.xyz;
                if (LP.w <= 0.0) continue;
                float3 V = X - LP.xyz / 100.0;
                float R = max(length(V), 0.05);
                float3 L = V / R;
                float Cone = smoothstep(BP.y, BP.x, dot(L, LD));
                float Mu = dot(L, -rd);
                float Fwd = 0.1536 / pow(max(1.8464 - 1.84 * Mu, 1e-4), 1.5);
                float Back = 0.75 / pow(max(1.25 + Mu, 1e-4), 1.5);
                float Phase = min((0.98 * Fwd + 0.02 * Back) * 0.0796, 50.0);
                Beam += LP.w * Cone * Phase * exp(-C * R) * Att / (R * R + 0.04) * dt;
            }
        }
        if (bShafts && (i & 1) == 0)
        {
            // Every other step (the pattern is smooth along the ray; halves the cost).
            // The caustic pattern REDISTRIBUTES the mean above (bright curtains, dimmer gaps); its contrast
            // fades with the depth of the point. Sunlight that entered the sea inside the ship's footprint is
            // missing (the hull's shadow), also fading with depth as light from around fills it in.
            float Zd = RealDepth - X.z;
            float Contrast = 0.8 * exp(-Zd / ShaftFade) * saturate(Zd * 2.0);
            float2 P0 = CamPos.xy + X.xy - SunW.xy * (Zd / CosS);
            float F = 1.0;
            if (Contrast > 0.03)
            {
                float Sharp = lerp(8.0, 3.5, saturate(Zd / (2.0 * ShaftFade)));
                float2 qp = P0 * 0.8;
                qp += 0.45 * float2(sin(qp.y * 1.3 + Time * 0.4), sin(qp.x * 1.1 - Time * 0.35));
                float2 qg = floor(qp);
                float2 qf = frac(qp);
                float q1 = 8.0;
                float q2 = 8.0;
                for (int qy = -1; qy <= 1; qy++)
                {
                    for (int qx = -1; qx <= 1; qx++)
                    {
                        float2 o = float2(qx, qy);
                        float2 h = frac(sin(float2(dot(qg + o, float2(127.1, 311.7)), dot(qg + o, float2(269.5, 183.3)))) * 43758.5453);
                        h = 0.5 + 0.42 * sin(Time * 0.7 + 6.2831 * h);
                        float d = length(o + h - qf);
                        if (d < q1) { q2 = q1; q1 = d; } else if (d < q2) { q2 = d; }
                    }
                }
                float M = exp(-(q2 - q1) * Sharp) * (0.81 + 0.368 * Sharp);   // mean 1 (measured)
                F = 1.0 + (M - 1.0) * Contrast;
            }
            if (ShadowBox.z > 0.0)
            {
                float2 Rel = P0 - ShadowBox.xy;
                float2 Loc = float2(dot(Rel, ShadowAxis.xy), dot(Rel, float2(-ShadowAxis.y, ShadowAxis.x)));
                float2 Edge = abs(Loc) - ShadowBox.zw;
                float InShadow = (1.0 - smoothstep(-1.0, 1.0, Edge.x)) * (1.0 - smoothstep(-1.0, 1.0, Edge.y));
                F *= 1.0 - 0.85 * InShadow * exp(-Zd / (1.5 * ShaftFade));
            }
            float3 ESun = SunLux * exp(-Kd.rgb * (Zd + CamDepth - RealDepth) / CosS);
            ESun.g = max(ESun.g, lerp(ESun.g, ESun.b, DeepMix));
            SunCorr += ESun * (F - 1.0) * Att * (2.0 * dt);
        }
    }
}
float3 Shafts = max(SunMean + SunCorr, 0.0) * SunPhase;
return Col + (Beam * BC.rgb * BP.z + Shafts * Shaft) * Scat;
"""


def custom_node(mat, code, input_names, output_type, x, y):
    """A Custom node holds a few lines of HLSL (the shader language); handy when the logic would take
    dozens of graph nodes. Inputs become variables with the given names."""
    c = node(mat, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property("code", code)
    c.set_editor_property("output_type", output_type)
    inputs = []
    for name in input_names:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        inputs.append(ci)
    c.set_editor_property("inputs", inputs)
    return c


def import_sand_textures():
    """Imports the source images as Unreal texture assets (T_ prefix) and sets each one up for its job."""
    import os
    folder = os.path.join(unreal.Paths.project_dir(), SAND_SOURCE)
    files = [("coast_sand_01_diff_2k.jpg", "T_Sand_D"),
             ("coast_sand_01_nor_dx_2k.jpg", "T_Sand_N"),
             ("coast_sand_01_rough_2k.jpg", "T_Sand_R")]
    tasks = []
    for filename, asset_name in files:
        if assets.does_asset_exist(TEXTURES_PATH + "/" + asset_name):
            continue
        task = unreal.AssetImportTask()
        task.set_editor_property("filename", os.path.join(folder, filename))
        task.set_editor_property("destination_path", TEXTURES_PATH)
        task.set_editor_property("destination_name", asset_name)
        task.set_editor_property("automated", True)
        task.set_editor_property("replace_existing", True)
        task.set_editor_property("save", True)
        tasks.append(task)
    if tasks:
        asset_tools.import_asset_tasks(tasks)
        log("imported %d textures" % len(tasks))

    # Colour maps are sRGB (gamma encoded, like any photo). Data maps are not: a normal map stores directions
    # and a roughness map stores numbers, so they must be read linearly (sRGB off) and compressed for their
    # content. Getting this wrong is a classic cause of "the material looks off".
    normal = assets.load_asset(TEXTURES_PATH + "/T_Sand_N")
    normal.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
    normal.set_editor_property("srgb", False)
    assets.save_loaded_asset(normal)
    rough = assets.load_asset(TEXTURES_PATH + "/T_Sand_R")
    rough.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    rough.set_editor_property("srgb", False)
    assets.save_loaded_asset(rough)
    return (assets.load_asset(TEXTURES_PATH + "/T_Sand_D"), normal, rough)


def texture_sample(mat, texture, uv, x, y, normal=False):
    s = node(mat, unreal.MaterialExpressionTextureSample, x, y)
    s.set_editor_property("texture", texture)
    if normal:
        s.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    elif texture.get_editor_property("srgb") is False:
        s.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    link(uv, s, "UVs")
    return s


def build_seabed_material():
    """Real sand (Poly Haven, CC0) on the procedural seabed.
    - The seabed mesh has UVs = world position / 5 m, so the texture repeats every 5 m.
    - A second sample of the same texture at ~4x the size is blended in: it breaks up the visible repetition
      ("tiling") that a single repeating texture shows from far away. Standard terrain trick.
    - Caustics are added on top, faded by the vertex colour red channel, which the C++ seabed sets to the
      amount of daylight reaching that depth (exp(-depth / 25 m)), so they only appear in shallow water."""
    tex_d, tex_n, tex_r = import_sand_textures()
    mat = new_material("M_Seabed")

    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1500, 0)
    uv_macro = node(mat, unreal.MaterialExpressionMultiply, -1300, 120)
    link(uv, uv_macro, "A")
    uv_macro.set_editor_property("const_b", 0.23)

    detail = texture_sample(mat, tex_d, uv, -1100, -300)
    macro = texture_sample(mat, tex_d, uv_macro, -1100, -60)
    mix = node(mat, unreal.MaterialExpressionLinearInterpolate, -850, -200)
    link(detail, mix, "A", "RGB")
    link(macro, mix, "B", "RGB")
    mix.set_editor_property("const_alpha", 0.4)

    tint = color_param(mat, "SandTint", (0.80, 0.78, 0.70), -850, -420)   # wet sand is darker
    sand = node(mat, unreal.MaterialExpressionMultiply, -650, -250)
    link(mix, sand, "A")
    link(tint, sand, "B")

    time = node(mat, unreal.MaterialExpressionTime, -1100, 300)
    caustic = custom_node(mat, CAUSTICS_HLSL, ["UV", "T"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, -850, 250)
    link(uv, caustic, "UV")
    link(time, caustic, "T")
    vcol = node(mat, unreal.MaterialExpressionVertexColor, -850, 450)
    lit = node(mat, unreal.MaterialExpressionMultiply, -650, 300)
    link(caustic, lit, "A")
    link(vcol, lit, "B", "R")
    strength = scalar_param(mat, "CausticStrength", 1.5, -650, 450)
    scaled = node(mat, unreal.MaterialExpressionMultiply, -450, 330)
    link(lit, scaled, "A")
    link(strength, scaled, "B")
    boost = node(mat, unreal.MaterialExpressionAdd, -300, 330)
    link(scaled, boost, "A")
    boost.set_editor_property("const_b", 1.0)
    final = node(mat, unreal.MaterialExpressionMultiply, -200, -150)
    link(sand, final, "A")
    link(boost, final, "B")
    mel.connect_material_property(final, "", unreal.MaterialProperty.MP_BASE_COLOR)

    normal = texture_sample(mat, tex_n, uv, -650, 600, normal=True)
    mel.connect_material_property(normal, "RGB", unreal.MaterialProperty.MP_NORMAL)
    rough = texture_sample(mat, tex_r, uv, -650, 850)
    mel.connect_material_property(rough, "R", unreal.MaterialProperty.MP_ROUGHNESS)

    mel.recompile_material(mat)
    assets.save_loaded_asset(mat)
    log("built " + mat.get_path_name())
    return mat


def build_underwater_material():
    """Post-process material: runs on the finished image, every pixel, while the camera is under water.
    AOceanSurface switches it on and feeds CameraDepth every frame (Material Instance Dynamic)."""
    mat = new_material("M_Underwater")
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)
    # Before tone mapping: linear scene luminance, so absorption and added light are physically consistent and
    # the exposure and tone mapping then apply to the finished underwater image.
    mat.set_editor_property("blendable_location", unreal.BlendableLocation.BL_SCENE_COLOR_AFTER_DOF)

    scene = node(mat, unreal.MaterialExpressionSceneTexture, -900, -200)
    scene.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
    depth = node(mat, unreal.MaterialExpressionSceneTexture, -900, 0)
    depth.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_SCENE_DEPTH)
    cam = scalar_param(mat, "CameraDepth", 0.0, -900, 200)
    absorption = color_param(mat, "Absorption", (0.42, 0.14, 0.24), -900, 350)   # absorption a, 1/m (R, G, B)
    water = color_param(mat, "WaterColor", (0.05, 0.13, 0.09), -900, 550)         # water glow, fraction of white
    normal = node(mat, unreal.MaterialExpressionSceneTexture, -1150, 1050)
    normal.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_WORLD_NORMAL)
    surf_lux = scalar_param(mat, "SurfaceLux", 120000.0, -900, 1150)               # daylight at the sea surface
    amb = scalar_param(mat, "AmbientScale", 1.0, -900, 1250)
    sky_lum = scalar_param(mat, "SkyLum", 6000.0, -900, 1350)             # clear sky luminance, cd/m2
    sun_lux = scalar_param(mat, "SunLux", 100000.0, -900, 1450)           # sun illuminance at the surface
    shaft = scalar_param(mat, "ShaftScale", 1.0, -900, 1550)
    real_depth = scalar_param(mat, "RealDepth", 0.0, -900, 1650)          # camera depth without the preview offset
    time = node(mat, unreal.MaterialExpressionTime, -900, 1750)
    deep_mix = scalar_param(mat, "DeepGreenShare", 0.3, -900, 1850)       # deep daylight also seen as green
    shaft_fade = scalar_param(mat, "ShaftFadeDepth", 12.0, -900, 1950)    # m: depth over which shafts blur out
    cam_vec = node(mat, unreal.MaterialExpressionCameraVectorWS, -900, 700)     # pixel -> camera direction
    kd = color_param(mat, "DiffuseAtten", (0.42, 0.30, 0.38), -900, 850)         # Kd, 1/m
    scat = scalar_param(mat, "Scattering", 0.55, -900, 1000)                       # b (turbidity), 1/m

    # Set every frame by AOceanSurface while under water. w of a lamp position = 1 when that lamp is on.
    def vec4_param(name, rgba, y):
        p = node(mat, unreal.MaterialExpressionVectorParameter, -1150, y)
        p.set_editor_property("parameter_name", name)
        p.set_editor_property("default_value", unreal.LinearColor(*rgba))
        return p
    beam_inputs = {
        "CamFwd": vec4_param("CamFwd", (1, 0, 0, 0), 0),
        "B0P": vec4_param("Beam0Pos", (0, 0, 0, 0), 150),
        "B0D": vec4_param("Beam0Dir", (1, 0, 0, 0), 300),
        "B1P": vec4_param("Beam1Pos", (0, 0, 0, 0), 450),
        "B1D": vec4_param("Beam1Dir", (1, 0, 0, 0), 600),
        "B2P": vec4_param("Beam2Pos", (0, 0, 0, 0), 1650),                   # a second ROV's lamps (joint operation)
        "B2D": vec4_param("Beam2Dir", (1, 0, 0, 0), 1800),
        "B3P": vec4_param("Beam3Pos", (0, 0, 0, 0), 1950),
        "B3D": vec4_param("Beam3Dir", (1, 0, 0, 0), 2100),
        "BP": vec4_param("BeamParams", (0.97, 0.77, 1.0, 30.0), 750),   # cos inner, cos outer, scale, range m
        "BC": vec4_param("BeamColor", (1.0, 0.97, 0.9, 1.0), 900),
        "CamPos": vec4_param("CamPos", (0, 0, 0, 0), 1050),                  # camera world position, m
        "SunDir": vec4_param("SunDir", (0.3, 0.0, -0.95, 0), 1200),          # sunlight direction in the water
        "ShadowBox": vec4_param("ShadowBox", (0, 0, 0, 0), 1350),            # ship footprint: centre xy, half size (m)
        "ShadowAxis": vec4_param("ShadowAxis", (1, 0, 0, 0), 1500),          # ship heading (cos, sin)
    }

    c = custom_node(mat, UNDERWATER_HLSL, ["Scene", "Depth", "CamDepth", "Absorption", "Water", "CamVec", "Kd", "Scat",
                                           "Normal", "SurfLux", "AmbScale", "SkyLum", "SunLux", "Shaft", "RealDepth",
                                           "Time", "DeepMix", "ShaftFade"] + list(beam_inputs),
                    unreal.CustomMaterialOutputType.CMOT_FLOAT3, -500, 100)
    link(scene, c, "Scene", "Color")
    link(depth, c, "Depth", "Color")
    link(cam, c, "CamDepth")
    link(absorption, c, "Absorption")
    link(water, c, "Water")
    link(cam_vec, c, "CamVec")
    link(kd, c, "Kd")
    link(scat, c, "Scat")
    link(normal, c, "Normal", "Color")
    link(surf_lux, c, "SurfLux")
    link(amb, c, "AmbScale")
    link(sky_lum, c, "SkyLum")
    link(sun_lux, c, "SunLux")
    link(shaft, c, "Shaft")
    link(real_depth, c, "RealDepth")
    link(time, c, "Time")
    link(deep_mix, c, "DeepMix")
    link(shaft_fade, c, "ShaftFade")
    for name, p in beam_inputs.items():
        link(p, c, name, "RGBA")   # all four components: w carries lamp candela / beam range
    mel.connect_material_property(c, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    mel.recompile_material(mat)
    assets.save_loaded_asset(mat)
    log("built " + mat.get_path_name())
    return mat


def build_ocean_water_instance(parent):
    """Material Instance: same shader as M_Water_Depth, different numbers. Open ocean is a strong, saturated
    blue (little plankton or sediment, so blue light is scattered back and the rest absorbed); coastal water
    is greener. Changing an instance needs no shader recompile, so it is how variants are made in production."""
    name = "MI_Water_Ocean"
    full = MATERIALS_PATH + "/" + name
    if assets.does_asset_exist(full):
        assets.delete_asset(full)
    mi = asset_tools.create_asset(name, MATERIALS_PATH, unreal.MaterialInstanceConstant,
                                  unreal.MaterialInstanceConstantFactoryNew())
    mel.set_material_instance_parent(mi, parent)
    mel.set_material_instance_vector_parameter_value(mi, "DeepColor", unreal.LinearColor(0.0, 0.03, 0.16, 1.0))
    mel.set_material_instance_vector_parameter_value(mi, "ShallowColor", unreal.LinearColor(0.01, 0.20, 0.30, 1.0))
    mel.set_material_instance_scalar_parameter_value(mi, "MaxVisibleDepth", 2500.0)
    assets.save_loaded_asset(mi)
    log("built " + full)
    return mi


def build_test_target_material():
    """Plain matte material with a Color parameter, for the underwater validation targets (AUnderwaterTestRig)."""
    mat = new_material("M_TestTarget")
    col = color_param(mat, "Color", (0.8, 0.8, 0.8), -400, -100)
    mel.connect_material_property(col, "", unreal.MaterialProperty.MP_BASE_COLOR)
    rough = scalar_param(mat, "Roughness", 0.7, -400, 80)
    mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    mel.recompile_material(mat)
    assets.save_loaded_asset(mat)
    log("built " + mat.get_path_name())
    return mat


def build_marine_snow_material():
    """Marine snow flakes: pale, matte, LIT (so they show only where lamps or daylight reach them). Faded out
    within ~1-2 m of the camera, because a flake right on the lens fills the picture."""
    mat = new_material("M_MarineSnow")
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    mat.set_editor_property("used_with_instanced_static_meshes", True)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    mat.set_editor_property("two_sided", True)
    col = color_param(mat, "Color", (0.75, 0.75, 0.70), -500, -100)
    mel.connect_material_property(col, "", unreal.MaterialProperty.MP_BASE_COLOR)
    # Translucent organic flakes: light from behind passes through them, so against the sun or a lamp they
    # glow instead of showing a dark, unlit side (opaque cubes looked like dark specks and boxes).
    sss = color_param(mat, "Transmission", (0.6, 0.6, 0.55), -500, 200)
    mel.connect_material_property(sss, "", unreal.MaterialProperty.MP_SUBSURFACE_COLOR)
    # The water's own diffuse light around the flake (set by AOceanSurface; 0 in the deep): albedo x light.
    amb = color_param(mat, "AmbientLight", (0.0, 0.0, 0.0), -900, -100)
    lit = node(mat, unreal.MaterialExpressionMultiply, -300, -50)
    link(amb, lit, "A")
    link(col, lit, "B")
    mel.connect_material_property(lit, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    rough = scalar_param(mat, "Roughness", 0.9, -500, 60)
    mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    depth = node(mat, unreal.MaterialExpressionPixelDepth, -900, 250)
    fade = custom_node(mat, "return saturate((D - 120.0) / 80.0);", ["D"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, -650, 250)
    link(depth, fade, "D")
    mel.connect_material_property(fade, "", unreal.MaterialProperty.MP_OPACITY_MASK)   # masked: cut at ~1.5 m
    mel.recompile_material(mat)
    assets.save_loaded_asset(mat)
    log("built " + mat.get_path_name())
    return mat


CAUSTICS_LF_HLSL = """
float Zd = (Level - W.z) / 100.0;
if (Zd < 0.2) return 1.0;
float Sharp = lerp(16.0, 5.0, saturate(Zd / 25.0));
float Web = 0.0;
for (int L = 0; L < 2; L++)
{
    float2 p = W.xy / 100.0 * (L == 0 ? 1.25 : 1.9) + (L == 0 ? float2(0, 0) : float2(17.3, 5.1));
    p += 0.45 * float2(sin(p.y * 1.3 + T * 0.4), sin(p.x * 1.1 - T * 0.35));   // wavy, uneven lines
    float2 g = floor(p);
    float2 f = frac(p);
    float d1 = 8.0;
    float d2 = 8.0;
    for (int y = -1; y <= 1; y++)
    {
        for (int x = -1; x <= 1; x++)
        {
            float2 o = float2(x, y);
            float2 h = frac(sin(float2(dot(g + o, float2(127.1, 311.7)), dot(g + o, float2(269.5, 183.3)))) * 43758.5453);
            h = 0.5 + 0.42 * sin(T * (0.7 + 0.3 * L) + 6.2831 * h);
            float d = length(o + h - f);
            if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) { d2 = d; }
        }
    }
    Web += exp(-(d2 - d1) * Sharp);
}
Web = saturate(Web * 0.7);
float Fade = Strength * exp(-Zd / FadeDepth) * saturate(Zd / 0.6);
return lerp(1.0, 0.55 + Web * 2.2, Fade);
"""


def build_caustics_light_function():
    """Caustics as a Light Function on the sun (the approach of Epic Games Japan's underwater talk and many UE
    breakdowns): the sun's light under water carries the bright net of light focused by the waves. It lights
    whatever it falls on (sand, the ROV, the hull) with the right shadows, fades and blurs with depth, and is
    off above the water. Strength and fade depth are set per underwater look by AOceanSurface."""
    mat = new_material("M_UnderwaterCaustics")
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_LIGHT_FUNCTION)
    world = node(mat, unreal.MaterialExpressionWorldPosition, -900, -100)
    time = node(mat, unreal.MaterialExpressionTime, -900, 50)
    strength = scalar_param(mat, "CausticStrength", 1.0, -900, 150)
    fade = scalar_param(mat, "CausticFadeDepth", 12.0, -900, 250)        # m: caustics matter down to ~10-20 m
    level = scalar_param(mat, "WaterLevel", 0.0, -900, 350)               # cm
    c = custom_node(mat, CAUSTICS_LF_HLSL, ["W", "T", "Strength", "FadeDepth", "Level"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, -500, 100)
    link(world, c, "W")
    link(time, c, "T")
    link(strength, c, "Strength")
    link(fade, c, "FadeDepth")
    link(level, c, "Level")
    mel.connect_material_property(c, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    mel.recompile_material(mat)
    assets.save_loaded_asset(mat)
    log("built " + mat.get_path_name())
    return mat


def build_ship_paint_material():
    """Ship paint: the colors are stored in the mesh vertices (hull red/black/blue, white superstructure,
    yellow deck machinery), so the material only has to read them. One material for the whole ship."""
    mat = new_material("M_ShipPaint")
    vcol = node(mat, unreal.MaterialExpressionVertexColor, -400, -100)
    mel.connect_material_property(vcol, "", unreal.MaterialProperty.MP_BASE_COLOR)
    rough = scalar_param(mat, "Roughness", 0.55, -400, 80)   # painted steel: semi-matte
    mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    mel.recompile_material(mat)
    assets.save_loaded_asset(mat)
    log("built " + mat.get_path_name())
    return mat


def build_wake_foam_material():
    """Wake foam: white, translucent. How much foam there is comes from the vertex alpha written by
    UWakeTrailComponent (strong at the stern, fading with age); a world-space noise breaks it into patches."""
    mat = new_material("M_WakeFoam")
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    mat.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)

    vcol = node(mat, unreal.MaterialExpressionVertexColor, -700, -100)
    mel.connect_material_property(vcol, "", unreal.MaterialProperty.MP_BASE_COLOR)

    noise = node(mat, unreal.MaterialExpressionNoise, -700, 120)
    noise.set_editor_property("scale", 0.02)
    noise.set_editor_property("levels", 3)
    noise.set_editor_property("output_min", 0.3)
    noise.set_editor_property("output_max", 1.3)

    foam = node(mat, unreal.MaterialExpressionMultiply, -450, 40)
    link(vcol, foam, "A", "A")
    link(noise, foam, "B")
    strength = scalar_param(mat, "FoamOpacity", 0.9, -450, 200)
    opacity = node(mat, unreal.MaterialExpressionMultiply, -250, 80)
    link(foam, opacity, "A")
    link(strength, opacity, "B")
    mel.connect_material_property(opacity, "", unreal.MaterialProperty.MP_OPACITY)

    rough = scalar_param(mat, "Roughness", 0.8, -250, 260)   # foam is matte
    mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)

    mel.recompile_material(mat)
    assets.save_loaded_asset(mat)
    log("built " + mat.get_path_name())
    return mat


def find_actors(actor_sub, cls):
    return [a for a in actor_sub.get_all_level_actors() if isinstance(a, cls)]


def setup_level(water_mat, seabed_mat, ship_mat, foam_mat, underwater_mat, snow_mat):
    unreal.EditorLoadingAndSavingUtils.load_map(LEVEL_PATH)
    actor_sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)

    oceans = find_actors(actor_sub, unreal.OceanSurface)
    if not oceans:
        oceans = [actor_sub.spawn_actor_from_class(unreal.OceanSurface, unreal.Vector(0, 0, 0))]
    for ocean in oceans:
        ocean.set_editor_property("water_material", water_mat)
        ocean.set_editor_property("underwater_material", underwater_mat)
        # Rebuilding a material deletes the old asset, which clears every reference to it: set it again.
        ocean.set_editor_property("marine_snow_material", snow_mat)
        ocean.set_editor_property("waves", sea_preset())
    # No need to rebuild the mesh here: OnConstruction runs again when the level is loaded.
    log("ocean surfaces updated: %d" % len(oceans))

    seabeds = find_actors(actor_sub, unreal.Seabed)
    if not seabeds:
        seabeds = [actor_sub.spawn_actor_from_class(unreal.Seabed, unreal.Vector(0, 0, 0))]
        log("seabed spawned")
    for seabed in seabeds:
        seabed.set_editor_property("seabed_material", seabed_mat)

    if not find_actors(actor_sub, unreal.BuoyantCrate):
        actor_sub.spawn_actor_from_class(unreal.BuoyantCrate, unreal.Vector(0, 0, 300))
        log("crate spawned")

    # The generated 85 m MPSV was the placeholder: the LARS ship is now R/V Gunnerus (real model and data).
    for old in find_actors(actor_sub, unreal.SupportVessel):
        actor_sub.destroy_actor(old)
        log("removed placeholder support vessel")

    ships = find_actors(actor_sub, unreal.ResearchVessel)
    if not ships:
        ships = [actor_sub.spawn_actor_from_class(unreal.ResearchVessel, VESSEL_START)]
        log("R/V Gunnerus spawned")
    for ship in ships:
        ship.set_actor_location(VESSEL_START, False, False)
        ship.set_editor_property("wake_material", foam_mat)

    # The fast crew boat was a test vehicle for the hull physics: the scene is now just Gunnerus and its ROV.
    # (The class stays in the code; drop one in from the Place Actors panel to use it again.)
    for boat in find_actors(actor_sub, unreal.CrewBoat):
        actor_sub.destroy_actor(boat)
        log("removed crew boat")

    # Physical daylight: a clear day's sun is ~100,000 lux. The underwater lighting works in real units (lamps in
    # candela, lux at the surface), so the sun has to be real too; the camera exposure takes care of the rest.
    caustics = assets.load_asset(MATERIALS_PATH + "/M_UnderwaterCaustics")
    for light in find_actors(actor_sub, unreal.DirectionalLight):
        sun = light.get_component_by_class(unreal.DirectionalLightComponent)
        sun.set_editor_property("intensity", 100000.0)
        # MARITIME_NO_CAUSTICS_LF=1 leaves the sun without the caustics light function (diagnosis).
        use_lf = os.environ.get("MARITIME_NO_CAUSTICS_LF", "0") != "1"
        sun.set_editor_property("light_function_material", caustics if use_lf else None)
        sun.set_editor_property("light_function_fade_distance", 30000.0)   # 300 m: caustics only matter close by
        sun.set_editor_property("disabled_brightness", 1.0)
        log("sun set to 100000 lux, caustics light function")

    # One unbound post-process volume for the whole level: automatic exposure in air (sunlit scenes are around
    # EV100 14-15), and no vignette. Under water the ocean's own post-process (higher priority) takes over.
    volumes = [v for v in find_actors(actor_sub, unreal.PostProcessVolume) if v.get_actor_label() == "PPV_Global"]
    if not volumes:
        volumes = [actor_sub.spawn_actor_from_class(unreal.PostProcessVolume, unreal.Vector(0, 0, 0))]
        volumes[0].set_actor_label("PPV_Global")
        log("global post-process volume spawned")
    ppv = volumes[0]
    ppv.set_editor_property("unbound", True)
    ppv.set_editor_property("priority", 0.0)
    s = ppv.get_editor_property("settings")
    for name, value in (("auto_exposure_method", unreal.AutoExposureMethod.AEM_HISTOGRAM), ("auto_exposure_bias", 0.0),
                        ("auto_exposure_min_brightness", 6.0), ("auto_exposure_max_brightness", 16.0),
                        ("vignette_intensity", 0.0)):
        s.set_editor_property("override_" + name, True)
        s.set_editor_property(name, value)
    ppv.set_editor_property("settings", s)

    unreal.EditorLoadingAndSavingUtils.save_current_level()
    log("level saved: " + LEVEL_PATH)


def make_wave(amplitude, wavelength, toward_deg, steepness, phase):
    w = unreal.OceanWave()
    w.set_editor_property("amplitude", amplitude)
    w.set_editor_property("wavelength", wavelength)
    w.set_editor_property("direction_deg", toward_deg)
    w.set_editor_property("steepness", steepness)
    w.set_editor_property("phase_deg", phase)
    return w


def sea_preset():
    """The sea of R/V Gunnerus' measured day (31 Oct 2023, Breisundet; Wang et al. 2025): two wind seas of ~6 s,
    about 90 deg apart, the stronger from ~340 deg and the weaker from ~80 deg, Hs ~0.7 m. Same sea as the real ship
    had, so the simulated motions can be compared with the measured ones (Tools/gunnerus_reference.py).
    Wavelength from deep-water dispersion: L = g T^2 / (2 pi): 6.5 s -> 66 m, 6.0 s -> 56 m.
    Amplitudes split the energy 70/30: Hs = 4 sqrt(sum A^2 / 2) = 0.70 m.
    Direction here is where the waves travel TO (0 = north/+X): from 340 -> to 160; from 80 -> to 260."""
    return [make_wave(0.207, 66.0, 160.0, 0.30, 0.0),
            make_wave(0.136, 56.0, 260.0, 0.30, 70.0),
            make_wave(0.030, 18.0, 200.0, 0.20, 140.0)]   # small wind chop for the look (adds ~0 to Hs)


def load_or_build(name, builder, force=False):
    full = MATERIALS_PATH + "/" + name
    if assets.does_asset_exist(full) and not REBUILD_MATERIALS and not force:
        log("kept existing " + full)
        return assets.load_asset(full)
    return builder()


water = load_or_build("M_Water_Depth", build_water_material, force=True)   # ViewFromBelow added
seabed = load_or_build("M_Seabed", build_seabed_material)
ship = load_or_build("M_ShipPaint", build_ship_paint_material)
foam = load_or_build("M_WakeFoam", build_wake_foam_material)
underwater = load_or_build("M_Underwater", build_underwater_material, force=True)   # physical underwater lighting
load_or_build("M_TestTarget", build_test_target_material)
snow = load_or_build("M_MarineSnow", build_marine_snow_material, force=True)
load_or_build("M_UnderwaterCaustics", build_caustics_light_function, force=True)
ocean_water = build_ocean_water_instance(water)
setup_level(ocean_water, seabed, ship, foam, underwater, snow)
log("done")
