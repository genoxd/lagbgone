-- SPDX-License-Identifier: MIT
-- Copyright (c) 2026 Genoxd
--[[
    lagbgone's test commands: they test or measure the add-on and exist only with a debug build of the engine
    (build.sh debug). lagbgone.lua loads this file when its engine is a debug build and this file sits next to it; a
    release package does not ship it.

        //lagbgone rtcensus       the render targets of the next frame are recorded: their sizes and the draws on each
        //lagbgone rtcensus show  prints the census recorded
        //lagbgone unhook         every hook removed by the render thread at its next frame, the add-on left loaded
        //lagbgone hooks count    count-only: every device hook removed, frames still counted (the client as it runs
            without the add-on); `hooks` with any other word puts the device hooks back
        //lagbgone pol mask N     which of the counter hooks the next `pol on` installs, for bisection (the reply lists
            the bits)
        //lagbgone cutscenefps force on|off  the cutscene mode forced on or off until the next status change
        //lagbgone trace on|off   the crash trace: an event for every traced call, in a ring in a file that outlives
            the process (lagbgone_trace.bin in the client's temp folder, else C:\)
        //lagbgone cpu on|off     the hook-time accounting: processor cycles by hook and by part of the frame, which
            `debug frames` and `debug calls` report
        //lagbgone skin validate on|off  the client skins every actor on the processor, as it does without the add-on,
            and the add-on's own reading of each mesh is checked against it; `skin validate` alone prints the counts
        //lagbgone skin unreproduced on|off  every skinned draw judged one the shader does not reproduce: each
            buffer's next refresh goes to the client's skinning, as for a draw it cannot reproduce
        //lagbgone skin mode [1|2|3|back]  the client's animation mode, which leaves the skinning of some actors'
            draws out (1: one frame in four, 2: every other frame, 3: three in four, never twice in a row; any other
            value: never): read, set, or the client's own value put back (also at the unload)
        //lagbgone skin ab diffuse|tex0|tex1|full|off [mask] [texgen|new]  with skin off and validate on: one actor
            draw a frame drawn both ways and compared pixel by pixel (wrecks the display); the counts are in
            skin_comparison_counts
        //lagbgone zonebatch validate on|off  the pixel harness: the client's pass and the batched pass compared every
            frame (wrecks the display); `zonebatch validate` alone prints the counts
        //lagbgone shadowbatch compare on|off|drop  the shadow mask harness: one mask session a frame drawn the
            client's way and replayed as the batcher replays it, the two masks compared (drop: the replay leaves out the
            session's last silhouette, a test of the harness); `shadowbatch compare` alone prints the counts
        //lagbgone zonebatch dump [diff]  with validate on: the next compared pair (with diff: the next that differs)
            written as C:\lagbgone_ab_a.bmp and _b.bmp
        //lagbgone zonebatch pick N  with mode 8: the one zone draw a frame recorded (and with validate on, tested) is
            the one of that ordinal; no number: each in turn
        //lagbgone zonebatch mode M  the zone batcher's diagnosis bits: 1 one group per draw, 4 blended zone draws left
            to the client, 8 one zone draw a frame, 16 every state applied rather than those changed this frame
        //lagbgone zonebatch programs  the client's zone programs as the device holds them (one per point-light count),
            proving each is recognised
        //lagbgone fx ab on|off|copies|ffdraw|vsonly  the effects layer's per-draw comparison: each draw the layer
            accepts is drawn by the client's path and by the layer onto copies of the frame and the two compared
            (copies: the layer's side left out, the copies tested alone; ffdraw: the client's own draw into the layer's
            target; vsonly: the layer's vertex shader with the client's pixel pipeline); the counts are in
            lagb_fx3_ab_res and lagb_fx3_ab_acc
        //lagbgone fx abrr N  with fx ab on: one accepted draw a frame compared, the one numbered frame mod N (0: every
            accepted draw)
        //lagbgone fx range LO HI  only the draws the effects layer looks at that are numbered LO to HI-1 within their
            frame take the layer (no numbers: 0 to 100000)
        //lagbgone fx census      the next frame's draws are recorded by key; `fx show` prints them
        //lagbgone fx show        prints the census recorded: the blended keys and the draws the effects layer looked
            at
        //lagbgone fx dump        the layer's buffer read back at the next composite after a draw into it: summarised
            into lagb_fx_text and written as C:\lagbgone_layer.bmp and C:\lagbgone_layer_a.bmp (its alpha)
        //lagbgone fx frame       the frame, the client's capture target and the add-on's copy written as
            C:\lagbgone_frame.bmp, _capture.bmp and _copy.bmp at the next Present
        //lagbgone fx bias N      N view units added to the depth of every layer draw's fragment before its depth test
            (0 at load)
        //lagbgone fx rbias N     N times the fragment's distance added to its depth before the layer's depth test (0
            at load)
        //lagbgone fx rect check [N]  the layer's buffer read back at the next N paints (100 without a number) and the
            content outside the paint rectangle counted; prints the check's counts
        //lagbgone hazelayer      the notice of what the engine could not put in, run again at once: with the
            engine's answer about the haze pass "refused" (`debug hazelayer refused` makes it so) it prints the line
            of a Direct3D layer that refuses the pass
        //lagbgone                the status: after the player's lines, the engine's own, a line a part
]]
-- the mask with every counter hook in it (bits 0 to 22): what `pol mask` without a number sets
local every_counter_hook = 8388607
-- the mask with every state group in it (bits 0 to 5): what `skin ab` without a mask sets
local every_state_group = 63
-- what `zonebatch pick` without a number sets: every zone draw in turn, one a frame
local every_draw_in_turn = -1
-- what `fx range` without an end sets: the end the engine starts with
local default_range_end = 100000
-- the paints `fx rect check` without a number checks
local default_rect_checks = 100

