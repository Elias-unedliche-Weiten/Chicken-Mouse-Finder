# Mouse Finder Chicken

A 3D chicken that lives on your desktop and helps you find your mouse pointer.
It runs on Windows and macOS, works completely offline and needs no installation.

![The chicken pecking, leading the mouse, gliding and growing](docs/demo.gif)

*Rendered with the simulator in `tools/`.*

## What it does

| Your mouse | The chicken |
| --- | --- |
| stays still | pecks at the tip of the pointer, scratches the ground, looks around |
| moves slowly | runs ahead, turns around and waits for you |
| moves fast | chases the pointer, but has a top speed of its own |
| makes a big jump down | spreads its wings and glides down |
| is shaken | grows to three times its size, then shrinks back |

It also walks **on** things: words, buttons, file icons and window borders. When you quit, it says
goodbye and walks out of the top of the screen.

## Usage

**Windows 10/11:** double-click `Chicken.exe`. If SmartScreen shows a warning, choose
*More info > Run anyway*. The program is not signed with a paid certificate.

**macOS 11 or later (Apple silicon and Intel):** unzip and double-click `Chicken.app`. If macOS blocks it, go to
*System Settings > Privacy & Security* and choose *Open Anyway*. macOS then asks for the *Screen Recording*
permission. The chicken needs it to see the words and files it walks on. Restart the chicken after granting it.
Everything else works without it.

**Size and quitting:** click the chicken icon in the notification area (Windows) or the menu bar (macOS), or
simply start the program a second time to send the chicken home.

## Privacy

- No networking code, no telemetry, no analytics.
- No files are written.
- To find edges to walk on, the program looks at a small crop of the screen around the chicken. The crop only
  exists in memory and is overwritten right after it has been analysed.

## Building

You need [Zig](https://ziglang.org) and [rcodesign](https://crates.io/crates/apple-codesign)
(`cargo install apple-codesign`). Both targets are cross-compiled from Linux or macOS:

```sh
sh build.sh
```

The results are written to `dist/`.

## Source code

| File | Content |
| --- | --- |
| `src/model.c` | 3D model, feathers, lighting and software rasterizer |
| `src/behavior.c` | states, movement, gait and poses |
| `src/ground.c` | contrast detection that finds edges to walk on |
| `src/windows.c` | Windows layer (Win32) |
| `src/macos.c` | macOS layer (AppKit through the Objective-C runtime) |
| `tools/simulator.c` | runs the behavior on a still image with a scripted mouse, without a window |
| `tools/render_icon.c` | renders the application icon from the 3D model |

The program is written in C and uses no third-party libraries.

## Status

The Windows version has been tested under Wine. The macOS version has not been tested on a real Mac yet.
Bug reports are welcome.

## License

[MIT](LICENSE)
