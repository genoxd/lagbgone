// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
namespace {
// ---- the step hand-out's call sites, found at install: their return addresses by the step each one gets ---------
// return addresses of loop-count sites
constexpr int kLoopSiteCapacity = 64;
std::uintptr_t loop_return_addresses_[kLoopSiteCapacity];
int loop_site_count_ = 0;
// return addresses of counter sites
constexpr int kStreamSiteCapacity = 256;
std::uintptr_t stream_return_addresses_[kStreamSiteCapacity];
int stream_site_count_ = 0;
// return addresses of sites that spend the step once per sample: they get the native 30 fps step
constexpr int kNativeSiteCapacity = 16;
std::uintptr_t native_return_addresses_[kNativeSiteCapacity];
int native_site_count_ = 0;
// return addresses of sites whose integer arithmetic on the step differs between one tick and two: the pulse stream, 2
// ticks on pulse frames and 0 on the others
constexpr int kPulseSiteCapacity = 16;
std::uintptr_t pulse_return_addresses_[kPulseSiteCapacity];
int pulse_site_count_ = 0;
// return addresses of scripted-walk arrival tests: the walk completes only when one frame's travel covers the remaining
// distance, and the collision floor re-opens the height gap every frame, so the test sees at least 3 ticks, the stock
// 30 fps hiccup frame that completes it
constexpr int kArrivalSiteCapacity = 16;
std::uintptr_t arrival_return_addresses_[kArrivalSiteCapacity];
int arrival_site_count_ = 0;
// what the install found of site_table.h: its functions, their sites, and the sites the table lists
int site_functions_found_ = 0;
int site_sites_found_ = 0;
int site_sites_total_ = 0;
// site_table.h's classes, one letter a site
constexpr char kLoopSiteClass = 'L';  // a loop count
constexpr char kStreamSiteClass = 'S';  // a counter: the 60 Hz stream
constexpr char kNativeSiteClass = 'N';  // spent once per sample: the native 30 fps step
constexpr char kPulseSiteClass = 'P';  // the pulse stream
constexpr char kArrivalSiteClass = 'A';  // a scripted walk's arrival test
// A call site's return address added to the list of its class in site_table.h (every class not named above is the
// stream's). The capacities above are this file's and the table is a file of its own, so a table grown past one of
// them is refused here and said: false, the site left out (it then gets the fraction, as a site that moved does).
bool site_list_add(char site_class, std::uintptr_t return_address) {
    std::uintptr_t* list = stream_return_addresses_;
    int* count = &stream_site_count_;
    int capacity = kStreamSiteCapacity;
    if (site_class == kLoopSiteClass) {
        list = loop_return_addresses_;
        count = &loop_site_count_;
        capacity = kLoopSiteCapacity;
    } else if (site_class == kNativeSiteClass) {
        list = native_return_addresses_;
        count = &native_site_count_;
        capacity = kNativeSiteCapacity;
    } else if (site_class == kPulseSiteClass) {
        list = pulse_return_addresses_;
        count = &pulse_site_count_;
        capacity = kPulseSiteCapacity;
    } else if (site_class == kArrivalSiteClass) {
        list = arrival_return_addresses_;
        count = &arrival_site_count_;
        capacity = kArrivalSiteCapacity;
    }
    if (*count >= capacity) {
        engine_failure(kFailureSetup, "step site lists");  // a list is full: its capacity no longer covers the table
        return false;
    }
    list[(*count)++] = return_address;
    return true;
}
}  // namespace
