# Guest integration regression. Run this with LuOS MicroPython from a
# writable scratch directory, not the read-only example rootfs.
import rmi

directory = ".rmi-mp-chunk-test"
path = directory + "/payload.bin"
pattern = b"\x00\xffLuOS\x80" + bytes(range(251))

# Refuse to reuse an existing directory (and never truncate an existing file).
rmi.fs.mkdir(directory)
try:
    for size in (0, 1, 59999, 60000, 60001, 65520, 65521, 65536, 120001):
        data = (pattern * (size // len(pattern) + 1))[:size]
        written = rmi.fs.write_file(path, data)
        if written != size:
            raise AssertionError("short write at %d: %s" % (size, written))
        if rmi.fs.read_file(path) != data:
            raise AssertionError("read-back mismatch at %d" % size)
    print("RMI MicroPython fs chunk-boundary round trips passed")
finally:
    try:
        rmi.fs.unlink(path)
    finally:
        rmi.fs.rmdir(directory)
