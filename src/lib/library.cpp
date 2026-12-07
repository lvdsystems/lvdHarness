// SPDX-License-Identifier: Apache-2.0
#include "lib/library.h"

#include <algorithm>
#include <set>
#include <system_error>

#include <cstdlib>

#include "core/harness_io.h"
#include "infra/log.h"
#include "infra/paths.h"
#include "script/api_json.h"
#include "script/engine.h"
#include "script/lua_support.h"

namespace lvd::lib {

namespace fs = std::filesystem;

// ---- generator host ----------------------------------------------------------------------------------------

namespace {

struct EmitSlot {
    core::Json value;
    bool set = false;
};

int emit(lua_State* L) {
    auto* slot = static_cast<EmitSlot*>(script::engineOf(L).config().hostContext);
    if (!slot) script::lua::raise(L, "lvd.emit is only available to library generators");
    if (slot->set) script::lua::raise(L, "lvd.emit called twice");
    slot->value = script::toJson(L, 1);
    slot->set = true;
    return 0;
}

constexpr script::ApiEntry kGeneratorEntries[] = {
    {"Library generators", "lvd.emit", "lvd.emit(value)",
     "Hands the result of a generator call back to the host. Used by the generator driver; a generator script "
     "itself only returns its table.",
     "0.1", emit},
};

const script::ApiSet& generatorApi() {
    static const script::ApiSet set{kGeneratorEntries, {}};
    return set;
}

// Driver: performs one operation (args[3]) with one argument (args[4]) on the generator whose text is args[1]
// (chunk name args[2]) and whose data table is args[5]. Each generator has a Lua state of its own (see
// GeneratorHost), so the generator and its data are loaded on the first call only and later calls are cheap;
// generators cannot see or disturb each other.
constexpr std::string_view kDriver = R"LUA(
local src, name, op, arg, data = args[1], args[2], args[3], args[4], args[5]
if __lvd_generator == nil then
  if data ~= nil and data ~= "" then
    local dchunk, derr = load(data, "=" .. string.gsub(name, "%.lua$", ".data.lua"), "t")
    if not dchunk then error(derr, 0) end
    GENERATOR_DATA = dchunk()
  end
  local chunk, err = load(src, "=" .. name, "t")
  if not chunk then error(err, 0) end
  local g = chunk()
  if type(g) ~= "table" then error(name .. ": a generator must return a table", 0) end
  __lvd_generator = g
end
local gen = __lvd_generator
local function need(f)
  if type(gen[f]) ~= "function" then error(name .. ": function " .. f .. "() is missing", 0) end
  return gen[f]
end
if op == "describe" then
  lvd.emit({ id = gen.id, family = gen.family, kind = gen.kind, manufacturer = gen.manufacturer,
             description = gen.description, options = gen.options or {}, examples = gen.examples or {} })
elseif op == "decode" then
  local opts = need("decode")(arg)
  if opts == nil then lvd.emit(false) else lvd.emit(opts) end
elseif op == "encode" then
  lvd.emit(need("encode")(lvd.json_decode(arg)))
elseif op == "build" then
  lvd.emit(need("build")(lvd.json_decode(arg)))
else
  error("unknown generator operation " .. tostring(op), 0)
end
)LUA";

}  // namespace

