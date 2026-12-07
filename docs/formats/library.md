# Part library format, version 1

Requirements: LIB-01 to LIB-05, LIB-11. Implementation: `src/lib/`. Built-in library:
`data/libraries/builtin/`.

## Layers

A library root is a folder. lvdHarness loads, in this order:

1. **built-in**: `data/libraries/builtin` next to the executable (or `$LVDHARNESS_DATA/libraries/builtin`);
2. **company**: the folder in `$LVDHARNESS_COMPANY_LIBRARY` (or `--company <folder>` on the command line);
3. **project**: the folders listed in the project file's `libraries`.

Every `*.json` file below a root is a part record file; every `*.lua` file is a generator. Files and
folders whose name starts with `.` are skipped. A part number, or a generator id, defined again in a later
layer replaces the earlier definition. A duplicate inside one layer is reported and the later file wins.

## Part record file

```json
{
  "format": "lvdharness.parts",
  "version": 1,
  "parts": [
    {"kind": "contact", "mpn": "M39029/63-368", "manufacturer": "...", "description": "...",
     "attributes": {"size": "20", "gender": "socket", "awg": [20, 24]}}
  ]
}
```

## Part object

| Key | Type | Notes |
|---|---|---|
| `kind` | string | `connector`, `contact`, `wire`, `cable`, `backshell`, `accessory`, `splice`, `terminal`, `covering`, `label`, `consumable`, `other` |
| `internal_pn` | string | internal (company or customer) part number, free format, max 128 characters, optional. When present it is the lookup key and the part number harnesses refer to (LIB-12, BOM-04) |
| `mpn` | string | manufacturer part number (max 128 characters); the lookup key when there is no `internal_pn`, required then. With an `internal_pn` it is optional and also finds the part |
| `manufacturer_pns` | array | further approved manufacturer part numbers `[{manufacturer?, mpn}]`, at most 32; they also find the part and are listed as alternates in the BOM |
| `manufacturer`, `description`, `family` | string | optional |
| `datasheet` | string | URL, optional; only opened on user request |
| `step` | string | STEP model path relative to the defining file, optional (LIB-06) |
| `attributes` | object | kind-specific data, free form in version 1 (wire: `awg`, `color`...) |
| `connector` | object | required for `kind = connector`, forbidden otherwise |

Attributes read by the tool (others are kept and shown):

