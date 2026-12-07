// SPDX-License-Identifier: Apache-2.0
// Part library: records, generators, layers, sandbox (LIB-01..05, LIB-11).
#include <gtest/gtest.h>

#include <algorithm>

#include <filesystem>
#include <fstream>

#include "core/uuid.h"
#include "lib/library.h"

namespace fs = std::filesystem;
using namespace lvd;
using lib::Layer;
using lib::Library;
using lib::LibraryRoot;

namespace {

const fs::path kBuiltin = LVD_BUILTIN_LIBRARY_DIR;

// Temporary library folder, removed at the end of the test.
class TempLib {
public:
    TempLib() : m_dir(fs::temp_directory_path() / ("lvdh_lib_" + core::newUuid())) { fs::create_directories(m_dir); }
    ~TempLib() {
        std::error_code ec;
        fs::remove_all(m_dir, ec);
    }
    const fs::path& dir() const { return m_dir; }
    void write(const std::string& name, const std::string& text) const {
        fs::create_directories((m_dir / name).parent_path());
        std::ofstream(m_dir / name, std::ios::binary) << text;
    }

private:
    fs::path m_dir;
};

std::string issuesText(const std::vector<lib::LoadIssue>& issues) {
    std::string s;
    for (const auto& i : issues) s += i.file + ": " + i.message + "\n";
    return s;
}

const char* kToyGenerator = R"LUA(
return {
  id = "toy", family = "Toy", kind = "connector",
  options = { { key = "n", label = "Contacts", values = { "2", "3" } } },
  examples = { "TOY-2" },
  decode = function(pn)
    local n = string.match(pn, "^TOY%-(%d)$")
    if n == "2" or n == "3" then return { n = n } end
  end,
  encode = function(o) return "TOY-" .. o.n end,
  build = function(o)
    local c = {}
    for i = 1, tonumber(o.n) do c[i] = { name = tostring(i), x = i, y = 0 } end
    return { mpn = "TOY-" .. o.n, connector = { gender = "pin", cavities = c } }
  end,
}
)LUA";

}  // namespace

TEST(LIB_01, BuiltinLibraryLoadsCleanly) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    EXPECT_TRUE(l.issues().empty()) << issuesText(l.issues());
    EXPECT_NE(l.generator("dsub"), nullptr);
    EXPECT_NE(l.generator("m22759_32"), nullptr);
    EXPECT_FALSE(l.records().empty());
}

TEST(LIB_11, BuiltinGeneratorsPassTheSelfTest) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    const auto issues = l.selfTest();
    EXPECT_TRUE(issues.empty()) << issuesText(issues);
}

TEST(LIB_08b, DsubGeometry) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    auto pins = l.find("DE-9P");
    ASSERT_TRUE(pins) << pins.error().message;
    ASSERT_TRUE(pins->connector);
    EXPECT_EQ(pins->generator, "dsub");
    EXPECT_EQ(pins->connector->gender, "pin");
    ASSERT_EQ(pins->connector->cavities.size(), 9u);
    const lib::Cavity* c1 = pins->connector->cavity("1");
    const lib::Cavity* c6 = pins->connector->cavity("6");
    ASSERT_TRUE(c1 && c6);
    EXPECT_NEAR(c1->x, -5.537, 1e-9);  // top row, left in the pin face view: -2 x .109", MIL-DTL-24308K
    EXPECT_NEAR(c1->y, 1.422, 1e-9);   // .112" / 2
    EXPECT_NEAR(c6->x, -4.153, 1e-9);
    EXPECT_NEAR(c6->y, -1.422, 1e-9);

    auto sockets = l.find("DE-9S");
    ASSERT_TRUE(sockets);
    EXPECT_NEAR(sockets->connector->cavity("1")->x, 5.537, 1e-9);  // mirror image

    // Body from MIL-DTL-24308/2T (socket) and /4P (pin), figure 1: D shell B x D in front of the A x E flange.
    ASSERT_EQ(pins->connector->body.size(), 3u);
    EXPECT_NEAR(pins->connector->body[0].w, 0.666 * 25.4, 1e-3);     // B, plug
    EXPECT_NEAR(sockets->connector->body[0].w, 0.643 * 25.4, 1e-3);  // B, receptacle
    EXPECT_NEAR(pins->connector->body[1].w, 30.81, 1e-9);            // A
    EXPECT_NEAR(pins->connector->body[1].h, 12.55, 1e-9);            // E
    auto d50 = l.find("DD-50S");
    ASSERT_TRUE(d50);
    EXPECT_EQ(d50->connector->cavities.size(), 50u);
    EXPECT_FALSE(l.find("DE-15P"));  // wrong contact count for the shell
}

