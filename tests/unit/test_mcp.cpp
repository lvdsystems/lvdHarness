// SPDX-License-Identifier: Apache-2.0
// MCP server and harness tools for AI agents (SPEC AI-02..05).
#include <gtest/gtest.h>

#include <filesystem>
#include <string>

#include "core/harness_io.h"
#include "core/json.h"
#include "core/ops.h"
#include "core/uuid.h"
#include "mcp/drawing_tools.h"
#include "mcp/harness_tools.h"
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
