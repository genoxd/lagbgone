// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the input part (input.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "input.h"
namespace {
// ---- DirectInput hooks (`bgacquire on`) -----------------------------------------
// direct_input_install makes a DirectInput object and a keyboard and mouse device of its own to reach their method
// tables, and patches CreateDevice in the object's table and Acquire, Unacquire, SetCooperativeLevel, the three read
// methods and Release in the devices' tables. All of these hooks carry the background keyboard (below).
// The device methods direct_input_install patches, in the order it patches them. Each value indexes
// direct_input_originals_, kDirectInputMethodSlots and the hook list in direct_input_install.
enum DirectInputDeviceHook {
    kDirectInputGetDeviceState,
    kDirectInputGetDeviceData,
    kDirectInputPoll,
    kDirectInputAcquire,
    kDirectInputUnacquire,
    kDirectInputSetCooperativeLevel,
    kDirectInputRelease,
    kDirectInputDeviceHookCount  // how many device methods are patched
};
// the two devices direct_input_install makes to reach the method tables, in this order
enum DirectInputOwnDevice { kDirectInputOwnKeyboard = 0, kDirectInputOwnMouse = 1, kDirectInputOwnDevices = 2 };
void** direct_input_device_tables_[kDirectInputOwnDevices] = { nullptr, nullptr };
void* direct_input_originals_[kDirectInputOwnDevices][kDirectInputDeviceHookCount] = {};
IUnknown* direct_input_devices_[kDirectInputOwnDevices] = { nullptr, nullptr };
IUnknown* direct_input_object_ = nullptr;
// dinput8.dll as direct_input_install loaded it: its reference, given back in direct_input_remove
HMODULE direct_input_module_ = nullptr;
// Where each of those methods sits in DirectInput's device method table (IDirectInputDevice8A in dinput.h).
static const int kDirectInputMethodSlots[kDirectInputDeviceHookCount] = {
    9,  // kDirectInputGetDeviceState
    10,  // kDirectInputGetDeviceData
    25,  // kDirectInputPoll
    7,  // kDirectInputAcquire
    8,  // kDirectInputUnacquire
    13,  // kDirectInputSetCooperativeLevel
    2  // kDirectInputRelease (IUnknown's)
};
// Which device's original methods serve this device: the second's only when its table is its own.
int direct_input_which_device(void* self) {
    void** table = *static_cast<void***>(self);
    return (
        table == direct_input_device_tables_[kDirectInputOwnMouse]
            && direct_input_device_tables_[kDirectInputOwnMouse] != direct_input_device_tables_[kDirectInputOwnKeyboard]
    ) ? kDirectInputOwnMouse : kDirectInputOwnKeyboard;
}
typedef HRESULT (__stdcall* DirectInputGetDeviceStateFn)(void*, DWORD, void*);
typedef HRESULT (__stdcall* DirectInputGetDeviceDataFn)(void*, DWORD, void*, DWORD*, DWORD);
typedef HRESULT (__stdcall* DirectInputNoArgumentsFn)(void*);
typedef HRESULT (__stdcall* DirectInputSetCooperativeLevelFn)(void*, HWND, DWORD);
typedef ULONG (__stdcall* DirectInputReleaseFn)(void*);
void** direct_input_object_table_ = nullptr;
// CreateDevice's slot in the method table of the DirectInput object (IDirectInput8A in dinput.h), and what was there
// before direct_input_install patched it
constexpr int kDirectInputCreateDeviceSlot = 3;
void* direct_input_original_create_device_ = nullptr;
// Background keyboard: Windows refuses Acquire for a DISCL_FOREGROUND device whose window is not in the foreground, so
// the client's input poll settles into one cheap failing Acquire a frame. Wine's Acquire succeeds and the loss shows
// at the next read, which makes the client release and recreate its keyboard every frame. With this on, Acquire on a
// keyboard the client created after the hook answers DIERR_OTHERAPPHASPRIO while the cooperative-level window is not
// the foreground window: exactly what Windows does, and the recreation stops.
extern "C" {
int lagb_input_background_acquire = 0;
}
// the DirectInput answers and flag the hooks use, by their names in dinput.h (not included here)
constexpr HRESULT kDirectInputErrorNotAcquired = static_cast<HRESULT>(0x8007000CL);  // DIERR_NOTACQUIRED
// DIERR_OTHERAPPHASPRIO
constexpr HRESULT kDirectInputErrorOtherApplicationHasPriority = static_cast<HRESULT>(0x80070005L);
constexpr DWORD kDirectInputForegroundLevel = 4;  // DISCL_FOREGROUND
// The keyboards made after the hook through the hooked CreateDevice whose methods go through a hooked table, keyed by
// the device: its cooperative-level window and flags, and acquired as far as the client knows (false after a refused
// Acquire; Wine would otherwise answer GetDeviceData with success and no events on an unacquired keyboard, which clears
// the client's "recreated" flag every frame). A keyboard's record goes when its Release brings its count to 0. The game
// holds one keyboard at a time (in its input object's +0x88; the input poll releases the old one first), but every
// module's devices of these classes come through the same tables, so the table grows with them.
struct DirectInputKeyboard {
    HWND window;
    DWORD flags;
    bool acquired;
};
GrowingTable<DirectInputKeyboard> direct_input_keyboards_;
// DirectInput is called on whatever thread polls input: the game's on the frame thread (its only input poll and its
// keyboard creations run from Game::Update and the message loop's start-up), another module's on threads not
// established here. The table is read and changed under this lock, never across a call into DirectInput (whose own
// methods, Release among them, may come back through the hooks).
volatile LONG direct_input_keyboards_lock_ = 0;
void direct_input_keyboards_lock() {
    while (InterlockedExchange(&direct_input_keyboards_lock_, 1)) {
        YieldProcessor();
    }
}
void direct_input_keyboards_unlock() {
    InterlockedExchange(&direct_input_keyboards_lock_, 0);
}
// change(record) on the device's record, under the lock; whether the device has one. Inline: the read hooks run it on
// every call while `bgacquire` is on
template <typename Change>
__attribute__((always_inline)) inline bool direct_input_keyboard_change(void* device, Change change) {
    direct_input_keyboards_lock();
    DirectInputKeyboard* keyboard = direct_input_keyboards_.find(reinterpret_cast<std::uintptr_t>(device));
    if (keyboard) {
        change(*keyboard);
    }
    direct_input_keyboards_unlock();
    return keyboard != nullptr;
}
static const GUID kDirectInputSystemKeyboard = {
    0x6F1D2B61, 0xD5A0, 0x11CF, { 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 }
};
typedef HRESULT (__stdcall* DirectInputCreateDeviceFn)(void*, const GUID*, void**, IUnknown*);
// A device made through the hooked CreateDevice: a keyboard whose methods are hooked gets a record, made new (a
// keyboard at a dead one's address starts as one never seen); any other device at that address takes none with it.
// Nothing is recorded once direct_input_remove has put the tables back.
void direct_input_keyboard_record(void* device, bool keyboard) {
    void** table = *static_cast<void***>(device);
    const bool hooked = table == direct_input_device_tables_[kDirectInputOwnKeyboard]
        || table == direct_input_device_tables_[kDirectInputOwnMouse];
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(device);
    direct_input_keyboards_lock();
    if (keyboard && hooked && direct_input_object_table_) {
        if (DirectInputKeyboard* record = direct_input_keyboards_.insert(key)) {
            *record = DirectInputKeyboard();
        }
    } else {
        direct_input_keyboards_.erase(key);
    }
    direct_input_keyboards_unlock();
}
// Every DirectInput hook and both key-name hooks hold an EntryGuard first: other modules may call them on threads of
// their own, and EntryGuard's interlocked count is the in-flight count the unload waits on that any thread may change
// (HookGuard's plain count is for the render thread's hooks alone: two threads changing it can lose a change).
HRESULT __stdcall h_DirectInputCreateDevice(void* self, const GUID* guid, void** device, IUnknown* outer) {
    EntryGuard guard;
    HRESULT result = reinterpret_cast<DirectInputCreateDeviceFn>(
        direct_input_original_create_device_)(self, guid, device, outer);
    if (SUCCEEDED(result) && device && *device) {
        direct_input_keyboard_record(
            *device, guid && std::memcmp(guid, &kDirectInputSystemKeyboard, sizeof(GUID)) == 0);
    }
    return result;
}
// a keyboard whose Acquire was refused: reads answer DIERR_NOTACQUIRED, as Windows does (inline in the read hooks)
__attribute__((always_inline)) inline bool direct_input_keyboard_unacquired(void* self) {
    if (!lagb_input_background_acquire) {
        return false;
    }
    bool unacquired = false;
    direct_input_keyboard_change(
        self, [&unacquired](DirectInputKeyboard& keyboard) { unacquired = !keyboard.acquired; });
    return unacquired;
}
// The three read methods (GetDeviceState, GetDeviceData, Poll): DIERR_NOTACQUIRED for a keyboard whose Acquire was
// refused, the device's own method otherwise.
HRESULT __stdcall h_DirectInputGetDeviceState(void* self, DWORD data_size, void* data) {
    EntryGuard guard;
    if (direct_input_keyboard_unacquired(self)) {
        return kDirectInputErrorNotAcquired;
    }
    return reinterpret_cast<DirectInputGetDeviceStateFn>(
        direct_input_originals_[direct_input_which_device(self)][kDirectInputGetDeviceState])(self, data_size, data);
}
HRESULT __stdcall h_DirectInputGetDeviceData(void* self, DWORD object_size, void* data, DWORD* count, DWORD flags) {
    EntryGuard guard;
    if (direct_input_keyboard_unacquired(self)) {
        return kDirectInputErrorNotAcquired;
    }
    return reinterpret_cast<DirectInputGetDeviceDataFn>(
        direct_input_originals_[direct_input_which_device(self)][kDirectInputGetDeviceData]
    )(self, object_size, data, count, flags);
}
HRESULT __stdcall h_DirectInputPoll(void* self) {
    EntryGuard guard;
    if (direct_input_keyboard_unacquired(self)) {
        return kDirectInputErrorNotAcquired;
    }
    return reinterpret_cast<DirectInputNoArgumentsFn>(
        direct_input_originals_[direct_input_which_device(self)][kDirectInputPoll])(self);
}
// Acquire: refused as Windows refuses it for a recorded foreground keyboard whose window is not in front; otherwise
// the device's own Acquire, its answer kept in the keyboard's record.
HRESULT __stdcall h_DirectInputAcquire(void* self) {
    EntryGuard guard;
    DirectInputKeyboard known = {};
    const bool keyboard = direct_input_keyboard_change(self, [&known](DirectInputKeyboard& record) { known = record; });
    // DISCL_FOREGROUND (4) and not in front: DIERR_OTHERAPPHASPRIO, as Windows answers
    if (
        lagb_input_background_acquire
            && keyboard
            && known.window
            && (known.flags & kDirectInputForegroundLevel)
            && GetForegroundWindow() != known.window) {
        direct_input_keyboard_change(self, [](DirectInputKeyboard& record) { record.acquired = false; });
        return kDirectInputErrorOtherApplicationHasPriority;
    }
    HRESULT result = reinterpret_cast<DirectInputNoArgumentsFn>(
        direct_input_originals_[direct_input_which_device(self)][kDirectInputAcquire])(self);
    if (keyboard) {
        const bool acquired = SUCCEEDED(result);
        direct_input_keyboard_change(self, [acquired](DirectInputKeyboard& record) { record.acquired = acquired; });
    }
    return result;
}
// Unacquire: the keyboard's record says so
HRESULT __stdcall h_DirectInputUnacquire(void* self) {
    EntryGuard guard;
    direct_input_keyboard_change(self, [](DirectInputKeyboard& record) { record.acquired = false; });
    return reinterpret_cast<DirectInputNoArgumentsFn>(
        direct_input_originals_[direct_input_which_device(self)][kDirectInputUnacquire])(self);
}
// SetCooperativeLevel: the keyboard's window and flags kept for the Acquire hook's test
HRESULT __stdcall h_DirectInputSetCooperativeLevel(void* self, HWND window, DWORD flags) {
    EntryGuard guard;
    direct_input_keyboard_change(
        self,
        [window, flags](DirectInputKeyboard& record) {
            record.window = window;
            record.flags = flags;
        });
    return reinterpret_cast<DirectInputSetCooperativeLevelFn>(
        direct_input_originals_[direct_input_which_device(self)][kDirectInputSetCooperativeLevel])(self, window, flags);
}
// IUnknown's Release of a device: a count of 0 is the device's end, and a keyboard's record goes with it. The method is
// taken from the device's table before the call, which frees the device; after it only the address is used.
ULONG __stdcall h_DirectInputRelease(void* self) {
    EntryGuard guard;
    DirectInputReleaseFn original = reinterpret_cast<DirectInputReleaseFn>(
        direct_input_originals_[direct_input_which_device(self)][kDirectInputRelease]);
    ULONG count = original(self);
    if (!count) {
        direct_input_keyboards_lock();
        direct_input_keyboards_.erase(reinterpret_cast<std::uintptr_t>(self));
        direct_input_keyboards_unlock();
    }
    return count;
}
// The function a module exports under a name, as its own type. GetProcAddress answers FARPROC, and a cast from one
// function type to another draws -Wcast-function-type unless it goes through void (*)(), which GCC takes as matching
// every function type.
template <typename Function> Function exported_function(HMODULE module, const char* name) {
    return reinterpret_cast<Function>(reinterpret_cast<void (*)()>(GetProcAddress(module, name)));
}
// The DirectInput hooks put in (`bgacquire on`): a DirectInput object and a keyboard and a mouse of the engine's own
// give the method tables, CreateDevice is patched in the object's and the seven device methods in the devices'.
// False when DirectInput could not be had or neither device could be made.
bool direct_input_install() {
    // by their names in dinput.h (not included here): DIRECTINPUT_VERSION, IID_IDirectInput8A, and GUID_SysKeyboard
    // and GUID_SysMouse in the order of DirectInputOwnDevice
    constexpr DWORD kDirectInputVersion = 0x0800;
    static const GUID direct_input_interface = {
        0xBF798030, 0x483A, 0x4DA2, { 0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00 }
    };
    static const GUID device_classes[kDirectInputOwnDevices] = {
        { 0x6F1D2B61, 0xD5A0, 0x11CF, { 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } },
        { 0x6F1D2B60, 0xD5A0, 0x11CF, { 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } }
    };
    if (direct_input_object_) {
        return true;
    }
    if (lagb_teardown_done) {
        return false;
    }
    HMODULE module = LoadLibraryA("dinput8.dll");
    if (!module) {
        return false;
    }
    typedef HRESULT (WINAPI* DirectInputCreateFn)(HINSTANCE, DWORD, const GUID*, void**, IUnknown*);
    DirectInputCreateFn create = exported_function<DirectInputCreateFn>(module, "DirectInput8Create");
    if (!create) {
        FreeLibrary(module);
        return false;
    }
    void* direct_input = nullptr;
    if (
        FAILED(create(GetModuleHandleA(nullptr), kDirectInputVersion, &direct_input_interface, &direct_input, nullptr))
            || !direct_input) {
        FreeLibrary(module);
        return false;
    }
    direct_input_object_ = static_cast<IUnknown*>(direct_input);
    direct_input_module_ = module;
    void* hooks[kDirectInputDeviceHookCount] = {};
    hooks[kDirectInputGetDeviceState] = reinterpret_cast<void*>(&h_DirectInputGetDeviceState);
    hooks[kDirectInputGetDeviceData] = reinterpret_cast<void*>(&h_DirectInputGetDeviceData);
    hooks[kDirectInputPoll] = reinterpret_cast<void*>(&h_DirectInputPoll);
    hooks[kDirectInputAcquire] = reinterpret_cast<void*>(&h_DirectInputAcquire);
    hooks[kDirectInputUnacquire] = reinterpret_cast<void*>(&h_DirectInputUnacquire);
    hooks[kDirectInputSetCooperativeLevel] = reinterpret_cast<void*>(&h_DirectInputSetCooperativeLevel);
    hooks[kDirectInputRelease] = reinterpret_cast<void*>(&h_DirectInputRelease);
    {
        void** object_table = *static_cast<void***>(direct_input);
        direct_input_object_table_ = object_table;
        void* create_device_hook = reinterpret_cast<void*>(&h_DirectInputCreateDevice);
        direct_input_original_create_device_ = object_table[kDirectInputCreateDeviceSlot];
        write_code(
            reinterpret_cast<std::uint8_t*>(&object_table[kDirectInputCreateDeviceSlot]),
            reinterpret_cast<const std::uint8_t*>(&create_device_hook),
            sizeof(void*));
    }
    for (int own = 0; own < kDirectInputOwnDevices; ++own) {
        void* device = nullptr;
        DirectInputCreateDeviceFn create_device = reinterpret_cast<DirectInputCreateDeviceFn>(
            direct_input_original_create_device_);
        if (FAILED(create_device(direct_input, &device_classes[own], &device, nullptr)) || !device) {
            continue;
        }
        direct_input_devices_[own] = static_cast<IUnknown*>(device);
        void** device_table = *static_cast<void***>(device);
        // one method table for both: hooked already
        if (own == kDirectInputOwnMouse && device_table == direct_input_device_tables_[kDirectInputOwnKeyboard]) {
            direct_input_device_tables_[kDirectInputOwnMouse] = device_table;
            continue;
        }
        direct_input_device_tables_[own] = device_table;
        for (int method = 0; method < kDirectInputDeviceHookCount; ++method) {
            direct_input_originals_[own][method] = device_table[kDirectInputMethodSlots[method]];
            write_code(
                reinterpret_cast<std::uint8_t*>(&device_table[kDirectInputMethodSlots[method]]),
                reinterpret_cast<const std::uint8_t*>(&hooks[method]),
                sizeof(void*));
        }
    }
    return direct_input_device_tables_[kDirectInputOwnKeyboard] != nullptr
        || direct_input_device_tables_[kDirectInputOwnMouse] != nullptr;
}
// The DirectInput hooks out (the unload; `bgacquire off` leaves them in and only clears the switch): the tables as
// they were, then the engine's own devices, its DirectInput object and its reference to dinput8.dll given back.
void direct_input_remove() {
    if (direct_input_object_table_ && direct_input_original_create_device_) {
        write_code(
            reinterpret_cast<std::uint8_t*>(&direct_input_object_table_[kDirectInputCreateDeviceSlot]),
            reinterpret_cast<const std::uint8_t*>(&direct_input_original_create_device_),
            sizeof(void*));
    }
    for (int own = 0; own < kDirectInputOwnDevices; ++own) {
        if (
            direct_input_device_tables_[own]
                && !(
                    own == kDirectInputOwnMouse
                        && direct_input_device_tables_[kDirectInputOwnMouse]
                            == direct_input_device_tables_[kDirectInputOwnKeyboard])) {
            for (int method = 0; method < kDirectInputDeviceHookCount; ++method) {
                if (direct_input_originals_[own][method]) {
                    write_code(
                        reinterpret_cast<std::uint8_t*>(
                            &direct_input_device_tables_[own][kDirectInputMethodSlots[method]]),
                        reinterpret_cast<const std::uint8_t*>(&direct_input_originals_[own][method]),
                        sizeof(void*));
                }
            }
        }
    }
    for (int own = 0; own < kDirectInputOwnDevices; ++own) {
        if (direct_input_devices_[own]) {
            direct_input_devices_[own]->Release();
            direct_input_devices_[own] = nullptr;
        }
    }
    for (int own = 0; own < kDirectInputOwnDevices; ++own) {
        direct_input_device_tables_[own] = nullptr;
    }
    direct_input_object_table_ = nullptr;
    if (direct_input_object_) {
        direct_input_object_->Release();
        direct_input_object_ = nullptr;
    }
    if (direct_input_module_) {
        FreeLibrary(direct_input_module_);
        direct_input_module_ = nullptr;
    }
}
// ---- The key-name cache ---------------------------------------------------------
// key_name_install patches the imports of GetKeyNameTextA and GetKeyNameTextW in the modules listed there.
struct ImportSlotPatch {
    void** slot;
    void* original;
};
// the modules whose GetKeyNameTextA and GetKeyNameTextW imports key_name_install patches
const char* const kKeyNameModules[] = { "FFXiMain.dll", "dinput8.dll", "Hook.dll", "polcore.dll", "LuaCore.dll" };
constexpr int kKeyNameFunctions = 2;  // GetKeyNameTextA and GetKeyNameTextW
// one patch per module and function at most: import_slot_find answers a single import slot
constexpr int kMaxKeyNamePatches = sizeof(kKeyNameModules) / sizeof(kKeyNameModules[0]) * kKeyNameFunctions;
ImportSlotPatch key_name_patches_[kMaxKeyNamePatches];
int key_name_patch_count_ = 0;
typedef int (WINAPI* GetKeyNameTextAFn)(LONG, LPSTR, int);
typedef int (WINAPI* GetKeyNameTextWFn)(LONG, LPWSTR, int);
GetKeyNameTextAFn key_name_original_a_ = nullptr;
GetKeyNameTextWFn key_name_original_w_ = nullptr;
// The cache: the game creates its keyboard device anew every frame it cannot acquire it (a background window),
// and under Wine that creation asks for every key's name. Names change only with the keyboard layout, so an answer is
// reused for five seconds. The game's calls are otherwise untouched.
extern "C" {
int lagb_input_key_names = 1;
}
constexpr int kKeyNameChars = 64;  // a cached name's room, its terminating zero included
constexpr DWORD kKeyNameKeepMs = 5000;  // an answer is reused for five seconds
// One answer per key asked, the key being the call's lParam. The modules key_name_install patches choose the keys, and
// no code read here bounds them, so the cache grows with the keys asked; key 0 is not kept (the table keeps no key 0):
// its calls go to Windows each time.
struct KeyNameEntry {
    int length;
    DWORD stored_ms;
    wchar_t name[kKeyNameChars];
};
GrowingArray<KeyNameEntry> key_names_;  // the answers, in the order their keys were first kept
GrowingTable<std::uint32_t> key_name_positions_;  // each key's answer: its position in key_names_
// Those modules call on threads not established here: the cache is read and changed under this lock, and nothing of it
// is used outside the lock.
volatile LONG key_names_lock_ = 0;
void key_names_lock() {
    while (InterlockedExchange(&key_names_lock_, 1)) {
        YieldProcessor();
    }
}
void key_names_unlock() {
    InterlockedExchange(&key_names_lock_, 0);
}
// the cache's key for a call: its lParam as an unsigned number
std::uintptr_t key_name_key(LONG key_lparam) {
    return static_cast<std::uint32_t>(key_lparam);
}
// the entry's name into `text`, cut to its room and ended with a zero: the characters copied
int key_name_copy(const KeyNameEntry* entry, LPWSTR text, int capacity) {
    if (capacity <= 0) {
        return 0;
    }
    int copied = entry->length < capacity - 1 ? entry->length : capacity - 1;
    std::memcpy(text, entry->name, copied * sizeof(wchar_t));
    text[copied] = 0;
    return copied;
}
// The key's cached name copied into `text` (room for `capacity` characters, the zero included): the characters copied,
// or -1 when the key has no answer younger than kKeyNameKeepMs
int key_name_read(LONG key_lparam, LPWSTR text, int capacity) {
    int copied = -1;
    key_names_lock();
    if (const std::uint32_t* position = key_name_positions_.find(key_name_key(key_lparam))) {
        const KeyNameEntry* entry = &key_names_[*position];
        if (GetTickCount() - entry->stored_ms <= kKeyNameKeepMs) {
            copied = key_name_copy(entry, text, capacity);
        }
    }
    key_names_unlock();
    return copied;
}
// A new answer's room for the key (under the lock); null when the memory for it cannot be had: the key is then not
// cached and its calls go to Windows
KeyNameEntry* key_name_entry_add(std::uintptr_t key) {
    std::uint32_t* position = key_name_positions_.insert(key);
    if (!position) {
        return nullptr;
    }
    KeyNameEntry* entry = key_names_.push();
    if (!entry) {
        key_name_positions_.erase(key);
        return nullptr;
    }
    *position = static_cast<std::uint32_t>(key_names_.count() - 1);
    return entry;
}
// The key's answer kept, or refreshed: the name's `length` characters, cut to the cache's room. Nothing is kept once
// key_name_remove has taken the patches out and given the cache back.
void key_name_store(LONG key_lparam, const wchar_t* name, int length) {
    const std::uintptr_t key = key_name_key(key_lparam);
    key_names_lock();
    KeyNameEntry* entry = nullptr;
    if (const std::uint32_t* position = key_name_positions_.find(key)) {
        entry = &key_names_[*position];
    } else if (key_name_patch_count_) {
        entry = key_name_entry_add(key);
    }
    if (entry) {
        entry->stored_ms = GetTickCount();
        entry->length = length < kKeyNameChars - 1 ? length : kKeyNameChars - 1;
        std::memcpy(entry->name, name, entry->length * sizeof(wchar_t));
        entry->name[entry->length] = 0;
    }
    key_names_unlock();
}
// GetKeyNameTextW and GetKeyNameTextA as the patched modules call them: the cached name when the key has one young
// enough, Windows' answer otherwise, which is kept when it fits the cache's room. The cache holds wide names; the A
// form converts on the way in and out.
int WINAPI h_GetKeyNameTextW(LONG key_lparam, LPWSTR text, int capacity) {
    EntryGuard guard;
    if (lagb_input_key_names && text) {
        const int copied = key_name_read(key_lparam, text, capacity);
        if (copied >= 0) {
            LAGB_DEBUG_ONLY(debug_key_name_cached());
            return copied;
        }
    }
    // a debug build's `debug slowlog` counts the calls and times the original
    LAGB_DEBUG_ONLY(const unsigned long long original_start = __rdtsc());
    int length = key_name_original_w_(key_lparam, text, capacity);
    LAGB_DEBUG_ONLY(debug_key_name_original(__rdtsc() - original_start));
    if (lagb_input_key_names && text && length >= 0 && length < capacity && length < kKeyNameChars - 1) {
        key_name_store(key_lparam, text, length);
    }
    return length;
}
int WINAPI h_GetKeyNameTextA(LONG key_lparam, LPSTR text, int capacity) {
    EntryGuard guard;
    if (lagb_input_key_names && text && capacity > 1) {
        wchar_t wide[kKeyNameChars];
        const int copied = key_name_read(key_lparam, wide, kKeyNameChars);
        if (copied >= 0) {
            int converted = WideCharToMultiByte(CP_ACP, 0, wide, copied, text, capacity - 1, nullptr, nullptr);
            if (converted > 0) {
                text[converted] = 0;
                LAGB_DEBUG_ONLY(debug_key_name_cached());
                return converted;
            }
        }
    }
    LAGB_DEBUG_ONLY(const unsigned long long original_start = __rdtsc());
    int length = key_name_original_a_(key_lparam, text, capacity);
    LAGB_DEBUG_ONLY(debug_key_name_original(__rdtsc() - original_start));
    if (lagb_input_key_names && text && length > 0 && length < capacity && length < kKeyNameChars - 1) {
        wchar_t wide[kKeyNameChars];
        int widened = MultiByteToWideChar(CP_ACP, 0, text, length, wide, kKeyNameChars - 1);
        if (widened > 0) {
            key_name_store(key_lparam, wide, widened);
        }
    }
    return length;
}
// Finds one import of a module by DLL and function name: its slot in the module's import table, or null.
void** import_slot_find(HMODULE module, const char* dll_name, const char* function_name) {
    if (!module) {
        return nullptr;
    }
    const std::uint8_t* base = reinterpret_cast<const std::uint8_t*>(module);
    const IMAGE_DOS_HEADER* dos_header = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos_header->e_magic != IMAGE_DOS_SIGNATURE) {
        return nullptr;
    }
    const IMAGE_NT_HEADERS32* nt_headers = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos_header->e_lfanew);
    if (nt_headers->Signature != IMAGE_NT_SIGNATURE) {
        return nullptr;
    }
    const IMAGE_DATA_DIRECTORY& imports = nt_headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress) {
        return nullptr;
    }
    for (
        const IMAGE_IMPORT_DESCRIPTOR* descriptor = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(
            base + imports.VirtualAddress);
        descriptor->Name;
        ++descriptor) {
        if (_stricmp(reinterpret_cast<const char*>(base + descriptor->Name), dll_name) != 0) {
            continue;
        }
        const IMAGE_THUNK_DATA32* names = reinterpret_cast<const IMAGE_THUNK_DATA32*>(
            base + (descriptor->OriginalFirstThunk ? descriptor->OriginalFirstThunk : descriptor->FirstThunk));
        IMAGE_THUNK_DATA32* thunks = reinterpret_cast<IMAGE_THUNK_DATA32*>(
            const_cast<std::uint8_t*>(base) + descriptor->FirstThunk);
        for (int import = 0; names[import].u1.AddressOfData; ++import) {
            if (names[import].u1.Ordinal & IMAGE_ORDINAL_FLAG32) {
                continue;
            }
            const IMAGE_IMPORT_BY_NAME* import_name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(
                base + names[import].u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(import_name->Name), function_name) == 0) {
                return reinterpret_cast<void**>(&thunks[import].u1.Function);
            }
        }
    }
    return nullptr;
}
// The key-name hooks put in: each listed module's imports of the two functions point at the hooks, the slots and what
// they held kept for key_name_remove.
void key_name_install() {
    // once: a second pass would record our own hooks as the originals, and key_name_remove would put them back into
    // the import tables after the DLL is gone
    if (key_name_patch_count_ || lagb_teardown_done) {
        return;
    }
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (!user32) {
        return;
    }
    key_name_original_a_ = exported_function<GetKeyNameTextAFn>(user32, "GetKeyNameTextA");
    key_name_original_w_ = exported_function<GetKeyNameTextWFn>(user32, "GetKeyNameTextW");
    for (const char* module_name : kKeyNameModules) {
        // the A form first, then the W form
        for (int wide_form = 0; wide_form < kKeyNameFunctions; ++wide_form) {
            void** slot = import_slot_find(
                GetModuleHandleA(module_name), "user32.dll", wide_form ? "GetKeyNameTextW" : "GetKeyNameTextA");
            if (!slot) {
                continue;
            }
            void* hook = wide_form
                ? reinterpret_cast<void*>(&h_GetKeyNameTextW)
                : reinterpret_cast<void*>(&h_GetKeyNameTextA);
            key_name_patches_[key_name_patch_count_].slot = slot;
            key_name_patches_[key_name_patch_count_].original = *slot;
            if (
                write_code(
                    reinterpret_cast<std::uint8_t*>(slot), reinterpret_cast<const std::uint8_t*>(&hook), sizeof(void*))
            ) {
                ++key_name_patch_count_;
            }
        }
    }
}
// the key-name hooks out: every patched import slot holds what it held before
void key_name_remove() {
    for (int patch = 0; patch < key_name_patch_count_; ++patch) {
        write_code(
            reinterpret_cast<std::uint8_t*>(key_name_patches_[patch].slot),
            reinterpret_cast<const std::uint8_t*>(&key_name_patches_[patch].original),
            sizeof(void*));
    }
    key_name_patch_count_ = 0;
}
// The unload's second half (teardown_release), the patches out: the key-name cache and the keyboards given back, each
// under its lock. A call still inside a hook then finds them empty and keeps nothing (key_name_store keeps a new key
// only while key_name_patch_count_ says the patches are in, direct_input_keyboard_record a keyboard only while
// direct_input_object_table_ says the tables are hooked).
void input_release() {
    key_names_lock();
    key_names_.release();
    key_name_positions_.release();
    key_names_unlock();
    direct_input_keyboards_lock();
    direct_input_keyboards_.release();
    direct_input_keyboards_unlock();
}
}  // namespace
