// SPDX-License-Identifier: Apache-2.0
#include "checks/explain.h"

#include <cctype>

namespace lvd::checks {

const std::vector<CheckInfo>& checkCatalog() {
    static const std::vector<CheckInfo> kChecks = {
        {"CHK-02", "Wire gauge against the contact",
         "The gauge of every wire in a cavity is inside the wire range the contact accepts, and a gauge typed on a wire "
         "matches the gauge of its wire part.",
         "A wire too thin for the contact is not held by the crimp and pulls out; one too thick does not fit the crimp barrel.",
         "Choose a contact for the gauge (another contact part on the cavity), or a wire of a gauge the contact takes; "
         "make the typed gauge and the wire part agree."},
        {"CHK-03", "Wires in one cavity",
         "No more wires in a cavity than its contact takes (attribute max_wires, default 1); a flat cable passing through a "
         "daisy-chain connector counts once.",
         "Two wires in a contact made for one are not crimped reliably.",
         "Use a splice before the contact, a contact made for two wires, or move a wire to a free cavity."},
        {"CHK-04", "Contacts and unused cavities",
         "Wires end only on cavities the connector has; a wired cavity has a contact part and is not declared empty or "
         "plugged; an unused cavity has a declared treatment (empty, sealing plug or unwired contact).",
         "Sealed connectors leak through an open cavity, and the assembler needs to know what goes into each one.",
         "Set the contact of the cavity, or set the treatment of the unused cavities (set_pins treatment)."},
        {"CHK-05", "Mating with the unit connector",
         "A harness connector that mates with a unit connector of the project has the opposite gender, the same family, "
         "shell size, insert arrangement and polarization, and the same signal names pin by pin where the unit lists them.",
         "A wrong mate does not plug in, or plugs in with signals on the wrong pins.",
         "Change the connector part (gender, shell, insert, key), fix the pin names, or the unit pin list if the board changed."},
        {"CHK-06", "Bundle diameter",
         "The estimated bundle diameter of a segment fits the backshell cable entry or clamp range, the covering size "
         "(id_min/id_max) and the routing aids it passes through.",
         "A bundle too large does not go into the backshell or sleeve; one too small is not clamped and is not strain relieved.",
         "Choose a backshell, covering or clamp for the diameter shown, split the bundle, or give the wires their real outer "
         "diameter (attribute od_mm) when the estimate is wrong."},
        {"CHK-07", "Bend radius",
         "Every bend of a 3D path, behind connectors and at nodes with a corner, is no tighter than the minimum bend radius "
         "of the segment (ratio x outer diameter of its largest wire or cable).",
         "Tight bends crack insulation and shields and change the impedance of coax and twinax.",
         "Move the control points apart, add a through point, or route the segment another way."},
        {"CHK-08", "Open ends, lengths, names",
         "Every wire has both ends connected, a length above zero, and names are unique.",
         "An open end is either a mistake or must be finished (insulated and folded back), and a zero length cannot be cut.",
         "Connect the end; for a wire left open on purpose waive CHK-08 with the reason; give the length or route the wire "
         "along segments (Auto length)."},
        {"CHK-10", "Part status",
         "Parts that are obsolete, not for new design, not approved or restricted, and generic placeholder parts.",
         "A harness released with such parts cannot be bought or built as drawn.",
         "Choose an approved part, or the real part number instead of the generic one; waive with the reason if it is accepted."},
        {"CHK-11", "Waivers",
         "An issue of a check on an object can be waived with a recorded reason; waived issues are listed but not counted.",
         "Deliberate exceptions stay visible and explained instead of being lost in the warnings.",
         "Use add_waivers with the reason; remove the waiver when the cause is gone (waivers of deleted objects go with them).",
         false},
        {"CHK-12", "Backshell against its connector",
         "A backshell is made for the family and shell size of its connector, and a connector has at most one backshell.",
         "A backshell of another size does not thread or latch on the connector.",
         "Choose the backshell for the connector's family and shell size."},
        {"CHK-13", "Flat cable against its connectors",
         "The cable pitch matches the connectors, the conductor count fits the positions, and each conductor is on the cavity "
         "of the connector's conductor map.",
         "A flat cable on the wrong pitch or offset is not pierced correctly by the IDC contacts.",
         "Use make_flat_cable to terminate the cable again, or choose connectors of the cable's pitch and size."},
        {"LIB-02", "Part not found or of the wrong kind",
         "Every part number resolves in the library (built-in, company or project layer) and is of the kind its use needs.",
         "An unknown part cannot be checked, counted in the BOM or bought.",
         "Correct the part number, or add the part to the project library (add_part_record)."},
        {"NET-09", "Differential pair suggested",
         "Two wires whose signals look like a pair (_P/_N, +/-, _H/_L) and are not twisted together.",
         "Untwisted differential pairs pick up noise and radiate.",
         "Make them a twisted pair (make_cable), or waive NET-09 when they are a pair on purpose untwisted."},
        {"NET-17", "Topology and routing",
         "The topology has no loop, and every wire can be placed on the segments: a wire with one open end needs its own path.",
         "Lengths, bundle diameters and bend radii come from the routes; a wire on no segment is missing from all of them.",
         "Give the wire its path (route_wires), connect the topology, or cut the loop."},
        {"NET-18", "Wire cannot be routed for its length",
         "A wire with an Auto length has a route between the nodes of its ends.",
         "Without a route its length cannot be computed and the cut list is wrong.",
         "Add the segments between its ends (add_segment), or give the wire a fixed length."},
        {"PRJ-04", "Unit connector not in the project",
         "A harness connector mates with a unit connector that exists in the project.",
         "The mating check (CHK-05) and the system view need the unit side.",
         "Add the unit and its connector (set_unit), or remove the mate."},
    };
    return kChecks;
}

const CheckInfo* findCheck(std::string_view code) {
    for (const CheckInfo& c : checkCatalog()) {
        if (c.code.size() != code.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < code.size() && same; ++i)
            same = std::toupper(static_cast<unsigned char>(code[i])) == static_cast<unsigned char>(c.code[i]);
        if (same) return &c;
    }
    return nullptr;
}

}  // namespace lvd::checks
