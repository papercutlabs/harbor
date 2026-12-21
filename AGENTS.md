# Harbor: what it is for and how to change it

Facts below were read from this repository at main `eb6accc2` (Harbor 0.1.43), the commit before this file was added. A fresh agent ran its build, `ctest` and eleven lanes again at `35862b38` on 7 Dec with the same results. Anything marked "not verified" was not confirmed. Commands marked "not run" were not run. The README holds the detail of each feature; this file does not repeat it.

## 1. What Harbor is for

1. Harbor is a keyboard-first Telegram terminal interface, built on nchat and TDLib (Telegram's own client library). It runs in a narrow terminal pane, so a principal can read and answer Telegram conversations without leaving their terminal workspace.
2. Its users are PcL's principals, Teren and Amelia. Teren uses it to talk with Doug, Teren's door. It is the Telegram part of Duet, PcL's one interaction surface for principals (Linear PCL-1930). Harbor's own issues include PCL-1312 (rich messages and actions) and PCL-1368 (message spacing).
3. `JOBS.md` is the list of jobs Harbor must do, each with the principal's message that asked for it. Read it before changing behaviour.
4. Harbor is a fork of nchat (https://github.com/d99kris/nchat) and keeps its history. It builds as its own executable, `harbor`, with its own account directory (`~/.config/harbor`), so stock nchat is untouched.

## 2. Parts and where they live

1. PcL's code is `src/harbor/` (the interface, shared session, Desk and Duet hooks, media, `input/` Go key decoder), `tests/harbor/` (checks), `doc/harbor*.md` (interaction guide, session design, per-release notes, `duet-picker.md`), `plans/`, `.hive/test-suites.json` (the check declaration read by PcL's CI tooling), `utils/build-harbor` and `utils/dist/*harbor*` (build and package scripts), and the Harbor jobs in `.github/workflows/`.
2. Upstream nchat code is `src/*.cpp` (nchat's own interface, not Harbor), `lib/` (`tgchat` is the Telegram backend Harbor uses; `lib/tgchat/ext/td` is TDLib; `wmchat`, `sgchat`, `duchat` are the WhatsApp, Signal and Discord backends, which Harbor builds switch off), `themes/`, `make.sh`, and the upstream documents in `doc/` (`SCOPE.md`, `CONTRIBUTING.md`, `nchat-upstream-readme.md`).
3. Harbor also changes some upstream files, for example `lib/tgchat` and `lib/ncutil` (the producer and cache checks cover them). Prefer a change in `src/harbor/`.
4. How upstream changes are taken in: the history holds a merge commit "Merge with upstream" (`0385907b`), and no written procedure or schedule was found. Not verified.
5. `.github/CODEOWNERS`, `.github/CONTRIBUTING.md` and `pull_request_template.md` are nchat's, and ask for upstream's maintainer and process. They do not describe how PcL changes Harbor.

## 3. Build and test

Measured on the Studio (Apple silicon, 28 cores, load average 28 to 45 from other work), at `eb6accc2`.

1. Needs: cmake, Go (1.26 or later), ffmpeg, Python 3, and nchat's build dependencies (`doc/nchat-upstream-readme.md`). TDLib is vendored in `lib/tgchat/ext/td` and compiles with the build. The repository has no switch to use a prebuilt TDLib, so the cold build compiles it.
2. Build, as `utils/build-harbor` does it, but into the clone only. Run `utils/build-harbor` itself only when you mean to replace the managed `~/.local/bin/harbor` launcher, because it does.
   `cmake -S . -B build-harbor -DHAS_HARBOR=ON -DHAS_TELEGRAM=ON -DHAS_WHATSAPP=OFF -DHAS_SIGNAL=OFF -DHAS_DUMMY=OFF -DHAS_COREDUMP=OFF`
   `cmake --build build-harbor -j 6`
   Proved: configure 37 s, build 4 min 7 s cold, `build-harbor` 286 MB. `build-harbor/bin/harbor --version` printed `Harbor 0.1.43`. `build-harbor/` is git-ignored.
3. Python checks: `python3 -m venv .venv && .venv/bin/pip install -r tests/harbor/requirements.txt`. Proved, 5 s.
4. C++ unit tests: `cd build-harbor && ctest`. Proved: 17 of 17 passed, 4 s.
5. Offline checks, the full run: `env -u TMUX -u TMUX_PANE HOME="$(mktemp -d)" HARBOR_CHECK_PYTHON=$PWD/.venv/bin/python HARBOR_BUILD_DIR=$PWD/build-harbor python3 tests/harbor/run_checks.py`. It runs the 51 lanes named in `tests/harbor/check_inventory.json` in order and stops at the first failure. Proved at `f4d6a40b` in a fresh clone: all 51 passed in 10 minutes, at a load average of about 60. A failure is a fault to find, in the change or in the check; running it again to get a pass hides it. While you work, run the lanes your change touches, one at a time: put `HARBOR_CHECK_LANE=typing` in front of the same command (item 7 of section 5 says how CI chooses them).
6. Seconds each lane took, where 0 is under one second: typing 42, static 0, format 0, producer 0, cache 1, media 1, session 1, multiwindow 62, command_keys 33, popup_hierarchy 3, input_decoding 8, native_smoke 13, formatting 2, right_click 3, restart_position 1, draft_scroll 2, send_replacement 1, rich 60, selection 4, desk 43, topics 5, word_navigation 48, reply_preview 8, list_spacing 2, chat_chrome 19, line_delete 4, operational_trace 2, warm_handoff 30, initial_route 37, ui_control 41, wheel_burst 2, appearance 15, message_click 12, restart_all 14, input_latency 1, composer_wheel 7, ui_identity 4, shell_copy 3, restart_generation 3, preview_guard 7, reply_click 34, reply_spacing 9, reply_display 25, draft_restore 1, composer_edit 1, telegram_links 3, duet_picker 4, draft_attachments 2, duet_draft_order 1, duet_slot_state 0, inline_buttons 0.
7. How a check waits (`tests/harbor/native_smoke.py`). The host is often loaded, and Harbor or the check can stand still for seconds. Fixed pauses and one look at the screen made good runs fail at random until PCL-2124.
   1. `Terminal.send` and `resize` return when Harbor has handled the input, the open chat's messages are in and the frame is drawn. Harbor says so itself through marks it writes only when `HARBOR_TEST_MARKS` is set, and the terminal never stops reading inside a frame.
   2. Anything that arrives later (a history, a picture, a delivered message, an opened file) needs its own wait: `expect`, `wait_for`, `pictures`, `delivered`. A copy uses `expect_copy`, which reads the clipboard itself. Harbor's saved state is read with `saved_state`.
   3. A live incoming message comes from `incoming_on_release`, so it arrives when the check is ready for it.
   4. A pause (`pump`) is only for showing that something does not happen.
   5. A wait's limit, `LIMIT`, only bounds a failure. Give a shorter one only where the time itself is what the check proves, and say so there.
   6. `close` waits for the session backend too. A check that starts Harbor any other way waits for its backend before it deletes the folder (`initial_route_smoke.py` shows how).
   7. macOS checks a newly written program the first time it runs, for up to 5 s on a busy host. When Harbor gives such a program a short limit, the check runs it once first (`telegram_link_click_smoke.py`).
   8. CI runs only the scripts in `tests/harbor/smoke_scripts.txt`. These lanes have a script that is not among them, so only a run here checks them: multiwindow, native_smoke, formatting, right_click, restart_position, draft_scroll, send_replacement, rich, selection, desk, topics, reply_preview, list_spacing, chat_chrome, line_delete, operational_trace, initial_route, ui_control, composer_wheel.
8. Not run: `utils/build-harbor` itself, `utils/dist/build-harbor-macos.sh` (the release bundle build), `make.sh`, the Linux build, and the `HARBOR_COMMAND_MENU_AUDIO` check.
9. Run Harbor only with `harbor --demo` (offline, own config directory). All smoke scripts do this and send no Telegram message.
10. What CI runs on a pull request (`.github/workflows/`):
    1. `macOS` and `Linux`: skipped when only `doc/**` or `*.md` changed. Each runs `tests/harbor/select_checks.py`, builds with `./make.sh deps doc install -y` (this default build includes WhatsApp), runs `ctest` when a native test or anything built into the binary changed, then runs the selected smoke scripts side by side. A change confined to test files runs only the scripts that import them; a change to anything else runs all of `tests/harbor/smoke_scripts.txt`.
    2. `Selector trace`: runs on pushes to main and on changes to the selector files. It runs every smoke script under a tracer and fails when `select_checks.py` would skip a script that opens a changed file (PCL-1648).
    3. `Harbor macOS bundle`: runs on pull requests that touch `harbor-release.yml`, `utils/dist/*harbor*` or `tests/harbor/package_test.py`, on manual dispatch (a dry run) and on a `harbor-*` tag (publishes).
    4. `CodeQL` ran on pull request #95. Its configuration is not in the repository. Not verified.
    5. `release.yml` and `cleanup.yml` are nchat's release and artifact-cleanup workflows. Harbor's release path is the bundle workflow above.
    6. Main requires no check to merge (read 21 Dec: no branch protection, and the organisation's rules stop only deletion and force pushes).
    7. A pull request can show no failed check because none ran. On 21 Dec GitHub started no workflow here for hours, while the settings said Actions was on (PCL-2401). Look with `gh pr checks <number>`: when `macOS` and `Linux` are not listed, the full run in item 5 is the only check the change has had, and nothing has built it on Linux.
11. A new smoke script goes in `tests/harbor/smoke_scripts.txt` and `tests/harbor/check_inventory.json`. Not verified: that nothing else lists scripts.

## 4. How a change reaches the principal

1. A change is a pull request to `papercutlabs/harbor`, titled with what it does and the Linear issue, for example "Harbor 0.1.43: ... (PCL-1930)". It is merged as a merge commit by the `pcl-hive-worker` app after its checks pass. Open pull request #95 (PCL-2080) is an example of the description style: what changes, then measured proof.
2. A change that alters what a running window and its backend exchange raises `Version()` in `src/harbor/update.h`, adds a release note `doc/harbor-<version>.md` when there is one to give, and extends the accepted client and backend pairs in `src/harbor/session.cpp`, `tests/harbor/session_check_smoke.py` and the README's list. Versions normally must match exactly, so an unlisted pair breaks windows that stay open across an update. This is read from #94 and #95; no document states it as a rule.
3. Duet Workspace (`papercutlabs/duet-workspace`, PCL-1930) carries Harbor inside its app as `Contents/Resources/harbor-runtime`, and starts `harbor-runtime/bin/harbor` from `DuetSelectorView.swift`. A Duet release stages a Harbor runtime directory into the app with `scripts/duet-workspace-trial/stage-mac-app.sh`, then signs it. The release record for Duet build 157317 shows Harbor main `eb6accc2` (0.1.43) built locally from a clone, packaged that way. A Harbor merge therefore reaches the principal only when a Duet release is built from it. Merging is not delivery.
4. The `Harbor macOS bundle` workflow produces a separate arm64 bundle for Office, the `office` CLI and Desk in `papercutlabs/mac-mini-client`. Office installs the bundle pinned by its `office/harbor-release.json` (read the current pin there), and the pin is changed there by its own pull request only after the `harbor-*` tag release exists. So a Harbor change reaches Office's users only through a tag release and a pin change.
5. For Duet's side of a release (build, signing, update feed), read PCL-1930 and the Duet repository's own guidance. Not repeated here.
6. A change to what Harbor and Duet exchange (environment values such as `DUET_SETTINGS_DOMAIN`, the picker JSON in `doc/duet-picker.md`, `HARBOR_DESK_*` files) needs the matching Duet change, as #95 does. The Duet side is a separate pull request.

## 5. Rules a change must keep

1. **Keep every job in `JOBS.md` true.** Each job is a principal's accepted request. A new accepted behaviour adds a job with its source (issue and Telegram message). Examples a change must not break: Option-/ or Ctrl+O opens Commands from any draft while a plain `/` stays draft text; no permanent new chrome; drafts, reply or edit context and reading position survive a visit to a Desk view; a late reply never applies to another chat.
2. **Never test against a principal's Telegram.** Checks use `--demo`. A test that needs live Telegram uses PcL's Telegram test account (`dorm1`), never a signed-in principal profile such as `~/.config/harbor` or Duet's `~/.duet-trial/harbor-live`, and never copies one. Reason: a test could send or read a principal's real messages. The README states the checks send no Telegram messages.
3. **Keep upstream's licence notices.** `LICENSE` (MIT, Kristofer Berggren) must stay, and its notice must travel with every copy. `LICENSE.AGPL-3.0` and `LICENSE.GPL-3.0` apply to binaries built with Signal (AGPL) or WhatsApp (GPL) included. The Harbor build switches both off. Do not turn either on in a Harbor build without re-reading `CMakeLists.txt` around the licence template selection. Reason: the licence of a binary follows what is linked.
4. **A packaged bundle carries its notices and source.** `utils/dist/package-harbor.py` requires `LICENSE`, `THIRD_PARTY_LICENSES`, the ffmpeg source archive and its LGPL text, and `utils/dist/build-harbor-macos.sh` builds the bundle's ffmpeg from them. Do not drop these to shrink a bundle. Reason: bundled ffmpeg is LGPL, which requires the source offer.
5. **Telegram API identity.** `lib/tgchat/src/tgchat.cpp` falls back to nchat's built-in Telegram API id and hash when `TG_APIID` and `TG_APIHASH` are not set. `doc/SCOPE.md` says a fork that distributes binaries should use its own, because upstream's registration can be rate-limited or banned. Whether Duet sets its own is not verified.
6. **Smoke scripts wait on the screen, never a fixed pause.** Merged PCL-1648 pull requests (#72, #81, #83, #89, #91) replaced blind pauses with waits on Harbor's repaint or the expected screen state, because fixed pauses made scripts slow or flaky on loaded hosts.
7. **Checks are chosen by touched files.** Files outside `tests/harbor/` are built into the binary, so they run every script. If a new script opens a repository file the selector does not know, `Selector trace` fails (PCL-1648).
8. **Keep `harbor --check-session`, the session socket and the state files compatible.** Office and Duet call `--check-session` before laying out a terminal; it must create nothing and send no request. State files keep their names (`harbor-state`, `harbor-state.N`, `harbor-state.surface-<id>`). Reason, from `doc/harbor-session.md` and the README: windows and their drafts stay open across updates, so a new release reads what an older window saved.
9. **Operational journal and logs record no message text.** Keystrokes, draft or message text, clipboard and search contents stay out of it (README, "Operational observations"). The README states this as the journal's contract.
10. **Upstream scope.** `doc/SCOPE.md` limits what upstream nchat accepts. It binds changes sent to upstream, not changes to this fork.

## Owner

Owner: the Desk lead (`kleya-hive-lead-pcl-550-desk`), recorded in GitHub's `owner` property. Anyone may change Harbor; owning gates no change. Every merge into main is recorded as one line in the description of Linear issue PCL-2101 by whoever merges it: what it changed, and the pull request.
