#!/bin/zsh
# Tries X51/Gpu/gpu.c on a Raspberry Pi 5 that runs X51 and is in this Mac's network, without a new card: makes the
# driver, hands it out, and prints what the Pi reports. On the Pi, in the Terminal, type the line this shows.
set -euo pipefail
cd "$(dirname "$0")"
port=${1:-8051} out=.agent/tmp/gpu
mkdir -p $out
X51/Build/Arm64/cc -driver -o $out/gpu.driver X51/Gpu/gpu.c
here=${MACH5_GPU_ADDRESS:-$(ipconfig getifaddr en0 || ipconfig getifaddr en1)}
cat > $out/go <<GO
driver remove gpu
fetch -o /Home/gpu.driver http://$here:$port/gpu.driver && driver load /Home/gpu.driver && cat /dev/gpu > /Home/gpu.txt
cat /Home/gpu.txt
fetch -d "\$(cat /Home/gpu.txt)" http://$here:$port/report
GO
echo "On the Pi:   fetch -o go http://$here:$port/go; sh go"
exec python3 -u - $port $out <<'PY'
import http.server, sys, time
port, out = int(sys.argv[1]), sys.argv[2]
class Handler(http.server.BaseHTTPRequestHandler):
    def answer(self, body, status=200):
        self.send_response(status); self.send_header('Content-Length', str(len(body))); self.end_headers(); self.wfile.write(body)
    def do_GET(self):
        name = self.path.strip('/')
        if name in ('go', 'gpu.driver'): self.answer(open(f'{out}/{name}', 'rb').read())
        else: self.answer(b'', 404)
    def do_POST(self):
        text = self.rfile.read(min(int(self.headers.get('Content-Length', 0)), 100000)).decode(errors='replace')
        with open(f'{out}/reports.txt', 'a') as file: file.write(f'=== {time.strftime("%F %T")} from {self.client_address[0]}\n{text}\n')
        print(f'=== report from {self.client_address[0]}\n{text}'); self.answer(b'The Mac has it.\n')
http.server.ThreadingHTTPServer(('', port), Handler).serve_forever()
PY
