import base64, http.client, os, subprocess, tempfile, time

root = tempfile.mkdtemp()
data = os.urandom(300_000)
odd = "a b&\"<#%é.bin"
os.mkdir(root + "/dir with space")
open(root + "/dir with space/" + odd, "wb").write(data)
open(root + "/empty.txt", "w").close()
open(root + "/page.html", "w").write("<script>")
server = subprocess.Popen(["./ftp_host", root, "http"], stdin=subprocess.PIPE)
time.sleep(0.3)

def ask(path, password="pw", method="GET", **headers):
    c = http.client.HTTPConnection("127.0.0.1", 5599, timeout=10)
    if password: headers["Authorization"] = "Basic " + base64.b64encode(b"shelf:" + password.encode()).decode()
    c.request(method, path, headers=headers)
    r = c.getresponse()
    return r.status, r.read(), r

try:
    assert ask("/", None)[0] == 401
    assert ask("/", "nope")[0] == 401
    assert ask("/empty.txt", None)[0] == 401
    status, page, _ = ask("/")
    assert status == 200 and b'href="./dir%20with%20space/"' in page
    status, _, r = ask("/dir%20with%20space")
    assert status == 301 and r.getheader("Location") == "./dir%20with%20space/"
    page = ask("/dir%20with%20space/")[1].decode()
    assert "a b&#38;&#34;&#60;#%é.bin" in page
    link = page.split('href="./')[1].split('"')[0]
    url = "/dir%20with%20space/" + link
    assert ask(url)[1] == data
    status, part, r = ask(url, Range="bytes=100-199")
    assert (status, part) == (206, data[100:200]) and r.getheader("Content-Range") == "bytes 100-199/300000"
    assert ask(url, Range="bytes=299990-")[1] == data[-10:]
    assert ask(url, Range="bytes=-5")[1] == data[-5:]
    assert ask(url, Range="bytes=300000-")[0] == 416
    status, body, r = ask(url, method="HEAD")
    assert status == 200 and body == b"" and r.getheader("Content-Length") == "300000"
    assert ask("/empty.txt")[:2] == (200, b"")
    assert ask("/page.html")[2].getheader("Content-Type") == "application/octet-stream"
    assert ask("/../../etc/passwd")[0] == 404 and ask("/%2e%2e/%2e%2e/etc/passwd")[0] == 404
    assert ask("/", method="DELETE")[0] == 405
    print("HTTP TEST OK")
finally:
    server.kill()