// The sandboxed Lua state of one generator.
class GeneratorEngine {
public:
    GeneratorEngine() {
        script::EngineConfig cfg;
        cfg.limits.maxInstructions = 20'000'000;
        cfg.limits.maxWallClock = std::chrono::milliseconds(5'000);
        cfg.limits.maxMemoryBytes = std::size_t{64} << 20;
        cfg.limits.maxOutputBytes = std::size_t{64} << 10;
        cfg.limits.maxSourceBytes = std::size_t{8} << 20;  // generator data tables (e.g. MIL-STD-1560)
        cfg.limits.maxLogMessages = 50;
        cfg.files = script::FileAccess::denyAll();
        cfg.apis = {&script::jsonApi(), &generatorApi()};
        cfg.hostContext = &m_slot;
        m_engine = std::make_unique<script::Engine>(std::move(cfg));
    }

    core::Result<core::Json> call(const GeneratorInfo& g, std::string_view op, std::string_view arg) {
        m_slot = {};
        script::RunRequest req;
        req.source = std::string(kDriver);
        req.chunkName = "generator";
        const std::string label = g.file.empty() ? g.id + ".lua" : fs::path(g.file).filename().string();
        req.args = {g.source, label, std::string(op), std::string(arg), g.data};
        auto out = m_engine->run(req);
        if (!out) {
            const script::ScriptError& e = out.error();
            // A runtime error inside the generator: its traceback names "<file>:<line>:"; point at it.
            std::string where;
            for (const std::string& t : e.traceback)
                if (t.starts_with(label + ":")) {
                    where = t.substr(0, t.find(':', label.size() + 1));
                    break;
                }
            const std::string msg = where.empty() ? e.message : where + ": " + e.message;
            return core::fail(e.kind == script::ErrorKind::Cancelled ? core::ErrorCode::Cancelled
                                                                     : core::ErrorCode::InvalidFormat,
                              "generator " + g.id + " (" + std::string(op) + "): " + msg);
        }
        if (!m_slot.set)
            return core::fail(core::ErrorCode::InvalidFormat, "generator " + g.id + ": no result for " + std::string(op));
        return std::move(m_slot.value);
    }

private:
    EmitSlot m_slot;
    std::unique_ptr<script::Engine> m_engine;
};

// One engine per generator file, created on first use and kept until the library is reloaded.
class GeneratorHost {
public:
    core::Result<core::Json> call(const GeneratorInfo& g, std::string_view op, std::string_view arg) {
        auto& slot = m_engines[g.file.empty() ? g.id : g.file];
        if (!slot) slot = std::make_unique<GeneratorEngine>();
        return slot->call(g, op, arg);
    }

private:
    std::map<std::string, std::unique_ptr<GeneratorEngine>> m_engines;
};

// ---- loading -----------------------------------------------------------------------------------------------

namespace {

constexpr std::size_t kMaxFiles = 20'000;
constexpr std::size_t kMaxPartFileBytes = std::size_t{32} << 20;
constexpr std::size_t kMaxGeneratorBytes = std::size_t{1} << 20;
constexpr std::size_t kMaxGeneratorDataBytes = std::size_t{8} << 20;

bool validGeneratorId(std::string_view id) {
    if (id.empty() || id.size() > 64) return false;
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

// Canonical options object: string values only, keys sorted.
core::Result<core::Json> canonicalOptions(const core::Json& j) {
    if (!j.isObject()) return core::fail(core::ErrorCode::InvalidFormat, "options must be a table of named values");
    std::vector<std::pair<std::string, std::string>> kv;
    for (const auto& [k, v] : j.members()) {
        if (v.isString())
            kv.emplace_back(k, v.str());
        else if (v.isNumber())
            kv.emplace_back(k, core::Json(v.num()).dump());
        else
            return core::fail(core::ErrorCode::InvalidFormat, "option " + k + " must be a string");
    }
    std::sort(kv.begin(), kv.end());
    core::Json o = core::Json::object();
    for (auto& [k, v] : kv) o.set(k, v);
    return o;
}

std::string displayPath(const fs::path& p) {
    return p.generic_string();
}

}  // namespace

std::vector<LibraryRoot> standardRoots(const fs::path& companyDir, const fs::path& projectFile,
                                       std::span<const std::string> projectLibraries) {
    std::vector<LibraryRoot> roots;
    if (fs::path b = infra::findDataDir("libraries/builtin"); !b.empty()) roots.push_back({Layer::Builtin, b});
    fs::path company = companyDir;
    if (company.empty())
        if (const char* env = std::getenv("LVDHARNESS_COMPANY_LIBRARY"); env && *env) company = env;
    if (!company.empty()) roots.push_back({Layer::Company, company});
    for (const std::string& rel : projectLibraries)
        roots.push_back({Layer::Project, (projectFile.parent_path() / fs::path(rel)).lexically_normal()});
    return roots;
}

Library::Library() = default;
Library::~Library() = default;

const GeneratorInfo* Library::generator(std::string_view id) const {
    for (const GeneratorInfo& g : m_generators)
        if (g.id == id) return &g;
    return nullptr;
}

void Library::load(std::span<const LibraryRoot> roots) {
    {
        std::lock_guard lk(m_mutex);
        m_cache.clear();
        m_host.reset();  // generator states hold the old sources
    }
    m_records.clear();
    m_recordIndex.clear();
    m_aliasIndex.clear();
    m_generators.clear();
    m_issues.clear();
    for (const LibraryRoot& root : roots) {
        std::error_code ec;
        if (!fs::is_directory(root.dir, ec)) {
            m_issues.push_back({displayPath(root.dir), "library folder not found"});
            continue;
        }
        std::vector<fs::path> files;
        fs::recursive_directory_iterator it(root.dir, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            const fs::path& p = it->path();
            // Hidden entries, and the template folders that share a library root (BOM-06), hold no parts.
            const bool templates = it.depth() == 0 && p.filename() == "bom_templates";
            if (p.filename().string().starts_with(".") || templates) {
                if (it->is_directory(ec)) it.disable_recursion_pending();
                continue;
            }
            if (it.depth() > 16) {
                it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file(ec)) continue;
            const std::string ext = p.extension().string();
            // "<name>.data.lua" is the data table of generator "<name>.lua", not a generator itself.
            const bool dataFile = p.filename().string().ends_with(".data.lua");
            if (ext == ".json" || (ext == ".lua" && !dataFile)) files.push_back(p);
            if (files.size() > kMaxFiles) {
                m_issues.push_back({displayPath(root.dir), "too many files; the rest is ignored"});
                break;
            }
        }
        if (ec) m_issues.push_back({displayPath(root.dir), "cannot list the folder: " + ec.message()});
        std::sort(files.begin(), files.end());  // deterministic order
        for (const fs::path& f : files) {
            if (f.extension() == ".json")
                loadPartFile(f, root.layer);
            else
                loadGenerator(f, root.layer);
        }
    }
    LVD_LOG_INFO("lib", "library loaded: {} records, {} generators, {} issues", m_records.size(),
                 m_generators.size(), m_issues.size());
}

void Library::loadPartFile(const fs::path& file, Layer layer) {
    const std::string name = displayPath(file);
    auto text = core::readTextFile(file, kMaxPartFileBytes);
    if (!text) {
        m_issues.push_back({name, text.error().message});
        return;
    }
    auto doc = core::Json::parse(*text);
    if (!doc) {
        m_issues.push_back({name, doc.error().message});
        return;
    }
    if (doc->str("format") != "lvdharness.parts") {
        m_issues.push_back({name, "not a part file (\"format\" must be \"lvdharness.parts\")"});
        return;
    }
    if (doc->num("version", 0) != 1) {
        m_issues.push_back({name, "unsupported part file version"});
        return;
    }
    const core::Json* parts = doc->find("parts");
    if (!parts || !parts->isArray()) {
        m_issues.push_back({name, "\"parts\" must be an array"});
        return;
    }
    std::set<std::string> inFile;
    for (std::size_t i = 0; i < parts->items().size(); ++i) {
        auto p = partFromJson(parts->items()[i], "parts[" + std::to_string(i) + "]");
        if (!p) {
            m_issues.push_back({name, p.error().message});
            continue;
        }
        p->source = name;
        p->layer = layer;
        const std::string key = p->key();
        if (!inFile.insert(key).second) {
            m_issues.push_back({name, "part " + key + " is defined twice in this file"});
            continue;
        }
        std::size_t index = m_records.size();
        if (auto it = m_recordIndex.find(key); it != m_recordIndex.end()) {
            Part& old = m_records[it->second];
            if (old.layer == layer)
                m_issues.push_back({name, "part " + key + " is also defined in " + old.source + "; this one wins"});
            old = std::move(*p);
            index = it->second;
        } else {
            m_recordIndex.emplace(key, index);
            m_records.push_back(std::move(*p));
        }
        // A part with an internal part number is found by its manufacturer part numbers too (BOM-04).
        const Part& stored = m_records[index];
        if (!stored.internalPn.empty()) {
            std::vector<std::string> aliases;
            if (!stored.mpn.empty()) aliases.push_back(stored.mpn);
            for (const ManufacturerPn& m : stored.otherMpns) aliases.push_back(m.mpn);
            for (const std::string& a : aliases) {
                if (a == key) continue;
                auto [it, fresh] = m_aliasIndex.try_emplace(a, index);
                if (fresh || it->second == index) continue;
                const Part& other = m_records[it->second];
                if (other.layer == layer)
                    m_issues.push_back({name, "manufacturer part number " + a + " is also given to " + other.key() + " in " +
                                                  other.source + "; this one wins"});
                it->second = index;
            }
        }
    }
}

void Library::loadGenerator(const fs::path& file, Layer layer) {
    const std::string name = displayPath(file);
    auto text = core::readTextFile(file, kMaxGeneratorBytes);
    if (!text) {
        m_issues.push_back({name, text.error().message});
        return;
    }
    GeneratorInfo g;
    g.source = std::move(*text);
    g.file = name;
    g.layer = layer;
    fs::path dataPath = file;
    dataPath.replace_extension(".data.lua");
    std::error_code dec;
    if (fs::is_regular_file(dataPath, dec)) {
        auto data = core::readTextFile(dataPath, kMaxGeneratorDataBytes);
        if (!data) {
            m_issues.push_back({displayPath(dataPath), data.error().message});
            return;
        }
        g.data = std::move(*data);
    }
    g.id = file.stem().string();
    auto d = call(g, "describe", {});
    if (!d) {
        m_issues.push_back({name, d.error().message});
        return;
    }
    const core::Json& j = *d;
    g.id = j.str("id");
    if (!validGeneratorId(g.id)) {
        m_issues.push_back({name, "generator id must be 1-64 characters of a-z, 0-9, '_' or '-'"});
        return;
    }
    g.family = j.str("family");
    g.description = j.str("description");
    g.manufacturer = j.str("manufacturer");
    const auto kind = partKindFromString(j.str("kind"));
    if (!kind) {
        m_issues.push_back({name, "unknown part kind \"" + j.str("kind") + "\""});
        return;
    }
    g.kind = *kind;
    if (const core::Json* opts = j.find("options"); opts && opts->isArray()) {
        for (const core::Json& o : opts->items()) {
            OptionDef def;
            def.key = o.str("key");
            def.label = o.str("label", def.key);
            if (def.key.empty()) {
                m_issues.push_back({name, "an option has no key"});
                return;
            }
            if (const core::Json* vals = o.find("values"); vals && vals->isArray())
                for (const core::Json& v : vals->items()) {
                    if (v.isString())
                        def.values.push_back({v.str(), v.str()});
                    else if (v.isObject() && !v.str("value").empty())
                        def.values.push_back({v.str("value"), v.str("label", v.str("value"))});
                    else {
                        m_issues.push_back({name, "option " + def.key + " has an invalid value"});
                        return;
                    }
                }
            if (def.values.empty()) {
                m_issues.push_back({name, "option " + def.key + " has no values"});
                return;
            }
            g.options.push_back(std::move(def));
        }
    }
    if (const core::Json* ex = j.find("examples"); ex && ex->isArray())
        for (const core::Json& e : ex->items())
            if (e.isString()) g.examples.push_back(e.str());
    for (GeneratorInfo& old : m_generators) {
        if (old.id != g.id) continue;
        if (old.layer == layer)
            m_issues.push_back({name, "generator " + g.id + " is also defined in " + old.file + "; this one wins"});
        old = std::move(g);
        return;
    }
    m_generators.push_back(std::move(g));
}

// ---- generator calls ---------------------------------------------------------------------------------------

core::Result<core::Json> Library::call(const GeneratorInfo& g, std::string_view op, std::string_view arg) const {
    std::lock_guard lk(m_mutex);
    if (!m_host) m_host = std::make_unique<GeneratorHost>();
    return m_host->call(g, op, arg);
}

core::Result<core::Json> Library::decode(const GeneratorInfo& g, std::string_view pn) const {
    auto r = call(g, "decode", pn);
    if (!r) return r;
    if (r->isBool() && !r->boolean())
        return core::fail(core::ErrorCode::NotFound, "generator " + g.id + " does not recognise " + std::string(pn));
    auto opts = canonicalOptions(*r);
    if (!opts) return core::fail(core::ErrorCode::InvalidFormat, "generator " + g.id + " decode: " + opts.error().message);
    return opts;
}

core::Result<std::string> Library::encode(const GeneratorInfo& g, const core::Json& options) const {
    auto opts = canonicalOptions(options);
    if (!opts) return std::unexpected(opts.error());
    auto r = call(g, "encode", opts->dump());
    if (!r) return std::unexpected(r.error());
    if (!r->isString() || r->str().empty())
        return core::fail(core::ErrorCode::InvalidFormat, "generator " + g.id + " encode must return a part number");
    return r->str();
}

core::Result<Part> Library::buildChecked(const GeneratorInfo& g, const core::Json& options) const {
    auto opts = canonicalOptions(options);
    if (!opts) return std::unexpected(opts.error());
    auto r = call(g, "build", opts->dump());
    if (!r) return std::unexpected(r.error());
    core::Json j = *r;
    if (j.isObject() && !j.find("kind")) {
        // The generator's kind is the default.
        core::Json withKind = core::Json::object();
        withKind.set("kind", std::string(toString(g.kind)));
        for (const auto& [k, v] : j.members()) withKind.set(k, v);
        j = std::move(withKind);
    }
    auto p = partFromJson(j, "generator " + g.id + " build");
    if (!p) return std::unexpected(p.error());
    if (p->manufacturer.empty()) p->manufacturer = g.manufacturer;
    if (p->family.empty()) p->family = g.family;
    p->generator = g.id;
    p->source = g.file;
    p->layer = g.layer;
    return p;
}

core::Result<Part> Library::build(const GeneratorInfo& g, const core::Json& options) const {
    return buildChecked(g, options);
}

core::Result<Part> Library::resolve(const core::PartRef& ref) const {
    if (ref.mpn.empty()) return core::fail(core::ErrorCode::NotFound, "empty part number");
    auto viaGenerator = [&](const GeneratorInfo& g) -> core::Result<Part> {
        const std::string key = g.id + "\n" + ref.mpn;
        {
            std::lock_guard lk(m_mutex);
            if (auto it = m_cache.find(key); it != m_cache.end()) return it->second;
        }
        auto opts = decode(g, ref.mpn);
        if (!opts) return std::unexpected(opts.error());
        auto p = buildChecked(g, *opts);
        if (!p) return p;
        std::lock_guard lk(m_mutex);
        m_cache.emplace(key, *p);
        return p;
    };
    if (!ref.library.empty())
        if (const GeneratorInfo* g = generator(ref.library)) return viaGenerator(*g);
    {
        // By its key, or by a manufacturer part number of a part with an internal one; a later layer wins.
        const Part* byKey = nullptr;
        const Part* byAlias = nullptr;
        if (auto it = m_recordIndex.find(ref.mpn); it != m_recordIndex.end()) byKey = &m_records[it->second];
        if (auto it = m_aliasIndex.find(ref.mpn); it != m_aliasIndex.end()) byAlias = &m_records[it->second];
        if (byKey && byAlias) return byAlias->layer > byKey->layer ? *byAlias : *byKey;
        if (byKey) return *byKey;
        if (byAlias) return *byAlias;
    }
    for (const GeneratorInfo& g : m_generators) {
        auto p = viaGenerator(g);
        if (p) return p;
        if (p.error().code != core::ErrorCode::NotFound) return p;  // a generator failed: report it
    }
    // LIB-13: a generic built-in part asked for by its number before the GEN- prefix (a company record, a pasted
    // reference, an agent).
    if (std::string renamed = core::renamedGenericPart(ref.mpn); !renamed.empty())
        if (auto p = resolve(core::PartRef{ref.library, renamed})) return p;
    return core::fail(core::ErrorCode::NotFound, "part " + ref.mpn + " is not in the library");
}

// ---- self test (LIB-11) ------------------------------------------------------------------------------------

std::vector<LoadIssue> Library::selfTest(std::size_t maxCombinations) const {
    std::vector<LoadIssue> out;
    for (const GeneratorInfo& g : m_generators) {
        auto issue = [&](std::string msg) { out.push_back({g.file, std::move(msg)}); };
        for (const std::string& pn : g.examples) {
            auto o = decode(g, pn);
            if (!o) {
                issue("example " + pn + ": " + o.error().message);
                continue;
            }
            auto p = buildChecked(g, *o);
            if (!p) issue("example " + pn + ": " + p.error().message);
            else if (p->mpn != pn) issue("example " + pn + " builds part " + p->mpn);
            auto back = encode(g, *o);
            if (!back) issue("example " + pn + ": " + back.error().message);
            else if (*back != pn) issue("example " + pn + " encodes back as " + *back);
        }
        if (g.options.empty()) continue;
        // The full product of the option values when it is small enough; otherwise every value of every option,
        // each varied alone against the first value of the others (all values reached with few calls).
        std::size_t product = 1;
        for (const OptionDef& o : g.options) product = product > maxCombinations ? product : product * o.values.size();
        std::vector<std::vector<std::size_t>> combos;
        if (product <= maxCombinations) {
            std::vector<std::size_t> pos(g.options.size(), 0);
            for (;;) {
                combos.push_back(pos);
                std::size_t i = 0;
                for (; i < pos.size(); ++i) {
                    if (++pos[i] < g.options[i].values.size()) break;
                    pos[i] = 0;
                }
                if (i == pos.size()) break;
            }
        } else {
            for (std::size_t i = 0; i < g.options.size(); ++i)
                for (std::size_t v = 0; v < g.options[i].values.size(); ++v) {
                    std::vector<std::size_t> pos(g.options.size(), 0);
                    pos[i] = v;
                    if (i > 0 && v == 0) continue;  // the all-first combination is already in
                    combos.push_back(pos);
                }
        }
        for (const auto& pos : combos) {
            core::Json combo = core::Json::object();
            for (std::size_t i = 0; i < g.options.size(); ++i) combo.set(g.options[i].key, g.options[i].values[pos[i]].value);
            auto canon = canonicalOptions(combo);
            const std::string what = canon ? canon->dump() : combo.dump();
            auto pn = encode(g, combo);
            if (!pn) {
                issue("options " + what + ": " + pn.error().message);
            } else {
                auto back = decode(g, *pn);
                if (!back) issue("options " + what + " -> " + *pn + ": " + back.error().message);
                else if (canon && !(*back == *canon))
                    issue("options " + what + " -> " + *pn + " decodes to " + back->dump());
                auto p = buildChecked(g, combo);
                if (!p) issue("options " + what + ": " + p.error().message);
                else if (p->mpn != *pn) issue("options " + what + " build part " + p->mpn + ", encode gives " + *pn);
            }
        }
    }
    return out;
}

// ---- user libraries (LIB-12) -----------------------------------------------------------------------------------

std::string writePartFile(std::vector<Part> parts) {
    std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.key() < b.key(); });
    core::Json list = core::Json::array();
    for (const Part& p : parts) list.push(toJson(p));
    core::Json o = core::Json::object();
    o.set("format", std::string("lvdharness.parts"));
    o.set("version", 1);
    o.set("parts", std::move(list));
    return o.dumpPretty();
}

