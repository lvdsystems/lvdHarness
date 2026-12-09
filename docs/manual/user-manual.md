# lvdHarness User Manual

Version 0.4.0 (milestone M3, part of M4). This manual describes the desktop application for designers of cable harnesses.
The pictures use the sample project shipped with the application (`samples/demo/demo.lvdhp`), a small
power-and-data harness with two D-Sub connectors, a splice and a shielded twisted pair.

Contents

1. [Concepts](#1-concepts)
2. [Installing and starting](#2-installing-and-starting)
3. [The main window](#3-the-main-window)
4. [Projects and harnesses](#4-projects-and-harnesses)
5. [Netlist](#5-netlist)
6. [Part library](#6-part-library)
7. [Layout](#7-layout)
8. [3D route](#8-3d-route)
9. [Formboard](#9-formboard)
10. [Labels](#10-labels)
11. [Drawings](#11-drawings)
12. [Bill of materials](#12-bill-of-materials)
13. [Checks](#13-checks)
14. [AI assistant](#14-ai-assistant)
15. [Command line](#15-command-line)
16. [Files and version control](#16-files-and-version-control)
17. [Mouse and keyboard reference](#17-mouse-and-keyboard-reference)

---

## 1. Concepts

**Project** (`.lvdhp`). A project groups the harnesses of one system, the *units* (boxes, racks, LRUs) with their
fixed connectors, and the list of the project's own library folders.

**Harness** (`.lvdhw`). One harness file holds everything about one harness: connectors, wires, cables, splices,
the topology (nodes and segments with their lengths), the 3D route, coverings, ties, labels and the drawing layout.
A harness can also be opened on its own, without a project.

**Stages.** The work goes from left to right through seven stages, shown in the stage bar at the top of the
window: *Netlist → Layout → 3D Route → Formboard → Labels → Drawings → BOM*. Every stage works on the same data:
an edit made in one stage is seen at once in all the others, and Undo/Redo covers all of them.

**Persistent identities.** Every object has a permanent identifier. Renaming a wire or a connector never breaks a
reference, and two revisions of a harness can be compared object by object.

**Part library.** Parts come from three layers, read in this order; a later layer wins over an earlier one:

| Layer | Where | Who changes it |
|---|---|---|
| Built-in | installed with the application | the lvdHarness developers |
| Company | a shared folder (network or git), chosen in *Library > Company Library Folder* | your company |
| Project | the project's own library folder | the project |

Parts are either *records* (one part, written in a file) or *generators* (a whole family such as D-Sub or
MIL-DTL-38999, which builds any valid part number on request).

**Internal part numbers.** A company or project part can carry an internal part number in any format (yours or
your customer's). When it has one, that number identifies the part in the harness; its manufacturer part numbers
still find it.

**No network.** The application never connects to the network. A part's data sheet is stored as text (a path or a
URL); the application does not open it.

---

## 2. Installing and starting

### Windows installer

Run `lvdharness-<version>-setup-x64.exe` and follow the steps. The installer puts the application, the built-in
library and the sample project in the program folder and adds a Start menu entry. Settings are kept in the user's
registry.

### Portable version

Unzip `lvdharness-<version>-portable-x64.zip` anywhere, for example on a USB stick, and run `lvdharness.exe`.
The file `portable.txt` next to the program keeps settings and the log file (`settings\lvdharness.log`) inside the
folder instead of the registry. Delete the folder to remove the program.

### First start

1. **Language.** *View > Language* switches between English and Italian. The change applies at the next start.
2. **Company library.** If your company shares a part library, choose its folder in
   *Library > Company Library Folder...*. The folder can be on a network share or in a git working copy.
![Welcome page with the recent files and the examples](images/welcome.png)

3. **Welcome page.** While no project is open, the window shows the welcome page:
   - *New Project...*, *Open...* and *User Manual*;
   - the recent files;
   - the example projects. Double-click one to open it.

   *Help > Welcome Page* shows it again.
4. **Examples.** *File > Open Example* opens the projects shipped with the program:
   - a DB9 cable;
   - shielded sensors with a splice;
   - a multi-head D38999 harness with a curved trunk and a 3D route.

   The small demo is `samples/demo/demo.lvdhp`.
5. **Help.** *Help > User Manual* (F1) opens this manual inside the application, with a find field.
   *Help > Keyboard and Mouse* goes straight to [17](#17-mouse-and-keyboard-reference).

---

## 3. The main window

![The main window on the Netlist stage, with connector P1 selected](images/netlist.png)

| Area | What it holds |
|---|---|
| Menu bar | File, Edit, Harness, Project, View, Tools, Library, Help. *Tools* lists the commands of the stage on screen, the same as its toolbar. |
| Stage bar | The seven stages. Each button shows a short status, such as "5 wire(s) - 2 warning(s)" or "fits 1200 x 600". Click a stage, or press Ctrl+1 to Ctrl+7, to open it. |
| Stage toolbar | The commands of the stage on screen, as icons: hover over one to see its name |
| Harnesses (left) | The harnesses of the project; click one to make it current |
| Library (left, Netlist stage) | Search, browse, configure, create and use parts |
| Centre | The editor of the stage: netlist canvas, layout, 3D views, formboard, sheets, tables |
| Tables (bottom, Netlist stage) | Wires, Connectors and Problems tabs |
| Properties (right, every editing stage) | The selected object: connector with its face view and cavity table, cable with its shield ends, splice, terminal or component. In the Layout, 3D Route and Formboard stages it also describes a node (positions, segments), a segment (length, wires, bundle diameter, minimum bend radius, what is on it) and a covering, tie, routing aid or label; a connector node shows its connector. |
| Problems (bottom, other stages) | The same list as the Problems tab of the Netlist stage, hidden at first: open it with *View > Panels* or the problem count in the status bar |
| Assistant (right, every stage) | Chat with an AI agent that edits the open harness (see [14](#14-ai-assistant)); hidden until *View > AI Assistant* |
| Status bar | Messages and hints about the last action. On the right: the number of errors and warnings of the checks (click it to see the Problems tab, or the Problems panel on the other stages), and *Messages*, which lists the last messages again. |

The docks can be moved, closed and reopened with *View > Panels*. Each stage remembers its own arrangement, also
after the program is closed; the Assistant panel, once opened, stays open on every stage and at the next start until
you close it. After an update that changes the panels (such as 0.3 to 0.4) the arrangements start once from the
default. **F**
fits the canvas of the stage on screen (netlist, layout, 3D views, formboard).

**Command palette.** *View > Command Palette...* (Ctrl+Shift+P) lists every command of the menus and the buttons of
every stage, such as *Formboard: Peg List*. Type a few words in any order, for example `export wire`, then press
Enter to run the highlighted one; the arrow keys move in the list. A stage command first opens its stage.

---

## 4. Projects and harnesses

| Command | Where |
|---|---|
| New project: choose the project file; `harnesses/W1.lvdhw` and a `libraries/` folder are created next to it | *File > New Project...* (Ctrl+N) |
| Open a project or a single harness | *File > Open...* (Ctrl+O) |
| Open one of the last eight files, or clear the list | *File > Open Recent* (also on the welcome page) |
| Save the project and every modified harness | *File > Save* (Ctrl+S) |
| Add a harness to the project | *Harness > Add Harness...*, or the button under the harness list |
| Part number, revision, title, author, status, notes and revision history of the harness | *Harness > Harness Properties...* |
| Units of the system and their fixed connectors | *Project > Units...* |
| Which harness connector plugs into which unit connector | *Project > System View...* (diagram, table, mating status, PDF) |
| What changed from another revision of this harness | *File > Compare with File...* |

Files are written safely: a save goes to a temporary file first and then replaces the old one, so a crash during a
save never leaves a broken file.

**Autosave.** Every two minutes the unsaved changes are written to a file next to the original, for example
`W1.lvdhw.autosave` (the project file too, as `.lvdhp.autosave`); your own file is never touched. A save, or closing
with *Discard*, removes it. If the program stops without saving, the next time you open the project it offers to
recover those changes. They come back as unsaved changes: save to keep them. Answering *No* discards the autosave
files.

**Display units.** *Project > Display Units...* chooses millimetres or inches for lengths, and AWG or mm² for wire
sizes. The wire table and the layout show and accept the chosen units:

- with inches chosen, "10" in a length cell is 10 inches, and "254 mm" still works;
- with mm² chosen, the size column shows the cross-section of each gauge, and the gauge picker lists both;
- a cross-section typed as "0.5" or "0.5 mm2" picks the nearest gauge.

The outputs follow the same units:
- drawings (wire list, cut list, pin-outs, assembly dimensions and notes);
- the BOM, where lengths in an inch project are given in feet;
- wire list, cut list and pin-out exports;
- the formboard texts.

Files always keep millimetres and AWG, and so does the peg drilling list, which is machine data.

**Revisions.** In *Harness Properties*, **New Revision** moves the revision to the next letter or number (A → B,
Z → AA, 3 → 4), sets the status back to draft and adds a history row dated today with your name. Type its
description in the row. The drawings show the latest five rows in a revision block left of the title block. The
date in the title block is the date of the current revision in the history, so a drawing printed again later is
the same drawing.

**Units and mates.** A unit connector describes the connector fixed on a box: its part number and, optionally, the
signal on each pin. In a harness connector's properties, *Mates with* links it to a unit connector. The checks then
compare gender, shell, insert arrangement, polarisation and signal names across the pair.

---

## 5. Netlist

The netlist is the electrical content of the harness: connectors and their cavities, wires, cables, splices,
terminals and inline components. The canvas and the tables are two views of the same data; select in one and the
other follows.

### Connectors

Find a connector in the library panel (see [6](#6-part-library)), then click **Use**, double-click it, or drag it
onto the canvas where you want it. The block appears on the canvas. Drag the block to move it; with the Wire Tool on (below), drag its title or hold Alt.

The block lists every cavity with its signal name. A pin symbol at each side shows the state of the cavity:

- filled: wired;
- open: free;
- a cross: left empty or plugged.

### Wires

Drag from the **pin symbol** (the dot outside the block) to another pin: this always draws a wire. For more, turn on
the **Wire Tool** (first button of the toolbar, key **W**): then the whole outer half of each cavity row is a pin, and
a click on one pin then on another also draws a wire. With the tool off, a click selects and a drag on the block
moves it.

- **Drag** from a pin to another pin. Alternatively, **click** one pin and then the other.
- (Wire Tool) **Shift+drag** over several pins of a connector picks them. Dragging one of them then connects all of them, in
  order, to consecutive cavities of the target. You are asked whether they are single wires, a multicore cable or
  twisted pairs/triples/quads, shielded or not.
- **Ctrl+drag** a wired pin to move the wire end to another pin. This works with the tool on or off.
- Release a new wire **on an existing wire** to cut it with a splice. Hold Shift while releasing to make no splice:
  the wire is then created only if you release it on a pin.
- A cavity that already has a wire takes a second one (double crimp) only if its contact allows it. Otherwise you are
  offered a splice on the wire that is already there.
- **Esc** cancels the wire being drawn; a second Esc turns the Wire Tool off.
- The middle button pans the canvas and the wheel zooms.

In the **Wires** table you can type or paste part numbers, gauges (AWG), colours, lengths and signal names.
Copy and paste work with spreadsheets, and Ctrl+D fills down. The **AWG** column offers the other gauges of the
same wire family and keeps the colour. A wire can have a gauge only, without a part number yet. The **Colour**
column opens a colour picker with base and stripe colours (IEC 60757 codes and MIL-STD-681 digits).

### Cables, twisted pairs and shields

- Select two or more single wires and use **Harness > Make Cable / Twisted Pair...** (Ctrl+Shift+T), or right-click
  them and choose *Group N Wire(s) into a Cable...*. The choices are:
  - a multicore cable or twisted pair(s), shielded or not;
  - a twisted triple or quad, unshielded. To shield one, tick *Shielded* in its Properties afterwards.
- A cable from the library (for example M27500) is placed with **Use**. With single wires selected, they become its
  cores and take its core colours.
- In the cable's **Properties** you set its type and impedance, the cable it runs inside (nested cables) and the
  termination of each shield end.
- On the canvas each cable end shows its symbol (dashed for a twisted group, solid for a jacket, a second ring for a
  shield) and the shield termination under it:
  - a ring for floating;
  - a dashed drain line to its pin for a pigtail;
  - a sleeve for a solder sleeve;
  - a chassis mark for a band to the backshell.

  Click the mark to change the termination, or drag from it to a pin to draw the drain.
- The drain line enters its pin from outside the connector. Drag one of its inner legs to route it by hand. Click
  the shield mark and choose *Automatic Route of the Drain Wire* to go back.
- *View > Compact Cables* draws multicore cables from a chosen number of cores as one jacket line with the cores
  fanning out. Double-click a cable to switch one cable.
- Differential pairs are suggested from signal names (CAN_H/CAN_L, X_P/X_N, X+/X-) with a "twist?" badge. Accept,
  or reject the suggestion as a waiver.

### Flat (ribbon) cables

A flat cable is terminated on IDC connectors in one go, also with connectors along it (daisy chain).

1. Place the IDC connectors, for example `GEN-IDC-2X20-2.54-S` (40-way socket for 1.27 mm cable) or `DB-25S-IDC`.
2. Select them in order with Ctrl+click: end A first, then the connectors along the cable to end B.
3. Use **Harness > Make Flat Cable...**. Check the order (Up/Down) and the cable part number: it is proposed from
   the first connector, for example `GEN-FC-1.27-40`.

Each conductor goes to the cavity the connector's conductor map gives (on two-row IDC headers conductor n on contact
n; on D-Sub IDC the conductors alternate between the two rows). The conductors are cores of the cable, one per span
between two connectors (`FC1.3`, `FC1.3-2`...), with automatic lengths along the layout. One undo step.

- The checks (CHK-13) report a connector for another cable pitch, a connector with more positions than the cable has
  conductors, and conductors that do not follow the connector's map (cable turned over). A conductor passing through
  a connector along the cable counts once in its contact (CHK-03).
- In the BOM the cable is as long as its spans together; the cut list gives it on one line with the position of each
  connector from end A.
- Where a flat cable is alone on a segment it is drawn as a flat band of its width and thickness: grey in the 3D view
  and in the STEP export, laid flat on the formboard with the red edge of conductor 1. Where it shares a segment with
  other wires it counts as a round bundle of the same area.
- A flat cable bends only across its flat side. Where the 3D path turns in the band's own plane, the band is
  folded: a sharp crease with no minimum radius, drawn cut along the crease with the upper layer over the corner
  triangle, after which the band lies turned over. The length runs along the band's centre line through the bends
  and the folds.
- An IDC connector is placed automatically with its mating face down: the flat cable lies across its rear, its width
  along the contact rows, and leaves at the side. A connector along the cable is crossed in a straight line. An
  angled outlet (M12) or a 90 degree backshell is oriented the same way, its exit along the cable. The folds are listed under the 3D views with their angle and distance
  from the start of the segment, for forming the cable.
- The interference check probes a band over its whole width and thickness.

### Splices, terminals and inline components

*Harness > Add Splice*, *Add Terminal* and *Add Component* (diode, resistor, fuse, other) place them on the canvas.
Their name, kind, part number and value are edited in Properties.

As in a schematic, a filled **junction dot** marks where wires joined at the same splice, terminal or pin branch
off a common line. Wires that only cross have no dot. Wires joined at one end and drawn automatically share their
vertical leg, so they leave the splice on one line and branch from it. To move one of them off the shared leg,
select that wire first, then drag the leg.

### Contacts and cavity treatment

In a connector's Properties, the cavity table lists each cavity with its size, wires, contact part number and
treatment (wired, empty, sealing plug, unwired contact).

- **To set contacts:** select rows and type a contact part number in the field under the table, then press *Set*.
- **From the library:** select a contact in the library and click **Use**.
  - With cavities selected in the table, the contact goes into those cavities.
  - Otherwise it goes into every wired cavity that has no contact yet.
  - A contact of the other gender is refused; cavities of another contact size are left out.

### Accessories

Backshells, strain reliefs, boots, dust caps, jackposts and keying parts belong to a connector. They are listed
under *Accessories* in the connector's Properties.

- **Adding from the library:** select the connector, then select the part in the library and click **Use**. Parts of
  kind backshell, accessory, consumable or other go to the selected connector.
- **Adding by part number:** type the part number in the field under the list and press *Add* or Enter. A part
  number that is not in the library is kept as typed and reported by the checks.
- **Removing:** select a row and press *Remove*.
- **Backshells:** a backshell that gives the wire length inside it (`wire_allowance_mm`) sets the connector's wire
  allowance in the same step; the status bar says so, and undo restores the old one. In the 3D stage the backshell
  is drawn on the connector and the bundle leaves from its cable exit, in its direction. The checks report a
  backshell for another family or shell (CHK-12), two backshells on one connector, and a bundle outside its cable
  clamp range (CHK-06).

Each accessory is one BOM piece per connector.

### Drawing aids

| Command | Effect |
|---|---|
| *View > Zoom to Fit* (F) | Shows the whole netlist |
| *Tidy Wires* (toolbar) | Lays the wires on lanes between facing blocks, clear of other blocks and with fewer crossings. One undo step. |
| Drag an inner wire segment | Saves manual bends. Right-click the wire, *Automatic Route*, to forget them. |
| *View > Wires as References* | Draws each wire as a short stub with the name of the pin at the other end. Double-click a reference to go there. Also available per connector or per wire. |
| *Harness > Pin Names and Directions...* | Names the pins of the selected connector and sets their direction; *Import from Spreadsheet...* reads them from Excel or CSV |
| *Harness > Naming Rules...* | Renumbers wires with a pattern (`{n}`, `{from}`, `{to}`, `{signal}`) and colours them by signal name |

### Wire lists

*File > Import Wire List...* reads a CSV or Excel wire list, lets you map its columns, previews what will be
added or changed, and applies it as one undo step. *File > Export Wire List...* writes the current harness as CSV
or Excel.

### Connection list

*File > Export Connection List...* writes the connection list of the current harness as an Excel workbook, the
document usually sent to the customer or to the workshop with the drawing. It has two sheets:

- **Header:**
  - the harness part number and title;
  - document data: version (the harness revision), status, date;
  - the project name;
  - the change history from *Harness > Harness Properties...*.
  
  The document code, customer and approver fields are left empty, to fill in.
- **Connections:**
  - the connector list, with part number, manufacturer and backshell; terminals, splices and cables with a part
    number follow;
  - the harness notes, numbered;
  - one row per wire, from connector and pin to connector and pin, in the direction of the wire. Each row has the
    cable type (wire size, with `TW` for a twisted pair), the polarity of a pair (`Pos.`/`Neg.`, from the `+` or `-`
    in the signal names), a note (the wire note, the pair colours or "Flat cable") and the net (the signal);
  - the free pins of the connectors the rows start from, listed as N.C.

The labels follow the language of the application; in Italian the connections sheet uses the terms of the LVD form
("CONNESSIONI", "Elenco connettori", "Cuffia", "Tipo cavo", "Da connettore"...). Choosing a `.csv` file writes the connections sheet
only. From the command line: `lvdharness-cli connlist`.

---

## 6. Part library

### Browsing and searching

The **Library** panel groups parts by kind. Type in the search field to filter by part number (internal or
manufacturer), manufacturer, family or description. An exact part number is shown first. The panel under the list
shows the part's data and, for connectors, the mating face.

Families in *italics* are generators. Double-click one, or press **Configure...**, to choose a part number from
its options.

![Configurator of the MIL-DTL-38999 family](images/configurator.png)

**Use** (or a double-click on a part) does what fits the part's kind:

| Kind | Effect |
|---|---|
| Connector | Placed on the canvas |
| Cable | Placed, or made from the selected wires |
| Wire | Assigned to the selected wires |
| Contact | Put into the selected cavities of the selected connector (see [5](#contacts-and-cavity-treatment)) |
| Backshell, accessory, consumable, other | Added to the accessories of the selected connector (see [5](#accessories)) |

### Built-in families

| Family | Notes |
|---|---|
| D-Sub, standard and high density, shells E to D | commercial dimensions; some flange sizes to verify |
| MIL-DTL-38999 Series III/IV | 91 insert arrangements from MIL-STD-1560C |
| Flat cable `GEN-FC-<pitch>-<conductors>[-R]` | 0.635, 1.00, 1.27, 2.00 or 2.54 mm pitch, 2 to 100 conductors, the usual gauge of the pitch; grey with conductor 1 red, or rainbow (`-R`); thickness and bend radius typical, to verify |
| IDC connector `GEN-IDC-<rows>X<ways>-<pitch>-<S\|P>` | one or two rows of 2 to 50, 2.54, 2.00 or 1.27 mm contact pitch (cable pitch half of it on two rows); sockets or pins; contacts numbered as the conductors |
| D-Sub IDC `D<shell>-<n><P\|S>-IDC` | shells E to C for 1.27 mm flat cable (MIL-DTL-24308/27 and /28) |
| Multi-core cable `GEN-MC-<n>X<mm2>[-S]` | 2 to 25 cores of 0.14 to 2.5 mm², PVC, DIN 47100 colours, `-S` shielded; diameter estimated |
| Ferrule `GEN-FER-<mm2>-<length>[-N]` | 0.25 to 16 mm², sleeve 6 to 18 mm, insulated or `-N` not; the strip length is in the cut list |
| Ring / fork terminal `GEN-<RING\|FORK>-<RD\|BU\|YE>-<M3..M10>[-N]` | red 0.5–1.5, blue 1.5–2.5, yellow 4–6 mm²; stud M3 to M10 |
| M8 / M12 `GEN-<type>-<P\|S>-<S\|A>` | `M8-A3` … `M12-X8` (size, coding, poles), pins or sockets, straight or angled outlet (the 3D path leaves sideways); contact layout generic, to verify |
| SCSI connector `GEN-SCSI-<family>-<P\|S>` | physical only (no SCSI pin names): `C50` Centronics 50, `HD50`, `HD68`, `VHDCI68`; `C50-IDC`, `HD50-IDC`, `HD68-IDC` for flat cable. The 25-way SCSI connector is the D-Sub `DB-25`, the internal 50-way the IDC socket `GEN-IDC-2X25-2.54-S`. Shell and body sizes typical, to verify |
| SCSI backshell `GEN-SHOOD-<family>-<exit>-<P\|M>` | straight or 90 degree (`90T`/`90L`/`90R`), plastic or metal; the fastening of the family (bail clips, latches, jackscrews) |
| Generic D-Sub backshell `GEN-DHOOD-<shell>-<exit>-<material>-<fastening>` | shells E to D; exit `S` (straight), `45T`/`45L`/`45R` or `90T`/`90L`/`90R` (towards the key side, left, right); `P` plastic, `M` metal, `X` metallised; `JS` jackscrews, `TS` thumbscrews, `LT` latch. A default model: the envelope, cable range and wire allowance are typical values to verify on the hood you buy |
| Generic connector `GEN-CONN-<rows>X<ways>-<pitch>-<P\|S>[-A]` | a placeholder while the real part is not chosen: it has a face, cavities and a body, and the checks warn about it until it is replaced |
| M22759/32 wire, M27500 cable | MIL specifications |
| Generic wire `GEN-WIRE-<size>-<insulation>-C<class><B\|T>-<colour>` | AWG 30 to 4/0 or 0.14 to 50 mm²; PVC, PTFE, ETFE, silicone, XLPE; IEC 60228 class 2, 5 or 6; bare or tinned; diameters and ratings are typical estimates |
| Contacts, heat-shrink sleeves, braids, tubes, cable ties, clamps, tie bases, grommets | preliminary records, marked *TO VERIFY* where the data is not yet checked against the source |

### Creating your own parts

The **New** button of the library panel creates a part in the company library or in the project library:

- **New Connector...**, **New Contact...**, **New Wire...**, **New Cable...** start from a blank part;
- **New Part from the Selected One...** starts from a copy of the selected part. This can be a generic connector,
  a configured catalogue part such as a D38999, or one of your records. A generic template loses its placeholder
  part number and becomes a normal part.

![Part editor: a 20-way connector made from the generic connector](images/part-editor-connector.png)

The editor has three areas:

- **Part.**
  - The *Internal P/N* is required. It is free text, for example your company's code or your customer's.
  - Then description, family, manufacturer and manufacturer P/N (optional), data sheet and status (`preferred`,
    `approved`, `nfnd` = not for new design, `not_approved`, `restricted`, `obsolete`, or none).
  - *Other approved manufacturer P/Ns* lists alternates; each one also finds the part in a search.
- **Connector.** Contact gender, shell size, face outline and size, and the cavity table: name, X/Y in mm on the
  mating face (origin at the centre, key up), contact size and accepted AWG range. **Grid...** fills the table with
  rows and ways at a pitch, numbered `1, 2, 3...` or `A1, A2... B1...`. The face view updates as you type.
- **Properties.** These are typed fields for the data the application uses, by kind:

| Kind | Properties |
|---|---|
| Contact | contact size, gender, wire range (AWG), strip length, crimp tool, positioner/die, wires per contact, unit of measure |
| Wire | gauge (AWG, 1/0...4/0 accepted), cross-section (mm²), colour code, outer diameter, insulation, conductor, conductor class, resistance, maximum temperature, voltage rating, minimum bend radius |
| Cable | conductors, core gauge, core colours, shielded, jacket, outer diameter, maximum temperature, minimum bend radius |

![Part editor: a crimp contact](images/part-editor-contact.png)

*Save to* chooses the company library (shared) or the project library. The project library is the project's first
library folder, or a `library` folder next to the project file, which is then added to the project. The part is
written to `<internal P/N>.json` in that folder and can be used at once. An internal part number that another part
already has is refused.

**Edit...** reopens a company or project part and saves it back into its own file. **Delete** removes it. Before
deleting, a confirmation says how many times, and in which harnesses, the open project uses the part. Built-in
parts cannot be changed. To change one, start a new part from it.

*Library > Reload Libraries* re-reads all library folders, for example after a colleague changed the shared
library. *Library > Library Self Test* checks every record and runs every generator over its options.

---

## 7. Layout

The layout is the harness topology: **nodes** (connectors, splices, terminals, components and branch points)
joined by **segments** with a length. Every wire is routed through the segments between its two ends. A wire whose
length is *Auto* gets the length of its route plus the allowance of the connectors at its ends.

![Layout stage: three segments, a heat-shrink sleeve and a cable tie on B1](images/layout.png)

- **Nodes.**
  - *Create Nodes* makes a node for every connector, splice and terminal the first time.
  - Afterwards, connectors and splices added in the netlist get their node automatically when you open Layout, 3D
    Route or Formboard. The new nodes are placed in a column to the right of the layout, ready to be connected.
- **Segments.**
  - *Draw Segments*: drag from one node to another. Drag to an empty spot to create a branch point there.
  - *Add Branch Point* adds a free branch point.
- **Fixed and free lengths.**
  - A *fixed* length (padlock) is kept when you drag a node: the segment turns.
  - A *free* length follows the drawing.
  - A length typed in the Segments table becomes fixed; a drawn segment is free.
  - The segment's context menu (*Fixed Length*) and the *Fixed* column of the Segments table switch between the two.
- **Dragging.** A node moves together with the smaller side of the tree. An end connector moves alone.
- **Wire lengths.**
  - *Lengths from Topology* sets every wire to Auto length.
  - *Fixed Wire Lengths* does the opposite: every wire keeps the length typed in the wire table. It does not change the
    segments.
- **Bundle diameter.** It is shown on every segment and in the table, from each part's outer diameter or estimated
  from the gauge. An asterisk marks an estimate. Several wires and cables are packed (factor 1.2); a single wire or
  a single cable alone on a segment is its own diameter. A wire with one open end counts on the segments of its own
  path (its route in the harness file), from its connected end to where the path stops; without a path it is on no
  segment, and a warning says so.
- **Coverings, sleeves and ties.**
  - Select segments and use *Add Heat-Shrink Sleeve*, *Add Cable Tie* or *Add Covering*. *Add Covering* offers a
    braided sleeve, a convoluted tube, a heat-shrink sleeve, tape, or a covering without a part number.
  - Or right-click a point of a segment: *Add Heat-Shrink Sleeve Here*, *Add Cable Tie Here*, *Cover the Whole
    Segment*.
  - The size is chosen for the bundle diameter. Drag a part along the segment, drag a covering's end to change its
    length, and right-click it for another size.
  - **Delete** removes it.
  - The tabs *Coverings* and *Cable Ties* list them for exact values.
- **Connector Allowances** tab: the extra length of wire at each connector, added to Auto lengths.

---

## 8. 3D route

The 3D stage routes the harness inside the mechanical assembly and exports it as STEP.

![3D Route stage: four views, a bent segment with a clamp](images/route3d.png)

### Mechanical context

*Import Mechanical Context* reads a STEP assembly. It is read on a background thread, so the window stays usable.
The file is linked by a relative path and its content is checked: if it changes on disk, you are told; if it moves,
use *Locate...*. The STEP file must be on the same disk as the harness file. The component tree on the left shows and hides components and makes them transparent. These
settings are saved with the harness. *Remove Mechanical Context* unlinks it.

### Placing and routing

- **Place from Layout** gives every node not yet placed its position from the layout, in the XY plane. Once some
  nodes are placed, a new node is placed beside its placed neighbour at the layout offset.
- **Four Views** shows top, front and right views next to the 3D view. Drag nodes and control points in the flat
  views.
- **Double-click** a segment to add a control point. Drag it, or select it and press Delete (or Backspace) to remove
  it. The *Position (mm)* panel moves the selected node or point to typed coordinates; press *Apply*.
- In the 3D view, with one node selected, **Ctrl+click** on a hole or a round boss of the context puts the selected node on its axis. On a flat face, it
  puts it on the face. A connector is turned towards the hole or face.
- **Rear** sets the connector's axis (from the mating face to the rear, where the cable leaves): automatic (towards
  its segment), ±X, ±Y, ±Z, or the axis picked with Ctrl+click.
- **Roll** turns the selected connector about its axis, which sets where its key points.
  - At 0 the key is up: towards +Z, or +Y for a vertical connector.
  - Type an angle or use the **−90°** / **+90°** buttons.
  - Or Ctrl+Shift+click a place of the mechanical context, such as an edge of the flange or a second hole: the key
    turns to point there.
  - A small amber cube on the body marks the key side in the view.
  - The connector body and the STEP export follow the roll.
- **Place at Mate** puts the selected connector on the context component named after its mating unit connector
  (for example `J1` or `A1-J1`).
- Corners of a 3D path become arcs of the segment's **minimum bend radius** (on the bundle axis). Paths are always
  straight runs and arcs, so the radius is exact.
  - A bend that has no room for that radius is drawn **red** in every view, also while you drag.
  - With a control point selected, the side panel gives the radius of its bend and the minimum.
  - Tight bends are also reported by the checks (CHK-07), together with corners at a node that joins just two
    segments.
- The bundle leaves a connector **straight along its rear axis** for the depth of the connector body, plus the
  `straight_exit_mm` of the connector or its backshell when the library gives one, and only then bends. Setting
  **Rear** across the segment makes the bundle come out of the back and turn.
- When a file saved by an earlier version opens, free segment lengths that the 3D paths now give differently are
  updated in one step and listed in the status bar; undo (Ctrl+Z) or close without saving to keep the saved ones.

### Lengths

A segment with a **free** length takes its length from the 3D path, and the wire lengths follow. A **fixed** length
is kept when you drag a node: the node turns about its neighbour and cannot be pulled further. If a typed position
makes the path disagree with a fixed length, the difference is listed under the views.

### Routing aids and interference

- **Add Routing Aid** puts a clamp, tie base or grommet on the selected segment, at its selected control point (or
  in the middle). It is sized for the bundle and follows the point.
  - The bundle passes **through** the aid along the mean direction of the runs on either side (straight for the
    aid's `width_mm`), with a bend before and after: on a corner the clamp stays on the bundle instead of the arc
    cutting inside it.
- **Check Interference** lists where bundles go into context components, with the depth. It runs on a background
  thread.

### STEP export

**Export STEP** writes a STEP AP242 file with:

- the bundles at their true diameter along the bends;
- the coverings with their wall;
- connector bodies from the library (or the manufacturer's STEP model when the part has one);
- names, part numbers and colours.

The button's menu has three entries:

- *Harness Only...*;
- *With the Mechanical Context...*, which adds the context in its own coordinates;
- *Bundles as Individual Wires*, a check box that draws each wire and cable of a bundle as its own solid.

### Navigating

- Free view: left drag turns the view.
- Flat views: left drag pans.
- All views: right or middle drag pans, and the wheel zooms.
- A right click without dragging selects what is under the mouse and opens a menu: roll ±90° and *Place at Mate* for a
  connector, *Add Routing Aid*, *Delete*, *Place from Layout*, *Check Interference* and the views.
- The toolbar has *Zoom to Fit*, *Isometric View*, *Top View*, *Front View* and *Right View*.

---

## 9. Formboard

The formboard is the full-scale nail board on which the harness is built. The harness is flattened with every
segment at its exact length.

![Formboard stage: board 1200 x 600 mm with pegs and holders](images/formboard.png)

- **Board.** Set its size and the maximum peg spacing. The status says whether the harness fits.
- **Fit to Board.** When the harness does not fit, this turns it on the board. If turning is not enough, it also
  folds it in a V at a node of its longest run, with the gentlest fold that works. Lengths never change, and Undo
  restores the previous arrangement.
- **Dragging a node** turns its branch. Lengths do not change.
- **Pegs.** The proposed pegs can be changed by hand:
  - drag a peg to move it;
  - double-click the board, or right-click it and choose *Add Peg Here*, to add one;
  - press Delete, or right-click and choose *Remove Peg*, to take one away;
  - *Reset Pegs to the Proposed Ones* goes back.
  
  The changes follow the harness when the board size changes. Pegs placed by hand appear in the peg list as
  `manual`.
- **On the board:**
  - pegs at branches, at connectors and along runs at the maximum spacing;
  - connector holders. Beyond each holder is the connector face **as seen from the wire side**, where the
    contacts are inserted: the mating face mirrored left to right, with the key up and marked by a triangle. This
    needs the connector part in the library;
  - coverings with their start and end;
  - tie positions;
  - the wire IDs leaving each branch;
  - label positions.
- **Outputs:**
  - **PDF 1:1 Tiled...** on A3 or A4 sheets (the *Tiles A3 / Tiles A4* box) with alignment marks and a scale bar;
  - **PDF 1:1 Sheet...** on one large sheet;
  - **DXF...** with layers for board, bundles, pegs, holders, coverings, ties, labels and text;
  - **Peg List...** as CSV.

---

## 10. Labels

![Labels stage: wire markers and connector flags](images/labels.png)

- **Label rules.**
  - *Wire markers* go at each wire end; *connector flags* go at each connector.
  - Each rule has a text template with fields in braces.
    - On every label: `{pn}`, `{rev}`, `{title}`, `{serial}`, `{date}`, `{cage}`.
    - On wire markers: `{wire}`, `{signal}`, `{color}`, `{cable}`, `{from}`, `{to}`, `{end}`, `{other}`.
    - On connector flags: `{refdes}`, `{part}`.
    - `{cage}` comes from the *CAGE code* field; `\n` in a template starts a new line.
  - Each rule also has a label stock part from the library, which gives the size and is counted in the BOM, an
    offset from the end along the bundle, and a barcode (Code 128, QR, Data Matrix).
- **Manual labels.** *Add Identification Label* and *Add Label* put a label on a segment at a position; *Delete*
  removes the selected one.
- **List and preview.** The list shows every label with its text, size and position, and the preview draws the
  selected one at true proportions.
- **Outputs.**
  - **Printer Data...** writes CSV or Excel for label printer software, with a serial number range (first serial,
    quantity).
  - **Label Sheet PDF...** prints the labels at true size.

---

## 11. Drawings

The drawing set is regenerated after every change. Choose the sheet size: A4 to A0, or ANSI A (Letter) to E.

![Drawings stage: the wiring diagram sheet](images/drawings.png)

| Sheet | Content |
|---|---|
| Wiring diagram | The netlist as drawn on the canvas |
| Wire list | Every wire with its ends, part, gauge, colour, length and signal |
| Assembly | The harness with true topology and lengths, BOM balloons, connector face views, coverings, the BOM and the notes |
| Cut list | Cut length, strip lengths, contacts and crimp tools |
| Pin-outs | Every cavity of every connector |

![Assembly sheet (A3)](images/sheet-assembly.png)

**Title block.** Every sheet has a title block and, when the harness has a revision history, a revision block to
its left. To use your company's or your customer's title block, draw it in CAD and save it as DXF, then choose
*Title Block > Import DXF into the Project Library...* (or *...into the Company Library...* to share it). The
title block is placed in the bottom-right corner at 1:1, and the sheet content stays above it. The file is kept as
`sheet_templates/title_block.dxf` in that library.

- **Fields.** Texts can hold fields that are filled in: `{pn}`, `{rev}`, `{title}`, `{date}`, `{sheet}`,
  `{sheets}`, `{project}`, `{status}`, `{size}`, `{author}`, `{tool}`. The aliases `{part_number}`, `{revision}`
  and `{drawn_by}` are accepted too.
- **What is read.** Lines, polylines, circles, arcs, texts, MTEXT, blocks and block attributes. The units are taken from the file
  (inches are converted).
- **Precedence.** The project's title block is used before the company one. *Use the Built-in Title Block in This
  Project* removes the project's.

**Arrange Assembly...** moves the views of the assembly sheet (harness, BOM, notes, face views). The arrangement is
kept when the sheet is regenerated. **Export PDF...** writes the whole set; **Export DXF...** writes one DXF file
per sheet. **Print...** opens the system print dialog and prints every sheet, scaled into the printable area of the
paper.

The same sheets come from the command line without opening the window: `lvdharness-cli drawing` writes PDF, SVG, DXF
or PNG, for one harness or for every harness of a project (see [15](#15-command-line)).

---

## 12. Bill of materials

![BOM stage](images/bom.png)

The BOM is derived from the harness:

- connectors, contacts and accessories;
- splices, terminals and components;
- wires and cables by length;
- coverings by length;
- ties and labels by piece;
- items added by hand.

Lengths include a scrap allowance and are rounded up to a step. A cable inside an outer cable that has a part
number is not listed on its own.

The template sets the columns, grouping and order. *Engineering* and *purchasing* are built in, and more templates
can be added as JSON files in a library folder (`bom_templates/`).

Columns include:

- part number and internal P/N;
- description and manufacturer;
- quantity and unit;
- references (the reference designators or wire names using each line);
- status and approved alternates.

**Export CSV...**, **Export Excel...** and **Export JSON...** write the BOM. For a project, the BOM lists the
quantities per harness and in total.

---

## 13. Checks

Checks run on their own after every change. The **Problems** tab lists errors and warnings; activate one
(double-click or Enter) to select its object.

| Code | What it checks |
|---|---|
| CHK-02 | wire gauge against the range of the contact and the cavity; a wire gauge that differs from its part |
| CHK-03 | several wires in one contact, against the contact's limit |
| CHK-04 | cavities that the connector part does not have; cavities declared empty or plugged that have wires; wired cavities without a contact (once the connector has some contacts); unused cavities without a treatment |
| CHK-05 | mating with the unit connector: gender, shell, insert, polarisation, family, signal names |
| CHK-06 | bundle diameter against backshell entries, covering sizes and routing aids; a routing aid the path no longer goes through |
| CHK-07 | 3D bends tighter than the minimum bend radius, also behind connectors; corners at a node joining two segments |
| CHK-08 | wires with an open end or without a length |
| CHK-10 | part status (obsolete, not for new design, not approved, restricted) and generic placeholder parts (not the default models of the built-in library, such as `DE-9P` or `GEN-PET-EXP-06`) |
| CHK-12 | backshell for another connector family or shell size; more than one backshell on a connector |
| CHK-13 | flat cable against its connectors: cable pitch, positions, conductor order |
| LIB-02 | parts not found in the library, or of the wrong kind |
| PRJ-04 | mates with unit connectors that do not exist |
| NET-09 | signal pairs that look differential but are not twisted |

Right-click a problem that has a rule code and choose *Waive … for This Object...*; a reason is required. A waived
problem stays listed, marked *Waived* with its reason, and is no longer counted. *Remove Waiver* undoes it. Problems
of file integrity have no rule code and cannot be waived.

---

## 14. AI assistant

The assistant lets an AI agent you have installed read and change the open harness while you talk to it in plain
words. It supports **Claude Code** (`claude`) and **Codex** (`codex`).

![Assistant panel](images/assistant.png)

**Turning it on.** Open *View > AI Assistant* (Ctrl+Shift+I). The panel is off until you press **Turn On the
Assistant...** and confirm. lvdHarness itself makes no network connection. The agent does, under your own account
with its provider, and it sends what it reads of the project (connectors, wires, signals, part numbers) to that
provider. Turning it on is remembered.

**Choosing the agent.** The list shows the agent tools found:

- on the `PATH`;
- in `~/.local/bin` (the native installer) and in the npm folder;
- in the VS Code, Cursor or Windsurf extension;
- in the Claude desktop app.

When there are several copies, the newest version is used. If you install one while lvdHarness is open, press **↻**.
You need to have signed in to the agent once (in a terminal, in the extension or in the app).

**Asking.** Type a request and press **Send** (or Ctrl+Enter). Examples:

- "add a DE-9S as P3 and wire pins 1 to 5 one to one to P2 with 22 AWG";
- "make the selected wires a shielded twisted pair";
- "run the checks and fix what you can".

**While the agent works:**

- Its answer appears as it is written.
- Each lvdHarness tool it uses is shown with ⚙.
- **Stop** ends the turn.

The agent keeps the conversation until you press **New Conversation** or choose another agent.

**What it can do.** The agent uses the same tools as `lvdharness-cli mcp` (see [15](#15-command-line)) on the
documents open in the window, plus *get_selection*, which tells it what you have selected. It cannot do anything
else:

- no shell commands;
- no file edits;
- no web access.

Every change it makes shows at once on the canvas, in the tables and on the other stages. Each tool call is one undo
step, so **Ctrl+Z** takes its changes back one by one. Nothing is saved until you save. What the agent added or
changed in its last call is selected, so you see it in every view; click anywhere to go on with your own selection.

**Claude Code outside lvdHarness.** You can also work with Claude Code in a terminal or in your editor, on the documents
open in the window:

1. Turn on **Let agents started outside lvdHarness connect** in the Assistant panel. lvdHarness remembers it and
   lets agents connect every time it starts, until you turn it off or turn the assistant off.
2. Press **Add to Claude Code**, once. It registers `lvdharness-cli mcp --connect auto` in Claude Code for your user,
   so Claude Code finds lvdHarness by itself in every folder.
3. Start Claude Code anywhere and ask, for example "in lvdHarness, add a DE-9S as P3 and wire it one to one to P2".

The connection is a local socket that only your user account can open, with a token that changes at every start; the
socket and the token are in a file only you can read (`%LOCALAPPDATA%\lvdHarness\agent-session.json` on Windows).
Claude Code may start before lvdHarness: it connects at the first tool call after you open lvdHarness, and again
after you close and reopen it. While lvdHarness is closed, or does not let agents connect, the tools answer with what
to turn on. Claude Code asks before each tool call unless you allow the `mcp__lvdharness` tools in its settings.

---

## 15. Command line

`lvdharness-cli` does without a window what the application does:

| Command | Purpose |
|---|---|
| `new <folder> <name>` | create a project with one empty harness |
| `check <file>` | validate a project or harness and its part references |
| `resave <file> [--check]` | rewrite in canonical form (or only report differences) |
| `resave <file.lvdhw> --lengths-from-3d [--project p]` | the same, with the free segment lengths (and the Auto wire lengths) taken from the 3D paths |
| `lib list`, `lib show <pn>`, `lib test` | library contents, one part, library self test |
| `bom <file> [--out f.xlsx\|f.csv\|f.json] [--template ...]` | BOM of a harness, or of a project with quantities per harness |
| `diff <old.lvdhw> <new.lvdhw> [--out f.csv\|f.xlsx]` | compare two revisions |
| `wirelist`, `cutlist`, `pinout <file> [--out ...]` | production tables |
| `connlist <file.lvdhw> [--out f.xlsx\|f.csv] [--no-unused]` | connection list workbook (see [5](#connection-list)); `--no-unused` leaves out the N.C. rows of the free pins |
| `step <file.lvdhw> <out.step> [--with-context] [--wires]` | STEP export of the routed harness |
| `drawing <file> --out <f.pdf\|f.svg\|f.dxf\|f.png\|folder> [--sheet 1,3-4] [--size A3] [--dpi 150] [--harness name]` | the drawing sheets, as in the Drawings stage (see [11](#11-drawings)). PDF puts every sheet in one file; SVG, DXF and PNG write one file per sheet (`<name>-<sheet>`). For a project, give a folder: one set per harness, or `--harness` for one. `--format` chooses the format when the output is a folder |
| `import-wirelist <file.lvdhw> <list.csv> [--apply]` | preview a wire list import, or apply it and save the file |
| `script <file.lua> [args...] [--project <file.lvdhp>]`, `script --eval <code>` | run a Lua script in the sandbox; with `--project`, `lvd.tool(name, args)` runs the same tools as the AI agents on that project (below) |
| `luadoc [--check <file>]` | print the Lua API reference, or check that a file matches it |
| `mcpdoc [--check <file>]` | print the reference of the AI agent tools and their arguments (`docs/api/mcp-tools.md`), or check that a file matches it |
| `mcp <file.lvdhp\|file.lvdhw> [--company <folder>]` | MCP server for AI agents (see below) |
| `mcp --connect auto` | the same on the documents open in the application, while it lets agents connect (see [14](#14-ai-assistant)) |
| `version` | print the version |

Options `--company <folder>` and `--project <file.lvdhp>` choose the library layers for `check`, `lib`, `bom`,
`wirelist`, `cutlist` and `pinout`; `drawing` takes `--company`. The tables
and the BOM use the units of `--project`; for a single harness, `--inches` and `--mm2` choose them.

### Working with an AI agent (MCP)

`lvdharness-cli mcp` lets an AI agent read and edit a project through the Model Context Protocol. lvdHarness itself
makes no network connection. The agent you install (Claude Code, Claude Desktop, Codex or another MCP client) does,
under your account, and the project data you work on goes to its provider.

The agent gets tools to:

- create a harness in the project and set its properties (part number, revision, title, status);
- read the harness;
- run the checks, and have a check explained (the rule, why it matters, the usual fixes);
- get the BOM, wire list, cut list, pin-out and connection list;
- search the library and show a part; save a part record into the project library;
- add connectors, splices, terminals, components and wires; give wires a fixed length or an Auto length that
  follows the route;
- change wires and pins;
- group wires into cables;
- edit the project units, their connectors and pin signals, and the mates of the harness connectors;
- read the topology (nodes, segments, lengths, wires carried, bundle diameter, wire routes) and edit it: branch
  points, segments, segment lengths, the path of a wire (for a wire with an open end too);
- add coverings, ties and labels;
- waive a check on many objects at once (by name patterns such as `W1*`, only where the check reports a problem)
  and remove waivers;
- remember the harness at a checkpoint and list what changed since, or compare with an older harness file;
- delete objects;
- undo;
- export the drawing sheets (*export_drawing*, into the project folder only) and look at one sheet as an image
  (*render_preview*), so the agent can check what it drew.

The full list with every argument is in `docs/api/mcp-tools.md` (`lvdharness-cli mcpdoc`). The same tools run from a
Lua script with `lvdharness-cli script <file.lua> --project <file.lvdhp>`:

```lua
lvd.tool("add_wires", {harness = "W1", wires = {{from = "P1.1", to = "P2.1", gauge_awg = 22}}})
print(lvd.tool("run_checks", {harness = "W1"}))
```

Every change is one undo step and is saved to the file at once. If you save the file from the application in the
meantime, the server reads it again before the next call. To avoid overwriting each other's changes, do not edit the
same harness in the application and through the agent at the same time.

Claude Code:

```
claude mcp add lvdharness -- "C:\Program Files\lvdHarness\lvdharness-cli.exe" mcp C:\Projects\Rack\Rack.lvdhp
```

Claude Desktop (`claude_desktop_config.json`):

```json
{ "mcpServers": { "lvdharness": { "command": "C:\\Program Files\\lvdHarness\\lvdharness-cli.exe",
                                  "args": ["mcp", "C:\\Projects\\Rack\\Rack.lvdhp"] } } }
```

Codex (`~/.codex/config.toml`):

```toml
[mcp_servers.lvdharness]
command = "C:\\Program Files\\lvdHarness\\lvdharness-cli.exe"
args = ["mcp", "C:\\Projects\\Rack\\Rack.lvdhp"]
```

Then ask in plain words, for example "add a DE-9S as P3 and wire pins 1 to 5 one to one to P2 with 22 AWG", or
"make W4 and W5 a shielded twisted pair and fix what the checks report".

---

## 16. Files and version control

- **Text files.** Project, harness and library files are UTF-8 JSON, written in a fixed order with one object per
  line where possible. They suit git: a change to one wire is a one-line change in a diff.
  `lvdharness-cli resave --check` verifies that a file is in canonical form.
- **Persistent identities.** Every object has a UUID that never changes. *File > Compare with File...* and
  `lvdharness-cli diff` compare revisions by identity, so a rename is shown as a rename.
- **Shared libraries.** Put the company library in a git repository or on a network share. Each part you create is
  a file of its own, so two people adding parts do not conflict.
- **Invariant numbers.** Files always use `.` as decimal separator, whatever the language of the computer.

Formats are documented in `docs/formats/native.md` and `docs/formats/library.md`.

---

## 17. Mouse and keyboard reference

| Where | Action | Result |
|---|---|---|
| Everywhere | Ctrl+Z / Ctrl+Y | Undo / redo |
| Everywhere | Delete | Delete the selection (on Layout and 3D Route only topology objects, control points and routing aids) |
| Everywhere | Ctrl+S | Save |
| Everywhere | Ctrl+Shift+P | Command palette |
| Everywhere | Ctrl+1 … Ctrl+7 | Go to a stage |
| Everywhere | F1 | User manual |
| Netlist, Layout, 3D Route, Formboard | F | Zoom to fit |
| Library | drag a part onto the netlist canvas | Place it there |
| Netlist | W | Wire Tool on/off |
| Netlist | drag from a pin symbol to a pin | New wire (any tool) |
| Netlist | (Wire Tool) drag pin → pin, or click both | New wire |
| Netlist | (Wire Tool) Shift+drag over pins | Pick pins for a multi-wire connection |
| Netlist | drag a block (Wire Tool on: its title, or Alt+drag) | Move it |
| Netlist | Ctrl+drag a wired pin | Move the wire end |
| Netlist | release a wire on a wire | Splice (Shift: none) |
| Netlist | drag an inner wire or drain segment | Manual route |
| Netlist | double-click a cable | Compact / expanded |
| Netlist | click a shield mark | Shield termination |
| Netlist | Ctrl+Shift+W | Add a wire row |
| Netlist | Ctrl+Shift+T | Make cable / twisted pair from the selected wires |
| Netlist | Esc | Cancel the wire being drawn; again: leave the Wire Tool |
| Netlist | middle drag / wheel | Pan / zoom |
| Tables | Ctrl+D | Fill down |
| Layout | drag from a node (Draw Segments) | New segment, or a branch point on an empty spot |
| Layout | drag a node | Move with its side of the tree (fixed lengths turn) |
| Layout | right-click a segment | Sleeve, tie, cover, fixed length |
| 3D Route | double-click a segment | Add a control point |
| 3D Route | Ctrl+click on the context (3D view, one node selected) | Snap the selected node to a hole or a face |
| 3D Route | left drag / right drag / wheel | Turn (3D view) or pan (flat views) / pan / zoom |
| 3D Route | right click | Menu for the object under the mouse |
| Formboard | drag a node | Rotate its branch |
| Formboard | drag a peg / double-click or right-click *Add Peg Here* / Delete | Move a peg / add one / remove the selected one |
