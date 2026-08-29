# GitHub repository hardening checklist

Everything in this repo that *can* be automated already is — CI compiles every
sketch, gitleaks scans every push, a pre-commit hook guards the local side.

What follows is the part that **cannot** live in a file: repository settings you
must click through in the GitHub web UI. Work top to bottom; it takes about ten
minutes.

---

## 0. Before the first push

- [ ] `git check-ignore -v SpotifyDeskController/config.h` prints a match
- [ ] `git status --porcelain` does not list `config.h`
- [ ] `sh tools/install-hooks.sh` has been run
- [ ] Repository name and description set; topics added
      (`esp32`, `esp32-s3`, `spotify`, `spotify-api`, `oled`, `ssd1306`,
      `arduino`, `iot`, `diy`)

> **Note on git history:** this project's history starts clean — the repository
> was initialised *after* `config.h` was already gitignored, so no credential
> ever entered the object database. There is nothing to rewrite with
> `git-filter-repo`. If that ever changes, see [Appendix A](#appendix-a).

---

## 1. Security automation

*Settings → Code security*

- [ ] **Secret scanning** → Enable
- [ ] **Push protection** → Enable
      Blocks a push containing a recognised credential *at the server*, before
      it lands. This is gate 3 and the only one that survives a contributor who
      skipped the local hook.
- [ ] **Private vulnerability reporting** → Enable
      Required for the flow `SECURITY.md` promises. Without it, researchers have
      nowhere private to go and will file publicly.
- [ ] **Dependabot alerts** → Enable
- [ ] **Dependabot security updates** → Enable
      (`.github/dependabot.yml` already handles version updates for Actions.)
- [ ] **CodeQL** → skip. It has no C++/Arduino analyser that understands this
      toolchain; enabling it produces noise, not signal.

## 2. Branch protection

*Settings → Rules → Rulesets → New branch ruleset*

Name it `main protection`, target `main`, enforcement **Active**.

- [ ] **Restrict deletions**
- [ ] **Block force pushes**
      Non-negotiable. A force push to `main` destroys history for everyone who
      has cloned, and is the single most common way an automated agent wrecks a
      repository.
- [ ] **Require a pull request before merging**
  - [ ] Required approvals: **1**
        *(Solo maintainer: leave this at 0, or enable it and use the "bypass"
        list for yourself. A rule you route around daily teaches you to ignore
        rules — pick one and mean it.)*
  - [ ] Dismiss stale approvals when new commits are pushed
  - [ ] Require conversation resolution before merging
- [ ] **Require status checks to pass**
  - [ ] `Compile sketches`
  - [ ] `Secret scan`
  - [ ] `Repo hygiene`
  - [ ] Require branches to be up to date before merging
- [ ] **Require linear history** — keeps `git log` readable on a small project

## 3. Actions permissions

*Settings → Actions → General*

- [ ] Actions permissions → **Allow <you>, and select non-<you> actions**
      Then allow: `actions/*`, `arduino/*`, `gitleaks/*`
- [ ] Workflow permissions → **Read repository contents permission**
      (`ci.yml` already declares `permissions: contents: read` — this makes it
      the account-wide default too, so a future workflow cannot quietly grant
      itself write access.)
- [ ] Uncheck **Allow GitHub Actions to create and approve pull requests**
- [ ] Fork pull request workflows → **Require approval for all outside
      collaborators**
      Otherwise a stranger's first PR runs arbitrary CI code against your repo.

## 4. General settings

*Settings → General*

- [ ] Features: disable **Wikis** and **Projects** (unused; unused surfaces are
      spam magnets on public repos)
- [ ] Keep **Issues** and **Discussions** — Discussions absorbs "how do I wire
      this" traffic that would otherwise clog Issues
- [ ] Pull requests → **Allow squash merging** only; uncheck merge commits and
      rebase merging
- [ ] **Automatically delete head branches** after merge

## 5. Release hygiene

- [ ] Tag the first working build: `git tag -a v1.0.0 -m "First working build"`
- [ ] *Releases → Draft a new release* → generate notes from `CHANGELOG.md`
- [ ] Attach nothing. Do **not** upload a prebuilt `.bin` — it would embed
      whichever `config.h` was present at build time. This project ships source only.

## 6. Post-publish, within the first hour

- [ ] Clone the public repo to a **fresh empty directory** and confirm:
      `config.h` is absent, `config.example.h` is present, CI is green
- [ ] Search your own repo on GitHub for `client_secret`, `refresh_token`,
      and your Wi-Fi SSID. Zero results expected.
- [ ] Confirm the Security tab shows *"Private vulnerability reporting: Enabled"*

---

## Appendix A

### If a credential ever does reach a commit

Order matters. **Rotate first, scrub second** — the reverse order leaves a live
credential exposed for the length of the cleanup.

1. **Revoke immediately.** Spotify dashboard → app → *Rotate secret*. Then
   <https://www.spotify.com/account/apps/> → remove the app's access. Change the
   Wi-Fi password if that leaked. Assume anything pushed to a public repo was
   scraped within seconds — public GitHub is continuously mined for credentials.
2. **Re-run** `python tools/get_refresh_token.py` and update local `config.h`.
3. **Then** rewrite history. Work on a mirror clone, never your working copy:

   ```bash
   pip install git-filter-repo
   git clone --mirror https://github.com/<you>/<repo>.git repo-mirror
   cd repo-mirror

   # See what is actually in there first.
   git filter-repo --analyze
   cat .git/filter-repo/analysis/path-all-sizes.txt

   # Drop the file from every commit that ever contained it.
   git filter-repo --invert-paths --path SpotifyDeskController/config.h

   # Unlink the orphaned objects and reclaim the space.
   git reflog expire --expire=now --all
   git gc --prune=now --aggressive

   git push --force
   ```

4. **Afterwards:** every commit SHA changes. Open PRs, tags, and signatures
   against the old history break, and every collaborator must re-clone —
   `git pull` will not recover. Tell them before you push.
5. GitHub caches unreachable objects. Open a support ticket asking them to purge
   the cached views, or the blob stays reachable by direct SHA URL.

### Why this repo does not need step 3

`config.h` was gitignored before `git init` ran. Verify for yourself at any time:

```bash
git log --all --full-history -- SpotifyDeskController/config.h
```

Empty output means the file never existed in history, and the whole appendix
stays theoretical.
