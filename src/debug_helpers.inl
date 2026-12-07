// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.

const int kDebugRuns = 600;  // runs recorded per frame
const int kDebugImages = 12;  // of them, the runs whose pictures are written (the first ones)
const int kDebugMargin = 64;  // frame pixels kept around the capture box

struct DebugFan {
    std::uint8_t fan_bytes[144];
    float world[16], view[16], projection[16];
    DWORD render_states[16], stage0_states[16], stage1_states[4], zbias;
};

char debug_prefix_[200], debug_base_[240];  // the command's prefix; the frame being recorded: <prefix>_f<n>
char debug_status_[240] = "nothing recorded";
// this frame holds a haze capture; it is one to record
bool debug_armed_ = false, debug_frame_haze_ = false, debug_frame_record_ = false;
int debug_skip_ = 0, debug_every_ = 1, debug_count_ = 0, debug_ordinal_ = 0, debug_recorded_ = 0;
FILE* debug_log_ = nullptr;
// the last 112-byte lock: a capture quad's four vertices
std::uint8_t debug_lock_quad_[112];
bool debug_lock_quad_ok_ = false;
bool debug_run_open_ = false, debug_fan_draw_ = false, debug_fan_ok_ = false;
int debug_run_ = -1, debug_steps_ = 0;
std::uint8_t debug_quad_[112];
RECT debug_crop_;
DebugFan debug_fan_;
IDirect3DSurface8* debug_depth_ = nullptr;  // the frame's depth surface, as it was bound for the run's fans
bool debug_pair_ = false, debug_no_draw_ = false;  // the armed command is hazepair; with `nodraw`
IDirect3DSurface8* debug_start_ = nullptr;  // hazepair: the run's START as read, kept to be put back
const char* debug_why_ = nullptr;  // hazepair: why the pass cannot draw the run (null: it can)
bool debug_held_ = false;  // hazepair: haze_commit took the run (haze_ holds the frame's surfaces)
// hazepair, at the run's first capture: its vertex format is the client's capture format; how it samples the frame
bool debug_capture_fvf_ = false;
DWORD debug_sample_[4] = {};
// hazepair: lagb_fx3[1], the effects layer's composites, at the run's first capture, plus the ones since onto another
// target
unsigned debug_composites_ = 0;

