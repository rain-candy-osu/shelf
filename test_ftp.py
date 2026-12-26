import ftplib, io, os, subprocess, tempfile, time

root = tempfile.mkdtemp()
server = subprocess.Popen(["./ftp_host", root], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
time.sleep(0.3)

def client(password="pw"):
    f = ftplib.FTP()
    f.connect("127.0.0.1", 5599, timeout=10)
    f.login("shelf", password)
    return f

def get(f, name, rest=None):
    out = io.BytesIO()
    f.retrbinary("RETR " + name, out.write, rest=rest)
    return out.getvalue()

def progress():
    server.stdin.write("\n")
    server.stdin.flush()
    return tuple(map(int, server.stdout.readline().split()))

try:
    try:
        client("nope")
        raise AssertionError("bad password accepted")
    except ftplib.error_perm:
        pass
    a, b = client(), client()  # two at once
    data = os.urandom(3_000_000)
    a.mkd("dir with space")
    a.cwd("dir with space")
    a.storbinary("STOR f.bin", io.BytesIO(data))
    assert progress() == (len(data), 0, 0)  # an upload of unannounced size
    a.voidcmd("ALLO %d" % len(data))
    a.storbinary("STOR f.bin", io.BytesIO(data))
    assert progress() == (len(data), len(data), 0)
    assert get(b, "/dir with space/f.bin") == data
    assert progress() == (len(data), len(data), 0)
    assert get(a, "f.bin", rest=1000) == data[1000:]
    a.storbinary("STOR f.bin", io.BytesIO(data[500:]), rest=500)  # resume
    assert get(a, "f.bin") == data
    assert a.size("f.bin") == len(data)
    assert "f.bin" in [n for n, _ in a.mlsd()]
    a.rename("f.bin", "g.bin")
    a.cwd("/../../..")  # cannot leave the root
    assert a.pwd() == "/"
    assert "dir with space" in a.nlst()
    a.delete("dir with space/g.bin")
    a.rmd("dir with space")
    assert os.listdir(root) == []
    many = [client() for _ in range(6)]  # with a and b that makes 8
    try:
        client()
        raise AssertionError("ninth connection accepted")
    except ftplib.error_temp as e:
        assert str(e).startswith("421")
    for c in many:
        c.quit()
    time.sleep(1.5)
    client().quit()  # the slots are free again
    print("FTP TEST OK")
finally:
    server.kill()
