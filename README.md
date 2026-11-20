# Native Linux Jellyfin Client

**GTK 3** + **libmpv** desktop client for [Jellyfin](https://jellyfin.org).

Browse libraries with a lazy portrait-card grid, drill into series → season → episode, resume playback, and watch with seek, pause, audio/subtitle selection, quality limits, and fullscreen — all while reporting progress back to your server.

| | |
|---|---|
| **Version** | [`VERSION`](VERSION) (currently `0.1.0`) |
| **License** | [MIT](LICENSE) |
| **Language** | C++20 |
| **UI** | gtkmm-3.0 |
| **Playback** | libmpv (X11 embed) |

Live TV is intentionally not supported.

---

## Quick start (setup → build → run)

Copy each block into a terminal from the repository root.

### 1. Install dependencies (Debian / Ubuntu)

```bash
sudo apt update
sudo apt install cmake g++ pkg-config libgtkmm-3.0-dev libmpv-dev \
  libcurl4-openssl-dev nlohmann-json3-dev libglib2.0-dev libx11-dev \
  xvfb
```

**Other distros:** install equivalents of CMake (≥ 3.16), a C++20 compiler, gtkmm-3.0, libmpv, libcurl, nlohmann_json, GLib, and X11.

**Also need:** Linux with X11 (or Wayland — see step 3), and a reachable Jellyfin server.

### 2. Configure and build

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

The app binary is `build/jellyfin-cpp`.

Optional — install into `~/.local` (binary, icons, `.desktop` file):

```bash
cmake --install build --prefix ~/.local
```

### 3. Run

Prefer the helper script (forces X11 so libmpv can embed the video surface):

```bash
./run.sh
```

Or run the binary directly:

```bash
GDK_BACKEND=x11 ./build/jellyfin-cpp
```

### 4. Connect to your server

1. In the app, open **Server → Connect / Change server…**
2. Enter your Jellyfin URL (e.g. `http://192.168.1.10:8096`), or use **Discover** on the LAN
3. Sign in with username and password

Later launches restore the saved session automatically (password is never stored on disk).

### Rebuild after code changes

```bash
cmake --build build -j"$(nproc)"
./run.sh
```

### Optional — run tests

Unit + UI (no server credentials required):

```bash
./scripts/run_tests.sh
```

Live integration tests need a local `.env` (gitignored). See [Tests](#tests).

---

## Features

- **Connect** — LAN discovery (UDP port 7359) or manual server URL; username/password login
- **Session restore** — server URL + access token + device id under XDG config (password never stored)
- **Home** — Continue Watching + Latest Media
- **Libraries** — dynamic nav from server views (Movies, Shows, Collections, …); Live TV filtered out
- **Lazy card grid** — viewport virtualization, primary-image memory/disk cache, “Image not found” placeholders
- **Detail** — poster, overview, Play; seasons/episodes/collections use the same card grid as libraries
- **Back stack** — Series → Season → Episode navigation with Back restoring prior frames
- **Playback** — embedded libmpv; seek bar, volume, mute, OSC toggle, fullscreen, cursor autohide
- **Tracks** — audio and Jellyfin soft-subtitle streams from the Playback menu
- **Quality** — Auto (Direct Play) or capped bitrates (may force server transcode)
- **Progress** — Playing / Progress / Stopped session reports to Jellyfin
- **Logging** — structured file log; **Help → Open log file…**; optional Debug Mode overlays

---

## Build artifacts

| Path | Description |
|------|-------------|
| `build/jellyfin-cpp` | Application binary |
| `build/jellyfin_unit_tests` | Offline unit tests |
| `build/jellyfin_ui_tests` | Headless GTK layout tests |
| `build/jellyfin_integration_tests` | Live-server tests |
| `build/compile_commands.json` | For IDE / clangd |

---

## Usage overview

| Area | Behavior |
|------|----------|
| **Nav** | Home + one button per library view; search box filters the server |
| **Library** | Portrait cards; click opens detail (or a folder as another library page) |
| **Detail** | Back, poster, Play (movies/episodes), child card grid for seasons/episodes |
| **Player** | Video + playback bar; leaving the page stops playback |
| **Menus** | Server, Playback (volume/mute/OSC/fullscreen/audio/subs/quality), Developer, Help |

### Keyboard (player-focused)

| Key | Action |
|-----|--------|
| Space | Play / Pause |
| ← / → | Seek ±10s |
| `+` / `-` | Volume |
| `m` | Mute |
| `f` | Fullscreen |
| Esc | Exit fullscreen |

### Menus

| Menu | Items |
|------|--------|
| **Server** | Connect / Change server…, Disconnect |
| **Playback** | Volume, Mute, OSC, Fullscreen, Audio, Subtitles, Quality |
| **Developer** | Debug Mode (DEBUG logs + UI id overlays) |
| **Help** | Open log file…, About |

---

## Architecture

MVP-style split:

```
┌─────────────────────────────────────────────────────────┐
│  view/          GTK widgets (MainWindow, LibraryView,   │
│                 DetailView, PlaybackBar, dialogs)       │
├─────────────────────────────────────────────────────────┤
│  presenter/     MainPresenter — navigation, auth,       │
│                 playback orchestration, session reports │
├─────────────────────────────────────────────────────────┤
│  jellyfin/      REST Client, auth header, JSON parse    │
│  discovery/     LAN UDP discovery                       │
│  model/         settings + session persistence          │
│  infra/         paths, logging, ImageLoader, MpvPlayer, │
│                 theme, icons, UiDebug                   │
└─────────────────────────────────────────────────────────┘
```

Notable design choices:

- **Async I/O** — Jellyfin HTTP and image downloads run off the UI thread; results marshal back with `Glib::signal_idle`.
- **Lazy library grid** — only viewport + overscan rows exist as widgets; cards are pooled and rebound.
- **mpv worker thread** — all `mpv_*` calls go through one worker to avoid multi-thread client races.
- **Detail stack** — opening a season/episode can push the current detail frame so Back restores children + heading.

---

## Project layout

```
├── CMakeLists.txt
├── VERSION                 # Semver consumed by CMake / About
├── LICENSE
├── README.md
├── run.sh                  # Launch with GDK_BACKEND=x11
├── scripts/run_tests.sh
├── data/
│   ├── icons/              # App icons (PNG)
│   └── jellyfin-cpp.desktop.in
├── src/
│   ├── main.cpp            # Entry, locale, logging
│   ├── app.*               # Gtk::Application
│   ├── presenter/          # MainPresenter
│   ├── view/               # GTK UI
│   ├── jellyfin/           # Client, auth, models, parse
│   ├── discovery/          # LanDiscovery
│   ├── model/              # Settings, session, quality presets
│   └── infra/              # Paths, logging, mpv, images, theme, …
└── tests/
    ├── test_core.cpp       # Parse, quality, paths, …
    ├── test_logging.cpp
    ├── test_ui_library.cpp # Lazy grid / scroll
    ├── test_integration.cpp
    └── test_helpers.hpp
```

Public headers carry `@file` documentation describing each module’s role.

---

## Data locations (XDG)

| What | Path |
|------|------|
| Session (URL, user, token, device) | `~/.config/jellyfin-cpp/session.json` |
| Settings (volume, OSC, quality) | `~/.config/jellyfin-cpp/settings.json` |
| App log | `~/.local/state/jellyfin-cpp/app.log` |
| Image cache | `~/.cache/jellyfin-cpp/images/` |

Override bases with `XDG_CONFIG_HOME`, `XDG_STATE_HOME`, and `XDG_CACHE_HOME` as usual.

---

## Logging

Structured lines append to the app log. Open them from the UI via **Help → Open log file…**.

Example:

```text
2026-11-20 10:44:30.276 INFO nav open_item id=… name="Season 1" type=Season @main_presenter.cpp:547
```

Format: `TIMESTAMP LEVEL component event key=value … @file:line`

| Knob | Effect |
|------|--------|
| `JF_LOG_LEVEL=debug` | Include `DEBUG` events |
| **Developer → Debug Mode** | Enables `DEBUG` and paints widget id badges |
| `WARNING` / `ERROR` | Also written to stderr |

---

## Tests

### Unit + UI (no credentials)

```bash
./scripts/run_tests.sh
```

Or run labels separately after a build:

```bash
ctest --test-dir build -L unit --output-on-failure
ctest --test-dir build -L ui --output-on-failure
```

| Label | Binary | What |
|-------|--------|------|
| `unit` | `jellyfin_unit_tests` | Offline parse, quality, logging, paths |
| `ui` | `jellyfin_ui_tests` | Headless GTK library layout (uses `xvfb-run` when available) |
| `integration` | `jellyfin_integration_tests` | Live Jellyfin auth, views, seasons, streams |

### Integration (live server)

Credentials are **not** stored in git.

```bash
cp .env.example .env
# Edit .env and set JELLYFIN_TEST_URL, JELLYFIN_TEST_USER, JELLYFIN_TEST_PASSWORD
./scripts/run_tests.sh
```

Or export once in the shell:

```bash
export JELLYFIN_TEST_URL='http://127.0.0.1:8096'
export JELLYFIN_TEST_USER='youruser'
export JELLYFIN_TEST_PASSWORD='yourpassword'
ctest --test-dir build -L integration --output-on-failure
```

Skip live tests entirely:

```bash
export JELLYFIN_SKIP_INTEGRATION=1
./scripts/run_tests.sh
```

Tests also skip when credentials are missing or the server is unreachable. Session tokens, settings, and logs live under XDG paths and are covered by [`.gitignore`](.gitignore).

---

## Troubleshooting

| Symptom | What to try |
|---------|-------------|
| Black / empty video | Run with `GDK_BACKEND=x11` (`./run.sh`) |
| Connect fails | Check URL (`http://host:8096`), credentials, firewall |
| No posters | Server may lack primary images — placeholders appear; check log for image fetch errors |
| Playback won’t start | Quality too low for Direct Play? Try **Auto**; inspect log around `play_item` / `PlaybackInfo` |
| Stale login | **Server → Disconnect**, then Connect again |
| Need diagnostics | **Help → Open log file…** or `JF_LOG_LEVEL=debug` |

---

## Contributing / development notes

- Prefer documenting public APIs in headers (`@file` + method notes).
- UI widgets that agents or tests refer to should be tagged with `UiDebug::tag(...)`.
- **Never commit** logs (`*.log`), `session.json`, `settings.json`, `.env`, tokens, or keys — see `.gitignore`.
- Keep library cards portrait (`constants::kLibraryPosterWidth` × `kLibraryPosterHeight`).

---

## License

[MIT](LICENSE) — Copyright (c) 2026.
