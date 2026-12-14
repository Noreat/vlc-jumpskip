#!/usr/bin/env python3
"""Mock provider endpoint for the submission integration test."""

import json
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer

PORT = int(sys.argv[1])
LOG = sys.argv[2]


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        with open(LOG, "a", encoding="utf-8") as log:
            log.write("GET " + self.path + "\n")
        if self.path.startswith("/cinemeta/catalog/"):
            bulk = "Bulk" in self.path
            payload = json.dumps({"metas": [{
                "id": "tt1111111" if bulk else "tt7654321",
                "name": "Bulk Show" if bulk else "New Show",
                "releaseInfo": "2020", "type": "series",
            }]}).encode()
        elif self.path.startswith("/segments"):
            payload = json.dumps({"intro": {"start_sec": 10, "end_sec": 40}}).encode()
        else:
            self.send_response(404)
            self.end_headers()
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length).decode("utf-8", "replace")
        with open(LOG, "a", encoding="utf-8") as log:
            log.write(self.path + "\t" + body + "\n")
        payload = json.dumps({"ok": True}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, *_args):
        pass


HTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
