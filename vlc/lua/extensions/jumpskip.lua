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
    local command = quote(state.binary) .. " " .. args .. " 2>&1"
    vlc.msg.info("jumpskip: running " .. command)
    local handle = io.popen(command)
    if not handle then
        return "", false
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

local function current_uri()
    local item = vlc.player.item()
    if not item then
        return nil
    end
    return item:uri() or item:name()
end

local function current_duration()
    local item = vlc.player.item()
    if not item then
        return 0
    end
    local duration = item:duration()
    if not duration or duration < 0 then
        return 0
    end
    return duration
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
end

local function playlist_entries()
    local entries = {}
    local ok, playlist = pcall(vlc.playlist.get, "normal", false)
    if not ok or type(playlist) ~= "table" then
        return entries
    end
    for _, item in ipairs(playlist) do
        local path = item.path
        if path and path ~= "" then
            entries[#entries + 1] = path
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
    local temporary = os.tmpname()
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
    local position = (vlc.player.get_time() or 0) / 1000000
    local parts = {}
    for _, segment in ipairs(segments) do
        local marker = (position >= segment.start and position < segment["end"]) and "▶ " or "  "
        parts[#parts + 1] = string.format("%s%s %.0f–%.0f",
            marker, segment.kind, segment.start, segment["end"])
    end
    local text = #parts > 0 and table.concat(parts, "   ") or "Keine Segmente im Cache"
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
    local position = (vlc.player.get_time() or 0) / 1000000
    local best = nil
    for _, segment in ipairs(parse_segments(output)) do
        if position >= segment.start - 1.0 and position < segment["end"] then
            best = segment
        end
    end
    if not best then
        set_status("Kein aktives Segment an dieser Position")
        return
    end
    vlc.player.seek_by_time_absolute(math.floor(best["end"] * 1000000))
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
    state.report_start = (vlc.player.get_time() or 0) / 1000000
    update_report_range()
    set_status(string.format("Start auf %.1f s gesetzt", state.report_start))
end

local function capture_end()
    state.report_end = (vlc.player.get_time() or 0) / 1000000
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
        version = "0.2.0",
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
    state.dlg:add_label("Ausgabe:", 1, 9, 1, 1)
    state.output = state.dlg:add_label(" ", 1, 10, 4, 4)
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
end

function close()
    deactivate()
end
