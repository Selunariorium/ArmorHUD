#include <bedrocktools/sdk/render/HashedString.hpp>
#include "armorhud.hpp"
#include "core/ItemAccess.hpp"

#include "core/GameHooks.hpp"
#include "core/UiRenderPass.hpp"
#include "modules/ModuleRegistry.hpp"

#include <bedrocktools/sdk/world/ActorEquipment.hpp>
#include <bedrocktools/memory/Signatures.hpp>
#include <bedrocktools/sdk/Offsets.hpp>
#include <bedrocktools/sdk/input/EntityStorage.hpp>
#include <pl/ModMenuConfig.hpp>
#include <pl/Logger.hpp>

#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cmath>
#include <optional>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::size_t SlotCount = 6;
constexpr std::size_t FillingContainerItemsOffset = bedrocktools::sdk::offsets::Inventory::FillingContainerItems;
constexpr std::size_t ItemStackSize = bedrocktools::sdk::offsets::Inventory::ItemStackSize;
constexpr std::size_t MaxContainerSlots = 64;
constexpr float VanillaItemSize = 16.0f;
constexpr float HotbarCellWidth = 20.0f;
constexpr float HotbarCellHeight = 22.0f;
constexpr float HotbarItemInsetX = 2.0f;
constexpr float HotbarItemInsetY = 3.0f;
constexpr const char* HotbarTexturePath = "textures/ui/hotbar_1";

struct RectangleArea {
    float x0;
    float x1;
    float y0;
    float y1;
};

struct UiVec2 {
    float x;
    float y;
};

struct Color {
    float r;
    float g;
    float b;
    float a;
};

struct ClientTexture {
    std::byte storage[24]{};
};

struct BedrockTextureData {
    ClientTexture clientTexture;
};

enum class ResourceFileSystem : int {
    UserPackage = 0
};

class ResourceLocation {
public:
    ResourceFileSystem fileSystem;
    std::string path;
    std::uint64_t pathHash;
    std::uint64_t fullHash;

    explicit ResourceLocation(std::string_view value)
        : fileSystem(ResourceFileSystem::UserPackage),
          path(value),
          pathHash(computeHash(path)),
          fullHash(pathHash ^ static_cast<std::uint64_t>(fileSystem)) {}

private:
    static std::uint64_t computeHash(std::string_view value) {
        constexpr std::uint64_t offset = 1469598103934665603ULL;
        constexpr std::uint64_t prime = 1099511628211ULL;
        std::uint64_t hash = offset;
        for (unsigned char ch : value) hash = static_cast<std::uint64_t>(ch) ^ (prime * hash);
        return hash;
    }
};

class TexturePtr {
public:
    std::shared_ptr<const BedrockTextureData> clientTexture;
    std::shared_ptr<ResourceLocation> resourceLocation;

    const ClientTexture& getClientTexture() const {
        static const ClientTexture empty{};
        return clientTexture ? clientTexture->clientTexture : empty;
    }
};

using bedrocktools::sdk::HashedString;

using BaseActorRenderContextCtorFn = void (*)(void*, void*, void*, void*);
struct NbtTreeKey {
    const char* data;
    std::size_t len;
};

using NbtTreeFindFn = void* (*)(void*, const NbtTreeKey*);
using ItemStackBaseGetRawNameIdFn = std::string (*)(void*);
using ItemRendererRenderGuiItemNewFn = void (*)(
    void*, void*, void*, unsigned int, bool, unsigned int,
    float, float, float, float, float);

BaseActorRenderContextCtorFn baseActorRenderContextCtor = nullptr;
NbtTreeFindFn nbtTreeFind = nullptr;
ItemStackBaseGetRawNameIdFn itemStackBaseGetRawNameId = nullptr;
ItemRendererRenderGuiItemNewFn itemRendererRenderGuiItemNew = nullptr;
ArmorHudModule* moduleInstance = nullptr;
std::atomic_bool renderPassMatchedLogged{false};
std::atomic_bool renderPassMismatchLogged{false};
std::atomic_bool renderSkipLogged{false};
std::atomic_bool noPlayerLogged{false};
std::atomic_bool notDrawableLogged{false};

constexpr std::array<const char*, SlotCount> HudElementIds{
    "armorhud.helmet",
    "armorhud.chestplate",
    "armorhud.leggings",
    "armorhud.boots",
    "armorhud.offhand",
    "armorhud.mainhand"
};

constexpr std::array<const char*, SlotCount> HudElementNames{
    "Helmet", "Chestplate", "Leggings", "Boots", "Offhand", "Main Hand"
};

constexpr std::array<const char*, SlotCount> HudXKeys{
    "hudHelmetPosX", "hudChestplatePosX", "hudLeggingsPosX", "hudBootsPosX", "hudOffhandPosX", "hudMainhandPosX"
};

constexpr std::array<const char*, SlotCount> HudYKeys{
    "hudHelmetPosY", "hudChestplatePosY", "hudLeggingsPosY", "hudBootsPosY", "hudOffhandPosY", "hudMainhandPosY"
};

void* getLocalPlayer(void* client) {
    const auto address = bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::ClientInstanceGetLocalPlayer);
    if (!client || !address) return nullptr;
    return reinterpret_cast<void* (*)(void*)>(address)(client);
}

void* getCarriedItem(void* player) {
    const auto address = bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::PlayerGetCarriedItem);
    if (!player || !address) return nullptr;
    return reinterpret_cast<void* (*)(void*)>(address)(player);
}

void* getMinecraftGame(void* client) {
    const auto address = bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::ClientInstanceGetMinecraftGame);
    return client && address ? reinterpret_cast<void* (*)(void*)>(address)(client) : nullptr;
}

void* getStackItem(void* stack) {
    if (!stack) return nullptr;
    void* counter = *reinterpret_cast<void**>(reinterpret_cast<std::byte*>(stack) + bedrocktools::sdk::offsets::ShulkerPreview::ItemStackBaseItem);
    if (!counter) return nullptr;
    return *reinterpret_cast<void**>(reinterpret_cast<std::byte*>(counter) + bedrocktools::sdk::offsets::ShulkerPreview::SharedCounterPointer);
}



RectangleArea getFullClippingRectangle(void* context) {
    RectangleArea result{};
    const auto address = bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::MinecraftUIRenderContextGetFullClippingRectangle);
    if (!context || !address) return result;
    using Fn = RectangleArea (*)(void*);
    return reinterpret_cast<Fn>(address)(context);
}

TexturePtr getTexture(void* context, const ResourceLocation& location) {
    const auto address = bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::MinecraftUIRenderContextGetTexture);
    if (!context || !address) return {};
    using Fn = TexturePtr (*)(void*, const ResourceLocation&, bool);
    return reinterpret_cast<Fn>(address)(context, location, false);
}

void drawImage(void* context, const ClientTexture& texture, const UiVec2& position, const UiVec2& size) {
    const auto address = bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::MinecraftUIRenderContextDrawImage);
    if (!context || !address) return;
    using Fn = void (*)(void*, const ClientTexture&, const UiVec2&, const UiVec2&, const UiVec2&, const UiVec2&, bool);
    static constexpr UiVec2 uv{0.0f, 0.0f};
    static constexpr UiVec2 uvSize{1.0f, 1.0f};
    reinterpret_cast<Fn>(address)(
        context, texture, position, size, uv, uvSize, false);
}

void flushImages(void* context, float alpha = 1.0f) {
    const auto address = bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::MinecraftUIRenderContextFlushImages);
    if (!context || !address) return;
    using Fn = void (*)(void*, const Color&, float, const HashedString&);
    static const HashedString material("ui_flush");
    static constexpr Color color{1.0f, 1.0f, 1.0f, 1.0f};
    reinterpret_cast<Fn>(address)(context, color, alpha, material);
}

