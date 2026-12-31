# Drawing with an AI assistant

The app is also a [Model Context Protocol](https://modelcontextprotocol.io)
(MCP) server. An assistant that speaks MCP, such as Claude Code, can use it to
make diagrams, mark up pictures and export the result, or to work on the
drawing you have open.

## Connect

**Help > Connect an AI Assistant** in the app shows these with the right path
filled in.

Claude Code:

```bash
claude mcp add pencil-draw -- /path/to/FullScreen-Pencil-Draw --mcp
```

Other clients, in their list of MCP servers:

```json
{
  "mcpServers": {
    "pencil-draw": {
      "command": "/path/to/FullScreen-Pencil-Draw",
      "args": ["--mcp"]
    }
  }
}
```

The client starts the program itself. It opens no window and, on Linux, needs
no display.

Then ask for something:

> Draw how a request passes through our services and save it as docs/flow.svg.

> Open ~/shot.png, pixelate the email address and circle the Save button.

> Tidy up the diagram I have open and make the databases blue.

> Sketch how our login works, as if drawn by hand, and export it as a video in
> which it draws itself. The database should appear after four seconds.

## Your open drawing

By default an assistant works on drawings of its own, which nobody sees until
they are saved. To let it use the drawing in the app's window, turn on
**Help > Let AI Assistants Draw Here**. It is off until you do, the status bar
says so while it is on, and the choice is remembered.

- Each request is one step: `Ctrl+Z` takes it back.
- An assistant can undo its own steps, not yours.
- It waits while you are drawing, typing or have a dialog open.
- It cannot open another file in your window, or close it. When it saves, it
  writes a copy, unless it is told to replace the file you have open.

The connection is a local socket that only your user account can open. Nothing
goes over the network. What the assistant sees of a drawing does go to the
service that runs the assistant.

## Tools

| Tool | |
|---|---|
| `new_drawing`, `open_drawing`, `list_drawings`, `close_drawing` | Handles for drawings. The handle `window` is the drawing open in the app |
| `save_drawing` | Save as `.fspd`, or export to PNG, JPEG, WebP, TIFF, BMP, PDF or SVG. Replaces a file only if told to |
| `export_animation` | A video (MP4, WebM or GIF) in which the drawing draws itself, with the timing you give. WebM keeps a transparent background. Needs [ffmpeg](https://ffmpeg.org) |
| `describe_drawing` | The objects with their ids, places, texts and connections |
| `view_drawing` | A picture of the drawing or a part of it |
| `draw` | Rectangles, ellipses, diamonds, polygons, lines, arrows, curves, text, pictures and symbols |
| `draw_diagram` | Boxes and arrows from a list of nodes and edges, laid out automatically |
| `edit_objects`, `delete_objects` | Move, resize, restyle, rename, reconnect or delete |
| `arrange_objects` | Align, space out, stack, group, or tidy a whole diagram |
| `edit_area` | Pixelate, blur or crop |
| `undo`, `redo` | |
| `list_symbols` | The shape libraries |

Shapes, lines and arrows can look drawn by hand (`sketch`), with a fill that is
laid on like pencil shading (`fill_style: hatched`). They keep their exact place
and size, so labels, arrows and later edits work as for any other shape. Text
can use any installed font.

The files the tools read and write are whatever paths the assistant names, with
your permissions. Most clients ask before a tool is used.

Replies to `draw`, `draw_diagram`, `edit_objects`, `describe_drawing` and
`save_drawing` list `problems` when words overlap other words, cross the edge
of a shape or a line, or something leaves the page. A rectangle, ellipse or
diamond too small for its label is made larger, and `notes` says so.

## For developers

The code is in `src/mcp`:

- `mcp_server` is the protocol: the stateless 2026-07-28 revision and the
  earlier ones that begin with `initialize`.
- `drawing_tools` does the work, on any `Canvas`. The tools and their argument
  schemas are in `resources/mcp_tools.json`; arguments are checked against the
  same schemas that clients are shown.
- `assistant_host` keeps the drawings behind the handles and runs the loop on
  standard input and output.
- `window_link` connects the server process to the running app.

What counts as a layout problem is in `layout_check`.

The hand-drawn look is in `src/core/sketch_look`, and the videos are made by
`src/core/animation_exporter` with `src/widgets/partial_painting`.

To try it by hand:

```bash
echo '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"me","version":"1"}}}' \
  | ./build/FullScreen-Pencil-Draw --mcp
```
