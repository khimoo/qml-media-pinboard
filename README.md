# Qt Media Pinboard

Arrange local images, videos, and files on a persistent Wayland board.

## Run

```sh
nix run . -- --app-id org.example.Pinboard
nix run . -- picture.png
```

The default Wayland application ID is `qml-media-pinboard`. The app defaults
to Qt's Wayland client and software scene graph. For headless runs, set
`QT_QPA_PLATFORM=offscreen` or pass `-platform offscreen`.

- Use **Add files** or **Ctrl+O** to pick multiple files. You can also drop files
  from a file manager or paste copied files with **Ctrl+V**.
- Paste clipboard image data with **Ctrl+V** to create a PNG on the board.
- Click a card to raise it. Drag the card to move it. Drag any selected corner
  to resize the card at a fixed aspect ratio.
- Scroll to zoom around the pointer. Drag with the middle button to pan.
- Press **Delete** or **Backspace** to remove the selected card.
- Double-click a general file card to open it with `xdg-open`.
- Videos start playing on repeat with audio muted. Use **Pause** or **Unmute**
  on the card. Playback position, pause, and mute reset on restart.

PNG, JPEG, WebP, and other still formats depend on the installed Qt image
plugins. GIF and other formats that advertise animation to Qt and work with
`QMovie` play on repeat, including finite GIFs. APNG and animated WebP support
depends on the Qt image plugins. Video decoding depends on the installed
Qt Multimedia backend and its codecs. The Nix package uses Qt's FFmpeg backend.

## Board files

The board saves the layout, stacking order, and viewport in
`$XDG_STATE_HOME/qml-media-pinboard/board.json`. If the variable is unset or
relative, the state directory is `~/.local/state/qml-media-pinboard`.
Imported files stay at their original paths. Missing files keep their card.

Running the app again for the same state directory brings the existing window
to the front, adds any files you pass, and exits. If the board is damaged, the
app copies it to `board.json.corrupt-*` and starts with an empty board.
The app reports an error and exits if it cannot create the state directory,
read or back up the board, or open a newer board format.

Pasted PNGs stay in the state directory's `assets` folder after you remove
their cards. To recover a paste, reimport its PNG. To reclaim space, close the
app and remove only PNGs you have checked against your current board and
any board backups you want to keep.

## Remove cards from a script

```sh
qml-media-pinboard --remove picture.png note.md
```

This command removes every card for the files you pass and exits. If no card
matches, it changes nothing and still exits with status 0. A running window
drops the cards but does not come to the front. If the app is not running, the
command updates the saved board without opening a window, so it also works over
SSH and in systemd user timers.

The command deletes text notes in the state directory's `notes` folder together
with their cards. It never deletes any other file.

## Build and test

```sh
nix build -L
nix flake check -L
```

Both commands run CTest during the package build. The tests use temporary
state and an isolated headless Weston compositor with the Pixman renderer.
