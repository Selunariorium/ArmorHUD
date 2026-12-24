#include "UiRenderPass.hpp"
#include "core/memory/Hooks.hpp"
#include <pl/Logger.hpp>
#include <bedrocktools/memory/Signatures.hpp>
#include <array>
#include <atomic>
#include <mutex>
#include <cstdint>
#include <string>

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

void drawText(void* context, void* font, const void* rect, std::string&& text,
              const void* color, float alpha, std::uint8_t alignment,
              const void* measure, const void* caret) {
    if (!drawing) {
        fontContext = context;
        currentFont = font;
    }
    if (drawTextOriginal) drawTextOriginal(context, font, rect, std::move(text), color, alpha, alignment, measure, caret);
}

void finish(void* context) {
    if (!drawing && context) {
        drawing = true;
        void* font = fontContext == context ? currentFont : nullptr;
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
