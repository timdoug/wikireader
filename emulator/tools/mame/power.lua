local ports = manager.machine.ioport.ports
local fx, fy, fb = ports[":touch:TOUCH_X"].fields["Touch X"], ports[":touch:TOUCH_Y"].fields["Touch Y"], ports[":touch:TOUCH"].fields["Touch"]
local key = ports[":KEYS"].fields["Random"]
local pwr = ports[":POWER"].fields["Power"]
local sp = manager.machine.devices[":maincpu"].spaces["memory"]
local boots = 0
tap = sp:install_write_tap(0x300b00, 0x300b03, "c", function(o, d, m)
	if (m & 0xff) ~= 0 and (d & 0xff) == 0x47 then end
end)
local steps = {
	{ 2.0, function() fx:set_value(40); fy:set_value(36); fb:set_value(1) end },
	{ 2.01, function() fb:set_value(0) end },
	{ 4.0, function() key:set_value(1) end },
	{ 4.1, function() key:set_value(0) end },
	{ 6.0, function() manager.machine.screens[":screen"]:snapshot("p_off.png") end },
	{ 6.5, function() pwr:set_value(1) end },
	{ 6.7, function() pwr:set_value(0) end },
	{ 11.0, function() manager.machine.screens[":screen"]:snapshot("p_on.png"); manager.machine:exit() end } }
local i = 1
emu.register_frame_done(function()
	while steps[i] and manager.machine.time:as_double() >= steps[i][1] do steps[i][2](); i = i + 1 end
end)
