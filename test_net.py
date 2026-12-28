# Runs test_paths as the console against a server that drops connections.
import http.server
import subprocess
import threading
import time

DATA = bytes(i % 251 for i in range(400000))
cuts = [2]


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_HEAD(self):
        self.send_response(200)
        self.send_header('Content-Length', str(len(DATA)))
        self.end_headers()

    def do_GET(self):
        if self.path == '/silent':
            time.sleep(20)
            return
        if self.path != '/flaky':
            self.send_error(404)
            return
        first, last = map(int, self.headers['Range'][6:].split('-'))
        body = DATA[first:last + 1]
        self.send_response(206)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        if cuts[0]:
            cuts[0] -= 1
            body = body[:len(body) // 2]
        self.wfile.write(body)


server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
server.daemon_threads = True
threading.Thread(target=server.serve_forever, daemon=True).start()
subprocess.run(['./test_paths', 'lost', f'http://127.0.0.1:{server.server_port}/'], check=True, timeout=60)
assert cuts == [0]
print('NET TEST OK')
