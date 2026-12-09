// SPDX-License-Identifier: Apache-2.0
// MCP server and harness tools for AI agents (SPEC AI-02..05).
#include <gtest/gtest.h>

#include <filesystem>
#include <sstream>
#include <string>

#include "core/harness_io.h"
#include "core/json.h"
#include "core/ops.h"
#include "core/uuid.h"
#include "mcp/agent_session.h"
#include "mcp/drawing_tools.h"
#include "mcp/pipe_relay.h"
#include "mcp/harness_tools.h"
#include "mcp/lua_tools.h"
#include "mcp/reference.h"
#include "script/api_json.h"
#include "script/engine.h"
#include "mcp/server.h"

namespace fs = std::filesystem;
using namespace lvd;
using core::Json;

namespace {

Json parse(const std::string& text) {
    auto j = Json::parse(text);
    EXPECT_TRUE(j.has_value()) << text;
    return j ? *j : Json();
}

Json request(mcp::Server& s, int id, const std::string& method, Json params = Json::object()) {
    Json r = Json::object();
    r.set("jsonrpc", "2.0");
    r.set("id", id);
    r.set("method", method);
    r.set("params", std::move(params));
    const auto reply = s.handle(r.dump());
    EXPECT_TRUE(reply.has_value());
    return reply ? parse(*reply) : Json();
}

// A temporary copy of the demo project and an MCP server on it.
struct DemoServer {
    fs::path dir = fs::temp_directory_path() / ("lvdh_mcp_" + core::newUuid());
    fs::path harness = dir / "harnesses" / "W1.lvdhw";
    std::unique_ptr<mcp::FileWorkspace> ws;
    mcp::Server server{"lvdharness", "test"};
    int next = 1;

    DemoServer() {
        fs::copy(fs::path(LVD_TEST_DATA_DIR) / "demo", dir, fs::copy_options::recursive);
        mcp::FileWorkspace::Options o;
        o.libraryRoots = {{lib::Layer::Builtin, LVD_BUILTIN_LIBRARY_DIR}};
        auto w = mcp::FileWorkspace::open(dir / "demo.lvdhp", o);
        EXPECT_TRUE(w.has_value()) << (w ? "" : w.error().message);
        if (w) ws = std::move(*w);
        if (ws) mcp::addHarnessTools(server, *ws);
    }
    ~DemoServer() {
        ws.reset();
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    // Calls a tool; returns its text and whether it failed.
    std::pair<std::string, bool> call(const std::string& tool, const std::string& argsJson = "{}") {
        Json p = Json::object();
        p.set("name", tool);
        p.set("arguments", parse(argsJson));
        const Json r = request(server, next++, "tools/call", std::move(p));
        const Json* result = r.find("result");
        if (!result) return {r.dump(), true};
        const Json* content = result->find("content");
        std::string text = content && !content->items().empty() ? content->items()[0].str("text") : std::string{};
        return {text, result->boolean("isError", false)};
    }
    core::Harness onDisk() const {
        auto h = core::loadHarnessFile(harness);
        EXPECT_TRUE(h.has_value());
        return h ? *h : core::Harness{};
    }
};

}  // namespace

TEST(AI_02, InitializeListAndProtocolErrors) {
    mcp::Server s("lvdharness", "1.0", "hello");
    s.addTool({"echo", "Echoes.", mcp::schemaObject({{"text", mcp::schemaString("Text.")}}), true,
               [](const Json& a) -> core::Result<std::string> { return a.str("text"); }});
    Json p = Json::object();
    p.set("protocolVersion", "2025-03-26");
    const Json init = request(s, 1, "initialize", p);
    ASSERT_NE(init.find("result"), nullptr) << init.dump();
    EXPECT_EQ(init.find("result")->str("protocolVersion"), "2025-03-26");
    EXPECT_EQ(init.find("result")->find("serverInfo")->str("name"), "lvdharness");
    EXPECT_EQ(init.find("result")->str("instructions"), "hello");
    Json future = Json::object();
    future.set("protocolVersion", "2099-01-01");
    EXPECT_EQ(request(s, 2, "initialize", future).find("result")->str("protocolVersion"), std::string(mcp::kProtocolVersion));
    // A notification gets no reply.
    EXPECT_FALSE(s.handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").has_value());
    const Json list = request(s, 3, "tools/list");
    ASSERT_EQ(list.find("result")->find("tools")->items().size(), 1u);
    EXPECT_EQ(list.find("result")->find("tools")->items()[0].str("name"), "echo");
    EXPECT_EQ(request(s, 4, "ping").find("result")->type(), Json::Type::Object);
    // Errors: unknown method, unknown tool, malformed JSON, not an object, bad id.
    EXPECT_EQ(request(s, 5, "resources/list").find("error")->num("code", 0), -32601);
    Json call = Json::object();
    call.set("name", "nope");
    EXPECT_EQ(request(s, 6, "tools/call", call).find("error")->num("code", 0), -32602);
    EXPECT_EQ(parse(*s.handle("{not json")).find("error")->num("code", 0), -32700);
    EXPECT_EQ(parse(*s.handle("[1,2]")).find("error")->num("code", 0), -32600);
    EXPECT_EQ(parse(*s.handle(R"({"jsonrpc":"2.0","id":{},"method":"ping"})")).find("error")->num("code", 0), -32600);
    // A string id comes back as it was.
    EXPECT_EQ(parse(*s.handle(R"({"jsonrpc":"2.0","id":"a7","method":"ping"})")).str("id"), "a7");
    // A tool call with arguments of the wrong type is a tool error, not a crash.
    const Json bad = parse(*s.handle(R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"echo","arguments":[1]}})"));
    EXPECT_TRUE(bad.find("result")->boolean("isError", false));
    const Json ok = parse(*s.handle(R"({"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"echo","arguments":{"text":"hi"}}})"));
    EXPECT_EQ(ok.find("result")->find("content")->items()[0].str("text"), "hi");
}