void setHudOpacity(void* context, float opacity) {
    if (!context) return;
    void* screenContext = *reinterpret_cast<void**>(reinterpret_cast<std::byte*>(context) + bedrocktools::sdk::offsets::ShulkerPreview::MinecraftUIRenderContextScreenContext);
    if (!screenContext) return;
    auto* constantBuffers = *reinterpret_cast<std::byte**>(reinterpret_cast<std::byte*>(screenContext) + bedrocktools::sdk::offsets::ScreenContext::mActorShaderConstants);
    if (!constantBuffers) return;
    auto* shaderConstantBuffer = *reinterpret_cast<std::byte**>(constantBuffers + bedrocktools::sdk::offsets::ActorShaderConstants::mHudOpacity);
    if (!shaderConstantBuffer) return;
    auto* opacityPtr = *reinterpret_cast<float**>(shaderConstantBuffer + bedrocktools::sdk::offsets::ShaderConstant::mData);
    if (!opacityPtr) return;
    if (*opacityPtr != opacity) {
        *opacityPtr = opacity;
        *reinterpret_cast<std::uint8_t*>(shaderConstantBuffer + bedrocktools::sdk::offsets::ShaderConstant::mDirty) = 1;
    }
}

bool needsTextureOpacityPass(void* stack) {
    if (!stack || !itemStackBaseGetRawNameId) return false;
    const std::string name = itemStackBaseGetRawNameId(stack);
    return name == "leather_helmet" ||
           name == "leather_chestplate" ||
           name == "leather_leggings" ||
           name == "leather_boots" ||
           name == "firework_star" ||
           name == "leather_horse_armor";
}

bool validRectangle(const RectangleArea& area) {
    return std::isfinite(area.x0) && std::isfinite(area.x1) && std::isfinite(area.y0) && std::isfinite(area.y1) &&
           area.x1 > area.x0 && area.y1 > area.y0;
}

void destroyBaseActorRenderContext(void* context) {
    const auto address = bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::BaseActorRenderContextDtor);
    if (context && address) reinterpret_cast<void (*)(void*)>(address)(context);
}

void* containerStack(void* container, std::size_t slot) {
    if (!container) return nullptr;
    auto* bytes = reinterpret_cast<std::byte*>(container);
    const auto begin = *reinterpret_cast<std::uintptr_t*>(bytes + FillingContainerItemsOffset);
    const auto end = *reinterpret_cast<std::uintptr_t*>(bytes + FillingContainerItemsOffset + sizeof(void*));
    if (!begin || end < begin || begin % alignof(void*) != 0) return nullptr;
    const auto span = end - begin;
    if (span % ItemStackSize != 0) return nullptr;
    const auto count = span / ItemStackSize;
    if (slot >= count || count > MaxContainerSlots) return nullptr;
    return reinterpret_cast<void*>(begin + slot * ItemStackSize);
}

int getStackDamage(void* stack) {
    if (!stack || !nbtTreeFind) return 0;

    auto* stackBytes = reinterpret_cast<std::byte*>(stack);
    void* compound = *reinterpret_cast<void**>(
        stackBytes + bedrocktools::sdk::offsets::ShulkerPreview::ItemStackBaseUserData);
    if (!compound) return 0;

    NbtTreeKey key{"Damage", 6};
    auto* compoundBytes = reinterpret_cast<std::byte*>(compound);
    void* treeRoot = compoundBytes + bedrocktools::sdk::offsets::ShulkerPreview::CompoundTagTreeRoot;
    void* treeEnd = compoundBytes + bedrocktools::sdk::offsets::ShulkerPreview::CompoundTagTreeEnd;
    void* node = nbtTreeFind(treeRoot, &key);
    if (!node || node == treeEnd) return 0;

    auto* nodeBytes = reinterpret_cast<std::byte*>(node);
    const auto type = *reinterpret_cast<const std::uint32_t*>(
        nodeBytes + bedrocktools::sdk::offsets::ShulkerPreview::NbtNodeType);
    if (type != 3) return 0;

    const auto damage = *reinterpret_cast<const std::int32_t*>(
        nodeBytes + bedrocktools::sdk::offsets::ShulkerPreview::NbtNodeNumericValue);
    return std::max(0, static_cast<int>(damage));
}

std::array<void*, SlotCount> getHudStacks(void* player) {
    std::array<void*, SlotCount> stacks{};
    stacks[5] = getCarriedItem(player);
    auto* context = static_cast<std::byte*>(player) + bedrocktools::sdk::offsets::Actor::mEntityContext;
    const auto* equipment = bedrocktools::sdk::EntityStorageView(context).component<ActorEquipmentComponent>(
        bedrocktools::sdk::offsets::ActorEquipment::ComponentId);
    if (!equipment) return stacks;
    for (std::size_t slot = 0; slot < 4; ++slot) {
        stacks[slot] = containerStack(equipment->armorContainer, slot);
    }
    using GetOffhandFn = void* (*)(void*);
    const auto getOffhand = reinterpret_cast<GetOffhandFn>(
        bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::ActorGetOffhandSlot));
    if (getOffhand && equipment->hand) stacks[4] = getOffhand(player);
    return stacks;
}

enum Layout { LayoutFree, LayoutHotbar, LayoutHotbarSides, LayoutSides };
enum DurabilityStyle { StyleBar, StyleNumber, StylePercent, StyleDetailed };
enum TextSide { TextLeft, TextRight, TextBelow };

struct Placed {
    std::size_t slot;
    float x;          // UI units, icon top-left
    float y;
    float icon;
    bool background;
    TextSide side;
    bool capLeft = false;   // 1-unit frame edge at either end of a background group
    bool capRight = false;
};

constexpr std::size_t Offhand = 4;
constexpr std::size_t Mainhand = 5;
constexpr float LowDurabilityRatio = 0.2f;

void fillRectangle(void* context, float x, float y, float width, float height, const Color& color) {
    const auto address = bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::MinecraftUIRenderContextFillRectangle);
    if (!context || !address || width <= 0.0f || height <= 0.0f) return;
    using Fn = void (*)(void*, const RectangleArea&, const Color&, float);
    reinterpret_cast<Fn>(address)(context, RectangleArea{x, x + width, y, y + height}, color, color.a);
}

struct TextMeasureData {
    float fontSize;
    float linePadding;
    bool renderShadow;
    bool showColorSymbol;
    bool hideHyphen;
};

struct CaretMeasureData {
    int position;
    bool shouldRender;
};

// Draws with the game's own font. y is the text baseline; all values are UI units.
// align: 0 = starts at x, -1 = ends at x, -2 = centred on x.
void drawGameText(void* context, void* font, float x, float y, float align, float size,
                  std::uint32_t argb, const std::string& text) {
    using bedrocktools::memory::SignatureId;
    const auto draw = bedrocktools::memory::resolve(SignatureId::MinecraftUIRenderContextDrawText);
    const auto measureLine = bedrocktools::memory::resolve(SignatureId::MinecraftUIRenderContextGetLineLength);
    if (!context || !font || !draw || !measureLine) return;

    const float scale = size / 8.0f;
    using LengthFn = float (*)(void*, void*, const std::string&, float, bool);
    const float width = reinterpret_cast<LengthFn>(measureLine)(context, font, text, scale, false);
    if (align <= -1.5f) x -= width * 0.5f;
    else if (align <= -0.5f) x -= width;

    const float top = y - 7.0f * scale;
    const RectangleArea rect{x, x + width + 2.0f, top, top + 10.0f * scale};
    const auto channel = [argb](int shift) { return static_cast<float>((argb >> shift) & 0xFFu) / 255.0f; };
    const Color color{channel(16), channel(8), channel(0), channel(24)};
    const TextMeasureData measure{scale, 0.0f, true, false, false};
    const CaretMeasureData caret{0, false};
    using DrawFn = void (*)(void*, void*, const RectangleArea&, const std::string&, const Color&,
                            std::uint8_t, float, const TextMeasureData&, const CaretMeasureData&);
    reinterpret_cast<DrawFn>(draw)(context, font, rect, text, color, 0, color.a, measure, caret);
}

void flushGameText(void* context) {
    const auto address = bedrocktools::memory::resolve(
        bedrocktools::memory::SignatureId::MinecraftUIRenderContextFlushText);
    if (!context || !address) return;
    using Fn = void (*)(void*, float, std::optional<float>);
    reinterpret_cast<Fn>(address)(context, 0.0f, std::nullopt);
}

// Green at full, yellow at half, red when nearly broken.
Color durabilityColor(float ratio) {
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    return {std::min(1.0f, 2.0f * (1.0f - ratio)), std::min(1.0f, 2.0f * ratio), 0.0f, 1.0f};
}

