// SPDX-License-Identifier: Apache-2.0
#pragma once
// Flat (ribbon) cables on mass-termination connectors (SPEC NET-22..24, CHK-13): the library side. A flat cable part
// has the attributes `flat` (true), `conductors`, `pitch_mm`, `awg` and `core_colors`; a connector it can be
// terminated on has `termination` "idc", `cable_pitch_mm` and `conductor_map` (the cavity of conductor 1, 2 ...).

#include <string>
#include <vector>

#include "core/error.h"
#include "core/harness.h"
#include "core/ops.h"
#include "lib/library.h"

namespace lvd::lib {

// True for a flat cable part.
bool isFlatCable(const Part& p);
// The conductor map of a mass-termination connector part (empty when it has none).
std::vector<std::string> conductorMap(const Part& p);

// The termination of flat cable `cablePart` on the connectors `stops` (ids, from end A): each connector's conductor
// map gives the cavities of conductors 1..n. Fails with a message when the part is not a flat cable, a connector is
// missing, has no part, no conductor map, or fewer positions than the cable has conductors. `cable` and `name` are
// passed through (an existing flat cable to terminate again; a name for a new one).
core::Result<core::ops::FlatCableSpec> flatCableSpec(const core::Harness& h, const Library& library, const core::PartRef& cablePart,
                                                     const std::vector<core::Id>& stops, const core::Id& cable = {},
                                                     const std::string& name = {});

}  // namespace lvd::lib