std::string partFileName(std::string_view key) {
    std::string s;
    for (const char c : key) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        s += ok ? c : '_';
    }
    if (!s.empty() && s.front() == '.') s.front() = '_';  // no hidden or "." / ".." names
    if (s.empty()) s = "part";
    if (s.size() > 100) s.resize(100);
    return s;
}

core::Result<fs::path> savePart(const fs::path& dir, const Part& part, const fs::path& file, const std::string& replaces) {
    // The same checks as a record read from a file (IO-07).
    auto checked = partFromJson(toJson(part), part.key().empty() ? std::string("part") : part.key());
    if (!checked) return std::unexpected(checked.error());
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec)) return core::fail(core::ErrorCode::NotFound, "library folder " + displayPath(dir) + " not found");
    const fs::path target = !file.empty() ? file : dir / (partFileName(part.key()) + ".json");
    std::vector<Part> parts;
    if (fs::exists(target, ec)) {  // keep the other parts of that file
        auto text = core::readTextFile(target, kMaxPartFileBytes);
        if (!text) return std::unexpected(text.error());
        auto doc = core::Json::parse(*text);
        if (!doc || doc->str("format") != "lvdharness.parts" || doc->num("version", 0) != 1)
            return core::fail(core::ErrorCode::InvalidFormat, displayPath(target) + " is not a version 1 part file; not overwritten");
        const core::Json* list = doc->find("parts");
        if (!list || !list->isArray()) return core::fail(core::ErrorCode::InvalidFormat, displayPath(target) + ": \"parts\" must be an array");
        const std::string& old = replaces.empty() ? part.key() : replaces;
        for (std::size_t i = 0; i < list->items().size(); ++i) {
            auto p = partFromJson(list->items()[i], "parts[" + std::to_string(i) + "]");
            if (!p) return core::fail(core::ErrorCode::InvalidFormat, displayPath(target) + ": " + p.error().message + "; not overwritten");
            if (p->key() != old && p->key() != part.key()) parts.push_back(std::move(*p));
        }
    }
    parts.push_back(*checked);
    if (auto r = core::writeTextFileAtomic(target, writePartFile(std::move(parts))); !r) return std::unexpected(r.error());
    LVD_LOG_INFO("lib", "part {} saved to {}", part.key(), displayPath(target));
    return target;
}