LARGE_INTEGER debug_last_present_;
bool debug_last_ok_ = false;
double debug_frame_sum_ = 0, debug_frame_max_ = 0;
unsigned debug_frame_count_ = 0;
// since the last `debug frames`: times the pass made its targets, and the slowest frame in which it did
unsigned debug_made_count_ = 0;
bool debug_made_now_ = false;
double debug_made_max_ = 0;
bool debug_haze_frame_ = false;  // the client made a haze capture this frame
unsigned debug_frame_quads_ = 0;  // its haze captures this frame
// `debug grab N`: haze frames to go until the frame is written (C:\\lagbgone_frame.bmp)
int debug_grab_in_ = 0;
// The frames with a haze since the last `debug frames`, split into bursts: a burst ends when no frame has had a haze
// for kDebugBurstGap seconds. One cast's haze is one burst (or a few); haze from anything else shows as one more.
// at: seconds from the reset to the burst's first frame
struct DebugBurst {
    double at, sum, max;
    unsigned count;
};
const double kDebugBurstGap = 1.0;
DebugBurst debug_burst_[6] = {};
int debug_burst_count_ = 0;
double debug_since_reset_ = 0, debug_since_haze_ = 1e9;
// The client can have a slow frame of its own at intervals, with nothing drawn. How long ago the last one was, among
// the frames with no haze for a second, so a cast can be timed to start right after one.
const double kDebugIdleSlow = 0.008;
double debug_since_idle_slow_ = 1e9;
// `debug slowlog`: every such slow frame since the last call, with the clock time, its length, and the parts of it the
// engine's own counters cover, written to C:\lagb_haze\slowlog.txt as `<unix ms> <frame ms> <ms in the real Present>
// <ms in the other driver calls> <ms inside all of our hooks, those included> <ms in the client's GetKeyNameText calls>
// <their number> <how many the cache answered> <ms of the longest stretch between two of our hooks> <id of the hook
// before it> <after it> <its place> <of how many hook calls> <PlayOnline jobs active> <frames with one since the last
// slow frame>`, after one line for the other frames.
// The longest stretch of the render thread between two of our hooks in the frame so far (the client's own code, or
// anything else that is not ours), with the trace ids of the hook before and the hook after it, and its place among the
// frame's hooks. The call chains at the frame's second and third hook calls, read off the stack: every stack word that
// points just past a call instruction inside FFXiMain.dll or Windower's Hook.dll (a scan, so stale words can appear
// among them). `debug sites <offset in FFXiMain.dll, hex> <bytes, hex>`: times the calls a client function makes. Every
// `call rel32` in the range whose target is a 16-byte-aligned address inside FFXiMain.dll is pointed at a thunk of ours
// that notes the moment and the site and jumps on to the real target (the callee sees the stack as the client left it).
// The notes of the stretch between the frame's second and third hook calls are kept for the longest such stretch;
// `debug slowlog` writes them. `debug sites off` and the unload put the calls back. Calls in the range that already
// leave the game's image (another module's patch, ours included) are listed and left alone.
// at: the call's rel32
struct DebugSite {
    std::uint8_t* at;
    std::int32_t original_relative;
    unsigned target, offset;
};
DebugSite debug_site_[128];
int debug_site_entries_ = 0;
std::uint8_t* debug_site_page_ = nullptr;
std::size_t debug_site_used_ = 0;
unsigned debug_site_count_[128] = {}, debug_site_count_slow_[128] = {};
struct DebugSiteHit {
    unsigned long long time_stamp;
    unsigned short site;
};
DebugSiteHit debug_site_hit_[512], debug_site_slow_[512];
int debug_site_hit_count_ = 0, debug_site_slow_count_ = 0;
unsigned long long debug_site_slow_gap_out_ = 0;
// 1: add the range, 2: put every call back; done at the frame's end, when the client is in none of them
unsigned debug_site_requested_[2] = {};
int debug_site_requested_kind_ = 0;
unsigned debug_site_foreign_[32][2] = {};
int debug_site_foreign_count_ = 0;
void __cdecl debug_site_note(int n) {
    EntryGuard guard;  // the client's sites call it on whatever thread runs them
    if (GetCurrentThreadId() != lagb_render_tid) {
        return;
    }
    if (n >= 0 && n < 128) {
        ++debug_site_count_[n];
    }
    if (debug_site_hit_count_ < 512) {
        debug_site_hit_[debug_site_hit_count_++] = { __rdtsc(), static_cast<unsigned short>(n) };
    }
}
void debug_sites_add(unsigned off, unsigned size) {
    HMODULE m = GetModuleHandleA("FFXiMain.dll");
    MODULEINFO mi = {};
    if (!m || !GetModuleInformation(GetCurrentProcess(), m, &mi, sizeof(mi)) || off + size > mi.SizeOfImage) {
        return;
    }
    const unsigned lo = static_cast<unsigned>(
        reinterpret_cast<std::uintptr_t>(mi.lpBaseOfDll)), hi = lo + mi.SizeOfImage;
    // never freed: a thread may be inside a thunk
    if (!debug_site_page_) {
        debug_site_page_ = static_cast<std::uint8_t*>(
            VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    }
    if (!debug_site_page_) {
        return;
    }
    std::uint8_t* base = reinterpret_cast<std::uint8_t*>(static_cast<std::uintptr_t>(lo));
    for (std::uint8_t* p = base + off; p + 5 <= base + off + size; ++p) {
        if (*p != 0xE8) {
            continue;
        }
        std::int32_t rel;
        std::memcpy(&rel, p + 1, 4);
        const unsigned tgt = static_cast<unsigned>(
            reinterpret_cast<std::uintptr_t>(p + 5)) + static_cast<unsigned>(rel);
        if (tgt >= lo + 0x1000 && tgt < hi && !(tgt & 15)) {
            if (debug_site_entries_ >= 128 || debug_site_used_ + 24 > 8192) {
                break;
            }
            std::uint8_t* t = debug_site_page_ + debug_site_used_;
            std::uint8_t* q = t;
            const std::int32_t n = debug_site_entries_;
            // pushad; pushfd; push n
            *q++ = 0x60;
            *q++ = 0x9C;
            *q++ = 0x68;
            std::memcpy(q, &n, 4);
            q += 4;
            // call debug_site_note
            *q++ = 0xE8;
            std::int32_t r = static_cast<std::int32_t>(
                reinterpret_cast<std::uintptr_t>(&debug_site_note) - reinterpret_cast<std::uintptr_t>(q + 4));
            std::memcpy(q, &r, 4);
            q += 4;
            // add esp, 4; popfd; popad
            *q++ = 0x83;
            *q++ = 0xC4;
            *q++ = 0x04;
            *q++ = 0x9D;
            *q++ = 0x61;
            // jmp target
            *q++ = 0xE9;
            r = static_cast<std::int32_t>(tgt - static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(q + 4)));
            std::memcpy(q, &r, 4);
            q += 4;
            FlushInstructionCache(GetCurrentProcess(), t, 24);
            debug_site_used_ += 24;
            const std::int32_t to = static_cast<std::int32_t>(
                reinterpret_cast<std::uintptr_t>(t) - reinterpret_cast<std::uintptr_t>(p + 5));
            if (write_code(p + 1, reinterpret_cast<const std::uint8_t*>(&to), 4)) {
                debug_site_[debug_site_entries_++] = { p + 1, rel, tgt - lo, static_cast<unsigned>(p - base) };
            }
            p += 4;
        } else if (debug_site_foreign_count_ < 32) {
            MEMORY_BASIC_INFORMATION bi = {};
            if (
                VirtualQuery(reinterpret_cast<LPCVOID>(static_cast<std::uintptr_t>(tgt)), &bi, sizeof(bi))
                    && bi.State == MEM_COMMIT
                    && (
                        bi.Protect & (
                            PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
                    && !(tgt >= lo && tgt < hi)) {
                debug_site_foreign_[debug_site_foreign_count_][0] = static_cast<unsigned>(p - base);
                debug_site_foreign_[debug_site_foreign_count_++][1] = tgt;
            }
        }
    }
}
// `debug recv on|off`: times the client's own recvfrom (the import slot of FFXiMain.dll is pointed at a wrapper; `off`
// and the unload put it back). A call over 1 ms is kept with what the kernel says the calling thread did meanwhile,
// read from /proc/thread-self through Wine: its time on the CPU, its time waiting for a CPU, its user and system time
// (in 10 ms ticks) and how often it gave the CPU up or lost it. `debug slowlog` writes the kept calls.
typedef int (WINAPI* DebugReceiveFn)(UINT_PTR, char*, int, int, void*, int*);
DebugReceiveFn debug_receive_original_ = nullptr;
void** debug_receive_slot_[4] = {};
int debug_receive_slots_ = 0;
HANDLE debug_process_[3] = { INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE };
bool debug_process_tried_ = false;
struct DebugProcess {
    unsigned long long run, wait, slices, user_time, system_time, voluntary_switches, involuntary_switches;
};
struct DebugReceive {
    unsigned long long when;
    float ms;
    int result, error;
    DebugProcess process_during_call;
};
DebugReceive debug_receive_log_[128];
int debug_receive_log_count_ = 0;
unsigned long long debug_receive_calls_ = 0;
int debug_process_ok_ = 0;
bool debug_process_read(DebugProcess* p) {
    static const char* kFiles[3] = { "schedstat", "stat", "status" };
    if (!debug_process_tried_) {
        debug_process_tried_ = true;
        for (int k = 0; k < 3; ++k) {
            char path[96];
            snprintf(path, sizeof(path), "\\\\?\\unix\\proc\\thread-self\\%s", kFiles[k]);
            debug_process_[k] = CreateFileA(
                path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (debug_process_[k] == INVALID_HANDLE_VALUE) {
                snprintf(path, sizeof(path), "Z:\\proc\\thread-self\\%s", kFiles[k]);
                debug_process_[k] = CreateFileA(
                    path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            }
            if (debug_process_[k] != INVALID_HANDLE_VALUE) {
                ++debug_process_ok_;
            }
        }
    }
    *p = {};
    char buf[2048];
    DWORD got = 0;
    if (debug_process_[0] != INVALID_HANDLE_VALUE) {
        SetFilePointer(debug_process_[0], 0, nullptr, FILE_BEGIN);
        if (ReadFile(debug_process_[0], buf, sizeof(buf) - 1, &got, nullptr)) {
            buf[got] = 0;
            sscanf(buf, "%llu %llu %llu", &p->run, &p->wait, &p->slices);
        }
    }
    // the fields after the name: utime is the 14th, stime the 15th
    if (debug_process_[1] != INVALID_HANDLE_VALUE) {
        SetFilePointer(debug_process_[1], 0, nullptr, FILE_BEGIN);
        if (ReadFile(debug_process_[1], buf, sizeof(buf) - 1, &got, nullptr)) {
            buf[got] = 0;
            const char* q = std::strrchr(buf, ')');
            if (q) {
                int field = 2;
                for (++q; *q && field < 14; ++q) {
                    if (*q == ' ') {
                        ++field;
                    }
                }
                sscanf(q, "%llu %llu", &p->user_time, &p->system_time);
            }
        }
    }
    if (debug_process_[2] != INVALID_HANDLE_VALUE) {
        SetFilePointer(debug_process_[2], 0, nullptr, FILE_BEGIN);
        if (ReadFile(debug_process_[2], buf, sizeof(buf) - 1, &got, nullptr)) {
            buf[got] = 0;
            const char* v = std::strstr(buf, "voluntary_ctxt_switches:");
            const char* iv = std::strstr(buf, "nonvoluntary_ctxt_switches:");
            if (v) {
                sscanf(v + 24, "%llu", &p->voluntary_switches);
            }
            if (iv) {
                sscanf(iv + 27, "%llu", &p->involuntary_switches);
            }
        }
    }
    return debug_process_ok_ > 0;
}
int WINAPI debug_recvfrom(UINT_PTR s, char* buf, int len, int flags, void* from, int* fromlen) {
    EntryGuard guard;  // an import hook: whatever thread receives enters it
    if (GetCurrentThreadId() != lagb_render_tid) {
        return debug_receive_original_(s, buf, len, flags, from, fromlen);
    }
    DebugProcess a;
    debug_process_read(&a);
    ++debug_receive_calls_;
    LARGE_INTEGER q0, q1, qf;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&q0);
    const int r = debug_receive_original_(s, buf, len, flags, from, fromlen);
    QueryPerformanceCounter(&q1);
    const int err = r < 0 ? static_cast<int>(GetLastError()) : 0;
    const double ms = static_cast<double>(q1.QuadPart - q0.QuadPart) / static_cast<double>(qf.QuadPart) * 1e3;
    if (ms > 1.0 && debug_receive_log_count_ < 128) {
        DebugProcess b;
        debug_process_read(&b);
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        debug_receive_log_[debug_receive_log_count_++] = {
            (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime,
            static_cast<float>(ms),
            r,
            err,
            {
                b.run - a.run,
                b.wait - a.wait,
                b.slices - a.slices,
                b.user_time - a.user_time,
                b.system_time - a.system_time,
                b.voluntary_switches - a.voluntary_switches,
                b.involuntary_switches - a.involuntary_switches
            }
        };
        SetLastError(static_cast<DWORD>(err));
    }
    return r;
}
void debug_receive_set(bool on) {
    if (!on) {
        for (int i = 0; i < debug_receive_slots_; ++i) {
            DWORD old;
            if (VirtualProtect(debug_receive_slot_[i], sizeof(void*), PAGE_READWRITE, &old)) {
                *debug_receive_slot_[i] = reinterpret_cast<void*>(debug_receive_original_);
                DWORD ig;
                VirtualProtect(debug_receive_slot_[i], sizeof(void*), old, &ig);
            }
        }
        debug_receive_slots_ = 0;
        return;
    }
    if (debug_receive_slots_) {
        return;
    }
    void* real[2] = { nullptr, nullptr };
    const char* dlls[2] = { "ws2_32.dll", "wsock32.dll" };
    for (int k = 0; k < 2; ++k) {
        HMODULE m = GetModuleHandleA(dlls[k]);
        if (m) {
            real[k] = reinterpret_cast<void*>(GetProcAddress(m, "recvfrom"));
        }
    }
    HMODULE mod = GetModuleHandleA("FFXiMain.dll");
    if (!mod) {
        return;
    }
    const std::uint8_t* base = reinterpret_cast<const std::uint8_t*>(mod);
    const IMAGE_NT_HEADERS32* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) {
        return;
    }
    for (
        const IMAGE_IMPORT_DESCRIPTOR* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
        d->Name;
        ++d) {
        void** thunks = reinterpret_cast<void**>(const_cast<std::uint8_t*>(base) + d->FirstThunk);
        for (int i = 0; thunks[i]; ++i) {
            if ((thunks[i] == real[0] && real[0]) || (thunks[i] == real[1] && real[1])) {
                if (debug_receive_slots_ >= 4) {
                    break;
                }
                if (!debug_receive_original_) {
                    debug_receive_original_ = reinterpret_cast<DebugReceiveFn>(thunks[i]);
                }
                DWORD old;
                if (VirtualProtect(&thunks[i], sizeof(void*), PAGE_READWRITE, &old)) {
                    thunks[i] = reinterpret_cast<void*>(&debug_recvfrom);
                    DWORD ig;
                    VirtualProtect(&thunks[i], sizeof(void*), old, &ig);
                    debug_receive_slot_[debug_receive_slots_++] = &thunks[i];
                }
            }
        }
    }
}
// Between the frame's second and third hook calls (where the slow frame loses its time): every entry into one of our
// hooks on a client function, as cycles since the second call returned and where it returns to; and every frame whose
// stretch there is over 0.4 ms, with the clock time (this works under a frame cap too, where the frame's own length
// says nothing).
struct DebugMark {
    unsigned long long at, out;
    unsigned return_address;
    int depth;
};
DebugMark debug_mark_[48], debug_mark_slow_[48];
int debug_mark_count_ = 0, debug_mark_slow_count_ = 0, debug_mark_depth_ = 0, debug_mark_open_[8] = {};
unsigned long long debug_mark_slow_gap_ = 0;
struct DebugStretch {
    unsigned long long when;
    float ms;
};
DebugStretch debug_stretch_[256];
int debug_stretch_count_ = 0;
unsigned debug_chain_[2][24] = {}, debug_chain_slow_[2][24] = {};
bool debug_chain_have_ = false;
unsigned debug_module_low_[2] = {}, debug_module_high_[2] = {};
void debug_chain_scan(void* frame, unsigned* out) {
    if (!debug_module_low_[0]) {
        const char* names[2] = { "FFXiMain.dll", "Hook.dll" };
        for (int k = 0; k < 2; ++k) {
            MODULEINFO mi = {};
            HMODULE m = GetModuleHandleA(names[k]);
            if (m && GetModuleInformation(GetCurrentProcess(), m, &mi, sizeof(mi))) {
                debug_module_low_[k] = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(mi.lpBaseOfDll));
                debug_module_high_[k] = debug_module_low_[k] + mi.SizeOfImage;
            }
        }
    }
    std::memset(out, 0, 24 * sizeof(unsigned));
    int n = 0;
    const unsigned* sp = static_cast<const unsigned*>(frame);
    // the stack's upper end, the thread information block's StackBase (fs:4), read with __readfsdword's own
    // instruction: the intrinsic's memory operand is address 4, which GCC takes for a null pointer and warns about
    // (-Warray-bounds); the clobber keeps the read after the memset above, where that operand kept it
    unsigned stack_base;
    __asm__("movl %%fs:4, %0" : "=r"(stack_base) : : "memory");
    const unsigned* top = reinterpret_cast<const unsigned*>(static_cast<std::uintptr_t>(stack_base));
    for (int i = 1; i < 600 && sp + i < top && n < 24; ++i) {
        const unsigned v = sp[i];
        bool in = false;
        for (int k = 0; k < 2; ++k) {
            if (v >= debug_module_low_[k] + 0x1000 && v < debug_module_high_[k]) {
                in = true;
            }
        }
        if (!in) {
            continue;
        }
        const std::uint8_t* c = reinterpret_cast<const std::uint8_t*>(static_cast<std::uintptr_t>(v));
        const bool call = c[-5] == 0xE8
            || (c[-6] == 0xFF && (c[-5] == 0x15 || (c[-5] & 0xF8) == 0x90))
            || (c[-3] == 0xFF && (c[-2] & 0xF8) == 0x50)
            || (c[-2] == 0xFF && ((c[-1] & 0xF8) == 0xD0 || (c[-1] & 0xF8) == 0x10));
        if (call) {
            out[n++] = v;
        }
    }
}
// the frame's first six hook calls: where each returns to, and its id; the same of the last frame that was not slow
unsigned debug_first_return_addresses_[6] =
    {}, debug_first_id_[6] = {}, debug_normal_return_addresses_[6] = {}, debug_normal_id_[6] = {};
// the hook timers below run only after `debug slowlog` (they cost time in every hook); `debug slowlog off` stops them
bool debug_gap_on_ = false;
unsigned long long debug_gap_out_ = 0, debug_gap_max_ = 0;
unsigned short debug_gap_before_ = 0, debug_gap_after_ = 0, debug_gap_last_id_ = 0;
bool debug_gap_pending_ = false;
unsigned debug_gap_sequence_ = 0, debug_gap_at_ = 0;
// when: FILETIME (100 ns since 1601, UTC); hooks_ms holds the other two; kn: the client's GetKeyNameText calls in the
// frame (their time, their number, how many the 5 s cache answered)
struct DebugSlow {
    unsigned long long when;
    float ms, present_ms, driver_ms, hooks_ms, key_name_ms;
    unsigned key_name_calls, key_name_hits;
    float gap_ms;
    unsigned gap_before, gap_after, gap_at, hook_count, pol_active, pol_frames, return_addresses[6], ids[6];
};
DebugSlow debug_slow_[256];
int debug_slow_count_ = 0;
unsigned long long debug_slow_cpu_[3] = {}, debug_slow_key_name_[3] = {};
// the client's GetKeyNameText calls since the load (debug_key_name_cached, debug_key_name_original), in
// debug_slow_key_name_'s order: the calls, the processor cycles spent in the original, the answers from the cache
enum DebugKeyNameCount { kDebugKeyNameCalls, kDebugKeyNameCycles, kDebugKeyNameHits, kDebugKeyNameCounts };
unsigned long long debug_key_name_counts_[kDebugKeyNameCounts] = {};
unsigned debug_slow_pol_ = 0;
double debug_normal_gap_ms_ = 0;
// the same over the frames that were not slow
double debug_normal_key_name_ms_ = 0;
unsigned long long debug_normal_key_name_calls_ = 0, debug_normal_key_name_hits_ = 0, debug_normal_frames_ = 0;
// the frames with a haze; the runs the pass drew, and left to the fan batch
double debug_haze_sum_ = 0, debug_haze_max_ = 0;
unsigned debug_haze_count_ =
    0, debug_runs_taken_ = 0, debug_runs_left_ = 0, debug_run_steps_ = 0, debug_run_steps_ran_ = 0;

void debug_hexadecimal(const void* p, int n) {
    const std::uint8_t* b = static_cast<const std::uint8_t*>(p);
    for (int i = 0; i < n; ++i) {
        fprintf(debug_log_, "%02x", b[i]);
    }
}
void debug_floats(const char* name, const float* m, int n) {
    fprintf(debug_log_, " %s", name);
    for (int i = 0; i < n; ++i) {
        fprintf(debug_log_, " %.9g", static_cast<double>(m[i]));
    }
}
void debug_words(const char* name, const DWORD* w, int n) {
    fprintf(debug_log_, " %s", name);
    for (int i = 0; i < n; ++i) {
        fprintf(debug_log_, " %lx", static_cast<unsigned long>(w[i]));
    }
}

void debug_matrix(IDirect3DDevice8* d, int k, float* m) {
    if (cache_.transform_known[k]) {
        std::memcpy(m, cache_.transforms[k], 64);
    } else {
        LAGB_ORIGINAL(GetTransformFn, kDeviceSlotGetTransform)(
            d, static_cast<D3DTRANSFORMSTATETYPE>(k), reinterpret_cast<D3DMATRIX*>(m));
    }
}

// The rectangle `rc` of `src` read back into a system-memory surface of its size and of src's format; null when it
// cannot be
IDirect3DSurface8* debug_read(IDirect3DDevice8* d, IDirect3DSurface8* src, const RECT& rc) {
    D3DSURFACE_DESC sd;
    if (!src || FAILED(src->GetDesc(&sd))) {
        return nullptr;
    }
    UINT w = static_cast<UINT>(rc.right - rc.left), h = static_cast<UINT>(rc.bottom - rc.top);
    IDirect3DSurface8* sys = nullptr;
    if (FAILED(d->CreateImageSurface(w, h, sd.Format, &sys)) || !sys) {
        return nullptr;
    }
    POINT at = { 0, 0 };
    if (SUCCEEDED(LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(d, src, &rc, 1, sys, &at))) {
        return sys;
    }
    sys->Release();
    return nullptr;
}

// A surface debug_read made, written as <prefix>_r<run>_<tag>.raw
void debug_write(IDirect3DSurface8* sys, const char* tag) {
    D3DSURFACE_DESC sd;
    D3DLOCKED_RECT lr;
    if (FAILED(sys->GetDesc(&sd)) || FAILED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        return;
    }
    char path[320];
    snprintf(path, sizeof(path), "%s_r%d_%s.raw", debug_base_, debug_run_, tag);
    if (FILE* f = fopen(path, "wb")) {
        for (UINT y = 0; y < sd.Height; ++y) {
            fwrite(static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch, 4, sd.Width, f);
        }
        fclose(f);
    }
    sys->UnlockRect();
}

// The rectangle `rc` of `src` read back and written as <prefix>_r<run>_<tag>.raw
void debug_grab(IDirect3DDevice8* d, IDirect3DSurface8* src, const RECT& rc, const char* tag) {
    if (IDirect3DSurface8* sys = debug_read(d, src, rc)) {
        debug_write(sys, tag);
        sys->Release();
    }
}

// A surface debug_read made from the run's crop of the frame, put back into the frame where it was read. A copy from a
// system-memory surface into a target of the same format, past the hooks: d8vk 1.0 makes it an UpdateSurface (src/d3d8/
// d3d8_blit.cpp, SYSTEMMEM to DEFAULT), which sets no device state; `fx ab` puts the whole frame back the same way.
bool debug_put(IDirect3DDevice8* d, IDirect3DSurface8* sys) {
    const RECT all = { 0, 0, debug_crop_.right - debug_crop_.left, debug_crop_.bottom - debug_crop_.top };
    const POINT at = { debug_crop_.left, debug_crop_.top };
    return sys
        && SUCCEEDED(LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(d, sys, &all, 1, capture_frame_target_, &at));
}

// The run's fan drawn once more, white, under the depth test the client drew it with, into a scratch target that shares
// the frame's depth. Every state it sets is set past the hooks and put back the same way, so the state cache stays
// true.
void debug_mask(IDirect3DDevice8* d) {
    D3DSURFACE_DESC fd;
    if (!debug_depth_ || FAILED(capture_frame_target_->GetDesc(&fd))) {
        return;
    }
    IDirect3DTexture8* tex = nullptr;
    IDirect3DSurface8* surf = nullptr;
    if (
        FAILED(d->CreateTexture(fd.Width, fd.Height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex))
            || !tex) {
        return;
    }
    if (FAILED(tex->GetSurfaceLevel(0, &surf)) || !surf) {
        tex->Release();
        return;
    }
    const DebugFan& f = debug_fan_;
    static const D3DRENDERSTATETYPE krs[12] = {
        D3DRS_STENCILENABLE, D3DRS_ALPHATESTENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE,
        D3DRS_ZFUNC, D3DRS_LIGHTING, D3DRS_CULLMODE, D3DRS_FOGENABLE, D3DRS_COLORWRITEENABLE, D3DRS_TEXTUREFACTOR,
        D3DRS_ZBIAS
    };
    const DWORD set_rs[12] = {
        FALSE,
        FALSE,
        FALSE,
        f.render_states[4],
        FALSE,
        f.render_states[6],
        FALSE,
        f.render_states[12],
        FALSE,
        0xF,
        0xFFFFFFFF,
        f.zbias
    };
    static const D3DTEXTURESTAGESTATETYPE kts[5] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_TEXTURETRANSFORMFLAGS
    };
    const DWORD set_ts[5] = { D3DTOP_SELECTARG1, D3DTA_TFACTOR, D3DTOP_SELECTARG1, D3DTA_TFACTOR, D3DTTFF_DISABLE };
    DWORD keep_rs[12], keep_ts[5], keep_c1 =
        capture_stage_state_now(d, 1, D3DTSS_COLOROP), keep_a1 =
            capture_stage_state_now(d, 1, D3DTSS_ALPHAOP), keep_ps = 0;
    for (int i = 0; i < 12; ++i) {
        keep_rs[i] = render_state_now(d, krs[i]);
    }
    for (int i = 0; i < 5; ++i) {
        keep_ts[i] = capture_stage_state_now(d, 0, kts[i]);
    }
    float keep_tf[3][16];
    static const int ktf[3] = { 256, 2, 3 };
    for (int i = 0; i < 3; ++i) {
        debug_matrix(d, ktf[i], keep_tf[i]);
    }
    LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetPixelShader)(d, &keep_ps);
    DWORD keep_vs = cache_.vertex_shader_known ? cache_.vertex_shader : 0;
    IDirect3DSurface8* rt = nullptr;
    IDirect3DSurface8* ds = nullptr;
    d->GetRenderTarget(&rt);
    d->GetDepthStencilSurface(&ds);

    LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(d, surf, debug_depth_);
    LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(d, 0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    for (int i = 0; i < 12; ++i) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, krs[i], set_rs[i]);
    }
    for (int i = 0; i < 5; ++i) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, kts[i], set_ts[i]);
    }
    LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    const float* fan_tf[3] = { f.world, f.view, f.projection };
    for (int i = 0; i < 3; ++i) {
        LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
            d, static_cast<D3DTRANSFORMSTATETYPE>(ktf[i]), reinterpret_cast<const D3DMATRIX*>(fan_tf[i]));
    }
    LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(d, 0x142);
    if (keep_ps) {
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetPixelShader)(d, 0);
    }
    LAGB_ORIGINAL(DrawPrimitiveUPFn, kDeviceSlotDrawPrimitiveUP)(d, D3DPT_TRIANGLEFAN, 4, f.fan_bytes, 24);

    LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(d, rt, ds);
    if (rt) {
        rt->Release();
    }
    if (ds) {
        ds->Release();
    }
    // a target switch puts the viewport on the whole target: the client's back
    if (client_viewport_known_) {
        LAGB_ORIGINAL(SetViewportFn, kDeviceSlotSetViewport)(d, &client_viewport_);
    }
    if (keep_ps) {
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetPixelShader)(d, keep_ps);
    }
    if (keep_vs) {
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(d, keep_vs);
    }
    // a user-pointer draw unbinds stream 0
    if (cache_.stream_known[0]) {
        LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
            d, 0, cache_.stream_buffers[0], cache_.stream_strides[0]);
    } else {
        cache_.stream_known[0] = false;
    }
    for (int i = 0; i < 3; ++i) {
        LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
            d, static_cast<D3DTRANSFORMSTATETYPE>(ktf[i]), reinterpret_cast<const D3DMATRIX*>(keep_tf[i]));
    }
    LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 1, D3DTSS_COLOROP, keep_c1);
    LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 1, D3DTSS_ALPHAOP, keep_a1);
    for (int i = 0; i < 5; ++i) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, kts[i], keep_ts[i]);
    }
    for (int i = 0; i < 12; ++i) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, krs[i], keep_rs[i]);
    }
    skin_vertex_shader_bound_ = -1;
    skin_vertex_buffer_bound_ = nullptr;

    debug_grab(d, surf, debug_crop_, "mask");
    surf->Release();
    tex->Release();
}