TEST(AI_03, ReadsTheHarnessChecksTablesAndLibrary) {
    DemoServer d;
    ASSERT_TRUE(d.ws);
    auto [list, listFailed] = d.call("list_harnesses");
    EXPECT_FALSE(listFailed) << list;
    EXPECT_NE(list.find("\"wires\": 5"), std::string::npos) << list;
    auto [h, hFailed] = d.call("get_harness");
    EXPECT_FALSE(hFailed) << h;
    const Json hj = parse(h);
    ASSERT_TRUE(hj.find("wires"));
    EXPECT_EQ(hj.find("wires")->items()[0].str("from"), "P1.1");
    EXPECT_EQ(hj.find("wires")->items()[1].str("to"), "SP1");
    EXPECT_EQ(hj.find("cables")->items()[0].str("kind"), "twisted_pair");
    EXPECT_EQ(hj.find("connectors")->items()[0].find("cavity_count")->num(), 9);
    auto [checks, checksFailed] = d.call("run_checks");
    EXPECT_FALSE(checksFailed);
    EXPECT_NE(checks.find("error(s)"), std::string::npos);
    auto [wl, wlFailed] = d.call("get_table", R"({"table":"wirelist"})");
    EXPECT_FALSE(wlFailed);
    EXPECT_NE(wl.find("W1"), std::string::npos);
    EXPECT_TRUE(d.call("get_table", R"({"table":"recipes"})").second);
    auto [found, foundFailed] = d.call("search_library", R"({"query":"DE-9S"})");
    EXPECT_FALSE(foundFailed);
    EXPECT_NE(found.find("resolves"), std::string::npos) << found;
    auto [part, partFailed] = d.call("get_part", R"({"part_number":"DE-9S"})");
    EXPECT_FALSE(partFailed) << part;
    EXPECT_NE(part.find("cavities"), std::string::npos);
}

