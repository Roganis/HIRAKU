-- Song volume (mod.toml; docs/MODS.md, "Song volume"): the table's adjustment for the song being
-- played (and the song under the select's cursor), released everywhere else; the measuring mode.

local table_db        -- song number -> dB, read once (nil: not yet)
local said = {}       -- the log lines said once

local function once(key, text)
  if not said[key] then said[key] = true; hk.log(text) end
end

local function read_table()
  table_db = {}
  local text = hk.file(hk.game .. ".txt")
  if not text then once("none", "no table for " .. hk.game .. " (" .. hk.game .. ".txt): every song as it is") return end
  local n, bad = 0, 0
  for line in text:gmatch("[^\n]+") do
    local l = line:gsub("#.*", ""):match("^%s*(.-)%s*$")
    if l ~= "" then
      local song, db = l:match("^(%d+)%s+([+-]?[%d.]+)$")
      song, db = tonumber(song), tonumber(db)
      if song and db and db == db then table_db[song] = math.max(-24, math.min(6, db)); n = n + 1 else bad = bad + 1 end
    end
  end
  hk.log(string.format("%s.txt: %d songs%s", hk.game, n, bad > 0 and (", " .. bad .. " lines not understood") or ""))
end

-- the measuring mode: each song's peak and mean level, from its start on its screen to its end
local m      -- the song being measured: {song, peak, energy, seconds, clipped}
local function flush()
  if m and m.seconds > 1 then
    local mean = m.energy > 0 and 10 * math.log(m.energy / m.seconds, 10) or -200
    hk.log(string.format("measure: song %d: peak %.1f dBFS, mean %.1f dBFS over %.0f s%s (the game's own mix, before any volume)",
      m.song, m.peak, mean, m.seconds, m.clipped > 0 and string.format(", %d samples held at full scale", m.clipped) or ""))
  end
  m = nil
end

function on_frame()
  if not table_db then read_table() end
  local screen = hk.screen()
  local song
  if screen == "song" then song = hk.word("song")
  elseif screen == "select" and hk.setting("on_select") == 1 then song = hk.word("cursor_song") end
  if not said.someword then
    if hk.word("song") ~= nil or hk.word("cursor_song") ~= nil then said.someword = true
    elseif hk.frame() > 3600 then once("noword", hk.game .. " shows no song number to mods (yet): nothing to do") end
  end
  -- on the song or the select with no number this frame (the game's word holding something else for
  -- a moment): the adjustment as it is; elsewhere 0
  if song then hk.volume(table_db[song] or 0)
  elseif screen == "song" or (screen == "select" and hk.setting("on_select") == 1) then -- (held)
  else hk.volume(0) end
  -- measure: the song screen's song only
  if hk.setting("measure") == 1 then
    local now = screen == "song" and hk.word("song") or nil
    if m and m.song ~= now then flush() end
    local peak, mean, seconds, clipped = hk.level()
    if now and peak then
      m = m or { song = now, peak = -200, energy = 0, seconds = 0, clipped = 0 }
      m.peak = math.max(m.peak, peak)
      m.energy = m.energy + 10 ^ (mean / 10) * seconds
      m.seconds = m.seconds + seconds
      m.clipped = m.clipped + clipped
    end
  end
end