local function rtcensus(context, first)
    if first == 'show' then
        local text = context.native.rtcensus(false)
        if not text then
            context.say('no render-target census recorded yet')
        else
            for line in text:gmatch('[^\n]+') do
                context.say(line)
            end
        end
    else
        context.native.rtcensus(true)
        context.say('render-target census: the next frame is recorded; `rtcensus show` prints it')
    end
end

local function unhook(context)
    local done = context.native.unhook()
    context.say(
        done
            and 'hooks already removed'
            or 'hooks will be removed by the render thread at its next frame; unload after that')
end

local function hooks(context, first)
    context.native.hooksmode(first)
    context.say(
        first == 'count'
            and 'count-only: every device hook removed, frames still counted (the client as it runs without the addon)'
            or 'the device hooks are back')
end

local function pol_mask(context, second)
    local mask = tonumber(second) or every_counter_hook
    context.native.polmask(mask)
    local report = context.native.pol()
    context.say(
        'counter hook mask ' .. tostring(mask) ..
            ' (bits: 1 POL retries, 2 lobby tick, 4 shutdown flush, 8 music task, 16 avatar fade, 32 mouse cursor, 64 watchdog, 128 start-up pause, 256 indicator ramps, 512 camera hold, 1024 effect colour step, 2048 gamepad re-enumeration, 4096 effect script seconds, 8192 mouse-wheel zoom drain, 16384 and 32768 fishing spot re-checks, 65536 emote holds, 131072 step truncation stubs, 262144 tag 0x64 gate, 524288 macro executor, 1048576 camera breadcrumbs, 2097152 GM position trace, 4194304 network icon stepper); takes effect at the next `pol on`'
    )
    context.pol_report(report)
end

local function cutscene_force(context, second)
    context.native.cutscene(second ~= 'off', math.max(0, tonumber(context.settings.cutscenefps) or 0), second ~= 'off')
    context.say(
        'cutscene mode forced ' .. (
            second ~= 'off' and 'on' or 'off') .. ' (diagnostic; the next status change sets it back)')
end