TEST(AI_04, AnAgentMakesAFlatCableThroughThreeConnectors) {
    DemoServer d;
    for (const char* refdes : {"J7", "J8", "J9"}) {
        auto [text, failed] = d.call("add_connector", std::string(R"({"part_number":"GEN-IDC-2X5-2.54-S","refdes":")") + refdes + "\"}");
        ASSERT_FALSE(failed) << text;
    }
    auto [made, failed] = d.call("make_flat_cable", R"({"connectors":["J7","J8","J9"],"part_number":"GEN-FC-1.27-10"})");
    ASSERT_FALSE(failed) << made;
    EXPECT_NE(made.find("10 conductors on 3 connectors"), std::string::npos) << made;
    const core::Harness h = d.onDisk();
    const auto flat = std::find_if(h.cables.begin(), h.cables.end(), [](const core::Cable& c) { return c.kind == core::CableKind::Flat; });
    ASSERT_NE(flat, h.cables.end());
    EXPECT_EQ(flat->stops.size(), 3u);
    EXPECT_EQ(flat->cores.size(), 20u);
    // Refused: a plain cable tool on a flat cable part, an unknown connector, a connector without conductor map.
    EXPECT_TRUE(d.call("make_flat_cable", R"({"connectors":["J7","NOPE"],"part_number":"GEN-FC-1.27-10"})").second);
    EXPECT_TRUE(d.call("make_flat_cable", R"({"connectors":["J7","P1"],"part_number":"GEN-FC-1.27-10"})").second);
    EXPECT_TRUE(d.call("make_flat_cable", R"({"connectors":["J7"],"part_number":"GEN-FC-1.27-10"})").second);
    // Terminated again without J8.
    auto [again, againFailed] = d.call("make_flat_cable", R"({"connectors":["J7","J9"],"part_number":"GEN-FC-1.27-10","cable":"FC1"})");
    ASSERT_FALSE(againFailed) << again;
    const core::Harness after = d.onDisk();
    const core::Id flatId = flat->id;
    EXPECT_EQ(std::count_if(after.wires.begin(), after.wires.end(), [&](const core::Wire& w) { return w.cable == flatId; }), 10);
}

TEST(AI_04, EditsAreSavedAndUndoneInOneStep) {
    DemoServer d;
    ASSERT_TRUE(d.ws);
    auto [added, addFailed] = d.call("add_connector", R"({"part_number":"DE-9S","refdes":"P9","pins":[{"cavity":"1","name":"PWR"}]})");
    ASSERT_FALSE(addFailed) << added;
    EXPECT_NE(added.find("Saved W1.lvdhw"), std::string::npos) << added;
    auto [wires, wiresFailed] = d.call("add_wires", R"({"wires":[{"from":"P9.1","to":"SP1","gauge_awg":22,"color":"RD","signal":"PWR"},
                                                                   {"from":"P9.2","to":"P2.4","name":"W20","length_mm":300}]})");
    ASSERT_FALSE(wiresFailed) << wires;
    core::Harness h = d.onDisk();
    ASSERT_EQ(h.wires.size(), 7u);
    EXPECT_EQ(h.wires[6].name, "W20");
    EXPECT_EQ(h.wires[5].gauge.value_or(0), 22);
    // One undo takes both wires back.
    auto [undone, undoFailed] = d.call("undo");
    EXPECT_FALSE(undoFailed) << undone;
    EXPECT_EQ(d.onDisk().wires.size(), 5u);
    // Changes, pins, a cable and a delete.
    EXPECT_FALSE(d.call("update_wires", R"({"wires":[{"wire":"W1","color":"OG","to":"P2.5"}]})").second);
    h = d.onDisk();
    EXPECT_EQ(h.wires[0].color, "OG");
    EXPECT_EQ(h.wires[0].to.cavity, "5");
    EXPECT_FALSE(d.call("set_pins", R"({"connector":"P1","pins":[{"cavity":"4","name":"SPARE","treatment":"plug"}]})").second);
    EXPECT_FALSE(d.call("add_wires", R"({"wires":[{"from":"P9.3","to":"P2.6"},{"from":"P9.4","to":"P2.7"}]})").second);
    auto [cable, cableFailed] = d.call("make_cable", R"({"wires":["W4","W5"],"shielded":true})");
    EXPECT_FALSE(cableFailed) << cable;
    h = d.onDisk();
    ASSERT_EQ(h.cables.size(), 2u);
    EXPECT_TRUE(h.cables[1].shield.present);
    EXPECT_EQ(h.cables[1].kind, core::CableKind::TwistedPair);
    EXPECT_FALSE(d.call("delete_objects", R"({"objects":["P9"]})").second);
    EXPECT_EQ(core::findById(d.onDisk().connectors, h.connectors.back().id), nullptr);
    EXPECT_FALSE(d.call("add_splice").second);
    EXPECT_FALSE(d.call("add_component", R"({"kind":"diode","value":"1N4148"})").second);
    EXPECT_FALSE(d.call("add_wires", R"({"wires":[{"from":"D1.K","to":"SP2"}]})").second);
}

