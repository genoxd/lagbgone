// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.

// Every word `debug` takes, with its arguments: the answer to a word it does not know (a chat line carries this length:
// the client's chat log holds lagbgone lines of over 2,000 characters whole)
constexpr const char* kDebugWords =
    "frames | hazeidle | hazecost [N] | hazekinds | hazeneed | hazespots | hazelog | hazemiss | hazet [N] | "
    "hazecopies 0|1 | hazeverify | hazelayer [refused] | hazedump <path prefix> [skip [every [count]]] | "
    "hazepair <path prefix> [nodraw] [skip [every [count]]] | grab N [every] | grabseq <every> <count> | "
    "pair2 N [original] | ringfreeze [N] [same] | layer | shader | oldmap | onecopy on|off | pieces | flips | "
    "trim on|off | trimcheck | trimreads | sprites on | sprites | alphacut on|off [ref N] [func N] [scale X] "
    "[znever] | particles on|off | repeats on|off | alt alphacut|particles|trim|sum|off | alt | calls | slowlog | "
    "slowlog off | longlog <ms> | longlog | slowest | recv on|off | sites <offset, hex> <bytes, hex> | sites off | "
    "tables [forget] | releases | unload hold | overflow";

int lua_api_debug(lua_State* L) {
    const char* a = luaL_optstring(L, 1, "");
    if ((!std::strncmp(a, "hazedump ", 9) || !std::strncmp(a, "hazepair ", 9)) && a[9]) {
        if (InterlockedCompareExchange(&debug_haze_arming_pending_, 0, 0)) {
            lua_pushstring(L, "haze: the arming asked before is not taken yet; ask again after a frame");
            return 1;
        }
        DebugHazeArming& asked = debug_haze_arming_;
        asked.pair = !std::strncmp(a, "hazepair", 8);
        asked.no_draw = false;
        // hazepair: the word `nodraw` taken out wherever it stands after the prefix
        char words[240];
        snprintf(words, sizeof(words), "%s", a + 9);
        for (char* w = words; asked.pair && (w = std::strstr(w, " nodraw")) != nullptr; ) {
            if (w[7] && w[7] != ' ') {
                ++w;
                continue;
            }
            asked.no_draw = true;
            std::memmove(w, w + 7, std::strlen(w + 7) + 1);
        }
        asked.skip = 0;
        asked.every = 1;
        asked.count = 1;
        sscanf(words, "%199s %d %d %d", asked.prefix, &asked.skip, &asked.every, &asked.count);
        if (asked.every < 1) {
            asked.every = 1;
        }
        InterlockedExchange(&debug_haze_arming_pending_, 1);
        lua_pushfstring(
            L,
            "haze %s armed: %s%s, haze frame %d then every %d, %d frames (fx share %s, fx lowres %s), from the frame's "
                "start",
            asked.pair ? "pair" : "dump",
            asked.prefix,
            asked.no_draw ? " nodraw" : "",
            asked.skip,
            asked.every,
            asked.count,
            lagb_capshare ? "ON" : "off",
            lagb_layer_mode ? "ON" : "off");
    } else if (!std::strcmp(a, "frames")) {
        char text[2000];
        int n = 0;
        if (debug_frame_count_) {
            n = snprintf(
                text,
                sizeof(text),
                "%u frames, mean %.1f fps, slowest single frame %.2f ms = %.1f fps",
                debug_frame_count_,
                debug_frame_count_ / debug_frame_sum_,
                debug_frame_max_ * 1e3,
                1.0 / debug_frame_max_);
        } else {
            n = snprintf(text, sizeof(text), "no frames counted yet");
        }
        if (debug_haze_count_) {
            snprintf(
                text + n,
                sizeof(text) - n,
                "; of them %u with haze: mean %.1f fps, slowest %.2f ms = %.1f fps; haze runs drawn "
                    "by the pass %u, left to the fan batch %u; their steps %u, of them run in the client %u",
                debug_haze_count_,
                debug_haze_count_ / debug_haze_sum_,
                debug_haze_max_ * 1e3,
                1.0 / debug_haze_max_,
                debug_runs_taken_,
                debug_runs_left_,
                debug_run_steps_,
                debug_run_steps_ran_);
        }
        {
            const int at = static_cast<int>(std::strlen(text));
            snprintf(
                text + at,
                sizeof(text) - at,
                "; the pass made its targets %u times, the slowest frame in which it did %.2f ms",
                debug_made_count_,
                debug_made_max_ * 1e3);
        }
        {
            int at = static_cast<int>(std::strlen(text));
            at += snprintf(text + at, sizeof(text) - at, "; haze bursts %d:", debug_burst_count_);
            for (int i = 0; i < debug_burst_count_ && at < static_cast<int>(sizeof(text)) - 90; ++i) {
                const DebugBurst& b = debug_burst_[i];
                at += snprintf(
                    text + at,
                    sizeof(text) - at,
                    " [at %.1f s, %u frames, %.4f s, slowest %.2f ms]",
                    b.at,
                    b.count,
                    b.sum,
                    b.max * 1e3);
            }
        }
        if (debug_breakdown_count_) {
            const DebugBreakdown& m = debug_breakdown_max_;
            const DebugBreakdown& t = debug_breakdown_sum_;
            const double n_ = debug_breakdown_count_;
            const int at = static_cast<int>(std::strlen(text));
            snprintf(
                text + at,
                sizeof(text) - at,
                "; breakdown: slowest %.2f ms (haze frame %u of %u): hooks %.2f driver %.2f present %.2f "
                    "calls-run %.2f calls-skipped %.2f pass %.2f | run %.0f skipped %.0f captures %.0f to-pass "
                    "%.0f to-batch %.0f; mean %.2f ms: hooks %.2f driver %.2f present %.2f calls-run %.2f "
                    "calls-skipped %.2f pass %.2f | run %.1f skipped %.1f captures %.1f to-pass %.1f to-batch %.1f",
                m.ms,
                m.at + 1,
                debug_breakdown_count_,
                m.hooks,
                m.driver,
                m.present,
                m.run_ms,
                m.skip_ms,
                m.pass_ms,
                m.run_count,
                m.skip_count,
                m.quads,
                m.taken,
                m.left,
                t.ms / n_,
                t.hooks / n_,
                t.driver / n_,
                t.present / n_,
                t.run_ms / n_,
                t.skip_ms / n_,
                t.pass_ms / n_,
                t.run_count / n_,
                t.skip_count / n_,
                t.quads / n_,
                t.taken / n_,
                t.left / n_);
        }
        if (debug_breakdown_count_) {
            const DebugBreakdown& m = debug_breakdown_max_;
            const int at = static_cast<int>(std::strlen(text));
            snprintf(
                text + at,
                sizeof(text) - at,
                "; slowest frame top hooks (id ms): %d %.2f, %d %.2f, %d %.2f, %d %.2f, %d %.2f, %d %.2f",
                m.top_id[0],
                m.top_ms[0],
                m.top_id[1],
                m.top_ms[1],
                m.top_id[2],
                m.top_ms[2],
                m.top_id[3],
                m.top_ms[3],
                m.top_id[4],
                m.top_ms[4],
                m.top_id[5],
                m.top_ms[5]);
            const int at2 = static_cast<int>(std::strlen(text));
            snprintf(
                text + at2,
                sizeof(text) - at2,
                "; its timed steps: probe flush %.2f, zone record %.2f, zone flush %.2f, batch read %.2f",
                m.part[0],
                m.part[1],
                m.part[2],
                m.part[3]);
        }
        if (debug_breakdown_count_) {
            const DebugBreakdown& m = debug_breakdown_max_;
            const DebugBreakdown& t = debug_breakdown_sum_;
            const double n_ = debug_breakdown_count_;
            const int at = static_cast<int>(std::strlen(text));
            snprintf(
                text + at,
                sizeof(text) - at,
                "; particle draws %s: slowest frame %.0f draws, %.0f triangles, boxes of %.0f cover "
                    "%.2f screens; mean %.1f draws, %.1f triangles, boxes of %.1f cover %.2f screens",
                debug_particle_drop_ ? "LEFT OUT" : "drawn",
                m.parts,
                m.part_triangles,
                m.part_boxed,
                m.part_area,
                t.parts / n_,
                t.part_triangles / n_,
                t.part_boxed / n_,
                t.part_area / n_);
        }
        // the counts start again at the next frame's start (debug_frames_reset), on the render thread that keeps them
        InterlockedExchange(&debug_frames_reset_asked_, 1);
        lua_pushstring(L, text);
    } else if (!std::strncmp(a, "recv", 4)) {
        debug_receive_set(!std::strstr(a, "off"));
        lua_pushfstring(
            L,
            "the client's recvfrom: %d import slot(s) timed; /proc files open: %d of 3",
            debug_receive_slots_,
            debug_process_ok_);
    } else if (!std::strncmp(a, "sites", 5)) {
        unsigned off = 0, size = 0;
        if (std::strstr(a, "off")) {
            debug_site_requested_kind_ = 2;
            lua_pushstring(L, "every re-pointed call goes back at this frame's end");
        } else if (sscanf(a + 5, "%x %x", &off, &size) == 2 && size) {
            debug_site_requested_[0] = off;
            debug_site_requested_[1] = size;
            debug_site_requested_kind_ = 1;
            char text[160];
            snprintf(
                text,
                sizeof(text),
                "the calls in FFXiMain.dll + 0x%x to 0x%x are timed from this frame's end; %d sites before them",
                off,
                off + size,
                debug_site_entries_);
            lua_pushstring(L, text);
        } else {
            lua_pushfstring(
                L,
                "usage: debug sites <offset in FFXiMain.dll, hex> <bytes, hex> | debug sites off   (%d sites now)",
                debug_site_entries_);
        }
    } else if (!std::strcmp(a, "slowlog off")) {
        debug_gap_on_ = false;
        debug_gap_out_ = 0;
        debug_mark_depth_ = 0;
        lua_pushstring(L, "the hook timers are off");
    } else if (!std::strcmp(a, "slowlog")) {
        debug_gap_on_ = true;
        FILE* f = fopen("C:/lagb_haze/slowlog.txt", "w");
        const int n = debug_slow_count_;
        if (f) {
            fprintf(
                f,
                "normal %llu frames: key-name calls %.2f a frame, %.2f answered by the cache, "
                    "%.4f ms a frame; longest stretch between two of our hooks %.3f ms a frame\n",
                debug_normal_frames_,
                debug_normal_frames_ ? static_cast<double>(debug_normal_key_name_calls_) / debug_normal_frames_ : 0.0,
                debug_normal_frames_ ? static_cast<double>(debug_normal_key_name_hits_) / debug_normal_frames_ : 0.0,
                debug_normal_frames_ ? debug_normal_key_name_ms_ / debug_normal_frames_ : 0.0,
                debug_normal_frames_ ? debug_normal_gap_ms_ / debug_normal_frames_ : 0.0);
            fprintf(
                f,
                "normal first calls (id@return address), FFXiMain.dll at %p:",
                static_cast<void*>(GetModuleHandleA("FFXiMain.dll")));
            for (int k = 0; k < 6; ++k) {
                fprintf(f, " %u@%08x", debug_normal_id_[k], debug_normal_return_addresses_[k]);
            }
            fprintf(f, "\n");
            for (int k = 0; k < 6; ++k) {  // the module each of those return addresses lies in
                HMODULE m = nullptr;
                char name[MAX_PATH] = "?";
                if (
                    GetModuleHandleExA(
                        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                        reinterpret_cast<LPCSTR>(static_cast<std::uintptr_t>(debug_normal_return_addresses_[k])),
                        &m)
                        && m) {
                    GetModuleFileNameA(m, name, MAX_PATH);
                }
                fprintf(
                    f,
                    "caller %d: id %u, %08x = %s + 0x%x\n",
                    k + 1,
                    debug_normal_id_[k],
                    debug_normal_return_addresses_[k],
                    name,
                    m ? debug_normal_return_addresses_[k] - static_cast<unsigned>(
                        reinterpret_cast<std::uintptr_t>(m)) : 0u);
            }
            fprintf(
                f,
                "hooked game function of sh_zone_hook: %08x (FFXiMain.dll + 0x%x)\n",
                static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(zone_tick_hook_.function)),
                static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(zone_tick_hook_.function)) -
                    static_cast<unsigned>( reinterpret_cast<std::uintptr_t>(GetModuleHandleA("FFXiMain.dll"))));
            for (int w = 0; w < 2; ++w) {
                fprintf(
                    f,
                    "chain at call %d, last normal frame (FFXiMain %08x-%08x, Hook.dll %08x-%08x):",
                    w + 2,
                    debug_module_low_[0],
                    debug_module_high_[0],
                    debug_module_low_[1],
                    debug_module_high_[1]);
                for (int k = 0; k < 24 && debug_chain_[w][k]; ++k) {
                    fprintf(f, " %08x", debug_chain_[w][k]);
                }
                fprintf(f, "\n");
            }
            if (debug_chain_have_) {
                for (int w = 0; w < 2; ++w) {
                    fprintf(f, "chain at call %d, SLOW frame:", w + 2);
                    for (int k = 0; k < 24 && debug_chain_slow_[w][k]; ++k) {
                        fprintf(f, " %08x", debug_chain_slow_[w][k]);
                    }
                    fprintf(f, "\n");
                }
            }
            debug_chain_have_ = false;
            {
                const double hz = debug_time_stamp_counter_seconds_ > 0 ? static_cast<double>(
                    debug_time_stamp_counter_sum_) / debug_time_stamp_counter_seconds_ : 1.0;
                fprintf(
                    f,
                    "entries in the longest such stretch (%.3f ms):",
                    static_cast<double>(debug_mark_slow_gap_) / hz * 1e3);
                HMODULE self = nullptr;
                GetModuleHandleExA(
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<LPCSTR>(&debug_entry_out),
                    &self);
                // the thunk's `call hook` ends at r
                for (int k = 0; k < debug_mark_slow_count_; ++k) {
                    const unsigned r = debug_mark_slow_[k].return_address;
                    int rel = 0;
                    std::memcpy(&rel, reinterpret_cast<const void*>(static_cast<std::uintptr_t>(r - 4)), 4);
                    fprintf(
                        f,
                        " [in %.3f out %.3f depth %d from %08x hook +0x%x]",
                        static_cast<double>(debug_mark_slow_[k].at) / hz * 1e3,
                        static_cast<double>(debug_mark_slow_[k].out) / hz * 1e3,
                        debug_mark_slow_[k].depth,
                        r,
                        r + static_cast<unsigned>(rel) - static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(self)));
                }
                fprintf(f, "\n");
                for (int k = 0; k < debug_stretch_count_; ++k) {
                    fprintf(
                        f,
                        "stretch %llu %.3f\n",
                        (debug_stretch_[k].when - 116444736000000000ULL) / 10000ULL,
                        debug_stretch_[k].ms);
                }
                fprintf(
                    f,
                    "recv calls %llu, /proc files %d, kept %d\n",
                    debug_receive_calls_,
                    debug_process_ok_,
                    debug_receive_log_count_);
                for (int k = 0; k < debug_receive_log_count_; ++k) {
                    const DebugReceive& r = debug_receive_log_[k];
                    fprintf(
                        f,
                        "recv %llu %.3f ret %d err %d run %.3f wait %.3f slices "
                            "%llu utime %llu stime %llu vol %llu invol %llu\n",
                        (r.when - 116444736000000000ULL) / 10000ULL,
                        r.ms,
                        r.result,
                        r.error,
                        r.process_during_call.run / 1e6,
                        r.process_during_call.wait / 1e6,
                        r.process_during_call.slices,
                        r.process_during_call.user_time,
                        r.process_during_call.system_time,
                        r.process_during_call.voluntary_switches,
                        r.process_during_call.involuntary_switches);
                }
                debug_receive_log_count_ = 0;
                debug_receive_calls_ = 0;
                fprintf(f, "sites %d\n", debug_site_entries_);
                for (int k = 0; k < debug_site_entries_; ++k) {
                    fprintf(
                        f,
                        "site %d at +0x%x calls +0x%x; calls in the longest stretch: %u\n",
                        k,
                        debug_site_[k].offset,
                        debug_site_[k].target,
                        debug_site_count_slow_[k]);
                }
                for (int k = 0; k < debug_site_foreign_count_; ++k) {
                    fprintf(f, "foreign call at +0x%x to %08x\n", debug_site_foreign_[k][0], debug_site_foreign_[k][1]);
                }
                for (int k = 0; k < debug_site_slow_count_; ++k) {
                    fprintf(
                        f,
                        "hit %.4f %u\n",
                        static_cast<double>(debug_site_slow_[k].time_stamp - debug_site_slow_gap_out_) / hz * 1e3,
                        debug_site_slow_[k].site);
                }
                debug_stretch_count_ = 0;
                debug_mark_slow_gap_ = 0;
                debug_mark_slow_count_ = 0;
                debug_site_slow_count_ = 0;
            }
            for (int i = 0; i < n; ++i) {
                fprintf(f, "first calls:");
                for (int k = 0; k < 6; ++k) {
                    fprintf(f, " %u@%08x", debug_slow_[i].ids[k], debug_slow_[i].return_addresses[k]);
                }
                fprintf(f, "\n");
            }
            for (int i = 0; i < n; ++i) {
                fprintf(
                    f,
                    "%llu %.3f %.3f %.3f %.3f %.3f %u %u %.3f %u %u %u %u %u %u\n",
                    (debug_slow_[i].when - 116444736000000000ULL) / 10000ULL,
                    debug_slow_[i].ms,
                    debug_slow_[i].present_ms,
                    debug_slow_[i].driver_ms,
                    debug_slow_[i].hooks_ms,
                    debug_slow_[i].key_name_ms,
                    debug_slow_[i].key_name_calls,
                    debug_slow_[i].key_name_hits,
                    debug_slow_[i].gap_ms,
                    debug_slow_[i].gap_before,
                    debug_slow_[i].gap_after,
                    debug_slow_[i].gap_at,
                    debug_slow_[i].hook_count,
                    debug_slow_[i].pol_active,
                    debug_slow_[i].pol_frames);
            }
            fclose(f);
        }
        debug_slow_count_ = 0;
        debug_normal_key_name_ms_ = 0;
        debug_normal_gap_ms_ = 0;
        debug_normal_key_name_calls_ = debug_normal_key_name_hits_ = debug_normal_frames_ = 0;
        lua_pushfstring(
            L,
            f
                ? "%d slow frames with no haze written to C:\\lagb_haze\\slowlog.txt"
                : "could not write C:\\lagb_haze\\slowlog.txt (%d dropped)",
            n);
        // the client records its saved state tables again (at the next frame's start); a second `debug tables` after
        // a frame says how many
    } else if (!std::strcmp(a, "tables")) {
        char text[160];
        snprintf(
            text,
            sizeof(text),
            "state tables: last result %d (-2 never asked, -1 the list was not "
                "found or did not check out, else the tables released); asked again now",
            debug_tables_count_);
        debug_tables_requested_ = 1;
        lua_pushstring(L, text);
    } else if (!std::strcmp(a, "tables forget")) {
        debug_tables_requested_ = 2;
        lua_pushstring(L, "state tables: the engine forgets every one it follows and reads the device back after each");
        // start (or go on with) the check of the sprite cut's texture maps, one texture a frame, and print the counts
        // so far
    } else if (!std::strcmp(a, "trimcheck")) {
        debug_trim_check_on_ = true;
        char text[640];
        snprintf(
            text,
            sizeof(text),
            "sprite cut check: %u textures checked, %llu pixels read, %llu of them with "
                "alpha above 0, MISSES (alpha above 0 where the map says nothing can show): %llu; "
                "could not check %u | the cut against the whole sprite: %u rectangles drawn "
                "both ways, %llu pixels compared, pixels with any difference: %llu; colour "
                "values off by 1: %llu, by 2: %llu, by 3: %llu, by more: %llu (largest %u of 255; by pose: upright "
                "%u, at fractional pixels %u, turned %u, in perspective %u)",
            debug_trim_check_count_,
            debug_trim_check_pixels_,
            debug_trim_check_alpha_above_zero_,
            debug_trim_check_misses_,
            debug_trim_check_failures_,
            debug_trim_check_rectangles_,
            debug_trim_check_compared_pixels_,
            debug_trim_check_differing_pixels_,
            debug_trim_check_values_off_by_[0],
            debug_trim_check_values_off_by_[1],
            debug_trim_check_values_off_by_[2],
            debug_trim_check_values_off_by_[3],
            debug_trim_check_largest_difference_,
            debug_trim_check_largest_by_pose_[kTrimCheckUpright],
            debug_trim_check_largest_by_pose_[kTrimCheckFractional],
            debug_trim_check_largest_by_pose_[kTrimCheckTurned],
            debug_trim_check_largest_by_pose_[kTrimCheckPerspective]);
        lua_pushstring(L, text);
        // the slowest frame of every frame since the last `debug frames`, split (needs `cpu on`); nothing is reset
    } else if (!std::strcmp(a, "slowest")) {
        const DebugBreakdown& m = debug_all_max_;
        char text[520];
        snprintf(
            text,
            sizeof(text),
            "slowest of all %u frames: %.2f ms at %.2f s (frame %u), haze in it: %s; "
                "waiting for the card %.2f, the rest of our hooks %.2f, outside our hooks "
                "%.2f; particle draws %.0f; hooks with the most time (id ms): %d %.2f, %d "
                "%.2f, %d %.2f, %d %.2f, %d %.2f, %d %.2f; zone record %.2f, zone flush %.2f",
            debug_all_count_,
            m.ms,
            debug_all_slowest_at_seconds_,
            debug_all_frame_,
            debug_all_haze_ ? "yes" : "no",
            m.part[0],
            m.hooks - m.part[0],
            m.ms - m.hooks,
            m.parts,
            m.top_id[0],
            m.top_ms[0],
            m.top_id[1],
            m.top_ms[1],
            m.top_id[2],
            m.top_ms[2],
            m.top_id[3],
            m.top_ms[3],
            m.top_id[4],
            m.top_ms[4],
            m.top_id[5],
            m.top_ms[5],
            m.part[1],
            m.part[2]);
        lua_pushstring(L, text);
    } else if (!std::strncmp(a, "longlog", 7)) {
        if (a[7]) {
            debug_long_ms_ = std::atof(a + 7);
            debug_long_count_ = 0;
            debug_long_frames_ = 0;
            debug_gap_on_ = true;
            char text[120];
            snprintf(
                text,
                sizeof(text),
                "longlog: every frame over %.1f ms is noted from now (the hook timers are on)",
                debug_long_ms_);
            lua_pushstring(L, text);
        } else {
            FILE* f = fopen("C:/lagb_haze/longlog.txt", "w");
            const int n = debug_long_count_;
            if (f) {
                fprintf(f, "frames %llu, of them over %.1f ms: %d\n", debug_long_frames_, debug_long_ms_, n);
                for (int i = 0; i < n; ++i) {
                    const DebugLong& e = debug_long_[i];
                    fprintf(
                        f,
                        "L at %.4f ms %.3f present %.3f driver %.3f hooks %.3f probe %.3f lock %.3f gap %.3f "
                            "before %u after %u gap_at %u of %u particles %u haze %d top %u %.3f %u %.3f %u %.3f\n",
                        e.at,
                        e.ms,
                        e.present,
                        e.driver,
                        e.hooks,
                        e.probe,
                        e.lock,
                        e.gap,
                        e.before,
                        e.after,
                        e.gap_at,
                        e.gap_sequence,
                        e.parts,
                        e.haze ? 1 : 0,
                        e.top_id[0],
                        e.top_ms[0],
                        e.top_id[1],
                        e.top_ms[1],
                        e.top_id[2],
                        e.top_ms[2]);
                }
                fclose(f);
            }
            debug_long_count_ = 0;
            debug_long_frames_ = 0;
            char text[120];
            snprintf(
                text,
                sizeof(text),
                f
                    ? "longlog: %d frames written to C:\\lagb_haze\\longlog.txt"
                    : "longlog: could not write the file (%d frames)",
                n);
            lua_pushstring(L, text);
        }
        // the sprite cut's first looks at a texture since the last call: how many, the longest, all together
    } else if (!std::strcmp(a, "trimreads")) {
        const double hz = debug_time_stamp_counter_seconds_ > 0 ? static_cast<double>(
            debug_time_stamp_counter_sum_) / debug_time_stamp_counter_seconds_ : 0.0;
        char text[160];
        snprintf(
            text,
            sizeof(text),
            "sprite cut texture reads since the last call: %u, the longest %.3f ms, all together %.3f ms",
            debug_trim_read_count_,
            hz > 0 ? debug_trim_read_longest_ / hz * 1e3 : 0.0,
            hz > 0 ? debug_trim_read_cycles_ / hz * 1e3 : 0.0);
        debug_trim_read_count_ = 0;
        debug_trim_read_cycles_ = 0;
        debug_trim_read_longest_ = 0;
        lua_pushstring(L, text);
        // the slowest haze frame since the last `debug frames`: its haze calls and the time between them; nothing is
        // reset
    } else if (!std::strcmp(a, "pieces")) {
        const DebugBreakdown& m = debug_breakdown_max_;
        char text[420];
        snprintf(
            text,
            sizeof(text),
            "slowest haze frame %.2f ms: haze calls run %.0f in %.3f ms, skipped %.0f in %.3f "
                "ms, the pass %.3f ms; between calls: same piece %u gaps %.3f ms, next piece %u "
                "gaps %.3f ms, other %u gaps %.3f ms; groups to the pass %.0f, to the old path %.0f",
            m.ms,
            m.run_count,
            m.run_ms,
            m.skip_count,
            m.skip_ms,
            m.pass_ms,
            debug_breakdown_gap_count_[0],
            debug_breakdown_gap_ms_[0],
            debug_breakdown_gap_count_[1],
            debug_breakdown_gap_ms_[1],
            debug_breakdown_gap_count_[2],
            debug_breakdown_gap_ms_[2],
            m.taken,
            m.left);
        lua_pushstring(L, text);
        // the whole-frame captures (ring, model and morph hazes) since the last call
    } else if (!std::strcmp(a, "flips")) {
        char text[80];
        snprintf(text, sizeof(text), "whole-frame captures since the last call: %u", debug_flip_count_);
        debug_flip_count_ = 0;
        lua_pushstring(L, text);
    } else if (!std::strncmp(a, "ringfreeze", 10)) {
        debug_freeze_frames_to_wait_ = std::atoi(a + 10);
        if (debug_freeze_frames_to_wait_ < 1) {
            debug_freeze_frames_to_wait_ = 1;
        }
        debug_freeze_same_ = std::strstr(a, "same") != nullptr;
        debug_freeze_way_ = 0;
        debug_freeze_way_to_write_ = 0;
        lua_pushfstring(
            L,
            "ringfreeze: after haze frame %d from now the scene is held for "
                "three frames, written to C:\\lagb_haze\\freeze_1..3.raw (%s)",
            debug_freeze_frames_to_wait_,
            debug_freeze_same_
                ? "all three the build's way"
                : "1 the client's way, 2 the build's, 3 the build's with one copy for a whole run");
        // `debug onecopy on|off`: one copy of the frame for a whole run, the pieces of a whole-frame capture too, for a
        // comparison
    } else if (!std::strncmp(a, "onecopy", 7)) {
        debug_one_copy_ = std::strstr(a, " on") != nullptr;
        lua_pushstring(
            L,
            debug_one_copy_
                ? "onecopy ON: one copy of the frame for a whole run"
                : "onecopy off: the copy is made again after a piece of a whole-frame capture");
        // `debug sprites on`: every DrawPrimitive is noted from now; `debug sprites`: the slowest frame since then,
        // with the two before and the one after, to C:\lagb_haze\sprites.txt, and the notes off
    } else if (!std::strncmp(a, "sprites", 7)) {
        if (std::strstr(a, " on")) {
            InterlockedExchange(&debug_sprites_asked_, kDebugSpritesArm);
            lua_pushstring(
                L,
                "sprites: noting every DrawPrimitive from the frame's start; `debug sprites` writes the slowest frame "
                    "since then");
        } else {
            InterlockedExchange(&debug_sprites_asked_, kDebugSpritesWrite);
            lua_pushstring(
                L,
                "sprites: the slowest frame since `sprites on` and its neighbours are written to "
                    "C:\\lagb_haze\\sprites.txt at the frame's start (its first line gives that frame's time)");
        }
        // `debug trim off`: the client's sprite draws are left whole; `debug trim on`: cut again
    } else if (!std::strncmp(a, "trim", 4)) {
        debug_trim_off_ = std::strstr(a, "off") != nullptr;
        lua_pushstring(L, debug_trim_off_ ? "sprite cut OFF: the client draws its sprites whole" : "sprite cut on");
        // `debug pair2 N`: two consecutive frames, the engine's drawing then the client's, from the Nth haze frame
    } else if (!std::strncmp(a, "pair2", 5)) {
        debug_pair2_in_ = std::atoi(a + 5);
        if (debug_pair2_in_ < 1) {
            debug_pair2_in_ = 1;
        }
        debug_pair2_original_ = std::strstr(a, "original") != nullptr;
        lua_pushstring(
            L, "pair2 armed: pair_a.raw (the engine) and pair_b.raw (the client, the next frame) in C:\\lagb_haze");
        // `debug alt alphacut|particles`: start the paired measurement; `debug alt off`: stop; `debug alt`: print and
        // start the sums again
    } else if (!std::strncmp(a, "alt", 3)) {
        // sum: nothing alternates, the two halves are only summed
        if (std::strstr(a, "alphacut")) {
            debug_alternate_ = 1;
        } else if (std::strstr(a, "particles")) {
            debug_alternate_ = 2;
        } else if (std::strstr(a, "trim")) {
            debug_alternate_ = 4;
        } else if (std::strstr(a, "sum")) {
            debug_alternate_ = 3;
        } else if (std::strstr(a, "off")) {
            debug_alternate_ = 0;
        }
        // debug_alternate_'s values, by name
        static const char* const kAlternateNames[] = { "off", "alphacut", "particles", "sum", "trim" };
        char text[420];
        const double n0 =
            debug_alternate_frames_[0] ? debug_alternate_frames_[0] : 1, n1 =
                debug_alternate_frames_[1] ? debug_alternate_frames_[1] : 1;
        snprintf(
            text,
            sizeof(text),
            "alt %s: ON frames %u: card wait %.3f ms, frame %.3f ms, slowest %.2f "
                "ms; OFF frames %u: card wait %.3f ms, frame %.3f ms, slowest %.2f ms",
            kAlternateNames[debug_alternate_],
            debug_alternate_frames_[0],
            debug_alternate_wait_[0] / n0,
            debug_alternate_ms_[0] / n0,
            debug_alternate_max_[0],
            debug_alternate_frames_[1],
            debug_alternate_wait_[1] / n1,
            debug_alternate_ms_[1] / n1,
            debug_alternate_max_[1]);
        for (int q = 0; q < 2; ++q) {
            debug_alternate_wait_[q] = debug_alternate_ms_[q] = debug_alternate_max_[q] = 0;
            debug_alternate_frames_[q] = 0;
        }
        lua_pushstring(L, text);
        // `debug alphacut off`: the effect draws keep the client's alpha test (the measurement's other side); `on`:
        // back
    } else if (!std::strncmp(a, "alphacut", 8)) {
        debug_cut_off_ = std::strstr(a, " on") == nullptr;
        {
            const char* r = std::strstr(a, "ref ");
            debug_cut_alpharef_ = r ? static_cast<DWORD>(std::atoi(r + 4)) & 255 : 0;
            r = std::strstr(a, "func ");
            debug_cut_alphafunc_ = r ? static_cast<DWORD>(std::atoi(r + 5)) & 15 : 0;
            r = std::strstr(a, "scale ");
            debug_cut_scale_ = r ? static_cast<float>(std::atof(r + 6)) : 0.0f;
            debug_cut_zfunc_never_ = std::strstr(a, "znever") != nullptr;
        }
        char text[120];
        snprintf(
            text,
            sizeof(text),
            debug_cut_off_
                ? "alpha cut OFF: effect draws keep the client's alpha test"
                : "alpha cut on, function %u (0: greater), reference %u%s",
            static_cast<unsigned>(debug_cut_alphafunc_),
            static_cast<unsigned>(debug_cut_alpharef_),
            (
                debug_cut_alpharef_ || debug_cut_alphafunc_ || debug_cut_scale_ > 0 || debug_cut_zfunc_never_
            ) ? " (A MEASUREMENT: the picture is wrong)" : "");
        lua_pushstring(L, text);
        // `debug repeats off`: a SetRenderState, SetTextureStageState or SetTransform that sets the value already held
        // does not reach the driver; `on`: back
    } else if (!std::strncmp(a, "repeats", 7)) {
        debug_drop_repeated_state_calls_ = std::strstr(a, "off") != nullptr;
        lua_pushstring(
            L,
            debug_drop_repeated_state_calls_
                ? "repeated state calls are LEFT OUT (a measurement; `debug repeats on` puts them back)"
                : "repeated state calls reach the driver");
        // the client's state calls of the haze frames since the last `debug calls`, to C:\lagb_haze\calls.txt; the sums
        // start again
    } else if (!std::strcmp(a, "calls")) {
        FILE* f = fopen("C:/lagb_haze/calls.txt", "w");
        const double nf = debug_call_frame_frames_ ? debug_call_frame_frames_ : 1;
        if (f) {
            for (int pass = 0; pass < 2; ++pass) {
                DebugCallFrame m = pass ? debug_call_frame_sum_ : debug_call_frame_max_;
                if (pass) {
                    double* v = reinterpret_cast<double*>(&m);
                    for (size_t i = 0; i < sizeof(DebugCallFrame) / sizeof(double); ++i) {
                        v[i] /= nf;
                    }
                }
                fprintf(f, "%s\n", pass ? "MEAN OF THE HAZE FRAMES" : "THE SLOWEST HAZE FRAME");
                fprintf(f, "frames %u\n", debug_call_frame_frames_);
                double tn = 0, tr = 0, tm = 0, pn = 0, pr = 0, pm = 0;
                for (int i = 0; i < kDebugCallCount; ++i) {
                    fprintf(
                        f,
                        "kind %-22s calls %8.1f repeats %8.1f hook_ms %7.3f | "
                            "particle share: calls %8.1f repeats %8.1f hook_ms %7.3f\n",
                        kDebugCallName[i],
                        m.calls[i],
                        m.repeats[i],
                        m.ms[i],
                        m.pending_calls[i],
                        m.pending_repeats[i],
                        m.pending_ms[i]);
                    tn += m.calls[i];
                    tr += m.repeats[i];
                    tm += m.ms[i];
                    pn += m.pending_calls[i];
                    pr += m.pending_repeats[i];
                    pm += m.pending_ms[i];
                }
                fprintf(
                    f,
                    "kind %-22s calls %8.1f repeats %8.1f hook_ms %7.3f | "
                        "particle share: calls %8.1f repeats %8.1f hook_ms %7.3f\n",
                    "ALL", tn, tr, tm, pn, pr, pm);
                fprintf(
                    f,
                    "driver: state calls %.3f ms in %.1f calls; ApplyStateBlock %.3f ms (tables known "
                        "%.1f, not known %.1f; record refresh %.3f ms in %.1f); DrawPrimitive %.3f ms\n",
                    m.original_ms,
                    m.original_calls,
                    m.apply_state_block_ms,
                    m.state_blocks_known,
                    m.state_blocks_unknown,
                    m.refresh_ms,
                    m.refresh_calls,
                    m.draw_primitive_ms);
                fprintf(
                    f,
                    "particle triangles on screen: %.2f screens (the draws' boxes: %.2f; triangles behind "
                        "the camera, not counted: %.1f); texture not read %.2f; additive %.2f; alpha from the "
                        "texture %.2f; pixel alpha 0 (an alpha test can reject): %.2f screens; pixels that change "
                        "nothing (alpha 0, or colour 0 under an additive blend): %.2f screens; left out if each "
                        "rectangle were cut to the smallest rectangle around its alpha above 0: %.2f screens\n",
                    m.triangles,
                    m.box,
                    m.triangles_behind,
                    m.box_unread,
                    m.box_additive,
                    m.box_alpha_from_texture,
                    m.box_alpha_zero,
                    m.box_nothing,
                    m.box_trim);
                fprintf(
                    f,
                    "by how far the texture is blown up on the screen (screen pixels "
                        "per texel along one axis): under 1: %.2f screens; 1 to 2: "
                        "%.2f; 2 to 4: %.2f; 4 to 8: %.2f; 8 to 16: %.2f; over 16: %.2f\n",
                    m.magnification_bins[0],
                    m.magnification_bins[1],
                    m.magnification_bins[2],
                    m.magnification_bins[3],
                    m.magnification_bins[4],
                    m.magnification_bins[5]);
                if (!pass) {
                    fprintf(f, "particle textures read (width x height):");
                    for (int i = 0; i < debug_texture_stat_count_; ++i) {
                        if (debug_texture_stats_[i].ok) {
                            fprintf(
                                f,
                                " %ux%u/levels %u/format %c%c%c%c(%u)/mipfilter %u",
                                debug_texture_stats_[i].width,
                                debug_texture_stats_[i].height,
                                debug_texture_stats_[i].levels,
                                debug_texture_stats_[i].format > 0xffff ? static_cast<char>(
                                    debug_texture_stats_[i].format) : '-',
                                debug_texture_stats_[i].format > 0xffff ? static_cast<char>(
                                    debug_texture_stats_[i].format >> 8) : '-',
                                debug_texture_stats_[i].format > 0xffff ? static_cast<char>(
                                    debug_texture_stats_[i].format >> 16) : '-',
                                debug_texture_stats_[i].format > 0xffff ? static_cast<char>(
                                    debug_texture_stats_[i].format >> 24) : '-',
                                debug_texture_stats_[i].format,
                                debug_texture_stats_[i].mipfilter);
                        }
                    }
                    fprintf(f, "\n");
                }
                fprintf(
                    f,
                    "of that, triangle LISTS (plain sprites): %.1f draws, %.2f screens, alpha 0 %.2f, rectangle "
                        "trim %.2f; STRIPS and fans: %.1f draws, %.2f screens, alpha 0 %.2f, rectangle trim %.2f\n",
                    m.list_draws,
                    m.list_triangles,
                    m.list_alpha_zero,
                    m.list_trim,
                    m.strip_draws,
                    m.triangles - m.list_triangles,
                    m.box_alpha_zero - m.list_alpha_zero,
                    m.box_trim - m.list_trim);
                fprintf(
                    f,
                    "the layer: took %.1f draws, painted itself onto the frame %.1f times: %.1f before "
                        "a switch to another target (a screen capture), %.1f before a draw that is not a "
                        "blended particle, %.1f before a copy of the screen, the rest at the frame's end\n",
                    m.layer_draws,
                    m.layer_paints,
                    m.paint_switch,
                    m.paint_draw,
                    m.paint_copy);
                fprintf(
                    f,
                    "the sprite cut: looked at %.1f rectangles covering %.2f screens, left out %.2f "
                        "screens of them; draws left whole by reason (1 not a sprite blend or site, 2 "
                        "format, 3 lighting or vertex fog, 4 culling, 5 alpha not from the texture, 6 "
                        "texture coordinates, 7 filter, 8 later stage, 9 texture not read yet, 10 texture "
                        "has nothing to lose, 11 no vertices, 12 nothing cut; 13 = triangles not a flat "
                        "rectangle): %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f\n",
                    m.trim_quads,
                    m.trim_area,
                    m.trim_gone,
                    m.trim_why[1],
                    m.trim_why[2],
                    m.trim_why[3],
                    m.trim_why[4],
                    m.trim_why[5],
                    m.trim_why[6],
                    m.trim_why[7],
                    m.trim_why[8],
                    m.trim_why[9],
                    m.trim_why[10],
                    m.trim_why[11],
                    m.trim_why[12],
                    m.trim_why[13]);
                fprintf(
                    f,
                    "the sprite cut's draws made from cut rectangles %.1f; visibility tests queued for the probe pass "
                        "%.1f\n",
                    m.trim_draws,
                    m.probe_tests);
                fprintf(
                    f,
                    "sprite lists %.1f in %.1f runs; draws made with the "
                        "alpha cut %.1f; SetRenderState calls not logged %.1f\n",
                    m.lists,
                    m.runs,
                    m.cuts,
                    m.render_states_lost);
                for (int k = 0; k < 256; ++k) {
                    if (m.render_state_calls[k] > 0) {
                        fprintf(
                            f,
                            "particle SetRenderState %3d calls %8.1f repeats %8.1f\n",
                            k,
                            m.render_state_calls[k],
                            m.render_state_repeats[k]);
                    }
                }
            }
            fclose(f);
        }
        std::memset(&debug_call_frame_sum_, 0, sizeof(debug_call_frame_sum_));
        std::memset(&debug_call_frame_max_, 0, sizeof(debug_call_frame_max_));
        debug_call_frame_frames_ = 0;
        for (int i = 0; i < debug_texture_stat_count_; ++i) {
            std::free(debug_texture_stats_[i].sum);
        }
        debug_texture_stat_count_ = 0;
        lua_pushstring(
            L, f ? "state calls written to C:\\lagb_haze\\calls.txt" : "could not write C:\\lagb_haze\\calls.txt");
        // `debug particles off`: the particle draws are left out (neither the layer nor the client draws them); `debug
        // particles on`: back
    } else if (!std::strncmp(a, "particles", 9)) {
        debug_particle_drop_ = std::strstr(a, "off") != nullptr;
        lua_pushstring(
            L,
            debug_particle_drop_
                ? "particle draws are LEFT OUT (a measurement; `debug particles on` puts them back)"
                : "particle draws are drawn");
        // how long no frame has had a haze; nothing is reset
    } else if (!std::strcmp(a, "hazeidle")) {
        char text[220];
        snprintf(
            text,
            sizeof(text),
            "haze idle for %.1f s; haze bursts since the last `debug "
                "frames`: %d; the last slow frame with no haze was %.1f s ago",
            debug_since_haze_ > 9999.0 ? 9999.0 : debug_since_haze_,
            debug_burst_count_,
            debug_since_idle_slow_ > 9999.0 ? 9999.0 : debug_since_idle_slow_);
        lua_pushstring(L, text);
    } else if (!std::strncmp(a, "hazecost", 8)) {
        const double hz = debug_time_stamp_counter_seconds_ > 0 ? static_cast<double>(
            debug_time_stamp_counter_sum_) / debug_time_stamp_counter_seconds_ : 1.0;
        const DebugCost& z = debug_cost_[0];
        const DebugCost& f = debug_cost_[1];
        char text[1100];
        auto ms = [hz](unsigned long long cyc, unsigned frames) {
            return frames ? static_cast<double>(cyc) / hz * 1e3 / frames : 0.0;
        };
        snprintf(
            text,
            sizeof(text),
            "frames with no haze: %u, %.3f ms a frame. Frames at full strength (%u or "
                "more): %u, %.3f ms a frame; in one such frame: %.0f haze calls skipped taking "
                "%.3f ms, %.0f run in the client taking %.3f ms, the pass's own draws %.3f ms",
            z.frames,
            z.frames ? z.seconds * 1e3 / z.frames : 0.0,
            debug_cost_min_,
            f.frames,
            f.frames ? f.seconds * 1e3 / f.frames : 0.0,
            f.frames ? static_cast<double>(f.skip_count) / f.frames : 0.0,
            ms(f.skip_cycles, f.frames),
            f.frames ? static_cast<double>(f.run_count) / f.frames : 0.0,
            ms(f.run_cycles, f.frames),
            ms(f.pass_cycles, f.frames));
        {
            const int at = static_cast<int>(std::strlen(text));
            auto us = [hz](unsigned long long cyc, unsigned n) {
                return n ? static_cast<double>(cyc) / hz * 1e6 / n : 0.0;
            };
            snprintf(
                text + at,
                sizeof(text) - at,
                ". Between calls: same piece %u gaps, %.2f us each; next "
                    "piece %u gaps, %.2f us each; other %u gaps, %.2f us each",
                debug_gap_count_[0],
                us(debug_gap_cycles_[0], debug_gap_count_[0]),
                debug_gap_count_[1],
                us(debug_gap_cycles_[1], debug_gap_count_[1]),
                debug_gap_count_[2],
                us(debug_gap_cycles_[2], debug_gap_count_[2]));
        }
        std::memset(debug_gap_cycles_, 0, sizeof(debug_gap_cycles_));
        std::memset(debug_gap_count_, 0, sizeof(debug_gap_count_));
        std::memset(debug_cost_, 0, sizeof(debug_cost_));
        debug_time_stamp_counter_sum_ = 0;
        debug_time_stamp_counter_seconds_ = 0;
        debug_haze_mode_ = 2;
        if (a[8] == ' ' && atoi(a + 9) > 0) {
            debug_cost_min_ = static_cast<unsigned>(atoi(a + 9));
        }
        lua_pushstring(L, text);
    } else if (!std::strcmp(a, "hazekinds")) {
        const DebugKindTotals& t = debug_kind_totals_;
        char text[1400];
        int n = snprintf(
            text,
            sizeof(text),
            "frames with haze calls %u; most calls in a frame %u, most pieces in a frame %u.",
            t.frames,
            t.most_calls,
            t.most_pieces);
        for (int k = 0; k < debug_kind_count_; ++k) {
            if (debug_kinds_[k].pieces && n < 1000) {
                n += snprintf(
                    text + n,
                    sizeof(text) - n,
                    " KIND \"%s\" (object size 0x%x): %u piece-frames, %u calls, calls per piece per frame %u to %u.",
                    debug_kinds_[k].name,
                    debug_kinds_[k].size,
                    debug_kinds_[k].pieces,
                    debug_kinds_[k].calls,
                    debug_kinds_[k].least,
                    debug_kinds_[k].most);
            }
        }
        if (t.frames && n < 1000) {
            if (t.count_high) {
                n += snprintf(
                    text + n,
                    sizeof(text) - n,
                    " Repeat count field %u to %u, its flags 0x%x.",
                    t.count_low,
                    t.count_high,
                    t.flags);
            }
            n += snprintf(
                text + n,
                sizeof(text) - n,
                " Shift %g to %g. Draw alpha %u to %u (alpha checks off: %u). "
                    "+0x128 %g to %g; +0x134 %g to %g; +0x138 %g to %g. Modes:",
                t.shift_low,
                t.shift_high,
                t.alpha_low,
                t.alpha_high,
                t.alpha_off,
                t.element_0x128_low,
                t.element_0x128_high,
                t.element_0x134_low,
                t.element_0x134_high,
                t.element_0x138_low,
                t.element_0x138_high);
            for (int i = 0; i < t.mode_count && n < 1050; ++i) {
                n += snprintf(text + n, sizeof(text) - n, " 0x%x", t.modes[i]);
            }
            n += snprintf(text + n, sizeof(text) - n, ". Status words:");
            for (int i = 0; i < t.status_count && n < 1050; ++i) {
                n += snprintf(text + n, sizeof(text) - n, " 0x%08x", t.status[i]);
            }
            n += snprintf(
                text + n,
                sizeof(text) - n,
                ". Rotation x %g..%g, y %g..%g, z %g..%g. Scale x %g..%g, y %g..%g, z %g..%g",
                t.element_0xe0_range[0][0],
                t.element_0xe0_range[0][1],
                t.element_0xe0_range[1][0],
                t.element_0xe0_range[1][1],
                t.element_0xe0_range[2][0],
                t.element_0xe0_range[2][1],
                t.scale[0][0],
                t.scale[0][1],
                t.scale[1][0],
                t.scale[1][1],
                t.scale[2][0],
                t.scale[2][1]);
            n += snprintf(text + n, sizeof(text) - n, ". Colors:");
            for (int i = 0; i < t.colour_count && n < 1080; ++i) {
                n += snprintf(text + n, sizeof(text) - n, " %06x", t.colors[i]);
            }
        }
        debug_kind_totals_reset();
        debug_haze_mode_ = 3;
        lua_pushstring(L, text);
    } else if (!std::strcmp(a, "hazeneed")) {
        char text[400];
        int n = snprintf(
            text,
            sizeof(text),
            "runs drawn by the pass %u, mean coarsest level %.2f; runs "
                "by the coarsest smaller copy they can read (0 = none):",
            debug_need_count_,
            debug_need_count_ ? debug_need_sum_ / debug_need_count_ : 0.0);
        for (int k = 0; k < 12; ++k) {
            if (debug_need_[k] && n < 370) {
                n += snprintf(text + n, sizeof(text) - n, " [%d] %u", k, debug_need_[k]);
            }
        }
        if (debug_need_count_ && n < 250) {
            snprintf(
                text + n,
                sizeof(text) - n,
                "; fan corners in R from %.2f to %.2f, runs with a corner "
                    "outside %u, mean share of the fan's width outside %.0f%%",
                debug_uv_low_,
                debug_uv_high_,
                debug_uv_out_,
                100.0 * debug_uv_share_ / debug_need_count_);
        }
        debug_uv_low_ = 1e9f;
        debug_uv_high_ = -1e9f;
        debug_uv_out_ = 0;
        debug_uv_share_ = 0;
        std::memset(debug_need_, 0, sizeof(debug_need_));
        debug_need_sum_ = 0;
        debug_need_count_ = 0;
        lua_pushstring(L, text);
    } else if (!std::strcmp(a, "hazelog")) {
        FILE* f = fopen("C:/lagb_haze/hazelog.txt", "w");
        int n = debug_second_count_;
        if (f) {
            for (int i = 0; i < n; ++i) {
                fprintf(
                    f,
                    "%02u:%02u:%02u alone %u shared %u most %u\n",
                    debug_seconds_[i].hour,
                    debug_seconds_[i].minute,
                    debug_seconds_[i].second,
                    debug_seconds_[i].alone,
                    debug_seconds_[i].shared,
                    debug_seconds_[i].most);
            }
            fclose(f);
        }
        debug_second_count_ = 0;
        debug_haze_mode_ = 1;
        lua_pushfstring(
            L,
            f
                ? "%d seconds with haze calls written to C:\\lagb_haze\\hazelog.txt"
                : "could not write C:\\lagb_haze\\hazelog.txt (%d seconds dropped)",
            n);
    } else if (!std::strcmp(a, "hazespots")) {
        debug_haze_mode_ = 1;
        const unsigned* t = debug_spot_total_;
        char text[600];
        snprintf(
            text,
            sizeof(text),
            "haze calls %u: alone at their spot that frame %u; at a spot with 2 to 9 "
                "calls %u, with 10 to 149 %u, with 150 or more %u (most at one spot %u). Repeat "
                "calls at a spot: straight after the previous one there %u, after another "
                "draw onto the frame %u, after a haze call at another spot %u. Dropped %u",
            t[0],
            t[1],
            t[2],
            t[3],
            t[4],
            t[5],
            t[6],
            t[7],
            t[8],
            t[9]);
        std::memset(debug_spot_total_, 0, sizeof(debug_spot_total_));
        lua_pushstring(L, text);
    } else if (!std::strcmp(a, "hazemiss")) {
        char text[700];
        int n = snprintf(
            text, sizeof(text), "compared %u, not skipped %u; what differed:", debug_miss_[49], debug_miss_[50]);
        for (int i = 0; i < 49; ++i) {
            if (debug_miss_[i] && n < 660) {
                n += snprintf(text + n, sizeof(text) - n, " [%d] %u", i, debug_miss_[i]);
            }
        }
        std::memset(debug_miss_, 0, sizeof(debug_miss_));
        lua_pushstring(L, text);
    } else if (!std::strcmp(a, "oldmap")) {
        debug_old_region_ = !debug_old_region_;
        lua_pushfstring(
            L,
            "the sharing maps a capture's consumers %s",
            debug_old_region_ ? "by the quad's frame coordinates end to end (test)" : "by the capture quad's own map");
    } else if (!std::strcmp(a, "layer")) {
        lua_pushfstring(
            L,
            "effects layer: mode %d, target %dx%d, %s, depth texture %s",
            lagb_layer_mode,
            static_cast<int>(layer_width_),
            static_cast<int>(layer_height_),
            layer_target_failed_ ? "FAILED" : layer_texture_ ? "made" : "not made",
            layer_depth_texture_ ? "there" : "not there");
    } else if (!std::strncmp(a, "grabseq ", 8)) {
        debug_sequence_every_ = 1;
        debug_sequence_left_ = 0;
        sscanf(a + 8, "%d %d", &debug_sequence_every_, &debug_sequence_left_);
        if (debug_sequence_every_ < 1) {
            debug_sequence_every_ = 1;
        }
        debug_sequence_frame_ = 0;
        lua_pushfstring(
            L,
            "every %d haze frames from now, %d frames are written to C:\\lagb_haze\\seq_<n>.raw at half size",
            debug_sequence_every_,
            debug_sequence_left_);
    } else if (!std::strncmp(a, "grab ", 5)) {
        debug_grab_in_ = atoi(a + 5);
        debug_run_dumps_ = 0;
        debug_run_sequence_ = 0;
        {
            const char* sp = std::strchr(a + 5, ' ');
            debug_run_every_ = sp && atoi(sp + 1) > 0 ? atoi(sp + 1) : 1;
        }
        lua_pushfstring(L, "the frame of haze frame %d from now is written to C:\\lagbgone_frame.bmp", debug_grab_in_);
    } else if (!std::strncmp(a, "hazet", 5) && (!a[5] || a[5] == ' ')) {
        if (a[5]) {
            haze_commit_ = atoi(a + 6);
        }
        lua_pushfstring(L, "a haze run goes to the pass at %d steps", haze_commit_);
    } else if (!std::strncmp(a, "hazecopies ", 11)) {
        const bool copies = atoi(a + 11) != 0;
        InterlockedExchange(&debug_haze_copies_asked_, copies ? 1 : 0);
        lua_pushfstring(
            L, "the pass's capture %s its smaller copies from the frame's start", copies ? "keeps" : "is made without");
    } else if (!std::strcmp(a, "hazeverify")) {
        // switched, and its counts started again, at the next frame's start (debug_present): the render thread keeps
        // the comparison's state between the hook's fan and the client's; a switch asked and not taken yet is turned
        // back
        const LONG pending = debug_verify_asked_;
        const bool on = !(pending != kDebugVerifyNotAsked ? pending != 0 : debug_verify_);
        InterlockedExchange(&debug_verify_asked_, on ? 1 : 0);
        lua_pushfstring(
            L,
            "haze verify %s; so far the hook's fan was equal to the "
                "client's %d times, different %d times, and %d times no fan came",
            on ? "on" : "off",
            static_cast<int>(debug_verify_count_[0]),
            static_cast<int>(debug_verify_count_[1]),
            static_cast<int>(debug_verify_count_[2]));
    } else if (!std::strcmp(a, "hazelayer") || !std::strcmp(a, "hazelayer refused")) {
        // `debug hazelayer refused`: the engine's answer becomes "refused" and, at the next frame's start with no haze
        // run open (debug_present), the pass is put into the state a layer that refuses its shaders leaves, so that the
        // Lua's line, the fan batch drawing every haze and the depth texture left unmade can be seen on a layer that
        // runs the pass, until the next load (`//lagbgone hazelayer` asks for the answer again)
        const bool make_refused = std::strcmp(a, "hazelayer") != 0;
        if (make_refused) {
            InterlockedExchange(&haze_layer_answer_, kHazeLayerRefused);
            debug_haze_refuse_ = true;
        }
        lua_pushfstring(
            L,
            "haze pass layer check: %s; its two shaders %s; the effects layer's depth texture %s",
            lua_api_haze_layer_answer_name(),
            haze_pixel_shader_ && haze_capture_pixel_shader_ ? "made" : "not made",
            layer_depth_texture_ ? "made" : "not made");
    } else if (!std::strcmp(a, "shader")) {
        debug_shader_test_ = true;
        lua_pushstring(L, "shader test at this frame's end; `//lagbgone debug` prints the result");
    } else if (!std::strcmp(a, "releases")) {
        char text[2048];
        debug_releases_text(text, sizeof(text));
        lua_pushstring(L, text);
    } else if (!std::strcmp(a, "unload hold")) {
        // the unload, run here with the add-on left loaded, torn down: the frames are kept out of the add-on meanwhile
        // (its last resort, as when no frame comes)
        debug_unload_hold_arm();
        remove();
        debug_unload_hold_release();
        char text[512];
        debug_teardown_text(text, sizeof(text));
        lua_pushstring(L, text);
    } else if (!std::strcmp(a, "overflow")) {
        lua_pushfstring(
            L,
            "release queue marked overflowed (%d times since the load): the next Present gives up the skinning's "
                "buffers and shaders",
            static_cast<int>(debug_release_queue_overflow_set()));
    } else {
        lua_pushfstring(L, "debug: %s (words: %s)", debug_status_, kDebugWords);
    }
    return 1;
}
