-- The timing panel, drawn by hiraku-pc from what the game script counts (game.lua): in the bars
-- beside the picture, or over the movie between the lanes when there is no room beside it (strips
-- in the result screen's middle once the song is over).

local FAST, SLOW = 0x48a8ff, 0xff8040
local GOLD, TEXT, DIM = 0xffd848, 0xe8e8e8, 0x8890a0
local BG = hk.rgb(12, 14, 20, 236)
local ZONE = {[0] = hk.rgb(70, 30, 50), [1] = hk.rgb(30, 60, 36), [2] = hk.rgb(30, 50, 78), [3] = hk.rgb(92, 78, 24)}
local JUDGE = {[4] = "BAD", [5] = "GOOD", [6] = "GREAT", [7] = "GOOD", [8] = "BAD", [10] = "PGREAT"}

local S = {}
for pl = 1, 2 do S[pl] = {hist = {}, lf = {}, ls = {}, win = {}} end   -- (filled in place each frame: no garbage)
local frame_us = 16653

local DEFAULT_WIN = {[0] = -15, -7, -2, 2, 7, 15}   -- (the game's keys' until a chart sets its own)
local NAMES = {}   -- the store's names, made once
for pl = 1, 2 do
  local p = "p" .. pl .. "_"
  NAMES[pl] = {a = p .. "a", last = p .. "last", sum = p .. "sum", wk = p .. "wk", x = p .. "x", h = {}, l = {}}
  for k = 0, 7 do NAMES[pl].h[k] = p .. "h" .. k end
  for k = 0, 3 do NAMES[pl].l[k] = p .. "l" .. k end
end
local function get(name) return hk.shared.get(name) or 0 end
local function signed8(v) return (v & 0xff) - 128 end

local song_seen = nil
local over = false   -- the song over (game.lua: its chart stopped): over the picture, strips
function on_frame()
  frame_us = hk.shared.get("frame_us") or frame_us
  local now_over = hk.shared.get("over") == 1
  if now_over ~= over then   -- (said in the log: when the song ends, for checking)
    hk.log(string.format("timing panel: %s from frame %d", now_over and "song over" or "in a song", hk.frame()))
    over = now_over
  end
  local song = hk.shared.get("song")
  if song and song ~= song_seen then   -- a song's counts start (said in the log: when, for checking)
    if song_seen then hk.log(string.format("timing panel: song %d's counts from frame %d", song, hk.frame())) end
    song_seen = song
  end
  for pl = 1, 2 do
    local s, N = S[pl], NAMES[pl]
    local a = get(N.a)
    s.fast, s.slow, s.n = a & 0xffff, a >> 16 & 0xffff, a >> 32 & 0xffff
    local last = get(N.last)
    s.seq, s.judge, s.last = last >> 16, last >> 8 & 0xff, ((last & 0xff) ~ 0x80) - 0x80
    s.sum = get(N.sum)
    local x = get(N.x)
    s.pg, s.gr, s.missed, s.late = x & 0xffff, x >> 16 & 0xffff, x >> 32 & 0xffff, x >> 48 & 0xffff
    for k = 0, 7 do
      local v = get(N.h[k])
      for i = 0, 3 do
        local d = k * 4 + i - 15
        if d <= 15 then s.hist[d] = v >> (16 * i) & 0xffff end
      end
    end
    for k = 0, 3 do
      local v = get(N.l[k])
      s.lf[2 * k], s.ls[2 * k], s.lf[2 * k + 1], s.ls[2 * k + 1] = v & 0xffff, v >> 16 & 0xffff, v >> 32 & 0xffff, v >> 48 & 0xffff
    end
    local wk = get(N.wk)
    for k = 0, 5 do s.win[k] = wk ~= 0 and signed8(wk >> (8 * k)) or DEFAULT_WIN[k] end
  end
end

local function ms(frames) return frames * frame_us / 1000 end
local function signed_ms(v) return string.format("%+.1f ms", v) end

-- a distance's judgement by the game's windows (its rule: up to each window, from the earliest)
local function zone(d, w)
  if d <= w[0] or d > w[5] then return nil end
  if d <= w[1] or d > w[4] then return 0 end
  if d <= w[2] or d > w[3] then return 1 end
  if d == 0 or (d == 1 and w[3] > 1) then return 3 end
  return 2
end

-- one player's panel at x, y, `width` wide; its height back
local function panel(w, x, y, width, pl, k)
  local s = S[pl]
  local line = 10 * k
  local m = 4 * k
  local cx, cy = x + m, y + m
  local inner = width - 2 * m
  w:text(cx, cy, pl .. "P TIMING", DIM, k)
  cy = cy + line + 2 * k
  local fw = w:text(cx, cy, "FAST " .. s.fast, FAST, k)
  local sx = math.max(cx + fw + 8 * k, cx + inner // 2)
  w:text(sx, cy, "SLOW " .. s.slow, SLOW, k)
  cy = cy + line + 2 * k
  if s.seq > 0 then
    local d, j = s.last, s.judge
    local col = j == 10 and GOLD or d < 0 and FAST or d > 0 and SLOW or TEXT
    local side = j == 10 and "" or d < 0 and "FAST " or d > 0 and "SLOW " or ""
    w:text(cx, cy, "LAST " .. (JUDGE[j] or "?"), col, k)
    cy = cy + line
    w:text(cx, cy, side .. math.abs(d) .. "f " .. signed_ms(ms(d)), col, k)
  else
    w:text(cx, cy, "LAST -", DIM, k)
    cy = cy + line
  end
  cy = cy + line
  if s.n > 0 then
    w:text(cx, cy, "MEAN " .. signed_ms(ms(s.sum / s.n)), TEXT, k)
  else
    w:text(cx, cy, "MEAN -", DIM, k)
  end
  -- the EX score (PGREAT 2, GREAT 1) against AAA's pace: 8/9 of the most the notes gone by so far
  -- (judged or missed) could have given; at the song's end, of every note it reached
  local passed = s.n + s.late + s.missed
  if passed > 0 then
    local ex, pace = 2 * s.pg + s.gr, (16 * passed + 8) // 9
    w:text(cx, cy + line, string.format("AAA %+d", ex - pace), ex >= pace and GOLD or TEXT, k)
  else
    w:text(cx, cy + line, "AAA -", DIM, k)
  end
  w:text(cx, cy + 2 * line, s.n .. " judged", DIM, k)
  cy = cy + 3 * line + 2 * k
  if hk.setting("chart") == 1 then
    -- 31 columns, -15 .. +15 frames: the game's windows as the columns' ground, the presses on it
    local bw = math.max(1, inner // 31)
    local hx = cx + (inner - 31 * bw) // 2
    local hh = 48 * k
    local most = 1
    for d = -15, 15 do most = math.max(most, s.hist[d] or 0) end
    for d = -15, 15 do
      local z = zone(d, s.win)
      local bx = hx + (d + 15) * bw
      if z then w:rect(bx, cy, bw, hh, ZONE[z]) end
      local c = s.hist[d] or 0
      if c > 0 then
        local h = math.max(1, (c * hh) // most)
        local col = z == 3 and GOLD or d < 0 and FAST or d > 0 and SLOW or GOLD
        w:rect(bx, cy + hh - h, math.max(1, bw - (bw > 2 and 1 or 0)), h, col)
      end
    end
    -- the mean, a line across
    if s.n > 0 then
      local mx = hx + math.floor((s.sum / s.n + 15) * bw + bw / 2)
      w:line(mx, cy - k, mx, cy + hh + k, TEXT, math.max(1, k // 2))
    end
    cy = cy + hh + 2 * k
    w:text(hx, cy, "-15", DIM, k)
    w:text(hx + 15 * bw + bw // 2 - 4 * k, cy, "0", DIM, k)
    w:text(hx + 31 * bw - w:text_width("+15", k), cy, "+15", DIM, k)
    cy = cy + line + 2 * k
  end
  -- each lane's early and late counts, where they fit (keys 1-7, the turntable)
  local cell = inner // 8
  if cell >= 2 * 8 * k + 2 then   -- (two digits a lane; more shows as "++")
    for lane = 0, 7 do
      local lx = cx + lane * cell
      w:text(lx, cy, lane == 7 and "S" or tostring(lane + 1), DIM, k)
      local f, l = s.lf[lane], s.ls[lane]
      if cell < 3 * 8 * k then f, l = f > 99 and "++" or f, l > 99 and "++" or l end
      w:text(lx, cy + line, tostring(f), FAST, k)
      w:text(lx, cy + 2 * line, tostring(l), SLOW, k)
    end
    cy = cy + 3 * line
  end
  return cy + m - y
end

-- one player's strip once the song is over, at x, y, `width` wide: FAST, SLOW, the mean, the pace
-- and the judged count, no chart (the result screen's middle has room for this much); its height
local function strip(w, x, y, width, pl, k)
  local s = S[pl]
  local line, m = 10 * k, 3 * k
  local cx, cy = x + m, y + m
  local tx = cx + w:text(cx, cy, pl .. "P ", DIM, k)
  tx = tx + w:text(tx, cy, "FAST " .. s.fast .. "  ", FAST, k)
  w:text(tx, cy, "SLOW " .. s.slow, SLOW, k)
  cy = cy + line
  local passed = s.n + s.late + s.missed
  local mean = s.n > 0 and "MEAN " .. signed_ms(ms(s.sum / s.n)) or "MEAN -"
  local ex, pace = 2 * s.pg + s.gr, (16 * passed + 8) // 9
  local aaa = passed > 0 and string.format("AAA %+d", ex - pace) or "AAA -"
  if w:text_width(mean .. "  " .. aaa, k) <= width - 2 * m then
    tx = cx + w:text(cx, cy, mean .. "  ", TEXT, k)
    w:text(tx, cy, aaa, passed > 0 and ex >= pace and GOLD or TEXT, k)
  else
    w:text(cx, cy, mean, TEXT, k)
    cy = cy + line
    w:text(cx, cy, aaa, passed > 0 and ex >= pace and GOLD or TEXT, k)
  end
  cy = cy + line
  w:text(cx, cy, s.n .. " judged", DIM, k)
  return cy + line - k + m - y
end

local function players()
  local list = {}
  for pl = 1, 2 do if S[pl].n and S[pl].n > 0 then list[#list + 1] = pl end end
  if #list == 0 then list[1] = 1 end
  return list
end

local heights, sheights = {}, {}
function draw_window(w)
  if hk.setting("panel") ~= 1 or not S[1].n then return end
  local bar = hk.setting("bar")   -- 0 each player's side, 1 left, 2 right
  local list = players()
  local left, right = w.picture_x, w.width - w.picture_x - w.picture_w
  local room = math.min(left, right)
  if room >= 120 then
    -- in the bars: each player's own side, or all in one bar
    local k = math.max(1, math.min(w.unit, room // (8 * 18)))
    local y = { [0] = w.picture_y + 8 * k, [1] = w.picture_y + 8 * k }
    for _, pl in ipairs(list) do
      local side = bar == 0 and (pl == 1 and 0 or 1) or bar == 1 and 0 or 1
      local x = side == 0 and 0 or w.width - right
      local width = side == 0 and left or right
      w:rect(x, y[side], width, heights[pl] or 0, BG)
      heights[pl] = panel(w, x, y[side], width, pl, k)
      y[side] = y[side] + heights[pl] + 8 * k
    end
  else
    -- no room beside the picture (a 16:9 window: the game's picture fills it): over the middle of
    -- the picture, the movie between the two lane fields (27 % .. 73 % of its width), player 1's
    -- on the left of it and player 2's on the right, side by side; never over a lane field, nor
    -- the gauges and score boxes under them (the panels stay in the top two thirds)
    if over then
      -- the song over (its result screen and after): small strips in the result screen's empty
      -- middle, between the two players' number boxes (37 % .. 59 % of the picture's width: the
      -- score box of one player's result starts at 60 %), under the graphs and above the song's
      -- name (45 % .. 80 % of its height); player 1's above player 2's
      local x, width = w.picture_x + w.picture_w * 37 // 100, w.picture_w * 22 // 100
      local k = math.max(1, width // (8 * 23))
      local y = w.picture_y + w.picture_h * 47 // 100
      for _, pl in ipairs(list) do
        w:rect(x, y, width, sheights[pl] or 0, BG)
        sheights[pl] = strip(w, x, y, width, pl, k)
        y = y + sheights[pl] + 3 * k
      end
      return
    end
    local x0, mid = w.picture_x + w.picture_w * 27 // 100, w.picture_w * 46 // 100
    local gap = math.max(2, w.picture_w // 200)
    local width = (mid - gap) // 2
    local k = math.max(1, math.min(w.unit, width // (8 * 20)))
    local y = w.picture_y + w.picture_h * 6 // 100
    for _, pl in ipairs(list) do
      local x = pl == 1 and x0 or x0 + width + gap
      w:rect(x, y, width, heights[pl] or 0, BG)
      heights[pl] = panel(w, x, y, width, pl, k)
    end
  end
end
