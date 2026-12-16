# FullScreen Pencil Draw

A vector and raster graphics editor built with C++ and Qt6. This application provides drawing tools for quick sketches and detailed illustrations.

## Screenshots

![untitled-ezgif com-video-to-gif-converter](https://github.com/user-attachments/assets/5ee8d036-4d4d-4d24-8deb-3845e48eedf4)

## Features

### Drawing Tools
- **Pen Tool**: Freehand drawing with Catmull-Rom spline interpolation
- **Object Eraser** (`E`): Deletes whole objects it touches (shapes, paths, text, images, groups). Only visible, unlocked objects whose real outline or visible pixels are hit are removed; a drag is one undo step and undo puts objects back in their layer and stacking position
- **Pixel Eraser** (`Shift+E`): Erases pixels from raster content on the active layer (raster layers, images, brush strokes) without deleting the object or touching vector objects. Adjustable strength and hardness (Tools menu), clipped to an active colour selection, one undo step per drag. See [docs/ERASERS.md](docs/ERASERS.md)
- **Text Tool**: Add text annotations with LaTeX math support (`$...$` syntax)
- **Fill Tool**: recolour shapes, strokes and text, or fill a colour area of a picture or paint layer
- **Color Select Tool**: Select pixels by sampled color with tolerance
- **Line Tool**: Draw straight lines
- **Arrow Tool**: Draw arrows for diagrams and annotations
- **Rectangle Tool**: Draw rectangles and squares
- **Circle Tool**: Draw circles and ellipses
- **Diamond Tool** (`D`): Draw diamonds
- **Stroke Style**: Solid, dashed or dotted outlines for rectangles, diamonds, ellipses, lines and straight arrows (freehand strokes and curved arrows stay solid)

### Editing Gestures
- **Constrain**: hold `Shift` for squares, circles and 15° lines/arrows, or to keep a move on one axis; hold `Alt` to draw rectangles, diamonds and circles from the centre
- **Cancel**: `Esc` during a drag discards it (shape, stroke, erase, move or resize). Undo/redo are ignored while a drag is in progress
- **Select**: `Shift`+click (or `Shift`+rubber band) adds to and removes from the selection; right-click acts on the object under the pointer
- **Nudge**: arrow keys move the selection by 1 unit, `Shift`+arrows by 5; holding a key is one undo step
- **Restyle**: with the Select or Lasso tool, changing colour, opacity or brush size applies to the selected objects
- **Quick text**: double-click empty canvas with the Select tool
- **Duplicate by dragging**: hold `Alt` when releasing a dragged selection to leave the original in place (some window managers reserve `Alt`+drag)
- **Flip**: `Shift+H` / `Shift+V` mirror the selection; text moves but is never mirrored
- **Copy**: copied objects paste back as editable objects here, and as a picture (on the canvas colour) in other applications

### LaTeX Math Rendering
- **Inline Math**: Use `$...$` delimiters for mathematical expressions
- **KaTeX Rendering**: High-quality math rendering via bundled KaTeX library (requires Qt WebEngine)
- **Unicode Fallback**: Basic math symbol support when WebEngine is unavailable
- **Examples**: `$\frac{a}{b}$`, `$x^2 + y^2 = r^2$`, `$\sum_{i=1}^n i$`, `$\int_0^\infty e^{-x} dx$`

### Mermaid Diagram Rendering
- **Diagram Tool**: Add Mermaid diagrams to the canvas using the Mermaid tool (M key)
- **Mermaid Rendering**: High-quality diagram rendering via bundled Mermaid library (requires Qt WebEngine)
- **Inline Editing**: Click to create a diagram, enter Mermaid code, press Ctrl+Enter to render
- **Theme Support**: Supports default, dark, forest, and neutral themes
- **Supported Diagrams**: Flowcharts, sequence diagrams, class diagrams, state diagrams, ER diagrams, Gantt charts, pie charts, and more
- **Examples**:
  ```
  graph TD
      A[Start] --> B{Decision}
      B -->|Yes| C[OK]
      B -->|No| D[End]
  ```

### PDF Viewing & Annotation
- **Open PDF Files**: Load multi-page PDF documents for viewing and annotation
- **Multi-Page Navigation**: Navigate between pages with toolbar buttons or keyboard shortcuts
- **PDF Background**: PDF content is rendered as a read-only background layer
- **Overlay Drawing**: Draw annotations on top of PDF pages using all drawing tools
- **Per-Page Overlays**: Each page maintains its own overlay annotations
- **Undo/Redo Per Page**: Undo/redo support isolated to each page's overlays
- **Dark Mode**: Toggle color inversion for viewing in low-light environments
- **Export Annotated PDF**: Export the annotated document to a new PDF file

### Photos and Screenshots
- **Open a picture** (File → Open, drag it in, or pass it on the command line): it becomes the page at its own resolution, locked on its own layer, with a layer to draw on above it. Exports have exactly the page's size
- **Overlay**: File → Insert Image (`Ctrl+Shift+I`), drag-and-drop or paste adds a picture on top, sized to fit, ready to move and resize
- **Areas** (`X` for a box, `Shift+X` freehand): drag inside to move that part, or cut out, copy, duplicate, erase, crop, pixelate or blur it from the bar beside it. `Enter` crops, `Esc` drops the area
- **Retouch**: the Fill tool fills the colour area you click (into the active paint layer, if there is one); filters apply to the opened picture when nothing is selected
- **Turn and mirror**: with nothing selected, Flip and Rotate Selected Items act on the whole picture
- **Share**: `Ctrl+Shift+C` copies the whole drawing (or the area) as a picture for other applications

### Diagrams
- **Arrows** started or ended on a shape or library symbol attach to it and follow it when it is moved, resized, rotated or aligned. An end dropped near the edge stays where you put it; one dropped well inside runs from the edge facing the other end. Hold `Ctrl` to place an end freely
- **Arrow ends**: select one line or arrow and drag either end to another place or shape
- **Labels**: double-click a rectangle, ellipse, diamond, line or arrow to write on it. The label wraps to the shape's width and stays with it
- **Line up and space out**: Edit → Align Items aligns edges or centres and makes the gaps equal
- **Several objects** share one box, resized and rotated as a whole; resizing shapes keeps their outline width
- **Names**: double-click a library symbol to rename it
- **Fill colour and text size** are chosen in the tool panel and apply to the selection

### Navigation & Selection
- **Selection Tool**: Select, move, and transform items with rubber-band selection
- **Resize Handles**: 8 resize handles (corners and edges) for scaling selected items
- **Rotation Handle**: Rotate selected items using the rotation handle above the selection
- **Transform Undo/Redo**: Full undo/redo support for resize and rotate operations
- **Pan Tool**: Navigate around the canvas by dragging
- **Zoom**: Zoom in/out with Ctrl+Scroll, keyboard shortcuts, or toolbar buttons
- **Grid Overlay**: Toggle alignment grid for positioning

### Core Features
- **Layer System**: Layer management with visibility, opacity, and lock controls
- **Extract Selection to Layer**: Move selected image colors to a new raster layer
- **Brush Preview**: Visual preview widget showing brush size and color
- **Opacity Control**: Adjust brush transparency with slider
- **Brush Size Control**: Visual display with +/- buttons and keyboard shortcuts
- **Color Picker**: Color dialog with current color preview
- **Filled Shapes Toggle**: Draw filled or outlined rectangles and circles (B key)
- **Zoom Level Display**: Real-time zoom percentage indicator
- **Cursor Position**: Live X/Y coordinate display
- **Undo/Redo**: Configurable history (Tools → History Settings): by default the last 100 steps, within a 256 MiB memory budget for captured pixels and deleted objects; the oldest steps are dropped first and the latest step always stays undoable. History is not stored in saved files
- **Clear Canvas**: Removes every object on unlocked layers after a confirmation; it is one undo step, so `Ctrl+Z` brings everything back

### Layer System
- **Layer Panel**: Dockable panel for layer management
- **Vector and Raster Layers**: Vector layers hold editable objects; raster (pixel) layers (Layer → New Raster Layer) store pixels in tiles, so the Pen and Highlighter paint pixels there and the Pixel Eraser removes them. Both kinds live in one document and stay editable
- **Blend Modes**: Normal, Multiply, Screen, Overlay and more, applied identically on screen and in bitmap exports
- **Add/Delete Layers**: Create new layers or remove existing ones
- **Layer Visibility**: Toggle eye icon to show/hide layers
- **Layer Lock**: Lock layers to prevent edits
- **Layer Opacity**: Adjust individual layer transparency
- **Layer Ordering**: Move layers up/down in the stack
- **Duplicate Layers**: Create copies of existing layers
- **Merge Down**: Merge a layer with the one below it (both must be visible); undoable
- **Flatten**: Merge all visible layers into one; hidden layers are kept as they are; undoable

### File Operations
- **New Canvas**: One dialog for size and background colour; remembers your last choice
- **Open**: projects, SVG and pictures (PNG, JPEG, BMP, GIF, ...); a picture starts a new document at its size
- **Open PDF**: Load PDF documents for annotation (requires Qt PDF module)
- **Insert Image** (`Ctrl+Shift+I`, or drag files onto the canvas): adds a picture to the current drawing
- **Save / Save As** (`Ctrl+S` / `Ctrl+Shift+S`): Writes the editable native project (`.fspd`): layers, vector objects, text and raster pixels. Saves are atomic and verified: a failed save leaves the previous file untouched and the document marked as modified. See [docs/FILE_FORMAT.md](docs/FILE_FORMAT.md)
- **Export** (File → Export): SVG and PDF keep vector geometry and embed raster content; PNG, JPEG, WebP, TIFF and BMP are flattened composites. Exports never mark the document as saved. See [docs/EXPORT.md](docs/EXPORT.md) for what each format keeps
- **Crash Recovery**: Auto-save keeps an editable project snapshot per document; after a crash you can recover, discard or decide later, and the original file is never overwritten without you saving (Tools → Auto-Save Interval sets how often, 1-60 minutes; default 5)
- **Export Selection**: Right-click on selected items to export in SVG, PNG, or JPG formats
- **Export Annotated PDF**: Save annotated PDF documents to new files
- **Clear Canvas**: Remove all unlocked objects (undoable); layers and the base image stay

### Edit Operations
- **Copy/Cut/Paste**: Clipboard support for items
- **Duplicate**: Duplicate selected items (Ctrl+D)
- **Delete**: Remove selected items
- **Select All**: Select all canvas items
- **Context Menu Export**: Right-click on selected items to export as SVG, PNG, or JPG

## Keyboard Shortcuts

| Category | Shortcut | Action |
|----------|----------|--------|
| **Tools** | `P` | Pen tool |
| | `E` | Object Eraser (delete whole objects) |
| | `Shift+E` | Pixel Eraser (erase raster pixels) |
| | `T` | Text tool |
| | `M` | Mermaid diagram tool |
| | `F` | Fill tool |
| | `Q` | Color select tool |
| | `L` | Line tool |
| | `A` | Arrow tool |
| | `Shift+A` | Curved arrow tool |
| | `R` | Rectangle tool |
| | `D` | Diamond tool |
| | `C` | Circle tool |
| | `S` | Selection tool |
| | `X` / `Shift+X` | Select an area (box / freehand) |
| | `H` | Pan/Hand tool |
| **View** | `G` | Toggle grid |
| | `B` | Toggle filled shapes |
| | `+` / `=` | Zoom in |
| | `-` | Zoom out |
| | `0` | Reset zoom (1:1) |
| | `Shift+1` | Zoom to fit the drawing |
| | Middle-drag / `Space`+drag | Pan with any tool |
| | `Shift+Scroll` | Pan horizontally |
| | `Ctrl+Scroll` | Zoom with mouse |
| **Brush** | `[` | Decrease brush size |
| | `]` | Increase brush size |
| **File** | `Ctrl+S` | Save project |
| | `Ctrl+Shift+S` | Save project as |
| | `Ctrl+E` | Export (image, SVG, PDF) |
| | `Ctrl+Shift+I` | Insert an image |
| **Edit** | `Ctrl+Z` | Undo |
| | `Ctrl+Y` | Redo |
| | `Ctrl+C` | Copy |
| | `Ctrl+Shift+C` | Copy the drawing or area as a picture |
| | `Ctrl+X` | Cut |
| | `Ctrl+V` | Paste |
| | `Ctrl+D` | Duplicate |
| | `Ctrl+Shift+J` | Extract color selection to new layer |
| | `Ctrl+Alt+S` | Resize selected elements |
| | `Ctrl+Alt+C` | Resize canvas |
| | `Ctrl+Shift+N` | New vector layer |
| | `Ctrl+A` | Select all |
| | `Delete` | Delete selected |
| | Arrows / `Shift`+Arrows | Move selection by 1 / 5 |
| | `Shift+H` / `Shift+V` | Flip horizontal / vertical |
| | `Alt`+drag | Duplicate the selection |
| | `Ctrl+]` / `Ctrl+[` | Bring forward / send backward |
| | `Ctrl+Shift+]` / `Ctrl+Shift+[` | Bring to front / send to back |
| **File** | `Ctrl+N` | New canvas |
| | `Ctrl+O` | Open project, image or SVG |
| | `Ctrl+Shift+O` | Open PDF |
| | `Ctrl+S` | Save |
| | `Esc` | Cancel the current drag or path / deselect |
| | `Ctrl+Q` | Exit |
| **PDF Navigation** | `Page Down` | Next page |
| | `Page Up` | Previous page |
| | `Home` | First page |
| | `End` | Last page |

## Architecture

The application uses a Model-View architecture:
- **Canvas**: QGraphicsView-based drawing surface with scene management
- **ToolPanel**: Modular toolbar with signal/slot-based tool switching  
- **LayerManager**: Centralized layer management
- **LayerPanel**: Dockable widget for layer manipulation
- **Action System**: Undo/redo stack with polymorphic action classes
- **Tool System**: Extensible tool architecture with base Tool class
- **PdfViewer**: PDF viewing and annotation widget using Qt PDF module
- **PdfDocument**: PDF document loading with page caching
- **PdfOverlayManager**: Per-page overlay management for annotations
- Built with C++17 features

## Usage

1. **Launch the Application**

```bash
./FullScreen-Pencil-Draw
```

You can also launch the application by double-clicking the `FullScreen-Pencil-Draw` executable in the build directory.

2. **Select a Tool**

Use the toolbar or keyboard shortcuts to select drawing tools, the Object or Pixel Eraser, or other functions.

3. **Draw on the Canvas**

Click and drag your mouse (or use a stylus) on the canvas to draw. Change the color and size of your selected tool from the toolbar to customize your drawing.

4. **Undo and Redo Actions**

If you make a mistake, use the Undo button or Ctrl+Z to revert the last action. Use Redo or Ctrl+Y to reapply it.

5. **Save Your Artwork**

Use Ctrl+S to save an editable project (`.fspd`); the first save asks where. To share a picture, use File → Export and choose SVG, PDF, PNG, JPEG, WebP, TIFF or BMP.

6. **Import Images**

Drag an image file from your file system onto the canvas, or use File → Insert Image. It is scaled to fit if it is larger than the page (its pixels are kept) and arrives selected, so it can be moved and resized at once. Onto an empty canvas, it becomes the page.

## Building the Application

### Prerequisites

- C++ compiler with C++17 support (GCC 7+, Clang 5+, MSVC 2017+)
- CMake version 3.16 or higher
- Qt6 base development packages and tools
- OpenGL development libraries
- Xvfb (optional, for running GUI applications in a headless environment)

### Build Steps

1. **Clone the Repository**

```bash
git clone https://github.com/djeada/FullScreen-Pencil-Draw.git
cd FullScreen-Pencil-Draw
```

2. **Install Dependencies**

On Ubuntu/Debian:
```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake qt6-base-dev qt6-tools-dev qt6-tools-dev-tools qt6-svg-dev qt6-pdf-dev libgl1-mesa-dev xvfb
```

**Optional: For high-quality LaTeX math rendering, install Qt WebEngine:**
```bash
sudo apt-get install -y qt6-webengine-dev
```

Refer to the official Qt documentation for installation instructions on other operating systems.

3. **Create a Build Directory**

```bash
mkdir build
cd build
```

4. **Configure with CMake**

```bash
cmake -DCMAKE_BUILD_TYPE=Release ..
```

5. **Build the Application**

```bash
make -j$(nproc)
```

The `-j$(nproc)` flag enables parallel compilation using all available CPU cores.

6. **Run the Application**

```bash
./FullScreen-Pencil-Draw
```

You can also double-click the executable in the `build` directory.

### Running the Tests

Tests are built when `BUILD_TESTING` is on and run headless (no display
needed); CI runs the same commands on every pull request:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

`make test` does the same through the top-level Makefile. Run one suite
directly for more detail, e.g. `./build/tests/test_document_integrity`
(native round trips, atomic saves, crash recovery and export fidelity).

## Troubleshooting

If you encounter issues while building or running the application:

- Ensure all required dependencies are installed and up to date
- Verify Qt6 is correctly installed and accessible by CMake
- Check the output logs for error messages that can guide you in resolving issues
- Open an issue on the [GitHub repository](https://github.com/djeada/FullScreen-Pencil-Draw/issues) with details about the problem

## Contributing

Contributions are welcome. If you have suggestions, improvements, or bug fixes, open an issue or submit a pull request.

### How to Contribute

1. Fork the repository
2. Create a new branch: `git checkout -b feature/YourFeatureName`
3. Make your changes
4. Commit your changes: `git commit -m "Add Your Feature Description"`
5. Push to your fork: `git push origin feature/YourFeatureName`
6. Open a pull request

## License

This project is licensed under the MIT License. See the [LICENSE](LICENSE) file for details.

### Third-Party Licenses

This application uses the [Qt framework](https://www.qt.io/) under the [GNU Lesser General Public License (LGPL) v3](https://www.gnu.org/licenses/lgpl-3.0.html).

- **Qt Source Code**: Available at [https://code.qt.io/](https://code.qt.io/) or [https://download.qt.io/](https://download.qt.io/)
- **Qt License**: [LGPL v3](https://www.gnu.org/licenses/lgpl-3.0.html)
- Qt is dynamically linked, allowing you to replace the Qt libraries with your own modified versions as permitted by the LGPL.

The bundled KaTeX library is licensed under the MIT License. The bundled Mermaid library is licensed under the MIT License.

## Contact

For questions or feedback, use [GitHub Issues](https://github.com/djeada/FullScreen-Pencil-Draw/issues).
