-- Print the guest time of each console line, and of each touch packet byte.
local sp = manager.machine.devices[":maincpu"].spaces["memory"]
local line = ""
tap = sp:install_write_tap(0x300b00, 0x300b03, "console", function(offset, data, mask)
	if (mask & 0xff) ~= 0 then
		local ch = string.char(data & 0xff)
		if ch == "\n" then print(string.format("%8.3f %s", manager.machine.time:as_double(), line)); line = "" elseif ch ~= "\r" then line = line .. ch end
	end
end)
local fb = manager.machine.ioport.ports[":touch:TOUCH"].fields["Touch"]
local fx = manager.machine.ioport.ports[":touch:TOUCH_X"].fields["Touch X"]
local fy = manager.machine.ioport.ports[":touch:TOUCH_Y"].fields["Touch Y"]
local t0 = tonumber(os.getenv("TAP_AT") or "3")
local state = 0
emu.register_frame_done(function()
	local now = manager.machine.time:as_double()
	if state == 0 and now >= t0 then fx:set_value(40); fy:set_value(36); fb:set_value(1); state = 1; print(string.format("%8.3f [down]", now))
	elseif state == 1 and now >= t0 + 0.05 then fb:set_value(0); state = 2; print(string.format("%8.3f [up]", now))
	elseif now >= t0 + 3 then manager.machine:exit() end
end)
