// SPDX-License-Identifier: Apache-2.0
#include "core/harness_io.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <span>
#include <system_error>
#include <utility>

namespace lvd::core {

namespace fs = std::filesystem;

namespace {

// ---- enum names --------------------------------------------------------------------------------------------

template <typename E>
using Names = std::span<const std::pair<E, std::string_view>>;

constexpr std::pair<CavityTreatment, std::string_view> kCavityTreatment[] = {
    {CavityTreatment::Wired, "wired"},
    {CavityTreatment::Empty, "empty"},
    {CavityTreatment::Plug, "plug"},
    {CavityTreatment::UnwiredContact, "unwired_contact"}};
constexpr std::pair<PinDirection, std::string_view> kPinDirection[] = {
    {PinDirection::Passive, "passive"}, {PinDirection::In, "in"}, {PinDirection::Out, "out"}, {PinDirection::InOut, "inout"}};
constexpr std::pair<SpliceKind, std::string_view> kSpliceKind[] = {{SpliceKind::Inline, "inline"},
                                                                   {SpliceKind::End, "end"}};
constexpr std::pair<TerminalKind, std::string_view> kTerminalKind[] = {
    {TerminalKind::Ring, "ring"},       {TerminalKind::Spade, "spade"},
    {TerminalKind::Ferrule, "ferrule"}, {TerminalKind::Lug, "lug"},
    {TerminalKind::FlyingLead, "flying_lead"}, {TerminalKind::Other, "other"}};
constexpr std::pair<Endpoint::Kind, std::string_view> kEndpointKind[] = {{Endpoint::Kind::Open, "open"},
                                                                         {Endpoint::Kind::Cavity, "cavity"},
                                                                         {Endpoint::Kind::Splice, "splice"},
                                                                         {Endpoint::Kind::Terminal, "terminal"},
                                                                         {Endpoint::Kind::Component, "component"}};
constexpr std::pair<ComponentKind, std::string_view> kComponentKind[] = {{ComponentKind::Diode, "diode"},
                                                                         {ComponentKind::Resistor, "resistor"},
                                                                         {ComponentKind::Fuse, "fuse"},
                                                                         {ComponentKind::Other, "other"}};
constexpr std::pair<WireKind, std::string_view> kWireKind[] = {{WireKind::Copper, "copper"},
                                                               {WireKind::Fibre, "fibre"}};
constexpr std::pair<LengthMode, std::string_view> kLengthMode[] = {{LengthMode::Fixed, "fixed"},
                                                                   {LengthMode::Auto, "auto"}};
constexpr std::pair<ShieldTermination, std::string_view> kShieldTermination[] = {
    {ShieldTermination::Floating, "floating"},
    {ShieldTermination::Pigtail, "pigtail"},
    {ShieldTermination::SolderSleeve, "solder_sleeve"},
    {ShieldTermination::Band, "band"}};
constexpr std::pair<CableKind, std::string_view> kCableKind[] = {
    {CableKind::Multicore, "multicore"},     {CableKind::TwistedPair, "twisted_pair"},
    {CableKind::TwistedTriple, "twisted_triple"}, {CableKind::TwistedQuad, "twisted_quad"},
    {CableKind::Coax, "coax"},               {CableKind::Twinax, "twinax"},
    {CableKind::Quadrax, "quadrax"},         {CableKind::Fibre, "fibre"},
    {CableKind::Flat, "flat"}};
constexpr std::pair<NodeKind, std::string_view> kNodeKind[] = {{NodeKind::Connector, "connector"},
                                                               {NodeKind::Splice, "splice"},
                                                               {NodeKind::Terminal, "terminal"},
                                                               {NodeKind::Branch, "branch"},
                                                               {NodeKind::Component, "component"}};
constexpr std::pair<HarnessStatus, std::string_view> kHarnessStatus[] = {{HarnessStatus::Draft, "draft"},
                                                                         {HarnessStatus::Released, "released"}};
constexpr std::pair<BarcodeKind, std::string_view> kBarcodeKind[] = {{BarcodeKind::None, "none"},
                                                                     {BarcodeKind::Code128, "code128"},
                                                                     {BarcodeKind::QrCode, "qr"},
                                                                     {BarcodeKind::DataMatrix, "datamatrix"}};
constexpr std::pair<LabelKind, std::string_view> kLabelKind[] = {{LabelKind::Identification, "identification"},
                                                                 {LabelKind::Custom, "custom"}};

template <typename E>
std::string_view nameOf(Names<E> names, E v) {
    for (const auto& [e, n] : names)
        if (e == v) return n;
    return "?";
}

template <typename E>
std::optional<E> parseName(Names<E> names, std::string_view text) {
    for (const auto& [e, n] : names)
        if (n == text) return e;
    return std::nullopt;
}

template <typename E>
std::string allNames(Names<E> names) {
    std::string s;
    for (const auto& [e, n] : names) {
        if (!s.empty()) s += ", ";
        s += n;
    }
    return s;
}

// ---- writing helpers ---------------------------------------------------------------------------------------

void setIf(Json& o, const char* key, const std::string& v) {
    if (!v.empty()) o.set(key, v);
}

Json partJson(const PartRef& p) {
    Json o = Json::object();
    setIf(o, "library", p.library);
    o.set("mpn", p.mpn);
    return o;
}

void setPart(Json& o, const char* key, const PartRef& p) {
    if (!p.empty() || !p.library.empty()) o.set(key, partJson(p));
}

void setPoint(Json& o, const char* key, const std::optional<Point2>& p) {
    if (!p) return;
    Json j = Json::object();
    j.set("x", p->x);
    j.set("y", p->y);
    o.set(key, std::move(j));
}

Json point3Json(const Point3& p) {
    Json j = Json::object();
    j.set("x", p.x);
    j.set("y", p.y);
    j.set("z", p.z);
    return j;
}

Json idList(const std::vector<Id>& ids) {
    Json a = Json::array();
    for (const Id& id : ids) a.push(id);
    return a;
}

// Endpoint: absent = open; otherwise exactly one of "connector" (+ "cavity"), "splice", "terminal".
void setEndpoint(Json& o, const char* key, const Endpoint& e) {
    Json j = Json::object();
    switch (e.kind) {
        case Endpoint::Kind::Open: return;
        case Endpoint::Kind::Cavity:
            j.set("connector", e.target);
            j.set("cavity", e.cavity);
            break;
        case Endpoint::Kind::Splice: j.set("splice", e.target); break;
        case Endpoint::Kind::Terminal: j.set("terminal", e.target); break;
        case Endpoint::Kind::Component:
            j.set("component", e.target);
            j.set("pin", e.cavity);
            break;
    }
    o.set(key, std::move(j));
}

template <typename T, typename F>
Json listJson(const std::vector<T>& items, F&& fn) {
    Json a = Json::array();
    for (const T& t : items) a.push(fn(t));
    return a;
}

Json header(std::string_view format, int version) {
    Json o = Json::object();
    o.set("format", std::string(format));
    o.set("version", version);
    return o;
}

// ---- reading helpers ---------------------------------------------------------------------------------------

constexpr std::size_t kMaxErrors = 20;
constexpr std::size_t kMaxIdLength = 128;

class Reader {
public:
    explicit Reader(ReadReport* report) : m_report(report) {}