core::Result<void> removePart(const fs::path& file, const std::string& key) {
    auto text = core::readTextFile(file, kMaxPartFileBytes);
    if (!text) return std::unexpected(text.error());
    auto doc = core::Json::parse(*text);
    if (!doc || doc->str("format") != "lvdharness.parts" || doc->num("version", 0) != 1)
        return core::fail(core::ErrorCode::InvalidFormat, displayPath(file) + " is not a version 1 part file; not changed");
    const core::Json* list = doc->find("parts");
    if (!list || !list->isArray()) return core::fail(core::ErrorCode::InvalidFormat, displayPath(file) + ": \"parts\" must be an array");
    std::vector<Part> keep;
    bool found = false;
    for (std::size_t i = 0; i < list->items().size(); ++i) {
        auto p = partFromJson(list->items()[i], "parts[" + std::to_string(i) + "]");
        if (!p) return core::fail(core::ErrorCode::InvalidFormat, displayPath(file) + ": " + p.error().message + "; not changed");
        if (p->key() == key) found = true;
        else keep.push_back(std::move(*p));
    }
    if (!found) return core::fail(core::ErrorCode::NotFound, "part " + key + " is not in " + displayPath(file));
    if (keep.empty()) {
        std::error_code ec;
        if (!fs::remove(file, ec) || ec) return core::fail(core::ErrorCode::Io, "cannot delete " + displayPath(file) + ": " + ec.message());
    } else if (auto r = core::writeTextFileAtomic(file, writePartFile(std::move(keep))); !r) {
        return r;
    }
    LVD_LOG_INFO("lib", "part {} removed from {}", key, displayPath(file));
    return {};
}

