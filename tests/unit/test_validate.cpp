// SPDX-License-Identifier: Apache-2.0
// Structural validation (PRJ-02, NET-05..19 integrity).
#include <gtest/gtest.h>

#include <filesystem>

#include "core/harness_io.h"
#include "core/validate.h"

namespace fs = std::filesystem;
using namespace lvd::core;

namespace {

Harness demo() {
    auto h = loadHarnessFile(fs::path(LVD_TEST_DATA_DIR) / "demo" / "harnesses" / "W1.lvdhw");
    EXPECT_TRUE(h);
    return h ? *h : Harness{};
}

bool mentions(const std::vector<Issue>& issues, std::string_view text) {
    for (const Issue& i : issues)
        if (i.severity == Severity::Error && i.message.find(text) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST(PRJ_02, DemoHarnessIsValid) {
    for (const Issue& i : validate(demo())) EXPECT_NE(i.severity, Severity::Error) << i.message;
}

TEST(PRJ_02, DemoProjectIsValid) {
    auto p = loadProjectFile(fs::path(LVD_TEST_DATA_DIR) / "demo" / "demo.lvdhp");
    ASSERT_TRUE(p);
    EXPECT_TRUE(validate(*p).empty());
}

TEST(PRJ_02, DuplicateIdsAreErrors) {
    Harness h = demo();
    h.splices[0].id = h.connectors[0].id;
    EXPECT_TRUE(mentions(validate(h), "reuses id"));
}

TEST(NET_05, DanglingReferencesAreErrors) {
    Harness h = demo();
    h.wires[0].to = Endpoint::atCavity("missing", "1");
    h.segments[0].b = "missing";
    h.coverings[0].segment = "missing";
    const auto issues = validate(h);
    EXPECT_TRUE(mentions(issues, "missing connector"));
    EXPECT_TRUE(mentions(issues, "missing node"));
    EXPECT_TRUE(mentions(issues, "covering refers to a missing segment"));
}

TEST(NET_06, CableMembershipMustAgree) {
    Harness h = demo();
    h.wires[3].cable.clear();  // C1.1 no longer names its cable
    EXPECT_TRUE(mentions(validate(h), "does not name the cable"));
    h = demo();
    h.cables[0].cores.pop_back();  // C1 no longer lists C1.2
    EXPECT_TRUE(mentions(validate(h), "does not list it as a core"));
}

TEST(NET_05, DuplicateNamesAreErrors) {
    Harness h = demo();
    h.wires[1].name = "W1";
    EXPECT_TRUE(mentions(validate(h), "duplicate wire name W1"));
    h = demo();
    h.connectors[1].refdes = "P1";
    EXPECT_TRUE(mentions(validate(h), "duplicate connector name P1"));
}

TEST(NET_19, CoveringExtentIsChecked) {
    Harness h = demo();
    h.coverings[0].start = 200;
    h.coverings[0].end = 100;
    EXPECT_TRUE(mentions(validate(h), "invalid extent"));
}
