# Agenda Arc (for Pebble watches)

This is a port of my watchface [Agenda Arc (Garmin)](https://github.com/matthewwardrop/agenda-arc-garmin), which in turn was a port from [Agenda Arc (Fitbit)](https://github.com/matthewwardrop/agenda-arc-fitbit)) to modern Pebble smartwatches (`emery`, `flint`, and `gabbro`).

This watchface reads upcoming calendar events directly from the Pebble mobile app's built-in `calendar/event` plugin ([Plugins (Preview)](https://developer.repebble.com/guides/plugins/) — see the [Pebble Plugins Preview guide](https://developer.repebble.com/guides/plugins/preview/)), so no separate OAuth login or `.ics` URL is required.

> **Note:** In the Pebble mobile app, make sure **Plugins** (`Settings → Plugins`, or `Settings → Debug → Show debug options → Use experimental plugins` on preview builds) and the **Calendar** & **Health** permissions for Agenda Arc are enabled.

> [!WARNING]
> This port was done (with some supervision) using an AI
> agent, and has yet to be fully reviewed.

## Features

- **Agenda Arc:** Displays upcoming events on a curved timeline arc, automatically splitting overlapping events into concentric bands and coloring each calendar deterministically.
- **Wrist-Flick Cycling:** Flick your wrist up/down (`AccelTapService`) to cycle through visible upcoming events (automatically resets to the current/next event after 60 seconds).
- **Heart Rate & Quiet Time:** Shows current heart rate (`HealthService`, where supported) and a top-left crescent moon indicator when Pebble Quiet Time is active.
- **Hourly & Sub-Hour Chimes:** Optional hourly beep and secondary 15- or 30-minute beep, each with configurable volume, pitch, beep count, duration, and quiet hours.

## Screenshots

| Emery (Pebble Time 2) | Flint (Pebble 2 Duo) | Gabbro (Pebble Round 2) |
| :---: | :---: | :---: |
| ![Emery](screenshots/emery_store.png) | ![Flint](screenshots/flint_store.png) | ![Gabbro](screenshots/gabbro_store.png) |

## Building & Installing

Requires Pebble SDK `4.44+` (`pebble-tool`):

```bash
pebble build
pebble install --emulator emery   # or flint / gabbro
pebble install --phone <PHONE_IP>
```
