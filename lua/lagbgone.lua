-- SPDX-License-Identifier: MIT
-- Copyright (c) 2026 Genoxd
--[[
    lagbgone, the Lua side: it loads the engine (libs/_lagbgone.dll), starts it, applies the settings of
    data/settings.xml and handles the commands. Every reply starts with `lagbgone:`.

        //lagbgone                     the status
        //lagbgone help                the commands (also any word that is no command)
        //lagbgone fps [N|0|auto]      the frame cap: N fps, none, or a multiple of 60 picked from the frames' work
        //lagbgone fastcs [on|off]     cutscenes at the game's own step with at least one tick a frame, or as they are
        //lagbgone cutscenefps [0|N|off]  with fastcs on, the cap during a cutscene: none, N, or the normal one
        //lagbgone glow [on|off | div N | spread N]  the avatar glow, its divisor (2, 4 or 8), its ring's spread
        //lagbgone fx lowres div N     the effects layer at the frame's size over N, 1 to 8
        //lagbgone fx share div N      the frame copy for the distortion effects at the frame's size over N, 1 to 8
        //lagbgone skin | zonebatch | shadowbatch [on|off]  test toggles: GPU skinning, zone batching, the shadow
                                       mask batching
        //lagbgone fx haze | share | cut [on|off]  test toggles: the haze pass, the frame-copy sharing, the sprite cut

    A setting (fps, fastcs, cutscenefps, glow, the two fx div) is saved in data/settings.xml, for the character
    logged in, or for every character with `global` as the last word or with no character logged in. A test toggle
    lasts until the add-on is unloaded.
]]

_addon.name = 'lagbgone'
_addon.author = 'Genoxd'
_addon.version = '1.3.2'
_addon.command = 'lagbgone'

-- Load the engine DLL from libs/, the way the other native addons do.
local addon_path = windower.addon_path:gsub('\\', '/')
package.cpath = package.cpath .. ';' .. addon_path .. 'libs/?.dll'

package.loaded['_lagbgone'] = nil
local loaded, native = pcall(require, '_lagbgone')
if not loaded then
    windower.add_to_chat(
        123, 'lagbgone could not start: its file libs/_lagbgone.dll did not load. Reinstall the addon.')
    return
end

-- The line printed when the engine cannot start, by the cause the engine names; any other failed check is shown by its
-- number.
local function start_failure_line(cause, number)
    if cause == 'unknown_game_version' then
        return 'lagbgone could not start: it does not recognise this version of the game. Check for a newer lagbgone.'
    elseif cause == 'game_still_starting' then
        return 'lagbgone could not start: the game was still starting. Load it again with //lua r lagbgone'
    elseif cause == 'another_copy_loaded' then
        return 'lagbgone could not start: another copy of lagbgone is already loaded.'
    elseif cause == 'unload_unfinished' then
        return 'lagbgone could not start: it did not finish unloading last time. Restart the game.'
    end
    return 'lagbgone could not start: error ' .. number .. '.'
end

-- The engine starts before anything is registered (requiring the config library registers an event of its own), so a
-- start that fails is undone and the addon stops with nothing left behind, as it does when the DLL does not load.
do
    -- the start puts the frame step in; its cap comes with the settings below
    local started, cause, number = native.install()
    if started then
        -- one SetCursor a frame: with Shift held the client hides and shows its cursor inside every frame, and under
        -- Wine each flip waits on the display server
        native.cursor(true)
    end
    if not started then
        native.remove()
        windower.add_to_chat(123, start_failure_line(cause, number))
        return
    end
end
-- Registered as soon as the engine has started, so that an error further down still has every hook and patch removed
-- at unload: on the render thread (or on this one when no frame arrives); it returns only once that is done.
windower.register_event('unload', function()
    native.remove()
end)

-- a reply of the add-on, in the chat log
local function say(text)
    windower.add_to_chat(207, 'lagbgone: ' .. text)
end

