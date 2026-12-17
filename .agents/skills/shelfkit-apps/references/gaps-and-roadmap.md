# Gaps, roadmap and pain points

## The planned roadmap (from `Documentation/plans/2026-11-11-inkservices.md`)

| # | Chunk | Status |
|---|---|---|
| 1 | SDK and host core (InkApp, AppHost, per-app DB, duplicate and burst suppression, render CLI) | done |
| 2 | Apps tab (list, bind/unbind, config form, preview, Refresh now, data viewer, log) | done |
| 3 | Phone pages `/tag/<ID>` (forms, on_open, reverse-proxy friendly) | done |
| 4 | NFC link on the tag: the server writes `<address>/tag/<ID>` over the radio (Fleet inspector "Write NFC link", the bulk bar, the app page's "Write to the tag"); firmware 1.1.0-54 | done (differently: server-written, not phone-written) |
| 5 | Timers (`@app.every`) and the reference apps pill and weather | done |
| 6 | **Development mode**: a setting that shows a Dev tab. New app from a template, code editor, virtual tag (preview plus the phone page in a frame), reload, exceptions and log, stats (renders, pushes, skipped duplicates, errors), version history. | done as the **Develop** screen (always shown; versions are checkpoints, not git), except stats |
| 7 | **Install from git and isolation**: "Install from GitHub URL" (`git clone --depth 1` into `inkapps/`), manifest check, installed **disabled**. One subprocess per app (JSON lines over stdin/stdout). Update and remove | install, update and remove done 2026-12-17; **isolation not started** |
| 8 | **AI safety review** before enabling an installed app: send the source to Claude and show the report. Advisory only. API key in settings | not started |
| 9 | **AI layout chat**, then a backend agent, in the Dev tab: describe, render, accept or revert through chunk 6's versions | done: the Develop screen's agent writes layouts and Python |

InkLayout leftover: the `pixel` font and checked sizes per font.

## Gaps observed in today's UI and backend

App management:
- **An installed app is not isolated.** Once enabled it runs inside the server process with all its rights. There is no safety review either (chunk 8).
- **There is little app metadata:** no version, author or permissions (for example "fetches from api.open-meteo.com"). The app page does show the link an installed app came from.
- **There are no fleet-level views.** Which app runs on which tag is visible only per app; the Fleet screen doesn't show it. You can't bind one app to several tags at once, even though Fleet has multi-select with Ctrl/Shift.
- **There is no location picker.** The weather app asks for latitude and longitude as numbers.
- **Timers are opaque.** There is no last run, next run, last error or "run now" for a single timer. *Refresh now* runs all of them.
- **There is little feedback on delivery.** "Last sent" is an age. The Fleet screen does say when a tag did not show the picture; the app page does not.
- **The log** is in memory (200 lines) and gone after a restart. It has no filter by tag or level.
- **Stored data is read-only JSON.** The app's own tables are row counts only. There is no editing, export, reset, or "forget this tag's data".

App development:
- **The playground is detached from apps.** It can load an app's layout but can't save it, and its data is hand-typed JSON. The Develop screen does both properly.
- **There are no stats**: render time, pushes versus skipped duplicates, error counts, battery cost per app.
- **There are no saved sample-data scenarios.** The virtual tag can pretend it is another time, but a set of test data can't be kept.
- **The agent's jobs and conversation are in memory** and gone after a restart.

## Ideas the existing code already makes cheap

- **Stats.** The host knows every render, push, identical skip and failure. Counting them is cheap.
- **Safety review.** The AI services and the install preview (which already has the source) both exist.

## Open questions for the user (don't assume answers)

- Is isolation (one subprocess per app) worth its complexity for a single-user home server?
- Is a phone-friendly admin UI wanted, or only desktop?