std::uint32_t packColor(const Color& color) {
    auto channel = [](float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return (channel(color.a) << 24) | (channel(color.r) << 16) | (channel(color.g) << 8) | channel(color.b);
}

// Original 8x8 placeholder glyphs, one byte per row, MSB on the left.
constexpr std::array<std::array<std::uint8_t, 8>, SlotCount> EmptyGlyphs{{
    {0x00, 0x7E, 0xFF, 0xC3, 0xC3, 0x00, 0x00, 0x00},  // helmet
    {0xC3, 0xE7, 0xFF, 0x7E, 0x7E, 0x7E, 0x7E, 0x00},  // chestplate
    {0x7E, 0x7E, 0x66, 0x66, 0x66, 0x66, 0x66, 0x00},  // leggings
    {0x00, 0x00, 0x00, 0x66, 0x66, 0xE7, 0xE7, 0x00},  // boots
    {0xFF, 0x81, 0x99, 0x99, 0x81, 0x42, 0x3C, 0x00},  // offhand
    {0x03, 0x07, 0x0E, 0x5C, 0x38, 0x30, 0xC8, 0x00},  // main hand
}};

void drawEmptyGlyph(void* context, std::size_t slot, float x, float y, float icon) {
    const float pixel = icon / 8.0f;
    for (int row = 0; row < 8; ++row) {
        for (int column = 0; column < 8; ++column) {
            if (!(EmptyGlyphs[slot][row] & (0x80 >> column))) continue;
            fillRectangle(context, x + column * pixel, y + row * pixel, pixel, pixel, {1.0f, 1.0f, 1.0f, 0.3f});
        }
    }
}

// Loaded at runtime from the installed Dimz resource pack. Nothing is bundled here.
const std::string PackRoot = "textures/ui/dimz_armor_hud/";
constexpr std::array<const char*, SlotCount> PackSlotNames{"head", "chest", "legs", "feet", "offhand", "mainhand"};

// The game can hand back its magenta placeholder, not null, for a texture it cannot load.
// Compare against a path that never exists so callers can fall back to vanilla or native drawing.
bool isMissingTexture(void* context, const TexturePtr& texture) {
    if (!texture.clientTexture) return true;
    const TexturePtr probe = getTexture(context, ResourceLocation("textures/ui/armorhud_missing_probe"));
    if (!probe.clientTexture) return false;
    return texture.clientTexture == probe.clientTexture ||
           std::memcmp(texture.getClientTexture().storage, probe.getClientTexture().storage,
                       sizeof(ClientTexture::storage)) == 0;
}

bool drawPackImage(void* context, const std::string& name, const UiVec2& position, const UiVec2& size) {
    TexturePtr texture = getTexture(context, ResourceLocation(PackRoot + name));
    const bool missing = isMissingTexture(context, texture);
    static std::atomic_bool logged{false};
    if (!logged.exchange(true)) {
        pl::log::Logger::getOrCreate("ArmorHUD").info("Diagnostic: pack texture {} missing={}", name, missing);
    }
    if (missing) return false;
    drawImage(context, texture.getClientTexture(), position, size);
    return true;
}

float easeOutElastic(float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    return std::pow(2.0f, -10.0f * t) * std::sin((t * 10.0f - 0.75f) * 2.0943951f) + 1.0f;
}

// Vertical badge offset in UI units: -1.5 -> -2.3 -> -1.5 (0.5 s each), then a 2 s rest.
float badgeOffset() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const float t = static_cast<float>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count() % 3000) / 1000.0f;
    if (t < 0.5f) return -1.5f - 0.8f * (1.0f - easeOutElastic(1.0f - t * 2.0f));
    if (t < 1.0f) return -2.3f + 0.8f * easeOutElastic((t - 0.5f) * 2.0f);
    return -1.5f;
}

// Eleven colour steps, one per 10% of durability.
Color steppedColor(int percentage) {
    const int step = std::clamp(percentage / 10, 0, 10);
    if (step == 0) return {0.8f, 0.0f, 0.0f, 1.0f};
    if (step <= 5) return {1.0f, 0.2f * static_cast<float>(step - 1), 0.0f, 1.0f};
    return {0.2f * static_cast<float>(10 - step), 1.0f, 0.0f, 1.0f};
}

// Red rounded badge with a white "!", overlapping the cell's top-right corner.
void drawLowDurabilityBadge(void* context, float x, float y, float icon) {
    const float px = icon / VanillaItemSize;
    const float left = x + 9.0f * px;
    const float top = y + (badgeOffset() - 1.0f) * px;
    const Color rim{0.55f, 0.05f, 0.05f, 1.0f};
    const Color red{0.9f, 0.15f, 0.15f, 1.0f};
    const Color white{1.0f, 1.0f, 1.0f, 1.0f};
    fillRectangle(context, left + px, top, 5.0f * px, 7.0f * px, rim);
    fillRectangle(context, left, top + px, 7.0f * px, 5.0f * px, rim);
    fillRectangle(context, left + px, top + px, 5.0f * px, 5.0f * px, red);
    fillRectangle(context, left + 3.0f * px, top + 1.5f * px, px, 2.5f * px, white);
    fillRectangle(context, left + 3.0f * px, top + 4.5f * px, px, px, white);
}

// Hotbar-relative layouts, all in UI (GUI-scaled) units.
template <typename Config, typename Visible>
std::vector<Placed> anchoredLayout(const Config& config, const RectangleArea& full, const Visible& visible) {
    std::vector<Placed> out;
    const float center = (full.x0 + full.x1) * 0.5f;
    const float bottom = full.y1 - 1.5f;
    const float leftEdge = center - config.hotbarHalfWidth;
    const float rightEdge = center + config.hotbarHalfWidth;
    constexpr float Icon = 16.0f;
    constexpr float Cell = 20.0f;
    constexpr float Gap = 4.0f;

    // Adds cells outward from the hotbar. reverse keeps helmet..boots reading left to right.
    auto row = [&](bool right, float& used, std::initializer_list<std::size_t> slots) {
        std::vector<std::size_t> shown;
        for (std::size_t slot : slots) if (visible[slot]) shown.push_back(slot);
        if (shown.empty()) return;
        if (!right) std::reverse(shown.begin(), shown.end());
        if (used > 0.0f) used += Gap;
        const std::size_t first = out.size();
        used += 1.0f;
        for (std::size_t slot : shown) {
            const float cellX = right ? rightEdge + used : leftEdge - used - Cell;
            out.push_back({slot, cellX + HotbarItemInsetX, bottom - HotbarCellHeight + HotbarItemInsetY,
                           Icon, config.hotbarBackground, right ? TextRight : TextLeft});
            used += Cell;
        }
        used += 1.0f;
        if (config.hotbarBackground) {
            (right ? out[first] : out.back()).capLeft = true;
            (right ? out.back() : out[first]).capRight = true;
        }
    };

    // Vertical stack beside the hotbar, listed top to bottom.
    auto column = [&](bool right, float lift, std::initializer_list<std::size_t> slots) {
        std::vector<std::size_t> shown;
        for (std::size_t slot : slots) if (visible[slot]) shown.push_back(slot);
        float y = bottom - lift - Gap - Icon * static_cast<float>(shown.size());
        for (std::size_t slot : shown) {
            const float x = right ? rightEdge + 1.0f : leftEdge - 1.0f - Icon;
            out.push_back({slot, x, y, Icon, false, right ? TextRight : TextLeft});
            y += Icon;
        }
    };

    float leftUsed = 0.0f;
    float rightUsed = 0.0f;
    if (config.layout == LayoutHotbar) {
        // Order from the hotbar outward: offhand, armor, main hand.
        row(config.offhandRight, config.offhandRight ? rightUsed : leftUsed, {Offhand});
        row(config.armorRight, config.armorRight ? rightUsed : leftUsed, {0, 1, 2, 3});
        row(config.mainhandRight, config.mainhandRight ? rightUsed : leftUsed, {Mainhand});
    } else if (config.layout == LayoutHotbarSides) {
        column(false, HotbarCellHeight - 1.0f, {0, 1});
        column(true, HotbarCellHeight - 1.0f, {2, 3});
        row(false, leftUsed, {Offhand});
        row(true, rightUsed, {Mainhand});
    } else {
        column(false, 0.0f, {Offhand, 0, 1});
        column(true, 0.0f, {Mainhand, 2, 3});
    }
    return out;
}

