#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

namespace bedrocktools::core::uirender {

// Reads ScreenView -> VisualTree -> root control -> name. The offsets differ between
// game builds, so they are discovered at runtime and every read is fault-safe.
class ScreenNameReader {
public:
    std::string read(const void* view) {
        const auto base = reinterpret_cast<std::uintptr_t>(view);
        if (m_found) {
            std::string name = at(base, m_tree, m_name);
            if (!name.empty()) return name;
        }
        for (std::size_t tree = 0x10; tree <= 0x100; tree += 8) {
            for (std::size_t name = 0x10; name <= 0x60; name += 8) {
                std::string found = at(base, tree, name);
                if (found.empty()) continue;
                m_tree = tree;
                m_name = name;
                m_found = true;
                return found;
            }
        }
        return {};
    }

private:
    static bool copy(std::uintptr_t address, void* out, std::size_t size) {
        address &= 0x00FFFFFFFFFFFFFFULL;  // strip the pointer tag
        if (address < 0x10000) return false;
        iovec local{out, size};
        iovec remote{reinterpret_cast<void*>(address), size};
        return syscall(SYS_process_vm_readv, getpid(), &local, 1, &remote, 1, 0) == static_cast<long>(size);
    }

    static std::string at(std::uintptr_t view, std::size_t treeOffset, std::size_t nameOffset) {
        std::uintptr_t tree = 0, root = 0;
        if (!copy(view + treeOffset, &tree, sizeof(tree)) || !copy(tree + 8, &root, sizeof(root))) return {};

        // libc++ std::string: inline when the low bit of byte 0 is clear.
        unsigned char raw[24]{};
        if (!copy(root + nameOffset, raw, sizeof(raw))) return {};
        char text[64]{};
        std::size_t length = 0;
        if (raw[0] & 1) {
            std::uintptr_t data = 0;
            std::memcpy(&length, raw + 8, sizeof(length));
            std::memcpy(&data, raw + 16, sizeof(data));
            if (length >= sizeof(text) || !copy(data, text, length)) return {};
        } else {
            length = raw[0] >> 1;
            if (length > 22) return {};
            std::memcpy(text, raw + 1, length);
        }
        const std::string name(text, length);
        const bool isScreen = name.size() > 7 && name.compare(name.size() - 7, 7, "_screen") == 0;
        return isScreen ? name : std::string{};
    }

    std::size_t m_tree = 0;
    std::size_t m_name = 0;
    bool m_found = false;
};

}