TEST(LIB_03, PartReferenceResolution) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    auto w = l.resolve({"m22759_32", "M22759/32-22-2"});
    ASSERT_TRUE(w) << w.error().message;
    EXPECT_EQ(w->kind, lib::PartKind::Wire);
    EXPECT_EQ(w->attributes.str("color"), "RD");
    auto rec = l.find("M39029/63-368");
    ASSERT_TRUE(rec);
    EXPECT_EQ(rec->kind, lib::PartKind::Contact);
    auto none = l.find("NO-SUCH-PART");
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code, core::ErrorCode::NotFound);
}

TEST(NET_05, GaugeVariantsKeepFamilyAndColour) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    const auto v = lib::gaugeVariants(l, {"m22759_32", "M22759/32-22-2"});
    ASSERT_EQ(v.size(), 8u);  // 26 .. 12 AWG
    bool found20 = false;
    for (const lib::GaugeVariant& g : v)
        if (g.awg == 20.0) {
            found20 = true;
            EXPECT_EQ(g.part.mpn, "M22759/32-20-2");  // still red
            EXPECT_EQ(g.part.library, "m22759_32");
        }
    EXPECT_TRUE(found20);
    EXPECT_TRUE(lib::gaugeVariants(l, {{}, "M39029/63-368"}).empty());  // a record, not a wire generator
    EXPECT_TRUE(lib::gaugeVariants(l, {}).empty());

    EXPECT_EQ(lib::parseAwg("22"), 22.0);
    EXPECT_EQ(lib::parseAwg(" 1/0 "), 0.0);
    EXPECT_EQ(lib::parseAwg("4/0"), -3.0);
    EXPECT_FALSE(lib::parseAwg("5/0"));
    EXPECT_FALSE(lib::parseAwg("41"));
    EXPECT_FALSE(lib::parseAwg("22x"));
    EXPECT_FALSE(lib::parseAwg(""));
}

TEST(LIB_04, GeneratorOptionsAreDescribed) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    const lib::GeneratorInfo* g = l.generator("dsub");
    ASSERT_NE(g, nullptr);
    ASSERT_EQ(g->options.size(), 3u);
    EXPECT_EQ(g->options[1].key, "shell");
    EXPECT_EQ(g->options[1].values.size(), 5u);
    core::Json opts = core::Json::object();
    opts.set("density", "SD");
    opts.set("gender", "S");
    opts.set("shell", "B");
    auto pn = l.encode(*g, opts);
    ASSERT_TRUE(pn);
    EXPECT_EQ(*pn, "DB-25S");
    opts = core::Json::object();
    opts.set("density", "HD");
    opts.set("gender", "P");
    opts.set("shell", "E");
    EXPECT_EQ(*l.encode(*g, opts), "DE-15P-HD");
}

