# The CuBit browser window (WEB-006 phase c)

Ladybird's UI process for CuBit: a Hub client in a CuBit.UI toolkit window.
Upstream's own UI (UI/Qt) is not used; Ladybird is built unmodified.

| Part | What it is |
| --- | --- |
| `core/` (C++) | The Hub client. It starts the Hub, makes views, keeps their state and the Compositor's backing stores, sends input, and follows each input to the present that shows it. The window drives it through `cubit_browser.h`, plain C. |
| `app/` (Ada) | The window: tabs, location field, back/forward/reload/stop, a loading strip, a context menu, tooltips and a status line, all toolkit widgets and all keycaps from one keymap (`browser_commands`). The page is copied in only where it changed. |
| `host/` | Linux-hosted builds: an SDL window and a scripted headless run. These are demonstrations, not CuBit integration. |
| `tests/hub_smoke.cpp` | The core alone, headless. |

## Hosted build and run (Linux)

This uses Ladybird's CI image plus GNAT 16 and SDL2 (`host/Dockerfile`). The build runs
against a Ladybird build tree of the pinned revision (`UPSTREAM`) and a CuBit checkout that
has the hosted fonts library (`make -C userspace/rust fonts-host`). WORKSPACE is mounted at
/w, and `/w/src/Build/release` is the Ladybird build tree.

```sh
host/in-image.sh WORKSPACE bash /w/PORT/scripts/build-frontend.sh \
    --ladybird-build /w/src/Build/release --cubit /w/CUBIT --out /w/BUILD
host/in-image.sh WORKSPACE bash /w/PORT/frontend/host/scripted-run.sh \
    /w/BUILD /w/src/Build/release /w/SHOTS https://github.com https://en.wikipedia.org/wiki/Main_Page https://www.bbc.com/news
```

The scripted run drives the window through its own input:
- it loads three pages (the second with Ctrl+T, typing and Enter; the third with Ctrl+L in that tab);
- it scrolls each page by wheel notches, sent at random phases of the frame grid;
- it opens and closes the context menu, and switches tabs.

It checks each step, saves the window as PNG, and prints each stage of input-to-present latency
(`LATENCY ...`, plus a CSV of every input). It exits 0 when every check passed.

`BUILD/browser_window --hub HUB --theme THEME [--dark] [--fps N] [URL]` is the interactive window.

## Build ways

`CMakeLists.txt` builds the core in either of two ways:
- standalone, against an existing Ladybird tree, whose compile options and libraries come from
  `cmake/ladybird-tree.py`;
- as a subdirectory of the port's Qt-free Ladybird project, using its targets.

The window's Ada builds with gprbuild hosted. On CuBit it builds as a CuBit component (c2).
