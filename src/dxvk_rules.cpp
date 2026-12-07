// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include <cctype>
#include <cstdlib>
namespace {
// ---- two refusals of DXVK, lifted on the builds the table holds -----------------------------------------------------
// DXVK refuses a Direct3D 8 game what Direct3D 8 did not have: from 2.5.2 on a pixel shader above version 1.4, and
// from 2.7 on a texture of a format of Direct3D 9 alone, INTZ among them. The haze pass needs both (its two ps_3_0
// shaders, and the depth texture it and the effects layer read), and DXVK's Direct3D 9 half, which does the work for
// its Direct3D 8 half, makes both for a Direct3D 9 program. So the engine changes the two tests in the loaded DXVK:
//   the shader test   in d3d9.dll the jump taken for "not a Direct3D 8 game" is always taken, which leaves the test
//                     every Direct3D 9 program gets; in 2.5.2 and 2.5.3, which test the version in d3d8.dll, the two
//                     jumps to the error are taken out
//   the depth test    in d3d8.dll's CreateTexture the compare with INTZ compares with DF24, a format the same list
//                     refuses already: INTZ passes and every other format fares as before
// Only on the builds the table holds (dxvk_builds.h, which tools/dxvk_rules.py makes from the 32-bit files of
// DXVK's own releases and of its fork DXVK-Sarek's): a build is known by the link time and checksum in the headers
// of its two files, and nothing is written unless the bytes at every one of its rules' places are that build's.
// Any other build is left as it is and refuses what it refuses; haze_layer_check then finds so, and the player is
// told.
constexpr int kDxvkRulesMost = 2;  // a build's rules: the shader test and the depth test
struct DxvkBuild {
    const char* release;
    DWORD d3d9_link_time;
    DWORD d3d9_checksum;
    DWORD d3d8_link_time;
    DWORD d3d8_checksum;
    const char* rules[kDxvkRulesMost];  // each as dxvk_builds.h says; null: the build has no such rule
};
#include "dxvk_builds.h"
constexpr int kDxvkRuleBytesMost = 160;  // room for a rule's bytes; tools/dxvk_rules.py refuses a longer rule
// A rule as the table's text gives it, and where its bytes lie in the loaded file.
struct DxvkRule {
    char file;  // '9': d3d9.dll; '8': d3d8.dll
    std::uint32_t offset_in_file;
    std::uint8_t expected[kDxvkRuleBytesMost];
    int expected_size;
    int change_at;  // where among the expected bytes the change starts
    std::uint8_t replacement[kDxvkRuleBytesMost];
    int replacement_size;
    std::uint8_t* at;
};
// A change in force: where, and DXVK's own bytes there.
struct DxvkChange {
    std::uint8_t* at;
    std::uint8_t original[kDxvkRuleBytesMost];
    int size;
};
DxvkChange dxvk_changes_[kDxvkRulesMost];
int dxvk_change_count_ = 0;
const DxvkBuild* dxvk_build_ = nullptr;  // the build whose rules are lifted; null: none
bool dxvk_rules_asked_ = false;

// The bytes a run of hex digits spells, the text left at the first character past the run: their count, or -1 for a
// run of an odd length or of more bytes than the room.
int dxvk_rule_bytes(const char** text, std::uint8_t* bytes, int room) {
    const char* at = *text;
    int count = 0;
    while (std::isxdigit(static_cast<unsigned char>(at[0])) && std::isxdigit(static_cast<unsigned char>(at[1]))) {
        if (count == room) {
            return -1;
        }
        const char pair[3] = { at[0], at[1], 0 };
        bytes[count++] = static_cast<std::uint8_t>(std::strtoul(pair, nullptr, 16));
        at += 2;
    }
    if (std::isxdigit(static_cast<unsigned char>(*at))) {
        return -1;
    }
    *text = at;
    return count;
}
// A rule's text into its parts: the file, the offset in it (hex), the expected bytes, where the change starts
// (decimal) and the bytes written, a space between each. False for a text that is not that.
bool dxvk_rule_parse(const char* text, DxvkRule* rule) {
    char* end = nullptr;
    rule->file = text[0];
    if ((rule->file != '8' && rule->file != '9') || text[1] != ' ') {
        return false;
    }
    rule->offset_in_file = static_cast<std::uint32_t>(std::strtoul(text + 2, &end, 16));
    if (end == text + 2 || *end != ' ') {
        return false;
    }
    const char* at = end + 1;
    rule->expected_size = dxvk_rule_bytes(&at, rule->expected, kDxvkRuleBytesMost);
    if (rule->expected_size <= 0 || *at != ' ') {
        return false;
    }
    rule->change_at = static_cast<int>(std::strtoul(at + 1, &end, 10));
    if (end == at + 1 || *end != ' ') {
        return false;
    }
    at = end + 1;
    rule->replacement_size = dxvk_rule_bytes(&at, rule->replacement, kDxvkRuleBytesMost);
    return rule->replacement_size > 0 && *at == 0 && rule->change_at + rule->replacement_size <= rule->expected_size;
}
// The link time and checksum in a loaded file's header; false for no file, or one whose header cannot be read.
bool dxvk_file_header(HMODULE file, DWORD* link_time, DWORD* checksum) {
    const std::uint8_t* base = reinterpret_cast<const std::uint8_t*>(file);
    const IMAGE_DOS_HEADER* dos_header = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (!base || IsBadReadPtr(dos_header, sizeof(*dos_header)) || dos_header->e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    const IMAGE_NT_HEADERS32* header = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos_header->e_lfanew);
    if (IsBadReadPtr(header, sizeof(*header)) || header->Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }
    *link_time = header->FileHeader.TimeDateStamp;
    *checksum = header->OptionalHeader.CheckSum;
    return true;
}
HMODULE dxvk_file(char file) {
    return GetModuleHandleA(file == '9' ? "d3d9.dll" : "d3d8.dll");
}
// The table's entry for the DXVK that is loaded; null when its two files are not both there, or are not both one of
// the table's builds.
const DxvkBuild* dxvk_build_find() {
    DWORD d3d9_link_time = 0;
    DWORD d3d9_checksum = 0;
    DWORD d3d8_link_time = 0;
    DWORD d3d8_checksum = 0;
    if (
        !dxvk_file_header(dxvk_file('9'), &d3d9_link_time, &d3d9_checksum)
            || !dxvk_file_header(dxvk_file('8'), &d3d8_link_time, &d3d8_checksum)) {
        return nullptr;
    }
    for (const DxvkBuild& build : kDxvkBuilds) {
        if (
            build.d3d9_link_time == d3d9_link_time
                && build.d3d9_checksum == d3d9_checksum
                && build.d3d8_link_time == d3d8_link_time
                && build.d3d8_checksum == d3d8_checksum) {
            return &build;
        }
    }
    return nullptr;
}
// The unload, and a lift that could not be finished: DXVK's own bytes back, the last change first.
void dxvk_rules_restore() {
    while (dxvk_change_count_ > 0) {
        const DxvkChange& change = dxvk_changes_[--dxvk_change_count_];
        write_code(change.at, change.original, static_cast<std::size_t>(change.size));
    }
    dxvk_build_ = nullptr;
    dxvk_rules_asked_ = false;
}
// Once a load, at the first frame after the start (h_Present, before haze_layer_check asks the device): the loaded
// DXVK's rules lifted when it is one of the table's builds. On the render thread, which is the thread that calls
// into DXVK: no shader or texture is being made while the bytes change.
void dxvk_rules_first_frame() {
    if (dxvk_rules_asked_ || !engine_started_) {
        return;
    }
    dxvk_rules_asked_ = true;
    const DxvkBuild* build = dxvk_build_find();
    if (!build) {
        return;
    }
    // every rule's place must hold the build's bytes before anything is written
    DxvkRule rules[kDxvkRulesMost];
    int rule_count = 0;
    for (const char* text : build->rules) {
        if (!text) {
            break;
        }
        DxvkRule& rule = rules[rule_count];
        const bool parsed = dxvk_rule_parse(text, &rule);
        std::uint8_t* base = parsed ? reinterpret_cast<std::uint8_t*>(dxvk_file(rule.file)) : nullptr;
        rule.at = base ? base + rule.offset_in_file : nullptr;
        if (
            !rule.at
                || IsBadReadPtr(rule.at, static_cast<UINT_PTR>(rule.expected_size))
                || std::memcmp(rule.at, rule.expected, static_cast<std::size_t>(rule.expected_size)) != 0) {
            engine_failure(kFailureMatch, "DXVK build");
            return;
        }
        ++rule_count;
    }
    for (int index = 0; index < rule_count; ++index) {
        const DxvkRule& rule = rules[index];
        DxvkChange& change = dxvk_changes_[dxvk_change_count_];
        change.at = rule.at + rule.change_at;
        change.size = rule.replacement_size;
        std::memcpy(change.original, rule.expected + rule.change_at, static_cast<std::size_t>(change.size));
        if (!write_code(change.at, rule.replacement, static_cast<std::size_t>(rule.replacement_size))) {
            engine_failure(kFailureSetup, "DXVK rules");
            dxvk_rules_restore();
            dxvk_rules_asked_ = true;
            return;
        }
        ++dxvk_change_count_;
    }
    dxvk_build_ = build;
}
// The release of the build whose rules are lifted, for the Lua's status; an empty text for none.
const char* dxvk_build_release() {
    return dxvk_build_ ? dxvk_build_->release : "";
}
}  // namespace
