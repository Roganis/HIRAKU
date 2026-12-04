-- runs inside the game's process: made-up addresses, no game's
local shown = 0

-- before the instruction at 0x10014000: open the details panel once a screen (al = 1, as if the
-- yellow button was pressed), its state kept here
function on_result(r, at)
  if r.al == 0 and shown == 0 then
    r.al = 1
    shown = 1
  end
end

function on_picture()
  -- a game function (made up): cdecl, one argument, its answer shared with the host script
  local pressed = hk.call(hk.moved(0x10015000), "cdecl", 0x1ef)
  hk.shared.set("pressed", pressed)
end

local menu = false
function on_menu(down)   -- an action's key, pressed and let go
  if down then menu = not menu; hk.log("menu " .. tostring(menu)) end
end
