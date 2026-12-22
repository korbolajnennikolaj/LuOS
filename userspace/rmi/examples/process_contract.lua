-- SPDX-License-Identifier: MIT
local rmi = require("rmi")
local before = rmi.fs.getcwd()
local pid = assert(rmi.process.spawn("/process_contract", {"child", "", "a b"}, {"RMI_CONTRACT=x=y"}, "/"))
assert(rmi.process.wait(pid) == 37)
assert(rmi.process.wait_try(pid) == -2)
assert(rmi.fs.getcwd() == before)
local child = assert(rmi.process.spawn("/process_contract", {"delay"}))
assert(rmi.process.wait_try(child) == -1)
assert(rmi.process.kill(child) == 0)
assert(rmi.process.wait(child) == 0x10009)
assert(rmi.process.wait_try(child) == -2)
package.path = "/?.lua"
assert(package.searchpath("runtime_module", package.path) == "/runtime_module.lua")
local mod, file = require("runtime_module")
assert(mod.name == "runtime_module" and mod.file == file and require("runtime_module") == mod)
package.preload.test_preload = function(name, origin) return name .. origin end
assert(require("test_preload") == "test_preload:preload:")
local n = 0
for line in io.lines(file) do assert(type(line) == "string"); n = n + 1 end
assert(n == 3)
local f = assert(io.open(file, "r"))
assert(f:read(0) == "" and f:read(2) == "--" and f:read("l"):find("SPDX") and f:close())
assert(io.type(f) == "closed file")
assert(io.flush())
print("lua process contract: PASS")