TEST(LIB_08b, DsubHighDensity) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    struct Case {
        const char* pn;
        std::size_t contacts;
        double pitch;
    };
    for (const Case& c : {Case{"DE-15P-HD", 15, 2.286}, Case{"DA-26S-HD", 26, 2.286}, Case{"DB-44P-HD", 44, 2.286},
                          Case{"DC-62P-HD", 62, 2.413}, Case{"DD-78S-HD", 78, 2.413}}) {
        auto p = l.find(c.pn);
        ASSERT_TRUE(p) << c.pn << ": " << p.error().message;
        ASSERT_EQ(p->connector->cavities.size(), c.contacts) << c.pn;
        // Neighbours in the first row are one pitch apart; rows are .078" apart, .082" in the four-row
        // DD-78 HD (MIL-DTL-24308K figure A-5, arrangement 2: rows at +-.041" and +-.123").
        const auto& k = p->connector->cavities;
        EXPECT_NEAR(std::abs(k[1].x - k[0].x), c.pitch, 2e-3) << c.pn;  // coordinates in 0.001 mm
        EXPECT_NEAR(k[0].y - k.back().y, c.contacts == 78 ? 3 * 2.0828 : 2 * 1.9812, 2e-3) << c.pn;
    }
    // DD-78 HD: rows of 20/19/20/19, the first and third half a pitch off the second and fourth, all centred.
    auto hd78 = l.find("DD-78P-HD");
    ASSERT_TRUE(hd78);
    const lib::ConnectorDef& d78 = *hd78->connector;
    EXPECT_NEAR(d78.cavity("1")->y, 0.123 * 25.4, 0.01);
    EXPECT_NEAR(d78.cavity("21")->y, 0.041 * 25.4, 0.01);
    EXPECT_NEAR(d78.cavity("20")->x, 0.9025 * 25.4, 0.02);
    EXPECT_NEAR(d78.cavity("39")->x, 0.855 * 25.4, 0.02);
    EXPECT_NEAR(d78.cavity("60")->y, -0.123 * 25.4, 0.01);
    EXPECT_FALSE(l.find("DE-9P-HD"));  // no 9-way high density

    // DE-15 HD pin insert, Amphenol CN-DSUBHD15PN-000: row 2 half a pitch left of row 1, row 3 aligned with row 1.
    auto hd15 = l.find("DE-15P-HD");
    ASSERT_TRUE(hd15);
    const lib::ConnectorDef& f = *hd15->connector;
    EXPECT_NEAR(f.cavity("6")->x, f.cavity("1")->x - 2.286 / 2, 2e-3);
    EXPECT_NEAR(f.cavity("11")->x, f.cavity("1")->x, 1e-6);
    EXPECT_NEAR(f.cavity("15")->x, f.cavity("5")->x, 1e-6);
    EXPECT_NEAR(f.cavity("1")->y - f.cavity("6")->y, 1.9812, 2e-3);
    EXPECT_LT(f.cavity("1")->x, f.cavity("5")->x);  // numbered left to right on the pin face
    // The pattern is centred on the insert.
    double minX = 1e9, maxX = -1e9;
    for (const lib::Cavity& c : f.cavities) {
        minX = std::min(minX, c.x);
        maxX = std::max(maxX, c.x);
    }
    EXPECT_NEAR(minX + maxX, 0.0, 1e-6);

    // DB-44 HD pin insert, Amphenol CN-DSUBHD44PN-000: row 2 (16..30) half a pitch left of row 1 (1..15); the short
    // row 3 (31..44) is aligned with pins 1..14 and leaves the last position empty.
    auto hd44 = l.find("DB-44P-HD");
    ASSERT_TRUE(hd44);
    const lib::ConnectorDef& g = *hd44->connector;
    EXPECT_NEAR(g.cavity("16")->x, g.cavity("1")->x - 2.286 / 2, 2e-3);
    EXPECT_NEAR(g.cavity("30")->x, g.cavity("15")->x - 2.286 / 2, 2e-3);
    EXPECT_NEAR(g.cavity("31")->x, g.cavity("1")->x, 1e-6);
    EXPECT_NEAR(g.cavity("44")->x, g.cavity("14")->x, 1e-6);
}

TEST(LIB_09, M27500Cable) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    auto c = l.find("M27500-22SB2T23");
    ASSERT_TRUE(c) << c.error().message;
    EXPECT_EQ(c->kind, lib::PartKind::Cable);
    EXPECT_EQ(c->attributes.num("awg", 0), 22);
    EXPECT_EQ(c->attributes.num("conductors", 0), 2);
    EXPECT_EQ(c->attributes.str("basic_wire"), "M22759/32");
    const core::Json* colours = c->attributes.find("core_colors");
    ASSERT_TRUE(colours && colours->isArray());
    EXPECT_EQ(colours->items()[0].str(), "WH");  // Table III A
    EXPECT_EQ(colours->items()[1].str(), "BU");
    auto b = l.find("M27500F22SB3T23");  // Table III B
    ASSERT_TRUE(b);
    EXPECT_EQ(b->attributes.find("core_colors")->items()[2].str(), "YE");
    EXPECT_FALSE(l.find("M27500-22SB1U00"));   // an unshielded cable needs 2 or more wires
    EXPECT_FALSE(l.find("M27500-10SB12T23"));  // 10 to 15 wires only for AWG 12 and smaller
    EXPECT_FALSE(l.find("M27500-22SB2T73"));   // double jacket without double shield
    EXPECT_TRUE(l.find("M27500-22SB2V73"));
}

TEST(LIB_08a, D38999FromMilStd1560) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    ASSERT_TRUE(l.issues().empty()) << issuesText(l.issues());
    // 9-35: 6 x 22D (MIL-STD-1560C figure 1).
    auto a35 = l.find("D38999/26WA35PN");
    ASSERT_TRUE(a35) << a35.error().message;
    EXPECT_EQ(a35->generator, "d38999");
    ASSERT_EQ(a35->connector->cavities.size(), 6u);
    for (const lib::Cavity& c : a35->connector->cavities) EXPECT_EQ(c.contactSize, "22D");
    EXPECT_EQ(a35->attributes.str("arrangement"), "9-35");
    // 15-97: 8 x 20 + 4 x 16; contact A at (+.065", +.234").
    auto d97 = l.find("D38999/20WD97PN");
    ASSERT_TRUE(d97) << d97.error().message;
    ASSERT_EQ(d97->connector->cavities.size(), 12u);
    const lib::Cavity* a = d97->connector->cavity("A");
    ASSERT_NE(a, nullptr);
    EXPECT_NEAR(a->x, 0.065 * 25.4, 1e-3);
    EXPECT_NEAR(a->y, 0.234 * 25.4, 1e-3);
    EXPECT_EQ(a->contactSize, "20");
    EXPECT_EQ(d97->connector->cavity("C")->contactSize, "16");
    EXPECT_EQ(d97->connector->cavity("C")->awgMin, 16);
    // The socket insert is the mirror image of the pin insert.
    auto d97s = l.find("D38999/20WD97SN");
    ASSERT_TRUE(d97s);
    EXPECT_NEAR(d97s->connector->cavity("A")->x, -0.065 * 25.4, 1e-3);
    // 25-35: 128 x 22D.
    auto j35 = l.find("D38999/26WJ35SN");
    ASSERT_TRUE(j35);
    EXPECT_EQ(j35->connector->cavities.size(), 128u);
    EXPECT_FALSE(l.find("D38999/26WA99PN"));  // no such arrangement
    EXPECT_FALSE(l.find("D38999/99WA35PN"));  // no such slash sheet
}

