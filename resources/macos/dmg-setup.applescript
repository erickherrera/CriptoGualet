on run argv
  set mountPoint to item 1 of argv
  set volumeName to item 2 of argv

  tell application "Finder"
    tell disk volumeName
      open
      set current view of container window to icon view
      set toolbar visible of container window to false
      set statusbar visible of container window to false
      set the bounds of container window to {200, 120, 800, 528}
      set viewOptions to the icon view options of container window
      set arrangement of viewOptions to not arranged
      set icon size of viewOptions to 112
      set text size of viewOptions to 13
      set background picture of viewOptions to file ".background:background.tiff"
      set position of item "CriptoGualetQt.app" of container window to {160, 175}
      set position of item "Applications" of container window to {440, 175}
      close
      open
      update without registering applications
      delay 2
    end tell
  end tell
end run