    void error(const std::string& path, const std::string& msg) {
        if (m_errors.size() < kMaxErrors) m_errors.push_back(path + ": " + msg);
    }
    void warn(const std::string& path, const std::string& msg) {
        if (m_report && m_report->warnings.size() < 200) m_report->warnings.push_back(path + ": " + msg);
    }
    bool ok() const { return m_errors.empty(); }
    Error failure() const {
        std::string msg = m_errors.front();
        if (m_errors.size() > 1) msg += " (and " + std::to_string(m_errors.size() - 1) + " more errors)";
        return Error{ErrorCode::InvalidFormat, msg};
    }

    // `j` must be an object; keys outside `known` are reported as warnings and ignored.
    bool object(const Json& j, const std::string& path, std::initializer_list<std::string_view> known) {
        if (!j.isObject()) {
            error(path, "expected an object");
            return false;
        }
        for (const auto& [k, v] : j.members()) {
            bool found = false;
            for (std::string_view n : known)
                if (n == k) {
                    found = true;
                    break;
                }
            if (!found) warn(path + "." + k, "unknown key ignored");
        }
        return true;
    }

    std::string str(const Json& o, const char* key, const std::string& path, bool required = false) {
        const Json* v = o.find(key);
        if (!v || v->isNull()) {
            if (required) error(path + "." + key, "missing");
            return {};
        }
        if (!v->isString()) {
            error(path + "." + key, "expected a string");
            return {};
        }
        return v->str();
    }

    Id id(const Json& o, const char* key, const std::string& path, bool required = true) {
        std::string s = str(o, key, path, required);
        if (s.empty()) {
            if (required && o.find(key) && o.find(key)->isString()) error(path + "." + key, "empty id");
            return s;
        }
        if (s.size() > kMaxIdLength) {
            error(path + "." + key, "id too long");
            return {};
        }
        for (unsigned char c : s)
            if (c < 0x21 || c == 0x7f) {
                error(path + "." + key, "id contains spaces or control characters");
                return {};
            }
        return s;
    }

    double num(const Json& o, const char* key, const std::string& path, double def, bool nonNegative) {
        const Json* v = o.find(key);
        if (!v || v->isNull()) return def;
        if (!v->isNumber()) {
            error(path + "." + key, "expected a number");
            return def;
        }
        if (nonNegative && v->num() < 0) {
            error(path + "." + key, "must not be negative");
            return def;
        }
        return v->num();
    }

    template <typename E>
    E enumeration(const Json& o, const char* key, const std::string& path, Names<E> names, E def) {
        const std::string s = str(o, key, path);
        if (s.empty()) return def;
        if (auto e = parseName(names, s)) return *e;
        error(path + "." + key, "unknown value \"" + s + "\" (expected one of: " + allNames(names) + ")");
        return def;
    }

    // nullptr when the key is absent (not an error) or has the wrong type (error).
    const Json::Array* array(const Json& o, const char* key, const std::string& path) {
        const Json* v = o.find(key);
        if (!v || v->isNull()) return nullptr;
        if (!v->isArray()) {
            error(path + "." + key, "expected an array");
            return nullptr;
        }
        return &v->items();
    }

    PartRef part(const Json& o, const char* key, const std::string& path) {
        PartRef p;
        const Json* v = o.find(key);
        if (!v || v->isNull()) return p;
        const std::string pp = path + "." + key;
        if (!object(*v, pp, {"library", "mpn"})) return p;
        p.library = str(*v, "library", pp);
        p.mpn = str(*v, "mpn", pp);
        return p;
    }

    std::optional<Point2> point(const Json& o, const char* key, const std::string& path) {
        const Json* v = o.find(key);
        if (!v || v->isNull()) return std::nullopt;
        const std::string pp = path + "." + key;
        if (!object(*v, pp, {"x", "y"})) return std::nullopt;
        constexpr double kLimit = 1e7;
        Point2 p{num(*v, "x", pp, 0.0, false), num(*v, "y", pp, 0.0, false)};
        if (std::fabs(p.x) > kLimit || std::fabs(p.y) > kLimit) {
            error(pp, "coordinates out of range");
            return std::nullopt;
        }
        return p;
    }

    // {x, y, z} at `pp` (an object already found).
    std::optional<Point3> point3At(const Json& v, const std::string& pp) {
        if (!object(v, pp, {"x", "y", "z"})) return std::nullopt;
        for (const char* k : {"x", "y", "z"})
            if (!v.find(k)) {
                error(pp + "." + k, "missing coordinate");
                return std::nullopt;
            }
        constexpr double kLimit = 1e7;
        Point3 p{num(v, "x", pp, 0.0, false), num(v, "y", pp, 0.0, false), num(v, "z", pp, 0.0, false)};
        if (std::fabs(p.x) > kLimit || std::fabs(p.y) > kLimit || std::fabs(p.z) > kLimit) {
            error(pp, "coordinates out of range");
            return std::nullopt;
        }
        return p;
    }

    std::optional<Point3> point3(const Json& o, const char* key, const std::string& path) {
        const Json* v = o.find(key);
        if (!v || v->isNull()) return std::nullopt;
        return point3At(*v, path + "." + key);
    }

    std::vector<Id> ids(const Json& o, const char* key, const std::string& path) {
        std::vector<Id> out;
        const Json::Array* a = array(o, key, path);
        if (!a) return out;
        for (std::size_t i = 0; i < a->size(); ++i) {
            const Json& e = (*a)[i];
            if (!e.isString() || e.str().empty()) {
                error(path + "." + key + "[" + std::to_string(i) + "]", "expected an id string");
                continue;
            }
            out.push_back(e.str());
        }
        return out;
    }

    Endpoint endpoint(const Json& o, const char* key, const std::string& path) {
        const Json* v = o.find(key);
        if (!v || v->isNull()) return Endpoint::open();
        const std::string pp = path + "." + key;
        if (!object(*v, pp, {"connector", "cavity", "splice", "terminal", "component", "pin"})) return {};
        const int n = (v->find("connector") ? 1 : 0) + (v->find("splice") ? 1 : 0) + (v->find("terminal") ? 1 : 0) +
                      (v->find("component") ? 1 : 0);
        if (n != 1) {
            error(pp, "needs exactly one of \"connector\", \"splice\", \"terminal\" or \"component\"");
            return {};
        }
        if (v->find("pin") && !v->find("component")) error(pp + ".pin", "only allowed with \"component\"");
        if (v->find("component")) {
            if (v->find("cavity")) error(pp + ".cavity", "a component end has a \"pin\", not a \"cavity\"");
            Endpoint e = Endpoint::atComponent(id(*v, "component", pp), str(*v, "pin", pp, true));
            if (e.cavity.empty() && v->find("pin")) error(pp + ".pin", "empty pin name");
            return e;
        }
        if (v->find("connector")) {
            Endpoint e = Endpoint::atCavity(id(*v, "connector", pp), str(*v, "cavity", pp, true));
            if (e.cavity.empty() && v->find("cavity")) error(pp + ".cavity", "empty cavity name");
            return e;
        }
        if (v->find("cavity")) error(pp + ".cavity", "only allowed with \"connector\"");
        if (v->find("splice")) return Endpoint::atSplice(id(*v, "splice", pp));
        return Endpoint::atTerminal(id(*v, "terminal", pp));
    }

