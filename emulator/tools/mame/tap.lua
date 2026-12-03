-- Tap the touch panel at TAP_X,TAP_Y at TAP_AT seconds (held TAP_HOLD s),
-- capture console bytes, snapshot at SNAP_AT seconds and exit.
local out = io.open(os.getenv("CONSOLE") or "console.bytes", "wb")
local sp = manager.machine.devices[":maincpu"].spaces["memory"]
tap = sp:install_write_tap(0x300b00, 0x300b03, "console", function(offset, data, mask)
	if (mask & 0xff) ~= 0 then out:write(string.char(data & 0xff)); out:flush() end
end)
local ports = manager.machine.ioport.ports
local fx = ports[":touch:TOUCH_X"].fields["Touch X"]
local fy = ports[":touch:TOUCH_Y"].fields["Touch Y"]
local fb = ports[":touch:TOUCH"].fields["Touch"]
local taps = {}
for x, y, t in (os.getenv("TAPS") or "40,36,2.0"):gmatch("(%d+),(%d+),([%d.]+)") do
	taps[#taps + 1] = { x = tonumber(x), y = tonumber(y), t = tonumber(t) }
end
local hold = tonumber(os.getenv("TAP_HOLD") or "0.1")
local snap_at = tonumber(os.getenv("SNAP_AT") or "6")
local name = os.getenv("SNAP_NAME") or "tap.png"
local done = false
emu.register_frame_done(function()
	local now = manager.machine.time:as_double()
	for _, tp in ipairs(taps) do
		if not tp.down and now >= tp.t then
			fx:set_value(tp.x); fy:set_value(tp.y); fb:set_value(1); tp.down = true
		elseif tp.down and not tp.up and now >= tp.t + hold then
			fb:set_value(0); tp.up = true
		end
	end
	if not done and now >= snap_at then
		done = true
		manager.machine.screens[":screen"]:snapshot(name)
		out:close()
		manager.machine:exit()
	end
end)