local function trace(context, first)
    context.native.traceon(first ~= 'off')
    context.say('crash trace ring ' .. (first ~= 'off' and 'on' or 'off'))
end

local function cpu(context, first)
    context.native.cpu(first == 'on')
    context.say('CPU accounting ' .. (first == 'on' and 'on' or 'off'))
end

local function skin_validate(context, second)
    if second == nil then
        local counts = context.native.skinvalidatestats()
        context.say(
            string.format(
                'skinning validation %s: validated %d vertices, mismatches %d, max error %.5f',
                counts.on and 'on' or 'off',
                counts.validated,
                counts.mismatches,
                counts.max_error))
        return
    end
    context.native.skinvalidate(second ~= 'off')
    context.say(
        'skinning validation ' .. (
            second ~= 'off' and 'on: the client skins on the CPU and the record parsing is checked against it' or 'off')
    )
end

local function skin_unreproduced(context, second)
    context.native.skinunreproduced(second == 'on')
    context.say('every skinned draw judged unreproduced: ' .. (second == 'on' and 'on' or 'off'))
end

local function skin_mode(context, second)
    local asked = tonumber(second) or (second == 'back')
    local mode, own = context.native.skinanimationmode(asked)
    if mode == nil then
        context.say('animation mode: its signature does not match once in this client')
        return
    end
    context.say(
        'animation mode ' .. mode .. (
            own
                and (' (the client\'s own ' .. own .. ', back at `skin mode back` and at the unload)')
                or ' (the client\'s own)'))
end

local function skin_ab(context, words, second)
    local m = ({ diffuse = 1, tex0 = 2, tex1 = 3, full = 4, off = 0 })[second or 'off'] or 0
    if not context.native.skinab(m, tonumber(words[3]) or every_state_group,
            ({ texgen = 1, new = 2 })[words[4] or ''] or 0) then
        context.say('skinning A/B pixel test: the switch asked before is not taken yet; ask again after a frame')
        return
    end
    context.say(
        'skinning A/B pixel test ' .. (m == 0 and 'off' or second) .. (
            ( { texgen = ', stage-0 texgen draws only', new = ', meshes first seen from now only' } )[words[4] or '']
                or '') .. (m ~= 0 and ' (needs validate on; the frame is cleared around the tested draw)' or ''))
end

local function shadowbatch_compare(context, second)
    if second == nil then
        local counts = context.native.shadowcomparestats()
        context.say(
            string.format(
                'shadow mask comparison %s: %d sessions compared, %d pixels both covered, %d covered by one side only, %d colour differences, largest difference %d; %d not compared, %d left out; worst session %d and %d per million',
                counts.on and 'on' or 'off',
                counts.sessions,
                counts.covered_both,
                counts.one_side,
                counts.colour_mismatches,
                counts.largest,
                counts.failures,
                counts.left_out,
                counts.worst_one_side_ppm,
                counts.worst_colour_ppm))
        return
    end
    if second == 'drop' then
        context.native.shadowcompare(2)
        context.say(
            'shadow mask comparison on, the replay leaving out each compared session\'s last silhouette (a test of the comparison: the masks must differ)'
        )
        return
    end
    context.native.shadowcompare(second ~= 'off')
    context.say(
        'shadow mask comparison ' .. (
            second ~= 'off'
                and 'on: one mask session a frame drawn the client\'s way (its vertices current under `skin validate on`), replayed and compared'
                or 'off'))
end

local function zonebatch_validate(context, second)
    if second == nil then
        local counts = context.native.zonebatchvalidatestats()
        context.say(
            string.format(
                'zone batching validation %s: tests %d, pixels drawn %.0f / %.0f, coverage mismatches %d, colour mismatches %d, failures %d',
                counts.on and 'on' or 'off',
                counts.tests,
                counts.drawn_a,
                counts.drawn_b,
                counts.coverage_mismatches,
                counts.colour_mismatches,
                counts.failures))
        return
    end
    context.native.zonebatchvalidate(second ~= 'off')
    context.say(
        'zone batching validation ' .. (
            second ~= 'off'
                and
                    'on: the client draws the zone pass into a cleared frame, the groups are drawn after it and compared (wrecks the display)'
                or 'off'))
