# lvdHarness

Open-source desktop CAD for cable harness design. It takes a harness from the netlist to everything needed to
build it: bill of materials, drawings, formboard, labels, cut list and a 3D model routed in the
mechanical assembly and exported as STEP.

Windows and Linux. No server, no account, no network access: your designs stay on your disk as plain text files
that work well with git.

![lvdHarness: netlist stage](docs/manual/images/netlist.png)

## Status

Version 0.4.0: milestone **M3 (3D routing and STEP)** with part of M4 brought forward (backshells, flat cable,
SCSI, M8/M12 and other generic parts), the connection list workbook and the optional AI assistant. Milestones M1 to
M3 are implemented and checked against a set of real harnesses drawn by hand (flat, twisted pair, serial and power
cables); their exit tests with the users are still to be done.

## Features

- **Netlist.**
  - Connectors from the library, drawn with every cavity.
  - Wires drawn by dragging from pin to pin, and wire tables in sync with the canvas (copy/paste with
    spreadsheets).
  - Cables, twisted pairs, shields with drain wires and their terminations, nested cables, splices, terminals and
    inline components.
  - Flat (ribbon) cables terminated in one step on IDC connectors, also with connectors along the cable.
  - Differential pairs suggested from signal names; naming rules.
  - Wire list import and export (CSV, Excel), and the connection list workbook for the customer (header with the
    change history, connector list with backshells, notes, connections pin to pin with pair polarity and nets).
- **Part library.**
  - Built-in families as generators: D-Sub (standard, high density and IDC, per MIL-DTL-24308), MIL-DTL-38999
    Series III/IV (91 insert arrangements from MIL-STD-1560C), M22759/32 wire, M27500 cable.
  - Generic default parts (`GEN-`): D-Sub and SCSI backshells, IDC connectors, flat and multi-core cables, SCSI,
    M8/M12, ferrules, ring and fork terminals, a generic connector and a generic wire (AWG or mm²).
  - Contacts, coverings, ties and routing aids.
  - Shared company libraries and per-project libraries.
  - A part editor to create connectors, contacts, wires and cables with your own internal part numbers.
- **Layout.**
  - True-scale topology with branch points, fixed or free segment lengths, and wire lengths that follow the route.
  - Estimated bundle diameters.
  - Heat-shrink sleeves, braids and ties placed by dragging.
- **3D route.**
  - STEP mechanical context.
  - Four-view route editor with control points, bends at the minimum bend radius (tight bends in red), the bundle
    through the clamps and straight out of connectors and backshells, and snapping to holes and faces.
  - Flat cables as bands, with folds.
  - Connector bodies, routing aids (clamps, tie bases, grommets), and interference with the context.
  - STEP AP242 export of bundles (or individual wires), coverings and connectors.
- **Formboard.** Full-scale board with pegs, holders, covering and tie marks; tiled 1:1 PDF, DXF, peg list.
- **Labels.** Wire markers and connector flags from templates, identification labels, Code 128 / QR / Data Matrix,
  printer data and label sheets.
- **Drawings.** Wiring diagram, wire list, assembly drawing with BOM balloons and face views, cut list, pin-outs;
  PDF and DXF.
- **BOM.**
  - Derived from the harness, with scrap and rounding.
  - Templates, internal part numbers, status and alternates.
  - Project BOM with quantities per harness.
  - CSV, Excel and JSON export.
- **Checks.** Gauge against contacts, wires per contact, missing cavities and contacts, mating with unit connectors,
  bundle against backshells and coverings, bend radius, part status, with waivers.
- **Projects.** Several harnesses, units with their connectors, system view, revision compare by persistent
  identity, undo/redo everywhere.
- **Command line.** `lvdharness-cli` for checks, BOM, tables, STEP export and scripts, for use in CI.
- **Lua scripting** in a sandbox.
- **AI assistant (optional).** A chat panel that lets an agent tool you installed (Claude Code, Codex) read and edit
  the open harness through lvdHarness tools; lvdHarness itself still opens no network connection.
- **Languages.** English and Italian.

<table><tr>
<td><img src="docs/manual/images/layout.png" alt="Layout stage" width="400"></td>
<td><img src="docs/manual/images/route3d.png" alt="3D route stage" width="400"></td>
</tr><tr>
<td><img src="docs/manual/images/part-editor-connector.png" alt="Part editor" width="400"></td>
<td><img src="docs/manual/images/sheet-assembly.png" alt="Assembly drawing" width="400"></td>
</tr></table>

## Documentation

- **User manual:** [docs/manual/user-manual.md](docs/manual/user-manual.md)
- **Examples:** [examples/](examples/README.md). Three projects: a DB9 cable, shielded sensors, and a multi-head
  D38999 harness with a curved layout.