    // Calls fn(element, path) for each element of the array `key`.
    template <typename F>
    void each(const Json& o, const char* key, const std::string& path, F&& fn) {
        const Json::Array* a = array(o, key, path);
        if (!a) return;
        for (std::size_t i = 0; i < a->size(); ++i) {
            if (m_errors.size() >= kMaxErrors) return;
            fn((*a)[i], path + "." + key + "[" + std::to_string(i) + "]");
        }
    }

private:
    ReadReport* m_report;
    std::vector<std::string> m_errors;
};

// Checks "format" and "version" and migrates older documents to the current version (PRJ-11).
using MigrationStep = Result<Json> (*)(Json);

Result<Json> checkAndMigrate(const Json& doc, std::string_view format, int current,
                             std::span<const MigrationStep> steps) {
    if (!doc.isObject()) return fail(ErrorCode::InvalidFormat, "document is not a JSON object");
    if (doc.str("format") != format)
        return fail(ErrorCode::InvalidFormat, "not an " + std::string(format) + " file (\"format\" is \"" +
                                                  doc.str("format") + "\")");
    const Json* v = doc.find("version");
    if (!v || !v->isNumber() || v->num() < 1 || v->num() != std::floor(v->num()) || v->num() > 1e6)
        return fail(ErrorCode::InvalidFormat, "missing or invalid \"version\"");
    const int version = static_cast<int>(v->num());
    if (version > current)
        return fail(ErrorCode::SchemaVersion, "the file has format version " + std::to_string(version) +
                                                  "; this build reads up to version " + std::to_string(current) +
                                                  ". Open it with a newer lvdHarness.");
    Json out = doc;
    for (int from = version; from < current; ++from) {
        const auto idx = static_cast<std::size_t>(from - 1);
        if (idx >= steps.size()) return fail(ErrorCode::Internal, "missing migration step");
        auto next = steps[idx](std::move(out));
        if (!next) return next;
        out = std::move(*next);
    }
    return out;
}

// Index i migrates version i+1 to i+2. Version 1 is the first format: no steps yet.
// Version 1 -> 2 (LIB-13): every part reference {"library", "mpn"} to a generic built-in part takes its GEN- number.
Json renameParts(const Json& j) {
    if (j.isArray()) {
        Json out = Json::array();
        for (const Json& e : j.items()) out.push(renameParts(e));
        return out;
    }
    if (!j.isObject()) return j;
    const Json* mpn = j.find("mpn");
    bool isRef = mpn && mpn->isString();
    for (const auto& [k, v] : j.members()) isRef = isRef && (k == "mpn" || k == "library");
    Json out = Json::object();
    for (const auto& [k, v] : j.members()) {
        if (isRef && k == "mpn")
            if (std::string renamed = renamedGenericPart(v.str()); !renamed.empty()) {
                out.set(k, Json(std::move(renamed)));
                continue;
            }
        out.set(k, renameParts(v));
    }
    return out;
}

Result<Json> harnessV1toV2(Json doc) {
    Json out = Json::object();
    for (const auto& [k, v] : doc.members()) out.set(k, k == "version" ? Json(2) : renameParts(v));
    return out;
}

// Version 2 -> 3: cable kind "flat" and its "stops" (NET-22..24); nothing to change in older files.
Result<Json> harnessV2toV3(Json doc) {
    Json out = Json::object();
    for (const auto& [k, v] : doc.members()) out.set(k, k == "version" ? Json(3) : v);
    return out;
}

constexpr MigrationStep kHarnessSteps[] = {&harnessV1toV2, &harnessV2toV3};
constexpr std::span<const MigrationStep> kHarnessMigrations{kHarnessSteps};
constexpr std::span<const MigrationStep> kProjectMigrations{};

// Manual bends of a line in the netlist diagram (key "diagram_path"): [{x, y}, ...].
Json pointList(const std::vector<Point2>& pts) {
    Json a = Json::array();
    for (const Point2& pt : pts) {
        Json q = Json::object();
        q.set("x", pt.x);
        q.set("y", pt.y);
        a.push(std::move(q));
    }
    return a;
}

std::vector<Point2> readBends(Reader& r, const Json& j, const std::string& p, const char* key = "diagram_path",
                              std::size_t maxPoints = 256) {
    std::vector<Point2> out;
    const Json::Array* a = r.array(j, key, p);
    if (!a) return out;
    if (a->size() > maxPoints) {
        r.error(p + "." + key, "more than " + std::to_string(maxPoints) + " points");
        return out;
    }
    for (std::size_t i = 0; i < a->size(); ++i) {
        const std::string pp = p + "." + key + "[" + std::to_string(i) + "]";
        const Json& e = (*a)[i];
        if (!r.object(e, pp, {"x", "y"})) continue;
        const Point2 pt{r.num(e, "x", pp, 0.0, false), r.num(e, "y", pp, 0.0, false)};
        if (std::fabs(pt.x) > 1e7 || std::fabs(pt.y) > 1e7) r.error(pp, "coordinates out of range");
        else out.push_back(pt);
    }
    return out;
}

}  // namespace

// ---- enum names (public) -----------------------------------------------------------------------------------

std::string_view toString(CavityTreatment v) { return nameOf<CavityTreatment>(kCavityTreatment, v); }
std::string_view toString(SpliceKind v) { return nameOf<SpliceKind>(kSpliceKind, v); }
std::string_view toString(TerminalKind v) { return nameOf<TerminalKind>(kTerminalKind, v); }
std::string_view toString(Endpoint::Kind v) { return nameOf<Endpoint::Kind>(kEndpointKind, v); }
std::string_view toString(ComponentKind v) { return nameOf<ComponentKind>(kComponentKind, v); }
std::string_view toString(WireKind v) { return nameOf<WireKind>(kWireKind, v); }
std::string_view toString(LengthMode v) { return nameOf<LengthMode>(kLengthMode, v); }
std::string_view toString(ShieldTermination v) { return nameOf<ShieldTermination>(kShieldTermination, v); }
std::string_view toString(CableKind v) { return nameOf<CableKind>(kCableKind, v); }
std::string_view toString(NodeKind v) { return nameOf<NodeKind>(kNodeKind, v); }
std::string_view toString(HarnessStatus v) { return nameOf<HarnessStatus>(kHarnessStatus, v); }
std::string_view toString(BarcodeKind v) { return nameOf<BarcodeKind>(kBarcodeKind, v); }
std::string_view toString(LabelKind v) { return nameOf<LabelKind>(kLabelKind, v); }

// ---- harness: write ----------------------------------------------------------------------------------------

std::string contextProblem(const MechanicalContext& c) {
    if (c.file.empty()) return "the mechanical context needs a file";
    const fs::path rel = fs::path(c.file);
    // Drive letters and leading separators are checked by hand: they are not absolute paths on every system.
    if (rel.is_absolute() || rel.has_root_name() || rel.has_root_directory() || c.file.find(':') != std::string::npos ||
        c.file.front() == '/' || c.file.front() == '\\')
        return "the mechanical context path must be relative to the harness file";
    if (!c.sha256.empty()) {
        const bool hex = c.sha256.size() == 64 && std::all_of(c.sha256.begin(), c.sha256.end(), [](char ch) {
            return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
        });
        if (!hex) return "the mechanical context hash must be 64 lower-case hex digits";
    }
    constexpr std::size_t kMaxPaths = 100000;
    if (c.hidden.size() > kMaxPaths || c.transparent.size() > kMaxPaths) return "too many component paths";
    for (const auto* list : {&c.hidden, &c.transparent})
        for (const std::string& p : *list)
            if (p.empty() || p.size() > 4096) return "invalid component path";
    return {};
}

Json toJson(const Harness& h) {
    Json o = header(kHarnessFormat, kHarnessFormatVersion);
    o.set("id", h.id);
    o.set("part_number", h.info.partNumber);
    o.set("revision", h.info.revision);
    o.set("title", h.info.title);
    setIf(o, "author", h.info.author);
    o.set("status", std::string(toString(h.info.status)));
    setIf(o, "notes", h.info.notes);
    o.set("history", listJson(h.info.history, [](const RevisionEntry& r) {
              Json j = Json::object();
              j.set("revision", r.revision);
              setIf(j, "date", r.date);
              setIf(j, "author", r.author);
              setIf(j, "description", r.description);
              return j;
          }));

    if (h.board != BoardSettings{}) {
        Json b = Json::object();
        b.set("width", h.board.width);
        b.set("height", h.board.height);
        b.set("peg_spacing", h.board.pegSpacing);
        if (!h.board.extraPegs.empty()) b.set("extra_pegs", pointList(h.board.extraPegs));
        if (!h.board.removedPegs.empty()) b.set("removed_pegs", pointList(h.board.removedPegs));
        o.set("board", std::move(b));
    }
    if (h.context) {  // R3D-01
        Json c = Json::object();
        c.set("file", h.context->file);
        setIf(c, "sha256", h.context->sha256);
        auto strings = [](const std::vector<std::string>& v) {
            Json a = Json::array();
            for (const std::string& s : v) a.push(Json(s));
            return a;
        };
        if (!h.context->hidden.empty()) c.set("hidden", strings(h.context->hidden));
        if (!h.context->transparent.empty()) c.set("transparent", strings(h.context->transparent));
        o.set("context", std::move(c));
    }
    if (h.labelRules != LabelSettings{}) {
        auto rule = [](const LabelRule& r) {
            Json j = Json::object();
            j.set("enabled", r.enabled);
            j.set("text", r.text);
            setPart(j, "stock", r.stock);
            j.set("offset", r.offset);
            if (r.barcode != BarcodeKind::None) j.set("barcode", std::string(toString(r.barcode)));
            return j;
        };
        Json l = Json::object();
        l.set("wire_marker", rule(h.labelRules.wireMarker));
        l.set("connector_flag", rule(h.labelRules.connectorFlag));
        setIf(l, "cage", h.labelRules.cage);
        o.set("label_rules", std::move(l));
    }
    o.set("connectors", listJson(h.connectors, [](const Connector& c) {
              Json j = Json::object();
              j.set("id", c.id);
              j.set("refdes", c.refdes);
              setPart(j, "part", c.part);
              if (!c.mate.empty() || !c.mate.unit.empty()) {
                  Json m = Json::object();
                  setIf(m, "unit", c.mate.unit);
                  m.set("connector", c.mate.connector);
                  j.set("mate", std::move(m));
              }
              if (!c.cavities.empty())
                  j.set("cavities", listJson(c.cavities, [](const CavityUse& u) {
                            Json k = Json::object();
                            k.set("cavity", u.cavity);
                            setPart(k, "contact", u.contact);
                            if (u.treatment != CavityTreatment::Wired)
                                k.set("treatment", std::string(toString(u.treatment)));
                            setIf(k, "name", u.name);
                            if (u.direction != PinDirection::Passive)
                                k.set("direction", std::string(nameOf<PinDirection>(kPinDirection, u.direction)));
                            setIf(k, "notes", u.notes);
                            return k;
                        }));
              if (!c.accessories.empty()) j.set("accessories", listJson(c.accessories, partJson));
              setPoint(j, "diagram", c.diagram);
              if (c.allowance > 0) j.set("allowance", c.allowance);
              setIf(j, "notes", c.notes);
              return j;
          }));

    o.set("splices", listJson(h.splices, [](const Splice& s) {
              Json j = Json::object();
              j.set("id", s.id);
              j.set("name", s.name);
              j.set("kind", std::string(toString(s.kind)));
              setPart(j, "part", s.part);
              setPoint(j, "diagram", s.diagram);
              setIf(j, "notes", s.notes);
              return j;
          }));

    o.set("terminals", listJson(h.terminals, [](const Terminal& t) {
              Json j = Json::object();
              j.set("id", t.id);
              j.set("name", t.name);
              j.set("kind", std::string(toString(t.kind)));
              setPart(j, "part", t.part);
              setPoint(j, "diagram", t.diagram);
              setIf(j, "notes", t.notes);
              return j;
          }));

    if (!h.components.empty())  // optional key: files without components stay as they were
        o.set("components", listJson(h.components, [](const Component& c) {
                  Json j = Json::object();
                  j.set("id", c.id);
                  j.set("name", c.name);
                  j.set("kind", std::string(toString(c.kind)));
                  setPart(j, "part", c.part);
                  setIf(j, "value", c.value);
                  setPoint(j, "diagram", c.diagram);
                  setIf(j, "notes", c.notes);
                  return j;
              }));

    o.set("cables", listJson(h.cables, [](const Cable& c) {
              Json j = Json::object();
              j.set("id", c.id);
              j.set("name", c.name);
              j.set("kind", std::string(toString(c.kind)));
              setPart(j, "part", c.part);
              j.set("cores", idList(c.cores));
              if (c.shield.present) {
                  Json s = Json::object();
                  auto end = [](const ShieldEnd& e) {
                      Json k = Json::object();
                      k.set("termination", std::string(toString(e.termination)));
                      setEndpoint(k, "to", e.to);
                      if (!e.diagramPath.empty()) k.set("diagram_path", pointList(e.diagramPath));
                      return k;
                  };
                  s.set("a", end(c.shield.a));
                  s.set("b", end(c.shield.b));
                  j.set("shield", std::move(s));
              }
              if (c.impedance > 0) j.set("impedance", c.impedance);
              setIf(j, "in", c.in);
              if (!c.stops.empty()) j.set("stops", idList(c.stops));
              if (c.diagramCompact) j.set("diagram_view", std::string(*c.diagramCompact ? "compact" : "expanded"));
              setIf(j, "notes", c.notes);
              return j;
          }));

    o.set("wires", listJson(h.wires, [](const Wire& w) {
              Json j = Json::object();
              j.set("id", w.id);
              j.set("name", w.name);
              if (w.kind != WireKind::Copper) j.set("kind", std::string(toString(w.kind)));
              setEndpoint(j, "from", w.from);
              setEndpoint(j, "to", w.to);
              setPart(j, "part", w.part);
              if (w.gauge) j.set("gauge", *w.gauge);
              setIf(j, "color", w.color);
              setIf(j, "signal", w.signal);
              j.set("length", w.length);
              if (w.lengthMode != LengthMode::Fixed) j.set("length_mode", std::string(toString(w.lengthMode)));
              setIf(j, "cable", w.cable);
              if (!w.path.empty()) j.set("path", idList(w.path));
              if (!w.diagramPath.empty()) j.set("diagram_path", pointList(w.diagramPath));
              setIf(j, "notes", w.notes);
              return j;
          }));

    o.set("nodes", listJson(h.nodes, [](const Node& n) {
              Json j = Json::object();
              j.set("id", n.id);
              setIf(j, "name", n.name);
              j.set("kind", std::string(toString(n.kind)));
              setIf(j, "ref", n.ref);
              setPoint(j, "position", n.position);
              if (n.position3d) j.set("position_3d", point3Json(*n.position3d));
              if (n.axis3d) j.set("axis_3d", point3Json(*n.axis3d));
              if (n.roll3d) j.set("roll_3d", *n.roll3d);
              return j;
          }));

    o.set("segments", listJson(h.segments, [](const Segment& s) {
              Json j = Json::object();
              j.set("id", s.id);
              setIf(j, "name", s.name);
              j.set("a", s.a);
              j.set("b", s.b);
              j.set("length", s.length);
              if (!s.fixed) j.set("fixed", false);
              if (!s.path3d.empty()) {
                  Json a = Json::array();
                  for (const Point3& q : s.path3d) a.push(point3Json(q));
                  j.set("path_3d", std::move(a));
              }
              return j;
          }));

    o.set("coverings", listJson(h.coverings, [](const Covering& c) {
              Json j = Json::object();
              j.set("id", c.id);
              j.set("segment", c.segment);
              setPart(j, "part", c.part);
              j.set("start", c.start);
              j.set("end", c.end);
              setIf(j, "notes", c.notes);
              return j;
          }));

    if (!h.ties.empty())  // optional key
        o.set("ties", listJson(h.ties, [](const Tie& t) {
                  Json j = Json::object();
                  j.set("id", t.id);
                  j.set("segment", t.segment);
                  j.set("position", t.position);
                  setPart(j, "part", t.part);
                  setIf(j, "notes", t.notes);
                  return j;
              }));

    if (!h.aids.empty())  // optional key (R3D-07)
        o.set("aids_3d", listJson(h.aids, [](const RoutingAid& a) {
                  Json j = Json::object();
                  j.set("id", a.id);
                  j.set("segment", a.segment);
                  j.set("position", point3Json(a.position));
                  setPart(j, "part", a.part);
                  setIf(j, "notes", a.notes);
                  return j;
              }));

    if (!h.labels.empty())  // optional key: files without labels stay as they were
        o.set("labels", listJson(h.labels, [](const Label& l) {
                  Json j = Json::object();
                  j.set("id", l.id);
                  j.set("kind", std::string(toString(l.kind)));
                  j.set("segment", l.segment);
                  j.set("position", l.position);
                  j.set("text", l.text);
                  setPart(j, "stock", l.stock);
                  if (l.barcode != BarcodeKind::None) j.set("barcode", std::string(toString(l.barcode)));
                  setIf(j, "barcode_data", l.barcodeData);
                  setIf(j, "notes", l.notes);
                  return j;
              }));

    o.set("items", listJson(h.items, [](const Item& it) {
              Json j = Json::object();
              j.set("id", it.id);
              setPart(j, "part", it.part);
              j.set("quantity", it.quantity);
              j.set("unit", it.unit);
              setIf(j, "notes", it.notes);
              return j;
          }));
    if (!h.sheetLayout.empty())  // optional key (DRW-07)
        o.set("sheet_layout", listJson(h.sheetLayout, [](const ViewPlacement& v) {
                  Json j = Json::object();
                  j.set("sheet", v.sheet);
                  j.set("view", v.view);
                  j.set("x", v.x);
                  j.set("y", v.y);
                  if (v.w > 0) j.set("w", v.w);
                  if (v.h > 0) j.set("h", v.h);
                  return j;
              }));
    if (!h.waivers.empty())  // optional key
        o.set("waivers", listJson(h.waivers, [](const Waiver& w) {
                  Json j = Json::object();
                  j.set("id", w.id);
                  j.set("object", w.object);
                  j.set("check", w.check);
                  j.set("reason", w.reason);
                  setIf(j, "author", w.author);
                  setIf(j, "date", w.date);
                  return j;
              }));
    return o;
}

std::string writeHarness(const Harness& h) {
    return toJson(h).dumpPretty();
}

// ---- harness: read -----------------------------------------------------------------------------------------

Result<Harness> harnessFromJson(const Json& input, ReadReport* report) {
    auto migrated = checkAndMigrate(input, kHarnessFormat, kHarnessFormatVersion, kHarnessMigrations);
    if (!migrated) return std::unexpected(migrated.error());
    const Json& doc = *migrated;
    Reader r(report);
    const std::string root = "$";
    Harness h;
    r.object(doc, root,
             {"format", "version", "id", "part_number", "revision", "title", "author", "status", "notes", "history", "board", "context",
              "label_rules", "connectors", "splices", "terminals", "components", "cables", "wires", "nodes", "segments", "coverings", "ties",
              "aids_3d", "labels", "items", "sheet_layout", "waivers"});
    h.id = r.id(doc, "id", root);
    h.info.partNumber = r.str(doc, "part_number", root);
    h.info.revision = r.str(doc, "revision", root);
    h.info.title = r.str(doc, "title", root);
    h.info.author = r.str(doc, "author", root);
    h.info.status = r.enumeration<HarnessStatus>(doc, "status", root, kHarnessStatus, HarnessStatus::Draft);
    h.info.notes = r.str(doc, "notes", root);
    r.each(doc, "history", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"revision", "date", "author", "description"})) return;
        h.info.history.push_back(
            {r.str(j, "revision", p, true), r.str(j, "date", p), r.str(j, "author", p), r.str(j, "description", p)});
    });

    if (const Json* b = doc.find("board"); b && !b->isNull()) {
        const std::string bp = root + ".board";
        if (r.object(*b, bp, {"width", "height", "peg_spacing", "extra_pegs", "removed_pegs"})) {
            h.board.width = r.num(*b, "width", bp, h.board.width, true);
            h.board.height = r.num(*b, "height", bp, h.board.height, true);
            h.board.pegSpacing = r.num(*b, "peg_spacing", bp, h.board.pegSpacing, true);
            if (h.board.width < 10 || h.board.height < 10 || h.board.pegSpacing < 10)
                r.error(bp, "board sizes and peg spacing must be at least 10 mm");
            h.board.extraPegs = readBends(r, *b, bp, "extra_pegs", 1000);  // FRM-04
            h.board.removedPegs = readBends(r, *b, bp, "removed_pegs", 1000);
        }
    }
    if (const Json* c = doc.find("context"); c && !c->isNull()) {
        const std::string cp = root + ".context";
        if (r.object(*c, cp, {"file", "sha256", "hidden", "transparent"})) {
            MechanicalContext m;
            m.file = r.str(*c, "file", cp, true);
            m.sha256 = r.str(*c, "sha256", cp);
            auto strings = [&](const char* key, std::vector<std::string>& out) {
                r.each(*c, key, cp, [&](const Json& j, const std::string& jp) {
                    if (!j.isString() || j.str().empty()) r.error(jp, "expected a component path");
                    else out.push_back(j.str());
                });
            };
            strings("hidden", m.hidden);
            strings("transparent", m.transparent);
            if (const std::string problem = contextProblem(m); !problem.empty()) r.error(cp, problem);
            else h.context = std::move(m);
        }
    }
    if (const Json* lr = doc.find("label_rules"); lr && !lr->isNull()) {
        const std::string lp = root + ".label_rules";
        if (r.object(*lr, lp, {"wire_marker", "connector_flag", "cage"})) {
            auto rule = [&](const char* key, LabelRule& out) {
                const Json* k = lr->find(key);
                if (!k || k->isNull()) return;
                const std::string kp = lp + "." + key;
                if (!r.object(*k, kp, {"enabled", "text", "stock", "offset", "barcode"})) return;
                if (const Json* e = k->find("enabled"); e && !e->isNull()) {
                    if (e->isBool()) out.enabled = e->boolean();
                    else r.error(kp + ".enabled", "expected true or false");
                }
                out.text = r.str(*k, "text", kp);
                out.stock = r.part(*k, "stock", kp);
                out.offset = r.num(*k, "offset", kp, out.offset, true);
                out.barcode = r.enumeration<BarcodeKind>(*k, "barcode", kp, kBarcodeKind, BarcodeKind::None);
            };
            rule("wire_marker", h.labelRules.wireMarker);
            rule("connector_flag", h.labelRules.connectorFlag);
            h.labelRules.cage = r.str(*lr, "cage", lp);
        }
    }
    r.each(doc, "connectors", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "refdes", "part", "mate", "cavities", "accessories", "diagram", "allowance", "notes"})) return;
        Connector c;
        c.id = r.id(j, "id", p);
        c.refdes = r.str(j, "refdes", p);
        c.part = r.part(j, "part", p);
        if (const Json* m = j.find("mate"); m && !m->isNull()) {
            const std::string mp = p + ".mate";
            if (r.object(*m, mp, {"unit", "connector"})) {
                c.mate.unit = r.id(*m, "unit", mp, false);
                c.mate.connector = r.id(*m, "connector", mp);
            }
        }
        r.each(j, "cavities", p, [&](const Json& k, const std::string& kp) {
            if (!r.object(k, kp, {"cavity", "contact", "treatment", "name", "direction", "notes"})) return;
            CavityUse u;
            u.cavity = r.str(k, "cavity", kp, true);
            u.contact = r.part(k, "contact", kp);
            u.treatment = r.enumeration<CavityTreatment>(k, "treatment", kp, kCavityTreatment, CavityTreatment::Wired);
            u.name = r.str(k, "name", kp);
            u.direction = r.enumeration<PinDirection>(k, "direction", kp, kPinDirection, PinDirection::Passive);
            u.notes = r.str(k, "notes", kp);
            c.cavities.push_back(std::move(u));
        });
        r.each(j, "accessories", p, [&](const Json& k, const std::string& kp) {
            if (!r.object(k, kp, {"library", "mpn"})) return;
            c.accessories.push_back({r.str(k, "library", kp), r.str(k, "mpn", kp, true)});
        });
        c.diagram = r.point(j, "diagram", p);
        c.allowance = r.num(j, "allowance", p, 0.0, true);
        c.notes = r.str(j, "notes", p);
        h.connectors.push_back(std::move(c));
    });

    r.each(doc, "splices", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "name", "kind", "part", "diagram", "notes"})) return;
        Splice s;
        s.id = r.id(j, "id", p);
        s.name = r.str(j, "name", p);
        s.kind = r.enumeration<SpliceKind>(j, "kind", p, kSpliceKind, SpliceKind::Inline);
        s.part = r.part(j, "part", p);
        s.diagram = r.point(j, "diagram", p);
        s.notes = r.str(j, "notes", p);
        h.splices.push_back(std::move(s));
    });

    r.each(doc, "terminals", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "name", "kind", "part", "diagram", "notes"})) return;
        Terminal t;
        t.id = r.id(j, "id", p);
        t.name = r.str(j, "name", p);
        t.kind = r.enumeration<TerminalKind>(j, "kind", p, kTerminalKind, TerminalKind::Ring);
        t.part = r.part(j, "part", p);
        t.diagram = r.point(j, "diagram", p);
        t.notes = r.str(j, "notes", p);
        h.terminals.push_back(std::move(t));
    });

    r.each(doc, "components", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "name", "kind", "part", "value", "diagram", "notes"})) return;
        Component c;
        c.id = r.id(j, "id", p);
        c.name = r.str(j, "name", p);
        c.kind = r.enumeration<ComponentKind>(j, "kind", p, kComponentKind, ComponentKind::Diode);
        c.part = r.part(j, "part", p);
        c.value = r.str(j, "value", p);
        c.diagram = r.point(j, "diagram", p);
        c.notes = r.str(j, "notes", p);
        h.components.push_back(std::move(c));
    });

    r.each(doc, "cables", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "name", "kind", "part", "cores", "shield", "impedance", "in", "stops", "diagram_view", "notes"})) return;
        Cable c;
        c.id = r.id(j, "id", p);
        c.name = r.str(j, "name", p);
        c.kind = r.enumeration<CableKind>(j, "kind", p, kCableKind, CableKind::Multicore);
        c.part = r.part(j, "part", p);
        c.cores = r.ids(j, "cores", p);
        if (const Json* s = j.find("shield"); s && !s->isNull()) {
            const std::string sp = p + ".shield";
            if (r.object(*s, sp, {"a", "b"})) {
                c.shield.present = true;
                auto end = [&](const char* key) {
                    ShieldEnd e;
                    const Json* k = s->find(key);
                    if (!k || k->isNull()) return e;
                    const std::string ep = sp + "." + key;
                    if (!r.object(*k, ep, {"termination", "to", "diagram_path"})) return e;
                    e.termination = r.enumeration<ShieldTermination>(*k, "termination", ep, kShieldTermination,
                                                                     ShieldTermination::Floating);
                    e.to = r.endpoint(*k, "to", ep);
                    e.diagramPath = readBends(r, *k, ep);
                    return e;
                };
                c.shield.a = end("a");
                c.shield.b = end("b");
            }
        }
        c.impedance = r.num(j, "impedance", p, 0.0, true);
        c.in = r.id(j, "in", p, false);
        c.stops = r.ids(j, "stops", p);
        if (const Json* v = j.find("diagram_view"); v && !v->isNull()) {
            const std::string view = r.str(j, "diagram_view", p);
            if (view == "compact") c.diagramCompact = true;
            else if (view == "expanded") c.diagramCompact = false;
            else r.error(p + ".diagram_view", "expected \"compact\" or \"expanded\"");
        }
        c.notes = r.str(j, "notes", p);
        h.cables.push_back(std::move(c));
    });

    r.each(doc, "wires", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p,
                      {"id", "name", "kind", "from", "to", "part", "gauge", "color", "signal", "length", "length_mode",
                       "cable", "path", "diagram_path", "notes"}))
            return;
        Wire w;
        w.id = r.id(j, "id", p);
        w.name = r.str(j, "name", p);
        w.kind = r.enumeration<WireKind>(j, "kind", p, kWireKind, WireKind::Copper);
        w.from = r.endpoint(j, "from", p);
        w.to = r.endpoint(j, "to", p);
        w.part = r.part(j, "part", p);
        if (const Json* g = j.find("gauge"); g && !g->isNull()) {
            if (!g->isNumber() || g->num() < kGaugeMin || g->num() > kGaugeMax)
                r.error(p + ".gauge", "expected a gauge in AWG between -3 (4/0) and 40");
            else
                w.gauge = g->num();
        }
        w.color = r.str(j, "color", p);
        w.signal = r.str(j, "signal", p);
        w.length = r.num(j, "length", p, 0.0, true);
        w.lengthMode = r.enumeration<LengthMode>(j, "length_mode", p, kLengthMode, LengthMode::Fixed);
        w.cable = r.id(j, "cable", p, false);
        w.path = r.ids(j, "path", p);
        w.diagramPath = readBends(r, j, p);
        w.notes = r.str(j, "notes", p);
        h.wires.push_back(std::move(w));
    });

    r.each(doc, "nodes", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "name", "kind", "ref", "position", "position_3d", "axis_3d", "roll_3d"})) return;
        Node n;
        n.id = r.id(j, "id", p);
        n.name = r.str(j, "name", p);
        n.kind = r.enumeration<NodeKind>(j, "kind", p, kNodeKind, NodeKind::Branch);
        n.ref = r.id(j, "ref", p, false);
        n.position = r.point(j, "position", p);
        n.position3d = r.point3(j, "position_3d", p);
        n.axis3d = r.point3(j, "axis_3d", p);
        if (n.axis3d && std::fabs(n.axis3d->x) + std::fabs(n.axis3d->y) + std::fabs(n.axis3d->z) < 1e-9) {
            r.error(p + ".axis_3d", "the axis cannot be zero");
            n.axis3d.reset();
        }
        if (const Json* roll = j.find("roll_3d"); roll && !roll->isNull()) {
            if (!roll->isNumber() || !std::isfinite(roll->num()) || roll->num() < 0 || roll->num() >= 360)
                r.error(p + ".roll_3d", "expected an angle from 0 to less than 360 degrees");
            else
                n.roll3d = roll->num();
        }
        h.nodes.push_back(std::move(n));
    });

    r.each(doc, "segments", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "name", "a", "b", "length", "fixed", "path_3d"})) return;
        Segment s;
        s.id = r.id(j, "id", p);
        s.name = r.str(j, "name", p);
        s.a = r.id(j, "a", p);
        s.b = r.id(j, "b", p);
        s.length = r.num(j, "length", p, 0.0, true);
        if (const Json* f = j.find("fixed"); f && !f->isNull()) {
            if (f->isBool()) s.fixed = f->boolean();
            else r.error(p + ".fixed", "expected true or false");
        }
        if (const Json::Array* a = r.array(j, "path_3d", p)) {
            constexpr std::size_t kMaxPoints = 1024;
            if (a->size() > kMaxPoints) r.error(p + ".path_3d", "more than 1024 points");
            else
                for (std::size_t k = 0; k < a->size(); ++k)
                    if (auto q = r.point3At((*a)[k], p + ".path_3d[" + std::to_string(k) + "]")) s.path3d.push_back(*q);
        }
        h.segments.push_back(std::move(s));
    });

    r.each(doc, "coverings", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "segment", "part", "start", "end", "notes"})) return;
        Covering c;
        c.id = r.id(j, "id", p);
        c.segment = r.id(j, "segment", p);
        c.part = r.part(j, "part", p);
        c.start = r.num(j, "start", p, 0.0, true);
        c.end = r.num(j, "end", p, 0.0, true);
        c.notes = r.str(j, "notes", p);
        h.coverings.push_back(std::move(c));
    });

    r.each(doc, "ties", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "segment", "position", "part", "notes"})) return;
        Tie t;
        t.id = r.id(j, "id", p);
        t.segment = r.id(j, "segment", p);
        t.position = r.num(j, "position", p, 0.0, true);
        t.part = r.part(j, "part", p);
        t.notes = r.str(j, "notes", p);
        h.ties.push_back(std::move(t));
    });

    r.each(doc, "aids_3d", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "segment", "position", "part", "notes"})) return;
        RoutingAid a;
        a.id = r.id(j, "id", p);
        a.segment = r.id(j, "segment", p);
        if (auto q = r.point3(j, "position", p)) a.position = *q;
        else r.error(p + ".position", "missing");
        a.part = r.part(j, "part", p);
        a.notes = r.str(j, "notes", p);
        h.aids.push_back(std::move(a));
    });

    r.each(doc, "labels", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "kind", "segment", "position", "text", "stock", "barcode", "barcode_data", "notes"})) return;
        Label l;
        l.id = r.id(j, "id", p);
        l.kind = r.enumeration<LabelKind>(j, "kind", p, kLabelKind, LabelKind::Identification);
        l.segment = r.id(j, "segment", p);
        l.position = r.num(j, "position", p, 0.0, true);
        l.text = r.str(j, "text", p);
        l.stock = r.part(j, "stock", p);
        l.barcode = r.enumeration<BarcodeKind>(j, "barcode", p, kBarcodeKind, BarcodeKind::None);
        l.barcodeData = r.str(j, "barcode_data", p);
        l.notes = r.str(j, "notes", p);
        h.labels.push_back(std::move(l));
    });

    r.each(doc, "items", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "part", "quantity", "unit", "notes"})) return;
        Item it;
        it.id = r.id(j, "id", p);
        it.part = r.part(j, "part", p);
        it.quantity = r.num(j, "quantity", p, 1.0, true);
        it.unit = r.str(j, "unit", p);
        if (it.unit.empty()) it.unit = "pcs";
        it.notes = r.str(j, "notes", p);
        h.items.push_back(std::move(it));
    });

    r.each(doc, "sheet_layout", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"sheet", "view", "x", "y", "w", "h"})) return;
        ViewPlacement v;
        v.sheet = r.str(j, "sheet", p, true);
        v.view = r.str(j, "view", p, true);
        v.x = r.num(j, "x", p, 0.0, true);
        v.y = r.num(j, "y", p, 0.0, true);
        v.w = r.num(j, "w", p, 0.0, true);
        v.h = r.num(j, "h", p, 0.0, true);
        for (double d : {v.x, v.y, v.w, v.h})
            if (d > 5000) r.error(p, "position or size beyond 5000 mm");
        h.sheetLayout.push_back(std::move(v));
    });

    r.each(doc, "waivers", root, [&](const Json& j, const std::string& p) {
        if (!r.object(j, p, {"id", "object", "check", "reason", "author", "date"})) return;
        Waiver w;
        w.id = r.id(j, "id", p);
        w.object = r.id(j, "object", p);
        w.check = r.str(j, "check", p, true);
        w.reason = r.str(j, "reason", p, true);
        w.author = r.str(j, "author", p);
        w.date = r.str(j, "date", p);
        h.waivers.push_back(std::move(w));
    });

    if (!r.ok()) return std::unexpected(r.failure());
    return h;
}

