# Tandem with other apps

## Pick window

`tandem-fm --pick` opens a small window over a maximized app, so you can
drag files into that app without arranging windows. It steps aside while you
drag and closes after the drop. It lists your shelves, bookmarks and visited
folders:

- Type to search, or type a path (`~/Mus`).
- → and ← walk folders, Space marks (Insert while you search), Ctrl+D and a bookmark's key jump there,
  Ctrl+J searches every folder you visited.
- Folders list the newest first; Ctrl+F3 to Ctrl+F6 sort as in Tandem (again
  to reverse), Ctrl+H shows hidden files.
- Ctrl+Q shows a preview (Shift+PgUp/PgDn scrolls it, Ctrl+I shows details).

`tandem-fm --pick ~/Downloads` starts in a folder, and given a file, on that
file. Give it a shortcut in your desktop's settings; in niri, for example:

```kdl
Mod+P { spawn "tandem-fm" "--pick"; }
```

## Shelves from other programs

`tandem-fm --shelve [--shelf 1-4] PATH…` puts files and folders on a shelf
(the last one used, if no number is given) without opening a window. An open
Tandem shows them on its shelf bar at once, so a script, a launcher or a drop
zone can collect files for later.

## Open and save dialogs

On Linux, the pick window can be the file dialog of other apps, through the
desktop portal. Enter takes the file (with Space, several), → opens a folder;
saving has a name field, and Tab switches between it and the search. Ctrl+T
switches between the file types the app offers.

It is off until you choose it: copy your desktop's file from
`/usr/share/xdg-desktop-portal/` (for niri, `niri-portals.conf`) to
`~/.config/xdg-desktop-portal/` and add a line under `[preferred]`. A file
there replaces the desktop's, so keep its other lines:

```ini
[preferred]
default=gnome;gtk;
org.freedesktop.impl.portal.FileChooser=tandem
```

Then run `systemctl --user restart xdg-desktop-portal`. Apps that use the
portal get it: GTK 4 apps and Chromium-based browsers; Firefox with
`widget.use-xdg-desktop-portal.file-picker` set to 1 in `about:config`; Qt
apps with `QT_QPA_PLATFORMTHEME=xdgdesktopportal`.