template <typename Config>
std::string durabilityText(const Config& config, int damage, int maxDamage) {
    const int remaining = maxDamage - damage;
    const int percentage = static_cast<int>(std::lround(remaining * 100.0 / maxDamage));
    if (config.durabilityStyle == StyleNumber) return std::to_string(remaining);
    if (config.durabilityStyle == StylePercent) return std::to_string(percentage) + "%";

    std::string text;
    auto append = [&](const std::string& part) {
        if (!text.empty()) text += "  ";
        text += part;
    };
    if (config.showDamage) append(std::to_string(damage) + " dmg");
    if (config.showRemaining && config.showMaxDurability) {
        append(std::to_string(remaining) + "/" + std::to_string(maxDamage));
    } else if (config.showRemaining) {
        append(std::to_string(remaining));
    } else if (config.showMaxDurability) {
        append(std::to_string(maxDamage) + " max");
    }
    if (config.showPercentage) append(std::to_string(percentage) + "%");
    return text;
}

int parseChoice(const nlohmann::json& value, int current, int maximum) {
    try {
        if (value.is_number()) return std::clamp(value.get<int>(), 0, maximum);
        std::string text = value.get<std::string>();
        const std::size_t separator = text.find(',');
        if (separator != std::string::npos) text.resize(separator);
        return std::clamp(std::stoi(text), 0, maximum);
    } catch (...) {
        return current;
    }
}

std::uint32_t parseColor(const std::string& value) {
    if (value.empty()) return 0xFFFFFFFFu;
    const std::string hex = value[0] == '#' ? value.substr(1) : value;
    try {
        if (hex.size() == 6) return 0xFF000000u | static_cast<std::uint32_t>(std::stoul(hex, nullptr, 16));
        if (hex.size() == 8) return static_cast<std::uint32_t>(std::stoul(hex, nullptr, 16));
    } catch (...) {
    }
    return 0xFFFFFFFFu;
}

void renderPass(void* context, void* font) {
    if (!moduleInstance || !moduleInstance->enabled || !context) return;
    auto* client = bedrocktools::sdk::field<void*>(context, bedrocktools::sdk::offsets::MinecraftUIRenderContext::mClient);
    auto* activeClient = bedrocktools::core::gamehooks::clientInstance();
    auto& log = pl::log::Logger::getOrCreate("ArmorHUD");
    if (client && client == activeClient) {
        if (!renderPassMatchedLogged.exchange(true)) {
            log.info("Diagnostic: UI render callback reached and client matched");
        }
        moduleInstance->renderNative(context, client, font);
    } else if (!renderPassMismatchLogged.exchange(true)) {
        log.error("Diagnostic: UI render callback reached but client did not match (context client present={}, active client present={})",
                  client != nullptr, activeClient != nullptr);
    }
}

}

ArmorHudModule::ArmorHudModule()
    : Module("ArmorHUD", "Displays armor, offhand, and main-hand items with configurable durability information.") {
    moduleInstance = this;
    masterEnabled = true;
    enabled = true;
}

ArmorHudModule::~ArmorHudModule() {
    if (moduleInstance == this) moduleInstance = nullptr;
}

void ArmorHudModule::onInit() {
    baseActorRenderContextCtor = reinterpret_cast<BaseActorRenderContextCtorFn>(
        bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::BaseActorRenderContextCtor));
    nbtTreeFind = reinterpret_cast<NbtTreeFindFn>(
        bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::NbtTreeFind));
    itemStackBaseGetRawNameId = reinterpret_cast<ItemStackBaseGetRawNameIdFn>(
        bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::ItemStackBaseGetRawNameId));
    itemRendererRenderGuiItemNew = reinterpret_cast<ItemRendererRenderGuiItemNewFn>(
        bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::ItemRendererRenderGuiItemNew));

    auto& log = pl::log::Logger::getOrCreate("ArmorHUD");
    log.info("Diagnostic signatures: BaseActorRenderContextCtor={}, ItemRendererRenderGuiItemNew={}, ClientInstanceGetLocalPlayer={}, MinecraftUIRenderContextGetFullClippingRectangle={}",
             baseActorRenderContextCtor != nullptr, itemRendererRenderGuiItemNew != nullptr,
             bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::ClientInstanceGetLocalPlayer) != 0,
             bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::MinecraftUIRenderContextGetFullClippingRectangle) != 0);
    const bool subscribed = bedrocktools::core::uirender::subscribe(renderPass);
    if (subscribed) log.info("Diagnostic: UI render callback subscription succeeded");
    else log.error("Diagnostic: UI render callback subscription FAILED");
}

