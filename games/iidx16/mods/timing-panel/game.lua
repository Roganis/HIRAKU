-- The timing panel's counting, inside the game: each press the game judges (its distance from the
-- note, its judgement, its lane), per player, handed to the panel (mod.lua) through the shared
-- store. It reads only: no register or word of the game's is written.

local A = {}            -- the game's places (this run's addresses), from the mod's [[find]]s
local P = {}            -- per player (0, 1): the song's counts
local dirty = true      -- something to hand over at the next picture
local pending = false   -- a chart started: the counts start again once it's known not to be the demo
local song = 0          -- songs counted so far (the panel sees a new one start)

local function fresh()
  local p = {fast = 0, slow = 0, n = 0, sum = 0, last = 0, seq = 0, hist = {}, lf = {}, ls = {},
             pg = 0, gr = 0, missed = 0, late = 0}   -- (PGREATs, GREATs, misses, presses judged past every window)
  for d = -15, 15 do p.hist[d] = 0 end
  for k = 0, 7 do p.lf[k], p.ls[k] = 0, 0 end
  return p
end
P[0], P[1] = fresh(), fresh()

-- the song over: its chart ran and its position has stood still for STILL pictures (a stopped chart:
-- the result screen and after); back to "in a song" when the next song's counts start
local STILL = 45            -- (pictures: three quarters of a second, half that at a high frame rate)
local ran, still, over = false, 0, false

local function reset()
  P[0], P[1] = fresh(), fresh()
  song = song + 1
  ran, still, over = false, 0, false
  dirty = true
end

local function place(name)
  local a = hk.found(name)
  return a and hk.moved(a)
end

function on_load()
  for _, n in ipairs({"notes_left", "windows", "autoplay", "position", "frame_ms"}) do A[n] = place(n) end
end

local function demo()
  return A.autoplay and (hk.read8(A.autoplay) or 0) ~= 0
end

-- a chart starts (the song's or the demo's): the old counts stay until it's known which
function on_chart_start(r, at)
  pending = true
end

local function settle()
  if pending and not demo() then reset() end
  pending = false
end

-- a press judged: dx its distance, si its judgement, [esp+0x28] its lane
function on_judged(r, at)
  if demo() then return end
  local lane = hk.read32(r.esp + 0x28)
  if not lane or lane > 15 or not A.notes_left then return end
  if (hk.read32(A.notes_left + lane * 4) or 0) == 0 then return end   -- the game shows nothing for it
  local j = r.si & 0xff
  if j == 9 then   -- judged past every window: its note gone (a POOR), no timing
    if pending then settle() end
    P[lane >> 3].late = P[lane >> 3].late + 1
    dirty = true
    return
  end
  if j < 4 or j > 10 then return end   -- no note within its windows: not a timing
  local d = r.dx
  if d >= 0x8000 then d = d - 0x10000 end
  if pending then settle() end
  local p, key = P[lane >> 3], lane & 7
  p.n, p.sum, p.seq = p.n + 1, p.sum + d, p.seq + 1
  p.hist[math.max(-15, math.min(15, d))] = p.hist[math.max(-15, math.min(15, d))] + 1
  p.last = j << 8 | (d & 0xff)
  if j == 10 then p.pg = p.pg + 1 elseif j == 6 then p.gr = p.gr + 1 end
  if j ~= 10 then   -- not a PGREAT: early or late
    if d < 0 then p.fast, p.lf[key] = p.fast + 1, p.lf[key] + 1
    elseif d > 0 then p.slow, p.ls[key] = p.slow + 1, p.ls[key] + 1 end
  end
  dirty = true
end

-- a note gone past its windows: a miss when it wasn't judged (eax its lane, the note at esi)
function on_passed(r, at)
  if demo() or r.eax > 15 then return end
  local state = hk.read8(r.esi + 0xa)
  if state == nil or state == 0 or state == 2 then return end   -- judged before (counted there)
  if pending then settle() end
  local p = P[r.eax >> 3]
  p.missed = p.missed + 1
  dirty = true
end

local function windows(player, tt)
  local w = 0
  for k = 0, 5 do
    local v = A.windows and hk.read32(A.windows + (player * 12 + k * 2 + tt) * 4, true) or 0
    w = w | ((v + 128) & 0xff) << (8 * k)
  end
  return w
end

local last_pos, shown_fms = nil, nil
function on_picture()
  -- a chart that runs (its position moves) is the song or the demo by now
  local pos = A.position and hk.read32(A.position)
  if pending and pos and pos > 2 then settle() end
  if pos then
    -- only the chart advancing counts as running (a chart's start sets its position back to 0)
    if last_pos and pos > last_pos and pos > 2 then
      still = 0
      if not pending then ran = true end
    else
      still = still + 1
    end
    last_pos = pos
    local now = ran and still >= STILL   -- (over until the next song's chart advances)
    if now ~= over then over = now; dirty = true end
  end
  local fms = A.frame_ms and hk.readf(A.frame_ms)
  if fms and fms > 4 and fms < 20 then
    local k = math.max(1, math.floor(16.67 / fms + 0.5))   -- a high frame rate's shorter frame: the cabinet's
    fms = math.floor(fms * k * 1000 + 0.5)
    if fms ~= shown_fms then hk.shared.set("frame_us", fms); shown_fms = fms end
  end
  if not dirty then return end
  dirty = false
  hk.shared.set("song", song)
  hk.shared.set("over", over and 1 or 0)
  for player = 0, 1 do
    local p, s = P[player], "p" .. (player + 1) .. "_"
    hk.shared.set(s .. "a", p.fast | p.slow << 16 | p.n << 32)
    hk.shared.set(s .. "last", p.seq << 16 | p.last)
    hk.shared.set(s .. "sum", p.sum)
    for k = 0, 7 do   -- the chart's 31 counts, 4 a word
      local v = 0
      for i = 0, 3 do
        local d = k * 4 + i - 15
        if d <= 15 then v = v | (p.hist[d] & 0xffff) << (16 * i) end
      end
      hk.shared.set(s .. "h" .. k, v)
    end
    for k = 0, 3 do   -- the lanes' early and late counts, 2 lanes a word
      local a, b = 2 * k, 2 * k + 1
      hk.shared.set(s .. "l" .. k, (p.lf[a] & 0xffff) | (p.ls[a] & 0xffff) << 16 | (p.lf[b] & 0xffff) << 32 | (p.ls[b] & 0xffff) << 48)
    end
    hk.shared.set(s .. "x", (p.pg & 0xffff) | (p.gr & 0xffff) << 16 | (p.missed & 0xffff) << 32 | (p.late & 0xffff) << 48)
    hk.shared.set(s .. "wk", windows(player, 0))   -- (the keys': the chart's ground)
  end
end