Result<Harness> readHarness(std::string_view text, ReadReport* report) {
    auto doc = Json::parse(text);
    if (!doc) return std::unexpected(doc.error());
    return harnessFromJson(*doc, report);
}

// ---- project -----------------------------------------------------------------------------------------------

Json toJson(const Project& p) {
    Json o = header(kProjectFormat, kProjectFormatVersion);
    o.set("id", p.id);
    o.set("name", p.name);
    setIf(o, "description", p.description);
    Json s = Json::object();
    s.set("length_unit", p.settings.lengthUnit);
    s.set("gauge_display", p.settings.gaugeDisplay);
    o.set("settings", std::move(s));
    Json libs = Json::array();
    for (const std::string& l : p.libraries) libs.push(l);
    o.set("libraries", std::move(libs));
    o.set("units", listJson(p.units, [](const Unit& u) {
              Json j = Json::object();
              j.set("id", u.id);
              j.set("refdes", u.refdes);
              setIf(j, "name", u.name);
              j.set("connectors", listJson(u.connectors, [](const UnitConnector& c) {
                        Json k = Json::object();
                        k.set("id", c.id);
                        k.set("refdes", c.refdes);
                        setPart(k, "part", c.part);
                        setIf(k, "notes", c.notes);
                        if (!c.pins.empty())
                            k.set("pins", listJson(c.pins, [](const UnitPin& pin) {
                                      Json q = Json::object();
                                      q.set("cavity", pin.cavity);
                                      q.set("signal", pin.signal);
                                      return q;
                                  }));
                        return k;
                    }));
              setIf(j, "notes", u.notes);
              return j;
          }));
    Json hs = Json::array();
    for (const std::string& f : p.harnesses) hs.push(f);
    o.set("harnesses", std::move(hs));
    return o;
}

