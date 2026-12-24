#include "config/ConfigManager.hpp"
#include "core/GameHooks.hpp"
#include "core/Runtime.hpp"
#include "core/UiRenderPass.hpp"
#include "core/memory/Hooks.hpp"
#include "launcher/ModuleMenu.hpp"
#include "modules/ModuleRegistry.hpp"
#include "modules/hud/armorhud.hpp"

#include <bedrocktools/memory/Signatures.hpp>
#include <pl/Logger.hpp>
#include <pl/Mod.hpp>

#include <cstring>
#include <mutex>

namespace {

constexpr const char* GameLibrary = "libminecraftpe.so";

void* (*dlopenOriginal)(const char*, int) = nullptr;

class ArmorHudMod {
public:
    static ArmorHudMod& instance() {
        static ArmorHudMod mod;
        return mod;
    }

    bool load(pl::mod::ModContext& context) {
        bedrocktools::core::Runtime::get().setModId(context.id());
        bedrocktools::config::ConfigManager::get().setPath(context.configDir() / "config.json");
        if (void* game = dlopen(GameLibrary, RTLD_NOW | RTLD_NOLOAD)) {
            dlclose(game);
            return true;
        }
        // Game not loaded yet: wait for it.
        if (auto libdl = bedrocktools::hooks::openLibrary("libdl.so")) {
            if (const auto symbol = bedrocktools::hooks::symbol(libdl, "dlopen")) {
                bedrocktools::hooks::install(reinterpret_cast<void*>(symbol), reinterpret_cast<void*>(dlopenDetour),
                                             reinterpret_cast<void**>(&dlopenOriginal));
            }
            bedrocktools::hooks::closeLibrary(libdl);
        }
        return true;
    }

    bool enable(pl::mod::ModContext&) {
        {
            std::lock_guard lock(m_mutex);
            m_wanted = true;
            // Re-enabling after disable(): restore the saved on/off state.
            if (m_installed) bedrocktools::config::ConfigManager::get().load();
        }
        if (void* game = dlopen(GameLibrary, RTLD_NOW | RTLD_NOLOAD)) {
            install();
            dlclose(game);
        }
        return true;
    }

    bool disable(pl::mod::ModContext&) {
        std::lock_guard lock(m_mutex);
        m_wanted = false;
        if (m_installed) {
            bedrocktools::config::ConfigManager::get().save();
            m_hud.setMasterEnabled(false);
        }
        return true;
    }

    bool unload(pl::mod::ModContext&) { return true; }

private:
    static void* dlopenDetour(const char* filename, int flags) {
        void* handle = dlopenOriginal ? dlopenOriginal(filename, flags) : nullptr;
        if (handle && filename && !(flags & RTLD_NOLOAD) && std::strstr(filename, GameLibrary)) {
            instance().install();
        }
        return handle;
    }

    static void onFrame() {
        auto& hud = instance().m_hud;
        if (hud.enabled) hud.onFrame();
        bedrocktools::core::uirender::endFrame();
    }

    void install() {
        std::lock_guard lock(m_mutex);
        if (!m_wanted || m_installed) return;
        auto& log = pl::log::Logger::getOrCreate("ArmorHUD");
        if (!bedrocktools::memory::resolveAll(GameLibrary)) {
            log.error("No signatures matched; unsupported game build");
            return;
        }
        if (!bedrocktools::core::gamehooks::install(onFrame)) {
            log.error("Client or frame hook failed; HUD not started");
            return;
        }
        m_hud.moduleId = "armorhud.ArmorHUD";
        ModuleRegistry::get().add(&m_hud);
        m_hud.onInit();
        bedrocktools::config::ConfigManager::get().load();
        registerModulesWithLauncher();
        m_installed = true;
        log.info("ArmorHUD ready");
    }

    std::recursive_mutex m_mutex;
    bool m_wanted = false;
    bool m_installed = false;
    ArmorHudModule m_hud;
};

}

PL_REGISTER_MOD(ArmorHudMod, ArmorHudMod::instance())
