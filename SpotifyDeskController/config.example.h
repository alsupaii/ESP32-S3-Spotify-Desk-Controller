// ============================================================================
//  config.example.h  —  copy this file to  config.h  and fill in your values.
//  config.h is listed in .gitignore. NEVER commit it.
// ============================================================================
#pragma once

// ---------- Wi-Fi ----------
#define WIFI_SSID       "YOUR_WIFI_NAME"
#define WIFI_PASSWORD   "YOUR_WIFI_PASSWORD"

// ---------- Spotify app credentials ----------
// Create an app at https://developer.spotify.com/dashboard
// Redirect URI must be registered EXACTLY as:  http://127.0.0.1:8888/callback
// (Spotify no longer accepts "localhost" — it must be the loopback IP.)
#define SPOTIFY_CLIENT_ID     "YOUR_CLIENT_ID"
#define SPOTIFY_CLIENT_SECRET "YOUR_CLIENT_SECRET"

// Obtain this once by running:  python tools/get_refresh_token.py
// It never expires unless you revoke it.
#define SPOTIFY_REFRESH_TOKEN "YOUR_REFRESH_TOKEN"

// ---------- Optional: timezone / display language ----------
// Set to 1 to fold Turkish/accented characters to ASCII (safe on any font).
// Set to 0 only if you switched OLED_FONT to a Latin-Extended U8g2 font.
#define FOLD_UNICODE_TO_ASCII 1