end

local function zonebatch_dump(context, second)
    context.native.zonebatchdump(second == 'diff')
    context.say(
        'the next validated pair' .. (
            second == 'diff' and ' that differs' or '') .. ' is written to C:\\lagbgone_ab_a.bmp and _b.bmp')
end

local function zonebatch_pick(context, second)
    local ordinal = tonumber(second) or every_draw_in_turn
    context.native.zonebatchpick(ordinal)
    context.say('single-draw validation tests ordinal ' .. ordinal)
end

local function zonebatch_mode(context, second)
    local bits = tonumber(second) or 0
    context.native.zonebatchmode(bits)
    context.say('zone batching diagnosis mode ' .. bits)
end

-- The engine reads the device's programs at a frame's start: they are printed once two more frames were presented.
local program_looks = 40  -- the two frames are looked for this many times,
local program_look_seconds = 0.05  -- this far apart
local function zonebatch_programs_say(context)
    local found, other = {}, 0
    for _, p in ipairs(context.native.zonebatchprograms()) do
        if p.lights >= 0 then
            found[#found + 1] = string.format('0x%x = %d lights (%d dwords)', p.handle, p.lights, p.dwords)
        else
            other = other + 1
        end
    end
    context.say(
        string.format(
            'the client\'s zone programs on the device: %s; %d other vertex programs of that size',
            #found > 0 and table.concat(found, ', ') or 'none',
            other))
end
local function zonebatch_programs(context)
    local presented = context.native.presented()
    context.native.zonebatchprograms(true)
    coroutine.schedule(function()
        for _ = 1, program_looks do
            if context.native.presented() - presented >= 2 then
                zonebatch_programs_say(context)
                return
            end
            coroutine.sleep(program_look_seconds)
        end
        context.say('the client\'s zone programs: no frame was drawn in which to read them')
    end, 0)
end

local function fx_ab(context, second)
    context.native.fx3ab(({ copies = 2, ffdraw = 3, vsonly = 4, off = 0 })[second or 'on'] or 1)
    context.say(
        'effects layer A/B of the draws in the range (the client\'s path vs the layer, compared on the frame): ' .. (
            second ~= 'off' and 'on' or 'off'))
end

local function fx_abrr(context, second)
    context.native.fx3abrr(tonumber(second) or 0)
    context.say(
        'effects layer A/B: one draw a frame, index = frame mod ' .. tostring(second or 0) ..
            ' (0: every draw in the range)')
end

local function fx_range(context, words, second)
    local low = tonumber(second) or 0
    local high = tonumber(words[3]) or default_range_end
    context.native.fx3range(low, high)
    context.say('effects layer: draws ' .. tostring(low) .. '..' .. tostring(high) .. ' of each scene take the layer')
end

local function fx_census(context)
    context.native.fxcensus(true)
    context.say('particle census: the next frame\'s matched draws are recorded; `fx show` prints them')
end

local function fx_show(context)
    local text = context.native.fxcensus(false)
    if not text then
        context.say('no particle census recorded yet')
    else
        for line in text:gmatch('[^\n]+') do
            context.say(line)
        end
    end
end

local function fx_dump(context)
    context.native.fx3dump(true)
    context.say('effects layer: the small buffer is read back at the next composite')
end

local function fx_frame(context)
    context.native.framedump()
    context.say('the frame at the next Present is written to C:\\lagbgone_frame.bmp')
end

local function fx_bias(context, second)
    local units = tonumber(second) or 0
    context.native.fx3bias(units)
    context.say(
        'effects layer depth tolerance (diagnostic; 0 is the test the client makes): ' .. tostring(units) ..
            ' view units toward the camera')
end

local function fx_rbias(context, second)
    local share = tonumber(second) or 0
    context.native.fx3rbias(share)
    context.say(
        'effects layer depth tolerance growing with distance (diagnostic; 0 is the test the client makes): ' ..
            tostring(share) .. ' of the view depth, toward the camera')
end

local function fx_rect_check(context, words)
    context.native.fxrectcheck(tonumber(words[3]) or default_rect_checks)
    local counts = context.native.fxrectcheckstats()
    context.say(
        string.format(
            'layer paint rectangle checks %d (%d pending), with content outside %d (%d texels, worst %d texels out, %d failures)',
            counts.checks,
            counts.pending,
            counts.checks_out,
            counts.texels_out,
            counts.worst,
            counts.failures))
end

-- every failure the engine keeps, notes included, as one text: ` failures=kind name; ...`, or nothing
local function failures_text(stats)
    local parts = {}
    for _, failure in ipairs(stats.failures) do
        parts[#parts + 1] = failure.kind .. ' ' .. failure.name
            .. (failure.site ~= 0 and string.format('+%x', failure.site) or '')
    end
    return #parts > 0 and (' failures=' .. table.concat(parts, '; ')) or ''
end

-- The engine's own status, a line a part: printed after the player's lines when the status is asked of a debug engine.
local function engine_status(context)
    local stats = context.native.stats()
    context.say(
        string.format(
            'probe hook=%s enabled=%s calls=%d deferred=%d synchronous=%d states=%d surfaces=%d lock_fail=%d copy_fail=%d%s',
            tostring(stats.hooked),
            tostring(stats.enabled),
            stats.calls,
            stats.deferred,
            stats.synchronous,
            stats.states,
            stats.surfaces,
            stats.lock_failures,
            stats.copy_failures,
            (
                (stats.rehooks or 0) > 0
                    and string.format(
                        ' device hooks re-applied %d times (%d slots: the Direct3D 8 runtime rewrites its table when a state block is recorded)',
                        stats.rehooks,
                        stats.rehook_slots)
                    or '') .. failures_text(stats)))
    context.say(
        string.format(
            'probe pass=%s: %s; last frame %d probes, %d batched in %d rounds, %d one at a time%s; lag %d frames%s',
            tostring(stats.probe_pass),
            stats.probe_pass
                and (stats.probe_defer and 'batched before Present' or 'off, probes run where the client runs them')
                or 'not installed',
            stats.probe_last_frame or 0,
            stats.probe_batched or 0,
            stats.probe_rounds or 0,
            stats.probe_fallback or 0,
            (stats.probe_read_failures or 0) > 0 and (' read failures ' .. stats.probe_read_failures) or '',
            stats.probe_lag or 0,
            stats.probe_batch_failed and ' (batching unavailable)' or ''))
    context.say(
        string.format(
            'truestep=%s step=%.3f ticks (%.0f fps) cadence=%s logic=%d Hz cap=%s%s drift=%+.1f ticks probe_depth=%d frames=%d',
            tostring(stats.truestep),
            stats.step,
            stats.step > 0 and 60 / stats.step or 0,
            stats.stock_mode
                and ('stock: ' .. string.format('%.0f', stats.whole) .. ' whole ticks for everyone')
                or (
                    stats.locked
                        and ('locked, 1 tick per ' .. stats.cadence .. ' frames')
                        or 'free-running (frame rate is not near a multiple of 60)'),
            stats.logic_hz,
            stats.cutscene
                and ((stats.cutscene_fps > 0 and (stats.cutscene_fps .. ' fps') or 'off') .. ' (cutscene)')
                or (stats.fps_cap > 0 and (stats.fps_cap .. ' fps') or 'off'),
            stats.fps_mode == -1 and ' (auto)' or '',
            stats.drift or 0,
            stats.probe_depth or 2,
            stats.frames))
    context.say(
        string.format(
            'cursor changes coalesced to one SetCursor a frame: %s (%d requests, %d calls made)',
            stats.cursor_on and 'on' or 'off',
            stats.cursor_req or 0,
            stats.cursor_calls or 0))
    context.say(
        string.format(
            'smoothings scaled to the frame: %d of %d sites (turn loops entered %d times, %d at a fraction of a tick); chat caret %s',
            stats.smooth_found or 0,
            stats.smooth_total or 0,
            stats.turn_calls or 0,
            stats.turn_frac or 0,
            stats.caret and 'on the tick clock' or 'not found'))
    context.say(
        string.format(
            'truncating call sites matched %d of %d in %d of %d functions',
            stats.sites_found or 0,
            stats.sites_total or 0,
            stats.site_fns_found or 0,
            stats.site_fns_total or 0))
    context.say(
        'DXVK: ' .. (
            stats.dxvk_build ~= ''
                and ('the release build ' .. stats.dxvk_build .. ', its refusals lifted')
                or 'not a build of the engine\'s table: nothing of it is changed'))
end

-- Handles a typed command if it is one of these: true when it was, false to leave it to lagbgone.lua.
--   command  the command, in lower case
--   words    the words typed after it
--   context  what these commands use of lagbgone.lua: native (the engine), say (prints a line in the chat log),
--            settings (the saved settings), pol_report (prints `pol`'s report from the table native.pol returns) and
--            problems_notice (prints, after the seconds given, what the engine could not put in, when it has not
--            printed the same lines in this load)
return function(command, words, context)
    local first = words[1] and words[1]:lower() or nil
    local second = words[2] and words[2]:lower() or nil
    if command == 'rtcensus' then
        rtcensus(context, first)
    elseif command == 'unhook' then
        unhook(context)
    elseif command == 'hooks' then
        hooks(context, first)
    elseif command == 'pol' and first == 'mask' then
        pol_mask(context, second)
    elseif command == 'cutscenefps' and first == 'force' then
        cutscene_force(context, second)
    elseif command == 'trace' then
        trace(context, first)
    elseif command == 'cpu' then
        cpu(context, first)
    elseif command == 'skin' and first == 'validate' then
        skin_validate(context, second)
    elseif command == 'skin' and first == 'unreproduced' then
        skin_unreproduced(context, second)
    elseif command == 'skin' and first == 'mode' then
        skin_mode(context, second)
    elseif command == 'skin' and first == 'ab' then
        skin_ab(context, words, second)
    elseif command == 'shadowbatch' and first == 'compare' then
        shadowbatch_compare(context, second)
    elseif command == 'zonebatch' and first == 'validate' then
        zonebatch_validate(context, second)
    elseif command == 'zonebatch' and first == 'dump' then
        zonebatch_dump(context, second)
    elseif command == 'zonebatch' and first == 'pick' then
        zonebatch_pick(context, second)
    elseif command == 'zonebatch' and first == 'mode' then
        zonebatch_mode(context, second)
    elseif command == 'zonebatch' and first == 'programs' then
        zonebatch_programs(context)
    elseif command == 'fx' and first == 'ab' then
        fx_ab(context, second)
    elseif command == 'fx' and first == 'abrr' then
        fx_abrr(context, second)
    elseif command == 'fx' and first == 'range' then
        fx_range(context, words, second)
    elseif command == 'fx' and first == 'census' then
        fx_census(context)
    elseif command == 'fx' and first == 'show' then
        fx_show(context)
    elseif command == 'fx' and first == 'dump' then
        fx_dump(context)
    elseif command == 'fx' and first == 'frame' then
        fx_frame(context)
    elseif command == 'fx' and first == 'bias' then
        fx_bias(context, second)
    elseif command == 'fx' and first == 'rbias' then
        fx_rbias(context, second)
    elseif command == 'fx' and first == 'rect' and second == 'check' then
        fx_rect_check(context, words)
    elseif command == 'hazelayer' then
        context.problems_notice(0)
    elseif command == 'engine status' then
        engine_status(context)
    else
        return false
    end
    return true
end