std::string writeProject(const Project& p) {
    return toJson(p).dumpPretty();
}

Result<Project> projectFromJson(const Json& input, ReadReport* report) {
    auto migrated = checkAndMigrate(input, kProjectFormat, kProjectFormatVersion, kProjectMigrations);
    if (!migrated) return std::unexpected(migrated.error());
    const Json& doc = *migrated;
    Reader r(report);
    const std::string root = "$";
    Project p;
    r.object(doc, root, {"format", "version", "id", "name", "description", "settings", "libraries", "units", "harnesses"});
    p.id = r.id(doc, "id", root);
    p.name = r.str(doc, "name", root);
    p.description = r.str(doc, "description", root);
    if (const Json* s = doc.find("settings"); s && !s->isNull()) {
        const std::string sp = root + ".settings";
        if (r.object(*s, sp, {"length_unit", "gauge_display"})) {
            if (auto u = r.str(*s, "length_unit", sp); !u.empty()) {
                if (u != "mm" && u != "in") r.error(sp + ".length_unit", "expected \"mm\" or \"in\"");
                p.settings.lengthUnit = u;
            }
            if (auto g = r.str(*s, "gauge_display", sp); !g.empty()) {
                if (g != "awg" && g != "mm2") r.error(sp + ".gauge_display", "expected \"awg\" or \"mm2\"");
                p.settings.gaugeDisplay = g;
            }
        }
    }
    auto relPaths = [&](const char* key, std::vector<std::string>& out) {
        r.each(doc, key, root, [&](const Json& j, const std::string& jp) {
            if (!j.isString() || j.str().empty()) {
                r.error(jp, "expected a relative path");
                return;
            }
            const fs::path rel = fs::path(j.str());
            if (rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()) {
                r.error(jp, "path must be relative to the project file");
                return;
            }
            out.push_back(j.str());
        });
    };
    relPaths("libraries", p.libraries);
    r.each(doc, "units", root, [&](const Json& j, const std::string& jp) {
        if (!r.object(j, jp, {"id", "refdes", "name", "connectors", "notes"})) return;
        Unit u;
        u.id = r.id(j, "id", jp);
        u.refdes = r.str(j, "refdes", jp);
        u.name = r.str(j, "name", jp);
        r.each(j, "connectors", jp, [&](const Json& k, const std::string& kp) {
            if (!r.object(k, kp, {"id", "refdes", "part", "notes", "pins"})) return;
            UnitConnector c{r.id(k, "id", kp), r.str(k, "refdes", kp), r.part(k, "part", kp), r.str(k, "notes", kp), {}};
            r.each(k, "pins", kp, [&](const Json& q, const std::string& qp) {
                if (!r.object(q, qp, {"cavity", "signal"})) return;
                c.pins.push_back({r.str(q, "cavity", qp, true), r.str(q, "signal", qp, true)});
            });
            u.connectors.push_back(std::move(c));
        });
        u.notes = r.str(j, "notes", jp);
        p.units.push_back(std::move(u));
    });
    relPaths("harnesses", p.harnesses);
    if (!r.ok()) return std::unexpected(r.failure());
    return p;
}

