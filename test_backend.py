# Runs test_paths as the console against tools/shelfbackend.py, without USB.
import pathlib, struct, subprocess, sys, tempfile
sys.path.insert(0, str(pathlib.Path(__file__).parent / 'tools'))
import shelfbackend

with tempfile.TemporaryDirectory() as d:
    (pathlib.Path(d) / 'x y.nsp').write_bytes(b'0123456789')
    (pathlib.Path(d) / 'ignored.txt').write_bytes(b'no')
    p = subprocess.Popen(['./test_paths', 'backend'], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    pending = b''

    def read(n):
        # Each write of the client arrives with its length in front, like one USB transfer.
        size = struct.unpack('<I', p.stdout.read(4))[0]
        data = p.stdout.read(size)
        assert len(data) == n or n == 16, (len(data), n)
        return data

    def write(data):
        p.stdin.write(data)
        p.stdin.flush()

    shelfbackend.serve(shelfbackend.collect([d]), read, write)
    assert p.wait(timeout=20) == 0
    print('BACKEND TEST OK')
