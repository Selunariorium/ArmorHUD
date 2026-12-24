#include "UiRenderPass.hpp"
#include "ScreenName.hpp"
#include "core/memory/Hooks.hpp"
#include <pl/Logger.hpp>
#include <bedrocktools/memory/Signatures.hpp>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <cstdint>
#include <string>
#include <unordered_set>

namespace bedrocktools::core::uirender {
namespace {

using DrawTextFn = void (*)(void*, void*, const void*, std::string&&, const void*, float, std::uint8_t, const void*, const void*);
using FinishFn = void (*)(void*);
DrawTextFn drawTextOriginal = nullptr;
FinishFn finishOriginal = nullptr;
bedrocktools::hooks::Handle textHook = nullptr;
bedrocktools::hooks::Handle finishHook = nullptr;
std::array<Callback, 8> callbacks{};
std::atomic_size_t callbackCount{0};
std::mutex registrationMutex;
thread_local void* fontContext = nullptr;
thread_local void* currentFont = nullptr;
thread_local bool drawing = false;

using ScreenRenderFn = void (*)(void*, void*);
ScreenRenderFn screenRenderOriginal = nullptr;
bedrocktools::hooks::Handle screenHook = nullptr;
std::atomic<void*> lastFont{nullptr};
// Time based: a missed frame tick can never leave the HUD hidden for good.
std::atomic<std::int64_t> menuSeenAt{0};
constexpr std::int64_t MenuHoldMs = 250;

// One HUD draw per hud_screen render: translucent textures darken when composited twice.
// Until hud_screen has been seen, every finish draws, so a name mismatch cannot hide the HUD.
std::atomic_bool hudScreenSeen{false};
thread_local bool hudPending = false;
std::atomic_uint32_t hudRenders{0};
std::atomic_uint32_t finishCalls{0};
std::atomic_uint32_t hudDraws{0};
constexpr std::uint32_t ReportAfterRenders = 600;

std::int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Only known menus hide the HUD. An unknown overlay must not hide it during play.
bool isMenuScreen(const std::string& name) {
    if (name == "hud_screen" || name == "in_game_play_screen" ||
        name == "toast_screen" || name == "debug_screen") return false;
    static constexpr const char* menus[] = {
        "pause", "start", "play", "settings", "chat", "progress", "death", "bed",
        "inventory", "chest", "shulker", "barrel", "furnace", "smoker", "crafting",
        "crafter", "anvil", "enchant", "brewing", "beacon", "grindstone", "smithing",
        "stonecutter", "loom", "cartography", "hopper", "dispenser", "dropper",
        "horse", "trade", "command_block", "structure", "jigsaw", "sign", "book",
        "npc", "form", "store", "skin", "achievement", "profile"
    };
    for (const char* menu : menus) {
        if (name.find(menu) != std::string::npos) return true;
    }
    return false;
}

void screenRender(void* view, void* context) {
    static thread_local ScreenNameReader reader;
    static thread_local std::unordered_set<std::string> seen;
    const std::string name = reader.read(view);
    if (!name.empty()) {
        const bool menu = isMenuScreen(name);
        if (name == "hud_screen") {
            hudScreenSeen.store(true, std::memory_order_relaxed);
            hudPending = true;
            if (hudRenders.fetch_add(1, std::memory_order_relaxed) + 1 == ReportAfterRenders) {
                pl::log::Logger::getOrCreate("ArmorHUD").info(
                    "Draw diagnostic: hud renders={}, finish calls={}, HUD draws={}", ReportAfterRenders,
                    finishCalls.load(std::memory_order_relaxed), hudDraws.load(std::memory_order_relaxed));
            }
        }
        if (menu) menuSeenAt.store(nowMs(), std::memory_order_relaxed);
        if (seen.insert(name).second) {
            pl::log::Logger::getOrCreate("ArmorHUD").info("Screen seen: {} (hides HUD: {})", name, menu);
        }
    }
    if (screenRenderOriginal) screenRenderOriginal(view, context);
}

bool hudBlocked() {
    const auto seenAt = menuSeenAt.load(std::memory_order_relaxed);
    return seenAt != 0 && nowMs() - seenAt < MenuHoldMs;
}

void drawText(void* context, void* font, const void* rect, std::string&& text,
              const void* color, float alpha, std::uint8_t alignment,
              const void* measure, const void* caret) {
    if (!drawing) {
        fontContext = context;
        currentFont = font;
        if (font) lastFont.store(font, std::memory_order_relaxed);
    }
    if (drawTextOriginal) drawTextOriginal(context, font, rect, std::move(text), color, alpha, alignment, measure, caret);
}

void finish(void* context) {
    const bool eligible = !drawing && context && !hudBlocked();
    if (eligible) finishCalls.fetch_add(1, std::memory_order_relaxed);
    if (eligible && (hudPending || !hudScreenSeen.load(std::memory_order_relaxed))) {
        hudPending = false;
        hudDraws.fetch_add(1, std::memory_order_relaxed);
        drawing = true;
        void* font = fontContext == context && currentFont ? currentFont : lastFont.load(std::memory_order_relaxed);
        const auto count = callbackCount.load(std::memory_order_acquire);
        for (std::size_t index = 0; index < count; ++index) callbacks[index](context, font);
        drawing = false;
    }
    if (fontContext == context) {
        fontContext = nullptr;
        currentFont = nullptr;
    }
    if (finishOriginal) finishOriginal(context);
}

bool install() {
    auto& log = pl::log::Logger::getOrCreate("ArmorHUD");
    if (finishHook) {
        log.info("Render-hook diagnostic: finish hook was already installed");
        return true;
    }

    const auto target = bedrocktools::memory::resolve(
        bedrocktools::memory::SignatureId::MinecraftUIRenderContextFinish);
    if (!target) {
        log.error("Render-hook diagnostic: MinecraftUIRenderContextFinish signature NOT FOUND");
        return false;
    }
    log.info("Render-hook diagnostic: MinecraftUIRenderContextFinish signature found");

    finishHook = bedrocktools::hooks::install(reinterpret_cast<void*>(target),
        reinterpret_cast<void*>(finish), reinterpret_cast<void**>(&finishOriginal));
    if (!finishHook) {
        log.error("Render-hook diagnostic: finish hook installation FAILED (signature was found)");
        return false;
    }
    log.info("Render-hook diagnostic: finish hook installation succeeded");

    const auto screen = bedrocktools::memory::resolve(
        bedrocktools::memory::SignatureId::ScreenViewRender);
    if (screen) {
        screenHook = bedrocktools::hooks::install(reinterpret_cast<void*>(screen),
            reinterpret_cast<void*>(screenRender), reinterpret_cast<void**>(&screenRenderOriginal));
    }
    if (!screenHook) log.error("ScreenView::render hook unavailable; HUD will not hide in menus");

    const auto text = bedrocktools::memory::resolve(
        bedrocktools::memory::SignatureId::MinecraftUIRenderContextDrawText);
    if (!text) {
        log.info("Render-hook diagnostic: DrawText signature not found; continuing without font capture");
    } else {
        textHook = bedrocktools::hooks::install(reinterpret_cast<void*>(text),
            reinterpret_cast<void*>(drawText), reinterpret_cast<void**>(&drawTextOriginal));
        if (textHook) {
            log.info("Render-hook diagnostic: DrawText hook installation succeeded");
        } else {
            log.error("Render-hook diagnostic: DrawText hook installation failed; finish hook remains active");
        }
    }
    return true;
}

}

bool subscribe(Callback callback) {
    auto& log = pl::log::Logger::getOrCreate("ArmorHUD");
    if (!callback) {
        log.error("Render-hook diagnostic: subscribe received a null callback");
        return false;
    }
    std::lock_guard lock(registrationMutex);
    const auto count = callbackCount.load(std::memory_order_relaxed);
    for (std::size_t index = 0; index < count; ++index) {
        if (callbacks[index] == callback) {
            log.info("Render-hook diagnostic: callback was already subscribed");
            return true;
        }
    }
    if (count == callbacks.size()) {
        log.error("Render-hook diagnostic: callback capacity is full");
        return false;
    }
    if (!install()) {
        log.error("Render-hook diagnostic: subscribe failed because render-hook installation failed");
        return false;
    }
    callbacks[count] = callback;
    callbackCount.store(count + 1, std::memory_order_release);
    log.info("Render-hook diagnostic: callback subscription succeeded");
    return true;
}

}
