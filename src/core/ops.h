// SPDX-License-Identifier: Apache-2.0
#pragma once
// High-level editing operations on a HarnessDocument. Each call is one undo step and keeps references
// consistent: removing a connector opens the wire ends that pointed at it, removing a wire takes it out of its
// cable, and so on. The GUI, the Lua API and importers all edit through these functions.

#include <optional>
#include <string>
#include <string_view>

#include "core/document.h"
#include "core/error.h"

namespace lvd::core::ops {

// Next free name "<prefix><n>" (n = highest existing number + 1), e.g. W1, W2... for wires.
std::string nextName(const Harness& h, EntityKind kind, std::string_view prefix);

// Each add* fills an empty id with a new UUID and an empty name/refdes with nextName(); returns the id.
Id addConnector(HarnessDocument& doc, Connector c);
Id addSplice(HarnessDocument& doc, Splice s);
Id addTerminal(HarnessDocument& doc, Terminal t);
// Default names by kind: D1 (diode), R1 (resistor), F1 (fuse), U1 (other) (NET-12).
Id addComponent(HarnessDocument& doc, Component c);
Id addWire(HarnessDocument& doc, Wire w);
// Adds the cable and its core wires in one step; every core gets `cable` set to the cable id. Core names
// default to "<cable name>.<n>".
Id addCable(HarnessDocument& doc, Cable c, std::vector<Wire> cores);

// NET-22..24: a flat cable terminated on `stops` (connector ids, from end A): conductor k goes to cavity
// `cavities[s][k]` of stop s. One core wire per conductor and span (named "<cable>.<k>", "<cable>.<k>-2" for the
// second span...), Auto length. With `cable` set, that flat cable is terminated again: a core keeps its id when its
// span and conductor still exist. One undo step. The cavity lists come from the connectors' conductor maps
// (lib::flatCableSpec); they are checked here: every stop a connector, one list per stop, all of `conductors`
// entries, no cavity twice on a connector.
struct FlatCableSpec {
    Id cable;                                    // empty: a new cable
    std::string name;                            // empty: next free "FC<n>"
    PartRef part;
    std::vector<Id> stops;
    std::vector<std::vector<std::string>> cavities;
    std::vector<std::string> colors;             // per conductor, optional
    std::optional<double> gauge;
};
Result<Id> setFlatCable(HarnessDocument& doc, const FlatCableSpec& spec);

// Makes the existing single wires `wireIds` the cores of a new cable `c` (in that order), as one undo step.
// Core colours are set from `colors` where given (cable core identification). Fails when a wire is missing
// or already belongs to a cable.
Result<Id> groupIntoCable(HarnessDocument& doc, Cable c, const std::vector<Id>& wireIds,
                          const std::vector<std::string>& colors = {});

// Replace the object with the same id. Fail with NotFound when it does not exist.
Result<void> updateConnector(HarnessDocument& doc, const Connector& c);
Result<void> updateWire(HarnessDocument& doc, const Wire& w);
Result<void> updateCable(HarnessDocument& doc, const Cable& c);
Result<void> updateSplice(HarnessDocument& doc, const Splice& s);
Result<void> updateTerminal(HarnessDocument& doc, const Terminal& t);
// A new kind renames the pins; wire ends move to the pin with the same index, in the same undo step.
Result<void> updateComponent(HarnessDocument& doc, const Component& c);
Result<void> setInfo(HarnessDocument& doc, const HarnessInfo& info);
// Links, changes or (nullopt) removes the mechanical context of the 3D stage (R3D-01). The path must be relative.
Result<void> setContext(HarnessDocument& doc, const std::optional<MechanicalContext>& context);

// Wire ends, shield drains and topology nodes that refer to the removed object are opened or cleared in the
// same undo step.
Result<void> removeConnector(HarnessDocument& doc, const Id& id);
Result<void> removeSplice(HarnessDocument& doc, const Id& id);
Result<void> removeTerminal(HarnessDocument& doc, const Id& id);
Result<void> removeComponent(HarnessDocument& doc, const Id& id);
// Also removes the wire from its cable's core list.
Result<void> removeWire(HarnessDocument& doc, const Id& id);
// Removes the cable; its cores become single wires (`keepCores`) or are removed with it.
Result<void> removeCable(HarnessDocument& doc, const Id& id, bool keepCores);

// Moves one end of a wire ("from" or "to") to another endpoint.
Result<void> connect(HarnessDocument& doc, const Id& wireId, bool fromEnd, const Endpoint& to);

// NET-06: cuts a wire with a new inline splice (placed at `at` on the diagram when given). One piece keeps the
// wire id, a new wire takes the other; they are named "<name>.1" (from side) and "<name>.2" (to side). A fixed
// length is split in half. `keepFromSide` tells which piece keeps the id; for a cable core that piece stays the
// core and the other becomes a single wire without a part. One undo step "Splice wire".
struct SpliceSplit {
    Id splice;
    Id fromPiece;  // from the wire's "from" end to the splice
    Id toPiece;    // from the splice to the wire's "to" end
};
Result<SpliceSplit> spliceWire(HarnessDocument& doc, const Id& wireId, std::optional<Point2> at = std::nullopt,
                               bool keepFromSide = true);

// NET-06: the inverse: removes a splice that joins exactly two wires and makes them one wire again. A core keeps
// its id over a single wire, otherwise the wire on the "from" side; "<x>.1" and "<x>.2" become "<x>" again and fixed
// lengths add up. Fails (changing nothing) when the splice has another number of wires or a shield drain.
// One undo step "Merge wires".
Result<Id> mergeAtSplice(HarnessDocument& doc, const Id& spliceId);

// Sets the diagram position of connectors, splices, terminals or components (ids of other objects are ignored); one
// undo step "Move".
void moveOnDiagram(HarnessDocument& doc, const std::vector<std::pair<Id, Point2>>& moves);

// Deletes any mix of connectors, splices, terminals, components, cables (with their cores) and wires as one undo step.
// Unknown ids are ignored. Returns the number of objects deleted.
std::size_t removeObjects(HarnessDocument& doc, const std::vector<Id>& ids);

// ---- sheet layout (DRW-07) ----------------------------------------------------------------------------------------

// Sets the placement of one view (replacing the previous one of the same sheet and view). Positions and sizes must be
// finite, 0..5000 mm. One undo step "Move view".
Result<void> placeView(HarnessDocument& doc, const ViewPlacement& v);
// Removes the placements of `sheet` (all sheets when empty): the views go back to their automatic positions.
void resetSheetLayout(HarnessDocument& doc, const std::string& sheet = {});

// ---- waivers (CHK-11) ---------------------------------------------------------------------------------------------

// Waives `check` on `object` with a reason (required); replaces an existing waiver of the same pair. One undo step.
Result<Id> addWaiver(HarnessDocument& doc, const Id& object, const std::string& check, const std::string& reason,
                     const std::string& author, const std::string& date);
Result<void> removeWaiver(HarnessDocument& doc, const Id& object, const std::string& check);
// Removes waivers whose object no longer exists (called by the delete operations, inside their undo step).
void dropOrphanWaivers(HarnessDocument& doc);

// ---- naming rules (NET-20) ----------------------------------------------------------------------------------------

struct NamingRules {
    // Wire numbering: `pattern` with {n} (the number, zero-padded to `digits`), {from}, {to}, {signal}.
    bool renumber = false;
    std::string pattern = "W{n}";
    int start = 1;
    int step = 1;
    int digits = 0;
    bool orderByFrom = true;     // number in natural order of the "from" end (P1.1, P1.2, P2.1...); else table order
    bool skipCableCores = true;  // cores keep their cable names (C1.1)
    // Colours by signal: the first pattern that matches the signal name (case-insensitive, * and ? wildcards) gives
    // the colour. Only wires without a colour change unless `overwriteColours`.
    std::vector<std::pair<std::string, std::string>> colourBySignal;
    bool overwriteColours = false;
};

struct NamingResult {
    int renamed = 0;
    int recoloured = 0;
};

// Applies the rules as one undo step "Apply naming rules". Fails, changing nothing, when the pattern has no {n}
// and would give two wires the same name, or when the result clashes with a wire that is not renumbered.
Result<NamingResult> applyNamingRules(HarnessDocument& doc, const NamingRules& rules);

// Case-insensitive match with * (any run) and ? (one character).
bool globMatch(std::string_view pattern, std::string_view text);

}  // namespace lvd::core::ops
