// SPDX-License-Identifier: Apache-2.0
#include "infra/log.h"

#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include <map>
#include <mutex>

namespace lvd::infra {

namespace {

std::mutex g_mutex;
std::vector<spdlog::sink_ptr> g_sinks;
std::map<std::string, std::shared_ptr<spdlog::logger>, std::less<>> g_loggers;
spdlog::level::level_enum g_level = spdlog::level::info;

}  // namespace

void initLogging(const LogConfig& config) {
    std::lock_guard lock(g_mutex);
    g_loggers.clear();
    g_sinks.clear();
    g_level = config.level;
    if (config.toStdout) {
        g_sinks.push_back(std::make_shared<spdlog::sinks::stdout_color_sink_mt>());
    }
    if (!config.file.empty()) {
        // spdlog takes a narrow filename; pass UTF-8 (I18N-05).
        const auto u8 = config.file.u8string();
        g_sinks.push_back(std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
            std::string(u8.begin(), u8.end()), config.maxFileBytes, config.maxFiles));
    }
}

void addSink(spdlog::sink_ptr sink) {
    std::lock_guard lock(g_mutex);
    for (auto& [name, log] : g_loggers) {
        log->sinks().push_back(sink);
    }
    g_sinks.push_back(std::move(sink));
}

void shutdownLogging() {
    std::lock_guard lock(g_mutex);
    g_loggers.clear();
    g_sinks.clear();
    spdlog::shutdown();
}

std::shared_ptr<spdlog::logger> logger(std::string_view category) {
    std::lock_guard lock(g_mutex);
    if (auto it = g_loggers.find(category); it != g_loggers.end()) {
        return it->second;
    }
    auto log = std::make_shared<spdlog::logger>(std::string(category), g_sinks.begin(), g_sinks.end());
    log->set_level(g_level);
    log->set_pattern("%Y-%m-%dT%H:%M:%S.%e [%^%l%$] [%n] %v");
    g_loggers.emplace(std::string(category), log);
    return log;
}

void setLevel(std::string_view category, spdlog::level::level_enum level) {
    if (category.empty()) {
        std::lock_guard lock(g_mutex);
        g_level = level;
        for (auto& [name, log] : g_loggers) {
            log->set_level(level);
        }
        return;
    }
    logger(category)->set_level(level);
}

}  // namespace lvd::infra