// SPDX-License-Identifier: Apache-2.0
#pragma once
// Logging (INF-02). One category per module: "io.native", "geom", "ai", ...
// Never log document content at INFO or above, and never log secrets.

#include <spdlog/spdlog.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace lvd::infra {

struct LogConfig {
    std::filesystem::path file;      // empty => no file sink
    bool toStdout = true;
    std::size_t maxFileBytes = 5 * 1024 * 1024;
    std::size_t maxFiles = 3;
    spdlog::level::level_enum level = spdlog::level::info;
};

// Installs the default sinks. Safe to call again (replaces sinks).
void initLogging(const LogConfig& config);
void shutdownLogging();

// Adds a sink to every existing and future logger. Call during startup, before worker threads
// log (spdlog loggers do not synchronise changes to their sink list). initLogging() resets it.
void addSink(spdlog::sink_ptr sink);

// Returns the logger for a module category, creating it on first use.
std::shared_ptr<spdlog::logger> logger(std::string_view category);

// Sets the level for one category, or all if category is empty.
void setLevel(std::string_view category, spdlog::level::level_enum level);

}  // namespace lvd::infra

#define LVD_LOG_TRACE(cat, ...) ::lvd::infra::logger(cat)->trace(__VA_ARGS__)
#define LVD_LOG_DEBUG(cat, ...) ::lvd::infra::logger(cat)->debug(__VA_ARGS__)
#define LVD_LOG_INFO(cat, ...) ::lvd::infra::logger(cat)->info(__VA_ARGS__)
#define LVD_LOG_WARN(cat, ...) ::lvd::infra::logger(cat)->warn(__VA_ARGS__)
#define LVD_LOG_ERROR(cat, ...) ::lvd::infra::logger(cat)->error(__VA_ARGS__)