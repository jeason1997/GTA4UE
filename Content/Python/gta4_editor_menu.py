"""Expose the local GTA IV viewer in the Unreal editor Tools menu."""
import sys
from pathlib import Path

import unreal as ue


def open_viewer():
    import WorldViewer

    if not ue.EditorLoadingAndSavingUtils.new_blank_map(True):
        return
    WorldViewer.start()


def open_jersey_streaming_pilot():
    if not ue.EditorLoadingAndSavingUtils.save_dirty_packages_with_dialog(True, True):
        return
    close_viewer()
    ue.get_editor_subsystem(ue.LevelEditorSubsystem).load_level("/Game/Maps/JerseyStreamingPilot")


def close_viewer():
    import WorldViewer

    if WorldViewer.SESSION:
        WorldViewer.SESSION.close()
        WorldViewer.SESSION = None


def graphics_change(name, value=None):
    import GraphicsSettings
    import WorldViewer

    settings = GraphicsSettings.load(WorldViewer.GRAPHICS_PATH)
    if name == "reset":
        settings = dict(GraphicsSettings.DEFAULTS)
    elif name == "quality":
        settings.update({key: value for key in GraphicsSettings.QUALITY_KEYS})
    elif name in GraphicsSettings.CHOICES and value in GraphicsSettings.CHOICES[name]:
        settings[name] = value
    else:
        raise ValueError(f"Invalid graphics setting {name}={value}")
    GraphicsSettings.save(WorldViewer.GRAPHICS_PATH, settings)
    if WorldViewer.SESSION is not None:
        try:
            WorldViewer.SESSION.apply_graphics_preferences(settings)
        except RuntimeError as error:
            ue.EditorDialog.show_message("GTA IV Graphics", f"{error}. The preference was saved.",
                                         ue.AppMsgType.OK)
    ue.log(f"GTA IV Graphics saved: {settings}")
    register()


def register():
    menu_type = getattr(ue, "ToolMenus", None)
    menus = menu_type.get() if menu_type else None
    tools = menus.find_menu("LevelEditor.MainMenu.Tools") if menus else None
    if not tools:
        return
    project = Path(ue.Paths.convert_relative_path_to_full(ue.Paths.project_dir()))
    viewer_scripts = str(project / "Scripts/Gta4")
    if viewer_scripts not in sys.path:
        sys.path.insert(0, viewer_scripts)
    import GraphicsSettings

    def add_action(menu, name, label, action):
        entry = ue.ToolMenuEntry(name=name, type=ue.MultiBlockType.MENU_ENTRY)
        entry.set_label(label)
        entry.set_string_command(ue.ToolMenuStringCommandType.PYTHON, "",
                                 f"import gta4_editor_menu; gta4_editor_menu.{action}")
        menu.add_menu_entry("GTA4World", entry)

    add_action(tools, "OpenGta4Viewer", "Open GTA IV World Viewer", "open_viewer()")
    add_action(tools, "OpenGta4JerseyPilot", "Open GTA IV Jersey Streaming Pilot", "open_jersey_streaming_pilot()")
    add_action(tools, "CloseGta4Viewer", "Close GTA IV World Viewer", "close_viewer()")
    owner = "GTA4World"
    current = GraphicsSettings.load(project / "Saved" / "Config" / "Gta4Graphics.json")
    graphics = tools.add_sub_menu(owner, "GTA4World", "Gta4Graphics", "GTA IV Graphics",
                                 "Changes are saved on this computer when selected.")
    add_action(graphics, "RestoreGraphics", "Restore Defaults", "graphics_change('reset')")
    labels = {
        "mode": ("Raster", "Software Lumen", "Hardware Lumen", "Path Tracing"),
        "shadows": ("Off", "Raster", "Ray Traced"),
        "antialiasing": ("Off", "FXAA", "TAA", "TSR"),
        "quality": ("Low", "Medium", "High", "Epic", "Cinematic"),
    }
    choices = {"quality": tuple(range(5)), **GraphicsSettings.CHOICES}
    for key, values in choices.items():
        tooltip = "Requires ray tracing support at UE startup." if key in ("mode", "shadows") else ""
        submenu = graphics.add_sub_menu(owner, "GTA4World", key, key.replace("_", " ").title(), tooltip)
        for index, value in enumerate(values):
            if key in labels:
                label = labels[key][index]
            elif isinstance(value, bool):
                label = "On" if value else "Off"
            elif key == "fps_limit" and value == 0:
                label = "Unlimited"
            elif key == "screen_percentage":
                label = f"{value}%"
            elif key in GraphicsSettings.QUALITY_KEYS:
                label = labels["quality"][index]
            else:
                label = str(value)
            if key in current and current[key] == value:
                label += " (Selected)"
            add_action(submenu, f"{key}_{index}", label, f"graphics_change({key!r}, {value!r})")
    menus.refresh_all_widgets()
