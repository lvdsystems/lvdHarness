# lvdHarness native file format (harness version 3, project version 1)

Requirements: PRJ-01, PRJ-02, PRJ-03, PRJ-10, PRJ-11. Reader and writer: `src/core/harness_io.cpp`.
Sample: `tests/data/demo/`.

## Files

```
MyProject/
  MyProject.lvdhp          project file     "format": "lvdharness.project"
  harnesses/W1.lvdhw       one per harness  "format": "lvdharness.harness"
  libraries/               project library layer (part records and generators)
```

Both files are UTF-8 JSON. Every file starts with `"format"` and `"version"`.

## Text layout (diff-friendly)

The writer produces one canonical text for a given content, so saving an unchanged document gives
identical bytes and a git diff shows only what changed:

- keys in the fixed order listed below; optional keys are left out when empty or at their default;
- two-space indent, LF line endings, trailing newline, `.` decimal separator, shortest round-trip numbers;
- the root object is expanded; an array that holds objects is written one element per line;
- any other object or array stays on one line when it fits in 400 characters, otherwise it is expanded.

As a result each connector, wire, cable, node or segment is normally one line.
`lvdharness-cli resave <file>` rewrites a hand-edited file in canonical form; `--check` only reports.

## Identifiers and units

- `id`: persistent identifier, normally a lower-case UUID. Any string of 1 to 128 printable,
  non-space characters is accepted. Ids are unique within the file and never change (PRJ-02).
- Names (`refdes`, `name`) are attributes and can be renamed freely.
- Lengths are millimetres, impedance ohms.

## Project (`.lvdhp`)

| Key | Type | Notes |
|---|---|---|
| `format`, `version` | `"lvdharness.project"`, `1` | |
| `id`, `name`, `description` | string | `description` optional |
| `settings` | `{length_unit, gauge_display}` | display only: `"mm"`/`"in"`, `"awg"`/`"mm2"` |
| `libraries` | string[] | project library folders, relative to the project file |
| `units` | Unit[] | `{id, refdes, name?, connectors: [{id, refdes, part?, notes?, pins?}], notes?}`; `pins` (M2, optional): `[{cavity, signal}]`, the signals the unit has on its connector, compared with the harness by CHK-05 |
| `harnesses` | string[] | harness files, relative to the project file |

Absolute paths are rejected.

## Harness (`.lvdhw`)

Top-level keys, in order: `format`, `version`, `id`, `part_number`, `revision`, `title`, `author`?,
`status` (`draft`/`released`), `notes`?, `history`, `board`?, `context`?, `label_rules`?, `connectors`, `splices`, `terminals`, `components`?,
`cables`, `wires`, `nodes`, `segments`, `coverings`, `ties`?, `aids_3d`?, `labels`?, `items`, `sheet_layout`?, `waivers`?.