void ArmorHudModule::onMenuRegistered() {
    using namespace pl::modmenu;
    ConfigSchemaBuilder schema;
    schema.defaultCategory("equipment")
        .category("equipment", "Equipment", "Choose visible items and their sizes")
        .category("durability", "Durability", "Choose which items show durability and what it contains")
        .category("text", "Text", "Position and style of durability labels")
        .category("editor", "HUD Editor", "Placement and snapping while editing the HUD");

    auto node = [](std::string key, std::string title, std::string category, ConfigControlTypeV2 type) {
        ConfigNodeV2 value;
        value.id = key;
        value.key = std::move(key);
        value.title = std::move(title);
        value.category = std::move(category);
        value.type = type;
        return value;
    };
    auto section = [&](const char* id, const char* title, const char* category) {
        auto value = node(id, title, category, ConfigControlTypeV2::Section);
        value.key.clear();
        schema.node(std::move(value));
    };
    auto slider = [&](const char* key, std::string title, const char* category,
                      const char* sectionId, const char* min, const char* max,
                      const char* enabledKey = nullptr) {
        auto value = node(key, std::move(title), category, ConfigControlTypeV2::SliderFloat);
        value.section = sectionId;
        value.minValue = min;
        value.maxValue = max;
        value.step = "1";
        value.unit = " px";
        if (enabledKey) value.visibleWhen = {{enabledKey, ConfigConditionOpV2::Truthy, {}}};
        schema.node(std::move(value));
    };

    struct SlotSetting { const char* key; const char* title; };
    static constexpr SlotSetting slots[] = {
        {"m_helmet", "Helmet"}, {"m_chestplate", "Chestplate"},
        {"m_leggings", "Leggings"}, {"m_boots", "Boots"},
        {"m_offhand", "Offhand"}, {"m_mainhand", "Main Hand"}
    };
    auto choice = [&](const char* key, const char* title, const char* category, const char* sectionId,
                      std::initializer_list<const char*> labels, int fallback) {
        auto value = node(key, title, category, ConfigControlTypeV2::Choice);
        value.section = sectionId;
        value.choiceStyle = ConfigChoiceStyleV2::Segmented;
        int index = 0;
        for (const char* label : labels) value.options.push_back({std::to_string(index++), label});
        value.defaultValue = std::to_string(fallback);
        schema.node(std::move(value));
    };
    auto toggle = [&](const char* key, const char* title, const char* category, const char* sectionId, bool fallback) {
        auto value = node(key, title, category, ConfigControlTypeV2::Toggle);
        value.section = sectionId;
        value.defaultValue = fallback ? "true" : "false";
        schema.node(std::move(value));
    };

    section("layout", "Layout", "equipment");
    choice("m_layout", "HUD Layout", "equipment", "layout", {"Free", "Hotbar", "Hotbar + Sides", "Sides"}, 1);
    toggle("m_armorRight", "Armor Right of Hotbar", "equipment", "layout", true);
    toggle("m_mainhandRight", "Main Hand Right of Hotbar", "equipment", "layout", true);
    toggle("m_offhandRight", "Offhand Right of Hotbar", "equipment", "layout", false);
    slider("m_hotbarHalfWidth", "Hotbar Half Width", "equipment", "layout", "80", "200");
    slider("m_layoutTextSize", "Hotbar Text Size", "equipment", "layout", "4", "16");
    toggle("m_packTextures", "Dimz Pack Textures (Hotbar)", "equipment", "layout", true);
    toggle("m_stackCount", "Item Count", "equipment", "layout", true);

    section("visible_items", "Visible Items", "equipment");
    auto equipment = node("equipment_slots", "Show Items", "equipment", ConfigControlTypeV2::ToggleGroup);
    equipment.key.clear();
    equipment.section = "visible_items";
    equipment.choiceStyle = ConfigChoiceStyleV2::Chips;
    for (const auto& slot : slots) equipment.options.push_back({slot.key, slot.title, {}, slot.key});
    schema.node(std::move(equipment));

    section("item_sizes", "Item Sizes (Free Layout)", "equipment");
    for (const auto& slot : slots) {
        const std::string key = std::string(slot.key) + "Size";
        slider(key.c_str(), std::string(slot.title) + " Size", "equipment", "item_sizes", "8", "100", slot.key);
    }
    section("appearance", "Appearance", "equipment");
    auto hotbarBackground = node("m_hotbarBackground", "Hotbar Background", "equipment", ConfigControlTypeV2::Toggle);
    hotbarBackground.section = "appearance";
    hotbarBackground.defaultValue = "true";
    schema.node(std::move(hotbarBackground));
    section("activation", "Shortcut", "equipment");
    auto keybind = node("keybind", "Toggle Keybind", "equipment", ConfigControlTypeV2::Keybind);
    keybind.section = "activation";
    schema.node(std::move(keybind));

    section("durability_items", "Item Durability", "durability");
    auto durability = node("durability_slots", "Show Durability For", "durability", ConfigControlTypeV2::ToggleGroup);
    durability.key.clear();
    durability.section = "durability_items";
    durability.description = "Labels appear for enabled items that have durability.";
    durability.choiceStyle = ConfigChoiceStyleV2::Chips;
    for (const auto& slot : slots) {
        const std::string key = std::string(slot.key) + "Durability";
        durability.options.push_back({key, slot.title, {}, key});
    }
    schema.node(std::move(durability));

    section("durability_display", "Display", "durability");
    choice("m_durabilityStyle", "Durability Display", "durability", "durability_display",
           {"Bar", "Number", "Percent", "Detailed"}, 0);
    toggle("m_lowDurabilityIcon", "Low Durability Icon", "durability", "durability_display", true);

    section("durability_contents", "Detailed Label Contents", "durability");
    auto contents = node("durability_fields", "Display Values", "durability", ConfigControlTypeV2::ToggleGroup);
    contents.key.clear();
    contents.section = "durability_contents";
    contents.description = "Remaining and maximum combine as remaining / maximum. Percentage shows durability remaining.";
    contents.choiceStyle = ConfigChoiceStyleV2::Checklist;
    contents.options = {
        {"damage", "Damage Taken", {}, "m_showDamage"},
        {"remaining", "Remaining Durability", {}, "m_showRemaining"},
        {"maximum", "Maximum Durability", {}, "m_showMaxDurability"},
        {"percentage", "Percentage Remaining", {}, "m_showPercentage"}
    };
    schema.node(std::move(contents));

    section("text_layout", "Label Placement", "text");
    auto position = node("m_durabilityTextPosition", "Text Position", "text", ConfigControlTypeV2::Choice);
    position.section = "text_layout";
    position.choiceStyle = ConfigChoiceStyleV2::Segmented;
    position.options = {{"0", "Right"}, {"1", "Left"}, {"2", "Below"}};
    position.defaultValue = "0";
    schema.node(std::move(position));
    slider("m_durabilityTextGap", "Distance From Item", "text", "text_layout", "0", "100");
    section("text_style", "Label Appearance", "text");
    slider("m_durabilityTextSize", "Text Size", "text", "text_style", "6", "100");
    auto color = node("m_textColor", "Text Color", "text", ConfigControlTypeV2::Color);
    color.section = "text_style";
    color.defaultValue = "#FFFFFF";
    schema.node(std::move(color));

    auto help = node("editor_help", "Move Items In The HUD Editor", "editor", ConfigControlTypeV2::Info);
    help.key.clear();
    help.description = "Choose the Free layout, then open the HUD Editor to drag each item. Existing positions are preserved.";
    schema.node(std::move(help));
    section("snapping", "Snapping", "editor");
    auto snapping = node("snap_targets", "Snap To", "editor", ConfigControlTypeV2::ToggleGroup);
    snapping.key.clear();
    snapping.section = "snapping";
    snapping.choiceStyle = ConfigChoiceStyleV2::Chips;
    snapping.options = {
        {"grid", "Grid", {}, "m_snapToGrid"},
        {"items", "Other Items", {}, "m_snapToElements"},
        {"center", "Screen Center", {}, "m_snapToScreenCenter"}
    };
    schema.node(std::move(snapping));
    slider("m_gridSize", "Grid Size", "editor", "snapping", "1", "100", "m_snapToGrid");
    slider("m_gridGap", "Gap Between Items", "editor", "snapping", "0", "100", "m_snapToElements");
    slider("m_snapThreshold", "Snap Distance", "editor", "snapping", "1", "100");

    pl::modmenu::setConfigSchemaJson(moduleId, schema.toJson());
}

void ArmorHudModule::onDisable() {
    clearRuntime();
    pl::modmenu::submitDrawCommands(moduleId, std::span<const pl::modmenu::DrawCommand>{});
    pl::modmenu::submitHudEditorElements(moduleId, std::span<const pl::modmenu::HudEditorElement>{});
}

ArmorHudModule::ConfigSnapshot ArmorHudModule::snapshotConfig() const {
    std::lock_guard lock(m_configMutex);
    return {
        std::array<SlotConfig, SlotCount>{
            SlotConfig{m_helmet, m_helmetDurability, hudHelmetPosX, hudHelmetPosY, m_helmetSize},
            SlotConfig{m_chestplate, m_chestplateDurability, hudChestplatePosX, hudChestplatePosY, m_chestplateSize},
            SlotConfig{m_leggings, m_leggingsDurability, hudLeggingsPosX, hudLeggingsPosY, m_leggingsSize},
            SlotConfig{m_boots, m_bootsDurability, hudBootsPosX, hudBootsPosY, m_bootsSize},
            SlotConfig{m_offhand, m_offhandDurability, hudOffhandPosX, hudOffhandPosY, m_offhandSize},
            SlotConfig{m_mainhand, m_mainhandDurability, hudMainhandPosX, hudMainhandPosY, m_mainhandSize}
        },
        m_hotbarBackground,
        m_showDamage,
        m_showRemaining,
        m_showMaxDurability,
        m_showPercentage,
        m_durabilityTextSize,
        m_durabilityTextPosition,
        m_durabilityTextGap,
        parseColor(m_textColor),
        m_gridSize,
        m_gridGap,
        m_snapThreshold,
        (m_snapToGrid ? pl::modmenu::HudSnapGrid : pl::modmenu::HudSnapNone) |
            (m_snapToElements ? pl::modmenu::HudSnapElements : pl::modmenu::HudSnapNone) |
            (m_snapToScreenCenter ? pl::modmenu::HudSnapScreenCenter : pl::modmenu::HudSnapNone),
        m_layout,
        m_durabilityStyle,
        m_hideEmpty,
        m_lowDurabilityIcon,
        m_stackCount,
        m_packTextures,
        m_armorRight,
        m_mainhandRight,
        m_offhandRight,
        m_hotbarHalfWidth,
        m_layoutTextSize
    };
}

void ArmorHudModule::clearRuntime() {
}

void ArmorHudModule::submitEditorElements(const ConfigSnapshot& config) {
    std::vector<pl::modmenu::HudEditorElement> elements;
    elements.reserve(SlotCount);
    for (std::size_t i = 0; config.layout == LayoutFree && i < SlotCount; ++i) {
        const SlotConfig& slot = config.slots[i];
        if (!slot.enabled) continue;
        pl::modmenu::HudEditorElement element;
        element.elementId = HudElementIds[i];
        element.displayName = HudElementNames[i];
        element.positionKeyX = HudXKeys[i];
        element.positionKeyY = HudYKeys[i];
        element.x = slot.x;
        element.y = slot.y;
        const float widthScale = config.hotbarBackground ? HotbarCellWidth / VanillaItemSize : 1.0f;
        const float heightScale = config.hotbarBackground ? HotbarCellHeight / VanillaItemSize : 1.0f;
        element.width = std::max(1.0f, slot.size * widthScale);
        element.height = std::max(1.0f, slot.size * heightScale);
        element.gridSize = config.gridSize;
        element.snapThreshold = config.snapThreshold;
        element.gridGap = config.gridGap;
        element.snapFlags = config.snapFlags;
        elements.push_back(std::move(element));
    }
    pl::modmenu::submitHudEditorElements(moduleId, elements);
}

