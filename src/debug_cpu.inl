// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the hook-time accounting (`cpu on|off`) ----
extern "C" {
unsigned long long lagb_hook_cyc[kDebugHookIds] = {};  // every hook's cycles, by its trace id
unsigned long long lagb_cpu[kDebugCpuPositions] = {};
// the accounting reads the timestamp counter twice a hook: only while measuring
int lagb_cpu_on = 0;
}
inline unsigned long long time_stamp_counter() {
    return lagb_cpu_on ? __rdtsc() : 0;
}
inline void debug_hook_account_begin(DebugHookAccount& account) {
    account.outer_id = current_hook_id_;
    current_hook_id_ = 0;
    account.start = time_stamp_counter();
}
inline void debug_hook_account_end(const DebugHookAccount& account) {
    if (lagb_cpu_on) {
        lagb_hook_cyc[current_hook_id_] += time_stamp_counter() - account.start;
    }
    current_hook_id_ = account.outer_id;
}
void debug_cpu_count_frame() {
    static unsigned long long last_present = 0;
    const unsigned long long now = time_stamp_counter();
    if (last_present) {
        lagb_cpu[kDebugCpuFrameCycles] += now - last_present;
        ++lagb_cpu[kDebugCpuFrames];
    }
    last_present = now;
}

namespace {
int lua_api_cpu(lua_State* L) {
    lagb_cpu_on = lua_toboolean(L, 1) ? 1 : 0;
    lua_pushboolean(L, true);
    return 1;
}
}  // namespace
