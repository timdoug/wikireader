-- Save at SAVE_AT, snapshot at SNAP_AT, reload, snapshot again at SNAP_AT; log console per pass.
local sp = manager.machine.devices[":maincpu"].spaces["memory"]
local pass = 1
local logs = { "", "" }
tap = sp:install_write_tap(0x300b00, 0x300b03, "console", function(offset, data, mask)
	if (mask & 0xff) ~= 0 then logs[pass] = logs[pass] .. string.char(data & 0xff) end
end)
local save_at = tonumber(os.getenv("SAVE_AT") or "0.15")
local snap_at = tonumber(os.getenv("SNAP_AT") or "2.5")
local saved, loading = false, false
emu.register_frame_done(function()
	local now = manager.machine.time:as_double()
	if not saved and now >= save_at then
		saved = true
		manager.machine:save("rt")
		print(string.format("saved at %.3f", now))
	elseif saved and pass == 1 and now >= snap_at then
		manager.machine.screens[":screen"]:snapshot("rt1.png")
		pass = 2
		manager.machine:load("rt")
		print("loaded")
	elseif pass == 2 and now >= snap_at and now < snap_at + 1 then
		manager.machine.screens[":screen"]:snapshot("rt2.png")
		local f = io.open("rt1.log", "wb"); f:write(logs[1]); f:close()
		f = io.open("rt2.log", "wb"); f:write(logs[2]); f:close()
		manager.machine:exit()
	end
end)
