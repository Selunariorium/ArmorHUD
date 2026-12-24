#pragma once

#include "Module.hpp"

#include <pl/ModMenu.hpp>
#include <string_view>
#include <vector>

// One-module stand-in for the BedrockTools registry.
class ModuleRegistry {
public:
    static ModuleRegistry& get() {
        static ModuleRegistry registry;
        return registry;
    }
    void add(Module* module) { m_modules.push_back(module); }
    std::vector<Module*>& modules() { return m_modules; }
    Module* find(std::string_view id) {
        for (auto* module : m_modules)
            if (module->moduleId == id) return module;
        return nullptr;
    }
    bool keybindBlocked() const { return false; }

private:
    std::vector<Module*> m_modules;
};