Result<Project> readProject(std::string_view text, ReadReport* report) {
    auto doc = Json::parse(text);
    if (!doc) return std::unexpected(doc.error());
    return projectFromJson(*doc, report);
}

// ---- files -------------------------------------------------------------------------------------------------

Result<std::string> readTextFile(const fs::path& path, std::size_t maxBytes) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) return fail(ErrorCode::NotFound, "cannot open file: " + ec.message());
    if (size > maxBytes) return fail(ErrorCode::InvalidFormat, "file too large");
    std::ifstream in(path, std::ios::binary);
    if (!in) return fail(ErrorCode::Io, "cannot open file for reading");
    std::string text(static_cast<std::size_t>(size), '\0');
    in.read(text.data(), static_cast<std::streamsize>(size));
    if (static_cast<std::uintmax_t>(in.gcount()) != size) return fail(ErrorCode::Io, "short read");
    // Tolerate a UTF-8 byte order mark written by some editors.
    if (text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    return text;
}

Result<void> writeTextFileAtomic(const fs::path& path, std::string_view text) {
    fs::path tmp = path;
    tmp += ".saving";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return fail(ErrorCode::Io, "cannot create temporary file next to the target");
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            out.close();
            std::error_code ignore;
            fs::remove(tmp, ignore);
            return fail(ErrorCode::Io, "write failed");
        }
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);  // replaces an existing target (MoveFileExW with REPLACE_EXISTING on Windows)
    if (ec) {
        std::error_code ignore;
        fs::remove(tmp, ignore);
        return fail(ErrorCode::Io, "cannot replace the target file: " + ec.message());
    }
    return {};
}

