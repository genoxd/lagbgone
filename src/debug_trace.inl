// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the crash trace (`trace on|off`) ----
// Crash-persistent event trace: a ring in a file-backed mapping (lagbgone_trace.bin in the temp directory), so the
// last events before a crash can be read after the process is gone. 16 bytes an event.
struct TraceEvent {
    unsigned int sequence;
    unsigned short id, thread_id;
    unsigned int first, second;
};
struct TraceRing {
    unsigned int magic, count, sequence, pad;
    TraceEvent events[65536];
};
TraceRing* trace_ = nullptr;
// off unless a crash is being chased: one 16-byte event per hooked call, which costs time in every hook
extern "C" {
int lagb_trace_on = 0;
}
unsigned short current_hook_id_ = 0;
inline void trace(unsigned short id, unsigned int a, unsigned int b) {
    if (!current_hook_id_) {
        current_hook_id_ = static_cast<unsigned short>(id & 255);
    }
    if (!trace_ || !lagb_trace_on) {
        return;
    }
    unsigned int s = trace_->sequence++;
    TraceEvent& e = trace_->events[s & 65535];
    e.id = id;
    e.thread_id = static_cast<unsigned short>(GetCurrentThreadId());
    e.first = a;
    e.second = b;
    e.sequence = s + 1;
}
void trace_open() {
    char path[MAX_PATH + 32];
    DWORD n = GetTempPathA(MAX_PATH, path);
    if (!n || n > MAX_PATH) {
        return;
    }
    // Wine prefixes may lack the directories the variable names
    for (char* c = path + 3; *c; ++c) {
        if (*c == '\\') {
            *c = 0;
            CreateDirectoryA(path, nullptr);
            *c = '\\';
        }
    }
    // the user's temp directory: under the Wine prefix on Linux, %TEMP% on Windows
    std::strcat(path, "lagbgone_trace.bin");
    HANDLE f = CreateFileA(
        path,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    // under a sandboxed Wine the temp path can exist yet open with ERROR_PATH_NOT_FOUND; the drive root works there
    // (and is refused on Windows without rights, leaving the trace off)
    if (f == INVALID_HANDLE_VALUE) {
        std::strcpy(path, "C:\\lagbgone_trace.bin");
        f = CreateFileA(
            path,
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            return;
        }
    }
    HANDLE m = CreateFileMappingA(f, nullptr, PAGE_READWRITE, 0, sizeof(TraceRing), nullptr);
    if (m) {
        trace_ = static_cast<TraceRing*>(MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TraceRing)));
        CloseHandle(m);
    }
    CloseHandle(f);
    if (trace_) {
        trace_->magic = 0x4c414742u;
        trace_->count = 65536;
        trace_->sequence = 0;
    }
}
HRESULT __stdcall debug_create_vertex_shader_hook(
    IDirect3DDevice8* d, const DWORD* decl, const DWORD* fn, DWORD* handle, DWORD usage) {
    HookGuard hg_;
    trace(kDeviceSlotCreateVertexShader, reinterpret_cast<unsigned int>(decl), reinterpret_cast<unsigned int>(fn));
    HRESULT hr = LAGB_ORIGINAL(CreateVertexShaderFn, kDeviceSlotCreateVertexShader)(d, decl, fn, handle, usage);
    return hr;
}

namespace {
// the ring file exists only once `trace on` has been asked for
int lua_api_trace_on(lua_State* L) {
    bool on = lua_toboolean(L, 1) != 0;
    if (on && !trace_) {
        trace_open();
    }
    lagb_trace_on = on ? 1 : 0;
    lua_pushboolean(L, trace_ != nullptr);
    return 1;
}
}  // namespace