TEST(AI_05, BadArgumentsFailAndChangeNothing) {
    DemoServer d;
    ASSERT_TRUE(d.ws);
    const core::Harness before = d.onDisk();
    // The second wire is bad: neither is added.
    auto [r1, f1] = d.call("add_wires", R"({"wires":[{"from":"P1.4","to":"P2.4"},{"from":"P1.99","to":"P2.5"}]})");
    EXPECT_TRUE(f1);
    EXPECT_NE(r1.find("no cavity"), std::string::npos) << r1;
    EXPECT_TRUE(d.call("add_wires", R"({"wires":[{"from":"P1.4","to":"P2.4","gauge_awg":99}]})").second);
    EXPECT_TRUE(d.call("add_wires", R"({"wires":"W1"})").second);
    EXPECT_TRUE(d.call("add_wires", R"({"wires":[{"from":"P1.4"}]})").second);
    EXPECT_TRUE(d.call("add_wires", R"({"wires":[{"from":"P1.4","to":"P2.4","name":"W1"}]})").second);  // name taken
    EXPECT_TRUE(d.call("add_wires", R"({"wires":[{"from":7,"to":"P2.4"}]})").second);
    EXPECT_TRUE(d.call("add_connector", R"({"part_number":"M22759/32-22-2"})").second);  // a wire, not a connector
    EXPECT_TRUE(d.call("add_connector", R"({"part_number":"DE-9S","refdes":"P1"})").second);
    EXPECT_TRUE(d.call("update_wires", R"({"wires":[{"wire":"W99","color":"RD"}]})").second);
    EXPECT_TRUE(d.call("set_pins", R"({"connector":"P1","pins":[{"cavity":"1","treatment":"glued"}]})").second);
    EXPECT_TRUE(d.call("make_cable", R"({"wires":["W1","W1"]})").second);
    EXPECT_TRUE(d.call("delete_objects", R"({"objects":["NOPE"]})").second);
    EXPECT_TRUE(d.call("get_harness", R"({"harness":"W7"})").second);
    EXPECT_EQ(d.onDisk(), before);
    EXPECT_TRUE(d.call("undo").second);  // nothing was done
}

TEST(AI_02, AFileChangedOnDiskIsReadAgain) {
    DemoServer d;
    ASSERT_TRUE(d.ws);
    ASSERT_FALSE(d.call("get_harness").second);
    // Someone else (the application) saves a change.
    core::HarnessDocument other(d.onDisk());
    core::Wire w;
    w.name = "W77";
    w.from = core::Endpoint::atCavity(other.harness().connectors[0].id, "7");
    w.to = core::Endpoint::open();
    core::ops::addWire(other, w);
    ASSERT_TRUE(core::saveHarnessFile(d.harness, other.harness()).has_value());
    auto [h, failed] = d.call("get_harness");
    EXPECT_FALSE(failed);
    EXPECT_NE(h.find("W77"), std::string::npos);
}

