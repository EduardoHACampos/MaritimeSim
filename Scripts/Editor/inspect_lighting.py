# MaritimeSim - prints the level's lighting setup (lights, fog, sky, post-process, exposure) for diagnosis.
#   UnrealEditor-Cmd.exe MaritimeSim.uproject -run=pythonscript -script="Scripts/Editor/inspect_lighting.py"
import unreal

LEVEL = "/Game/Maps/L_Ocean"


def log(msg):
    unreal.log_warning("[inspect] " + msg)


def props(obj, names):
    out = []
    for n in names:
        try:
            out.append("%s=%s" % (n, obj.get_editor_property(n)))
        except Exception:  # noqa: BLE001
            pass
    return ", ".join(out)


unreal.EditorLoadingAndSavingUtils.load_map(LEVEL)
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()
log("actors in level: %d" % len(actors))
for a in actors:
    cls = a.get_class().get_name()
    if cls in ("DirectionalLight", "SkyLight", "ExponentialHeightFog", "SkyAtmosphere", "VolumetricCloud", "PostProcessVolume",
               "PointLight", "SpotLight", "RectLight", "LocalFogVolume"):
        log("%s '%s' at %s" % (cls, a.get_actor_label(), a.get_actor_location()))
        for comp in a.get_components_by_class(unreal.ActorComponent):
            c = comp.get_class().get_name()
            if "Light" in c:
                log("   %s: %s" % (c, props(comp, ["intensity", "intensity_units", "light_color", "use_temperature", "temperature",
                                                     "cast_shadows", "atmosphere_sun_light", "source_type", "real_time_capture",
                                                     "volumetric_scattering_intensity", "mobility"])))
            if "Fog" in c:
                log("   %s: %s" % (c, props(comp, ["fog_density", "fog_height_falloff", "fog_max_opacity", "start_distance",
                                                     "enable_volumetric_fog", "volumetric_fog_distance", "volumetric_fog_albedo",
                                                     "volumetric_fog_extinction_scale", "fog_inscattering_luminance"])))
        if cls == "PostProcessVolume":
            s = a.get_editor_property("settings")
            log("   unbound=%s priority=%s blend=%s" % (a.get_editor_property("unbound"), a.get_editor_property("priority"), a.get_editor_property("blend_weight")))
            log("   exposure: %s" % props(s, ["override_auto_exposure_method", "auto_exposure_method", "override_auto_exposure_bias",
                                             "auto_exposure_bias", "override_auto_exposure_apply_physical_camera_exposure",
                                             "auto_exposure_apply_physical_camera_exposure", "override_auto_exposure_min_brightness",
                                             "auto_exposure_min_brightness", "override_auto_exposure_max_brightness", "auto_exposure_max_brightness"]))
            log("   other: %s" % props(s, ["override_vignette_intensity", "vignette_intensity", "override_bloom_intensity", "bloom_intensity",
                                          "override_film_grain_intensity", "film_grain_intensity"]))

cdo = unreal.PostProcessSettings()
log("engine default post-process: %s" % props(cdo, ["auto_exposure_method", "auto_exposure_bias", "auto_exposure_apply_physical_camera_exposure",
                                                     "camera_iso", "camera_shutter_speed", "depth_of_field_fstop", "vignette_intensity",
                                                     "auto_exposure_min_brightness", "auto_exposure_max_brightness"]))
for path in ("/Game/Materials/M_Underwater", "/Game/Materials/M_Water_Depth", "/Game/Materials/MI_Water_Ocean", "/Game/Materials/M_Seabed"):
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        m = unreal.EditorAssetLibrary.load_asset(path)
        base = m.get_base_material() if hasattr(m, "get_base_material") else m
        log("%s: domain=%s blend=%s shading=%s blendable_location=%s two_sided=%s" % (
            path, base.get_editor_property("material_domain"), base.get_editor_property("blend_mode"),
            base.get_editor_property("shading_model"), base.get_editor_property("blendable_location"), base.get_editor_property("two_sided")))
log("done")
