-- Capture serial channel 0's transmitted bytes from TXD writes, snapshot the
-- screen and exit: when DONE appears on the console if it is set, else at
-- SNAP_AT seconds.
local out = io.open(os.getenv("CONSOLE") or "console.bytes", "wb")
local seen = ""
local sp = manager.machine.devices[":maincpu"].spaces["memory"]
tap = sp:install_write_tap(0x300b00, 0x300b03, "console", function(offset, data, mask)
	if (mask & 0xff) ~= 0 then
		local ch = string.char(data & 0xff)
		out:write(ch); out:flush()
		seen = (seen .. ch):sub(-400)
	end
end)
local finish = os.getenv("DONE")
local target = tonumber(os.getenv("SNAP_AT") or "3")
local name = os.getenv("SNAP_NAME") or "mame.png"
local done = false
emu.register_frame_done(function()
	if done then return end
	if finish then
		if not seen:find(finish, 1, true) then return end
		print(string.format("done at %.2f s", manager.machine.time:as_double()))
	elseif manager.machine.time:as_double() < target then
		return
	end
	done = true
	manager.machine.screens[":screen"]:snapshot(name)
	out:close()
	manager.machine:exit()
end)
