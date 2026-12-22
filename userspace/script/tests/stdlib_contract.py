# SPDX-License-Identifier: MIT
from collections import deque
import io
import os
import gc

q = deque((), 3)
q.append('a')
q.append('b')
assert q.popleft() == 'a' and list(q) == ['b']
buf = io.BytesIO(b'abc')
assert buf.read(3) == b'abc'
path = 'stdlib-contract.tmp'
with io.open(path, 'x') as f:
    assert f.write('abc') == 3
with open(path) as f:
    assert f.read() == 'abc'
with open(path, 'rb') as f:
    assert f.read() == b'abc'
try:
    open(path, 'x')
    assert False
except OSError:
    pass
try:
    open(path, 'rr')
    assert False
except ValueError:
    pass
f = open(path, 'rb')
f = None
gc.collect()
os.remove(path)
print('MICROPYTHON IO COLLECTIONS PASS')
