"""Small trusted-LAN receiver for GatewayPacket. Python 3.10+, standard library only."""
import argparse
import csv
import io
import ipaddress
import json
import soil
import re
import secrets
import socket
import sqlite3
import threading
import time
import webbrowser
from contextlib import closing
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from tempfile import TemporaryDirectory
from urllib.request import Request, build_opener, ProxyHandler

BASE = Path(__file__).resolve().parent
LOCAL = "127.0.0.1"
API = "/api/v1/readings"
POLL = "/api/v1/poll"
REQUEST = "/api/v1/request"
GATEWAY = "gw-01"
NODE = "node-01"
FIELDS = ("reading_id gateway_id node_id sensor sensor_ok temp_c rh_pct "
          "rssi_dbm snr_db trigger led_on node_boot sequence received_at_utc received_uptime_ms request_id").split() + list(soil.MEASURES + soil.EXTRA)


def utc():
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def valid(d):
    if not isinstance(d, dict) or set(d) - set(FIELDS):
        return False
    if not re.fullmatch("[0-9a-f]{32}", str(d.get("reading_id", ""))) or type(d['reading_id']) != str:
        return False
    if "request_id" in d and (d.get("trigger") != "requested" or
            not isinstance(d["request_id"], str) or not re.fullmatch("[0-9a-f]{32}", d["request_id"])):
        return False
    for k in ("gateway_id", "node_id"):
        if type(d.get(k)) != str or not re.fullmatch("[a-zA-Z0-9][a-zA-Z0-9_-]{0,39}", d[k]):
            return False
    if d.get("sensor") not in ("DHT11","SOIL7") or d.get("trigger") not in ("periodic", "requested"):
        return False
    if any(type(d.get(k)) != bool for k in ("sensor_ok", "led_on")):
        return False
    for k, minimum in [("sequence", 1), ("node_boot", 0)]:
        if type(d.get(k)) != int or not minimum <= d[k] <= 4294967295:
            return False
    limits = [("rssi_dbm",-250,50),("snr_db",-100,100)]
    if d["sensor"]=="SOIL7":
        if not soil.valid_soil(d):
            return False
    else:
        if set(d).intersection(soil.MEASURES+soil.EXTRA):
            return False
        limits.extend([("temp_c",-40,80),("rh_pct",0,100)])
    for k, low, high in limits:
        if k in ("temp_c", "rh_pct") and not d["sensor_ok"]:
            if k not in d or d[k] is not None:
                return False
        elif type(d.get(k)) not in (int, float) or not low <= d[k] <= high:
            return False
    if "received_at_utc" not in d:
        return False
    if d["received_at_utc"] is None:
        return type(d.get("received_uptime_ms")) == int and 0 <= d["received_uptime_ms"] <= 4294967295
    try:
        datetime.strptime(d["received_at_utc"], "%Y-%m-%dT%H:%M:%SZ")
    except (TypeError, ValueError):
        return False
    return "received_uptime_ms" not in d


class Live:
    """One outstanding on-demand request per demo gateway. Shared by both listeners."""
    def __init__(self, clock=time.monotonic):
        self.lock = threading.Lock()
        self.clock = clock
        self.last_poll = None
        self.job = {"state":"idle"}
        self.deadline = 0

    def _active(self):
        if self.job["state"] not in ("queued", "dispatched"):
            return False
        if self.clock() >= self.deadline:
            self.job["state"] = "expired"
            return False
        return True

    def request(self):
        with self.lock:
            if not self._active():
                self.job = {"state":"queued", "request_id":secrets.token_hex(16)}
                self.deadline = self.clock()+60
            return self.job.copy()

    def poll(self, failed=None):
        with self.lock:
            self.last_poll = self.clock()
            if self._active():
                if failed == self.job["request_id"]:
                    self.job["state"] = "failed"
                else:
                    self.job["state"] = "dispatched"
                    return {"command":"READ_NOW", "request_id":self.job["request_id"]}
            return {"command":"none"}

    def accept(self, data):
        with self.lock:
            if (self._active() and self.job["state"] == "dispatched" and
                    data.get("request_id") == self.job["request_id"] and
                    data["gateway_id"] == GATEWAY and data["node_id"] == NODE and
                    data["trigger"] == "requested"):
                self.job.update(state="received" if data["sensor_ok"] else "sensor_error",
                                sequence=data["sequence"], sensor=data["sensor"],
                                probe_status=data.get("probe_status"), verified=data.get("profile_verified"),
                                temp=data.get("temp_c"), rh=data.get("rh_pct"),
                                received=utc(), reading_id=data["reading_id"])

    def status(self):
        with self.lock:
            self._active()
            age = None if self.last_poll is None else int(self.clock()-self.last_poll)
            return dict(gateway=GATEWAY, poll_age=age, online=age is not None and age<35,
                        request=self.job.copy())


