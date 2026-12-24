#pragma once

#include <string>

namespace bedrocktools::core {

class Runtime {
public:
    static Runtime& get() {
        static Runtime runtime;
        return runtime;
    }
    void setModId(std::string id) { m_modId = std::move(id); }
    const std::string& modId() const noexcept { return m_modId; }

private:
    std::string m_modId;
};

}
