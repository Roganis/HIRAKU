-- runs in hiraku-pc, beside the game: shows what the game script shares
function draw_window(w)
  local p = hk.shared.get("pressed")
  if p then w:text(8 * w.unit, 8 * w.unit, "PRESSED " .. p, 0xffffff, 2 * w.unit) end
end
