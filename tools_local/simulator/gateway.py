#!/usr/bin/env python3
"""Stand in for the internet, so the simulator can meet good, slow and broken answers on demand.

The simulator sends every https request here (CROSSPOINT_SIM_GATEWAY). Rules decide what it gets;
the first whose "match" is found in "<method> https://host/path" wins. A rule may hold:

  status, body        the answer (body: text, or any JSON value)
  times               how many requests the rule answers before it steps aside
  handshake_ms        wait before the connection opens; the reader gives up after 5 s and tries again
  delay_ms            wait before the answer starts
  trickle_ms          wait between 64-byte pieces of the body
  cut_after           close the connection after this many bytes of the body
  refuse              true: never open the connection
  live                true: ask the real server, and keep the answer in the cache folder

Without a matching rule the request is answered with 404. Nothing is sent to the real internet
unless a rule says "live", and request headers, which can hold a key, are never stored.
"""

import argparse
import hashlib
import json
import pathlib
import socketserver
import threading
import time
import urllib.error
import urllib.request


class Gateway(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, rules=(), cache=None, port=0):
        super().__init__(("127.0.0.1", port), Connection)
        self.rules = [dict(rule) for rule in rules]
        self.cache = pathlib.Path(cache) if cache else None
        self.requests = []
        self.lock = threading.Lock()

    @property
    def address(self):
        return f"127.0.0.1:{self.server_address[1]}"

    def rule_for(self, target, connecting=False):
        with self.lock:
            for rule in self.rules:
                wanted = rule.get("match", "")
                # Only the host is known while connecting, so a rule's path has to wait.
                if connecting and not (rule.get("refuse") or rule.get("handshake_ms")):
                    continue
                if wanted not in target or rule.get("times") == 0:
                    continue
                if "times" in rule:
                    rule["times"] -= 1
                return rule
        return {"status": 404, "body": ""}

    def live(self, method, url, body, headers):
        name = hashlib.sha256(f"{method} {url}".encode() + body).hexdigest()[:24] + ".json"
        kept = self.cache / name if self.cache else None
        if kept and kept.exists():
            answer = json.loads(kept.read_text())
            return answer["status"], answer["body"].encode()
        passed = {name: headers[name] for name in ("content-type", "x-goog-api-key") if name in headers}
        request = urllib.request.Request(url, data=body or None, method=method,
                                         headers={"User-Agent": "CrossNext-simulator/1.0", **passed})
        try:
            with urllib.request.urlopen(request, timeout=20) as reply:
                status, text = reply.status, reply.read()
        except urllib.error.HTTPError as error:
            status, text = error.code, error.read()
        if kept and status in (200, 404):
            kept.parent.mkdir(parents=True, exist_ok=True)
            kept.write_text(json.dumps({"url": url, "status": status, "body": text.decode("utf-8", "replace")}))
        return status, text


class Connection(socketserver.StreamRequestHandler):
    def head(self):
        first = self.rfile.readline().decode("latin-1").split()
        headers = {}
        while (line := self.rfile.readline().decode("latin-1").strip()):
            name, _, value = line.partition(":")
            headers[name.lower()] = value.strip()
        return first, headers

    def handle(self):
        try:
            self.serve()
        except (BrokenPipeError, ConnectionResetError):
            pass

    def serve(self):
        first, _ = self.head()
        if len(first) < 2 or first[0] != "CONNECT":
            return
        host = first[1].removesuffix(":443")
        rule = self.server.rule_for(f"https://{host}", connecting=True)
        if rule.get("refuse"):
            return
        time.sleep(rule.get("handshake_ms", 0) / 1000)
        self.wfile.write(b"HTTP/1.1 200 Connection established\r\n\r\n")
        while True:
            first, headers = self.head()
            if len(first) < 2:
                return
            body = self.rfile.read(int(headers.get("content-length", 0)))
            if not self.answer(first[0], f"https://{host}{first[1]}", body, headers):
                return

    def answer(self, method, url, body, headers):
        rule = self.server.rule_for(f"{method} {url}")
        self.server.requests.append({"method": method, "url": url, "body": body.decode("utf-8", "replace")})
        time.sleep(rule.get("delay_ms", 0) / 1000)
        if rule.get("live"):
            status, reply = self.server.live(method, url, body, headers)
        else:
            reply = rule.get("body", "")
            reply = (reply if isinstance(reply, str) else json.dumps(reply, ensure_ascii=False)).encode()
            status = rule.get("status", 200)
        self.wfile.write(f"HTTP/1.1 {status} Simulated\r\nContent-Length: {len(reply)}\r\n\r\n".encode())
        reply, whole = reply[: rule.get("cut_after", len(reply))], len(reply)
        if "trickle_ms" in rule:
            for at in range(0, len(reply), 64):
                self.wfile.write(reply[at : at + 64])
                time.sleep(rule["trickle_ms"] / 1000)
        else:
            self.wfile.write(reply)
        return len(reply) == whole


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("rules", help="JSON file with a list of rules")
    parser.add_argument("--port", type=int, default=9477)
    parser.add_argument("--cache", help="folder for the answers of live rules")
    options = parser.parse_args()
    gateway = Gateway(json.loads(pathlib.Path(options.rules).read_text()), options.cache, options.port)
    print(f"CROSSPOINT_SIM_GATEWAY={gateway.address}", flush=True)
    gateway.serve_forever()


if __name__ == "__main__":
    main()