| Attribute | Kinds | Used by |
|---|---|---|
| `awg` | wire, cable, contact (`[min, max]`) | checks CHK-02, BOM, cut list |
| `color`, `od_mm` | wire, cable | netlist colours, bundle diameter |
| `strip_mm` | contact, splice, terminal | cut list strip length (DRW-05) |
| `crimp_tool`, `positioner` (or `die`) | contact, splice, terminal | cut list tool column (DRW-05) |
| `width_mm`, `height_mm` | label | label size (LBL-04); defaults by kind: marker 25 x 6, flag 40 x 12, identification 60 x 20 |
| `cable_entry_mm` | backshell, accessory | largest bundle diameter it takes (CHK-06) |
| `cable_entry_min_mm` | backshell | smallest bundle diameter its cable clamp holds; a smaller bundle is a CHK-06 warning |
| `for_family`, `shell` | backshell | connector family (`D-Sub`) and shell size it fits; another family or shell on the connector is a CHK-12 error |
| `exit_point`, `exit_dir` | backshell | `[x, y, z]` in the connector frame: where the cable leaves the backshell and in which direction; the 3D path starts there (R3D-11) |
| `wire_allowance_mm` | backshell | wire length inside the backshell: the connector's allowance takes it when the backshell is added in the Properties panel (NET-18) |
| `exit`, `material`, `emi`, `fastening`, `thread`, `strain_relief` | backshell | descriptive: `straight`/`45`/`90`; `plastic`/`metal`/`metallised plastic`; EMI shielding; `jackscrew`/`thumbscrew`/`slide_latch`; screw thread; `clamp` |
| `id_min_mm`, `id_max_mm` | covering | recovered (smallest) and expanded (largest) inner diameter (CHK-06) |
| `covering_type` | covering | `heat_shrink`, `braid`, `tube`, `tape` (other values: a plain covering): the Layout stage offers the sizes of a type and picks the one for the bundle (NET-19) |
| `routing_aid`, `bundle_min_mm`, `bundle_max_mm` | accessory | `clamp`, `tie_base`, `grommet` with the bundle diameter range it holds: offered in the 3D stage (R3D-07), sized for the bundle, checked by CHK-06 |
| `consumable_type`, `bundle_min_mm`, `bundle_max_mm` | consumable | `cable_tie` with the bundle diameter range it closes on: the Layout stage picks the tie for the bundle |
| `wall_mm` | covering | recovered wall thickness; a covering nested over it must take twice this more (CHK-06); covering solids in the STEP export (STP-01) |
| `min_bend_ratio` | wire, cable | minimum bend radius as a multiple of the outer diameter; default 10 (TO VERIFY against the applicable standard or data sheet) (R3D-05, CHK-07) |
| `width_mm` | accessory (routing aid) | width of the clamp band along the bundle: the 3D path passes straight through the aid for this length, with tangent arcs before and after (R3D-07); 0 when absent |
| `straight_exit_mm` | connector, backshell, accessory | straight run behind the connector body before the first bend (R3D-11); the largest of the connector and its accessories counts, added to the body depth. Reference SAE AS50881, values TO VERIFY |
| `flat`, `pitch_mm`, `width_mm`, `thickness_mm`, `stripe` | cable | a flat (ribbon) cable: conductor pitch, width, thickness, colour marking conductor 1 (NET-22) |
| `termination`, `cable_pitch_mm`, `conductor_map` | connector | `idc`: mass termination; the flat cable pitch it takes; the cavity of conductor 1, 2 ... as an array of names (NET-23, CHK-13) |
| `terminal_type`, `stud`, `sleeve_mm`, `area_min_mm2`, `area_max_mm2`, `insulated` | terminal | `ferrule`, `ring`, `spade`; stud size; ferrule sleeve length; wire range; insulated collar (NET-11) |
| `exit_point`, `exit_dir` | connector | the connector's own cable outlet (an angled M12): the 3D path starts there unless a backshell gives one (R3D-11) |
| `polarization` | connector | key position; mates must have the same (CHK-05, set by the D38999 generator) |
| `max_wires` | contact | conductors one contact accepts, default 1 (CHK-03, NET-13) |
| `internal_pn` | any | BOM (BOM-04) |
| `uom` | counted parts | unit of measure in the BOM, default `pcs` (BOM-04) |
| `alternates` | any | list of approved alternate part numbers, shown in the BOM (BOM-04) |
| `status` | any | `preferred`, `approved`; `obsolete` is an error, `nfnd`, `not_approved`, `restricted` are warnings (CHK-10) |
| `generic` | any | `true`: a placeholder for a part not chosen yet (e.g. the generic connector); a CHK-10 warning (LIB-09) |
| `default_model` | any | `true`: a generic part defined by a standard or a plain description rather than a manufacturer's part (D-Sub by MIL-DTL-24308 designation, generic wire, `GEN-` sleeving and routing aids); no CHK-10 warning; removed when the part is copied to make a company part (LIB-13) |
| `area_mm2`, `conductor_class`, `r_ohm_km`, `temperature_max_c` | wire | cross-section, IEC 60228 conductor class, resistance and rating; shown (generic wire: estimates, see the generator) |

Connector definition:

| Key | Notes |
|---|---|
| `gender` | `pin` or `socket` (contacts of this insert) |
| `shell` | shell size code |
| `face` | `{shape, width, height}`: outline of the mating face in mm (`shape`: `dsub`, `circular`, `rectangular`...) |
| `cavities` | `[{name, x, y, size?, awg?}]`, 1 to 1000 entries, unique names |
| `body` | optional simplified 3D body (LIB-03, LIB-06), at most 64 solids in the connector frame (mm; origin at the centre of the mating face, x and y as in the face view, z towards the rear): `{type: "box", x, y, z, w, h, d}` (centre and sizes) or `{type: "cylinder", x, y, z, diameter, length}` (axis along z from the point); optional `axis: [x, y, z]` turns a solid so that its own z runs along it (an angled backshell exit). Drawn in the 3D stage and written to STEP; a part `step` file replaces it in the STEP export |

A part of kind `backshell` or `accessory` may have the same `body` array at the top level of the part: it is drawn and exported on the connector it is fitted to, in that connector's frame (LIB-06).

Cavity coordinates are millimetres in the mating-face view of this connector, origin at the insert centre,
x to the right, y up, with the master key or key way up. `awg` is the accepted wire range `[a, b]`.

## Generators

A generator is a Lua 5.4 script that returns a table:

