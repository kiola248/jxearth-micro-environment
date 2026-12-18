"""Place/update the local NC visualization in Beijing01 (run inside UE Python).

The compiled JxField module and M_LocalPollutantVolume must exist first. Run
create_local_pollutant_material.py before this script. Terrain is baked from
source mesh triangles on the CPU. Visual verification requires a real renderer.
"""

import datetime
import hashlib
import json
import pathlib
import runpy
import shutil

import unreal


MAP_PATH = "/Game/Beijing/Maps/Beijing01"
NC_PATH = "Data/Beijing/beijing_pm25_openfoam.nc"
ACTOR_CLASS_PATH = "/Script/JxField.JxLocalPollutantVolumeActor"
MATERIAL_PATH = "/JxField/Materials/M_LocalPollutantVolume"
ACTOR_TAG = "JxLocalBeijingVisualization"
START_TAG = "JxLocalBeijingStart"
ORIGIN_CM = (-864457.0, 22132.44, 15160.0)


def _backup_map(project_root):
    destination = project_root / "Saved/BeijingLocalVolume/backups" / datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f-before-setup")
    destination.mkdir(parents=True, exist_ok=False)
    source = project_root / "Content/Beijing/Maps/Beijing01.umap"
    if not source.is_file():
        raise RuntimeError(f"Saved Beijing01 map is missing: {source}")
    shutil.copy2(source, destination / source.name)
    for folder in ("__ExternalActors__", "__ExternalObjects__"):
        source_folder = project_root / "Content" / folder / "Beijing/Maps/Beijing01"
        if source_folder.is_dir():
            shutil.copytree(source_folder, destination / folder)
    return destination


def _configure_start(project_root, actor_subsystem, actor):
    # Use the same cache reader as the manual rendering checks; this performs
    # no captures or callbacks. The existing ArchViz pawn honors PlayerStart.
    helper = runpy.run_path(str(pathlib.Path(__file__).with_name("capture_local_volume_render_checks.py")))
    cache_path = pathlib.Path(actor.get_editor_property("ground_cache_path"))
    if not cache_path.is_absolute():
        cache_path = project_root / cache_path
    cache = helper["GroundCache"](cache_path)
    try:
        location = cache.world(10800, -2600, 800)
        target = cache.world(8500, -300, 250)
    finally:
        cache.close()
    rotation = unreal.MathLibrary.find_look_at_rotation(location, target)
    starts = [item for item in actor_subsystem.get_all_level_actors()
              if any(str(tag) == START_TAG for tag in item.get_editor_property("tags"))]
    if len(starts) > 1:
        raise RuntimeError("Multiple tagged Beijing local PlayerStarts exist")
    if starts and not isinstance(starts[0], unreal.PlayerStart):
        raise RuntimeError("The local PlayerStart tag belongs to an unexpected Actor")
    start = starts[0] if starts else actor_subsystem.spawn_actor_from_class(unreal.PlayerStart, location, rotation)
    start.set_actor_label("Beijing01 - Local Pollution Start")
    start.set_editor_property("tags", [unreal.Name(START_TAG)])
    start.set_actor_location_and_rotation(location, rotation, False, True)
    unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).set_level_viewport_camera_info(location, rotation)
    return start


