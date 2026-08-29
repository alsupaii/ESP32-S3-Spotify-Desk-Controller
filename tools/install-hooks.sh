#!/usr/bin/env sh
# Installs a local pre-commit hook: gate 1 of the layered secret defence.
#
#   gate 1  this hook          — blocks the commit before it ever exists
#   gate 2  CI (.github/workflows/ci.yml) — blocks the merge
#   gate 3  GitHub Push Protection       — blocks the push at the server
#
# Gate 1 is the only one that prevents a secret from entering git history at
# all. Once a credential is committed, deleting it later does not remove it —
# it stays in the object database, and on a public repo you must assume it is
# already scraped. Rotate, don't scrub.
#
# Run once after cloning:
#     sh tools/install-hooks.sh
#
# Works in Git Bash on Windows, and on macOS/Linux.

set -e

REPO_ROOT=$(git rev-parse --show-toplevel 2>/dev/null) || {
  echo "error: not inside a git repository."
  echo "Run 'git init' first, then re-run this script."
  exit 1
}

HOOK="$REPO_ROOT/.git/hooks/pre-commit"

cat > "$HOOK" <<'HOOK_EOF'
#!/usr/bin/env sh
# Auto-installed by tools/install-hooks.sh -- edit that file, not this one.
set -e

fail() { echo ""; echo "COMMIT BLOCKED: $1"; echo ""; exit 1; }

# --- 1. config.h must never be staged -----------------------------------
if git diff --cached --name-only | grep -qx "SpotifyDeskController/config.h"; then
  fail "SpotifyDeskController/config.h is staged.
  It holds your real Wi-Fi password and Spotify credentials.
  Unstage it:  git restore --staged SpotifyDeskController/config.h"
fi

# --- 2. No real Spotify credentials anywhere in the staged diff ----------
STAGED=$(git diff --cached -U0)

if printf '%s' "$STAGED" | grep -qE '^\+.*SPOTIFY_CLIENT_SECRET[^"]*"[0-9a-f]{32}"'; then
  fail "a real-looking Spotify client secret is in the staged diff."
fi

if printf '%s' "$STAGED" | grep -qE '^\+.*SPOTIFY_REFRESH_TOKEN[^"]*"[A-Za-z0-9_-]{60,}"'; then
  fail "a real-looking Spotify refresh token is in the staged diff."
fi

if printf '%s' "$STAGED" \
     | grep -E '^\+.*#define[[:space:]]+WIFI_PASSWORD' \
     | grep -qvE '"(BURAYA_|YOUR_|CHANGE)'; then
  fail "a real-looking Wi-Fi password is in the staged diff."
fi

# --- 3. gitleaks, if it is installed ------------------------------------
if command -v gitleaks > /dev/null 2>&1; then
  gitleaks protect --staged --redact --config .gitleaks.toml --no-banner \
    || fail "gitleaks flagged the staged changes (see above)."
fi

exit 0
HOOK_EOF

chmod +x "$HOOK"

echo "Installed $HOOK"
echo ""
echo "It blocks a commit that stages config.h or a real-looking credential."
echo ""
if command -v gitleaks > /dev/null 2>&1; then
  echo "gitleaks found - the hook will also run a full staged scan."
else
  echo "gitleaks not found (optional). The built-in checks still run."
  echo "For deeper scanning: https://github.com/gitleaks/gitleaks/releases"
fi
