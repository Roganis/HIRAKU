-- Song list: start where the player's last credit stopped (mod.toml says what and why).
-- Addresses below are bm2dx.dll's at its preferred base (0x180000000), program of 2026081900.
-- Every read is checked: whatever is in doubt leaves the game's own value (the call runs as it is).
-- Nothing here writes a player's ID or a card number to the log.

local PREF = 0x180000000
local LAST    = 0x18acd79d0   -- the game's last song chosen in this credit (a record, 0 = none)
local STAGES  = 0x18acd79d8   -- stages started in this credit (0 at the first music select)
local DP      = 0x18acd79a4   -- non-zero: DP
local CHART   = 0x18acd79a8   -- dword per side: the difficulty the music select opens a given song on
local ENTERED = 0x18acd79b0   -- dword per side: in the credit
local CARD    = 0x18acd79bc   -- dword per side (8 bytes apart): a card's player loaded (0 for a guest)
local PLAYER  = 0x1810b90f0   -- the players' data, one block a side
local STRIDE  = 0x3b103a0
local ID_TEXT = 0x2048398     -- the player's IIDX ID as text (16 bytes; pc.get's pcdata id)
local NAVI    = 0x20483f0     -- pcdata naviflg: 1 or 2 = the game's beginner navigation, its own opening
local LOOKUP  = 0x180951e80   -- the game's music id -> record (0 when there's no such song)
local CHOSEN  = 0x180607030   -- the music select's chart under the cursor for a side (list, side)
local SONGS   = 0x180885430   -- the game's song data (for its checks below)
local LOCKED  = 0x180893fa0   -- the game's own "this chart can't be chosen" (songs, music id, difficulty,
                              -- DP, 0, 1, 1): not there, or not open to the player (0 = it can be played)
local MUSIC_ID = 0x67c        -- a record's music id
local NAMES = { [0] = "B", "N", "H", "A", "L" }   -- the music select's difficulties 0..4

local base = nil
local function at(va)
  if not base then
    local b = hk.module("bm2dx.dll")
    if not b then return nil end
    base = b
  end
  return base + (va - PREF)
end

local function on(name, default)
  local v = tonumber(hk.setting(name))
  if v == nil then return default end
  return v ~= 0
end
local function per_player() return on("per_player", true) end
local function with_difficulty() return on("difficulty", true) end

local function side_name(s) return s == 0 and "1P" or "2P" end
local function valid_chart(c) return type(c) == "number" and c >= 0 and c <= 4 and c == math.floor(c) end