-- Settings (Windower's config library, data/settings.xml): a <global> block and one block per character. A character
-- without a block takes the global values; a value set equal to the global one is not written to the character's block.
local config = require('config')
-- flat scalar keys on purpose: the library saves nested tables by reference and types every XML value by its text, so
-- nested or string settings lose changes; fps: a multiple of 60, 0 for no cap, -1 for auto
local defaults = {
    fps = 60,  -- the frame cap
    glow = true,  -- the avatar glow
    glowdiv = 2,  -- its divisor: 2, 4 or 8
    glowspread = 0,  -- its ring's spread; 0 for one in proportion to the viewport
    cutscenefps = 0,  -- with fastcs on, the cap during a cutscene: 0 for none, -1 for the normal cap
    fastcs = false,  -- cutscenes at the game's own step
    layerdiv = 1,  -- the effects layer at the frame's size over this, 1 to 8
    sharediv = 2  -- the frame copy for the distortion effects at the frame's size over this, 1 to 8
}
local settings = config.load(defaults)
-- the frame cap of these settings into the engine
local function apply_fps(values)
    native.fps(tonumber(values.fps) or 60)
end
-- the glow ring's spread in words. 0: the ring's viewport width x 1.85 / 3840 (1.85 at 3840 wide, in proportion on
-- other widths)
local function spread_word(value)
    value = tonumber(value) or 0
    return value > 0 and tostring(value) or 'fitted to your screen'
end
-- the frame cap in words
local function fps_word(value)
    value = tonumber(value) or 60
    return value < 0 and 'auto' or (value > 0 and (value .. ' fps') or 'off')
end
-- the glow's divisor, spread and switch of these settings into the engine
local function apply_glow(values)
    native.glowdiv(tonumber(values.glowdiv) or 2)
    native.glowspread(tonumber(values.glowspread) or 0)
    native.glow(values.glow == true or values.glow == 'true')
end
-- Cutscenes (status 4) with fastcs on: the frame cap becomes cutscenefps (0 = none, -1 = the normal cap) and every
-- frame advances the game one whole tick at least, the client's own rule, so the cutscene runs at frame rate / 60 times
-- normal speed. With fastcs off (the default) a cutscene changes nothing: the normal cap and the honest pacing, so it
-- plays as it should. Suspended between the zone-out packet and the zone-in one: the client's zone-change timeouts
-- count frames in the whole-tick mode. Suspended too while a menu is open, so that a choice the cutscene asks for is
-- made at the normal cap and pacing; and over from the moment the game tells the server that its event has ended,
-- which is before the status changes: the wait for the server's answer is not part of the cutscene.
local cutscene = { playing = false, zoning = false, menu = false, ended = false }
-- whether these settings have fastcs on
local function fast_on(values)
    return values.fastcs == true or values.fastcs == 'true'
end
-- the cutscene settings in words
local function cutscenes_word(values)
    if not fast_on(values) then
        return 'at normal speed'
    end
    local cap = tonumber(values.cutscenefps) or 0
    return 'fast (' .. (cap < 0 and 'your normal cap' or (cap > 0 and (cap .. ' fps') or 'no cap')) .. ')'
end
-- What a cutscene changes now, into the engine: whether the cutscene cap is in force (not at -1, the normal cap), that
-- cap, and whether the game's own step runs.
local function apply_cutscene(values)
    local cap = tonumber(values.cutscenefps) or 0
    -- fastcs off: a cutscene changes nothing
    local fast = cutscene.playing and not cutscene.zoning and not cutscene.menu and not cutscene.ended
        and fast_on(values)
    native.cutscene(fast and cap >= 0, (fast and cap >= 0) and cap or 0, fast)
end
-- every saved setting into the engine
local function apply_settings(values)
    apply_fps(values)
    apply_glow(values)
    apply_cutscene(values)
    native.fxlayerdiv(tonumber(values.layerdiv) or 1)
    native.fxsharediv(tonumber(values.sharediv) or 2)
end
-- the library re-reads the file at login and logout and calls this: the character's block, or the global one
config.register(settings, apply_settings)
-- Saving. The library writes the whole file from the memory of the client that saves, as that client read it when it
-- loaded the addon: with several clients on one file a save drops every block another client wrote since and every edit
-- made by hand, and its 'all' save clears every character block. So a save re-reads the file first and puts the one
-- changed value back, and a global change edits the file's global block in place: one key, nothing else touched.
local settings_file = addon_path .. 'data/settings.xml'
-- One key of the file's global block rewritten in place, or added when the block has none. False when the file or its
-- global block cannot be had.
local function global_set(key, value)
    local file = io.open(settings_file, 'r')
    if not file then
        return false
    end
    local text = file:read('*a')
    file:close()
    local block_start, block_end = text:find('<global>.-</global>')
    if not block_start then
        return false
    end
    local newline = text:find('\r\n', 1, true) and '\r\n' or '\n'
    local line = string.format('<%s>%s</%s>', key, tostring(value), key)
    local block, replaced = text:sub(block_start, block_end):gsub('<' .. key .. '>.-</' .. key .. '>', line, 1)
    if replaced == 0 then
        block = block:gsub('</global>', '    ' .. line .. newline .. '    </global>', 1)
    end
    file = io.open(settings_file, 'w')
    if not file then
        return false
    end
    file:write(text:sub(1, block_start - 1) .. block .. text:sub(block_end + 1))
    file:close()
    return true
end
-- Whether the file's global block has the key. True also when the file or the block cannot be read: nothing is added
-- then.
local function global_has(key)
    local file = io.open(settings_file, 'r')
    if not file then
        return true
    end
    local text = file:read('*a')
    file:close()
    local block = text:match('<global>.-</global>')
    return not block or block:find('<' .. key .. '>', 1, true) ~= nil
end
-- The setting saved, and what was done in words. scope is the optional last word of a command: `global` saves for
-- every character.
local function save_settings(scope, key)
    local value = settings[key]
    -- a key the file's global block does not have yet: the library would write this character's value there
    if not global_has(key) then
        global_set(key, defaults[key])
    end
    local info = windower.ffxi.get_info()
    local player = info and info.logged_in and windower.ffxi.get_player()
    if scope == 'global' or scope == 'all' or not player then
        if not global_set(key, value) then
            return 'not saved: data/settings.xml could not be written'
        end
        config.reload(settings)
        settings[key] = value
        apply_settings(settings)
        -- this character's own value for the key goes (it equals the global now); other characters keep theirs
        if player then
            config.save(settings)
        end
        return 'saved for every character'
    end
    -- the file as it is now, plus this change
    config.reload(settings)
    settings[key] = value
    apply_settings(settings)
    config.save(settings)
    return 'saved for ' .. player.name
end
-- Login and logout: the library re-reads the file at both events, but it picks the character's block from the player
-- object, which can lag the login event by a few frames (and may outlive the logout event). Re-read once the player
-- state has settled.
local function reload_settings()
    -- the character's block over the global one when a player exists, the global one alone otherwise; applies through
    -- the registered callback
    config.reload(settings)
end
windower.register_event('login', function(name)
    coroutine.schedule(function()
        for _ = 1, 40 do
            local player = windower.ffxi.get_player()
            if player and (not name or player.name == name) then
                break
            end
            coroutine.sleep(0.25)
        end
        reload_settings()
    end, 0)
end)
windower.register_event('status change', function(new, old)
    if new == 4 then
        cutscene.playing = true
        cutscene.menu = false
        cutscene.ended = false
        apply_cutscene(settings)
    elseif old == 4 then
        cutscene.playing = false
        cutscene.menu = false
        cutscene.ended = false
        apply_cutscene(settings)
    end
end)
-- A menu opened or closed during a cutscene. Windower has no event for it, so it is asked once a frame, and only
-- while a cutscene plays with fastcs on.
windower.register_event('prerender', function()
    if not cutscene.playing or not fast_on(settings) then
        return
    end
    local open = windower.ffxi.get_info().menu_open == true
    if open ~= cutscene.menu then
        cutscene.menu = open
        apply_cutscene(settings)
    end
end)
-- the packet by which the game ends an event or asks the server about one that goes on (0x05B), where its mode lies
-- in the packet as the Lua gets it (a 16-bit number), and the mode that ends the event
local event_end_packet = 0x05B
local event_end_mode_at = 0x0F
local event_end_mode = 0
-- the packets by which the server begins an event
local event_begin_packets = { [0x032] = true, [0x033] = true, [0x034] = true }
windower.register_event('outgoing chunk', function(id, original)
    -- the last packet sent when zoning out
    if id == 0x00D and cutscene.playing and not cutscene.zoning then
        cutscene.zoning = true
        apply_cutscene(settings)
    end
    if id == event_end_packet and cutscene.playing and not cutscene.ended and original then
        local low, high = original:byte(event_end_mode_at, event_end_mode_at + 1)
        if low and high and low + high * 256 == event_end_mode then
            cutscene.ended = true
            apply_cutscene(settings)
        end
    end
end)
windower.register_event('incoming chunk', function(id, original, modified, injected)
    -- zoned in: the cutscene mode resumes if one is still playing
    if id == 0x00A and not injected and cutscene.zoning then
        cutscene.zoning = false
        apply_cutscene(settings)
    end
    -- another event begins before the status has changed: a cutscene plays again
    if event_begin_packets[id] and not injected and cutscene.ended then
        cutscene.ended = false
        apply_cutscene(settings)
    end
end)
windower.register_event('logout', function()
    cutscene.playing = false
    cutscene.zoning = false
    cutscene.menu = false
    cutscene.ended = false
    coroutine.schedule(function()
        for _ = 1, 40 do
            if not windower.ffxi.get_player() then
                break
            end
            coroutine.sleep(0.25)
        end
        reload_settings()
    end, 0)
end)

-- GPU skinning on by default; `skin off` returns to the client's own skinning
native.skin(true)
-- loaded inside a cutscene
do
    local player = windower.ffxi.get_player()
    cutscene.playing = player ~= nil and player.status == 4
end
-- the frame cap (60 by default) and the avatar glow (on, div 2, spread 0 = in proportion to the viewport by default)
-- from data/settings.xml: the character's block over the global one
apply_settings(settings)
-- the effects layer on by default: at the default divisor 1 it takes no draw, and its depth texture serves the haze
-- pass; `fx lowres off` returns every effect draw to the client
native.gbmode(3)
-- one copy of the frame for all the distortion bands of a run (songs, heat shimmer) instead of the client's copy per
-- band, on by default; `fx share off` returns to the client's own captures
native.fxshare(true)
-- the layer painted onto the frame over the rectangle its draws cover, not the whole viewport: the same pixels (the
-- buffer is transparent elsewhere)
native.fxrect(true)
-- zone batching is switched on under Wine alone
native.zonebatch(native.onwine())
-- Wine: a background keyboard answers Acquire as Windows does, so the client stops recreating it every frame
if native.onwine() then
    native.bgacquire(true)
end

-- What the engine could not put in, as lines for a player (none when everything is in). The engine names each failure
-- (native.stats().failures: its kind, its name, and a site where one name stands for several); a name leads to one
-- place in the source, and the version says which source. The engine's notes are left out: nothing a player misses.
-- A DXVK build that refuses the haze pass, or the particle layer as well, gets a line of its own for each, and what it
-- refuses there (the pass's shaders, the layer's depth texture) is not listed as a refusal beside it.
local names_a_line = 10
local haze_shaders_name = 'haze shaders'  -- the engine's names for those two failures
local layer_depth_name = 'effects layer depth texture'
local function problem_lines(stats)
    local haze_refused = stats.haze_layer == 'refused'
    local particles_refused = false
    local names = { match = {}, graphics = {}, setup = {} }
    for _, failure in ipairs(stats.failures) do
        local list = names[failure.kind]
        if haze_refused and failure.name == layer_depth_name then
            particles_refused = true
        elseif list and not (haze_refused and failure.name == haze_shaders_name) then
            list[#list + 1] = failure.site ~= 0 and string.format('%s+%x', failure.name, failure.site) or failure.name
        end
    end
    local lines = {}
    -- a kind's names, ten a line, then what they mean for the player
    local function add(head, list, meaning)
        for first = 1, #list, names_a_line do
            local last = math.min(first + names_a_line - 1, #list)
            lines[#lines + 1] = (first == 1 and ('lagbgone ' .. _addon.version .. ': ' .. head) or 'lagbgone: ')
                .. table.concat(list, ', ', first, last) .. (last < #list and ',' or '')
        end
        lines[#lines + 1] = 'lagbgone: ' .. meaning
    end
    local function above(list)
        return #list > names_a_line and 'the lines above' or 'the line above'
    end
    if haze_refused then
        lines[#lines + 1] = 'lagbgone ' .. _addon.version
            .. ': this DXVK build is not supported: no heat haze fix.'
    end
    if particles_refused then
        lines[#lines + 1] = 'lagbgone ' .. _addon.version
            .. ': this DXVK build is not supported: no smaller spell particles.'
    end
    if #names.match > 0 then
        add(
            string.format(
                'failed to match %d function%s in this version of the game: ',
                #names.match,
                #names.match == 1 and '' or 's'),
            names.match,
            (#names.match == 1 and 'that fix is' or 'those fixes are')
                .. ' off. Check for a newer lagbgone; if there is none, report ' .. above(names.match) .. '.')
    end
    if #names.graphics > 0 then
        add(
            'your graphics layer refused: ',
            names.graphics,
            (#names.graphics == 1 and 'that feature is' or 'those features are') .. ' off.')
    end
    if #names.setup > 0 then
        add(
            'could not set up: ',
            names.setup,
            (#names.setup == 1 and 'that part is' or 'those parts are') .. ' off. Report ' .. above(names.setup) .. '.')
    end
    return lines
end

-- The problems' lines unprompted: some seconds after a character logs in (chat printed with no character logged in
-- goes nowhere), or after the load when one is logged in already. The same lines are not printed twice in a load.
local problems_notice_seconds = 5
local problems_shown = ''
local function problems_notice(seconds)
    coroutine.schedule(function()
        if not windower.ffxi.get_info().logged_in then
            return
        end
        local lines = problem_lines(native.stats())
        local text = table.concat(lines, '\n')
        if text ~= problems_shown then
            problems_shown = text
            for _, line in ipairs(lines) do
                windower.add_to_chat(123, line)
            end
        end
    end, seconds)
end
problems_notice(problems_notice_seconds)
windower.register_event('login', function()
    problems_notice(problems_notice_seconds)
end)

-- a size setting in words: the frame's size over the divisor
local function size_word(divisor)
    divisor = tonumber(divisor) or 1
    return divisor > 1 and ('at 1/' .. divisor .. ' size') or 'full size'
end
-- the status: the frame cap and the rate now, the saved settings, and what could not be put in
local function status()
    local stats = native.stats()
    windower.add_to_chat(
        207,
        string.format(
            'lagbgone %s: frame cap %s, running at %.0f fps',
            _addon.version,
            fps_word(settings.fps),
            stats.step > 0 and 60 / stats.step or 0))
    local glow_on = settings.glow == true or settings.glow == 'true'
    local spread = tonumber(settings.glowspread) or 0
    say(
        string.format(
            'glow %s, cutscenes %s, particles %s, screen effects %s',
            glow_on
                and ('on (div ' .. tostring(settings.glowdiv) .. (spread > 0 and (', spread ' .. spread) or '') .. ')')
                or 'off',
            cutscenes_word(settings),
            size_word(settings.layerdiv),
            size_word(settings.sharediv)))
    local problems = problem_lines(stats)
    if #problems == 0 then
        say('no problems found')
    end
    for _, line in ipairs(problems) do
        windower.add_to_chat(123, line)
    end
end

--[[ not shipped: a release leaves out everything from here to the next "shipped again" line ]]
-- The developer's commands: switches and counters of the engine's parts, which a player's file does not have.
--     on|off                        the probe read-backs deferred, or made the game's way
--     probe defer [off] | lag N     the probe pass on or off; frames between a probe's drawing and its read, 1 to 3
--     truestep [off]                the frame step on, or the game's own truncation
--     logic 30|60                   the whole-tick stream at 30 Hz, or 60
--     pol [on|off]                  the POL budget and tick hooks in, or out; alone: their report
--     fx lowres [off]               the effects layer on, or off
--     fx share batch on|off         the fan batch
--     fx rect [on|off]              the paint rectangle, and its counters
--     strafeband [off|degrees] | motionhold [off|ticks]   the strafe band and the zero-motion hold
--     cursor | keynames | bgacquire [off]   the SetCursor coalescing, the key-name cache, the background keyboard
--     skin | zonebatch | shadowbatch | glow | fx share, each with `stats`   their counters

-- `pol`'s report, from the table native.pol returns
local function pol_report(report)
    say(
        string.format(
            'frame-counted budgets on the zoning path, gated by the native 30 Hz pulse: POL job retries (50 ticks) %s, lobby idle-tick (3600 ticks) %s',
            report.on == 1 and 'hooked' or 'NOT HOOKED',
            report.ms == 1 and 'hooked' or 'NOT HOOKED'))
    say(
        string.format(
            '  probe: POL table %s, retries seen up to %d, last code %d, longest retry run %d ms, retries held %d, jobs that hit 50: %d; lobby counter %s, seen up to %d, longest run %d ms, ticks held %d',
            report.found == 1 and 'found' or 'NOT FOUND',
            report.max_retries,
            report.last_code,
            report.longest_ms,
            report.holds,
            report.fatal,
            report.lobby_found == 1 and 'found' or 'NOT FOUND',
            report.lobby_max,
            report.lobby_longest_ms,
            report.lobby_holds))
    say(
        string.format(
            '  entry hooks in place: %d of 23: 19 per-call counters gated by the 30 Hz pulse or the 60 Hz tick (shutdown flush, music task, avatar fade, mouse cursor, gamepad-config watchdog, start-up pause, indicator ramps, camera hold, effect colour step, gamepad re-enumeration, effect script seconds, mouse-wheel zoom drain, two fishing spot re-checks, emote holds, macro executor, camera breadcrumbs, GM position trace, network icon stepper), the draw wrapper the effects layer reads its caller from, the two avatar glow passes once `glow` is on and the haze step once `fx haze` is on; %d increments held so far; the music task\'s cloned step hand-out %s',
            report.tick_hooks,
            report.tick_undos,
            report.clone == 1 and 'patched' or 'NOT patched'))
    say(
        string.format(
            '  step truncations past the site table (two actor countdowns, two generator restart delays, the dancer animation tick): %d of 5 matched, %d patched, %d calls, %d answered with the stream',
            report.trunc_found,
            report.trunc_patched,
            report.trunc_calls,
            report.trunc_stream))
end

-- the zone batcher's client programs seen, by their point-light count (bit n: the program of n lights, 0 to 4)
local function programs_seen(bits)
    local seen = {}
    for lights = 0, 4 do
        if math.floor(bits / 2 ^ lights) % 2 == 1 then
            seen[#seen + 1] = tostring(lights)
        end
    end
    return #seen > 0 and (table.concat(seen, ', ') .. ' lights') or 'none'
end

-- Handles a typed command if it is one of the developer's: true when it was.
local function developer_command(command, words, first, second)
    if command == 'on' then
        native.enable(true)
        say('probe read-backs deferred')
    elseif command == 'off' then
        native.enable(false)
        say('probe read-backs synchronous (the client\'s own behaviour)')
    elseif command == 'pol' then
        if first == 'on' or first == 'off' then
            -- the hooks go in or out at the frame's end: the answer says what was asked, as glow's does
            local report = native.pol(first == 'on')
            report.on = first == 'on' and 1 or 0
            report.ms = report.on
            pol_report(report)
        else
            pol_report(native.pol())
        end
    elseif command == 'truestep' then
        -- the frame step goes in or out at the frame's end: the answer says what was asked, as pol's does
        if first == 'off' then
            native.truestep(false)
            say('frame step back to the client\'s own truncation')
        else
            native.truestep(true)
            say('frame step un-truncated')
        end
    elseif command == 'logic' then
        local hertz = tonumber(first) == 30 and 30 or 60
        native.logic(hertz)
        say('whole-tick logic at ' .. hertz .. ' Hz')
    elseif command == 'zonebatch' and first == 'stats' then
        local stats = native.zonebatchstats()
        say(
            string.format(
                'zone batching %s: zone draws %d/frame, batched %d, groups %d (one chunk would give %d), indices %d, flushes %d (blended %d, user-pointer %d, clear/target %d, scene end %d, present %d, other %d); copies %d (failed %d, stale %d/frame, dropped %d), chunks %d, vertices %d, pool resets %d; unrecognised %d (fixed-function %d, stride %d, primitive %d, unknown program %d), shader failures %d; point-light programs seen since the zone loaded: %s',
                stats.on and 'on' or 'off',
                stats.seen,
                stats.batched,
                stats.groups,
                stats.groups_one_chunk,
                stats.indices,
                stats.flushes,
                stats.why_blend_dp + stats.why_blend_dip,
                stats.why_up,
                stats.why_clear_rt,
                stats.why_endscene,
                stats.why_present,
                stats.why_other,
                stats.captured,
                stats.capture_failed,
                stats.stale,
                stats.dropped,
                stats.chunks,
                stats.vertices,
                stats.pool_resets,
                stats.unrecognised,
                stats.unrec_fixed,
                stats.unrec_stride,
                stats.unrec_type,
                stats.unrec_program,
                stats.shader_failed,
                programs_seen(stats.programs)))
    elseif command == 'fx' and first == 'lowres' and second ~= 'div' then
        local mode = second == 'off' and 0 or 3
        native.gbmode(mode)
        say(
            'effects layer (fx lowres): ' .. (
                mode == 0
                    and 'off (the client draws every particle at full size)'
                    or 'on: particle draws through the depth-tested layer at the frame\'s size over ' ..
                        tostring(native.fxlayerdiv())))
    elseif command == 'fx' and first == 'share' and (second == 'batch' or second == 'stats') then
        local want = nil
        if second == 'on' then
            want = true
        elseif second == 'off' then
            want = false
        elseif second == 'batch' then
            native.fxsharebatch(words[3] ~= 'off')
        end
        local stats = native.fxshare(want)
        say(
            string.format(
                'frame capture sharing %s: frame copies %d (%dx%d, the frame over %d), captures shared %d (%d of them region captures), band draws redirected %d (%d through a texture transform of their own), fans batched %d in %d draws (batching %s), client captures let through %d, effect-model passes into the capture target drawn as they are %d, copies retired by a frame draw %d, by a colour clear or copy %d, frames with sharing %d; capture target %s, its texture %s, the frame texture %s',
                stats.on and 'on' or 'off',
                stats.copies,
                stats.big_w,
                stats.big_h,
                stats.div,
                stats.shared,
                stats.region,
                stats.redirected,
                stats.composed,
                stats.fans,
                stats.batches,
                stats.batch and 'on' or 'off',
                stats.passed,
                stats.models,
                stats.by_draw,
                stats.by_switch,
                stats.frames,
                stats.target and 'learned' or 'not seen yet',
                stats.texture and 'known' or 'unknown',
                stats.world and 'known' or 'unknown'))
    elseif command == 'fx' and first == 'rect' then
        local want = nil
        if second == 'on' then
            want = true
        elseif second == 'off' then
            want = false
        end
        local stats = native.fxrect(want)
        say(
            string.format(
                'layer paint rectangle %s: paints as a rectangle %d (mean %.1f%% of the frame), whole %d (%d forced by a draw the rectangle could not bound, %d with nothing bounded), skipped with the layer empty %d; draws bounded %d, clipped whole behind the camera %d, not bounded: vertices unreadable %d, crossing the camera plane %d, primitive type %d, stride %d, read-once failures %d',
                stats.on and 'on' or 'off',
                stats.rects,
                stats.rects > 0 and 100 * stats.area / stats.rects or 0,
                stats.whole,
                stats.forced,
                stats.empty,
                stats.skipped,
                stats.draws,
                stats.clipped,
                stats.unreadable,
                stats.behind,
                stats.primtype,
                stats.stride,
                stats.readfail))
    elseif command == 'glow' and first == 'stats' then
        local stats = native.glowstats()
        say(
            string.format(
                'actor glow: %s, div %d, spread %s, hooks %d (1 shrink, 2 ring), helper %dx%d, shrinks %d, rings %d, copies %d, left to the client %d, failures %d',
                stats.on and 'on' or 'off',
                stats.div,
                spread_word(settings.glowspread),
                stats.hooks,
                stats.width,
                stats.height,
                stats.shrinks,
                stats.rings,
                stats.copies,
                stats.client,
                stats.failures))
    elseif command == 'bgacquire' then
        local hooked = native.bgacquire(first ~= 'off')
        say(
            'background keyboard Acquire answered as Windows does: ' .. (
                first ~= 'off' and (hooked and 'on' or 'FAILED to hook DirectInput') or 'off'))
    elseif command == 'shadowbatch' and first == 'stats' then
        -- the switch, then the engine's ten counters in its order (src/shadow.h)
        local on, sessions, recorded, replays, replayed, fallbacks, refused, at_scene_end, at_foreign_switch,
            mesh_gone, before_copy = native.shadowbatch(nil)
        say(
            string.format(
                'shadow mask batching %s: sessions %d, draws recorded %d, replays %d (%d draws; %d at scene end, %d at a foreign switch, %d before a copy), fallbacks %d, refused %d, records skipped %d',
                on and 'on' or 'off',
                sessions,
                recorded,
                replays,
                replayed,
                at_scene_end,
                at_foreign_switch,
                before_copy,
                fallbacks,
                refused,
                mesh_gone))
    elseif command == 'strafeband' then
        local on, degrees, hooked = native.strafeband(tonumber(first) or (first ~= 'off'))
        say(
            'strafe sector kept within ' .. tostring(degrees) .. ' degrees of a boundary (the Shift-held stagger): ' .. (on
                and 'on' or 'off') .. (hooked and '' or ' (hook not installed)'))
    elseif command == 'motionhold' then
        local on, ticks = native.motionhold(tonumber(first) or (first ~= 'off'))
        say(
            'a zero motion speed stands only after ' .. tostring(ticks) ..
                ' ticks of zero (the player\'s reversal spell is under two): ' .. (on and 'on' or 'off'))
    elseif command == 'cursor' then
        local on = native.cursor(first ~= 'off')
        say(
            'cursor changes coalesced to one SetCursor a frame: ' .. (
                on and 'on' or (first ~= 'off' and 'FAILED to patch the SetCursor imports' or 'off')))
    elseif command == 'keynames' then
        native.keynames(first ~= 'off')
        say('key-name cache ' .. (first ~= 'off' and 'on' or 'off'))
    elseif command == 'skin' and first == 'stats' then
        local stats = native.skinstats()
        say(
            string.format(
                'GPU skinning %s: meshes built %d, build failed %d, too many bones %d, shader %s; draws through the shader %d, fallback %d; refreshes %d, palette uploads %d; point lights seen %d',
                stats.on and 'on' or 'off',
                stats.meshes_built,
                stats.build_failed,
                stats.too_many_bones,
                stats.shader_ok == 1 and 'ok' or 'not created',
                stats.draws_gpu,
                stats.draws_fallback,
                stats.refreshes_gpu,
                stats.palette_uploads,
                stats.point_lights_seen))
        say(
            string.format(
                '  not covered by the shader, seen so far: spot lights %d, normalize-normals off %d, specular %d, exponential vertex fog %d, other-handle draws %d, lights dropped for the instruction limit %d; handled: point lights %d, linear vertex fog draws %d, stage-0 texgen draws %d, light configurations %d; meshes rebuilt %d',
                stats.spot_lights,
                stats.normalize_off,
                stats.specular,
                stats.vertex_fog,
                stats.other_handle,
                stats.lights_dropped,
                stats.point_lights_seen,
                stats.vfog_draws,
                stats.stage0_texgen,
                stats.light_configs,
                stats.rebuilt))
        say(
            string.format(
                '  watch: identity palettes %d, scattered palettes %d, stale draws %d, client draws of mapped buffers %d (of which skipped-upload %d), claims dropped at kept uploads %d; model releases %d (entries dropped %d), buffer releases %d (claims dropped %d), live entries %d; buffer map %d keyed',
                stats.identity_palettes or 0,
                stats.scattered_palettes or 0,
                stats.stale_draws or 0,
                stats.client_draws_of_mapped or 0,
                stats.stale_client_draws or 0,
                stats.claims_dropped or 0,
                stats.releases or 0,
                stats.released_entries or 0,
                stats.buffer_releases or 0,
                stats.claims_released or 0,
                stats.live_entries or 0,
                stats.vbmap_keyed or 0))
    elseif command == 'probe' then
        if first == 'defer' then
            native.probedefer(second ~= 'off')
            say(
                'probe read-backs ' .. (
                    second ~= 'off'
                        and 'deferred (the fix)'
                        or 'synchronous (the client\'s own behaviour, for comparison)'))
        elseif first == 'lag' then
            local lag = native.probelag(tonumber(second or '') or 3)
            say('probe results are read ' .. lag .. ' frames after they are drawn')
        else
            say('usage: //lagbgone probe defer on|off | probe lag N')
        end
    else
        return false
    end
    return true
end

-- The test commands, which test or measure the add-on: they exist only with a debug build of the engine (the one that
-- has native.debug) and only when lagbgone_debug.lua sits in this add-on's folder, whatever this file is named. That
-- file returns the function that handles them. The file a player gets has neither this loader nor `debug`.
local function load_test_commands()
    if not native.debug then
        return nil
    end
    local path = addon_path .. 'lagbgone_debug.lua'
    local file = io.open(path, 'r')
    if not file then
        return nil
    end
    file:close()
    return dofile(path)
end
local handle_test_command = load_test_commands()
-- what the test commands use of this file
local test_command_context = {
    native = native, say = say, settings = settings, pol_report = pol_report, problems_notice = problems_notice
}
--[[ shipped again ]]
-- One of the three fx test toggles (haze, share, cut) switched, or left as it is with want nil: whether it is on.
local function fx_toggle(name, want)
    if name == 'haze' then
        return native.fxhaze(want)
    elseif name == 'cut' then
        return native.fxcut(want)
    end
    return native.fxshare(want).on
end

-- the commands, as `help` and any word that is no command print them
local function help()
    windower.add_to_chat(207, 'lagbgone ' .. _addon.version .. '. Add "global" to save a setting for every character.')
    for _, text in ipairs({
        'fps N | auto | 0    frame cap; 0 is none',
        'glow on | off    enable avatar glow',
        'glow div 2 | 4 | 8    bigger numbers look worse but perform better',
        'glow spread N    how far the glow reaches; 0 is auto fit',
        'fastcs on | off    fast cutscenes',
        'cutscenefps 0 | N | off    fast cutscenes: no limit, N fps, your normal cap',
        'fx lowres div N    spell particles, bigger looks worse but performs better',
        'fx share div N    effects that bend the screen, bigger looks worse but performs better',
        'test toggles: skin | zonebatch | shadowbatch on|off, fx haze | share | cut on|off',
        '//lagbgone    your settings and anything not working',
    }) do
        windower.add_to_chat(207, '  ' .. text)
    end
end
-- A test toggle typed: switched when on or off was typed, and what it is now said. switch takes on or off; now gives
-- what the engine has.
local function test_toggle(name, want, switch, now)
    if want ~= nil then
        switch(want)
    end
    local on = want
    if on == nil then
        on = now()
    end
    say(name .. ' ' .. (on and 'on' or 'off'))
end

-- Lua 5.1 creates a hidden local named `arg` in every vararg function, which shadows a parameter of that name; so the
-- words are taken from the vararg.
windower.register_event('addon command', function(command, ...)
    local words = { ... }
    command = (command or 'status'):lower()
    --[[ not shipped: a release leaves out everything from here to the next "shipped again" line ]]
    if handle_test_command and handle_test_command(command, words, test_command_context) then
        return
    end
    -- `debug <words>` goes to a debug engine as typed
    if command == 'debug' and native.debug then
        say(native.debug(table.concat(words, ' ')))
        return
    end
    --[[ shipped again ]]
    local first = words[1] and words[1]:lower() or nil
    local second = words[2] and words[2]:lower() or nil
    local third = words[3] and words[3]:lower() or nil
    local fourth = words[4] and words[4]:lower() or nil
    --[[ not shipped: a release leaves out everything from here to the next "shipped again" line ]]
    if developer_command(command, words, first, second) then
        return
    end
    --[[ shipped again ]]
    -- on or off as typed after the command, nil for anything else; `plain`: nothing, on or off was typed
    local want = nil
    if first == 'on' then
        want = true
    elseif first == 'off' then
        want = false
    end
    local plain = first == nil or want ~= nil
    if command == 'status' then
        status()
        --[[ not shipped: a release leaves out everything from here to the next "shipped again" line ]]
        -- a debug engine's own lines after the player's
        if handle_test_command then
            handle_test_command('engine status', words, test_command_context)
        end
        --[[ shipped again ]]
    elseif command == 'fps' and first == nil then
        local stats = native.stats()
        say('frame cap ' .. (stats.fps_mode == -1 and 'auto' or fps_word(stats.fps_cap)))
    elseif command == 'fps' and (first == 'auto' or tonumber(first)) then
        settings.fps = first == 'auto' and -1 or math.max(0, math.floor(tonumber(first)))
        apply_fps(settings)
        say('frame cap ' .. fps_word(settings.fps) .. ', ' .. save_settings(second, 'fps'))
    elseif command == 'glow' and first == nil then
        say(
            'glow ' .. ((settings.glow == true or settings.glow == 'true') and 'on' or 'off') .. ', div ' ..
                tostring(settings.glowdiv) .. ', spread ' .. spread_word(settings.glowspread))
    elseif command == 'glow' and want ~= nil then
        settings.glow = want
        native.glow(want)
        say('glow ' .. first .. ', ' .. save_settings(second, 'glow'))
    elseif command == 'glow' and first == 'div' and tonumber(second) then
        settings.glowdiv = native.glowdiv(tonumber(second))
        say('glow div ' .. tostring(settings.glowdiv) .. ', ' .. save_settings(third, 'glowdiv'))
    elseif command == 'glow' and first == 'spread' and tonumber(second) then
        settings.glowspread = tonumber(second)
        native.glowspread(settings.glowspread)
        say('glow spread ' .. spread_word(settings.glowspread) .. ', ' .. save_settings(third, 'glowspread'))
    elseif command == 'fastcs' and want ~= nil then
        settings.fastcs = want
        apply_cutscene(settings)
        say('cutscenes ' .. (want and 'fast' or 'at normal speed') .. ', ' .. save_settings(second, 'fastcs'))
    elseif (command == 'fastcs' or command == 'cutscenefps') and first == nil then
        say('cutscenes ' .. cutscenes_word(settings))
    elseif command == 'cutscenefps' and (first == 'off' or tonumber(first)) then
        settings.cutscenefps = first == 'off' and -1 or math.max(0, math.floor(tonumber(first)))
        apply_cutscene(settings)
        local cap = settings.cutscenefps
        local limit = cap > 0 and ('limited to ' .. cap .. ' fps') or 'not limited'
        say(
            'fast cutscenes ' .. (cap < 0 and 'limited to your normal cap' or limit) .. ', ' ..
                save_settings(second, 'cutscenefps'))
    elseif command == 'fx' and first == 'lowres' and second == 'div' and tonumber(third) then
        settings.layerdiv = native.fxlayerdiv(tonumber(third))
        say('particles ' .. size_word(settings.layerdiv) .. ', ' .. save_settings(fourth, 'layerdiv'))
    elseif command == 'fx' and first == 'share' and second == 'div' and tonumber(third) then
        settings.sharediv = native.fxsharediv(tonumber(third))
        say('screen effects ' .. size_word(settings.sharediv) .. ', ' .. save_settings(fourth, 'sharediv'))
    elseif command == 'skin' and plain then
        test_toggle('skin', want, native.skin, function()
            return native.skinstats().on
        end)
    elseif command == 'zonebatch' and plain then
        test_toggle('zonebatch', want, native.zonebatch, function()
            return native.zonebatchstats().on
        end)
    elseif command == 'shadowbatch' and plain then
        -- the engine's switch gives what it has first
        test_toggle('shadowbatch', want, native.shadowbatch, function()
            return (native.shadowbatch(nil))
        end)
    elseif command == 'fx' and (first == 'haze' or first == 'share' or first == 'cut')
        and (second == nil or second == 'on' or second == 'off') then
        local asked = nil
        if second ~= nil then
            asked = second == 'on'
        end
        say('fx ' .. first .. ' ' .. (fx_toggle(first, asked) and 'on' or 'off'))
    else
        help()
    end
end)