// AI-07: the drawing tools, with a renderer that records the requests (painting needs Qt: the real renderers are
// tested by the GUI tests and the CLI). Files go only into the project folder; the preview is an MCP image.
TEST(AI_07, DrawingToolsWriteIntoTheProjectAndReturnAnImage) {
    struct Fake final : mcp::DrawingRenderer {
        std::vector<Export> exports;
        core::Result<std::vector<std::string>> exportSheets(core::HarnessDocument&, const Export& e) override {
            exports.push_back(e);
            return std::vector<std::string>{e.out.generic_string()};
        }
        core::Result<Sheet> renderSheet(core::HarnessDocument&, int sheet, const std::string&, int) override {
            if (sheet > 2) return core::fail(core::ErrorCode::NotFound, "sheet 3 does not exist: the set has sheets 1 to 2");
            return Sheet{std::string("\x89PNG\r\n\x1a\n", 8), {"wiring diagram", "assembly drawing"}, {}};
        }
    } fake;
    DemoServer d;
    ASSERT_TRUE(d.ws);
    mcp::addDrawingTools(d.server, *d.ws, fake, [&] { return d.dir; });

    auto [ok, failed] = d.call("export_drawing", R"({"out":"output/W1.dxf","sheets":[1,3],"size":"A2"})");
    EXPECT_FALSE(failed) << ok;
    ASSERT_EQ(fake.exports.size(), 1u);
    EXPECT_EQ(fake.exports[0].format, "dxf");
    EXPECT_EQ(fake.exports[0].out, d.dir / "output" / "W1.dxf");
    EXPECT_EQ(fake.exports[0].sheets, (std::vector<int>{1, 3}));
    EXPECT_EQ(fake.exports[0].size, "A2");
    // AI-05, AI-10: outside the project, unknown formats and bad numbers fail with what to do, and write nothing.
    for (const char* bad : {R"({"out":"../W1.pdf"})", R"({"out":"C:/temp/W1.pdf"})", R"({"out":"/tmp/W1.pdf"})", R"({"out":"out/W1.docx"})",
                            R"({"out":"W1.pdf","sheets":[0]})", R"({"out":"W1.pdf","dpi":5000})", R"({"out":"W1.pdf","sheets":"1"})"}) {
        auto [text, f] = d.call("export_drawing", bad);
        EXPECT_TRUE(f) << bad << " -> " << text;
    }
    EXPECT_EQ(fake.exports.size(), 1u);
    EXPECT_NE(d.call("export_drawing", R"({"out":"../W1.pdf"})").first.find("inside the project folder"), std::string::npos);

    Json p = Json::object();
    p.set("name", "render_preview");
    p.set("arguments", parse(R"({"sheet":2})"));
    const Json r = request(d.server, 99, "tools/call", std::move(p));
    const Json* content = r.find("result") ? r.find("result")->find("content") : nullptr;
    ASSERT_TRUE(content);
    ASSERT_EQ(content->items().size(), 2u);
    EXPECT_NE(content->items()[0].str("text").find("Sheet 2 of 2"), std::string::npos) << content->items()[0].str("text");
    EXPECT_EQ(content->items()[1].str("type"), "image");
    EXPECT_EQ(content->items()[1].str("mimeType"), "image/png");
    EXPECT_EQ(content->items()[1].str("data"), "iVBORw0KGgo=");
    EXPECT_TRUE(d.call("render_preview", R"({"sheet":3})").second);
    EXPECT_TRUE(d.call("render_preview", R"({"dpi":1000})").second);
}

TEST(AI_07, Base64) {
    EXPECT_EQ(mcp::base64(""), "");
    EXPECT_EQ(mcp::base64("f"), "Zg==");
    EXPECT_EQ(mcp::base64("fo"), "Zm8=");
    EXPECT_EQ(mcp::base64("foo"), "Zm9v");
    EXPECT_EQ(mcp::base64("foobar"), "Zm9vYmFy");
    EXPECT_EQ(mcp::base64(std::string("\xff\xfe", 2)), "//4=");
}

