# Jellyfin (C++)

Native GTK 3 + libmpv desktop client for [Jellyfin](https://jellyfin.org).
Browse libraries, resume playback, and play with seek, pause, audio/subtitle
tracks, quality selection, and fullscreen.

**Version:** see [`VERSION`](VERSION). Licensed under the [MIT License](LICENSE).

## Features

- LAN server discovery (UDP port 7359) and manual URL login
- Session restore (server URL + access token under XDG config)
- Home (Continue Watching + Latest) and dynamic library nav from server views
  (Movies, Shows, Collections, Concerts, … — Live TV excluded)
- Lazy library grid (viewport virtualization) with primary-image caching
- Detail drill-down (series → season → episode) with Back stack
- Embedded libmpv playback with seek bar, volume, mute, OSC, fullscreen
- Playback progress reported back to the Jellyfin server
- Structured app logging (`INFO` / `WARNING` / `ERROR` / `DEBUG`)

Live TV is intentionally not supported.

## Setup (Debian/Ubuntu)

```bash
sudo apt update
sudo apt install cmake g++ pkg-config libgtkmm-3.0-dev libmpv-dev \
  libcurl4-openssl-dev nlohmann-json3-dev libglib2.0-dev libx11-dev \
  xvfb
```

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Requires **C++20**.

## Run

```bash
./run.sh
```

`run.sh` forces `GDK_BACKEND=x11` so libmpv can embed into the video widget
(needed under Wayland).

## Tests

```bash
./scripts/run_tests.sh

# Or via ctest
ctest --test-dir build -L unit --output-on-failure
ctest --test-dir build -L ui --output-on-failure
ctest --test-dir build -L integration --output-on-failure
```

| Label | What |
|-------|------|
| `unit` | Offline core + logging tests |
| `ui` | Headless GTK layout tests (uses `xvfb-run` when available) |
| `integration` | Live Jellyfin server |

Integration defaults / overrides:

| Variable | Default |
|----------|---------|
| `JELLYFIN_TEST_URL` | `http://192.168.1.26:8096` |
| `JELLYFIN_TEST_USER` | `phone` |
| `JELLYFIN_TEST_PASSWORD` | `phone` |
| `JELLYFIN_SKIP_INTEGRATION` | unset (set to `1` to skip) |

## Logging

Structured lines go to:

`~/.local/state/jellyfin-cpp/app.log`

Example:

```text
2026-11-20 10:44:30.276 INFO nav open_item id=… name="Season 1" type=Season @main_presenter.cpp:547
```

| Knob | Effect |
|------|--------|
| `JF_LOG_LEVEL=debug` | Include `DEBUG` events |
| Developer → Debug Mode | Also enables `DEBUG` and UI id overlays |

`WARNING` / `ERROR` are mirrored to stderr.

## Where data is stored

| What | Path |
|------|------|
| Session (URL, user, token, device id) | `~/.config/jellyfin-cpp/session.json` |
| Settings (volume, OSC, quality) | `~/.config/jellyfin-cpp/settings.json` |
| App log | `~/.local/state/jellyfin-cpp/app.log` |
| Image cache | `~/.cache/jellyfin-cpp/images/` |

## Controls

| Action | UI / Keys |
|--------|-----------|
| Play / Pause | Playback bar / Space |
| Seek | Seek bar / ← → (±10s) |
| Volume | `+` `-` |
| Mute | `m` |
| Fullscreen | Fullscreen / `f` (Esc to exit) |
| Audio / Subs | Menus |
| Quality | **Quality** menu, or **Playback → Quality…** |

## Project layout

```
src/
  main.cpp app.*
  presenter/          MVP coordinator
  view/               GTK widgets
  jellyfin/           REST client, auth, parse
  discovery/          LAN UDP discovery
  model/              settings + session
  infra/              paths, logging, mpv, theme, images
tests/
data/icons/
scripts/run_tests.sh
```

## License

[MIT](LICENSE)