std::optional<double> parseAwg(std::string_view text) {
    std::string t(text);
    while (!t.empty() && t.back() == ' ') t.pop_back();
    while (!t.empty() && t.front() == ' ') t.erase(t.begin());
    if (t.size() >= 3 && t.ends_with("/0")) {  // 1/0 .. 4/0
        const int n = t[0] - '0';
        if (t.size() == 3 && n >= 1 && n <= 4) return 1.0 - n;
        return std::nullopt;
    }
    char* end = nullptr;
    const double v = std::strtod(t.c_str(), &end);
    if (t.empty() || end != t.c_str() + t.size() || v < core::kGaugeMin || v > core::kGaugeMax) return std::nullopt;
    return v;
}

std::vector<GaugeVariant> gaugeVariants(const Library& library, const core::PartRef& ref) {
    std::vector<GaugeVariant> out;
    if (ref.empty()) return out;
    auto p = library.resolve(ref);
    if (!p || p->generator.empty()) return out;
    const GeneratorInfo* g = library.generator(p->generator);
    if (!g) return out;
    const auto opt = std::find_if(g->options.begin(), g->options.end(), [](const OptionDef& o) { return o.key == "awg"; });
    if (opt == g->options.end()) return out;
    auto decoded = library.decode(*g, p->mpn);
    if (!decoded || !decoded->isObject()) return out;
    for (const OptionValue& v : opt->values) {
        const auto awg = parseAwg(v.value);
        if (!awg) continue;
        core::Json o = core::Json::object();
        for (const auto& [key, value] : decoded->members())
            o.set(key, key != "awg" ? value : value.isNumber() ? core::Json(*awg) : core::Json(v.value));
        if (auto pn = library.encode(*g, o)) out.push_back({*awg, {g->id, *pn}});  // invalid combination: left out
    }
    return out;
}

}  // namespace lvd::lib