// AI-08: a harness made from nothing through the tools only, as in the review of real use (ERA): created in the
// project, connectors and wires, topology with a branch, a spare wire with an open end routed along the branch,
// coverings, ties and labels, waivers in bulk, units and mates, a project part record, checkpoints and diff.
TEST(AI_08, AHarnessFromNothingThroughTheToolsOnly) {
    DemoServer d;
    ASSERT_TRUE(d.ws);
    auto ok = [&](const std::string& tool, const std::string& args) {
        auto [text, failed] = d.call(tool, args);
        EXPECT_FALSE(failed) << tool << " " << args << " -> " << text;
        return text;
    };
    auto fails = [&](const std::string& tool, const std::string& args) {
        auto [text, failed] = d.call(tool, args);
        EXPECT_TRUE(failed) << tool << " " << args << " -> " << text;
        return text;
    };
    EXPECT_NE(ok("create_harness", R"({"name":"CB01","part_number":"ERA-CB01","title":"Breakout cable"})").find("ERA-CB01"), std::string::npos);
    EXPECT_TRUE(fs::exists(d.dir / "harnesses" / "CB01.lvdhw"));
    EXPECT_NE(core::loadProjectFile(d.dir / "demo.lvdhp")->harnesses.back().find("CB01"), std::string::npos);
    fails("create_harness", R"({"name":"CB01"})");
    fails("create_harness", R"({"name":"../evil"})");
    const std::string H = R"("harness":"CB01")";
    ok("add_connector", "{" + H + R"(,"part_number":"DE-9S","refdes":"P1"})");
    ok("add_connector", "{" + H + R"(,"part_number":"DE-9P","refdes":"P2"})");
    ok("add_wires", "{" + H + R"(,"wires":[{"from":"P1.1","to":"P2.1","length_mode":"auto"},{"from":"P1.2","to":"P2.2","length_mode":"auto"},{"from":"P1.3","to":"","length_mode":"auto"}]})");
    fails("add_wires", "{" + H + R"(,"wires":[{"from":"P1.4","to":"P2.4","length_mode":"auto","length_mm":10}]})");
    // Topology: P1 - N - P2 and a branch N - N2 where the spare wire W3 ends.
    const std::string bp = ok("add_branch_point", "{" + H + "}");
    const std::string n1 = bp.substr(bp.find("point ") + 6, bp.find('.') - bp.find("point ") - 6);
    ok("add_segment", "{" + H + R"(,"from":"P1","to":")" + n1 + R"(","length_mm":1000,"name":"TRUNK"})");
    ok("add_segment", "{" + H + R"(,"from":")" + n1 + R"(","to":"P2","length_mm":120})");
    const std::string bp2 = ok("add_branch_point", "{" + H + "}");
    const std::string n2 = bp2.substr(bp2.find("point ") + 6, bp2.find('.') - bp2.find("point ") - 6);
    ok("add_segment", "{" + H + R"(,"from":")" + n1 + R"(","to":")" + n2 + R"(","length_mm":80,"name":"SPARE"})");
    fails("add_segment", "{" + H + R"(,"from":"P1","to":"P9","length_mm":10})");
    fails("route_wires", "{" + H + R"(,"wires":[{"wire":"W3","path":["NOPE"]}]})");
    EXPECT_NE(ok("route_wires", "{" + H + R"(,"wires":[{"wire":"W3","path":["TRUNK","SPARE"]}]})").find("1080"), std::string::npos);
    const std::string topo = ok("get_topology", "{" + H + "}");
    const Json tj = parse(topo);
    ASSERT_TRUE(tj.find("segments"));
    for (const Json& s : tj.find("segments")->items()) {
        const std::string wires = s.find("wires") ? s.find("wires")->dump() : "";
        if (s.str("name") == "SPARE") EXPECT_NE(wires.find("W3"), std::string::npos) << topo;
        if (s.str("name") == "TRUNK") {
            EXPECT_NE(wires.find("W3"), std::string::npos) << topo;
            EXPECT_GT(s.num("diameter_mm", 0), 0.0);
        }
        if (s.str("name") != "TRUNK" && s.str("name") != "SPARE") EXPECT_EQ(wires.find("W3"), std::string::npos) << topo;
    }
    ok("update_segments", "{" + H + R"(,"segments":[{"segment":"TRUNK","length_mm":1100}]})");
    { const std::string hj = ok("get_harness", "{" + H + "}"); EXPECT_NE(hj.find("1180"), std::string::npos) << hj; }  // W3 follows: 1100 + 80
    fails("update_segments", "{" + H + R"(,"segments":[{"segment":"TRUNK","length_mm":-5}]})");
    ok("add_covering", "{" + H + R"(,"segment":"TRUNK","start_mm":50,"end_mm":1050,"notes":"PET braid"})");
    fails("add_covering", "{" + H + R"(,"segment":"TRUNK","start_mm":50,"end_mm":5000})");
    ok("add_tie", "{" + H + R"(,"segment":"TRUNK","position_mm":500})");
    ok("add_label", "{" + H + R"(,"segment":"TRUNK","position_mm":100,"kind":"identification"})");
    const Json topo2 = parse(ok("get_topology", "{" + H + "}"));
    std::string coveringId;
    for (const Json& s : topo2.find("segments")->items())
        if (s.str("name") == "TRUNK") {
            ASSERT_TRUE(s.find("coverings") && s.find("ties") && s.find("labels")) << s.dump();
            coveringId = s.find("coverings")->items()[0].str("id");
        }
    ok("delete_objects", "{" + H + R"(,"objects":[")" + coveringId + R"("]})");
    EXPECT_TRUE(d.call("undo", "{" + H + "}").second == false);

    // Waivers in bulk: only the wires with a CHK-08 issue (W3), not every W*.
    EXPECT_NE(ok("run_checks", "{" + H + "}").find("W3"), std::string::npos);
    EXPECT_NE(ok("add_waivers", "{" + H + R"(,"check":"CHK-08","objects":["W*"],"reason":"spare, insulated and folded back"})").find("1 object"),
              std::string::npos);
    EXPECT_NE(ok("run_checks", "{" + H + "}").find("waived: wire W3 has an open end"), std::string::npos);
    EXPECT_NE(ok("add_waivers", "{" + H + R"(,"check":"CHK-08","reason":"again"})").find("1 object"), std::string::npos);  // without objects: the reported ones
    ok("remove_waivers", "{" + H + R"(,"check":"CHK-08"})");
    fails("remove_waivers", "{" + H + R"(,"check":"CHK-08"})");
    fails("add_waivers", "{" + H + R"(,"check":"CHK-11","reason":"x"})");

    // Properties, checkpoint and diff.
    ok("checkpoint", "{" + H + R"(,"name":"before"})");
    ok("set_harness_properties", "{" + H + R"(,"revision":"B","status":"draft"})");
    fails("set_harness_properties", "{" + H + R"(,"status":"done"})");
    ok("update_segments", "{" + H + R"(,"segments":[{"segment":"TRUNK","length_mm":1200}]})");
    const std::string df = ok("diff", "{" + H + R"(,"since":"before"})");
    EXPECT_NE(df.find("TRUNK"), std::string::npos) << df;
    EXPECT_NE(df.find("harness"), std::string::npos) << df;
    fails("diff", "{" + H + R"(,"since":"nope"})");
    EXPECT_NE(ok("diff", R"({"harness":"W1","file":"harnesses/W1.lvdhw"})").find("No differences"), std::string::npos);
    fails("diff", R"({"harness":"W1","file":"../W1.lvdhw"})");

    // Units and mates (PRJ-04, CHK-05).
    ok("set_unit", R"({"unit":"A9","name":"Breakout board","connectors":[{"refdes":"J1","part_number":"DE-9P","pins":[{"cavity":"1","signal":"PWR"}]}]})");
    fails("set_unit", R"({"unit":"A9","connectors":[{"refdes":"J1","pins":[{"cavity":"42","signal":"X"}]}]})");
    EXPECT_NE(ok("get_units", "{}").find("Breakout board"), std::string::npos);
    EXPECT_NE(core::loadProjectFile(d.dir / "demo.lvdhp")->units.back().refdes, "");
    ok("set_mate", "{" + H + R"(,"connector":"P1","unit":"A9","unit_connector":"J1"})");
    fails("set_mate", "{" + H + R"(,"connector":"P1","unit":"A9","unit_connector":"J7"})");
    ok("remove_unit", R"({"unit":"A9"})");
    EXPECT_NE(ok("run_checks", "{" + H + "}").find("PRJ-04"), std::string::npos);  // the mate points at a unit that is gone

    // A project part record, usable at once.
    ok("add_part_record", R"({"record":{"kind":"accessory","mpn":"ERA-SPACER-1","manufacturer":"LVD","description":"Spacer"}})");
    EXPECT_NE(ok("get_part", R"({"part_number":"ERA-SPACER-1"})").find("Spacer"), std::string::npos);
    fails("add_part_record", R"({"record":{"kind":"spaceship","mpn":"X"}})");

    // Explanations and the connection list.
    EXPECT_NE(ok("explain_check", R"({"check":"chk-06"})").find("Fixes:"), std::string::npos);
    EXPECT_NE(ok("explain_check", "{}").find("CHK-13"), std::string::npos);
    fails("explain_check", R"({"check":"CHK-99"})");
    EXPECT_NE(ok("get_table", "{" + H + R"(,"table":"connlist"})").find("P1"), std::string::npos);
}