void ArmorHudModule::renderNative(void* context, void* client, void* font) {
    if (!context || !client || !baseActorRenderContextCtor || !itemRendererRenderGuiItemNew) {
        if (!renderSkipLogged.exchange(true)) {
            pl::log::Logger::getOrCreate("ArmorHUD").error(
                "Diagnostic: HUD draw skipped; context={}, client={}, BaseActorRenderContextCtor={}, ItemRendererRenderGuiItemNew={}",
                context != nullptr, client != nullptr, baseActorRenderContextCtor != nullptr,
                itemRendererRenderGuiItemNew != nullptr);
        }
        clearRuntime();
        return;
    }

    void* localPlayer = getLocalPlayer(client);
    if (!localPlayer) {
        if (!noPlayerLogged.exchange(true)) {
            pl::log::Logger::getOrCreate("ArmorHUD").error("Diagnostic: HUD draw skipped; local player lookup returned null");
        }
        clearRuntime();
        return;
    }

    const ConfigSnapshot config = snapshotConfig();
    const auto stacks = getHudStacks(localPlayer);
    const RectangleArea full = getFullClippingRectangle(context);
    const bool canRender = validRectangle(full);
    auto surface = pl::modmenu::getHudSurfaceSize();
    if (canRender && (surface.width <= 0.0f || surface.height <= 0.0f)) {
        surface = {full.x1 - full.x0, full.y1 - full.y0};
    }

    alignas(16) std::byte baseActorRenderContext[bedrocktools::sdk::offsets::ShulkerPreview::BaseActorRenderContextStorageSize]{};
    void* itemRenderer = nullptr;
    bool contextConstructed = false;
    if (canRender) {
        void* screenContext = *reinterpret_cast<void**>(reinterpret_cast<std::byte*>(context) + bedrocktools::sdk::offsets::ShulkerPreview::MinecraftUIRenderContextScreenContext);
        void* game = getMinecraftGame(client);
        if (screenContext && game) {
            baseActorRenderContextCtor(baseActorRenderContext, screenContext, client, game);
            contextConstructed = true;
            itemRenderer = *reinterpret_cast<void**>(baseActorRenderContext + bedrocktools::sdk::offsets::ShulkerPreview::BaseActorRenderContextItemRenderer);
        }
    }

    const float uiWidth = full.x1 - full.x0;
    const float uiHeight = full.y1 - full.y0;
    const bool drawable = canRender && itemRenderer && surface.width > 0.0f && surface.height > 0.0f;
    if (!drawable && !notDrawableLogged.exchange(true)) {
        pl::log::Logger::getOrCreate("ArmorHUD").error(
            "Diagnostic: HUD context is not drawable; clipping rectangle valid={}, item renderer present={}, surface size valid={}",
            canRender, itemRenderer != nullptr, surface.width > 0.0f && surface.height > 0.0f);
    }

    std::array<bool, SlotCount> present{};
    std::array<bool, SlotCount> visible{};
    for (std::size_t i = 0; i < SlotCount; ++i) {
        // An emptied slot can keep its item pointer with a count of zero.
        present[i] = getStackItem(stacks[i]) != nullptr &&
            *reinterpret_cast<const std::uint8_t*>(static_cast<const std::byte*>(stacks[i]) +
                bedrocktools::sdk::offsets::Inventory::ItemStackCount) > 0;
        visible[i] = config.slots[i].enabled && present[i];
    }

    std::vector<Placed> placed;
    if (drawable && config.layout == LayoutFree) {
        // Equipped items fill the saved positions in order, so gaps close up.
        std::size_t next = 0;
        for (std::size_t i = 0; i < SlotCount; ++i) {
            SlotConfig slot = config.slots[i];
            if (!visible[i] || slot.size <= 0.0f) continue;
            while (next < SlotCount && !config.slots[next].enabled) ++next;
            if (next < SlotCount) {
                slot.x = config.slots[next].x;
                slot.y = config.slots[next].y;
                ++next;
            }
            const float x = full.x0 + slot.x * uiWidth / surface.width;
            const float y = full.y0 + slot.y * uiHeight / surface.height;
            const float icon = std::max(1.0f, std::min(slot.size * uiWidth / surface.width,
                                                       slot.size * uiHeight / surface.height));
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(icon)) continue;
            const TextSide side = config.durabilityTextPosition == 1 ? TextLeft
                                : config.durabilityTextPosition == 2 ? TextBelow : TextRight;
            placed.push_back({i, x, y, icon, config.hotbarBackground, side});
        }
    } else if (drawable) {
        placed = anchoredLayout(config, full, visible);
    }

    const bool usePack = config.packTextures && config.layout == LayoutHotbar;
    bool packDrawn = false;
    if (usePack && config.hotbarBackground) {
        // One joined panel per group, sized to the number of visible cells.
        for (std::size_t i = 0; i < placed.size(); ++i) {
            if (!placed[i].capLeft) continue;
            const Placed& first = placed[i];
            const float unit = first.icon / VanillaItemSize;
            float lastX = first.x;
            // A group is contiguous in placed, running outward from the hotbar.
            for (std::size_t j = 0; j < placed.size(); ++j) {
                const bool sameGroup = (placed[j].slot < Offhand) == (first.slot < Offhand) &&
                                       (first.slot < Offhand || placed[j].slot == first.slot);
                if (sameGroup) lastX = std::max(lastX, placed[j].x);
            }
            const float width = lastX - first.x + 22.0f * unit;
            const int cells = static_cast<int>(std::lround((width / unit - 2.0f) / 20.0f));
            const std::string name = first.slot < Offhand
                ? "background/armor_" + std::to_string(std::clamp(cells, 1, 4))
                : std::string("background/") + PackSlotNames[first.slot];
            packDrawn |= drawPackImage(context, name, {first.x - 3.0f * unit, first.y - 3.0f * unit},
                                       {width, 22.0f * unit});
        }
        if (packDrawn) flushImages(context);
    }
    if (!packDrawn && !placed.empty()) {
        TexturePtr hotbarTexture = getTexture(context, ResourceLocation(HotbarTexturePath));
        bool renderedBackground = false;
        for (const Placed& p : placed) {
            if (!p.background || !hotbarTexture.clientTexture) continue;
            const float unit = p.icon / VanillaItemSize;
            drawImage(context, hotbarTexture.getClientTexture(),
                      {p.x - HotbarItemInsetX * unit, p.y - HotbarItemInsetY * unit},
                      {HotbarCellWidth * unit, HotbarCellHeight * unit});
            renderedBackground = true;
        }
        if (renderedBackground) flushImages(context);

        TexturePtr startCap = getTexture(context, ResourceLocation("textures/ui/hotbar_start_cap"));
        TexturePtr endCap = getTexture(context, ResourceLocation("textures/ui/hotbar_end_cap"));
        bool capped = false;
        auto drawCap = [&](const TexturePtr& texture, float x, float y, float unit) {
            if (texture.clientTexture) {
                drawImage(context, texture.getClientTexture(), {x, y}, {unit, HotbarCellHeight * unit});
            } else {
                fillRectangle(context, x, y, unit, HotbarCellHeight * unit, {0.0f, 0.0f, 0.0f, 1.0f});
            }
            capped = true;
        };
        for (const Placed& p : placed) {
            const float unit = p.icon / VanillaItemSize;
            const float top = p.y - HotbarItemInsetY * unit;
            const float left = p.x - HotbarItemInsetX * unit;
            if (p.capLeft) drawCap(startCap, left - unit, top, unit);
            if (p.capRight) drawCap(endCap, left + HotbarCellWidth * unit, top, unit);
        }
        if (capped) flushImages(context);
    }

    auto renderIcon = [&](const Placed& p, float pass) {
        void* stack = stacks[p.slot];
        const unsigned int frame = bedrocktools::core::itemAnimationFrame(getStackItem(stack), localPlayer, stack);
        itemRendererRenderGuiItemNew(itemRenderer, baseActorRenderContext, stack, frame, 0, 0,
                                     p.x, p.y, 1.0f, pass, p.icon / VanillaItemSize);
    };

    if (itemStackBaseGetRawNameId) {
        bool renderedTexturePass = false;
        setHudOpacity(context, 90.0f);
        for (const Placed& p : placed) {
            if (!present[p.slot] || !needsTextureOpacityPass(stacks[p.slot])) continue;
            renderIcon(p, 20.0f);
            renderedTexturePass = true;
        }
        if (renderedTexturePass) flushImages(context);
        setHudOpacity(context, 1.0f);
    }

    bool renderedAny = false;
    for (const Placed& p : placed) {
        if (!present[p.slot]) continue;
        renderIcon(p, 1.0f);
        renderedAny = true;
    }
    if (contextConstructed) destroyBaseActorRenderContext(baseActorRenderContext);
    if (renderedAny) flushImages(context);

    std::vector<Label> labels;
    bool filled = false;
    for (const Placed& p : placed) {
        const float unit = p.icon / VanillaItemSize;
        if (!present[p.slot]) {
            if (usePack && drawPackImage(context, std::string("empty/") + PackSlotNames[p.slot],
                                         {p.x, p.y}, {p.icon, p.icon})) {
                flushImages(context, 0.7f);
            } else {
                drawEmptyGlyph(context, p.slot, p.x, p.y, p.icon);
                filled = true;
            }
            continue;
        }

        const float toSurfaceX = surface.width / uiWidth;
        const float toSurfaceY = surface.height / uiHeight;
        const float textSize = config.layout == LayoutFree ? config.durabilityTextSize
                                                           : config.layoutTextSize * toSurfaceY;
        auto addLabel = [&](float uiX, float uiY, float align, std::uint32_t color, std::string text) {
            labels.push_back({uiX, uiY, align, textSize / toSurfaceY, color, std::move(text)});
        };

        void* stack = stacks[p.slot];
        if (config.stackCount && p.slot >= Offhand) {
            const unsigned int count = *reinterpret_cast<const std::uint8_t*>(
                static_cast<const std::byte*>(stack) + bedrocktools::sdk::offsets::Inventory::ItemStackCount);
            if (count > 1 && count <= 99) {
                addLabel(p.x + p.icon + unit, p.y + p.icon, -1.0f, 0xFFFFFFFFu, std::to_string(count));
            }
        }

        const int maxDamage = std::max(0, static_cast<int>(bedrocktools::core::itemStackMaxDamage(stack)));
        if (!config.slots[p.slot].durability || maxDamage <= 0) continue;
        const int damage = std::clamp(getStackDamage(stack), 0, maxDamage);
        const int remaining = maxDamage - damage;
        const float ratio = static_cast<float>(remaining) / static_cast<float>(maxDamage);

        if (config.lowDurabilityIcon && ratio <= LowDurabilityRatio) {
            if (usePack && drawPackImage(context, "icon/low_durability",
                                         {p.x + 10.5f * unit, p.y + badgeOffset() * unit},
                                         {7.0f * unit, 7.0f * unit})) {
                flushImages(context, 0.8f);
            } else {
                drawLowDurabilityBadge(context, p.x, p.y, p.icon);
                filled = true;
            }
        }

        if (config.durabilityStyle == StyleBar) {
            if (damage > 0) {
                fillRectangle(context, p.x + 2.0f * unit, p.y + 13.0f * unit, 13.0f * unit, 2.0f * unit, {0.0f, 0.0f, 0.0f, 1.0f});
                fillRectangle(context, p.x + 2.0f * unit, p.y + 13.0f * unit, 12.0f * unit * ratio, unit, durabilityColor(ratio));
                filled = true;
            }
            continue;
        }

        const std::string text = durabilityText(config, damage, maxDamage);
        if (text.empty()) continue;
        const std::uint32_t color = config.durabilityStyle == StyleDetailed ? config.textColor
                                                                            : packColor(steppedColor(static_cast<int>(std::lround(ratio * 100.0f))));
        const float inset = p.background ? HotbarItemInsetX * unit : 0.0f;
        const float gap = config.layout == LayoutFree
            ? config.durabilityTextGap / toSurfaceX : unit;
        const float middle = p.y + p.icon * 0.5f + textSize * 0.35f / toSurfaceY;

        if (config.layout == LayoutHotbar || (config.layout == LayoutHotbarSides && p.slot >= Offhand)) {
            // Cells sit side by side here, so the number goes above its own cell.
            addLabel(p.x + p.icon * 0.5f, p.y - HotbarItemInsetY * unit - unit, -2.0f, color, text);
        } else if (p.side == TextLeft) {
            addLabel(p.x - inset - gap, middle, -1.0f, color, text);
        } else if (p.side == TextRight) {
            addLabel(p.x + p.icon + inset + gap, middle, 0.0f, color, text);
        } else {
            const float below = p.background ? HotbarItemInsetY * unit : 0.0f;
            addLabel(p.x + p.icon * 0.5f, p.y + p.icon + below + gap + textSize / toSurfaceY, -2.0f, color, text);
        }
    }
    if (filled) flushImages(context);

    for (const Label& label : labels) {
        drawGameText(context, font, label.x, label.y, label.align, label.size, label.color, label.text);
    }
    if (!labels.empty()) flushGameText(context);
}

