# SPDX-License-Identifier: MIT
import os
import rmi
import subprocess

before = os.getcwd()
args = ["/process_contract", "child", "", "a b"]
env = {"RMI_CONTRACT": "x=y"}
result = subprocess.run(args, cwd="/", env=env)
assert result.args == args
assert result.returncode == 37
assert os.getcwd() == before
p = subprocess.Popen(args, cwd="/", env=env)
assert p.pid > 0
assert p.wait() == 37
assert p.poll() == 37 and p.returncode == 37
q = subprocess.Popen(["/process_contract", "delay"])
assert q.poll() is None
q.kill()
assert q.wait() == -9
assert rmi.process.wait_try(q.pid) == -2
print("python process contract: PASS")
