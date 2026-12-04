-- Twitch chat over the game (mod.toml; docs/MODS.md, "Twitch chat"). HIRAKU reads the chat and
-- hands each message to on_message; this script only keeps the newest and draws them, as plain
-- text: a message's words are never anything but letters to draw.

local kept = {}        -- the newest messages: {author, text, colour, time}
local KEEP = 50        -- at most

-- the colour Twitch shows a name in where its author set none: one of its defaults, by the name
local DEFAULTS = { 0xFF0000, 0x0000FF, 0x008000, 0xB22222, 0xFF7F50, 0x9ACD32, 0xFF4500, 0x2E8B57,
                   0xDAA520, 0xD2691E, 0x5F9EA0, 0x1E90FF, 0xFF69B4, 0x8A2BE2, 0x00FF7F }
local function default_colour(name)
  local h = 0
  for i = 1, #name do h = (h * 31 + name:byte(i)) % 65536 end
  return DEFAULTS[h % #DEFAULTS + 1]
end

-- a name's colour made readable on the dark box: lifted towards white until it is light enough
local function readable(c)
  local r, g, b = (c >> 16) & 255, (c >> 8) & 255, c & 255
  for _ = 1, 8 do
    if 0.299 * r + 0.587 * g + 0.114 * b >= 140 then break end
    r, g, b = r + (255 - r) * 0.3, g + (255 - g) * 0.3, b + (255 - b) * 0.3
  end
  return hk.rgb(math.floor(r), math.floor(g), math.floor(b))
end

function on_message(m)
  local colour = m.colour or default_colour(m.author)
  kept[#kept + 1] = { author = m.author, text = m.text, action = m.action, colour = readable(colour), time = m.time,
                      tag = m.service and ("[" .. m.service .. "] ") or "" }
  if #kept > KEEP then table.remove(kept, 1) end
end

-- where to draw: a bar beside the picture wide enough (when the setting allows), else the game's
-- largest declared area, else the corner chosen for games with none (or nowhere)
local function place(w)
  local unit = w.height / 360
  if hk.setting("place") == 0 then
    local best
    for _, a in ipairs(w.areas) do
      if a.bar and (a.name == "left bar" or a.name == "right bar") and a.w >= 110 * unit and (not best or a.w > best.w) then best = a end
    end
    if best then return best.x, best.y, best.w, best.h end
  end
  local best
  for _, a in ipairs(w.areas) do
    if not a.bar and (not best or a.w * a.h > best.w * best.h) then best = a end
  end
  if best then return best.x, best.y, best.w, best.h end
  local corner = hk.setting("elsewhere")
  if corner == 0 then return nil end
  local bw, bh = math.floor(w.width * 0.34), math.floor(w.height * 0.4)
  local x = (corner == 1 or corner == 3) and 0 or w.width - bw
  local y = (corner == 1 or corner == 2) and 0 or w.height - bh
  return x, y, bw, bh
end

local SIZES = { [0] = 10, [1] = 13, [2] = 17 }   -- the text's height on a 360-line window

function draw_window(w)
  if hk.setting("shown") == 0 or #kept == 0 then return end
  local now = hk.time()
  local stay = hk.setting("seconds")
  -- the messages still shown (newest last)
  local live = {}
  for _, m in ipairs(kept) do
    if now - m.time <= stay then live[#live + 1] = m end
  end
  if #live == 0 then return end
  local ax, ay, aw, ah = place(w)
  if not ax then return end
  local unit = w.height / 360
  local th = math.max(8, math.floor(SIZES[hk.setting("size")] * unit + 0.5))
  local pad = math.max(2, th // 4)
  local gap = math.max(1, th // 8)
  local margin = math.max(2, math.floor(4 * unit))
  local width = aw - 2 * margin - 2 * pad
  if width < 4 * th then return end
  local room = math.floor((ah - 2 * margin - 2 * pad + gap) / (th + gap))
  local most = math.min(hk.setting("lines"), room)
  if most < 1 then return end
  -- whole messages, newest last, as many as the lines allow: an older message that doesn't fit
  -- whole is left out (never its tail without its name); the newest alone too long for them all
  -- shows its first lines, the last ending with an ellipsis
  local rows = {}
  for i = #live, 1, -1 do
    local m = live[i]
    local head = m.tag .. m.author .. (m.action and " " or ": ")
    -- (its lines kept while the width and size stay: wrapped once, not every frame)
    if m.wrap_w ~= width or m.wrap_h ~= th or m.wrap_n ~= most then
      m.lines, m.wrap_w, m.wrap_h, m.wrap_n = w:font_wrap(head .. m.text, th, width, most), width, th, most
    end
    local lines = m.lines   -- (`most` lines at most: a longer message's last one ends with an ellipsis)
    if #rows + #lines > most then break end
    for k = #lines, 1, -1 do table.insert(rows, 1, { text = lines[k], m = m, first = k == 1, head = head }) end
    if #rows >= most then break end
  end
  -- the box: as tall as its rows, at the bottom of the place, as wide as it is
  local bh = #rows * (th + gap) - gap + 2 * pad
  local bx, by = ax + margin, ay + ah - margin - bh
  w:rect(bx, by, aw - 2 * margin, bh, 0xB0101418)
  local y = by + pad
  for _, r in ipairs(rows) do
    local x = bx + pad
    if r.first and r.text:sub(1, #r.head) == r.head then
      -- the name in its colour, the rest in white (an action's text in the name's colour, as Twitch shows it)
      local name = r.head:sub(1, #r.head - (r.m.action and 1 or 2))
      if #r.m.tag > 0 then   -- (another program's message: its service's tag, dim, before the name)
        x = x + w:font_text(x, y, r.m.tag, 0x9098A0, th)
        name = name:sub(#r.m.tag + 1)
      end
      x = x + w:font_text(x, y, name, r.m.colour, th)
      local rest = r.text:sub(#r.m.tag + #name + 1)
      w:font_text(x, y, rest, r.m.action and r.m.colour or 0xF0F0F0, th)
    else
      w:font_text(x, y, r.text, r.m.action and r.m.colour or 0xF0F0F0, th)
    end
    y = y + th + gap
  end
end
