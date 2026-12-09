# Helwan Software Store

**A fast, safe graphical package manager for Helwan Linux.**
Browse, search, inspect, install, remove and update software — with a preview
of exactly what will change *before* anything privileged runs.

Uses **pacman + libalpm** underneath (no custom package system). GTK3 UI,
English and Arabic (RTL) interface.

---

## Features

* Instant start: the package list loads in a background thread; the window is
  usable immediately. Sortable columns, multi-word search (`image editor`),
  category / repository / "updates only" filters, live "showing X of Y" count.
* **Preview before action**: install and remove show every package that will be
  added/removed, download size and disk usage (dry run via `pacman --print`,
  no root needed).
* **Protected packages**: kernel, glibc, pacman, systemd, bootloader and the
  Store itself cannot be removed from the GUI (also blocks removals that would
  drag them along). Extend the list in `/etc/hel-store/protected.conf`.
* **Partial-upgrade guard**: if system updates are pending, installing offers
  "Upgrade System First".
* Full package details: versions, repo, sizes, URL, licenses, dependencies,
  optional deps, required-by, provides, packager, build date, install reason.
* Real pacman output in a collapsible "Show details" pane, plus a persistent
  log at `~/.local/state/hel-store/operations.log` (rotated at 1 MiB).
* Update notifications through the tray; accurate without root when
  `pacman-contrib` (`checkupdates`) is installed.
* Detects `db.lck` and explains it instead of failing cryptically.
* Single instance: starting the Store again raises the running window.
* Arabic translation (`po/ar.po`) including correct Arabic plural forms.

## Operations

| Action | Command run (through `pkexec`) |
|---|---|
| Install | `pacman -S --needed --noconfirm --color=never <pkg>` |
| Remove | `pacman -Rs --noconfirm --color=never <pkg>` |
| Refresh | `pacman -Sy --noconfirm --color=never` |
| Upgrade | `pacman -Syu --noconfirm --color=never` |

pacman always runs with `LC_ALL=C` so progress parsing works in any language.
Previews run `pacman -S --needed -p --print-format %n` / `pacman -Rs -p ...`
unprivileged.

> **Note on "Refresh"**: `pacman -Sy` followed by installing a single package
> is the classic partial-upgrade trap on Arch. The Store therefore warns and
> offers to upgrade first. Prefer **Upgrade System**; the tray's update count
> does not need Refresh at all when `checkupdates` is available.

## Progress

The bar combines pacman's stage messages and its `(n/m) installing ...`
counters. It never goes backwards and only reaches 100 % when pacman exits
successfully. Download progress is coarse (pacman does not report a total).

## Categories

Whole-word matching on package name/description plus a curated list of
well-known applications. Libraries, language bindings, fonts, dictionaries and
locale packs are intentionally not placed in categories (they remain visible
under *All Categories*). Categories: Multimedia, Games, Development, System
Tools, Internet, Office, Graphics. The logic lives in `src/logic.c` and is
unit-tested.

## Requirements

`gtk3`, `pacman`, `polkit`, `libayatana-appindicator`.
Optional: `pacman-contrib` (accurate update check), `libnotify` (notifications).
Build: `gcc make pkgconf gettext`.

## Build & test

```bash
cd store
make            # builds hel-store and the translations
make check      # unit tests (logic + backend with a fake pacman)
./hel-store     # run from the source tree
sudo make install
```

See `TESTING.md` for a full manual test checklist.

## Project structure

See `diagram.txt`. `logic.c` has no GTK/libalpm dependency so it can be tested
anywhere; `backend_alpm.c` serialises all libalpm access with a mutex and is
safe to call from worker threads.

## License

GPL-3.0-or-later, see `LICENSE`.

**Helwan Linux** — https://helwan-linux.github.io/helwanlinux/ ·
https://github.com/helwan-linux · helwanlinux@gmail.com
