# SPDX-License-Identifier: MIT
from time import sleep
import gc

counter = 0

def run(value, label, yes, nothing):
    global counter
    gc.collect()
    assert counter == 0
    assert yes is True and nothing is None
    assert label == ''
    counter += 1
    assert value in (11, 22)
    sleep(0.1)

def fail():
    raise RuntimeError('worker failure')

def pipe_worker(conn):
    gc.collect()
    conn.send_bytes(b'')
    conn.send_bytes(b'x' * 32768)
    conn.close()

def slow():
    sleep(1)

def pipe_cancelled(conn):
    sleep(0.1)
    try:
        conn.send_bytes(b'cancelled')
    except OSError:
        return
    raise RuntimeError('closed reader accepted write')
