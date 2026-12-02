# FAUP: notes for Claude

This repo is the live update system for Frutiger Astro. Every installed copy reads its channel's JSON on `main` and installs the EXE it points to, so a mistake here reaches every user.

- To publish anything, follow **README.md → "Publishing as Claude (or any AI agent)"** step by step, including the checks.
- Two channels: `faup.py beta <ver> "note"` (your test build, Astro Beta) and `faup.py promote <ver> "note"` (production, Frutiger Astro). Usually beta first, then promote. Verify with `python3 faup.py check` / `check --beta` plus the `curl` in step 6.
- `updRepo` in `src/FrutigerMacro.c` must stay `L"binjin-maker/FAUP"`.
- Never force-push, rewrite history, reuse or lower a version (per channel), or point `url` at `main`.
- `src/` is public. The access code lives only as a SHA-256 hash — never commit the plaintext code. Ask Binjin before committing anything else that shouldn't be public.
- Activation: the owner master code (the SHA-256 above) still activates offline. Buyers use **one-time keys** redeemed against Frutiger Servers at `/activate?key=&id=` — the server marks each key spent and it is **dead on first use** (reinstall needs a new key). Keys live only in the server's `.dat`/`keys.txt` (never in the repo). Internet buyers need `[Servers] Url=` pointed at a reachable Servers endpoint, or activation can't reach the server. Keep `/activate` the only key path; never bake plaintext keys into `src/`.
- The only destructive behaviour is the app's **local** three-wrong-codes self-delete of its own exe. There is no remote terminate and must never be one.
- Frutiger Servers may push **display-only announcements**: plain text the user sees and dismisses. The client only ever *renders* server content as a banner — it must never execute it, act on it, change settings from it, or treat it as a command. No remote destructive or control action, ever.
- Telemetry is install-id + version + heartbeat/event only (`beat()`): events are launch, activate, ping, working (a macro/instruct is running — state only, never its content), and offline (sent on close). Ping is every 10s. It is ON by default: a copy finds the server by UDP LAN discovery (broadcast "FRUTIGER-DISCOVER" to :8788; Servers binds 0.0.0.0 and replies), falling back to the baked `DEFAULT_SERVERS_URL` (localhost). ini `[Servers] Url=` overrides both (use it for internet copies pointed at a public endpoint/tunnel). Beta (`ASTRO_BETA`) sends nothing. The install id is a random opaque value, not tied to identity. Never add collection of user files, Instruct text, or PC data — the heartbeat payload stays id+app+version+event.
- Release notes are shown to users in *What's new*. Keep them short and leave out repo names.
- Send EXEs to Binjin as `.ex_` files (browsers block `.exe` downloads).
