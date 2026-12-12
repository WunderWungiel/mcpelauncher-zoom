#include <dlfcn.h>
#include <link.h>
#include <link.h>
#include <span>
#include <string>
#include "zoom.h"
#include "main.h"
#include "conf.h"
#include "imgui.h"
#include <libhat.hpp>
#include <span>
#include <cstddef>
#include <cstdio>

Zoom zoom;

using TryGetFOVFn = unsigned long (*)(void*);
constexpr size_t CameraAPI_tryGetFOV_slot = 7;

// Older games: find CameraAPI's vtable through its RTTI.
static TryGetFOVFn* findViaRtti(std::span<std::byte> text, std::span<std::byte> data) {
    auto name = hat::find_pattern(text, hat::object_to_signature("9CameraAPI")).get();
    if(!name) {
        return nullptr;
    }
    auto typeinfoName = hat::find_pattern(data, hat::object_to_signature(name)).get();
    if(!typeinfoName) {
        return nullptr;
    }
    auto typeinfo = typeinfoName - sizeof(void*);
    auto typeinfoRef = hat::find_pattern(data, hat::object_to_signature(typeinfo)).get();
    if(!typeinfoRef) {
        return nullptr;
    }
    return reinterpret_cast<TryGetFOVFn*>(typeinfoRef + sizeof(void*)) + CameraAPI_tryGetFOV_slot;
}

// 1.26.70 and newer ship without RTTI for CameraAPI: find tryGetFOV by its code,
// then the vtable slot that points to it. The signature matches 1.26.51 to 1.26.70.
static TryGetFOVFn* findViaSignature(std::span<std::byte> text, std::span<std::byte> data) {
    static constexpr auto sig = hat::compile_signature<
        "55 48 89 E5 41 57 41 56 53 50 49 89 FE 48 8B 7F 08 48 8B 07 FF 90 ? ? 00 00 48 85 C0 74 ? "
        "49 8B 7E 08 E8 ? ? ? ? 41 89 C7 49 8B 7E 08 48 8B 07 FF 90 ? ? 00 00 48 8B 98 ? ? 00 00 45 84 FF">();
    auto fn = hat::find_pattern(text, sig, hat::scan_alignment::X16).get();
    if(!fn) {
        return nullptr;
    }
    auto slot = hat::find_pattern(data, hat::object_to_signature(fn)).get();
    return reinterpret_cast<TryGetFOVFn*>(slot);
}

static TryGetFOVFn* findCameraAPI_tryGetFOV(std::span<std::byte> text, std::span<std::byte> data) {
    if(auto slot = findViaRtti(text, data)) {
        return slot;
    }
    return findViaSignature(text, data);
}

extern "C" [[gnu::visibility("default")]] void mod_preinit() {}

extern "C" [[gnu::visibility("default")]] void mod_init() {
    Conf::load();

    auto gw = dlopen("libmcpelauncher_gamewindow.so", 0);
    game_window_is_mouse_locked = (decltype(game_window_is_mouse_locked))dlsym(gw, "game_window_is_mouse_locked");
    game_window_get_primary_window = (decltype(game_window_get_primary_window))dlsym(gw, "game_window_get_primary_window");
    game_window_add_window_creation_callback = (decltype(game_window_add_window_creation_callback))dlsym(gw, "game_window_add_window_creation_callback");
    game_window_add_keyboard_callback = (decltype(game_window_add_keyboard_callback))dlsym(gw, "game_window_add_keyboard_callback");
    game_window_add_mouse_scroll_callback = (decltype(game_window_add_mouse_scroll_callback))dlsym(gw, "game_window_add_mouse_scroll_callback");

    auto mcLib = dlopen("libminecraftpe.so", 0);

    std::span<std::byte> range1, range2;

    auto callback = [&](const dl_phdr_info& info) {
        if(auto h = dlopen(info.dlpi_name, RTLD_NOLOAD); dlclose(h), h != mcLib)
            return 0;
        range1 = {reinterpret_cast<std::byte*>(info.dlpi_addr + info.dlpi_phdr[1].p_vaddr), info.dlpi_phdr[1].p_memsz};
        range2 = {reinterpret_cast<std::byte*>(info.dlpi_addr + info.dlpi_phdr[2].p_vaddr), info.dlpi_phdr[2].p_memsz};
        return 1;
    };

    dl_iterate_phdr(
        [](dl_phdr_info* info, size_t, void* data) {
            return (*static_cast<decltype(callback)*>(data))(*info);
        },
        &callback);

    auto CameraAPI_tryGetFOV = findCameraAPI_tryGetFOV(range1, range2);
    if(!CameraAPI_tryGetFOV) {
        printf("[zoom] CameraAPI::tryGetFOV not found, zoom disabled\n");
    } else {
        CameraAPI_tryGetFOV_orig = *CameraAPI_tryGetFOV;

        *CameraAPI_tryGetFOV = [](void* t) -> unsigned long {
            return zoom.CameraAPI_tryGetFOV(t);
        };
    }

    initImgui();
    game_window_add_window_creation_callback(NULL, [](void* user) {
        game_window_add_keyboard_callback(game_window_get_primary_window(), NULL, [](void* user, int keyCode, int action) -> bool {
            if(Conf::changingKey) {
                if(action == 0) {
                    Conf::zoomKey = keyCode;
                    showKeyWindow();
                }
                return true;
            }
            if(action != 1) {
                zoom.onKeyboard(keyCode, action);
            }
            return false;
        });
        game_window_add_mouse_scroll_callback(game_window_get_primary_window(), NULL, [](void* user, double x, double y, double dx, double dy) -> bool {
            return zoom.onMouseScroll(dy);
        });
    });
}
