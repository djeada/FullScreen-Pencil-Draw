# FullScreen Pencil Draw

A drawing app written in C++ and Qt 6. Use it to mark up screenshots and
photos, draw box-and-arrow diagrams, or write on PDFs.

[Download the latest release](https://github.com/djeada/FullScreen-Pencil-Draw/releases/latest)
for Linux (AppImage), Windows or macOS.

## Mark up a screenshot

![Pixelating a token, boxing a button and adding a note](docs/media/markup.gif)

An opened picture becomes the page. It is locked on its own layer, so what you
draw goes on top. Press `X` and drag over part of it to pixelate, blur, crop,
cut out or move that part.

## Draw a diagram

![Arrows staying attached while boxes are moved](docs/media/diagram.gif)

An arrow that starts or ends on a shape stays attached to it. Double-click a
shape or an arrow to write on it. Hold `Ctrl` while placing an arrow end to
leave it unattached. `Ctrl+Shift+D` tidies up the whole diagram.

## Annotate a PDF

![Highlighting, circling and adding a note on a PDF page](docs/media/pdf.gif)

Open a PDF with `Ctrl+Shift+O`, draw on any page and export a new file.
Exported pages are images, so their text can no longer be selected.

## Let an AI assistant draw

The app is an [MCP](https://modelcontextprotocol.io) server. Connect an
assistant such as Claude Code and ask it for a diagram or a marked-up
screenshot:

```bash
claude mcp add pencil-draw -- /path/to/FullScreen-Pencil-Draw --mcp
```

It can also work on the drawing you have open, if you allow it in the Help
menu; `Ctrl+Z` takes back what it did. See [docs/MCP.md](docs/MCP.md).

## Also

- Vector and pixel layers, with opacity and blend modes
- Shape libraries for architecture diagrams and circuit schematics
- LaTeX math in text and Mermaid diagrams (both need Qt WebEngine)
- Export to PNG, JPEG, WebP, TIFF, BMP, SVG or PDF
- Autosave, with recovery after a crash

Press `F1` in the app for all keyboard shortcuts. A few worth knowing:

| Keys | |
|---|---|
| `Shift` + drag | Squares, circles and 15° lines |
| `Alt` + drag | Draw a shape from its centre, or copy a selection |
| `Esc` | Abandon the current drag |
| `Space` + drag | Pan |
| `Shift+1` | Zoom to fit |
| `Ctrl+K` | Find any command, tool or symbol by name |
| `Ctrl+F` | Find text in the drawing |
| `1` to `8` | Select, rectangle, diamond, circle, arrow, line, pen, text |
| `F11` | Toggle full screen |

## Build from source

You need CMake 3.16 or newer, a C++17 compiler and Qt 6. On Ubuntu or Debian:

```bash
sudo apt-get install build-essential cmake qt6-base-dev qt6-tools-dev \
  qt6-tools-dev-tools qt6-svg-dev qt6-pdf-dev libgl1-mesa-dev
sudo apt-get install qt6-webengine-dev  # optional: LaTeX and Mermaid
```

Then:

```bash
git clone https://github.com/djeada/FullScreen-Pencil-Draw.git
cd FullScreen-Pencil-Draw
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
./build/FullScreen-Pencil-Draw
```

To run the tests, which need no display:

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

## More

- [Drawing with an AI assistant](docs/MCP.md)
- [Erasers](docs/ERASERS.md)
- [What each export format keeps](docs/EXPORT.md)
- [The project file format](docs/FILE_FORMAT.md)
- [Report a bug](https://github.com/djeada/FullScreen-Pencil-Draw/issues)

## License

[MIT](LICENSE). Qt is used under the
[LGPL v3](https://www.gnu.org/licenses/lgpl-3.0.html) and linked dynamically,
so you can replace it with your own build; its source is at
[code.qt.io](https://code.qt.io/). The bundled KaTeX and Mermaid libraries are
MIT licensed. See [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
