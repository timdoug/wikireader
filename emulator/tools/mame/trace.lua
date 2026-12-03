-- Start an instruction trace, run for a while, report where the CPU is, exit.
local dbg = manager.machine.debugger
dbg:command("trace " .. (os.getenv("TRACE") or "mame.tr") .. ",maincpu,noloop")
dbg.execution_state = "run"
local stop_at = tonumber(os.getenv("TRACE_FOR") or "0.05")
local done = false
emu.register_periodic(function()
	if done then return end
	if manager.machine.time:as_double() >= stop_at then
		done = true
		local st = manager.machine.devices[":maincpu"].state
		print(string.format("PC=%08x SP=%08x PSR=%08x", st["PC"].value, st["SP"].value, st["PSR"].value))
		dbg:command("trace off,maincpu")
		manager.machine:exit()
	end
end)
