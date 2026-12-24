#pragma once

#include "../Module.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class ArmorHudModule : public Module {
public:
    ArmorHudModule();
    ~ArmorHudModule() override;

    void onInit() override;
    void onDisable() override;
    void onFrame() override;
    void onMenuRegistered() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

    void renderNative(void* context, void* client);

private:
    struct SlotConfig {
        bool enabled;
        bool durability;
        float x;
        float y;
        float size;
    };

    struct Label {
        float x;
        float y;
        float align;
        float size;
        std::uint32_t color;
        std::string text;
    };

    struct ConfigSnapshot {
        std::array<SlotConfig, 6> slots;
        bool hotbarBackground;
        bool showDamage;
        bool showRemaining;
        bool showMaxDurability;
        bool showPercentage;
        float durabilityTextSize;
        int durabilityTextPosition;
        float durabilityTextGap;
        std::uint32_t textColor;
        float gridSize;
        float gridGap;
        float snapThreshold;
        std::uint32_t snapFlags;
        int layout;
        int durabilityStyle;
        bool hideEmpty;
        bool lowDurabilityIcon;
        bool stackCount;
        bool packTextures;
        bool armorRight;
        bool mainhandRight;
        bool offhandRight;
        float hotbarHalfWidth;
        float layoutTextSize;
    };

    ConfigSnapshot snapshotConfig() const;
    void clearRuntime();
    void submitEditorElements(const ConfigSnapshot& config);

    mutable std::mutex m_configMutex;
    mutable std::mutex m_labelMutex;
    std::vector<Label> m_labels;

    bool m_helmet = true;
    bool m_helmetDurability = true;
    float hudHelmetPosX = 24.0f;
    float hudHelmetPosY = 80.0f;
    float m_helmetSize = 48.0f;

    bool m_chestplate = true;
    bool m_chestplateDurability = true;
    float hudChestplatePosX = 24.0f;
    float hudChestplatePosY = 152.0f;
    float m_chestplateSize = 48.0f;

    bool m_leggings = true;
    bool m_leggingsDurability = true;
    float hudLeggingsPosX = 24.0f;
    float hudLeggingsPosY = 224.0f;
    float m_leggingsSize = 48.0f;

    bool m_boots = true;
    bool m_bootsDurability = true;
    float hudBootsPosX = 24.0f;
    float hudBootsPosY = 296.0f;
    float m_bootsSize = 48.0f;

    bool m_offhand = true;
    bool m_offhandDurability = true;
    float hudOffhandPosX = 24.0f;
    float hudOffhandPosY = 368.0f;
    float m_offhandSize = 48.0f;

    bool m_mainhand = true;
    bool m_mainhandDurability = true;
    float hudMainhandPosX = 24.0f;
    float hudMainhandPosY = 440.0f;
    float m_mainhandSize = 48.0f;

    bool m_hotbarBackground = true;
    bool m_showDamage = true;
    bool m_showRemaining = true;
    bool m_showMaxDurability = true;
    bool m_showPercentage = true;
    float m_durabilityTextSize = 14.0f;
    int m_durabilityTextPosition = 0;
    float m_durabilityTextGap = 4.0f;
    std::string m_textColor = "#FFFFFF";
    // 0 Free, 1 Hotbar, 2 Hotbar + Sides, 3 Sides
    int m_layout = 1;
    // 0 Bar, 1 Number, 2 Percentage, 3 Detailed
    int m_durabilityStyle = 0;
    bool m_hideEmpty = false;
    bool m_lowDurabilityIcon = true;
    bool m_stackCount = true;
    bool m_packTextures = true;
    bool m_armorRight = true;
    bool m_mainhandRight = true;
    bool m_offhandRight = false;
    float m_hotbarHalfWidth = 105.0f;
    float m_layoutTextSize = 6.0f;
    float m_gridSize = 16.0f;
    float m_gridGap = 4.0f;
    float m_snapThreshold = 12.0f;
    bool m_snapToGrid = true;
    bool m_snapToElements = true;
    bool m_snapToScreenCenter = true;
};
