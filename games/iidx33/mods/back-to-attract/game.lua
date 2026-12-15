-- Back to the attract (docs/MODS.md, "The 64-bit PC beatmania IIDX's way back to the attract"):
-- 1 + 5 + 9 held on either 10-key ends the credit being played through the game's own ways.
--  * Inside a play mode (music select, its folders and option panels, a song, the result, between
--    stages): the game's TEST switch, answered "pressed" once to a scene's own check, makes the mode
--    end; the top sequence's choice of what follows is then left to its game-over case (the forced
--    card out's request taken back): the card out the game shows after the last stage, with its
--    closing calls (pc.visit, pc.save, the card's update), then the title.
--  * Before a play mode (card entry and PIN, name entry, mode select, the pass screens, the tutorial):
--    the game's own forced card out (pc.logout, the cards given back, its PASELI abort step); after
--    it the title, through the top sequence's case after a card out (instead of the test menu).
-- Attract, title, test mode and the card out itself: nothing. The 10-key is read where the game reads
-- it (its libacio unit's key level after each poll), only for 1, 5 and 9: no other key is kept or
-- logged.
local PREF = 0x180000000
local FORCED   = 0x18aab19ab   -- byte: the game's "forced card out asked" (its TEST switch in a credit)
local TEST_OK  = 0x18aab19ae   -- byte: 0 while the game takes no TEST (a song's start, the card out)
local APP_VT   = 0x180d4ecb8   -- the top sequence's vtable (the game's main flow)
local CHORD    = 0x4208        -- the unit's key level: 1 (0x200), 5 (0x4000), 9 (0x8)
local NAMES = {   -- 3..12 are the play modes ("play mode N" in the log)
  [18] = "card entry", [19] = "name entry", [20] = "mode select", [21] = "pass select", [22] = "pass select",
  [23] = "music select", [24] = "stage result", [29] = "tutorial", [58] = "stage" }

local base
local function at(va)
  if not base then base = hk.module("bm2dx.dll") end
  return base and base + (va - PREF)
end

local app          -- the top sequence; its +0x50 is the scene or mode it runs now
local inner = {}   -- a mode's current scene, by the mode's id
local held = {}    -- 10-key unit -> when 1 + 5 + 9 were first seen down together
local spent = {}   -- 10-key unit -> already acted on; waits for the keys to come up
local want         -- "mode" or "entry": asked, waiting for a scene's TEST check
local doing        -- the same, once the game took it; nil again at the title
local since        -- hk.time() when asked

local function top() return app and hk.read32(app + 0x50) end

-- "mode" inside a play mode, "entry" before one, nil anywhere else
local function where()
  local t = top()
  if t == nil then return nil end
  if t >= 3 and t <= 12 then return "mode", t, inner[t] end
  if (t >= 18 and t <= 22) or t == 29 then return "entry", t end
  return nil, t
end

function fire(unit)
  if want or doing then return end
  local k, t, s = where()
  if not k then
    hk.log("back-to-attract: 1 + 5 + 9 held, no credit being played: nothing done")
    return
  end
  want, since = k, hk.time()
  hk.log(string.format("back-to-attract: 1 + 5 + 9 held on the %s 10-key at the %s: the credit ends", unit == 2 and "2P" or "1P",
    NAMES[s or t] or NAMES[t] or ((t >= 3 and t <= 12) and ("play mode " .. t) or ("scene " .. tostring(s or t)))))
end

-- every sequence's GotoScene: rcx the sequence, edx the scene or mode it goes to
function on_scene(r)
  local vt = hk.read64(r.rcx)
  if vt == at(APP_VT) then
    app, inner = r.rcx, {}
    if r.edx == 2 and doing then
      hk.log(string.format("back-to-attract: back at the title, %.1f s after", hk.time() - since))
      doing = nil
    end
  elseif app then
    local t = top()
    if t then
      inner[t] = r.edx
      if doing == "mode" then hk.log("back-to-attract: the mode went on to scene " .. tostring(r.edx)) end
    end
  end
end

-- after each poll of a 10-key unit: rbx the unit (+8 its number, +0x3c its key level)
function on_keys(r)
  local unit = hk.read32(r.rbx + 8)
  local level = hk.read32(r.rbx + 0x3c)
  if unit == nil or level == nil then return end
  if (level & CHORD) ~= CHORD then held[unit], spent[unit] = nil, nil; return end
  if spent[unit] then return end
  local now = hk.time()
  if not held[unit] then held[unit] = now end
  if now - held[unit] < (tonumber(hk.setting("hold_ms")) or 1000) / 1000 then return end
  spent[unit] = true
  fire(unit)
end

-- each scene's update asks whether TEST was pressed (the call skipped: al = 1, "pressed")
function on_test_check(r)
  if not want then return end
  if where() ~= want then
    hk.log("back-to-attract: the credit ended meanwhile: nothing done")
    want = nil
    return
  end
  if hk.read8(at(TEST_OK)) == 0 then return end   -- the game takes no TEST now: asked again next picture
  if r.rbx == app then return end                  -- a scene's or a mode's check, never the top's
  doing, want = want, nil
  r.rax = 1
  return hk.skip()
end

-- the top sequence chooses what follows the scene or mode that ended (edx)
function on_next(r)
  if doing == "mode" and r.edx >= 3 and r.edx <= 12 and hk.read8(at(FORCED)) ~= 0 then
    hk.write8(at(FORCED), 0)   -- not the forced card out: the mode's end, as after its last stage
    hk.log("back-to-attract: the mode ended: the game's own card out")
  elseif doing == "entry" and r.edx == 54 then
    r.rdx = 17                 -- after the forced card out: the case after a card out (the title), not the test menu
    hk.log("back-to-attract: the forced card out done")
  end
end