void ArmorHudModule::onFrame() {
    if (!enabled) return;

    submitEditorElements(snapshotConfig());

}

void ArmorHudModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    std::lock_guard lock(m_configMutex);

    if (j.contains("m_helmet")) m_helmet = j["m_helmet"].get<bool>();
    if (j.contains("m_helmetDurability")) m_helmetDurability = j["m_helmetDurability"].get<bool>();
    if (j.contains("hudHelmetPosX")) hudHelmetPosX = std::clamp(j["hudHelmetPosX"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("hudHelmetPosY")) hudHelmetPosY = std::clamp(j["hudHelmetPosY"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("m_helmetSize")) m_helmetSize = std::clamp(j["m_helmetSize"].get<float>(), 8.0f, 100.0f);

    if (j.contains("m_chestplate")) m_chestplate = j["m_chestplate"].get<bool>();
    if (j.contains("m_chestplateDurability")) m_chestplateDurability = j["m_chestplateDurability"].get<bool>();
    if (j.contains("hudChestplatePosX")) hudChestplatePosX = std::clamp(j["hudChestplatePosX"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("hudChestplatePosY")) hudChestplatePosY = std::clamp(j["hudChestplatePosY"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("m_chestplateSize")) m_chestplateSize = std::clamp(j["m_chestplateSize"].get<float>(), 8.0f, 100.0f);

    if (j.contains("m_leggings")) m_leggings = j["m_leggings"].get<bool>();
    if (j.contains("m_leggingsDurability")) m_leggingsDurability = j["m_leggingsDurability"].get<bool>();
    if (j.contains("hudLeggingsPosX")) hudLeggingsPosX = std::clamp(j["hudLeggingsPosX"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("hudLeggingsPosY")) hudLeggingsPosY = std::clamp(j["hudLeggingsPosY"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("m_leggingsSize")) m_leggingsSize = std::clamp(j["m_leggingsSize"].get<float>(), 8.0f, 100.0f);

    if (j.contains("m_boots")) m_boots = j["m_boots"].get<bool>();
    if (j.contains("m_bootsDurability")) m_bootsDurability = j["m_bootsDurability"].get<bool>();
    if (j.contains("hudBootsPosX")) hudBootsPosX = std::clamp(j["hudBootsPosX"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("hudBootsPosY")) hudBootsPosY = std::clamp(j["hudBootsPosY"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("m_bootsSize")) m_bootsSize = std::clamp(j["m_bootsSize"].get<float>(), 8.0f, 100.0f);

    if (j.contains("m_offhand")) m_offhand = j["m_offhand"].get<bool>();
    if (j.contains("m_offhandDurability")) m_offhandDurability = j["m_offhandDurability"].get<bool>();
    if (j.contains("hudOffhandPosX")) hudOffhandPosX = std::clamp(j["hudOffhandPosX"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("hudOffhandPosY")) hudOffhandPosY = std::clamp(j["hudOffhandPosY"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("m_offhandSize")) m_offhandSize = std::clamp(j["m_offhandSize"].get<float>(), 8.0f, 100.0f);

    if (j.contains("m_mainhand")) m_mainhand = j["m_mainhand"].get<bool>();
    if (j.contains("m_mainhandDurability")) m_mainhandDurability = j["m_mainhandDurability"].get<bool>();
    if (j.contains("hudMainhandPosX")) hudMainhandPosX = std::clamp(j["hudMainhandPosX"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("hudMainhandPosY")) hudMainhandPosY = std::clamp(j["hudMainhandPosY"].get<float>(), 0.0f, 4000.0f);
    if (j.contains("m_mainhandSize")) m_mainhandSize = std::clamp(j["m_mainhandSize"].get<float>(), 8.0f, 100.0f);

    if (j.contains("m_hotbarBackground")) m_hotbarBackground = j["m_hotbarBackground"].get<bool>();
    if (j.contains("m_showDamage")) m_showDamage = j["m_showDamage"].get<bool>();
    if (j.contains("m_showRemaining")) m_showRemaining = j["m_showRemaining"].get<bool>();
    if (j.contains("m_showMaxDurability")) m_showMaxDurability = j["m_showMaxDurability"].get<bool>();
    if (j.contains("m_showPercentage")) m_showPercentage = j["m_showPercentage"].get<bool>();
    if (j.contains("m_durabilityTextSize")) m_durabilityTextSize = std::clamp(j["m_durabilityTextSize"].get<float>(), 6.0f, 100.0f);
    if (j.contains("m_durabilityTextPosition")) {
        try {
            std::string value = j["m_durabilityTextPosition"].get<std::string>();
            const std::size_t separator = value.find(',');
            if (separator != std::string::npos) value.resize(separator);
            m_durabilityTextPosition = std::clamp(std::stoi(value), 0, 2);
        } catch (...) {
        }
    }
    if (j.contains("m_durabilityTextGap")) m_durabilityTextGap = std::clamp(j["m_durabilityTextGap"].get<float>(), 0.0f, 100.0f);
    if (j.contains("m_textColor")) m_textColor = j["m_textColor"].get<std::string>();
    if (j.contains("m_layout")) m_layout = parseChoice(j["m_layout"], m_layout, LayoutSides);
    if (j.contains("m_durabilityStyle")) m_durabilityStyle = parseChoice(j["m_durabilityStyle"], m_durabilityStyle, StyleDetailed);
    if (j.contains("m_hideEmpty")) m_hideEmpty = j["m_hideEmpty"].get<bool>();
    if (j.contains("m_lowDurabilityIcon")) m_lowDurabilityIcon = j["m_lowDurabilityIcon"].get<bool>();
    if (j.contains("m_packTextures")) m_packTextures = j["m_packTextures"].get<bool>();
    if (j.contains("m_stackCount")) m_stackCount = j["m_stackCount"].get<bool>();
    if (j.contains("m_armorRight")) m_armorRight = j["m_armorRight"].get<bool>();
    if (j.contains("m_mainhandRight")) m_mainhandRight = j["m_mainhandRight"].get<bool>();
    if (j.contains("m_offhandRight")) m_offhandRight = j["m_offhandRight"].get<bool>();
    if (j.contains("m_hotbarHalfWidth")) m_hotbarHalfWidth = std::clamp(j["m_hotbarHalfWidth"].get<float>(), 80.0f, 200.0f);
    if (j.contains("m_layoutTextSize")) m_layoutTextSize = std::clamp(j["m_layoutTextSize"].get<float>(), 4.0f, 16.0f);
    // One-time reset of older saves to the hotbar look. 105 leaves a 4-unit gap past the touch "..." button.
    if (j.value("m_uiVersion", 0) < 3) {
        m_layout = LayoutHotbar;
        m_durabilityStyle = StyleBar;
        m_hotbarHalfWidth = 105.0f;
        m_hotbarBackground = true;
        m_armorRight = true;
        m_mainhandRight = true;
        m_offhandRight = false;
    }
    // Older builds saved the module as off by default; turn it on once.
    if (j.value("m_uiVersion", 0) < 4) setMasterEnabled(true);
    if (j.contains("m_gridSize")) m_gridSize = std::clamp(j["m_gridSize"].get<float>(), 1.0f, 100.0f);
    if (j.contains("m_gridGap")) m_gridGap = std::clamp(j["m_gridGap"].get<float>(), 0.0f, 100.0f);
    if (j.contains("m_snapThreshold")) m_snapThreshold = std::clamp(j["m_snapThreshold"].get<float>(), 1.0f, 100.0f);
    if (j.contains("m_snapToGrid")) m_snapToGrid = j["m_snapToGrid"].get<bool>();
    if (j.contains("m_snapToElements")) m_snapToElements = j["m_snapToElements"].get<bool>();
    if (j.contains("m_snapToScreenCenter")) m_snapToScreenCenter = j["m_snapToScreenCenter"].get<bool>();
}

void ArmorHudModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    std::lock_guard lock(m_configMutex);

    j["m_helmet"] = m_helmet;
    j["m_helmetDurability"] = m_helmetDurability;
    j["hudHelmetPosX"] = hudHelmetPosX;
    j["hudHelmetPosY"] = hudHelmetPosY;
    j["m_helmetSize"] = m_helmetSize;

    j["m_chestplate"] = m_chestplate;
    j["m_chestplateDurability"] = m_chestplateDurability;
    j["hudChestplatePosX"] = hudChestplatePosX;
    j["hudChestplatePosY"] = hudChestplatePosY;
    j["m_chestplateSize"] = m_chestplateSize;

    j["m_leggings"] = m_leggings;
    j["m_leggingsDurability"] = m_leggingsDurability;
    j["hudLeggingsPosX"] = hudLeggingsPosX;
    j["hudLeggingsPosY"] = hudLeggingsPosY;
    j["m_leggingsSize"] = m_leggingsSize;

    j["m_boots"] = m_boots;
    j["m_bootsDurability"] = m_bootsDurability;
    j["hudBootsPosX"] = hudBootsPosX;
    j["hudBootsPosY"] = hudBootsPosY;
    j["m_bootsSize"] = m_bootsSize;

    j["m_offhand"] = m_offhand;
    j["m_offhandDurability"] = m_offhandDurability;
    j["hudOffhandPosX"] = hudOffhandPosX;
    j["hudOffhandPosY"] = hudOffhandPosY;
    j["m_offhandSize"] = m_offhandSize;

    j["m_mainhand"] = m_mainhand;
    j["m_mainhandDurability"] = m_mainhandDurability;
    j["hudMainhandPosX"] = hudMainhandPosX;
    j["hudMainhandPosY"] = hudMainhandPosY;
    j["m_mainhandSize"] = m_mainhandSize;

    j["m_hotbarBackground"] = m_hotbarBackground;
    j["m_uiVersion"] = 4;
    j["m_showDamage"] = m_showDamage;
    j["m_showRemaining"] = m_showRemaining;
    j["m_showMaxDurability"] = m_showMaxDurability;
    j["m_showPercentage"] = m_showPercentage;
    j["m_durabilityTextSize"] = m_durabilityTextSize;
    j["m_durabilityTextPosition"] = std::to_string(m_durabilityTextPosition) + ",Right,Left,Below";
    j["m_durabilityTextGap"] = m_durabilityTextGap;
    j["m_textColor"] = m_textColor;
    j["m_layout"] = std::to_string(m_layout) + ",Free,Hotbar,Hotbar + Sides,Sides";
    j["m_durabilityStyle"] = std::to_string(m_durabilityStyle) + ",Bar,Number,Percent,Detailed";
    j["m_hideEmpty"] = m_hideEmpty;
    j["m_lowDurabilityIcon"] = m_lowDurabilityIcon;
    j["m_stackCount"] = m_stackCount;
    j["m_packTextures"] = m_packTextures;
    j["m_armorRight"] = m_armorRight;
    j["m_mainhandRight"] = m_mainhandRight;
    j["m_offhandRight"] = m_offhandRight;
    j["m_hotbarHalfWidth"] = m_hotbarHalfWidth;
    j["m_layoutTextSize"] = m_layoutTextSize;
    j["m_gridSize"] = m_gridSize;
    j["m_gridGap"] = m_gridGap;
    j["m_snapThreshold"] = m_snapThreshold;
    j["m_snapToGrid"] = m_snapToGrid;
    j["m_snapToElements"] = m_snapToElements;
    j["m_snapToScreenCenter"] = m_snapToScreenCenter;
}
