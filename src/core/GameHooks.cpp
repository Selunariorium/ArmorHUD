#include "GameHooks.hpp"
#include "core/memory/Hooks.hpp"

#include <bedrocktools/memory/Signatures.hpp>
#include <bedrocktools/sdk/Memory.hpp>
#include <bedrocktools/sdk/offsets/Core.hpp>

#include <EGL/egl.h>
#include <array>
#include <atomic>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

// Client-update hook adapted from BedrockTools (MIT, see LICENSE-BedrockTools).
namespace bedrocktools::core::gamehooks {
namespace {

using memory::SignatureId;
using ClientInstanceUpdateFn = bool (*)(void*, bool, bool);
using SwapBuffersFn = EGLBoolean (*)(EGLDisplay, EGLSurface);

std::atomic<void*> currentClientInstance{nullptr};
ClientInstanceUpdateFn clientUpdateOriginal = nullptr;
ClientInstanceUpdateFn* clientUpdateSlot = nullptr;
SwapBuffersFn swapBuffersOriginal = nullptr;
FrameCallback frameCallback = nullptr;
bool clientHooked = false;
bool frameHooked = false;

bool clientUpdateDetour(void* client, bool first, bool second) {
    if (client) currentClientInstance.store(client, std::memory_order_release);
    return clientUpdateOriginal(client, first, second);
}

EGLBoolean swapBuffersDetour(EGLDisplay display, EGLSurface surface) {
    if (frameCallback && eglGetCurrentContext() != EGL_NO_CONTEXT) frameCallback();
    return swapBuffersOriginal ? swapBuffersOriginal(display, surface) : EGL_FALSE;
}

bool replaceClientUpdateSlot(ClientInstanceUpdateFn* slot, ClientInstanceUpdateFn expected,
                             ClientInstanceUpdateFn replacement) {
    const long pageSize = sysconf(_SC_PAGESIZE);
    if (pageSize <= 0) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(slot);
    const auto page = address - address % static_cast<std::uintptr_t>(pageSize);
    auto* mapping = reinterpret_cast<void*>(page);
    if (mprotect(mapping, pageSize, PROT_READ | PROT_WRITE) != 0) return false;
    const bool changed = __atomic_compare_exchange_n(slot, &expected, replacement, false,
                                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    if (mprotect(mapping, pageSize, PROT_READ) == 0) return changed;
    if (changed) {
        __atomic_compare_exchange_n(slot, &replacement, expected, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
    mprotect(mapping, pageSize, PROT_READ);
    return false;
}

bool hookClientUpdate() {
    if (clientUpdateSlot) return true;
    const auto vtable = sdk::resolveArm64Address(memory::resolve(SignatureId::ClientInstanceVtableAddress));
    const auto address = memory::resolve(SignatureId::ClientInstanceUpdate);
    if (!vtable || !address) return false;
    const auto slotAddress = vtable + sdk::offsets::ClientInstance::UpdateSlot * sizeof(ClientInstanceUpdateFn);
    Dl_info game{};
    if (!dladdr(reinterpret_cast<const void*>(address), &game)) return false;
    std::array binding{reinterpret_cast<std::uintptr_t>(game.dli_fbase), slotAddress};
    const bool inRelro = dl_iterate_phdr([](dl_phdr_info* info, std::size_t, void* data) {
        const auto& [base, slot] = *static_cast<const decltype(binding)*>(data);
        if (info->dlpi_addr != base) return 0;
        for (std::size_t index = 0; index < info->dlpi_phnum; ++index) {
            const auto& header = info->dlpi_phdr[index];
            const auto start = base + header.p_vaddr;
            if (header.p_type == PT_GNU_RELRO && header.p_memsz >= sizeof(ClientInstanceUpdateFn) &&
                slot >= start && slot - start <= header.p_memsz - sizeof(ClientInstanceUpdateFn)) return 1;
        }
        return 0;
    }, &binding) != 0;
    if (!inRelro || slotAddress % alignof(ClientInstanceUpdateFn)) return false;
    auto* slot = reinterpret_cast<ClientInstanceUpdateFn*>(slotAddress);
    clientUpdateOriginal = reinterpret_cast<ClientInstanceUpdateFn>(address);
    if (!replaceClientUpdateSlot(slot, clientUpdateOriginal, clientUpdateDetour)) return false;
    clientUpdateSlot = slot;
    return true;
}

bool hookClientFallback() {
    const auto address = memory::resolve(SignatureId::ClientInstanceUpdate);
    return address && hooks::install(reinterpret_cast<void*>(address), reinterpret_cast<void*>(clientUpdateDetour),
                                     reinterpret_cast<void**>(&clientUpdateOriginal));
}

bool hookFrame() {
    auto egl = hooks::openLibrary("libEGL.so");
    if (!egl) return false;
    const auto address = hooks::symbol(egl, "eglSwapBuffers");
    const bool hooked = address && hooks::install(reinterpret_cast<void*>(address),
        reinterpret_cast<void*>(swapBuffersDetour), reinterpret_cast<void**>(&swapBuffersOriginal));
    hooks::closeLibrary(egl);
    return hooked;
}

}

bool install(FrameCallback onFrame) {
    frameCallback = onFrame;
    if (!clientHooked) clientHooked = hookClientUpdate() || hookClientFallback();
    if (!frameHooked) frameHooked = hookFrame();
    return clientHooked && frameHooked;
}

void* clientInstance() {
    return currentClientInstance.load(std::memory_order_acquire);
}

}
