-- Drive a Linux boot as linux/boot-test.sh does: type the hush check at the
-- serial shell, then, once it has answered and the soft keyboard is up, type
-- a command on the keyboard, switch to the 123 page and send '=', and press
-- Search.  The two must not overlap: their echoes interleave.  Captures console
-- bytes (CONSOLE), writes the final LCD as a PGM (SCREEN) and exits;
-- UNTIL is the guest time limit in seconds.
local out = io.open(os.getenv("CONSOLE") or "linux.bytes", "wb")
local seen = ""
local sp = manager.machine.devices[":maincpu"].spaces["memory"]
tap = sp:install_write_tap(0x300b00, 0x300b03, "console", function(o, d, m)
	if (m & 0xff) ~= 0 then local c = string.char(d & 0xff); out:write(c); out:flush(); seen = (seen .. c):sub(-600) end
end)

local ports = manager.machine.ioport.ports
local fx, fy, fb = ports[":touch:TOUCH_X"].fields["Touch X"], ports[":touch:TOUCH_Y"].fields["Touch Y"], ports[":touch:TOUCH"].fields["Touch"]
local search = ports[":KEYS"].fields["Search"]

-- the Linux soft keyboard (emulator/src/touch.c): '<' backspace, '#' Enter
local rows = { "QWERTYUIOP", "ASDFGHJKL<", "^ZXCVBNM-?" }
local row_y = { 131, 153, 175, 197 }
local function key_pos(ch)
	ch = ch:upper()
	if ch == " " then return 12 + 24 * 4, row_y[4] end
	if ch == "#" then return 12 + 24 * 9, row_y[4] end
	for r = 1, 3 do local c = rows[r]:find(ch, 1, true); if c then return 12 + 24 * (c - 1), row_y[r] end end
end

local events = {}
local function at(t, f) events[#events + 1] = { t = t, f = f } end
local function tap_at(t, x, y)
	at(t, function() fx:set_value(x); fy:set_value(y); fb:set_value(1) end)
	at(t + 0.033, function() fb:set_value(0) end)
end

local function write_screen(path)
	local px, w, h = manager.machine.screens[":screen"]:pixels()
	local g = {}
	for i = 0, w * h - 1 do
		local v = string.unpack("<I4", px, i * 4 + 1)
		g[#g + 1] = string.char(((v >> 16) & 0xff) + ((v >> 8) & 0xff) + (v & 0xff) < 384 and 0 or 255)
	end
	local f = io.open(path, "wb"); f:write(string.format("P5\n%d %d\n255\n", w, h), table.concat(g)); f:close()
end

local function finish(why)
	print(string.format("%s at %.2f s", why, manager.machine.time:as_double()))
	out:close()
	manager.machine:exit()
end

local typed, answered, keyboard, keyed = false, false, false, false
local limit = tonumber(os.getenv("UNTIL") or "90")
emu.register_periodic(function()
	local now = manager.machine.time:as_double()
	if not typed and seen:find("C33 BusyBox shell ready on ttyEP0", 1, true) then
		typed = true
		manager.machine.natkeyboard:post('[ "$HOME" = /root ] && ll /root >/dev/null && [ "$PAGER" = less ] && echo C33 INTERACTIVE HUSH PASS\r')
	end
	answered = answered or seen:find("\nC33 INTERACTIVE HUSH PASS", 1, true) ~= nil
	keyboard = keyboard or seen:find("C33 input: soft keyboard registered as a uinput device", 1, true) ~= nil
	if not keyed and answered and keyboard then
		keyed = true
		local t = now + 1
		for ch in ("ecj<ho touch-keyboard pass#"):gmatch(".") do
			tap_at(t, key_pos(ch))
			t = t + 0.25
		end
		-- 123 page, '=', Enter
		for _, p in ipairs({ { 36, 197 }, { 108, 175 }, { 228, 197 } }) do
			t = t + 0.5
			tap_at(t, p[1], p[2])
		end
		at(t + 1, function() search:set_value(1) end)
		at(t + 1.2, function() search:set_value(0) end)
		at(t + 6, function()
			write_screen(os.getenv("SCREEN") or "linux.pgm")
			finish("done")
		end)
	end
	for _, e in ipairs(events) do if not e.done and now >= e.t then e.done = true; e.f() end end
	if now >= limit then finish("time limit") end
end)