TEST(LIB_01, LaterLayersOverride) {
    TempLib company;
    company.write("parts.json", R"({"format": "lvdharness.parts", "version": 1, "parts": [
        {"kind": "contact", "mpn": "M39029/63-368", "description": "company version"}]})");
    company.write("toy.lua", kToyGenerator);
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}, {Layer::Company, company.dir()}};
    l.load(roots);
    EXPECT_TRUE(l.issues().empty()) << issuesText(l.issues());
    auto p = l.find("M39029/63-368");
    ASSERT_TRUE(p);
    EXPECT_EQ(p->description, "company version");
    EXPECT_EQ(p->layer, Layer::Company);
    auto toy = l.find("TOY-3");
    ASSERT_TRUE(toy) << toy.error().message;
    EXPECT_EQ(toy->connector->cavities.size(), 3u);
    EXPECT_TRUE(l.selfTest().empty()) << issuesText(l.selfTest());
}

TEST(LIB_01, BomTemplatesBesideThePartsAreNotReadAsParts) {
    TempLib company;
    company.write("parts.json", R"({"format": "lvdharness.parts", "version": 1, "parts": [{"kind": "contact", "mpn": "C1"}]})");
    company.write("bom_templates/purchasing.json", R"({"format": "lvdharness.bom-template", "version": 1, "name": "x"})");
    Library l;
    const LibraryRoot roots[] = {{Layer::Company, company.dir()}};
    l.load(roots);
    EXPECT_TRUE(l.issues().empty()) << issuesText(l.issues());
    EXPECT_TRUE(l.find("C1"));
}

TEST(LIB_12, InternalPartNumberIsTheKeyAndManufacturerNumbersFindThePart) {
    TempLib company;
    company.write("lvd.json", R"({"format": "lvdharness.parts", "version": 1, "parts": [
        {"kind": "connector", "internal_pn": "LVD-100", "mpn": "DE-9S", "manufacturer": "Generic",
         "manufacturer_pns": [{"manufacturer": "Amphenol", "mpn": "L717SDE09S"}],
         "connector": {"gender": "socket", "cavities": [{"name": "1", "x": 0, "y": 0}]}},
        {"kind": "contact", "internal_pn": "CUST 77/1"}]})");
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}, {Layer::Company, company.dir()}};
    l.load(roots);
    EXPECT_TRUE(l.issues().empty()) << issuesText(l.issues());
    for (const char* pn : {"LVD-100", "DE-9S", "L717SDE09S"}) {
        auto p = l.find(pn);
        ASSERT_TRUE(p) << pn;
        EXPECT_EQ(p->key(), "LVD-100") << pn;  // the company part wins over the D-Sub generator for DE-9S
        EXPECT_EQ(p->layer, Layer::Company);
    }
    auto onlyInternal = l.find("CUST 77/1");  // a customer's format, without a manufacturer part number
    ASSERT_TRUE(onlyInternal);
    EXPECT_TRUE(onlyInternal->mpn.empty());
    EXPECT_TRUE(l.find("DE-9P"));  // the generator still makes the others

    TempLib bad;
    bad.write("bad.json", R"({"format": "lvdharness.parts", "version": 1, "parts": [
        {"kind": "contact", "internal_pn": " LVD-1"}, {"kind": "contact"},
        {"kind": "contact", "internal_pn": "X", "manufacturer_pns": [{"manufacturer": "A"}]}]})");
    const LibraryRoot badRoots[] = {{Layer::Project, bad.dir()}};
    l.load(badRoots);
    EXPECT_EQ(l.issues().size(), 3u) << issuesText(l.issues());
}

