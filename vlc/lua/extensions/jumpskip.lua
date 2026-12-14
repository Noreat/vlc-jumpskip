--[[
    JumpSkip extension for VLC 3.x
    ==============================
    Menu and OSD front end for the jumpskipctl CLI (see README).

    The extension never talks to providers itself. It calls jumpskipctl,
    which owns the cache format and the provider requests:

      jumpskipctl fetch <uri>     resolve and cache the current file
      jumpskipctl playlist <m3u>  cache every playlist item
      jumpskipctl show --json     print the cached segments

    Because VLC Lua extensions have no timers, this extension cannot skip
    automatically. Use jumpskipd for automatic skipping; this dialog is for
    the menu entry, manual skipping and cache housekeeping.

    License: MIT
--]]

local CONFIG_NAME = "vlc-jumpskip-extension.conf"
local OSD_DURATION = 4 * 1000000

local REPORT_TYPES = {
    { value = "intro",        label = "Intro" },
    { value = "recap",        label = "Recap" },
    { value = "outro",        label = "Outro" },
    { value = "preview",      label = "Preview" },
    { value = "post_credits", label = "Post-Credits" },
}

local state = {
    dlg = nil,
    osd_channel = nil,
    status = nil,
    output = nil,
    binary_input = nil,
    binary = "jumpskipctl",
    timeline = nil,
    report_type = nil,
    report_range = nil,
    report_start = nil,
    report_end = nil,
    busy = false,
}

local function config_path()
    local dir = vlc.config.configdir()
    if not dir or dir == "" then
        return nil
    end
    return dir .. "/" .. CONFIG_NAME
end

local function load_binary()
    local path = config_path()
    if not path then return end
    local handle = io.open(path, "r")
    if not handle then return end
    local line = handle:read("*l")
    handle:close()
    if line and line:match("^binary=(.+)$") then
        state.binary = line:match("^binary=(.+)$")
    end
end

local function save_binary(value)
    local path = config_path()
    if not path then return end
    local handle = io.open(path, "w")
    if not handle then return end
    handle:write("binary=" .. value .. "\n")
    handle:close()
end

local function quote(value)
    if package.config:sub(1, 1) == "\\" then
        return '"' .. tostring(value):gsub('"', '""') .. '"'
    end
    return "'" .. tostring(value):gsub("'", "'\\''") .. "'"
end

local function run(args)
    if type(io.popen) ~= "function" then
        return "io.popen is not available in this VLC build", false
    end
    local command = quote(state.binary) .. " " .. args .. " 2>&1"
    vlc.msg.info("jumpskip: running " .. command)
    local handle = io.popen(command)
    if not handle then
        return "could not start jumpskipctl (check the path)", false
    end
    local output = handle:read("*a") or ""
    local ok = handle:close()
    return output, ok
end

local function trim(text)
    return (text:gsub("^%s+", ""):gsub("%s+$", ""))
end

local function shorten(text, limit)
    text = trim(text or "")
    if #text <= limit then
        return text
    end
    return text:sub(1, limit - 1) .. "…"
end

local function set_status(text)
    if state.status then
        state.status:set_text(shorten(text, 120))
    end
end

local function set_output(text)
    if state.output then
        state.output:set_text(shorten(text, 2000))
    end
end

local function osd(text)
    if state.osd_channel then
        vlc.osd.message(text, state.osd_channel, "bottom-right", OSD_DURATION)
    end
end

-- VLC 3.x exposes vlc.input / vlc.var; vlc.player only exists in VLC 4.x.
local function call_first(candidates)
    for _, candidate in ipairs(candidates) do
        local namespace, method = candidate[1], candidate[2]
        local target = vlc[namespace]
        if target and type(target[method]) == "function" then
            local ok, value = pcall(target[method], target)
            if ok and value ~= nil then
                return value
            end
        end
    end
    return nil
end

local function current_item()
    return call_first({
        {"player", "item"},
        {"input", "item"},
        {"playlist", "current_item"},
    })
end

local function current_uri()
    local item = current_item()
    if not item then
        return nil
    end
    local ok, uri = pcall(function() return item:uri() or item:name() end)
    if ok and uri and uri ~= "" then
        return uri
    end
    return nil
end

local function current_duration()
    local item = current_item()
    if not item then
        return 0
    end
    local ok, duration = pcall(function() return item:duration() end)
    if not ok or not duration or duration < 0 then
        return 0
    end
    return duration
end

local function input_object()
    if vlc.object and type(vlc.object.input) == "function" then
        local ok, object = pcall(vlc.object.input)
        if ok then
            return object
        end
    end
    return nil
end

