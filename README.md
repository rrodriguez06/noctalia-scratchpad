# noctalia-scratchpad

Custom Qt Quick C++ module — the **computational scratchpad editor** for the
[Noctalia Deck](https://github.com/rrodriguez06/rrodriguez-noctalia-plugins) plugin
(its *Scratchpad* tab).

It provides the `ScratchpadEdit` QML type: a `QQuickPaintedItem` text editor that renders
calculation results as VSCode-style **inline inlay hints** (ghost text that pushes the
following prose), with per-token syntax highlighting. The Noctalia Deck plugin drives it
with [`qalc`](https://qalculate.github.io/)/libqalculate to turn a free-text notepad into a
Soulver/Numi-like computational pad — units, currencies (live rates), dates, variables,
percentages — plus multi-note management.

Why a native module: QML's stock `TextEdit` cannot render mid-line inlays that reserve
layout space, so the editor owns its `QTextDocument` layout and draws inlays as managed,
non-editable inline runs.

## Dependencies

- `qt6-base`, `qt6-declarative`
- `libqalculate` (`qalc`) at runtime — invoked by the deck plugin, not this module directly

## Build & install (Arch)

```sh
makepkg -si
```

This installs `libnoctaliascratchpad.so` + `qmldir` into
`/usr/lib/qt6/qml/NoctaliaScratchpad/`, so QML can `import NoctaliaScratchpad 1.0`.
Restart your shell (Quickshell / Noctalia) to load the new module.

Update later:

```sh
git pull --rebase && makepkg -si
```

The package version is derived from a **hash of the source files**, so `makepkg -si`
always rebuilds and reinstalls when the sources change (no manual `pkgver` bump needed).

## License

MIT — see [LICENSE](LICENSE).