| Object | Keys (in order; `?` = optional) |
|---|---|
| history entry | `revision`, `date`?, `author`?, `description`? |
| context (3D stage, R3D-01) | `file` (STEP file, relative to the harness file, `/` separators), `sha256`? (content hash when linked, to find a moved file), `hidden`? and `transparent`? (component paths in the product tree, `Chassis/Bracket#2`: names joined by `/`, `#n` for the n-th of equally named siblings; sorted) |
| part reference | `library`? (generator id), `mpn` |
| connector | `id`, `refdes`, `part`?, `mate`? `{unit?, connector}`, `cavities`?, `accessories`? (part references), `diagram`? `{x, y}`, `notes`? |
| cavity setting | `cavity`, `contact`? (part reference), `treatment`? (`wired` default, `empty`, `plug`, `unwired_contact`), `name`? (pin name or function, NET-04), `direction`? (`passive` default, `in`, `out`, `inout`: the signal seen from the equipment), `notes`? |
| splice | `id`, `name`, `kind` (`inline`, `end`), `part`?, `diagram`?, `notes`? |
| terminal | `id`, `name`, `kind` (`ring`, `spade`, `ferrule`, `lug`, `flying_lead`, `other`), `part`?, `diagram`?, `notes`? |
| cable | `id`, `name`, `kind` (`multicore`, `twisted_pair`, `twisted_triple`, `twisted_quad`, `coax`, `twinax`, `quadrax`, `fibre`, `flat`), `part`?, `cores` (wire ids), `shield`? `{a, b}`, `impedance`?, `in`? (id of the outer cable it runs inside: with a part on an outer cable the BOM lists only that one, and the bundle counts its diameter once), `diagram_view`? (`compact` or `expanded`: the netlist drawing chosen by the user; absent: by core count), `notes`?, `stops`? (flat cable: connector ids from end A, at least two; the cores are conductor 1..n of span 1, then of span 2...) |
| shield end | `termination` (`floating`, `pigtail`, `solder_sleeve`, `band`), `to`? (endpoint), `diagram_path`? (bend points `[{x, y}]` of the drain line in the netlist diagram, at most 256; empty: automatic route) |
| wire | `id`, `name`, `kind`? (`copper` default, `fibre`), `from`?, `to`?, `part`?, `gauge`? (AWG, -3 = 4/0 to 40; a wire chosen by gauge before its part, NET-05), `color`?, `signal`?, `length`, `length_mode`? (`fixed` default, `auto`), `cable`? (owning cable id), `path`? (segment ids), `diagram_path`? (bend points `[{x, y}]` of the wire in the netlist diagram, at most 256; empty: automatic route), `notes`? |
| component (NET-12; written when there is one) | `id`, `name`, `kind` (`diode`, `resistor`, `fuse`, `other`), `part`?, `value`?, `diagram`?, `notes`? |
| endpoint | exactly one of `{connector, cavity}`, `{splice}`, `{terminal}`, `{component, pin}`; absent = open end. Component pins: `A` and `K` for a diode, `1` and `2` otherwise |
| node | `id`, `name`?, `kind` (`connector`, `splice`, `terminal`, `component`, `branch`), `ref`? (connector/splice/terminal/component id), `position`?, `position_3d`? `{x, y, z}` (mm, frame of the mechanical context, Z up; set once the node is placed in the 3D stage, R3D-02), `axis_3d`? `{x, y, z}` (connector orientation: direction from its mating face to its rear, not zero; absent: away from its segment, R3D-02), `roll_3d`? (degrees, 0 to less than 360: the connector turned about that axis, right-hand rule, from the reference with the key up, i.e. towards +Z across the axis, or +Y for a vertical axis; absent: 0) |
| segment | `id`, `name`?, `a`, `b` (node ids), `length`, `fixed`? (`true` default: the length is kept when a node is dragged; `false`: the length follows the drawing and the 3D path, NET-17, R3D-08; written only when false), `path_3d`? (control points `[{x, y, z}]` from node `a` to node `b`, ends excluded, at most 1024; straight runs between them, R3D-03) |
| covering | `id`, `segment`, `part`?, `start`, `end` (mm from node `a`), `notes`? (a covering without a part number made from the Layout stage gets its type here: `heat-shrink sleeve`, `braided sleeve`, `convoluted tube`, `tape`) |
| routing aid (R3D-07; key `aids_3d`, written when there is one) | `id`, `segment`, `position` `{x, y, z}` (context coordinates; on a control point of the segment), `part`? (clamp, tie base or grommet), `notes`? |
| tie (NET-19; written when there is one) | `id`, `segment`, `position` (mm from node `a`), `part`? (cable tie), `notes`? |
| item (manual BOM line) | `id`, `part`, `quantity`, `unit`, `notes`? |
| view placement (DRW-07; written when there is one) | `sheet` (`assembly`), `view` (`harness`, `bom`, `notes`, `face:<connector id>`), `x`, `y` (mm from the top-left corner of the sheet), `w`?, `h`? (harness view size; `w` also for the BOM and notes width) |
| waiver (CHK-11; written when there is one) | `id`, `object` (id of any harness object), `check` (`CHK-02`...), `reason`, `author`?, `date`? |
| board (FRM-03; written when not the default 1200 x 600, 150) | `width`, `height`, `peg_spacing` (mm), `extra_pegs`? and `removed_pegs`? (FRM-04: `[{x, y}]`, at most 1000 each, pegs placed by hand and proposed pegs taken away, in layout coordinates as the node `position`; a removed peg hides a proposed one within 3 mm) |
| label_rules (LBL-01, LBL-02; written when not the default) | `wire_marker`, `connector_flag` (label rules), `cage`? |
| label rule | `enabled` (true/false), `text` (template), `stock`? (part reference), `offset` (mm from the wire end or connector), `barcode`? (`none` default, `code128`, `qr`, `datamatrix`) |
| label (written when there is one) | `id`, `kind` (`identification`, `custom`), `segment`, `position` (mm from node `a`), `text` (template), `stock`?, `barcode`?, `barcode_data`? (template; default the text), `notes`? |

A cable core is a wire with `cable` set; the cable lists it in `cores`. Both directions must agree.

`diagram` is the position of the object on the netlist diagram (NET-01) in diagram units, absent until the
user moves the object; the editor lays out unplaced objects automatically. It was added within version 1
as an optional key (older readers ignore it with a warning). The same holds for `board`, `label_rules`, `labels`, `ties`, `aids_3d`, the node `axis_3d` and `roll_3d`,
the connector `allowance` and the node `position` (M2), the wire `gauge` and the cable `in` and `diagram_view`, the wire and shield end `diagram_path`, and the cavity `name` and `direction`.

Label templates use fields in braces: `{pn}` `{rev}` `{title}` `{serial}` `{date}` `{cage}` on every label; `{wire}`
`{signal}` `{color}` `{cable}` `{from}` `{to}` `{end}` `{other}` on wire markers; `{refdes}` `{part}` on connector flags.
`{{` and `}}` are literal braces; a line break is a real newline in the JSON string.

## Reading rules

- Unknown keys are ignored and reported as warnings (forward compatibility within a version).
- Type errors, unknown enum values, negative lengths and malformed endpoints are errors; the message
  names the JSON path, for example `$.wires[3].from: needs exactly one of "connector", "splice" or "terminal"`.
- Reference integrity (missing connectors, cable membership, duplicate names) is checked separately by
  `core::validate` and `lvdharness-cli check`, so a file with such problems still opens and can be repaired.

## Versioning (PRJ-11)

`version` is an integer. A reader migrates older versions step by step to the current one
(`kHarnessMigrations` in `harness_io.cpp`) and refuses a newer version with a message asking for a newer
lvdHarness. Any incompatible change to this document increments the version and adds a migration step and
a test with a file in the old version.

| Harness version | Change | Migration |
|---|---|---|
| 1 | first version | - |
| 2 | generic built-in parts take the `GEN-` prefix (LIB-13): `GC-...` becomes `GEN-CONN-...`, `GW-...` `GEN-WIRE-...`, `PET-EXP-nn`, `PA-CONV-NWnn`, `TB-nn`, `GROMMET-nn` get `GEN-` in front | every part reference `{library, mpn}` with an old number is renamed (`core::renamedGenericPart`); the library also resolves the old numbers |
| 3 | cable kind `flat` with `stops`: the connector ids along a flat cable from end A; its `cores` are one wire per conductor and span, span by span (NET-22..24) | none: older files have no flat cables |
