// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- count-only mode (`hooks count`) ----
// Count-only mode: every device hook removed, and one hook on Present that does nothing but count frames, so the
// reader can measure the client as it runs without the addon (`hooks count`); `hooks on` puts everything back. Every
// install of the full hooks undoes count-only mode first, so the saved originals never hold the counter: a counter
// saved as Present's original would be wrapped in itself by the next `hooks count`, and the client would spin in its
// own Present.
namespace {
void* present_count_original_ = nullptr;
bool count_only_ = false;
// The feature was on when the device hooks were taken out: it is turned on again when they return.
bool restore_cursor_feature_ = false;
HRESULT __stdcall h_PresentCount(IDirect3DDevice8* d, const RECT* a, const RECT* b, HWND c, const RGNDATA* e) {
    HookGuard hg_;
    ++lagb_dev.present;
    send_frame_cursor();
    PresentFn orig = reinterpret_cast<PresentFn>(present_count_original_);
    if (lagb_teardown_req && !lagb_teardown_done) {
        teardown_now();
    }
    return orig(d, a, b, c, e);
}
}  // namespace

bool debug_count_only_on() {
    return count_only_;
}
bool debug_count_only_undo() {
    if (!count_only_) {
        return true;
    }
    DWORD old;
    if (
        !device_table_
            || !present_count_original_
            || !VirtualProtect(device_table_, 96 * sizeof(void*), PAGE_READWRITE, &old)) {
        return false;
    }
    bool ours = device_table_[kDeviceSlotPresent] == reinterpret_cast<void*>(&h_PresentCount);
    if (ours) {
        device_table_[kDeviceSlotPresent] = present_count_original_;
    }
    DWORD ig;
    VirtualProtect(device_table_, 96 * sizeof(void*), old, &ig);
    // a foreign hook over the counter keeps count-only mode on record: the full hooks must not bury it
    if (!ours) {
        return false;
    }
    // present_count_original_ stays: a Present already inside the counter still has to reach the real one
    count_only_ = false;
    return true;
}
void debug_count_only_cursor_back() {
    if (restore_cursor_feature_) {
        restore_cursor_feature_ = false;
        set_cursor_feature(true);
    }
}

namespace {
int lua_api_hooks_mode(lua_State* L) {  // 'count': count-only; anything else: the full hooks back
    const char* m = lua_tostring(L, 1);
    bool count = m && std::strcmp(m, "count") == 0;
    if (lagb_teardown_done) {
        lua_pushboolean(L, false);
        return 1;
    }
    if (count) {
        if (!count_only_) {
            restore_cursor_feature_ = lagb_cursor_on != 0;
            set_cursor_feature(false);
            device_hooks_unhook();
            device_hooks_release();
            if (device_table_) {
                DWORD old;
                if (VirtualProtect(device_table_, 96 * sizeof(void*), PAGE_READWRITE, &old)) {
                    void* cur = device_table_[kDeviceSlotPresent];
                    if (cur != reinterpret_cast<void*>(&h_PresentCount)) {
                        present_count_original_ = cur;
                        device_table_[kDeviceSlotPresent] = reinterpret_cast<void*>(&h_PresentCount);
                        count_only_ = true;
                    }
                    DWORD ig;
                    VirtualProtect(device_table_, 96 * sizeof(void*), old, &ig);
                }
            }
        }
    } else if (count_only_) {
        debug_count_only_undo();
        device_hooks_install();
        debug_count_only_cursor_back();
    }
    lua_pushboolean(L, true);
    return 1;
}
}  // namespace
