#pragma once

#include "modules/ModuleRegistry.hpp"

#include <filesystem>
#include <fstream>
#include <mutex>

namespace bedrocktools::config {

class ConfigManager {
public:
    static ConfigManager& get() {
        static ConfigManager manager;
        return manager;
    }

    void setPath(std::filesystem::path path) { m_path = std::move(path); }

    void load() {
        std::lock_guard lock(m_mutex);
        std::ifstream file(m_path);
        if (!file) return;
        const auto json = nlohmann::json::parse(file, nullptr, false);
        if (!json.is_object()) return;
        try {
            for (auto* module : ModuleRegistry::get().modules())
                if (json.contains(module->name)) module->loadConfig(json[module->name]);
        } catch (const nlohmann::json::exception&) {
            // A wrong value type keeps the remaining defaults.
        }
    }

    // Writes to a temp file first so an interrupted save keeps the old config.
    void save() {
        std::lock_guard lock(m_mutex);
        nlohmann::json json = nlohmann::json::object();
        for (auto* module : ModuleRegistry::get().modules()) module->saveConfig(json[module->name]);
        std::error_code error;
        std::filesystem::create_directories(m_path.parent_path(), error);
        auto temporary = m_path;
        temporary += ".tmp";
        {
            std::ofstream file(temporary, std::ios::trunc);
            if (!(file << json.dump(2))) return;
        }
        std::filesystem::rename(temporary, m_path, error);
    }

private:
    std::mutex m_mutex;
    std::filesystem::path m_path;
};

}