-- the sides playing this credit: {0}, {1} or {0, 1}; DP is one player (on 1P's side as the game counts it)
local function playing()
  local e0, e1, dp = hk.read32(at(ENTERED)), hk.read32(at(ENTERED) + 4), hk.read32(at(DP))
  if e0 == nil or e1 == nil or dp == nil then return nil end
  if e0 ~= 0 and e1 ~= 0 then
    if dp ~= 0 then return {0}, true end
    return {0, 1}, false
  end
  if e0 ~= 0 then return {0}, dp ~= 0 end
  if e1 ~= 0 then return {1}, dp ~= 0 end
  return nil
end

-- the store's key for a side: the player's IIDX ID (a card's player only), or "cabinet"
local function key_of(s, dp)
  local suffix = dp and "/dp" or ""
  if not per_player() then return "cabinet" .. suffix end
  local card = hk.read32(at(CARD) + 8 * s)
  if card == nil or card == 0 then return nil end           -- a guest: never kept, never given
  local id = hk.read_string(at(PLAYER) + s * STRIDE + ID_TEXT, 16)
  if id == nil or not id:match("^[%w%-]+$") then return nil end
  return "p:" .. id .. suffix
end

-- an entry is "musicid seq difficulty" (0.3) or "musicid seq" (0.2: no difficulty kept)
local function entry(key)
  local v = hk.store_get(key)
  if type(v) ~= "string" then return nil end
  local id, seq, chart = v:match("^(%d+) (%d+) (%d)$")
  if not id then id, seq = v:match("^(%d+) (%d+)$") end
  if not id then return nil end
  chart = tonumber(chart)
  if not valid_chart(chart) then chart = nil end
  return tonumber(id), tonumber(seq), chart
end

-- the song chosen: keep it, and the difficulty it is played on, for each card's player on this
-- credit (or for the cabinet). r12 holds the music select's list here (the game's own next calls use it).
function on_decide(r, where)
  if not at(LAST) then return end
  local rec = r.rcx
  if rec == nil or rec == 0 then return end
  local id = hk.read32(rec + MUSIC_ID)
  if id == nil or id <= 0 then return end
  local sides, dp = playing()
  if not sides then return end
  local seq = hk.store_get("seq")
  seq = (type(seq) == "number" and seq or 0) + 1
  local kept = {}
  for _, s in ipairs(sides) do
    local key = key_of(s, dp)
    if key then
      local chart = nil
      if r.r12 ~= nil and r.r12 ~= 0 then chart = hk.call(at(CHOSEN), r.r12, s) end
      if not valid_chart(chart) then chart = nil end
      local value = chart and string.format("%d %d %d", id, seq, chart) or string.format("%d %d", id, seq)
      if hk.store_set(key, value) then
        kept[#kept + 1] = (per_player() and side_name(s) or "the cabinet") .. (chart and (" (" .. NAMES[chart] .. ")") or "")
      end
    end
  end
  if #kept > 0 then
    hk.store_set("seq", seq)
    hk.log("keep-song-position: kept for " .. table.concat(kept, " and "))
  end
end

-- the music select opens: at a credit's first stage, the player's own last song (and its difficulty:
-- the select reads 0x18acd79a8[side] right after this call when it is given a song)
function on_open(r, where)
  if not at(LAST) then return end
  local own = hk.read64(at(LAST))
  local stages = hk.read32(at(STAGES))
  if own == nil or stages == nil then return end
  if stages ~= 0 or own ~= 0 then return end     -- later stages, or a song the game has: the game's
  local sides, dp = playing()
  if not sides then return end
  local best_id, best_seq, best_side = nil, -1, nil
  local charts = {}
  for _, s in ipairs(sides) do
    local key = key_of(s, dp)
    if key then
      local id, seq, chart = entry(key)
      if id then
        charts[s] = chart
        if seq > best_seq then best_id, best_seq, best_side = id, seq, s end
      end
    end
  end
  if not best_id then return end                  -- nothing kept: the usual opening
  if per_player() then
    local navi = hk.read32(at(PLAYER) + best_side * STRIDE + NAVI)
    if navi == nil or navi == 1 or navi == 2 then return end   -- the game's beginner opening wins anyway
  end
  local rec = hk.call(at(LOOKUP), best_id)
  if rec == nil or rec == 0 then return end       -- no such song in this program: the usual opening
  local check = hk.read32(rec + MUSIC_ID)
  if check ~= best_id then return end
  local said = {}
  if with_difficulty() then
    for _, s in ipairs(sides) do
      local c = charts[s]
      -- only a difficulty the player can play on this song in this style: the music select looks for
      -- the song at that difficulty, and a chart it can't show would leave it on the folder instead
      local songs = valid_chart(c) and hk.call(at(SONGS)) or nil
      local locked = songs and songs ~= 0 and hk.call(at(LOCKED), songs, best_id, c, dp and 1 or 0, 0, 1, 1) or nil
      if locked ~= nil and (locked & 0xff) == 0 and hk.write32(at(CHART) + 4 * s, c) then
        said[#said + 1] = (#sides > 1 and (side_name(s) .. " ") or "") .. NAMES[c]
      end
    end
  end
  r.rax = rec
  hk.log("keep-song-position: restored for " .. (per_player() and side_name(best_side) or "the cabinet")
    .. (#said > 0 and (" (" .. table.concat(said, ", ") .. ")") or ""))
  return hk.skip()
end
