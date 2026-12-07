# Analysis: libraries, internal part numbers, templates, connector orientation, generic parts

Status of 2026-11-27. Read-only analysis of the code at that date; estimates in working days. Items marked
**done** were implemented right after the analysis.

## Done

- Template folders `bom_templates/` inside a library root are no longer read as part files (they gave a
  "not a part file" issue).
- A wire part with only `awg` from 1/0 to 4/0 (0 to -3) is no longer estimated as 22 AWG in the bundle diameter.
- Generic connector generator `connectors/generic_connector.lua` (`GEN-CONN-2X8-2.54-S-A`): 1–4 rows of 1–40 ways,
  pitch 1.27/2.00/2.54/3.96/5.08 mm, cavity names `1..n` or `A1..`, face and envelope body, `generic = true`.
- Generic wire generator `wire/generic_wire.lua` (`GEN-WIRE-0.5MM2-PVC-C5B-RD`): AWG 30–4/0 and 0.14–50 mm²,
  insulation, IEC 60228 class 2/5/6, bare or tinned, IEC 60757 colours; area, estimated outer diameter, nominal
  resistance.
- CHK-10 warns about parts with `generic = true`.

## 1. Part libraries (user/company and built-in) — 21–31 days

Today: a library browser with the generator configurator and the self test; parts are written by hand in JSON.
An override replaces a whole record; a reference that names a generator bypasses company records with the same
part number. There is no writer for library files, no schema for attributes, no per-record source.

Proposal:
1. Library format version 2 (migration from 1): per-record `source` and `verified`; `overlay` records that change
   only some fields of a built-in record or of a generated part (also applied to generator results).
2. Canonical library writer, `lib validate`, `lib resave --check`, `lib where <pn>`, `lib sources`.
3. Attribute schema per kind (unknown attribute: warning, wrong type: error).
4. `lib::LibraryEditor` (no Qt) and a part editor in the GUI: pages per kind, cavity table with pattern wizard
   and live face view, body table; "duplicate to company", "override".
5. Bulk import from CSV/XLSX.

New requirements: LIB-12 GUI part editor, LIB-13 canonical library files, LIB-14 overlays, LIB-15 attribute
schema, LIB-16 per-record source, LIB-17 bulk import.

## 2. Internal part numbers — 14–20 days

Today: `internal_pn` is a free attribute of a record, read by the BOM only; drawings, labels, cut list, pin-out
and STEP show the manufacturer part number. It cannot be given to generated parts without copying the record.

Proposal: a `company_parts/*.json` table per layer (internal P/N ↔ manufacturer part numbers, each with status and
a preferred one), independent of the technical records, so it covers generated parts; checks for duplicates and
parts without internal P/N; a "part number shown" project setting for every output; a GUI page to assign numbers
and import them from the ERP export. The harness keeps the manufacturer part number.

New requirements: BOM-09..12, CHK-12, CHK-13, LIB-18.

## 3. BOM and sheet templates, XLSX and DXF — 30–50 days

Today: BOM templates exist (JSON, fixed field list) without an editor; the scrap allowance lives in the user
settings, so the CLI can give a different BOM. The title block is fixed in code (no logo, no revision table, the
date is the print date); the sheet DXF has two layers chosen by colour and loses dashed lines; XLSX styling is
fixed.

Proposal: BOM template version 2 (columns from attributes, units per column, multi-key sort, scrap per template
and category, stored in the project); a sheet template (title block with `{fields}`, revision block, logo, DXF
layer map); grid editors; XLSX header rows and a multi-sheet production workbook; DXF line types and the title
block as a block with attributes. Later: filling a company `.xlsx`, a DXF background.

New requirements: BOM-09..11 (template), DRW-10..13, IO-08, DRW-05a.

## 4. Connector orientation — 11–17 days

Today: only the mating axis is stored in 3D; the roll about it is derived by `frameOf()` and jumps by 90° near
vertical, and it reaches the STEP export. Formboard and drawings show the mating face only, without key mark
(FRM-05 and DRW-03 are partly met).

Proposal: `roll_3d` per node with 90° steps and alignment to an edge or a second hole of the context; a stable
reference frame; key and pin 1 direction from the library; face views wire side or mating side, rotatable, with
the key marked; one shared "direction into the bundle" function for layout, formboard and drawings.

New requirements: R3D-10, LIB-03a, FRM-05a, DRW-03a, R3D-09a.

## 5. Library families — 8–13 days left

- Generic wire: done as a generator. Next: metric sizes on gauge-only wires (`Wire.area_mm2`, format change),
  CHK-02 in mm², use of the `gauge_display` setting.
- Generic connector: done.
- DIN 41612 / IEC 60603-2, 64 and 96 ways: generator, rows a/b/c × 32 at 2.54 mm; dimensions from public
  catalogues (ERNI, Harting), TO VERIFY. 2–3 days.
- Power and combination D-Sub (3W3, 5W5, 7W2, 13W3, 17W2, 21WA4, 27W2...): table per arrangement, cavities
  A1.. of size 8, face drawn with per-cavity size, power and coax contacts; preferred source MIL-DTL-24308.
  4–6 days.

## Open questions

1. "Tremolio" read as highly flexible / vibration-resistant wire (IEC 60228 class 5/6, tinned): right?
2. Internal P/N format, who assigns it (ERP or the tool), which part number is official on drawings and labels,
   design by internal P/N or by manufacturer part number?
3. Company title block (DXF/DWG) and DXF layer standard?
4. Is a company Excel template a real requirement?
5. DIN 41612: cable side (crimp/IDC) or board side; which manufacturers?
6. Combination D-Sub: which arrangements first; must coax contacts terminate a coax cable of the model?
7. Default face view on the formboard: wire side or mating side?
