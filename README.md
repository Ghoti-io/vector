# Ghoti.io Vector

Read SVG drawings and turn them into something a program can draw. Vector reads the
file, works out its styles, and gives you a list of shapes, text and images in
drawing order. A renderer then draws that list into an image, or your own code
can use it for something else.

It is written in C17, works from C++, and is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

**Contents:** [A first look](#a-first-look) · [Get it](#get-it) · [What's in the box](#whats-in-the-box) · [More examples](#more-examples) · [Good to know](#good-to-know) · [Learn more](#learn-more) · [Platforms](#platforms-and-status) · [Working on Vector](#working-on-vector)

## A first look

This program, `circle.c`, reads a small SVG and draws it with
[Shape CPU](https://github.com/Ghoti-io/shape-cpu), the suite's software renderer:

```c
#include <ghoti.io/shape-cpu/shape-cpu.h>
#include <ghoti.io/vector/vector.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  const char * svg =
      "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='12'>"
      "<circle cx='12' cy='6' r='5.5'/>"
      "</svg>";

  GVEC_Stream * stream = NULL;
  GVEC_Doc * drawing = NULL;
  GVEC_Diagnostics notes;
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  GIMG_Raster * image = NULL;
  GSHSCENE_Sink * renderer = NULL;
  GSHSCENE_Report * report = NULL;
  int status = 1;
  gvec_diagnostics_init(&notes, NULL);

  // 1. Read the SVG.
  if (gvec_stream_create_memory(svg, strlen(svg), &stream) != GVEC_OK
      || gvec_doc_load(stream, NULL, &notes, &drawing) != GVEC_OK) {
    goto done;
  }

  // 2. Turn it into a list of things to draw.
  GVEC_Lower_Options options = {0};
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK
      || gshscene_list_create(NULL, NULL, store, &list) != GSHSCENE_OK) {
    goto done;
  }
  options.store = store;
  if (gvec_doc_lower_list(drawing, &options, list, &notes) != GVEC_OK
      || gshscene_list_close(list) != GSHSCENE_OK) {
    goto done;
  }

  // 3. Draw the list into an image.
  GIMG_Pixel_Format format = GIMG_PIXEL_RGBA8;
  GSHSCENE_Target target = {0};
  target.kind = GSHSCENE_TARGET_RASTER;
  if (gimg_raster_create(24, 12, &format, GIMG_RASTER_OWNED, NULL, 0, &image)
          != GIMG_OK
      || gshcpu_sink_create(NULL, NULL, NULL, &renderer) != GSHCPU_OK
      || gshscene_report_create(NULL, NULL, &report) != GSHSCENE_OK) {
    goto done;
  }
  target.surface = image;
  GSHSCENE_Render_Request request = {0};
  request.list = list;
  request.target = &target;
  request.report = report;
  if (gshscene_sink_render(renderer, &request) != GSHSCENE_OK) {
    goto done;
  }

  // Show the image as text: the fourth byte of a pixel is its opacity.
  const unsigned char * pixels = gimg_raster_pixels_const(image);
  for (size_t y = 0; y < 12; y++) {
    const unsigned char * row = pixels + y * gimg_raster_stride_bytes(image);
    for (size_t x = 0; x < 24; x++) {
      putchar(row[x * 4 + 3] >= 128 ? '#' : '.');
    }
    putchar('\n');
  }
  status = 0;

done:
  for (size_t i = 0; i < notes.count; i++) {
    fprintf(stderr, "line %zu: %s\n", notes.items[i].line,
        notes.items[i].message);
  }
  gshscene_report_destroy(report);
  gshscene_sink_destroy(renderer);
  gimg_raster_destroy(image);
  gshscene_list_destroy(list);
  gshscene_store_destroy(store);
  gvec_doc_free(drawing);
  gvec_diagnostics_destroy(&notes);
  gvec_stream_destroy(stream);
  return status;
}
```

It prints:

```
........................
.........######.........
........########........
.......##########.......
.......##########.......
.......##########.......
.......##########.......
.......##########.......
.......##########.......
........########........
.........######.........
........................
```

To read a file instead, use `gvec_stream_create_file("drawing.svg", &stream)`.
To choose the size of the image, ask `gvec_doc_size()` how big the drawing is.

## Get it

Vector comes with the Ghoti.io suite. Follow the
[suite's instructions](https://github.com/Ghoti-io/suite) to build and install
the libraries, then compile your program with:

```bash
cc -o circle circle.c $(pkg-config --cflags --libs ghoti.io-vector-0 ghoti.io-shape-cpu-0)
```

Only a program that draws needs `ghoti.io-shape-cpu-0`. The suite's "Use a library in
your program" section covers the setup this command needs.

## What's in the box

`#include <ghoti.io/vector/vector.h>` brings in everything.

| I want to... | Header | Start with |
| --- | --- | --- |
| Open a file or a block of memory | [`stream.h`](include/ghoti.io/vector/stream.h) | `gvec_stream_create_file()`, `gvec_stream_create_memory()` |
| Read an SVG | [`codec.h`](include/ghoti.io/vector/codec.h) | `gvec_doc_load()` |
| Read an `svg` element inside an HTML page | [`codec.h`](include/ghoti.io/vector/codec.h) | `gvec_doc_load_tree()` |
| See what was wrong with a file | [`core.h`](include/ghoti.io/vector/core.h) | `GVEC_Diagnostics` |
| Turn it into a list to draw | [`lower.h`](include/ghoti.io/vector/lower.h) | `gvec_doc_lower_list()` |
| Put it in a scene you keep and update | [`lower.h`](include/ghoti.io/vector/lower.h) | `gvec_doc_lower_edit()` |
| Supply fonts for text | [`fonts.h`](include/ghoti.io/vector/fonts.h) | `gvec_fonts_new()` |
| Look at elements and attributes | [`svg.h`](include/ghoti.io/vector/svg.h) | `gvec_svg_document()`, `gvec_svg_root()` |
| Find the final style of an element | [`style.h`](include/ghoti.io/vector/style.h) | `gvec_svg_get()` |
| Cap the work a file may cause | [`core.h`](include/ghoti.io/vector/core.h) | `gvec_limits_default()` |

The functions say "lower" where this page says "turn into a list to draw".

## More examples

- [`load.c`](examples/load.c) reads a file and prints every message about it.
- [`lower.c`](examples/lower.c) finds which elements could not be drawn, and on which lines they are.
- [`style.c`](examples/style.c) reads elements and their styles.

## Good to know

- **Always read the messages.** An element that cannot be drawn is left out whole, and a
  message gives its name, its line and the reason. The call still returns
  `GVEC_OK`. [Refusals](documentation/refusals.md) lists the reasons.
- **Text needs fonts.** Set `options.fonts`. Without it, text is left out and reported.
- **Vector never goes online.** Images inside the file as `data:` URLs work as they are.
  For image files, set `options.image_root` to the folder they may be read from.
  For anything else, give it a `resolver` function that returns the bytes.
- **Animation is off by default.** To draw one moment of an animated file, set
  the `GVEC_LOWER_ANIMATED` flag and `options.animation_time_ms`. Scripts never run.
- **HTML inside an SVG** (`foreignObject`) is drawn only if you supply a `foreign`
  function that draws it. [Layout Paint](https://github.com/Ghoti-io/layout-paint) can help there.
- **Compressed files just work.** A `.svgz` file is recognized by its contents.
- **Threads:** use a document from one thread at a time.

## Learn more

- [SVG](documentation/formats/svg.md) lists the choices made where the standard leaves room.
- [Elements](documentation/elements.md) and [properties](documentation/properties.md) say how each one is read.
- [Conformance](documentation/conformance.md) explains how the drawings are checked, and the results.
- [Design](documentation/design.md) covers the inner workings.

For the full reference, run `make docs` and open `docs/html/index.html`.

## Platforms and status

Vector has not had its first release, so its API can still change.

SVG is the only format it reads, and it does not write SVG. It draws shapes, strokes,
markers, gradients, patterns, text, images, clips, masks, filters and animations at a
given time. It does not draw `audio`, `video`, `canvas` or `iframe`.

| Platform | State |
| --- | --- |
| Linux | The main platform, tested with every change |
| Windows | Built with MinGW and tested under Wine, less often than Linux |
| macOS | Has build support, but no confirmed test results |

## Working on Vector

Vector needs these libraries, which the suite installs for you:

- [CUtil](https://github.com/Ghoti-io/cutil), [Math](https://github.com/Ghoti-io/math) and [Unicode](https://github.com/Ghoti-io/unicode) for the basics
- [Markup](https://github.com/Ghoti-io/markup) for XML and CSS, and [Compress](https://github.com/Ghoti-io/compress) for `.svgz`
- [Font](https://github.com/Ghoti-io/font) and [Layout Inline](https://github.com/Ghoti-io/layout-inline) for text
- [Shape Scene](https://github.com/Ghoti-io/shape-scene) and [Shape Geometry](https://github.com/Ghoti-io/shape-geometry) for the list it writes
- [Image](https://github.com/Ghoti-io/image) and [Color](https://github.com/Ghoti-io/color) for pictures and colors

The tests also use [Shape CPU](https://github.com/Ghoti-io/shape-cpu)
and [GoogleTest](https://github.com/google/googletest). The fuzzers need Clang.

From the directory that holds `suite/` and `libs/`, after a local install:

```bash
export PKG_CONFIG_PATH="$PWD/.local/share/pkgconfig"
make -C libs/vector test PREFIX="$PWD/.local"
```

| Command | What it does |
| --- | --- |
| `make test` | Runs the tests. Checks that need downloaded data say so when they are skipped |
| `make test-asan` | Runs them with memory and undefined-behavior checks |
| `make run-examples` | Builds and runs the programs in `examples/` |
| `make conformance` | Downloads a large set of SVG files and scores the drawings |
| `make fuzz` | Builds and runs the fuzzers |
| `make help` | Lists everything else |

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER) for the license, and
[COPYING](COPYING) for the GPL text it is written as additional permissions
on top of.

Contributions are not being accepted at this time; see
[CONTRIBUTING.md](CONTRIBUTING.md) for what is useful instead.
