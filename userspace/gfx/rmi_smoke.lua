-- rmi_smoke.lua — the typed rmi modules of LuOS Lua (run /rmi_smoke.lua)
--
-- Every kernel space has a module under `rmi` with the functions and the
-- variables of that space; variables are zero-argument functions.
-- An RMI error gives nil + message, the helper below only prints it.
-- The script only reads state (nothing is spawned, written or switched),
-- so it is safe to run in a running system.

local function show(label, f, ...)
    local ok, a, b = pcall(f, ...)
    local text
    if not ok then
        text = "error: " .. tostring(a)
    elseif a == nil then
        text = "error: " .. tostring(b)
    else
        text = tostring(a)
    end
    print(string.format("%-10s %s", label, text))
end

local function lines(text)
    local n = 0
    for _ in text:gmatch("[^\n]+") do n = n + 1 end
    return n
end

show("self", function() return rmi.process.self() end)
show("uptime", function() return rmi.time.uptime_ms() .. " ms" end)
show("cwd", rmi.fs.getcwd)
show("console", function() return rmi.console.write("rmi_smoke.lua: console.write works\n") .. " bytes written" end)
show("display", function() return rmi.display.width() .. "x" .. rmi.display.height() end)
show("processes", function() return lines(rmi.process.list()) .. " processes" end)
show("/", function() return lines(rmi.fs.list("/")) .. " entries" end)

print("rmi_smoke.lua done")