class Store:
    def __init__(self, path):
        self.path = path
        self.live = Live()
        with closing(sqlite3.connect(path)) as db:
            db.execute("""CREATE TABLE IF NOT EXISTS samples(
                         id TEXT PRIMARY KEY, uploaded TEXT NOT NULL, payload TEXT NOT NULL)""")
            db.commit()

    def insert(self, data):
        uid = data["reading_id"]
        with closing(sqlite3.connect(self.path)) as db, db:
            cur = db.execute("INSERT OR IGNORE INTO samples VALUES(?,?,?)",
                             (uid, utc(), json.dumps(data, allow_nan=False)))
            if cur.rowcount:
                return 201
            old = db.execute("SELECT payload FROM samples WHERE id=?", (uid,)).fetchone()
            return 200 if json.loads(old[0]) == data else 409

    def recent(self):
        with closing(sqlite3.connect(self.path)) as db:
            n = db.execute("SELECT COUNT(*) FROM samples").fetchone()[0]
            records = db.execute("SELECT uploaded,payload FROM samples ORDER BY rowid DESC LIMIT 60")
            return {"total": n, "rows": [dict(json.loads(p), uploaded_at_utc=t) for t, p in records]}

    def csv_lines(self):
        buf = io.StringIO()
        writer = csv.DictWriter(buf, ["uploaded_at_utc"] + FIELDS)
        writer.writeheader()
        yield buf.getvalue().encode()
        with closing(sqlite3.connect(self.path)) as db:
            for t, p in db.execute("SELECT uploaded,payload FROM samples ORDER BY rowid"):
                buf.seek(0)
                buf.truncate()
                writer.writerow(dict(json.loads(p), uploaded_at_utc=t))
                yield buf.getvalue().encode()


