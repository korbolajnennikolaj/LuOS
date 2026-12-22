# SPDX-License-Identifier: MIT
# Copy this file and mp_worker.py to the same guest directory. Run there
# using python-file multiprocessing_contract.py.
import multiprocessing as mp
from time import time, time_ns, ticks_add, ticks_diff, gmtime, mktime, monotonic_ns
import mp_worker

assert gmtime(0) == (1970, 1, 1, 0, 0, 0, 3, 1)
assert mktime((2000, 2, 29, 0, 0, 0, 1, 60)) == 951782400
assert time() > 0 and time_ns() > 1000000000
assert ticks_add(ticks_add(0, -1), 1) == 0
assert ticks_diff(0, ticks_add(0, -1)) == 1

p = mp.Process(target=mp_worker.run, args=(11, '', True, None))
q = mp.Process(target=mp_worker.run, args=(22, '', True, None))
assert p.pid is None and p.exitcode is None and not p.is_alive()
start = monotonic_ns()
p.start()
q.start()
assert p.pid != q.pid
p.join(timeout=0)
p.join()
q.join()
assert p.exitcode == 0 and q.exitcode == 0
assert not p.is_alive() and not q.is_alive()
assert mp_worker.counter == 0
print('multiprocessing distinct VM workers elapsed ns:', monotonic_ns() - start)

bad = mp.Process(target=mp_worker.fail)
bad.start()
bad.join()
assert bad.exitcode == 1
print('MICROPYTHON MULTIPROCESSING PASS')

recv, send = mp.Pipe(duplex=False)
worker = mp.Process(target=mp_worker.pipe_worker, args=(send,))
worker.start()
send.close()
assert recv.recv_bytes() == b''
assert recv.recv_bytes() == b'x' * 32768
try:
    recv.recv_bytes()
    assert False
except EOFError:
    pass
recv.close()
worker.join()
assert worker.exitcode == 0
print('MICROPYTHON PIPE PASS')

cancel = mp.Process(target=mp_worker.slow)
cancel.start()
cancel.join(timeout=0)
assert cancel.is_alive()
cancel.kill()
cancel.join()
assert cancel.exitcode == -9
cancel.join()
try:
    cancel.start()
    assert False
except ValueError:
    pass
recv, send = mp.Pipe(duplex=False)
cancel = mp.Process(target=mp_worker.pipe_cancelled, args=(send,))
cancel.start()
send.close()
recv.close()
cancel.join()
assert cancel.exitcode == 0
print('MICROPYTHON CANCELLATION PASS')
