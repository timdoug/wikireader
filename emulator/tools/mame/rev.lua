-- Select board revision REV, reset, capture the console, snapshot at SNAP_AT.
local rev = tonumber(os.getenv("REV") or "7")
local field = manager.machine.ioport.ports[":CONFIG"].fields["Board revision"]
local out = io.open(os.getenv("CONSOLE") or "console.bytes", "wb")
local sp = manager.machine.devices[":maincpu"].spaces["memory"]
tap = sp:install_write_tap(0x300b00, 0x300b03, "console", function(offset, data, mask)
	if (mask & 0xff) ~= 0 then out:write(string.char(data & 0xff)); out:flush() end
end)
local reset_done = false
local snap_at = tonumber(os.getenv("SNAP_AT") or "4")
local done = false
emu.register_frame_done(function()
	if not reset_done then
		reset_done = true
		-- the script runs again after the reset; only reset once
		if (manager.machine.ioport.ports[":CONFIG"]:read() & 0x0f) ~= rev then
			field:set_value(rev)
			manager.machine:soft_reset()
			return
		end
	end
	if not done and manager.machine.time:as_double() >= snap_at then
		done = true
		manager.machine.screens[":screen"]:snapshot(os.getenv("SNAP_NAME") or "rev.png")
		out:close()
		manager.machine:exit()
	end
end)
