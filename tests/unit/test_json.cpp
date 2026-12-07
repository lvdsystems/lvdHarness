// SPDX-License-Identifier: Apache-2.0
// Diff-friendly JSON writer (PRJ-03).
#include <gtest/gtest.h>

#include "core/json.h"

using lvd::core::Json;

TEST(PRJ_03, PrettyKeepsSmallObjectsOnOneLine) {
    Json root = Json::object();
    root.set("format", "x");
    Json list = Json::array();
    for (int i = 1; i <= 2; ++i) {
        Json o = Json::object();
        o.set("id", i);
        o.set("name", "W" + std::to_string(i));
        list.push(std::move(o));
    }
    root.set("wires", std::move(list));
    Json tags = Json::array();
    tags.push("a");
    tags.push("b");
    root.set("tags", std::move(tags));
    root.set("empty", Json::array());
    EXPECT_EQ(root.dumpPretty(),
              "{\n"
              "  \"format\": \"x\",\n"
              "  \"wires\": [\n"
              "    {\"id\": 1, \"name\": \"W1\"},\n"
              "    {\"id\": 2, \"name\": \"W2\"}\n"
              "  ],\n"
              "  \"tags\": [\"a\", \"b\"],\n"
              "  \"empty\": []\n"
              "}\n");
}

TEST(PRJ_03, PrettyExpandsLongObjects) {
    Json root = Json::object();
    Json big = Json::object();
    big.set("text", std::string(50, 'x'));
    big.set("more", std::string(50, 'y'));
    root.set("big", big);
    const std::string s = root.dumpPretty(60);
    EXPECT_NE(s.find("\"big\": {\n    \"text\""), std::string::npos) << s;
    auto back = Json::parse(s);
    ASSERT_TRUE(back);
    EXPECT_EQ(*back, root);
}

TEST(PRJ_03, NumbersAreLocaleInvariantAndShortest) {
    Json a = Json::array();
    a.push(450.0);
    a.push(150.5);
    a.push(0.1);
    a.push(-2.77);
    EXPECT_EQ(a.dump(), "[450,150.5,0.1,-2.77]");
}

TEST(PRJ_03, ParseRejectsHostileInput) {
    EXPECT_FALSE(Json::parse("{\"a\": }"));
    EXPECT_FALSE(Json::parse("[1, 2"));
    EXPECT_FALSE(Json::parse("\"\\ud800\""));
    EXPECT_FALSE(Json::parse(std::string(200, '[')));  // depth limit
    EXPECT_FALSE(Json::parse("{} trailing"));
}