class Handler(BaseHTTPRequestHandler):
    timeout = 6
    server_version = "FarmLAN"
    sys_version = ""

    def log_message(self, *args):
        pass

    def headers_for(self, status, content_type, length=None):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("Content-Security-Policy",
                         "default-src 'self'; img-src 'self' data:; script-src 'self' 'unsafe-inline'; style-src 'unsafe-inline'")
        if length is not None:
            self.send_header("Content-Length", str(length))
        self.end_headers()

    def reply(self, status, result):
        page = isinstance(result, bytes)
        body = result if page else json.dumps(result).encode()
        self.headers_for(status, "text/html; charset=utf-8" if page else "application/json", len(body))
        self.wfile.write(body)

    def dashboard_client(self):
        return (self.client_address[0] == LOCAL and self.server.server_address[0] == LOCAL
                and self.headers.get("Host") in (
                    f"localhost:{self.server.server_port}", f"127.0.0.1:{self.server.server_port}"))

    def do_GET(self):
        if self.path == "/health":
            return self.reply(200, {"ok": True, "service": "FarmLAN"})
        if not self.dashboard_client():
            return self.reply(403, {"error": "Dashboard is laptop-only"})
        if self.path == "/":
            return self.reply(200, (BASE / "dashboard.html").read_bytes())
        if self.path == API:
            return self.reply(200, dict(self.server.store.recent(), demo=self.server.demo,
                                        live=self.server.store.live.status()))
        if self.path == "/readings.csv":
            self.headers_for(200, "text/csv; charset=utf-8")
            for line in self.server.store.csv_lines():
                self.wfile.write(line)
            return
        self.reply(404, {"error": "Unknown route"})

    def do_POST(self):
        if self.path == REQUEST:
            origin = self.headers.get("Origin")
            if (not self.dashboard_client() or self.headers.get("X-FarmLAN") != "dashboard"
                    or origin and origin != "http://" + self.headers.get("Host", "")):
                return self.reply(403, {"error":"Use the laptop dashboard"})
            return self.reply(202, self.server.store.live.request())
        if self.path not in (API, POLL):
            return self.reply(404, {"error": "Unknown route"})
        auth = self.headers.get("Authorization", "")
        if not auth.isascii() or not secrets.compare_digest(auth, "Bearer " + self.server.key):
            return self.reply(401, {"error": "Check gateway key"})
        if self.headers.get_content_type() != "application/json":
            return self.reply(415, {"error": "Expected application/json"})
        size = self.headers.get("Content-Length", "")
        if not re.fullmatch("[0-9]{1,6}", size) or "Transfer-Encoding" in self.headers:
            return self.reply(400, {"error": "Invalid length"})
        if int(size) > 4096:
            return self.reply(413, {"error": "Body exceeds 4096 bytes"})
        try:
            payload = json.loads(self.rfile.read(int(size)).decode("utf-8"))
            if self.path == POLL:
                if not isinstance(payload, dict) or payload.get("gateway_id") != GATEWAY:
                    return self.reply(403, {"error":"Unexpected gateway"})
                failed = payload.get("failed_id")
                if failed is not None and (not isinstance(failed,str) or not re.fullmatch("[0-9a-f]{32}",failed)):
                    return self.reply(400, {"error":"Bad failure ID"})
                return self.reply(200, self.server.store.live.poll(failed))
            if not valid(payload):
                raise ValueError()
        except (ValueError, RecursionError):
            return self.reply(400, {"error": "Invalid GatewayPacket reading"})
        try:
            code = self.server.store.insert(payload)
        except sqlite3.Error as exc:
            print("Database error", exc, flush=True)
            return self.reply(503, {"error": "Storage unavailable"})
        if code in (200,201):
            self.server.store.live.accept(payload)
        label = {200:"duplicate", 201:"saved", 409:"conflicting ID"}[code]
        print(utc(), label, payload["node_id"], "#"+str(payload["sequence"]), flush=True)
        self.reply(code, {"status": label, "reading_id": payload["reading_id"]})


def listener(address, port, store, key, demo=False):
    httpd = ThreadingHTTPServer((address, port), Handler)
    httpd.store, httpd.key, httpd.demo = store, key, demo
    return httpd


def lan_ip():
    # Candidate addresses only. No Internet lookup or cloud service is needed.
    candidates = set()
    try:
        candidates.update(socket.gethostbyname_ex(socket.gethostname())[2])
    except OSError:
        pass
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.connect(("192.0.2.1", 9))  # select the default route, send no data
            candidates.add(sock.getsockname()[0])
    except OSError:
        pass
    ips = sorted(ip for ip in candidates if is_lan(ip))
    if len(ips) == 1:
        return ips[0]
    print("Choose your laptop's Wi-Fi IPv4 from ipconfig. Use the same network as the ESP32.")
    for i, ip in enumerate(ips, 1):
        print(f"  {i}. {ip}")
    ans = input("Number or IPv4 address: ").strip()
    return ips[int(ans)-1] if ans.isdigit() and 1 <= int(ans) <= len(ips) else ans


