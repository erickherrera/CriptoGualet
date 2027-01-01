"""dmgbuild configuration for CriptoGualet macOS drag-and-drop installer.

Usage:
    dmgbuild -s resources/macos/dmg_settings.py \
        -D app=/path/to/CriptoGualetQt.app \
        -D resources=resources/macos \
        "CriptoGualet" \
        CriptoGualet-macOS-arm64.dmg
"""

import os

app_path = defines.get("app", "CriptoGualetQt.app")
app_name = os.path.basename(app_path.rstrip(os.sep))
resources_dir = defines["resources"] if "resources" in defines else os.getcwd()

format = "UDZO"
filesystem = "HFS+"

files = [app_path]
symlinks = {"Applications": "/Applications"}

# Custom volume icon matching the CriptoGualet app icon
icon_path = os.path.join(resources_dir, "CriptoGualet.icns")
if os.path.exists(icon_path):
    icon = icon_path

# Pre-combined 1x/2x HiDPI TIFF background image
background = os.path.join(resources_dir, "dmg-background.tiff")

# Finder window frame (600x380 content area + ~28pt title bar)
window_rect = ((200, 120), (600, 408))

show_status_bar = False
show_tab_view = False
show_toolbar = False
show_pathbar = False
show_sidebar = False
sidebar_width = 180

default_view = "icon-view"
show_icon_preview = False
include_icon_view_settings = "auto"
include_list_view_settings = "auto"

arrange_by = None
grid_offset = (0, 0)
grid_spacing = 100
scroll_position = (0, 0)
label_pos = "bottom"
text_size = 13
icon_size = 112

icon_locations = {
    app_name: (160, 175),
    "Applications": (440, 175),
}