TEST(LIB_12, SavedPartsAreCanonicalAndReplacedInTheirFile) {
    TempLib company;
    lib::Part p;
    p.kind = lib::PartKind::Connector;
    p.internalPn = "LVD/C:0001";
    p.mpn = "XYZ-16";
    p.description = "first";
    p.connector = lib::ConnectorDef{};
    p.connector->gender = "pin";
    p.connector->cavities = {{"1", -1.27, 0, "", 0, 0}, {"2", 1.27, 0, "", 20, 24}};
    auto file = lib::savePart(company.dir(), p);
    ASSERT_TRUE(file) << file.error().message;
    EXPECT_EQ(file->filename(), "LVD_C_0001.json");
    // A second part in the same file, then the first one edited: one record each, sorted, canonical.
    lib::Part q = p;
    q.internalPn = "LVD/C:0000";
    q.mpn.clear();
    auto second = lib::savePart(company.dir(), q, *file);
    ASSERT_TRUE(second) << second.error().message;
    p.description = "second";
    auto edited = lib::savePart(company.dir(), p, *file, "LVD/C:0001");
    ASSERT_TRUE(edited) << edited.error().message;
    Library l;
    const LibraryRoot roots[] = {{Layer::Company, company.dir()}};
    l.load(roots);
    EXPECT_TRUE(l.issues().empty()) << issuesText(l.issues());
    ASSERT_EQ(l.records().size(), 2u);
    EXPECT_EQ(l.find("XYZ-16")->description, "second");
    std::string text;
    {
        std::ifstream in(*file, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    EXPECT_EQ(text, lib::writePartFile(l.records()));
    EXPECT_LT(text.find("LVD/C:0000"), text.find("LVD/C:0001"));
    // Renamed: the old record goes.
    p.internalPn = "LVD/C:0002";
    auto renamed = lib::savePart(company.dir(), p, *file, "LVD/C:0001");
    ASSERT_TRUE(renamed) << renamed.error().message;
    l.load(roots);
    EXPECT_FALSE(l.find("LVD/C:0001"));
    EXPECT_TRUE(l.find("LVD/C:0002"));
    // Not a valid record: nothing written.
    p.connector->cavities.clear();
    EXPECT_FALSE(lib::savePart(company.dir(), p));
    EXPECT_EQ(lib::partFileName("..\\x"), "_._x");  // no hidden file, no "." or ".."
    EXPECT_EQ(lib::partFileName(""), "part");

    // Deleted: the other part stays in the file; the last one takes the file with it.
    ASSERT_TRUE(lib::removePart(*file, "LVD/C:0000"));
    l.load(roots);
    EXPECT_FALSE(l.find("LVD/C:0000"));
    EXPECT_TRUE(l.find("LVD/C:0002"));
    EXPECT_FALSE(lib::removePart(*file, "NOT-THERE"));
    ASSERT_TRUE(lib::removePart(*file, "LVD/C:0002"));
    EXPECT_FALSE(fs::exists(*file));
}

TEST(LIB_09, GenericConnectorOnAGrid) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    auto p = l.find("GEN-CONN-2X8-2.54-S-A");
    ASSERT_TRUE(p) << p.error().message;
    EXPECT_EQ(p->generator, "generic_connector");
    ASSERT_TRUE(p->connector);
    ASSERT_EQ(p->connector->cavities.size(), 16u);
    EXPECT_TRUE(p->attributes.boolean("generic", false));
    EXPECT_NE(p->description.find("TO DEFINE"), std::string::npos);
    const lib::Cavity* a1 = p->connector->cavity("A1");
    const lib::Cavity* b8 = p->connector->cavity("B8");
    ASSERT_TRUE(a1 && b8);
    EXPECT_NEAR(a1->x, 8.89, 1e-9);  // socket insert: the mirror image, A1 top right
    EXPECT_NEAR(a1->y, 1.27, 1e-9);
    EXPECT_NEAR(b8->x, -8.89, 1e-9);
    EXPECT_NEAR(b8->y, -1.27, 1e-9);
    auto pins = l.find("GEN-CONN-1X4-5.08-P");
    ASSERT_TRUE(pins);
    ASSERT_TRUE(pins->connector->cavity("4"));
    EXPECT_NEAR(pins->connector->cavity("1")->x, -7.62, 1e-9);
    EXPECT_FALSE(pins->connector->body.empty());
    EXPECT_FALSE(l.find("GEN-CONN-2X08-2.54-P"));  // one part number per part
    EXPECT_FALSE(l.find("GEN-CONN-5X8-2.54-P"));
    EXPECT_FALSE(l.find("GEN-CONN-2X8-2.50-P"));
}

TEST(LIB_09, GenericWireInAwgOrSquareMillimetres) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    auto metric = l.find("GEN-WIRE-0.5MM2-PVC-C5B-RD");
    ASSERT_TRUE(metric) << metric.error().message;
    EXPECT_EQ(metric->kind, lib::PartKind::Wire);
    EXPECT_EQ(metric->generator, "generic_wire");
    EXPECT_DOUBLE_EQ(metric->attributes.num("area_mm2", 0), 0.5);
    EXPECT_FALSE(metric->attributes.find("awg"));  // a metric size has no AWG
    EXPECT_EQ(metric->attributes.str("color"), "RD");
    EXPECT_GT(metric->attributes.num("od_mm", 0), 1.0);
    EXPECT_NEAR(metric->attributes.num("r_ohm_km", 0), 17.241 / 0.5 * 1.02, 0.01);
    auto big = l.find("GEN-WIRE-1/0AWG-XLPE-C6T-GNYE");
    ASSERT_TRUE(big) << big.error().message;
    EXPECT_EQ(big->attributes.num("awg", 99), 0.0);  // 1/0 AWG
    EXPECT_NEAR(big->attributes.num("area_mm2", 0), 53.5, 0.2);
    auto awg22 = l.find("GEN-WIRE-22AWG-PTFE-C2T-WH");
    ASSERT_TRUE(awg22);
    EXPECT_NEAR(awg22->attributes.num("area_mm2", 0), 0.326, 0.001);  // 0.644 mm diameter
    EXPECT_GT(big->attributes.num("od_mm", 0), awg22->attributes.num("od_mm", 0));
    EXPECT_FALSE(l.find("GEN-WIRE-0.6MM2-PVC-C5B-RD"));  // not a standard size
    EXPECT_FALSE(l.find("GEN-WIRE-22AWG-PVC-C4B-RD"));   // no class 4
}