// SCR-02, AI-08: the same tools from Lua; a tool error is a Lua error that pcall can catch.
TEST(AI_08, LuaRunsTheHarnessTools) {
    DemoServer d;
    ASSERT_TRUE(d.ws);
    script::EngineConfig cfg;
    cfg.apis = {&script::jsonApi(), &mcp::toolsLuaApi()};
    cfg.hostContext = &d.server;
    script::Engine engine(std::move(cfg));
    script::RunRequest req;
    req.source = R"(
        local n = #lvd.tools()
        lvd.tool("add_wires", {harness = "W1", wires = {{from = "P1.9", to = "", name = "WSPARE"}}})
        local ok, e = pcall(lvd.tool, "add_wires", {harness = "W1", wires = {{from = "P1.99", to = ""}}})
        local h = lvd.json_decode(lvd.tool("get_harness", {harness = "W1"}))
        local found = false
        for _, w in ipairs(h.wires) do if w.name == "WSPARE" then found = true end end
        return n, found, ok, string.find(e, "add_wires: ", 1, true) ~= nil, lvd.tool("explain_check", {check = "CHK-08"}):sub(1, 6)
    )";
    auto out = engine.run(req);
    ASSERT_TRUE(out) << out.error().format();
    ASSERT_EQ(out->results.size(), 5u);
    EXPECT_EQ(out->results[0], std::to_string(d.server.tools().size()));
    EXPECT_EQ(out->results[1], "true");
    EXPECT_EQ(out->results[2], "false");
    EXPECT_EQ(out->results[3], "true");
    EXPECT_EQ(out->results[4], "CHK-08");
    // Saved to the file at once, as through MCP.
    EXPECT_NE(core::readTextFile(d.harness)->find("WSPARE"), std::string::npos);

    script::Engine bare(script::EngineConfig{.apis = {&mcp::toolsLuaApi()}});
    script::RunRequest r2;
    r2.source = "return lvd.tool('list_harnesses')";
    auto out2 = bare.run(r2);
    ASSERT_FALSE(out2);
    EXPECT_NE(out2.error().message.find("--project"), std::string::npos);
}