def setup(save=True, bake_ground=True):
    """Configure our tagged Actor, validate data/ground, then save only this map.

    save=False supports a review without a map write. A repeated invocation
    reuses exactly the tagged Actor. Loading a different map is deliberately
    left to the caller so current user edits cannot be discarded accidentally.
    """
    world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    if not world or world.get_path_name() != f"{MAP_PATH}.Beijing01":
        raise RuntimeError(f"Open {MAP_PATH} before running this script")
    source_nc = pathlib.Path(unreal.Paths.project_dir()).resolve() / NC_PATH
    if not source_nc.is_file():
        raise RuntimeError(f"NC input is missing: {source_nc}")
    actor_class = unreal.load_class(None, ACTOR_CLASS_PATH)
    if actor_class is None:
        raise RuntimeError("Compile the new JxField Actor and restart the editor first")
    material = unreal.load_asset(MATERIAL_PATH)
    if material is None:
        raise RuntimeError("Run create_local_pollutant_material.py first")

    actor_subsystem = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    matches = [actor for actor in actor_subsystem.get_all_level_actors()
               if any(str(tag) == ACTOR_TAG for tag in actor.get_editor_property("tags"))]
    if len(matches) > 1:
        raise RuntimeError("Multiple tagged local volume Actors exist; resolve duplicates before setup")
    if matches and matches[0].get_class() != actor_class:
        raise RuntimeError("The local visualization tag belongs to an unexpected Actor class")

    project_root = pathlib.Path(unreal.Paths.project_dir()).resolve()
    dirty_before = [p.get_name() for p in unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages()]
    backup = _backup_map(project_root)
    actor = matches[0] if matches else actor_subsystem.spawn_actor_from_class(
        actor_class, unreal.Vector(*ORIGIN_CM), unreal.Rotator())
    if actor is None:
        raise RuntimeError("Unable to spawn the local pollutant volume Actor")
    created = not matches
    try:
        actor.modify()
        actor.set_actor_label("Beijing01 - OpenFOAM Local Pollutant Volume")
        actor.set_editor_property("tags", [unreal.Name(ACTOR_TAG)])
        actor.set_actor_location_and_rotation(unreal.Vector(*ORIGIN_CM), unreal.Rotator(), False, True)
        actor.set_actor_scale3d(unreal.Vector(1.0, 1.0, 1.0))
        actor.set_editor_property("nc_file_path", NC_PATH)
        actor.set_editor_property("ground_cache_path", "Data/Beijing/terrain.jxground")
        actor.set_editor_property("ground_spacing_meters", 10.0)
        actor.set_editor_property("background_concentration", 28.0)
        actor.set_editor_property("volume_material", material)
        actor.set_editor_property("show_smoke", True)
        actor.set_editor_property("show_wind", True)
        actor.set_editor_property("display_style", unreal.JxLocalSmokeStyle.SMOKE)
        actor.set_editor_property("wind_particle_count", 8000)
        actor.set_editor_property("peak_opacity_per_kilometre", 0.55)
        actor.set_editor_property("simulation_time_seconds", 4500.0)
        actor.set_editor_property("playback_rate", 180.0)
        actor.set_editor_property("playing", False)
        actor.set_editor_property("show_runtime_panel", True)
        if not actor.load_nc():
            raise RuntimeError(f"NC loading failed: {actor.get_editor_property('status')}")
        if bake_ground and not actor.bake_terrain():
            raise RuntimeError(f"UE terrain baking failed: {actor.get_editor_property('status')}")
        actor.refresh_visualization()
        if actor.get_editor_property("ground_coverage_percent") <= 0:
            raise RuntimeError("Ground coverage is zero; do not save a misplaced visualization")
        diagnostics = json.loads(actor.get_diagnostics())
        if not diagnostics.get("ready", False):
            raise RuntimeError(f"Visualization is not ready: {diagnostics.get('status')}")
        actor.set_simulation_time(4500.0)
        actor.probe_concentration()
        start = _configure_start(project_root, actor_subsystem, actor)
        with source_nc.open("rb") as nc_stream:
            nc_sha256 = hashlib.file_digest(nc_stream, "sha256").hexdigest()
        if save and not unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).save_current_level():
            raise RuntimeError("Saving Beijing01 failed")

        report = {
            "world": world.get_path_name(),
            "actor": actor.get_path_name(),
            "player_start": start.get_path_name(),
            "created": created,
            "saved": save,
            "map_backup": str(backup),
            "dirty_maps_before_setup": dirty_before,
            "nc_file": NC_PATH,
            "nc_sha256": nc_sha256,
            "origin_cm": ORIGIN_CM,
            "horizontal_mapping": "UE_X = 100 * NC_x - 864457; UE_Y = 100 * NC_y + 22132.44",
            "vertical_mapping": "UE_Z = baked UE ground Z + 100 * NC height above ground",
            "terrain_spacing_m": 10,
            "background_concentration_ug_m3": 28,
            "preview_time_seconds": 4500,
            "ground_coverage_percent": actor.get_editor_property("ground_coverage_percent"),
            "maximum_concentration_ug_m3": actor.get_editor_property("maximum_concentration"),
            "duration_seconds": actor.get_editor_property("duration_seconds"),
            "diagnostics": actor.get_diagnostics(),
            "probe": actor.get_editor_property("probe_result"),
            "note": "Terrain conformity is a display transform; no CFD calculation was changed.",
        }
        report_path = project_root / "Saved/BeijingLocalVolume/setup-report.json"
        report_path.parent.mkdir(parents=True, exist_ok=True)
        report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        actor_subsystem.set_selected_level_actors([actor])
        unreal.log("BEIJING_LOCAL_VOLUME_SETUP " + json.dumps(report, ensure_ascii=False))
        return actor
    except Exception:
        if created:
            actor_subsystem.destroy_actor(actor)
        unreal.log_error(f"Local volume setup did not complete. Original map backup: {backup}")
        raise


if __name__ == "__main__":
    setup()
