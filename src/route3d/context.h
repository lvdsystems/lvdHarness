// SPDX-License-Identifier: Apache-2.0
#pragma once
// Mechanical context of the 3D stage (R3D-01): a STEP assembly read through io/step, tessellated into a
// render::Scene, with its product tree. Every component gets a path that stays the same when the file is read again
// ("Chassis/Bracket#2"), so that the hidden and transparent components of core::MechanicalContext survive.
// No Qt: the GUI loads a context on a worker thread and hands the result to the view (UI-06).

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/error.h"
#include "core/harness.h"
#include "core/progress.h"
#include "geom/shape.h"
#include "render/picking.h"
#include "render/scene.h"

namespace lvd::route3d {

struct ContextPart {
    std::string name;  // shown in the tree
    std::string path;  // unique in the tree, used by MechanicalContext::hidden / transparent
    int parent = -1;   // index in LoadedContext::parts; parents come before their children
    bool leaf = false;
    std::uint32_t rgba = 0;                       // colour of the part, 0xRRGGBBAA; 0 = none in the file
    std::uint32_t instanceRgba = 0;               // colour override of its instances; 0 = the face colours of the file
    std::vector<render::InstanceId> instances;  // leaf parts: one per body
};

struct InstanceShape {
    geom::Shape shape;      // the part's shape; mesh face keys are its face indices
    geom::Transform world;  // placement of the instance
};

struct LoadedContext {
    std::shared_ptr<render::Scene> scene;
    std::map<render::InstanceId, InstanceShape> shapes;  // every context instance (R3D-02 snapping)
    std::vector<ContextPart> parts;
    std::vector<std::string> warnings;  // English
    std::string sha256;                 // content hash of the file that was read
    std::size_t triangles = 0;
};

// Reads and tessellates the STEP (or IGES) file. Fails with a message on unreadable or hostile input; cancellable.
core::Result<LoadedContext> loadContext(const std::filesystem::path& file, const core::OpContext& ctx = {});

// Indices of the part `part` and of every part below it.
std::vector<int> subtree(const LoadedContext& c, int part);

// Shows, hides and ghosts the instances as the record says: a hidden or transparent assembly applies to every part
// below it.
void applyState(LoadedContext& c, const core::MechanicalContext& state);

// R3D-02: what a click on the context snaps a connector to. A cylindrical face (a hole, a pin, a round boss): the
// point of its axis nearest to the click, the axis turned towards the viewer; a plane: the click and its outward
// normal; anything else: the click and the normal of the triangle there (turned towards the viewer). `axis` is the
// connector axis (from its mating face to its rear: out of the panel, towards the viewer).
struct Snap {
    core::Point3 point;
    core::Point3 axis{0, 0, 1};
    bool hole = false;
    double radius = 0.0;  // of the cylinder
};
Snap snapAt(const LoadedContext& c, const render::PickResult& hit, const render::Vec3& towardsViewer);

// Index of the context part whose name is `name` (case-insensitive), or ends with it after a space, '-', '_' or
// ':'; -1 when none. Used to put a connector on its mating connector, named after the unit connector (R3D-02).
int findPart(const LoadedContext& c, const std::string& name);
// World bounds centre of a part and everything below it; nullopt when it has no visible geometry.
std::optional<core::Point3> partCentre(const LoadedContext& c, int part);

// Lower-case hex SHA-256 of a file (relink by hash); empty when the file cannot be read.
std::string fileSha256(const std::filesystem::path& file);

}  // namespace lvd::route3d