// AI-08: the reference covers every tool, with its arguments.
TEST(AI_08, ToolReferenceListsEveryTool) {
    DemoServer d;
    const std::string ref = mcp::fullToolReference();
    for (const mcp::Tool& t : d.server.tools()) EXPECT_NE(ref.find("\n## " + t.name + "\n"), std::string::npos) << t.name;
    EXPECT_NE(ref.find("## render_preview"), std::string::npos);
    EXPECT_NE(ref.find("| `wires[].length_mode` | string |"), std::string::npos);
}

// AI-12: the session file is checked field by field and removed only by the instance that wrote it.
TEST(AI_12, SessionFile) {
    const fs::path dir = fs::temp_directory_path() / ("lvdh_session_" + core::newUuid());
    const fs::path file = dir / "sub" / "agent-session.json";
    ASSERT_TRUE(mcp::writeAgentSession(file, {"pipe-address", "tok-1", 42}));
    auto s = mcp::readAgentSession(file);
    ASSERT_TRUE(s) << s.error().message;
    EXPECT_EQ(s->address, "pipe-address");
    EXPECT_EQ(s->token, "tok-1");
    EXPECT_EQ(s->pid, 42);
    mcp::removeAgentSession(file, "another instance");
    EXPECT_TRUE(fs::exists(file));
    mcp::removeAgentSession(file, "tok-1");
    EXPECT_FALSE(fs::exists(file));
    for (const char* bad : {"", "{}", "[1]", R"({"format":"lvdharness.agent-session","version":2,"address":"a","token":"t"})",
                            R"({"format":"lvdharness.agent-session","version":1,"address":"","token":"t"})",
                            R"({"format":"lvdharness.agent-session","version":1,"address":"a","token":"t\nx"})"}) {
        ASSERT_TRUE(core::writeTextFileAtomic(file, bad));
        EXPECT_FALSE(mcp::readAgentSession(file)) << bad;
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
    EXPECT_FALSE(mcp::agentSessionFile().empty());
}

// AI-12: without the application, `mcp --connect auto` still starts, lists the tools and tells the agent how to
// connect instead of failing, so an agent started first works as soon as the application lets it.
TEST(AI_12, AutoRelayAnswersWhileTheApplicationIsAway) {
    const fs::path missing = fs::temp_directory_path() / ("lvdh_none_" + core::newUuid()) / "agent-session.json";
    std::istringstream in(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})"
                          "\n"
                          R"({"jsonrpc":"2.0","method":"notifications/initialized"})"
                          "\n"
                          R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})"
                          "\n"
                          R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"get_harness","arguments":{}}})"
                          "\n");
    std::ostringstream out;
    const std::shared_ptr<mcp::Server> offline = mcp::offlineServer();
    mcp::relayAuto(missing, [offline](std::string_view m) { return offline->handle(m); }, in, out);
    std::vector<std::string> lines;
    std::istringstream rs(out.str());
    for (std::string l; std::getline(rs, l);) lines.push_back(l);
    ASSERT_EQ(lines.size(), 3u) << out.str();
    EXPECT_NE(lines[0].find("\"serverInfo\""), std::string::npos);
    EXPECT_NE(lines[1].find("\"get_selection\""), std::string::npos);
    EXPECT_NE(lines[1].find("\"add_segment\""), std::string::npos);
    EXPECT_NE(lines[2].find("\"isError\":true"), std::string::npos);
    EXPECT_NE(lines[2].find("Let agents started outside lvdHarness connect"), std::string::npos);
    EXPECT_NE(lines[2].find("\"id\":3"), std::string::npos);
}
