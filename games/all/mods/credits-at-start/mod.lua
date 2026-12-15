-- Credits at start (mod.toml; docs/MODS.md, "Credits at start"): "Coin 1" pressed credits x
-- coins-a-credit times, once a run, from `wait` seconds after the game first reads its controls (a
-- coin before that is taken for the count the game starts from, and lost), one every GAP frames.

local GAP = 20          -- frames between two coins (a press is 8 frames down, then up)
local state = "wait"    -- "wait" (for the game to read its controls), "give", "done"
local seen_at           -- hk.time() when the game was first seen reading its controls
local want, given, last = 0, 0, nil

local function finish(text)
  state = "done"
  hk.log(text)
end

function on_frame()
  if state == "done" then return end
  if state == "wait" then
    local reads = hk.controls_read()
    if reads == nil then
      return finish("this game doesn't say when it reads its controls: no coins put in")
    end
    want = hk.setting("credits") * hk.setting("coins_per_credit")
    if want <= 0 then return finish("0 credits asked: no coins put in") end
    if reads == 0 then return end
    if not seen_at then
      seen_at = hk.time()
      hk.log(string.format("the game reads its controls (frame %d): %d coins from %d s on", hk.frame(), want, hk.setting("wait")))
    end
    if hk.time() - seen_at < hk.setting("wait") then return end
    state = "give"
  end
  local f = hk.frame()
  if last and f - last < GAP then return end
  if not hk.press("Coin 1", 8) then return finish("the coin couldn't be pressed: stopped after " .. given) end
  given, last = given + 1, f
  if given >= want then finish(string.format("%d coins put in (frame %d)", given, f)) end
end
