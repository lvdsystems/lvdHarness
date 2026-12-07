// SPDX-License-Identifier: Apache-2.0
// Lua <-> JSON conversion (SCR-02 groundwork).
#include <gtest/gtest.h>

#include "script/api_json.h"
#include "script/engine.h"

using namespace lvd::script;

namespace {

std::expected<RunOutput, ScriptError> run(const std::string& code) {
    EngineConfig cfg;
    cfg.apis = {&jsonApi()};
    Engine e(std::move(cfg));
    RunRequest r;
    r.source = code;
    return e.run(r);
}

std::string result(const std::string& code) {
    auto out = run(code);
    EXPECT_TRUE(out) << (out ? "" : out.error().format());
    return out && !out->results.empty() ? out->results[0] : std::string{};
}

}  // namespace

TEST(SCR_01, JsonEncodeIsDeterministic) {
    EXPECT_EQ(result(R"(return lvd.json_encode({ b = 1, a = { 1, 2.5, "x" }, c = {} }))"),
              R"({"a":[1,2.5,"x"],"b":1,"c":[]})");
}

TEST(SCR_01, JsonDecodeRoundTrip) {
    EXPECT_EQ(result(R"(local t = lvd.json_decode('{"n": 3, "l": [true, "s"]}')
                        return math.type(t.n), t.l[1], t.l[2])"),
              "integer");
    EXPECT_EQ(result(R"(return lvd.json_encode(lvd.json_decode('{"z":{"y":[1,{"x":null}]}}')))"),
              R"({"z":{"y":[1,[]]}})");
}

TEST(SCR_01, JsonEncodeRejectsUnsupportedValues) {
    for (const char* code : {"return lvd.json_encode({ function() end })", "return lvd.json_encode({ 1, x = 2 })",
                             "return lvd.json_encode({ [1] = 1, [3] = 3 })", "return lvd.json_encode(0/0)",
                             "local t = {} t.self = t return lvd.json_encode(t)"}) {
        auto out = run(code);
        EXPECT_FALSE(out) << code;
    }
    EXPECT_FALSE(run("return lvd.json_decode('{')"));
}