TEST(LIB_13, GenericPartsHaveTheGenPrefixAndTheirOldNumbersStillResolve) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    // Old numbers (files before format version 2, an agent, a company record) resolve to the GEN- part.
    for (const auto& [old, now] : {std::pair{"PET-EXP-06", "GEN-PET-EXP-06"}, std::pair{"TB-19", "GEN-TB-19"},
                                   std::pair{"GROMMET-10", "GEN-GROMMET-10"}, std::pair{"PA-CONV-NW10", "GEN-PA-CONV-NW10"},
                                   std::pair{"GC-1X4-2.54-P", "GEN-CONN-1X4-2.54-P"}, std::pair{"GW-22AWG-PTFE-C2T-WH", "GEN-WIRE-22AWG-PTFE-C2T-WH"}}) {
        auto p = l.resolve({"", old});
        ASSERT_TRUE(p) << old << ": " << p.error().message;
        EXPECT_EQ(p->mpn, now);
    }
    EXPECT_FALSE(l.resolve({"", "TB-XYZ"}));  // not one of ours
    // Default models (LIB-13) are marked, and are not placeholders: no CHK-10 warning for them.
    for (const char* pn : {"DE-9P", "GEN-PET-EXP-06", "GEN-TB-19", "GEN-WIRE-22AWG-PTFE-C2T-WH"}) {
        auto p = l.find(pn);
        ASSERT_TRUE(p) << pn;
        EXPECT_TRUE(p->attributes.boolean("default_model", false)) << pn;
        EXPECT_FALSE(p->attributes.boolean("generic", false)) << pn;
    }
    EXPECT_FALSE(l.find("GEN-CONN-1X4-2.54-P")->attributes.boolean("default_model", false));  // a placeholder
}

TEST(LIB_13, GenericDSubBackshells) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    auto straight = l.find("GEN-DHOOD-E-S-P-JS");
    ASSERT_TRUE(straight) << straight.error().message;
    EXPECT_EQ(straight->kind, lib::PartKind::Backshell);
    EXPECT_EQ(straight->attributes.str("for_family"), "D-Sub");
    EXPECT_EQ(straight->attributes.str("shell"), "E");
    EXPECT_FALSE(straight->attributes.boolean("emi", true));
    EXPECT_GT(straight->attributes.num("cable_entry_mm", 0), straight->attributes.num("cable_entry_min_mm", 99));
    ASSERT_EQ(straight->body.size(), 2u);
    EXPECT_DOUBLE_EQ(straight->body[1].az, 1.0);
    // 90 degrees towards the key side: the exit sleeve and the exit direction along y.
    auto angled = l.find("GEN-DHOOD-B-90T-M-TS");
    ASSERT_TRUE(angled);
    EXPECT_TRUE(angled->attributes.boolean("emi", false));
    ASSERT_EQ(angled->body.size(), 2u);
    EXPECT_NEAR(angled->body[1].ay, 1.0, 1e-9);
    const core::Json* dir = angled->attributes.find("exit_dir");
    ASSERT_TRUE(dir && dir->isArray() && dir->items().size() == 3);
    EXPECT_NEAR(dir->items()[1].num(), 1.0, 1e-9);
    // 45 degrees to the left: the direction between -x and z.
    auto left = l.find("GEN-DHOOD-A-45L-X-LT");
    ASSERT_TRUE(left);
    EXPECT_NEAR(left->body[1].ax, -std::sqrt(0.5), 1e-3);
    EXPECT_NEAR(left->body[1].az, std::sqrt(0.5), 1e-3);
    EXPECT_FALSE(left->attributes.find("thread"));  // a latch has no screws
    // A body with a turned solid survives the JSON round trip; a zero axis is refused.
    auto back = lib::partFromJson(lib::toJson(*angled), "p");
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(back->body, angled->body);
    auto broken = lib::partFromJson(core::Json::parse(
        R"({"kind": "backshell", "mpn": "X", "body": [{"type": "box", "x": 0, "y": 0, "z": 1, "w": 1, "h": 1, "d": 1, "axis": [0, 0, 0]}]})").value(), "p");
    EXPECT_FALSE(broken);
    EXPECT_FALSE(l.find("GEN-DHOOD-F-S-P-JS"));
    EXPECT_FALSE(l.find("GEN-DHOOD-E-60T-P-JS"));
}