Result<Harness> loadHarnessFile(const fs::path& path, ReadReport* report) {
    auto text = readTextFile(path);
    if (!text) return std::unexpected(text.error());
    return readHarness(*text, report);
}

Result<void> saveHarnessFile(const fs::path& path, const Harness& h) {
    return writeTextFileAtomic(path, writeHarness(h));
}

Result<Project> loadProjectFile(const fs::path& path, ReadReport* report) {
    auto text = readTextFile(path);
    if (!text) return std::unexpected(text.error());
    return readProject(*text, report);
}

Result<void> saveProjectFile(const fs::path& path, const Project& p) {
    return writeTextFileAtomic(path, writeProject(p));
}

std::string renamedGenericPart(std::string_view mpn) {
    if (mpn.size() > 200) return {};
    auto digitsFrom = [&](std::size_t at) {
        if (at >= mpn.size()) return false;
        for (std::size_t i = at; i < mpn.size(); ++i)
            if (mpn[i] < '0' || mpn[i] > '9') return false;
        return true;
    };
    // The records of the built-in library (coverings, routing aids): prefix and a size number.
    for (std::string_view prefix : {"PET-EXP-", "PA-CONV-NW", "TB-", "GROMMET-"})
        if (mpn.starts_with(prefix) && digitsFrom(prefix.size())) return "GEN-" + std::string(mpn);
    // The generic connector GC-<rows>X<ways>-<pitch>-<P|S>[-A] and the generic wire GW-<size>-... generators.
    if (mpn.starts_with("GC-") && mpn.size() > 4 && mpn[3] >= '1' && mpn[3] <= '9' && mpn[4] == 'X' &&
        (mpn.ends_with("-P") || mpn.ends_with("-S") || mpn.ends_with("-P-A") || mpn.ends_with("-S-A")))
        return "GEN-CONN-" + std::string(mpn.substr(3));
    if (mpn.starts_with("GW-") && (mpn.find("AWG-") != std::string_view::npos || mpn.find("MM2-") != std::string_view::npos))
        return "GEN-WIRE-" + std::string(mpn.substr(3));
    return {};
}

}  // namespace lvd::core
