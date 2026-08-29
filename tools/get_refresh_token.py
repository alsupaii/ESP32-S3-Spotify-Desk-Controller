#!/usr/bin/env python3
"""
One-time helper: obtain a Spotify refresh token for the ESP32 controller.

You run this ONCE, on your PC. The ESP32 never performs the browser
authorization-code flow -- it only ever does a single POST to
https://accounts.spotify.com/api/token with the refresh token this
script prints.

Setup (once):
  1. https://developer.spotify.com/dashboard  ->  Create app
  2. Redirect URI must be registered EXACTLY as:
         http://127.0.0.1:8888/callback
     (Spotify stopped accepting "localhost" -- it must be the loopback IP.)
  3. Under "APIs used", tick "Web API".
  4. Copy the Client ID and Client Secret below, or pass them as arguments.

Run:
  python get_refresh_token.py                       (prompts for credentials)
  python get_refresh_token.py CLIENT_ID CLIENT_SECRET

Requires: Python 3.8+, standard library only.
"""

import base64
import http.server
import json
import secrets
import sys
import threading
import urllib.parse
import urllib.request
import webbrowser

REDIRECT_URI = "http://127.0.0.1:8888/callback"
PORT = 8888

# Only what the controller actually needs. Nothing more.
SCOPES = " ".join([
    "user-read-playback-state",     # GET /me/player
    "user-modify-playback-state",   # play / pause / next / previous
    "user-read-currently-playing",
])

_result = {}
_done = threading.Event()


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path != "/callback":
            self.send_response(404)
            self.end_headers()
            return

        params = urllib.parse.parse_qs(parsed.query)
        _result["code"] = params.get("code", [None])[0]
        _result["state"] = params.get("state", [None])[0]
        _result["error"] = params.get("error", [None])[0]

        ok = _result["code"] is not None
        body = (
            "<html><body style='font-family:system-ui;text-align:center;"
            "padding-top:80px'><h2>%s</h2><p>%s</p></body></html>"
            % (
                "Authorized." if ok else "Authorization failed.",
                "You can close this tab and go back to the terminal."
                if ok else "Error: %s" % _result["error"],
            )
        ).encode()

        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        _done.set()

    def log_message(self, *args):
        pass  # keep the terminal clean


def main():
    if len(sys.argv) >= 3:
        client_id, client_secret = sys.argv[1], sys.argv[2]
    else:
        client_id = input("Client ID     : ").strip()
        client_secret = input("Client Secret : ").strip()

    if not client_id or not client_secret:
        sys.exit("Client ID and Client Secret are both required.")

    state = secrets.token_urlsafe(16)
    auth_url = "https://accounts.spotify.com/authorize?" + urllib.parse.urlencode({
        "client_id": client_id,
        "response_type": "code",
        "redirect_uri": REDIRECT_URI,
        "scope": SCOPES,
        "state": state,
        "show_dialog": "true",
    })

    server = http.server.HTTPServer(("127.0.0.1", PORT), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    print("\nOpening your browser. If it does not open, paste this URL:\n")
    print(auth_url + "\n")
    webbrowser.open(auth_url)

    if not _done.wait(timeout=300):
        sys.exit("Timed out waiting for the Spotify redirect.")
    server.shutdown()

    if _result.get("error") or not _result.get("code"):
        sys.exit("Authorization failed: %s" % _result.get("error"))
    if _result.get("state") != state:
        sys.exit("State mismatch -- aborting (possible CSRF).")

    basic = base64.b64encode(
        ("%s:%s" % (client_id, client_secret)).encode()
    ).decode()

    req = urllib.request.Request(
        "https://accounts.spotify.com/api/token",
        data=urllib.parse.urlencode({
            "grant_type": "authorization_code",
            "code": _result["code"],
            "redirect_uri": REDIRECT_URI,
        }).encode(),
        headers={
            "Authorization": "Basic " + basic,
            "Content-Type": "application/x-www-form-urlencoded",
        },
    )

    try:
        with urllib.request.urlopen(req, timeout=20) as resp:
            payload = json.load(resp)
    except urllib.error.HTTPError as e:
        sys.exit("Token exchange failed (HTTP %s):\n%s"
                 % (e.code, e.read().decode(errors="replace")))

    refresh = payload.get("refresh_token")
    if not refresh:
        sys.exit("No refresh_token in the response:\n%s" % json.dumps(payload, indent=2))

    print("\n" + "=" * 68)
    print("SUCCESS. Paste these three lines into SpotifyDeskController/config.h")
    print("=" * 68)
    print('#define SPOTIFY_CLIENT_ID     "%s"' % client_id)
    print('#define SPOTIFY_CLIENT_SECRET "%s"' % client_secret)
    print('#define SPOTIFY_REFRESH_TOKEN "%s"' % refresh)
    print("=" * 68)
    print("\nThis refresh token does not expire unless you revoke it at")
    print("https://www.spotify.com/account/apps/ -- keep config.h out of git.\n")


if __name__ == "__main__":
    main()