TEST(LIB_13, GenericCablesTerminalsAndCircularConnectors) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    // Multi-core: DIN 47100 colours, shield, estimated diameter growing with the cores.
    auto mc = l.find("GEN-MC-12X0.25-S");
    ASSERT_TRUE(mc) << mc.error().message;
    EXPECT_EQ(mc->kind, lib::PartKind::Cable);
    EXPECT_EQ(mc->attributes.num("conductors", 0), 12.0);
    EXPECT_TRUE(mc->attributes.boolean("shield", false));
    const core::Json* colors = mc->attributes.find("core_colors");
    ASSERT_TRUE(colors && colors->items().size() == 12u);
    EXPECT_EQ(colors->items()[0].str(), "WH");
    EXPECT_EQ(colors->items()[1].str(), "BN");
    EXPECT_EQ(colors->items()[10].str(), "GY/PK");
    EXPECT_GT(mc->attributes.num("od_mm", 0), l.find("GEN-MC-4X0.25")->attributes.num("od_mm", 99));
    EXPECT_FALSE(l.find("GEN-MC-9X0.5"));  // not a usual core count
    // Ferrules and crimp terminals.
    auto fer = l.find("GEN-FER-1.5-8");
    ASSERT_TRUE(fer);
    EXPECT_EQ(fer->kind, lib::PartKind::Terminal);
    EXPECT_EQ(fer->attributes.str("terminal_type"), "ferrule");
    EXPECT_DOUBLE_EQ(fer->attributes.num("strip_mm", 0), 10.0);  // sleeve + collar
    EXPECT_DOUBLE_EQ(l.find("GEN-FER-1.5-8-N")->attributes.num("strip_mm", 0), 8.0);
    auto ring = l.find("GEN-RING-BU-M5");
    ASSERT_TRUE(ring);
    EXPECT_EQ(ring->attributes.str("terminal_type"), "ring");
    EXPECT_EQ(ring->attributes.str("stud"), "M5");
    EXPECT_DOUBLE_EQ(ring->attributes.num("area_max_mm2", 0), 2.5);
    EXPECT_EQ(l.find("GEN-FORK-RD-M3-N")->attributes.str("terminal_type"), "spade");
    EXPECT_FALSE(l.find("GEN-RING-GN-M5"));
    // M8 / M12: contacts, coding as polarization (CHK-05), an angled outlet with its own cable exit.
    auto m12 = l.find("GEN-M12-A5-P-S");
    ASSERT_TRUE(m12 && m12->connector);
    EXPECT_EQ(m12->connector->cavities.size(), 5u);
    EXPECT_NEAR(m12->connector->cavity("5")->x, 0.0, 1e-9);  // centre contact
    EXPECT_EQ(m12->attributes.str("polarization"), "A");
    EXPECT_FALSE(m12->attributes.find("exit_dir"));
    auto three = l.find("GEN-M8-A3-S-S");
    ASSERT_TRUE(three && three->connector);
    EXPECT_TRUE(three->connector->cavity("4"));
    EXPECT_FALSE(three->connector->cavity("2"));  // three-pole: contacts 1, 3, 4
    auto angled = l.find("GEN-M12-D4-P-A");
    ASSERT_TRUE(angled);
    EXPECT_EQ(angled->attributes.str("polarization"), "D");
    ASSERT_TRUE(angled->attributes.find("exit_dir"));
    EXPECT_FALSE(l.find("GEN-M12-D5-P-S"));
}