- Project file format: [docs/formats/native.md](docs/formats/native.md)
- Library format, generators and user libraries: [docs/formats/library.md](docs/formats/library.md)
- Lua API: [docs/api/lua-reference.md](docs/api/lua-reference.md)

## Installing

Windows builds come as an installer (`lvdharness-<version>-setup-x64.exe`) and as a portable zip that keeps its
settings in its own folder. Both include the built-in library and a sample project (`samples/demo/demo.lvdhp`).
To build them yourself, see *Release* below.

## Building

Requirements: CMake 3.25+, Ninja, a C++23 compiler (MSVC 2022 17.10+, GCC 14, Clang 18), Qt 6 and
[vcpkg](https://github.com/microsoft/vcpkg) with `VCPKG_ROOT` set. vcpkg brings the other dependencies, including
OpenCASCADE.

Windows, from a Visual Studio 2022 developer prompt:

```bat
set VCPKG_ROOT=D:\path\to\vcpkg
cmake --preset windows-debug -DCMAKE_PREFIX_PATH=C:/Qt/6.11.1/msvc2022_64
cmake --build --preset windows-debug
ctest --preset windows-debug
```

Linux: the same with the `linux-debug` preset.

GUI tests run offscreen. The screenshots of the user manual are produced by one of them, which needs a real display
for the 3D view:

```bat
set LVDH_MANUAL_SHOTS=docs\manual\images
lvdharness_ui_tests --gtest_filter=MANUAL.Screenshots
```

### Release

```powershell
tools/update_translations.ps1 -FailOnUnfinished
reuse lint
tools/build_installer.ps1      # clean Release build, Inno Setup installer, install smoke test
tools/build_portable.ps1       # portable zip with smoke test (-BuildDir reuses a Release build)
```

## Command line

```sh
lvdharness-cli new MyProject MyProject              # project with one empty harness
lvdharness-cli check MyProject/MyProject.lvdhp      # validate files and part references
lvdharness-cli bom harness.lvdhw --out bom.xlsx     # derived BOM
lvdharness-cli cutlist harness.lvdhw --out cut.csv  # cut list (also wirelist, pinout)
lvdharness-cli connlist harness.lvdhw --out W1.xlsx # connection list workbook
lvdharness-cli drawing MyProject/MyProject.lvdhp --out sheets/   # drawing sheets of every harness (PDF, SVG, DXF, PNG)
lvdharness-cli step harness.lvdhw out.step --with-context
lvdharness-cli diff old.lvdhw new.lvdhw             # revision compare
lvdharness-cli lib show DE-9P                       # resolve a part
lvdharness-cli lib test                             # library self test
lvdharness-cli script --eval "lvd.version()"
lvdharness-cli mcp MyProject/MyProject.lvdhp        # MCP server for AI agents (Claude Code, Codex...)
```

`lvdharness-cli` without arguments lists every command.

## Contributing

Rules of the code base:

- every source file carries an SPDX header and `reuse lint` must pass;
- the core has no Qt or OpenCASCADE;
- files are canonical and objects are referenced by persistent id;
- every input is treated as hostile.

Requirements have identifiers (`NET-03`, `LIB-12`...) that are cited in code, tests and commits.

## Dependencies

| Dependency | Licence | Use |
|---|---|---|
| Qt 6 | LGPL-3.0, dynamically linked | user interface |
| Qt Svg | LGPL-3.0, dynamically linked | SVG export of the drawing sheets |
| Qt Network (`QLocalServer` only) | LGPL-3.0, dynamically linked | local socket of the AI assistant (AI-06); no TCP, no internet |
| Qt GuiPrivate (QRhi) | LGPL-3.0, dynamically linked | 3D view (from lvdCAD `render/`) |
| Qt Shader Tools `qsb`, Qt Linguist `lrelease` (build time only, not shipped) | GPL-3.0 with Qt GPL Exception 1.0 (their output is not covered) | shader and translation compilation |
| OpenCASCADE 8.0 | LGPL-2.1 with exception, dynamically linked | 3D geometry, STEP import/export |
| FreeType, zlib, libpng, bzip2, brotli (brought by OpenCASCADE) | FTL (FreeType), Zlib, libpng, bzip2, MIT | font and image support inside OpenCASCADE |
| fmt | MIT | formatting |
| spdlog | MIT | logging |
| Lua 5.4.8 (overlay port with sandbox patches) | MIT | scripting, library generators |
| zxing-cpp 2.3 (vcpkg `nu-book-zxing-cpp`, static) | Apache-2.0 | barcode encoding for labels: Code 128, QR, Data Matrix (LBL-03) |
| GoogleTest | BSD-3-Clause | tests only |

GPL-only Qt modules and GPL code are not used.

## Licence

Apache-2.0, see [LICENSE](LICENSE). Copyright 2026 LVD Systems S.r.l. and contributors.
