// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.

void debug_key_name_cached() {
    ++debug_key_name_counts_[kDebugKeyNameCalls];
    ++debug_key_name_counts_[kDebugKeyNameHits];
}
void debug_key_name_original(unsigned long long cycles) {
    ++debug_key_name_counts_[kDebugKeyNameCalls];
    debug_key_name_counts_[kDebugKeyNameCycles] += cycles;
}
// `debug frames` asks for its counts to start again, and `debug hazeverify` for its switch: taken at the frame's start
// on the render thread, which writes them (the frames' burst list is indexed by its own count)
volatile LONG debug_frames_reset_asked_ = 0;
constexpr LONG kDebugVerifyNotAsked = -1;
volatile LONG debug_verify_asked_ = kDebugVerifyNotAsked;
void debug_frames_reset() {
    debug_breakdown_sum_ = {};
    debug_breakdown_max_ = {};
    debug_breakdown_count_ = 0;
    std::memset(debug_breakdown_gap_ms_, 0, sizeof(debug_breakdown_gap_ms_));
    std::memset(debug_breakdown_gap_count_, 0, sizeof(debug_breakdown_gap_count_));
    debug_all_max_ = {};
    debug_all_clock_ = 0;
    debug_all_count_ = 0;
    debug_made_count_ = 0;
    debug_made_max_ = 0;
    debug_burst_count_ = 0;
    debug_since_reset_ = 0;
    debug_frame_sum_ = 0;
    debug_frame_max_ = 0;
    debug_frame_count_ = 0;
    debug_haze_sum_ = 0;
    debug_haze_max_ = 0;
    debug_haze_count_ = 0;
    debug_runs_taken_ = 0;
    debug_runs_left_ = 0;
    debug_run_steps_ = 0;
    debug_run_steps_ran_ = 0;
}
void debug_present(IDirect3DDevice8* d) {
    debug_skin_comparison_request_take();
    debug_zone_validation_request_take();
    debug_shadow_compare_request_take();
    debug_layer_comparison_request_take();
    debug_haze_copies_request_take();
    debug_haze_arming_request_take();
    debug_sprites_request_take();
    debug_zone_programs_request_take(d);
    if (InterlockedExchange(&debug_frames_reset_asked_, 0)) {
        debug_frames_reset();
    }
    {
        const LONG verify = InterlockedExchange(&debug_verify_asked_, kDebugVerifyNotAsked);
        if (verify != kDebugVerifyNotAsked) {
            debug_verify_ = verify != 0;
            debug_verify_wait_ = false;
            std::memset(debug_verify_count_, 0, sizeof(debug_verify_count_));
        }
    }
    debug_trim_check(d);
    if (debug_tables_requested_ == 1) {
        debug_tables_count_ = state_tables_record_again(d);
    } else if (debug_tables_requested_ == 2) {
        state_blocks_release();
    }
    debug_tables_requested_ = 0;
    if (debug_site_requested_kind_ == 1) {
        debug_sites_add(debug_site_requested_[0], debug_site_requested_[1]);
    } else if (debug_site_requested_kind_ == 2) {
        debug_sites_remove();
    }
    debug_site_requested_kind_ = 0;
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    debug_cost_frame(
        debug_last_ok_ ? static_cast<double>(
            now.QuadPart - debug_last_present_.QuadPart) / static_cast<double>(freq.QuadPart) : 0.0,
        debug_last_ok_);
    if (debug_last_ok_) {
        double s = static_cast<double>(
            now.QuadPart - debug_last_present_.QuadPart) / static_cast<double>(freq.QuadPart);
        debug_frame_sum_ += s;
        ++debug_frame_count_;
        if (s > debug_frame_max_) {
            debug_frame_max_ = s;
        }
        if (debug_made_now_) {
            debug_made_now_ = false;
            if (s > debug_made_max_) {
                debug_made_max_ = s;
            }
        }
        if (debug_haze_frame_) {
            debug_haze_sum_ += s;
            ++debug_haze_count_;
            if (s > debug_haze_max_) {
                debug_haze_max_ = s;
            }
        }
        debug_since_reset_ += s;
        // (a haze that was already running at the reset opens no burst: it is the cast before)
        if (debug_haze_frame_) {
            if (debug_since_haze_ >= kDebugBurstGap && debug_burst_count_ < 6) {
                debug_burst_[debug_burst_count_++] = { debug_since_reset_, 0, 0, 0 };
            }
            if (debug_burst_count_) {
                DebugBurst& b = debug_burst_[debug_burst_count_ - 1];
                b.sum += s;
                ++b.count;
                if (s > b.max) {
                    b.max = s;
                }
            }
            debug_since_haze_ = 0;
        } else {
            debug_since_haze_ += s;
        }
        // what the engine's cycle counters gathered over this frame (they run under `//lagbgone cpu on`): the time
        // inside
        {
            // every hook of ours (lagb_hook_cyc), and of that the time inside the calls the hooks pass on to the driver
            // (lagb_cpu: the state sets, the constants and the two draw calls passed on) and the real Present
            const double hz = debug_time_stamp_counter_seconds_ > 0 ? static_cast<double>(
                debug_time_stamp_counter_sum_) / debug_time_stamp_counter_seconds_ : 0.0;
            unsigned long long now_[3] = {
                lagb_cpu[kDebugCpuPresentOriginal],
                lagb_cpu[kDebugCpuStateSetOriginals] + lagb_cpu[kDebugCpuConstantSetOriginals] + lagb_cpu[
                    kDebugCpuDrawPrimitiveOriginals] + lagb_cpu[kDebugCpuDrawIndexedPrimitiveOriginals],
                0
            };
            for (int k = 0; k < 256; ++k) {
                now_[2] += lagb_hook_cyc[k];
            }
            double part[3];
            for (int k = 0; k < 3; ++k) {
                part[k] = hz > 0 ? static_cast<double>(now_[k] - debug_slow_cpu_[k]) / hz * 1e3 : 0.0;
                debug_slow_cpu_[k] = now_[k];
            }
            const unsigned long long kn_[3] = {
                debug_key_name_counts_[kDebugKeyNameCalls],
                debug_key_name_counts_[kDebugKeyNameCycles],
                debug_key_name_counts_[kDebugKeyNameHits]
            };
            const unsigned kn_calls = static_cast<unsigned>(
                kn_[0] - debug_slow_key_name_[0]), kn_hits = static_cast<unsigned>(kn_[2] - debug_slow_key_name_[2]);
            const double kn_ms = hz > 0 ? static_cast<double>(kn_[1] - debug_slow_key_name_[1]) / hz * 1e3 : 0.0;
            for (int k = 0; k < 3; ++k) {
                debug_slow_key_name_[k] = kn_[k];
            }
            if (s <= kDebugIdleSlow) {
                debug_normal_key_name_ms_ += kn_ms;
                debug_normal_key_name_calls_ += kn_calls;
                debug_normal_key_name_hits_ += kn_hits;
                ++debug_normal_frames_;
                if (hz > 0) {
                    debug_normal_gap_ms_ += static_cast<double>(debug_gap_max_) / hz * 1e3;
                }
            }
            if (!debug_haze_frame_ && debug_since_haze_ > kDebugBurstGap && s > kDebugIdleSlow) {
                debug_since_idle_slow_ = 0;
                if (debug_slow_count_ < 256) {
                    FILETIME ft;
                    GetSystemTimeAsFileTime(&ft);
                    debug_slow_[debug_slow_count_++] = {
                        (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime,
                        static_cast<float>(s * 1e3),
                        static_cast<float>(part[0]),
                        static_cast<float>(part[1]),
                        static_cast<float>(part[2]),
                        static_cast<float>(kn_ms),
                        kn_calls,
                        kn_hits,
                        static_cast<float>(hz > 0 ? static_cast<double>(debug_gap_max_) / hz * 1e3 : 0.0),
                        debug_gap_before_,
                        debug_gap_after_,
                        debug_gap_at_,
                        debug_gap_sequence_,
                        lagb_pol[kPolStatActiveJobs],
                        lagb_pol[kPolStatFramesActive] - debug_slow_pol_,
                        {},
                        {}
                    };
                    std::memcpy(
                        debug_slow_[debug_slow_count_ - 1].return_addresses,
                        debug_first_return_addresses_,
                        sizeof(debug_first_return_addresses_));
                    std::memcpy(debug_slow_[debug_slow_count_ - 1].ids, debug_first_id_, sizeof(debug_first_id_));
                    debug_slow_pol_ = lagb_pol[kPolStatFramesActive];
                }
            } else {
                debug_since_idle_slow_ += s;
            }
            if (s <= kDebugIdleSlow) {
                std::memcpy(
                    debug_normal_return_addresses_,
                    debug_first_return_addresses_,
                    sizeof(debug_normal_return_addresses_));
                std::memcpy(debug_normal_id_, debug_first_id_, sizeof(debug_normal_id_));
            }
            {  // the haze frame's breakdown
                const unsigned taken =
                    debug_runs_taken_ - debug_breakdown_runs_previous_[0], left =
                        debug_runs_left_ - debug_breakdown_runs_previous_[1];
                debug_breakdown_runs_previous_[0] = debug_runs_taken_;
                debug_breakdown_runs_previous_[1] = debug_runs_left_;
                double per[256];
                for (int k = 0; k < 256; ++k) {
                    per[k] = hz > 0 ? static_cast<double>(lagb_hook_cyc[k] - debug_hook_previous_[k]) / hz * 1e3 : 0.0;
                    debug_hook_previous_[k] = lagb_hook_cyc[k];
                }
                static const int kStep[4] = {
                    kDebugCpuProbeFlush, kDebugCpuZoneRecord, kDebugCpuZoneFlush, kDebugCpuProbeRead
                };
                double step[4];
                for (int k = 0; k < 4; ++k) {
                    step[k] = hz > 0 ? static_cast<double>(
                        lagb_cpu[kStep[k]] - debug_step_previous_[k]) / hz * 1e3 : 0.0;
                    debug_step_previous_[k] = lagb_cpu[kStep[k]];
                }
                if (debug_alternate_ && debug_haze_frame_) {
                    const int q = debug_alternate_parity_;
                    debug_alternate_wait_[q] += step[0];
                    debug_alternate_ms_[q] += s * 1e3;
                    ++debug_alternate_frames_[q];
                    if (s * 1e3 > debug_alternate_max_[q]) {
                        debug_alternate_max_[q] = s * 1e3;
                    }
                }
                debug_calls_frame(hz);
                {
                    const double k = hz > 0 ? 1e3 / hz : 0.0;
                    for (int i = 0; i < kDebugCallCount; ++i) {
                        debug_call_frame_.pending_ms[i] *= k;
                    }
                }
                debug_all_clock_ += s;
                ++debug_all_count_;
                {
                    DebugPace p = {};
                    p.ms = static_cast<float>(s * 1e3);
                    p.present = static_cast<float>(part[0]);
                    p.driver = static_cast<float>(part[1]);
                    p.hooks = static_cast<float>(part[2]);
                    p.probe = static_cast<float>(step[0]);
                    p.lock = static_cast<float>(step[3]);
                    p.present_hook_ms = static_cast<float>(per[15]);
                    p.particle_draws = static_cast<unsigned short>(
                        debug_particle_draws_ > 0xFFFF ? 0xFFFF : debug_particle_draws_);
                    double q[256];
                    std::memcpy(q, per, sizeof(q));
                    for (int t = 0; t < 3; ++t) {
                        int b = 0;
                        for (int k = 1; k < 256; ++k) {
                            if (q[k] > q[b]) {
                                b = k;
                            }
                        }
                        p.top_id[t] = static_cast<unsigned short>(b);
                        p.top_ms[t] = static_cast<float>(q[b]);
                        q[b] = -1.0;
                    }
                    debug_pace_frame(p, debug_sprite_frame(s, part[0], part[2], debug_haze_frame_));
                }
                if (debug_long_ms_ > 0) {
                    ++debug_long_frames_;
                    if (s * 1e3 > debug_long_ms_ && debug_long_count_ < 512) {
                        DebugLong& e = debug_long_[debug_long_count_++];
                        FILETIME ft;
                        GetSystemTimeAsFileTime(&ft);
                        e.at = static_cast<double>(
                            (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime
                        ) / 1e7 - 11644473600.0;
                        e.ms = static_cast<float>(s * 1e3);
                        e.present = static_cast<float>(part[0]);
                        e.driver = static_cast<float>(part[1]);
                        e.hooks = static_cast<float>(part[2]);
                        e.probe = static_cast<float>(step[0]);
                        e.lock = static_cast<float>(step[3]);
                        e.gap = hz > 0 ? static_cast<float>(static_cast<double>(debug_gap_max_) / hz * 1e3) : 0.0f;
                        e.before = debug_gap_before_;
                        e.after = debug_gap_after_;
                        e.gap_at = debug_gap_at_;
                        e.gap_sequence = debug_gap_sequence_;
                        e.parts = static_cast<unsigned short>(
                            debug_particle_draws_ > 0xFFFF ? 0xFFFF : debug_particle_draws_);
                        e.haze = debug_haze_frame_;
                        double q[256];
                        std::memcpy(q, per, sizeof(q));
                        for (int t = 0; t < 3; ++t) {
                            int bst = 0;
                            for (int k = 1; k < 256; ++k) {
                                if (q[k] > q[bst]) {
                                    bst = k;
                                }
                            }
                            e.top_id[t] = static_cast<unsigned short>(bst);
                            e.top_ms[t] = static_cast<float>(q[bst]);
                            q[bst] = -1.0;
                        }
                    }
                }
                if (hz > 0 && s * 1e3 > debug_all_max_.ms) {
                    DebugBreakdown a = {};
                    a.ms = s * 1e3;
                    a.hooks = part[2];
                    a.driver = part[1];
                    a.present = part[0];
                    a.parts = debug_particle_draws_;
                    for (int k = 0; k < 4; ++k) {
                        a.part[k] = step[k];
                    }
                    double q[256];
                    std::memcpy(q, per, sizeof(q));
                    for (int t = 0; t < 6; ++t) {
                        int best = 0;
                        for (int k = 1; k < 256; ++k) {
                            if (q[k] > q[best]) {
                                best = k;
                            }
                        }
                        a.top_id[t] = best;
                        a.top_ms[t] = q[best];
                        q[best] = -1.0;
                    }
                    debug_all_max_ = a;
                    debug_all_slowest_at_seconds_ = debug_all_clock_;
                    debug_all_haze_ = debug_haze_frame_ ? 1 : 0;
                    debug_all_frame_ = debug_all_count_;
                }
                if (debug_haze_frame_ && hz > 0) {
                    const DebugBreakdown b = {
                        s * 1e3,
                        part[2],
                        part[1],
                        part[0],
                        static_cast<double>(debug_last_frame_costs_[1]) / hz * 1e3,
                        static_cast<double>(debug_last_frame_costs_[0]) / hz * 1e3,
                        static_cast<double>(debug_last_frame_costs_[2]) / hz * 1e3,
                        static_cast<double>(debug_last_frame_costs_[4]),
                        static_cast<double>(debug_last_frame_costs_[3]),
                        static_cast<double>(debug_last_frame_costs_[5]),
                        static_cast<double>(taken),
                        static_cast<double>(left),
                        debug_breakdown_count_
                    };
                    DebugBreakdown& t = debug_breakdown_sum_;
                    t.ms += b.ms;
                    t.hooks += b.hooks;
                    t.driver += b.driver;
                    t.present += b.present;
                    t.run_ms += b.run_ms;
                    t.skip_ms += b.skip_ms;
                    t.pass_ms += b.pass_ms;
                    t.run_count += b.run_count;
                    t.skip_count += b.skip_count;
                    t.quads += b.quads;
                    t.taken += b.taken;
                    t.left += b.left;
                    t.parts += debug_particle_draws_;
                    t.part_triangles += debug_particle_triangles_;
                    t.part_boxed += debug_particle_boxed_;
                    t.part_area += debug_particle_area_;
                    debug_calls_add(debug_call_frame_sum_, debug_call_frame_);
                    ++debug_call_frame_frames_;
                    if (b.ms > debug_breakdown_max_.ms) {
                        debug_call_frame_max_ = debug_call_frame_;
                    }
                    if (b.ms > debug_breakdown_max_.ms) {
                        for (int k = 0; k < 3; ++k) {
                            debug_breakdown_gap_ms_[k] = static_cast<double>(
                                debug_last_frame_gap_cycles_[k]) / hz * 1e3;
                            debug_breakdown_gap_count_[k] = debug_last_frame_gap_count_[k];
                        }
                        debug_breakdown_max_ = b;
                        debug_breakdown_max_.parts = debug_particle_draws_;
                        debug_breakdown_max_.part_triangles = debug_particle_triangles_;
                        debug_breakdown_max_.part_boxed = debug_particle_boxed_;
                        debug_breakdown_max_.part_area = debug_particle_area_;
                        for (int k = 0; k < 4; ++k) {
                            debug_breakdown_max_.part[k] = step[k];
                        }
                        for (int t = 0; t < 6; ++t) {
                            int best = 0;
                            for (int k = 1; k < 256; ++k) {
                                if (per[k] > per[best]) {
                                    best = k;
                                }
                            }
                            debug_breakdown_max_.top_id[t] = best;
                            debug_breakdown_max_.top_ms[t] = per[best];
                            per[best] = -1.0;
                        }
                    }
                    ++debug_breakdown_count_;
                }
            }
            debug_gap_max_ = 0;
            debug_gap_sequence_ = 0;
            debug_gap_pending_ = false;
        }
    }
    // `debug grabseq`
    if (debug_haze_frame_ && debug_sequence_left_ > 0 && ++debug_sequence_frame_ % debug_sequence_every_ == 0) {
        lagb_frame_dump = 1;
    }
    // a held frame has just been drawn its way: written in this Present; then the next way, or the end
    if (debug_freeze_way_) {
        lagb_frame_dump = 1;
        debug_freeze_way_to_write_ = debug_freeze_way_;
        if (debug_freeze_way_ == 3) {
            debug_freeze_way_ = 0;
            lagb_capshare = 1;
            debug_one_copy_ = false;
        } else {
            ++debug_freeze_way_;
            lagb_capshare = 1;
            debug_one_copy_ = !debug_freeze_same_ && debug_freeze_way_ == 3;
        }
    } else if (
        debug_freeze_frames_to_wait_ > 0
            && (debug_haze_frame_ || debug_ring_frame_)
            && --debug_freeze_frames_to_wait_ == 0) {
        debug_freeze_way_ = 1;
        lagb_capshare = debug_freeze_same_ ? 1 : 0;
        debug_one_copy_ = false;
    }
    debug_ring_frame_ = false;
    // the client's side has just been drawn: read it
    if (debug_pair2_state_ == 1 && debug_pair2_a_) {
        debug_pair2_state_ = 2;
        lagb_frame_dump = 1;
        if (debug_pair2_original_) {
            lagb_capshare = debug_pair2_keep_[0];
            haze_on_ = debug_pair2_keep_[1] != 0;
        }
        // the engine's side has just been drawn: read it; the next frame is the client's
    } else if (debug_haze_frame_ && debug_pair2_in_ > 0 && --debug_pair2_in_ == 0) {
        debug_pair2_state_ = 1;
        lagb_frame_dump = 1;
        if (debug_pair2_original_) {
            debug_pair2_keep_[0] = lagb_capshare;
            debug_pair2_keep_[1] = haze_on_ ? 1 : 0;
            lagb_capshare = 0;
            haze_on_ = false;
        }
    }
    // this frame, later in Present
    if (debug_haze_frame_ && debug_grab_in_ > 0 && --debug_grab_in_ == 0) {
        lagb_frame_dump = 1;
        debug_spots_write();
    }
    debug_haze_frame_ = false;
    debug_spots_frame();
    debug_kinds_frame();
    debug_particle_draws_ = debug_particle_triangles_ = debug_particle_boxed_ = 0;
    debug_particle_area_ = 0;
    std::memset(&debug_call_frame_, 0, sizeof(debug_call_frame_));
    debug_alternate_parity_ ^= 1;
    debug_last_present_ = now;
    debug_last_ok_ = true;
    if (debug_shader_test_) {
        debug_shader_test_ = false;
        debug_shader_test(d);
    }
    if (debug_haze_refuse_ && !haze_.open) {
        debug_haze_refuse_ = false;
        haze_shaders_free();
        haze_failed_ = true;
    }
    if (!debug_frame_haze_) {
        return;
    }
    if (debug_log_) {  // a recorded haze frame ends
        if (debug_run_open_) {
            debug_close(d);
        }
        fclose(debug_log_);
        debug_log_ = nullptr;
        ++debug_recorded_;
        snprintf(
            debug_status_,
            sizeof(debug_status_),
            "recorded %d haze frames, the last %s with %d runs",
            debug_recorded_,
            debug_base_,
            debug_run_ + 1);
        if (debug_recorded_ >= debug_count_) {
            debug_armed_ = false;
        }
    }
    ++debug_ordinal_;
    debug_frame_haze_ = debug_frame_record_ = false;
    debug_lock_quad_ok_ = false;
}