TEST(LIB_02, BadRecordsAreReportedAndSkipped) {
    TempLib t;
    t.write("bad.json", R"({"format": "lvdharness.parts", "version": 1, "parts": [
        {"kind": "connector", "mpn": "NO-CAVITIES", "connector": {"cavities": []}},
        {"kind": "warp-drive", "mpn": "X"},
        {"kind": "contact", "mpn": "GOOD"}]})");
    t.write("notjson.json", "{ nope");
    Library l;
    const LibraryRoot roots[] = {{Layer::Project, t.dir()}};
    l.load(roots);
    EXPECT_EQ(l.issues().size(), 3u) << issuesText(l.issues());
    EXPECT_TRUE(l.find("GOOD"));
}

TEST(LIB_05, GeneratorsAreSandboxed) {
    TempLib t;
    t.write("io.lua", R"(return { id = "io", kind = "other", decode = function() return io.open("x") end })");
    t.write("os.lua", R"(os.execute("echo hi") return {})");
    t.write("loop.lua", R"(while true do end)");
    t.write("req.lua", R"(local x = require("socket") return {})");
    t.write("big.lua", R"(local t = {} for i = 1, 1e9 do t[i] = string.rep("x", 1000) end return {})");
    Library l;
    const LibraryRoot roots[] = {{Layer::Project, t.dir()}};
    l.load(roots);
    // io.lua loads (describe does not touch io); the others fail at load time.
    EXPECT_EQ(l.issues().size(), 4u) << issuesText(l.issues());
    ASSERT_NE(l.generator("io"), nullptr);
    auto r = l.decode(*l.generator("io"), "X");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("io"), std::string::npos) << r.error().message;
}

TEST(LIB_03, GeneratorErrorsPointAtFileAndLine) {
    TempLib t;
    t.write("broken.lua", "return {\n  id = 'broken', kind = 'connector',\n"
                          "  decode = function(pn) return { s = pn } end,\n"
                          "  build = function(o)\n    error('no such shell')\n  end,\n}\n");
    t.write("syntax.lua", "return { id = \n");
    Library l;
    const LibraryRoot roots[] = {{Layer::Project, t.dir()}};
    l.load(roots);
    ASSERT_EQ(l.issues().size(), 1u);
    EXPECT_NE(l.issues()[0].message.find("syntax.lua"), std::string::npos) << l.issues()[0].message;
    auto r = l.resolve({"broken", "ANY"});
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("broken.lua:5"), std::string::npos) << r.error().message;
    EXPECT_NE(r.error().message.find("no such shell"), std::string::npos) << r.error().message;
}

TEST(LIB_03, GeneratorsGiveConnectorBodies) {
    Library l;
    const LibraryRoot roots[] = {{Layer::Builtin, kBuiltin}};
    l.load(roots);
    ASSERT_TRUE(l.issues().empty()) << issuesText(l.issues());
    // D-Sub: front shell, flange as wide as the face, rear housing; behind the mating face (z >= 0).
    auto de9 = l.find("DE-9S");
    ASSERT_TRUE(de9) << de9.error().message;
    ASSERT_EQ(de9->connector->body.size(), 3u);
    EXPECT_EQ(de9->connector->body[1].type, "box");
    EXPECT_NEAR(de9->connector->body[1].w, de9->connector->face.width, 1e-9);
    for (const lib::BodySolid& s : de9->connector->body) EXPECT_GE(s.z - s.d / 2, -1e-9);
    // D38999: a plug is cylinders; a wall mount receptacle has a square flange.
    auto plug = l.find("D38999/26WA35PN");
    ASSERT_TRUE(plug);
    ASSERT_FALSE(plug->connector->body.empty());
    for (const lib::BodySolid& s : plug->connector->body) EXPECT_EQ(s.type, "cylinder");
    auto wall = l.find("D38999/20WD97PN");
    ASSERT_TRUE(wall);
    EXPECT_TRUE(std::any_of(wall->connector->body.begin(), wall->connector->body.end(), [](const lib::BodySolid& s) { return s.type == "box"; }));
    // A larger shell has a larger body.
    auto big = l.find("D38999/26WJ35SN");
    ASSERT_TRUE(big);
    EXPECT_GT(big->connector->body[0].diameter, plug->connector->body[0].diameter);
    // The body survives the JSON round trip; a bad one is refused with its path (IO-07).
    auto again = lib::partFromJson(lib::toJson(*de9), "p");
    ASSERT_TRUE(again);
    EXPECT_EQ(again->connector->body, de9->connector->body);
    auto j = core::Json::parse(R"({"kind": "connector", "mpn": "X", "connector": {"cavities": [{"name": "1"}],
        "body": [{"type": "cone", "diameter": 5, "length": 5}]}})");
    ASSERT_TRUE(j);
    auto r = lib::partFromJson(*j, "p");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("p.connector.body[0].type"), std::string::npos) << r.error().message;
}