```lua
return {
  id = "dsub",                 -- unique, a-z 0-9 _ -
  family = "D-Sub",
  kind = "connector",          -- default kind of the parts it builds
  manufacturer = "Generic",
  description = "...",
  options = {                  -- part-number configurator (LIB-04)
    { key = "shell", label = "Shell size", values = { { value = "E", label = "Shell E (9 contacts)" }, "A" } },
  },
  examples = { "DE-9P" },      -- must decode, build and encode back (self test)
  decode = function(pn) ... end,     -- part number -> options table of strings, or nil when not recognised
  encode = function(options) ... end, -- options -> part number
  build = function(options) ... end,  -- options -> part object (the schema above; `kind` defaults to the generator's)
}
```

Rules:

- Option values are strings. `decode(encode(o))` must give back `o`, and `build(o).mpn` must equal
  `encode(o)`. `lvdharness-cli lib test` checks every example and every option combination (up to 5000
  per generator); the test suite runs it on the built-in library (LIB-11).
- Generators run in the lvdCAD-derived Lua sandbox (LIB-05): base, `table`, `string`, `math` and `utf8`
  only, no file or network access, and per call 20 million instructions, 5 s, 64 MiB of memory. Each call
  starts from a fresh Lua state, so a generator cannot keep state between calls.
- A part reference with `library` set to a generator id goes to that generator. A reference without
  `library` is looked up among the records first, then offered to each generator's `decode`.
- Errors are reported with the generator file and line, for example `broken.lua:5: no such shell`.
- Each generator runs in a Lua state of its own that is kept between calls (the generator and its data are
  loaded once); generators cannot see each other. The states are discarded when the library is reloaded.

### Generator data files

A generator `<name>.lua` may have a data file `<name>.data.lua` next to it: a Lua chunk that returns a table
(no functions needed). It is loaded in the same sandbox before the generator and is available to it as the
global `GENERATOR_DATA`. Data files are not generators themselves. Use them for large tables, especially
generated ones: `connectors/d38999.data.lua` is produced by `tools/extract_mil_std_1560.py` from
MIL-STD-1560C and must not be edited by hand. Limit: 8 MiB.

## Built-in library

| Generator / file | Family | Source of the data |
|---|---|---|
| `connectors/d38999.lua` + `.data.lua` | MIL-DTL-38999 Series III/IV, 91 insert arrangements | MIL-STD-1560C w/Change 2 (2018), contact coordinates and sizes; extraction report `docs/data/mil-std-1560c-extraction.txt` |
| `connectors/dsub.lua` | D-Sub standard and high density, shells E–D | pitches and insert arrangements per MIL-DTL-24308K w/Amendment 1 appendix A (incl. DC-62 and DD-78 HD); flanges, D shell, front projection and rear section per MIL-DTL-24308/2T (receptacle) and /4P (plug), figure 1; HD stagger also checked on Amphenol HD15 and HD44 drawings; flange thickness to verify |
| `connectors/idc_header.lua` | generic IDC connectors `GEN-IDC-<rows>X<ways>-<pitch>-<S|P>`: one or two rows of 2–50, 2.54 / 2.00 / 1.27 mm | contact numbering per DIN 41651 (2.54 mm two rows), assumed for the other pitches; body envelope TO VERIFY |
| `connectors/dsub_idc.lua` | D-Sub IDC `D<shell>-<n><P|S>-IDC`, shells E–C, 1.27 mm flat cable | MIL-DTL-24308/27E and /28E; conductor order alternating the rows is the industry convention, TO VERIFY |
| `cable/flat_cable.lua` | generic flat cable `GEN-FC-<pitch>-<n>[-R]`, 0.635–2.54 mm, 2–100 conductors | width from the pitch; gauge, thickness and bend radius typical, TO VERIFY |
| `connectors/m8_m12.lua` | circular M8 / M12 cable connectors `GEN-<M8|M12>-<coding><poles>-<P|S>-<S|A>` (A, B, D, X coding; straight or angled outlet) | IEC 61076-2-101/-104/-109 not consulted (not free): generic contact layout and envelope TO VERIFY; coding as `polarization` |
| `cable/generic_multicore.lua` | generic multi-core cable `GEN-MC-<n>X<mm2>[-S]`, 2–25 cores of 0.14–2.5 mm², PVC, shielded or not | DIN 47100 core colours; diameter and bend radius estimated, TO VERIFY |
| `terminals/ferrule.lua` | wire end ferrules `GEN-FER-<mm2>-<length>[-N]` (DIN 46228 types) | collar colours, strip lengths and length range TO VERIFY |
| `terminals/ring_terminal.lua` | ring and fork terminals `GEN-<RING|FORK>-<RD|BU|YE>-<M3..M10>[-N]` | common red/blue/yellow wire ranges; strip length TO VERIFY |
| `connectors/scsi.lua` | SCSI connectors, physical only: `GEN-SCSI-<C50|HD50|HD68|VHDCI68>[-IDC]-<P|S>` (Centronics 50 at 2.16 mm, HD 50 and HD 68 at 1.27 mm, VHDCI 68 at 0.8 mm; IDC versions for 1.27 / 0.635 mm flat cable) | ways and pitches of the families; row spacing, stagger, shell and body TO VERIFY (SPI standards and SFF-8441 not free); no SCSI pin names |
| `connectors/scsi_hood.lua` | generic SCSI backshells `GEN-SHOOD-<shell>-<S|90T|90L|90R>-<P|M>` | default models: envelope, cable range and wire allowance TO VERIFY |
| `connectors/dsub_hood.lua` | generic D-Sub backshells `GEN-DHOOD-<shell>-<exit>-<material>-<fastening>`: shells E–D, straight, 45 or 90 degree exit (towards the key side, left or right), plastic, metal or metallised, jackscrews, thumbscrews or latch | default models: envelope, cable entry range and wire allowance typical, TO VERIFY; thread 4-40 UNC |
| `connectors/generic_connector.lua` | generic connector, 1–4 rows of 1–40 ways (placeholder) | no catalogue data: grid and pitch from the options; the body is an envelope |
| `wire/m22759_32.lua` | M22759/32 wire | ratings to verify against the slash sheet |
| `wire/generic_wire.lua` | generic wire, AWG 30–4/0 and 0.14–50 mm², IEC 60228 classes 2/5/6 | AWG diameters by the ASTM B258 definition; resistance nominal from IEC 60028 copper; outer diameters and temperatures typical: TO VERIFY |
| `cable/m27500.lua` | M27500 cable | MIL-DTL-27500H (1997): Tables I, IA, IB, III A, III B |
| `contacts/dsub_contacts.json` | D-Sub crimp contacts | preliminary records |

