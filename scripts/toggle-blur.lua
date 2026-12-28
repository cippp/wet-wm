#!/usr/bin/env lua
-- Toggle the live blur by editing `settings`, the file the compositor watches
-- and reads back. It is the file that makes a change live without a reload, so
-- a script only has to change the line and let the watcher apply it.
--
-- In the config:
--   bind super+b = spawn lua $HOME/.config/wet/scripts/toggle-blur.lua
--
-- Copy this file to `$XDG_CONFIG_HOME/wet/scripts/` or point the binding at its
-- path. The script toggles between `blur = 2 4` and `blur = 0 0`.

local runtime = os.getenv("XDG_RUNTIME_DIR")
if not runtime then
	io.stderr:write("toggle-blur: XDG_RUNTIME_DIR is not set\n")
	os.exit(1)
end
local path = runtime .. "/wet/settings"

local file = io.open(path, "r")
if not file then
	io.stderr:write("toggle-blur: cannot read " .. path .. "\n")
	os.exit(1)
end
local text = file:read("*a")
file:close()

local lines = {}
local found = false
for raw in (text .. "\n"):gmatch("(.-)\n") do
	local line = raw
	if line:match("^blur%s*=") then
		local passes = tonumber(line:match("^blur%s*=%s*(%d+)")) or 0
		if passes == 0 then
			line = "blur = 2 4"
		else
			line = "blur = 0 0"
		end
		found = true
	end
	lines[#lines + 1] = line
end
if not found then
	lines[#lines + 1] = "blur = 2 4"
end

-- The pid in the temp name keeps two scripts off the same file. Lua has no
-- getpid(): `/proc/self/stat` read here belongs to this process and its first
-- field is the pid.
local pid = "0"
local stat = io.open("/proc/self/stat", "r")
if stat then
	local line = stat:read("*l")
	stat:close()
	pid = (line and line:match("^(%d+)")) or pid
end
local temporary = path .. "." .. pid .. ".script-new"
local out = io.open(temporary, "w")
if not out then
	io.stderr:write("toggle-blur: cannot write " .. temporary .. "\n")
	os.exit(1)
end
out:write(table.concat(lines, "\n") .. "\n")
out:close()
os.rename(temporary, path)

-- Apply the file now and not on the next watcher tick, when `wet` is on PATH.
-- A busy control channel is fine: the watcher still applies the file.
os.execute("command -v wet >/dev/null 2>&1 && wet --tick >/dev/null 2>&1 || true")
