# EXPERIMENTAL-full

The full personal build: everything in progress (doctrine constructor, soap clips with a corner choice, perf meter,
REA inside the mod), plus Doom on Shift+F3. Local branch: not for releases or the public repository.

## Build

```
git submodule update --init .local_doom/doomgeneric
python tools/build.py doom
```

The result is `build/doom/iphlpapi.dll`. Copy it into the game's `binaries\x64` while the game is closed.
`third_party/rea/xvidcore_rea_1067.dll` is the REA source that `tools/rea_port.py` carries to 1.069 during the build.

## Doom

`experimental/doom/doom1.wad` (shareware) goes into `%USERPROFILE%\.goh_total_mp_overhaul\doom\`.

## Soap

Shift+F5 in the game. The videos go into the game's `binaries\x64\soap\` folder (mp4, mov, m4v, wmv, avi, mkv, webm).
Settings, the screen corner included, are in `binaries\x64\goh_soap.ini`.

No clips are in the repository: use your own videos. A big clip can travel in parts (for example to stay under
GitHub's 100 MB per file in a private copy): `<clip>.001`, `.002`, ... and optionally `<clip>.sha256` holding
`<sha256 hex> <size in bytes>` of the whole. Put them into `binaries\x64\soap\`: at the next game start the mod
(`dll/soap_join.c`) joins them into `<clip>`, checks the size and SHA-256, and deletes the parts. A mismatch leaves
the parts and writes the reason to `goh_replay.log`; a clip already there is left alone. `experimental/soap/` is
ignored by git, for parts kept on this PC.
