// SPDX-License-Identifier: Apache-2.0
#pragma once
// Design checks that need the library (SPEC CHK-01..11). Qt-free; the problems panel and
// `lvdharness-cli check` both call run().
//
// Implemented (M1): structural integrity (core::validate), unresolved part numbers (LIB-02), wire gauge
// against the cavity and contact range (CHK-02), several wires in one cavity (CHK-03), cavities that the
// part does not have, wires in cavities declared empty, wired cavities without a contact and unused cavities
// without a treatment (CHK-04), open wire ends and zero lengths (CHK-08), mates that are not in the project
// (PRJ-04).
// M2: mating with the unit connector: gender, shell, insert arrangement, polarization, family (CHK-05); bundle
// diameter against backshell "cable_entry_mm" and covering "id_max_mm"/"id_min_mm" (CHK-06); part "status"
// obsolete, nfnd, not_approved, restricted (CHK-10); waivers from the harness mark issues as waived (CHK-11).
// Signal names across a mated pair are compared when the unit connector lists its pin signals.
// NET-09: single wires that look like a differential pair are suggested for twisting (warning, waivable).
// M3: bends of a 3D path tighter than the minimum bend radius of the segment (CHK-07, layout::minBendRadius).

#include <optional>
#include <string>
#include <vector>

#include "core/harness.h"
#include "core/validate.h"
#include "lib/library.h"

namespace lvd::checks {

std::vector<core::Issue> run(const core::Harness& h, const lib::Library& library,
                             const core::Project* project = nullptr);

// CHK-05: how a harness connector part and the unit connector part it plugs into disagree. Texts are English,
// phrased after the pair ("both have pin contacts").
struct MateProblem {
    core::Severity severity;
    std::string text;
};
std::vector<MateProblem> mateProblems(const lib::Part& harnessPart, const lib::Part& unitPart);

// CHK-05 signals across a mated pair, when the unit connector lists pin signals: a unit pin with a signal whose
// cavity is not wired or carries another signal (case-insensitive), and a harness signal on a pin where the unit
// has none. English messages.
std::vector<std::string> signalProblems(const core::Harness& h, const core::Connector& c, const core::UnitConnector& u,
                                        const std::string& unitRefdes);

// PRJ-05 system view: every mated pair of the project, then the unit connectors no harness plugs into (harness
// empty). Sorted by unit and connector.
struct Connection {
    std::string unit, unitConnector, unitPart;
    std::string harness, connector, connectorPart;
    std::vector<std::string> problems;  // mating problems, a missing unit connector, a connector mated twice
};
std::vector<Connection> systemConnections(const core::Project& p, const std::vector<std::pair<std::string, const core::Harness*>>& harnesses,
                                          const lib::Library& library);

// NET-09: two single wires that look like a differential pair from their signal names (CAN_H/CAN_L, X_P/X_N,
// X+/X- or X+/X−, case-insensitive) and run between the same two objects. `positive` is the H/P/+ wire; the
// suggestion is reported on it (code NET-09), so a waiver there means "not a pair".
struct PairSuggestion {
    core::Id positive;
    core::Id negative;
};
std::vector<PairSuggestion> differentialPairs(const core::Harness& h);

// AWG of a wire from its part (or from its cable's part for a core); nullopt when unknown.
std::optional<double> partAwg(const core::Harness& h, const core::Wire& w, const lib::Library& library);
// The part's AWG, otherwise the wire's own `gauge` (a wire chosen by gauge only, NET-05).
std::optional<double> wireAwg(const core::Harness& h, const core::Wire& w, const lib::Library& library);

}  // namespace lvd::checks