local function get_time_us()
    local player_time = call_first({{"player", "get_time"}})
    if type(player_time) == "number" then
        return player_time
    end
    local object = input_object()
    if object and vlc.var then
        local ok, value = pcall(vlc.var.get, object, "time")
        if ok and type(value) == "number" then
            return value
        end
    end
    return 0
end

local function seek_us(target)
    if vlc.player and type(vlc.player.seek_by_time_absolute) == "function" then
        local ok = pcall(vlc.player.seek_by_time_absolute, target)
        if ok then
            return true
        end
    end
    local object = input_object()
    if object and vlc.var then
        local ok = pcall(vlc.var.set, object, "time", target)
        if ok then
            return true
        end
        local duration = current_duration()
        if duration > 0 then
            pcall(vlc.var.set, object, "position", target / (duration * 1000000))
            return true
        end
    end
    return false
end

local function parse_segments(json)
    local segments = {}
    for kind, start_time, end_time in json:gmatch(
        '{"kind":"([^"]+)","start":([%d%.]+),"end":([%d%.]+)') do
        segments[#segments + 1] = {
            kind = kind,
            start = tonumber(start_time),
            ["end"] = tonumber(end_time),
        }
    end
    return segments
end

local TIMELINE_COLORS = {
    intro = "#E0A030",
    recap = "#4A80D0",
    outro = "#D05050",
    preview = "#50A050",
    post_credits = "#8050B0",
}