// //lagbgone debug shader: at the frame's end, asks the device for a ps_3_0 pixel shader through the ordinary
// CreatePixelShader call and draws one quad with it. The shader, and what it must write, are in src/debug_test.psa.
bool debug_shader_test_ = false;
// `debug hazelayer refused` asked for the pass's refused state: the shaders are given up in debug_present, on the
// render thread, once no haze run is open (a run the pass took is drawn with them at the frame's end, haze_frame_end)
bool debug_haze_refuse_ = false;
void debug_shader_test(IDirect3DDevice8* d) {
    // the loop's source, the target, a texture that makes its own smaller copies
    IDirect3DTexture8* tex[3] = {};
    IDirect3DSurface8* surf[3] = {};
    IDirect3DSurface8* sys = nullptr;
    DWORD ps = 0;
    const DWORD kAutoMip = 0x400;  // D3DUSAGE_AUTOGENMIPMAP: a Direct3D 9 usage, handed through by the layer
    for (int i = 0; i < 3; ++i) {
        if (
            FAILED(
                d->CreateTexture(
                    16,
                    16,
                    i == 2 ? 0 : 1,
                    D3DUSAGE_RENDERTARGET | (i == 2 ? kAutoMip : 0),
                    D3DFMT_A8R8G8B8,
                    D3DPOOL_DEFAULT,
                    &tex[i]))
                || !tex[i]
                || FAILED(tex[i]->GetSurfaceLevel(0, &surf[i]))) {
            snprintf(debug_status_, sizeof(debug_status_), "shader test: no 16 x 16 target (%d)", i);
        }
    }
    bool made = surf[0] && surf[1] && surf[2];
    HRESULT hr = made ? d->CreatePixelShader(kDebugTestPs, &ps) : E_FAIL;
    if (made && (FAILED(hr) || !ps)) {
        snprintf(
            debug_status_,
            sizeof(debug_status_),
            "shader test: the device refused the ps_3_0 shader (%08lx)",
            static_cast<unsigned long>(hr));
    }
    if (ps && SUCCEEDED(d->CreateImageSurface(16, 16, D3DFMT_A8R8G8B8, &sys)) && sys) {
        static const D3DRENDERSTATETYPE krs[9] = {
            D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE, D3DRS_CULLMODE,
            D3DRS_FOGENABLE, D3DRS_STENCILENABLE, D3DRS_COLORWRITEENABLE, D3DRS_LIGHTING
        };
        static const DWORD set_rs[9] = { FALSE, FALSE, FALSE, FALSE, D3DCULL_NONE, FALSE, FALSE, 0xF, FALSE };
        static const D3DTEXTURESTAGESTATETYPE kts[7] = {
            D3DTSS_MINFILTER,
            D3DTSS_MAGFILTER,
            D3DTSS_MIPFILTER,
            D3DTSS_ADDRESSU,
            D3DTSS_ADDRESSV,
            D3DTSS_TEXCOORDINDEX,
            D3DTSS_TEXTURETRANSFORMFLAGS
        };
        static const DWORD set_ts[7] = {
            D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_NONE, D3DTADDRESS_CLAMP, D3DTADDRESS_CLAMP, 0, D3DTTFF_DISABLE
        };
        DWORD keep_rs[9], keep_ts[7], keep_ps = 0, keep_vs = cache_.vertex_shader_known ? cache_.vertex_shader : 0;
        for (int i = 0; i < 9; ++i) {
            keep_rs[i] = render_state_now(d, krs[i]);
        }
        for (int i = 0; i < 7; ++i) {
            keep_ts[i] = capture_stage_state_now(d, 0, kts[i]);
        }
        LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetPixelShader)(d, &keep_ps);
        IDirect3DBaseTexture8* keep_tex = nullptr;
        d->GetTexture(0, &keep_tex);
        IDirect3DSurface8* rt = nullptr;
        IDirect3DSurface8* ds = nullptr;
        d->GetRenderTarget(&rt);
        d->GetDepthStencilSurface(&ds);

        LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(d, surf[0], nullptr);
        LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(d, 0, nullptr, D3DCLEAR_TARGET, 0xFF404040, 1.0f, 0);
        const D3DRECT right = { 8, 0, 16, 16 };
        LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(d, surf[2], nullptr);
        LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(d, 0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(d, 1, &right, D3DCLEAR_TARGET, 0xFFFFFFFF, 1.0f, 0);
        LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(d, surf[1], nullptr);
        LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(d, 0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        for (int i = 0; i < 9; ++i) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, krs[i], set_rs[i]);
        }
        for (int i = 0; i < 7; ++i) {
            LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, kts[i], set_ts[i]);
        }
        static const D3DTEXTURESTAGESTATETYPE kf[3] = { D3DTSS_MINFILTER, D3DTSS_MAGFILTER, D3DTSS_MIPFILTER };
        DWORD keep_f[2][3];
        for (int st = 1; st <= 2; ++st) {
            for (int i = 0; i < 3; ++i) {
                keep_f[st - 1][i] = capture_stage_state_now(d, st, kf[i]);
                LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
                    d, st, kf[i], (st == 2 && i == 2) ? D3DTEXF_POINT : (i == 2 ? D3DTEXF_NONE : D3DTEXF_POINT));
            }
        }
        LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(d, 0, tex[0]);
        LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(d, 1, layer_depth_texture_);
        LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(d, 2, tex[2]);
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(d, D3DFVF_XYZRHW | D3DFVF_TEX1);
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetPixelShader)(d, ps);
        const float c[16] = {
            0.0f, 1.2f, 0.5f, 1.0f, 8.0f, 0.125f, 0.375f, 0.0f, 0.5f, 0.5f, 0.0f, 0.0f, 0.75f, 0.5f, 0.0f, 4.0f
        };
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetPixelShaderConstant)(d, 10, c, 4);
        const TexturedVertex quad[4] = {
            { -0.5f, -0.5f, 0.0f, 1.0f, 0.0f, 0.0f },
            { 15.5f, -0.5f, 0.0f, 1.0f, 1.0f, 0.0f },
            { -0.5f, 15.5f, 0.0f, 1.0f, 0.0f, 1.0f },
            { 15.5f, 15.5f, 0.0f, 1.0f, 1.0f, 1.0f }
        };
        HRESULT drawn = LAGB_ORIGINAL(DrawPrimitiveUPFn, kDeviceSlotDrawPrimitiveUP)(
            d, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(TexturedVertex));

        LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(d, rt, ds);
        if (rt) {
            rt->Release();
        }
        if (ds) {
            ds->Release();
        }
        if (client_viewport_known_) {
            LAGB_ORIGINAL(SetViewportFn, kDeviceSlotSetViewport)(d, &client_viewport_);
        }
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetPixelShader)(d, keep_ps);
        if (keep_vs) {
            LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(d, keep_vs);
        }
        LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(d, 0, keep_tex);
        if (keep_tex) {
            keep_tex->Release();
        }
        for (int st = 1; st <= 2; ++st) {
            LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(
                d, st, cache_.texture_known[st] ? cache_.textures[st] : nullptr);
            for (int i = 0; i < 3; ++i) {
                LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, st, kf[i], keep_f[st - 1][i]);
            }
        }
        if (cache_.stream_known[0]) {
            LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
                d, 0, cache_.stream_buffers[0], cache_.stream_strides[0]);
        } else {
            cache_.stream_known[0] = false;
        }
        for (int i = 0; i < 7; ++i) {
            LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, kts[i], keep_ts[i]);
        }
        for (int i = 0; i < 9; ++i) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, krs[i], keep_rs[i]);
        }
        skin_vertex_shader_bound_ = -1;
        skin_vertex_buffer_bound_ = nullptr;

        D3DLOCKED_RECT lr;
        if (
            SUCCEEDED(LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(d, surf[1], nullptr, 0, sys, nullptr))
                && SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            DWORD px;
            std::memcpy(&px, static_cast<const std::uint8_t*>(lr.pBits) + 8 * lr.Pitch + 8 * 4, 4);
            sys->UnlockRect();
            snprintf(
                debug_status_,
                sizeof(debug_status_),
                "shader test: ps_3_0 accepted, draw %08lx; loop and math r g = %02lx %02lx (a0 80 "
                    "is right); depth texture %s, read %02lx; own smaller copies read %02lx (80 is right)",
                static_cast<unsigned long>(drawn),
                static_cast<unsigned long>((px >> 16) & 255),
                static_cast<unsigned long>((px >> 8) & 255),
                layer_depth_texture_ ? "bound" : "NOT there",
                static_cast<unsigned long>(px & 255),
                static_cast<unsigned long>(px >> 24));
        } else {
            snprintf(
                debug_status_, sizeof(debug_status_), "shader test: ps_3_0 accepted, the result could not be read back"
            );
        }
    }
    if (ps) {
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotDeletePixelShader)(d, ps);
    }
    if (sys) {
        sys->Release();
    }
    for (int i = 0; i < 3; ++i) {
        if (surf[i]) {
            surf[i]->Release();
        }
        if (tex[i]) {
            tex[i]->Release();
        }
    }
}
