# Tandem with other apps

## Pick window

`tandem-fm --pick` opens a small window over a maximized app, so you can
drag files into that app without arranging windows. It steps aside while you
drag and closes after the drop. It lists your shelves, bookmarks, visited
folders and mounted drives:

- Type to search, or type a path (`~/Mus`, Tab completes it); Ctrl+L or
  clicking the path bar edits the current path.
- → and ← walk folders, Alt+← and Alt+→ go back and forward, Alt+↑ goes up,
  Ctrl+` goes home and Ctrl+\ goes to `/`.
- F7 or Ctrl+Shift+N creates a new folder inline (use `/` for nested folders).
- Space marks (Insert while you search), Ctrl+D and a bookmark's key jump there,
  Ctrl+J searches every folder you visited.
- Folders update live as files change (Ctrl+R refreshes), list the newest first,
  Ctrl+F3 to Ctrl+F6 sort as in Tandem (again to reverse), Ctrl+H shows hidden
  files.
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
desktop portal. Enter takes the file (with Space, several), → opens a folder,
and the Choose button in a folder dialog takes the folder currently open.
Saving has a name field, and Tab (or ↑/↓) moves between it and the list; F7 or
Ctrl+Shift+N creates a subfolder right where you are. Ctrl+T or the file type
button switches between the filters the app offers.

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