local function build_timeline_html(segments, duration, position)
    if not duration or duration <= 0 then
        return "<p>Dauer unbekannt</p>"
    end
    local cells = 60
    local marks = {}
    for _, segment in ipairs(segments or {}) do
        local from = math.max(0, math.floor(segment.start / duration * cells))
        local to = math.min(cells - 1, math.floor(segment["end"] / duration * cells))
        for index = from, to do
            marks[index] = segment.kind
        end
    end
    local playhead = math.min(cells - 1,
        math.max(0, math.floor((position or 0) / duration * cells)))
    local parts = {'<table cellspacing="1" cellpadding="0" width="100%"><tr>'}
    for index = 0, cells - 1 do
        local color = marks[index] and TIMELINE_COLORS[marks[index]] or "#3A3A3A"
        if index == playhead then
            color = "#FFFFFF"
        end
        parts[#parts + 1] = string.format('<td bgcolor="%s" height="14">&nbsp;</td>', color)
    end
    parts[#parts + 1] = '</tr></table>'
    parts[#parts + 1] =
        '<p><font color="#E0A030">Intro</font>  <font color="#4A80D0">Recap</font>  ' ..
        '<font color="#D05050">Outro</font>  <font color="#50A050">Preview</font>  ' ..
        '<font color="#8050B0">Post-Credits</font>  <font color="#FFFFFF">Position</font></p>'
    return table.concat(parts)
end

local function set_timeline_html(html)
    if not state.timeline then
        return
    end
    local ok = pcall(function() state.timeline:set_text(html) end)
    if not ok then
        vlc.msg.warn("jumpskip: timeline widget does not support set_text")
    end
end

local function update_timeline(segments, position)
    set_timeline_html(build_timeline_html(segments, current_duration(), position))
end

local function refresh_timeline()
    local uri = current_uri()
    if not uri then
        set_timeline_html("<p>Keine Datei geladen</p>")
        return
    end
    local output, ok = run("show --json " .. quote(uri))
    if not ok then
        set_timeline_html("<p>Nicht im Cache – bitte zuerst laden</p>")
        set_status("Zeitleiste: nicht im Cache")
        return
    end
    local segments = parse_segments(output)
    update_timeline(segments, get_time_us() / 1000000)
    set_status(string.format("Zeitleiste: %d Segment(e)", #segments))
end

local function load_current()
    local uri = current_uri()
    if not uri then
        set_status("Keine Datei geladen")
        return
    end
    set_status("Lade Segmente für " .. uri .. " …")
    if state.dlg then state.dlg:update() end
    local output, ok = run("fetch " .. quote(uri) ..
        " --duration " .. tostring(math.floor(current_duration())))
    set_output(output)
    set_status(ok and "Segmente geladen" or "Fehler beim Laden (siehe Ausgabe)")
    state.dlg:update()
    if ok then refresh_timeline() end
end

local function collect_playlist(node, out, depth)
    if type(node) ~= "table" or depth > 8 then
        return
    end
    if type(node.path) == "string" and node.path ~= "" then
        out[#out + 1] = node.path
        return
    end
    if type(node.children) == "table" then
        for _, child in ipairs(node.children) do
            collect_playlist(child, out, depth + 1)
        end
        return
    end
    for _, child in ipairs(node) do
        collect_playlist(child, out, depth + 1)
    end
end

local function playlist_entries()
    local entries, seen = {}, {}
    local builders = {
        function() return vlc.playlist.get("normal", false) end,
        function() return vlc.playlist.get("playlist", false) end,
        function() return vlc.playlist.get() end,
    }
    for _, builder in ipairs(builders) do
        local ok, playlist = pcall(builder)
        if ok and type(playlist) == "table" then
            local collected = {}
            collect_playlist(playlist, collected, 0)
            for _, path in ipairs(collected) do
                if not seen[path] then
                    seen[path] = true
                    entries[#entries + 1] = path
                end
            end
        end
        if #entries > 0 then
            break
        end
    end
    if #entries == 0 then
        local uri = current_uri()
        if uri then
            entries[1] = uri
        end
    end
    return entries
end

local function load_playlist()
    local entries = playlist_entries()
    if #entries == 0 then
        set_status("Playlist ist leer")
        return
    end
    local temporary = os.tmpname() .. ".m3u"
    local handle = io.open(temporary, "w")
    if not handle then
        set_status("Kann temporäre Datei nicht schreiben")
        return
    end
    handle:write("#EXTM3U\n")
    for _, path in ipairs(entries) do
        handle:write(path, "\n")
    end
    handle:close()

    set_status(string.format("Lade %d Playlist-Einträge …", #entries))
    if state.dlg then state.dlg:update() end
    local output, ok = run("playlist " .. quote(temporary))
    os.remove(temporary)
    set_output(output)
    set_status(ok and string.format("%d Einträge verarbeitet", #entries)
        or "Fehler beim Playlist-Download (siehe Ausgabe)")
    state.dlg:update()
end

local function show_segments()
    local uri = current_uri()
    if not uri then
        set_status("Keine Datei geladen")
        return
    end
    local output, ok = run("show --json " .. quote(uri))
    if not ok then
        set_output(output)
        set_status("Nicht im Cache – bitte zuerst laden")
        return
    end
    local segments = parse_segments(output)
    local position = get_time_us() / 1000000
    local parts = {}
    for _, segment in ipairs(segments) do
        local marker = (position >= segment.start and position < segment["end"]) and "▶ " or "  "
        parts[#parts + 1] = string.format("%s%s %.0f–%.0f",
            marker, segment.kind, segment.start, segment["end"])
    end
    local text = #parts > 0 and table.concat(parts, "   ") or "Keine Segmente im Cache"
    update_timeline(segments, position)
    osd(text)
    set_output(text)
    set_status("Segmente angezeigt")
end

local function skip_current()
    local uri = current_uri()
    if not uri then
        set_status("Keine Datei geladen")
        return
    end
    local output, ok = run("show --json " .. quote(uri))
    if not ok then
        set_output(output)
        set_status("Nicht im Cache – bitte zuerst laden")
        return
    end
    local position = get_time_us() / 1000000
    local segments = parse_segments(output)
    local best = nil
    for _, segment in ipairs(segments) do
        if position >= segment.start - 1.0 and position < segment["end"] then
            best = segment
        end
    end
    if not best then
        set_status("Kein aktives Segment an dieser Position")
        return
    end
    seek_us(math.floor(best["end"] * 1000000))
    update_timeline(segments, best["end"])
    osd(string.format("%s übersprungen (%.0f → %.0f)", best.kind, position, best["end"]))
    set_status(string.format("%s übersprungen", best.kind))
end

local function cache_stats()
    local output, ok = run("stats")
    set_output(output)
    set_status(ok and "Cache-Status aktualisiert" or "Fehler beim Lesen des Caches")
end

local function cache_clear()
    local output, ok = run("clear")
    set_output(output)
    set_status(ok and "Cache geleert" or "Fehler beim Leeren")
end

local function report_kind()
    if not state.report_type then
        return REPORT_TYPES[1].value
    end
    local selected = state.report_type:get_value()
    return REPORT_TYPES[selected] and REPORT_TYPES[selected].value or REPORT_TYPES[1].value
end

local function update_report_range()
    if not state.report_range then
        return
    end
    local function format(value)
        if not value then
            return "—"
        end
        return string.format("%.1f s", value)
    end
    state.report_range:set_text(string.format("Start: %s   Ende: %s",
        format(state.report_start), format(state.report_end)))
end

local function capture_start()
    state.report_start = get_time_us() / 1000000
    update_report_range()
    set_status(string.format("Start auf %.1f s gesetzt", state.report_start))
end

local function capture_end()
    state.report_end = get_time_us() / 1000000
    update_report_range()
    set_status(string.format("Ende auf %.1f s gesetzt", state.report_end))
end

local function submit_report(dry_run)
    local uri = current_uri()
    if not uri then
        set_status("Keine Datei geladen")
        return
    end
    if not state.report_start or not state.report_end then
        set_status("Bitte Start und Ende setzen")
        return
    end
    if state.report_end <= state.report_start then
        set_status("Ende muss nach dem Start liegen")
        return
    end
    local command = string.format("submit %s --type %s --start %.3f --end %.3f --duration %d",
        quote(uri), report_kind(), state.report_start, state.report_end,
        math.floor(current_duration()))
    if not dry_run then
        command = command .. " --yes"
    end
    local output, ok = run(command)
    set_output(output)
    if dry_run then
        set_status("Prüfung abgeschlossen (nichts gesendet)")
    else
        set_status(ok and "Meldung gesendet" or "Meldung fehlgeschlagen (siehe Ausgabe)")
    end
end

local function save_binary_path()
    if not state.binary_input then return end
    local value = trim(state.binary_input:get_text() or "")
    if value == "" then
        value = "jumpskipctl"
    end
    state.binary = value
    save_binary(value)
    set_status("Pfad gespeichert: " .. value)
end

function descriptor()
    return {
        title = "JumpSkip",
        version = "0.4.1",
        author = "Noreat",
        url = "https://github.com/Noreat/vlc-jumpskip",
        shortdesc = "Intro/Outro-Segmente aus dem Offline-Cache",
        description = [[
            Lädt Intro-, Recap- und Outro-Zeitstempel über jumpskipctl in den
            lokalen Cache und springt auf Knopfdruck aus dem aktuellen Segment.

            Automatisches Überspringen übernimmt jumpskipd (VLC-HTTP-Interface).
        ]],
        capabilities = {},
    }
end

function activate()
    load_binary()
    state.osd_channel = vlc.osd.channel_register()
    state.dlg = vlc.dialog("JumpSkip")

    state.status = state.dlg:add_label("Bereit", 1, 1, 4, 1)
    state.dlg:add_button("Aktuelle Datei laden", load_current, 1, 2, 2, 1)
    state.dlg:add_button("Alle Intros laden", load_playlist, 3, 2, 2, 1)
    state.dlg:add_button("Intro überspringen", skip_current, 1, 3, 2, 1)
    state.dlg:add_button("Segmente anzeigen", show_segments, 3, 3, 2, 1)
    state.dlg:add_button("Cache-Status", cache_stats, 1, 4, 2, 1)
    state.dlg:add_button("Cache leeren", cache_clear, 3, 4, 2, 1)

    state.dlg:add_label("Segment melden:", 1, 5, 1, 1)
    state.report_type = state.dlg:add_dropdown(2, 5, 1, 1)
    for index, entry in ipairs(REPORT_TYPES) do
        state.report_type:add_value(entry.label, index)
    end
    state.dlg:add_button("Start = jetzt", capture_start, 3, 5, 1, 1)
    state.dlg:add_button("Ende = jetzt", capture_end, 4, 5, 1, 1)
    state.report_range = state.dlg:add_label("Start: —   Ende: —", 1, 6, 4, 1)
    state.dlg:add_button("Prüfen (nichts senden)", function() submit_report(true) end, 1, 7, 2, 1)
    state.dlg:add_button("Melden", function() submit_report(false) end, 3, 7, 2, 1)

    state.dlg:add_label("jumpskipctl:", 1, 8, 1, 1)
    state.binary_input = state.dlg:add_text_input(state.binary, 2, 8, 2, 1)
    state.dlg:add_button("Pfad speichern", save_binary_path, 4, 8, 1, 1)
    state.dlg:add_button("Zeitleiste aktualisieren", refresh_timeline, 1, 9, 4, 1)
    state.timeline = state.dlg:add_html("<p>Zeitleiste: keine Daten</p>", 1, 10, 4, 1)
    state.dlg:add_label("Ausgabe:", 1, 11, 1, 1)
    state.output = state.dlg:add_label(" ", 1, 12, 4, 4)
    state.dlg:show()
    update_report_range()

    local uri = current_uri()
    set_status(uri and ("Bereit: " .. uri) or "Keine Datei geladen")
end

function deactivate()
    if state.osd_channel then
        vlc.osd.channel_clear(state.osd_channel)
        state.osd_channel = nil
    end
    if state.dlg then
        state.dlg:delete()
        state.dlg = nil
    end
    state.status, state.output, state.binary_input = nil, nil, nil
    state.report_type, state.report_range = nil, nil
    state.timeline = nil
end

function close()
    deactivate()
end
