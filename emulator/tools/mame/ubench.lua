-- At the NSH prompt type COMMAND, capture the console, exit when DONE appears.
local out = io.open(os.getenv("CONSOLE") or "console.bytes", "wb")
local seen = ""
local sp = manager.machine.devices[":maincpu"].spaces["memory"]
local typed = false
local finished = false
tap = sp:install_write_tap(0x300b00, 0x300b03, "console", function(offset, data, mask)
	if (mask & 0xff) ~= 0 then
		local ch = string.char(data & 0xff)
		out:write(ch); out:flush()
		seen = (seen .. ch):sub(-400)
	end
end)
local command = os.getenv("COMMAND") or "ubench"
local done = os.getenv("DONE") or "can come out"
local last_report = 0
emu.register_periodic(function()
	local now = manager.machine.time:as_double()
	if not typed and seen:find("nsh> ") then
		typed = true
		manager.machine.natkeyboard:post(command .. "\r")
		seen = ""
		print(string.format("typed at %.2f s", now))
	end
	if typed and not finished and seen:find(done, 1, true) then
		finished = true
		print(string.format("done at %.2f s", now))
		out:close()
		manager.machine:exit()
	end
	if now - last_report >= 30 then last_report = now; print(string.format("t=%.0f", now)) end
end)