def is_lan(ip):
    try:
        addr = ipaddress.IPv4Address(ip)
        return any(addr in ipaddress.ip_network(n) for n in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"))
    except ValueError:
        return False


def configure(base, address, port, key):
    path = base / "GatewayPacket" / "ServerConfig.h"
    body = ('#pragma once\n// Generated by server.py. Keep private.\n'
            f'constexpr char FARM_HOST[]="{address}";\nconstexpr int FARM_PORT={port};\n'
            f'constexpr char FARM_KEY[]="{key}";\n')
    if not path.exists() or path.read_text() != body:
        path.write_text(body)
        print("Gateway header updated. Reopen the sketch before compiling.")
    folder = base / "SD_SETUP" / "config"
    folder.mkdir(parents=True, exist_ok=True)
    settings = folder / "server.json"
    settings.write_text(json.dumps(dict(host=address,port=port,key=key),indent=2))
    print("Optional SD override: copy",settings,"to /config/server.json and restart the gateway.")


def simulate(port, key):
    client = build_opener(ProxyHandler({}))
    def post(path, data):
        req = Request(f"http://{LOCAL}:{port}{path}", json.dumps(data).encode(),
                      {"Authorization":"Bearer "+key, "Content-Type":"application/json"})
        with client.open(req, timeout=5) as response:
            return json.load(response)

    seq, next_auto = 0, 0
    while True:
        try:
            job = post(POLL, {"gateway_id":GATEWAY})
            for kind in ("periodic", "requested"):
                if kind == "requested" and job["command"] != "READ_NOW":
                    continue
                if kind == "periodic":
                    if time.monotonic() < next_auto:
                        continue
                    next_auto=time.monotonic()+15
                seq += 1
                p = soil.simulated(seq,kind,utc())
                if kind == "requested":
                    p["request_id"]=job["request_id"]
                post(API,p)
        except (OSError, ValueError) as e:
            print("Simulation retry",e)
        time.sleep(2)


def get_key(data):
    data.mkdir(exist_ok=True)
    keyfile = data/"upload.key"
    if not keyfile.exists():
        with keyfile.open("x") as f:
            f.write(secrets.token_hex(24))
    key = keyfile.read_text().strip()
    if not re.fullmatch("[0-9a-f]{48}", key):
        raise SystemExit("Invalid key in data/upload.key. Restore the file from your backup.")
    return key


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ip", help="Laptop's private Wi-Fi IPv4 address")
    parser.add_argument("--demo", action="store_true", help="Local simulator, disposable database")
    parser.add_argument("--no-browser", action="store_true")
    args = parser.parse_args()
    address = None if args.demo else args.ip or lan_ip()
    if not args.demo and not is_lan(address):
        parser.error("Choose the laptop's private IPv4 address. Use --demo for a standalone test.")
    port = 8001 if args.demo else 8000
    with TemporaryDirectory() as tmp:
        data = Path(tmp) if args.demo else BASE/"data"
        key = get_key(data)
        db = Store(data/"readings.sqlite3")
        with listener(LOCAL, port, db, key, args.demo) as local:
            if address:
                remote = listener(address, port, db, key)
                configure(BASE, address, port, key)
                threading.Thread(target=remote.serve_forever, daemon=True).start()
                print(f"Wi-Fi check from phone: http://{address}:{port}/health")
                print(f"Gateway POST: http://{address}:{port}{API}")
                print("GatewayPacket v3: 5-minute reports, 10-second command polls.")
            else:
                print("SIMULATION ONLY. No real readings or gateway settings are changed.")
                threading.Thread(target=simulate, args=(port,key), daemon=True).start()
            url = f"http://{LOCAL}:{port}/"
            print("Laptop dashboard:", url, "\nKeep this window open. Ctrl+C stops the server.", flush=True)
            if not args.no_browser:
                threading.Timer(0.6, webbrowser.open, args=(url,)).start()
            try:
                local.serve_forever()
            except KeyboardInterrupt:
                if address:
                    remote.shutdown()
                    remote.server_close()


if __name__ == "__main__":
    try:
        main()
    except (OSError, sqlite3.Error) as err:
        raise SystemExit(f"Cannot start FarmLAN: {err}\nCheck the selected IP, port and folder permissions.")
