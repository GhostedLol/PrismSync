# PrismSync

PrismSync is a personal fork of [Prism Launcher](https://prismlauncher.org) that keeps instances in step
between PCs and counts playtime across all of them. It is not made or supported by the Prism Launcher team.

## What it syncs

| Part | Default | Notes |
|---|---|---|
| Version, mod loader, instance settings | always | Minecraft itself is never uploaded; each PC downloads it |
| Mods | on | Stored as a download list where possible, see [Mods as a download list](#mods-as-a-download-list) |
| Config files | on | `config/`, `defaultconfigs/` |
| Game options | on | `options.txt` and similar |
| Resource and shader packs | on | |
| Worlds | off | Pick all worlds or only some. Worlds can be large |
| Screenshots | off | |
| Other files | off | Any extra paths you list in the instance's Sync tab |
| Mod caches | off | Distant Horizons, Bobby and Voxy data. Tick each one in the instance's Sync tab to sync it |

### Mods as a download list

Mods, resource packs and shader packs that Prism can download from Modrinth or CurseForge are not uploaded.
The cloud only keeps their entry in Prism's own metadata (`mods/.index/*.pw.toml`), and the other PC downloads the
exact same file from Modrinth or CurseForge and checks its hash.

Before each sync, files without Prism metadata (for example from an imported modpack, or dropped in by hand)
are looked up on Modrinth and then CurseForge with Prism's own lookup, the same one **Check for updates** uses. Found
ones get normal Prism metadata. Anything not found, or that CurseForge doesn't allow other apps to download, is
still uploaded as a file. Files that weren't found are looked up again after a week, or sooner if they change.
Turn this off under **Settings > Sync > New instances**; it also follows Prism's "Keep track of mod metadata" setting.

If a download link stops working, the other PC falls back to a stored copy when one is still in the cloud.

### Mod caches

Distant Horizons (`Distant_Horizons_server_data/` and `DistantHorizons*` files in each world's `data/` folder),
Bobby (`.bobby/`) and Voxy (`.voxy/` and `voxy/` in worlds) keep caches that can be several GB. The mods rebuild
them, so they are skipped unless ticked. Caches inside a world only sync with that world.

### Freeing cloud space

**Settings > Sync > Free up cloud space…** lists stored files that no instance needs any more, such as mods
uploaded before they synced as links or caches you stopped syncing, and deletes them only after you confirm.
It keeps everything current instances and their saved older versions need, keeps files that became unused in
the last day (another PC may be mid-sync), stops if another PC is playing, and deletes nothing if an instance
synced while it was checking. Update PrismSync on every PC before using it.

Settings that only make sense on one PC never sync: Java path and version, memory (unless you turn it on),
launch commands, window size, native library tweaks, and the instance's own playtime counter.

## Playtime

Each PC records its own playtime for each instance. The number Prism shows (instance list, status bar,
Sync tab) is this PC's time plus every other PC's time. A reset or new PC keeps the total because the other PCs'
records stay in the cloud.

### Playtime stats

Open **View > Playtime stats…**, right-click an instance and pick **Playtime stats…**, or open the instance's
**Playtime** tab. Each game you play is saved as a session with its start, end, PC, Minecraft version and the
servers (by address) or singleplayer worlds you were in, read from the game log. The page shows time by server,
world, instance, PC, day, week, time of day, weekday and version, plus every session, the longest one and when
you last played. Pick a period (today, last 7/30/365 days, all time) at the top.

Sessions start being recorded with this version. Time played before that, or on a PC still running an older
version, has no details and shows as "earlier play (no details)" in the all-time totals. If a version doesn't log
leaving a server, time in the menus after leaving counts toward that server until you join another or quit.
Each PC uploads only its own sessions, so they never conflict. Sessions played offline upload at the next sync.

## Conflicts

If the same file or world changed on two PCs since the last sync, PrismSync asks which to keep: this PC,
the other PC, or both (worlds are kept as "World (from <PC name>)", files as `name.from-cloud.ext`).
Replaced files go to `.sync/trash` inside the instance; the last five syncs are kept there.

When you launch an instance, PrismSync marks it as in use. If you start it on a second PC at the same time,
you get a warning first.

## Storage

- **Koofr** (recommended): use an app password from Koofr's Preferences > Password > App passwords.
- **WebDAV**: Nextcloud and other WebDAV servers.
- **Folder**: any folder, for example one that another sync tool already copies between PCs.

Passwords are kept in Windows Credential Manager on Windows and in the system keyring on Linux
(KDE Wallet or GNOME Keyring). Without a keyring they go in `sync-secrets.json` in the data folder, readable only by you.

Cloud layout (inside the chosen root folder, `PrismSync` by default):

```
index.json                       list of instances
instances/<uuid>/manifest.json   what each instance contains
instances/<uuid>/history/        the last five manifests
instances/<uuid>/playtime/       one file per PC
instances/<uuid>/sessions/<pc>/  play sessions, one file per month
instances/<uuid>/lock.json       which PC is playing right now
blobs/ab/<sha256>.zst            file contents, compressed, stored once
```

## Setting up

1. Open Settings > Sync, choose the service, enter the details and press **Test connection**.
2. Tick **Sync instances between my PCs**.
3. Press **Sync all existing instances**, or turn sync on per instance in Edit Instance > Sync.
4. On the next PC, set up the same service. Instances that exist only in the cloud are listed at the bottom of
   Settings > Sync; select one and press **Download to this PC**.

On first start PrismSync offers to copy your Prism Launcher instances, accounts and settings
(native install or the Flatpak one). Prism Launcher keeps its own copy.

## Building

### Arch Linux

From `tools/prismsync/arch`:

```
makepkg -si
```

Run it with `prismsync`. It uses its own data folder (`~/.local/share/PrismSync`), separate from Prism Launcher.

### Windows (MSYS2)

1. Install [MSYS2](https://www.msys2.org) and a JDK 17 or newer (for example Eclipse Temurin).
2. In the **MSYS2 UCRT64** shell:

```
pacman -Syu --needed git pactoys
pacboy -S --needed toolchain:p cmake:p ninja:p extra-cmake-modules:p qt6-base:p qt6-svg:p qt6-imageformats:p \
  qt6-networkauth:p cmark:p tomlplusplus:p libarchive:p qrencode:p zstd:p zlib:p
export JAVA_HOME="/c/Program Files/Eclipse Adoptium/jdk-17"   # wherever your JDK is
cd /path/to/PrismSync
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DLauncher_QT_VERSION_MAJOR=6 -DENABLE_LTO=OFF \
  -DLauncher_UPDATER_GITHUB_REPO= -DCMAKE_INSTALL_PREFIX=install
cmake --build build
cmake --install build
```

`install/prismsync.exe` runs from the UCRT64 shell. To run it outside MSYS2, copy the needed DLLs next to it:
`windeployqt6 install/prismsync.exe` and then
`ldd install/prismsync.exe | grep ucrt64 | awk '{print $3}' | xargs -I{} cp {} install/`.

### GitHub Actions

`.github/workflows/build.yml` builds Linux and Windows (MSVC, with vcpkg) on every push to a GitHub repository.

## Before sharing a build

The Microsoft sign-in client ID and the CurseForge API key in `CMakeLists.txt` are Prism Launcher's.
For a build you share with others, register your own and pass `-DLauncher_MSA_CLIENT_ID=...` and
`-DLauncher_CURSEFORGE_API_KEY=...`.

## License

GPL-3.0-only, like Prism Launcher. See `LICENSE` and `COPYING.md`.
