--[[
    Mock-VLC test for vlc/lua/extensions/jumpskip.lua.

    Emulates the VLC 3.x Lua API (vlc.input / vlc.var / vlc.object, no
    vlc.player) and checks that the extension resolves the current item,
    flattens the playlist, builds the right jumpskipctl commands and seeks
    through the input variables.
]]

local EXTENSION = (arg[0] or ""):match("^(.*)/tests/[^/]+$") or "."
EXTENSION = EXTENSION .. "/vlc/lua/extensions/jumpskip.lua"

local function fail(message)
    io.stderr:write("FAIL: " .. message .. "\n")
    os.exit(1)
end

local function assert_true(value, message)
    if not value then
        fail(message)
    end
end

local commands = {}
local last_playlist = nil
local seek_calls = {}
local labels = {}
local buttons = {}
local dropdowns = {}

local item = {
    uri = function() return "file:///media/Show.S01E02.mkv" end,
    name = function() return "Show.S01E02.mkv" end,
    duration = function() return 1420 end,
}

local function make_widget(kind)
    local widget = {
        text = "",
        set_text = function(self, text) self.text = text labels[kind] = text end,
        get_text = function(self) return self.text end,
        add_value = function() end,
        get_value = function() return 1 end,
        set_checked = function() end,
        get_checked = function() return false end,
    }
    return widget
end

local dialog = {
    show = function() end,
    update = function() end,
    delete = function() end,
    hide = function() end,
    set_title = function() end,
    del_widget = function() end,
    add_label = function(_, text) return make_widget("label:" .. tostring(text)) end,
    add_html = function(_, text) return make_widget("html:" .. tostring(text)) end,
    add_button = function(_, text, callback)
        buttons[text] = callback
        return make_widget("button:" .. text)
    end,
    add_text_input = function(_, text)
        local widget = make_widget("input")
        widget.text = text
        return widget
    end,
    add_dropdown = function()
        local widget = make_widget("dropdown")
        dropdowns[#dropdowns + 1] = widget
        return widget
    end,
}

vlc = {
    msg = {info = function() end, warn = function() end, err = function() end},
    config = {configdir = function() return "/tmp" end},
    dialog = function() return dialog end,
    osd = {
        channel_register = function() return 7 end,
        channel_clear = function() end,
        message = function() end,
    },
    input = {
        item = function() return item end,
        is_playing = function() return true end,
    },
    object = {input = function() return {name = "input"} end},
    var = {
        get = function(_, name) if name == "time" then return 12000000 end end,
        set = function(_, name, value) seek_calls[#seek_calls + 1] = {name, value} end,
    },
    playlist = {
        get = function(what)
            if what == "normal" then
                return {
                    {path = "file:///media/Show.S01E02.mkv"},
                    {path = "file:///media/Show.S01E03.mkv"},
                    {
                        children = {
                            {path = "file:///media/Show.S01E04.mkv"},
                            {path = "file:///media/Show.S01E02.mkv"},
                        },
                    },
                }
            end
            return {}
        end,
    },
    misc = nil,
}

local response = table.concat({
    '{"schema":"vlc-jumpskip/1","key":"x","media":{},"fetched_at":0,"expires_at":0,',
    '"segments":[{"kind":"intro","start":10.000,"end":40.000,"provider":"introdb"}]}',
})

local real_popen = io.popen
io.popen = function(command)
    commands[#commands + 1] = command
    local body = response
    local m3u = command:match("playlist '([^']+)'")
    if m3u then
        local handle = io.open(m3u, "r")
        if handle then
            body = handle:read("*a")
            handle:close()
        end
        last_playlist = body
    end
    return {
        read = function() return body end,
        close = function() return true end,
    }
end

-- Load the extension (it only defines functions at load time).
local chunk = assert(loadfile(EXTENSION))
chunk()

activate()
assert_true(labels["label:Bereit"], "status label missing")
assert_true(labels["label:Bereit"]:find("Show.S01E02.mkv"), "current item not detected")

buttons["Aktuelle Datei laden"]()
assert_true(#commands >= 1, "fetch was not called")
local fetch_command
local show_command
for _, command in ipairs(commands) do
    if command:find("fetch 'file:///media/Show.S01E02.mkv'", 1, true) then
        fetch_command = command
    end
    if command:find("show --json 'file:///media/Show.S01E02.mkv'", 1, true) then
        show_command = command
    end
end
assert_true(fetch_command, "fetch command missing: " .. tostring(commands[#commands]))
assert_true(show_command, "timeline refresh did not query the cache")

local timeline_html
for key, value in pairs(labels) do
    if type(key) == "string" and key:find("^html:") and value:find("bgcolor", 1, true) then
        timeline_html = value
    end
end
assert_true(timeline_html, "timeline html was not rendered")

buttons["Alle Intros laden"]()
local playlist_command = commands[#commands]
assert_true(playlist_command:find("playlist '", 1, true), "playlist command missing")
local playlist_path = playlist_command:match("playlist '([^']+)'")
assert_true(playlist_path and playlist_path:sub(-4) == ".m3u",
    "playlist temp file needs an .m3u suffix: " .. tostring(playlist_path))
assert_true(last_playlist and last_playlist:find("S01E03.mkv", 1, true),
    "playlist file lacks second entry")
assert_true(last_playlist and last_playlist:find("S01E04.mkv", 1, true),
    "playlist file lacks nested entry")
local _, duplicates = last_playlist:gsub("S01E02.mkv", "")
assert_true(duplicates == 1, "playlist entries are not de-duplicated")

buttons["Intro überspringen"]()
assert_true(#seek_calls >= 1, "seek was not called")
assert_true(seek_calls[1][1] == "time" and seek_calls[1][2] == 40000000,
    "unexpected seek: " .. tostring(seek_calls[1][1]) .. "=" .. tostring(seek_calls[1][2]))

io.popen = real_popen
deactivate()

puts = print
print("vlc extension test passed")
