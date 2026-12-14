#!/usr/bin/env python3
"""Minimal VLC HTTP interface mock for the jumpskipd integration test."""

import json
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer

PORT = int(sys.argv[1])
LOG = sys.argv[2]
FILENAME = sys.argv[3] if len(sys.argv) > 3 else "/media/Test.Show.S01E02.mkv"
POSITION = float(sys.argv[4]) if len(sys.argv) > 4 else 12.0

STATUS = {
    "state": "playing",
    "time": POSITION,
    "length": 1420.0,
    "information": {
        "category": {
            "meta": {
                "filename": FILENAME,
                "title": "Test Show S01E02",
            }
        }
    },
}


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        with open(LOG, "a", encoding="utf-8") as log:
            log.write(self.path + "\n")
        body = json.dumps(STATUS).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *_args):
        pass


HTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