## User libraries (LIB-12)

The company library (a shared folder, e.g. on the network or in git, set with Library > Company Library Folder or
`$LVDHARNESS_COMPANY_LIBRARY`) and the project library (the project's first `libraries` folder, `library` next to
the project file when it has none) take parts created in the application: Library panel > New > New Connector
(from scratch, with a cavity grid helper), New Contact, New Wire, New Cable, or New Part from the Selected One (a
copy of any part: a generic connector, a configured catalogue part, a record). The editor has typed fields for the
attributes the tool reads: contact `size`, `gender`, `awg` range, `strip_mm`, `crimp_tool`, `positioner`,
`max_wires`; wire `awg` (1/0 to 4/0 accepted), `area_mm2`, `color`, `od_mm`, `insulation`, `conductor`,
`conductor_class`, `r_ohm_km`, `temperature_max_c`, `voltage_v`, `min_bend_ratio`; cable `conductors`, `awg`,
`core_colors`, `shield`, `jacket`, `od_mm`, `temperature_max_c`, `min_bend_ratio`; `uom` for counted parts. Other
attributes of the template are kept. Delete removes a company or project record from its file (the file goes with
its last part) after a confirmation that says where the open project uses it. Use on a contact puts it in the
cavities selected in the connector's Properties or, with none selected, in its wired cavities without a contact;
a contact of the other `gender` is refused and cavities of another contact `size` are left out. A generic template loses its placeholder part number and its
`generic` flag. The part needs an internal part number not used by another part. Each new part is written to
`<key>.json` in the chosen folder (characters other than letters, digits, `-`, `_`, `.` become `_`), canonical
(fixed key order, parts sorted by key); Edit rewrites a company or project record in its own file. Part lookup:
the key of a record, then the manufacturer part numbers of records that have an internal one (a later layer
wins), then the generators.

## BOM templates (BOM-06)

A library folder (company or project layer) may hold `bom_templates/*.json` (not read as part files). A template with the name of an earlier
one replaces it (built-in `engineering` and `purchasing`, then company, then project).

```json
{"format": "lvdharness.bom-template", "version": 1, "name": "purchasing-short",
 "columns": [{"field": "internal_pn", "title": "Code"}, {"field": "quantity", "title": "Qty"}, {"field": "unit"}],
 "group_by": "category", "sort": "internal_pn"}
```

Fields: `item`, `quantity`, `unit`, `part_number`, `internal_pn`, `description`, `manufacturer`, `references`,
`category`, `status`, `alternates`. `group_by`: `none` or `category`. `sort`: `item`, `part_number`, `internal_pn`,
`description`. Item numbers stay those of the engineering BOM, so drawing balloons keep pointing at the right line.