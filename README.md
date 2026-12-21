# Picasa 4 (ever) (`Picasa4-eva`)

> *Because Google killed Picasa3 in 2016 and I'm still not over it.*

An unapologetically fast, local-first, cross-platform photo & video library manager built with **C++20**, **Qt 6 (Qt Quick / QML)**, and **SQLite**, designed to handle your 6 TB hoard of blurry concert photos, screenshots of Wi-Fi passwords, and accidental pocket videos without begging for a monthly cloud subscription.

> **Clean-Room & AI-Built:** Nothing has been reverse-engineered to build this—everything is written from scratch using fresh AI prompts to bring back that classic Picasa spirit.
>
> Not affiliated with Google LLC.

![Picasa 4 (ever) Screenshot](resources/screenshot.png)

---

## What Can This Thing Actually Do?

### 1. Indexes Everything (Even That Weird Video Codec From 2009)
- **All Photos & Videos:** Indexes JPEG, PNG, WebP, GIF, TIFF, BMP, **`.heic` / `.heif`** (via native Windows WIC & Shell decoding, so no more mysterious white boxes — on Linux/macOS they only show up if a Qt HEIF image plugin is installed), and **every video format under the sun** (`mp4`, `mov`, `mkv`, `avi`, `webm`, `hvc1`/`hevc`, `mts`, `vob`, and anything else `QMimeDatabase` recognizes as `video/*`; video thumbnails outside Windows need `ffmpeg`). See [Platform Support](#platform-support) for the fine print.
- **3-Tier Thumbnail Engine + Fast-Scroll Survival:** L1 RAM cache, L2 disk cache, and L3 multi-threaded decoding with cancelable requests and a separate background preload pool, so scrolling at Mach 3 won't turn your gallery into a wall of white squares.
- **In-App Video Playback:** Double-click a video to watch it right inside the app via `QtMultimedia` with centered **Play/Pause** and **Stop** overlays and a scrub bar (plus an "Open External" escape hatch if you're feeling nostalgic for VLC).

### 2. Browsing, Multi-Select & The Flying Selection Tray
- **Smart Virtualized Gallery:** One continuous, hardware-accelerated scroll across all your folders and albums with `Page Up` / `Page Down` smooth-scrolling physics (`OutQuart`) and a chunky, always-visible scrollbar that refuses to shrink into a 2-pixel speck no matter how many photos you own.
- **Date Range Headers & Year Dividers:** Automatically groups folders by year with crisp pill dividers (when you want them) and shows smart date ranges like `12 July - 17 August 2026` or `12 July 2025 - 17 August 2026`.
- **Ctrl / Shift Multi-Select & Ghost Animation:**
  - **Click**, **Ctrl + Click**, or **Shift + Click** to select with unmistakable blue highlights and `✓` badges.
  - Hover any thumbnail and click **`+ Add`** (or right-click -> **Add to Selection**) to launch a ghostly copy of your thumbnail flying into the top **Selection Tray**. If multiple items are selected, clicking `+ Add` on any of them sweeps the whole gang into the tray.
- **Speculative Background Pre-Decoding:** Clicking a thumbnail in the grid, or viewing an image, silently decompresses it (and its `+1 / -1 / +2 / -2` neighbors in your active sort order) in the background so flipping through photos feels instantaneous.

### 3. Non-Destructive Viewer & Touch-Up Studio
- **Left Sidebar Stays Put:** Double-click any item to view it while keeping your folder tree visible.
- **Toggleable `Basic Fixes` Sidebar:** Hidden when you just want to admire your photography; one click reveals **I'm Feeling Lucky**, **Auto Contrast**, **Auto Colour**, **Black & White**, **Fill Light**, **Brightness**, **Contrast**, **Warmth**, **Rotate CW/CCW**, and **Undo/Redo**. Everything runs on fast C++ LUTs and never touches your original files.
- **Fit, 1:1 & Zoom:** Instant **Fit**, **1:1**, zoom slider, mouse-wheel zoom, top mini-filmstrip, and a classic Picasa-blue metadata bar underneath.

### 4. Search, Quick Filters, Sorting & Inspector
- **Search Everything:** Filters **both** collection/album titles and filenames simultaneously.
- **One-Click Filter Pills:** Filter by **🎬 Videos**, **★ Starred**, or **📍 Location** (embedded GPS in photos or QuickTime/MP4 location atoms in videos, complete with a tiny red GPS pin on geotagged thumbnails).
- **View Menu Superpowers:**
  - **Sort Collections** & **Sort Thumbnails** independently by Date, Recent Changes, Size, Name, Reverse Sort, and **Group by Year**.
  - **Interface Font Size** presets (`100%`-`150%`, `Ctrl++` / `Ctrl+-`) for when your monitor has too many pixels and your eyes don't.
- **Right-Hand Inspector (`Properties`, `Location`, `People`):**
  - **Properties:** Full EXIF camera make/model, focal length (+ 35mm eq), aperture, shutter speed, ISO, dimensions, codec, duration, and file size.
  - **Location:** An embedded, interactive **OpenStreetMap** tile viewer centered right on the photo's GPS coordinates (with pan, zoom, and disk-cached tiles).

### 5. Mass Migrations Without Tears (Or Lost Metadata)
- **Zero-Rescan `Relocate...`:** Moving 6 TB from `C:\photos` to `D:\photos2`? Click **Relocate...** in the Folder Manager. Picasa 4 (ever) rewrites all paths in a single SQLite transaction in under a second, preserving every star, rotation, edit, and album link without re-scanning a single byte.
- **Fast Content Fingerprinting + Soft-Delete:** Shuffle files around manually in Explorer and Picasa 4 (ever) computes a 128 KB partial SHA-256 fingerprint (first 64 KB + last 64 KB + size) to automatically re-attach your metadata to the new location.
- **Right-Click Collection Management:** **Rename Folder...** (renames on disk + updates DB atomically) and **Go to Folder on Disk**.

### 6. Email Like It's 2007 (In a Good Way) & Android MTP Import
- **Smart HTML Email Drafts (`✉ Email Selection`):** Generates a clean `.eml` compose draft starting with an editable `"Hello."`, inline thumbnail grid in the email body, and real file attachments, automatically resizing images if the total exceeds **20 MB** so your email server doesn't reject it.
- **Import from Android (`Tools -> Import from Android...`):** Detects connected Android phones in MTP mode, checks that your **Default Import Target** (configured in Folder Manager) is writable, prompts for a new album/folder name, and copies only new photos/videos by skipping fingerprint-matched duplicates. Works on Windows; on Linux only for phones already mounted via GVFS; not on macOS yet (see [Platform Support](#platform-support)).

---

## Platform Support
"Cross-platform" comes with an asterisk: a few features use native Windows APIs and behave differently (or not at all) elsewhere.

| | Windows | Linux | macOS |
|---|---|---|---|
| **HEIC / HEIF display** | Built in (Windows WIC / Shell) | Only if a Qt image plugin that reads HEIF is installed; otherwise indexed, but no picture | Only if a Qt image plugin that reads HEIF is installed; otherwise indexed, but no picture |
| **Video thumbnails** | Windows Shell thumbnails, `ffmpeg` as fallback | Needs `ffmpeg` on `PATH`, otherwise a play-icon placeholder | Needs `ffmpeg` on `PATH`, otherwise a play-icon placeholder |
| **Video codec / duration in Properties** | Needs `ffprobe` on `PATH` | Needs `ffprobe` on `PATH` | Needs `ffprobe` on `PATH` |
| **Import from Android (MTP)** | Yes (Windows Portable Devices) | Only phones already mounted via GVFS (`$XDG_RUNTIME_DIR/gvfs/mtp:*`), `DCIM` folders only | Not implemented |
| **Share...** | Native Windows Share dialog | Saves JPEG copies to a temp folder and shows them in your file manager | Saves JPEG copies to a temp folder and shows them in Finder |
| **Live folder watching (`Scan Always`)** | One recursive native watcher per library root | One `QFileSystemWatcher` watch per directory | One `QFileSystemWatcher` watch per directory |

---

## What It Doesn't Replicate (Yet) / Roadmap
- **Edits that leave the app as files.** The non-destructive edits (*I'm Feeling Lucky*, colour/contrast tweaks, rotation, etc.) live only in Picasa 4 (ever)'s SQLite database. They are applied in the viewer and baked into email drafts, shared JPEGs, HTML gallery exports and collages — but **Export Selected...** / **Export Selection Tray...** copy the untouched originals, there is no "save edited copy", and nothing is written back to the files or to sidecars, so other apps never see your edits. This may come in a future version, but most people do filtering in Instagram and other garbage social media apps, so the need to do this within the app itself in 2026 isn't so important.
- **`.picasa.ini` files** (reading/writing classic Picasa sidecar metadata files)
- Other functionality like making movies, burning CDs. Times have moved on. This app isn't aiming to be a 1:1 copy or reverse engineering of Picasa 3, but capture the "spirit" of what made Picasa3 great (the smoothness!).

---

## Building a Windows Release via GitHub Actions
1. Push to `main` (or trigger **Build Windows Release** in the **Actions** tab, or push a tag like `v1.0.0`).
2. Download the `Picasa4-eva-Windows-x64.zip` artifact, extract it, and run `Picasa4-eva.exe`.

## Local Build (Windows / macOS / Linux)
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```
*(Requires CMake 3.25+, a C++20 compiler, and Qt 6.5+ with `Quick`, `QuickControls2`, `Sql`, `Concurrent`, `Multimedia`, `Network`, and `LinguistTools` (part of Qt Tools; needed at build time for the translations). Qt's `qtimageformats` module adds WebP/TIFF decoding. Installing `ffmpeg`/`ffprobe` is needed for video thumbnails on Linux/macOS and for video codec/duration details everywhere.)*

## Running the Tests
There is a small Qt Test suite in `tests/`. It is off by default (so a normal build doesn't need the Qt `Test` module); turn it on with one option:
```bash
cmake -B build-tests -G Ninja -DPICASA4EVA_BUILD_TESTS=ON
cmake --build build-tests --parallel
ctest --test-dir build-tests --output-on-failure
```
The tests are headless (`QT_QPA_PLATFORM=offscreen`) and only touch temporary directories. Every `tests/tst_*.cpp` file is picked up automatically as its own test executable.

---

## License
Picasa 4 (ever) is licensed under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)**. See [LICENSE](LICENSE) for the full text.

Release packages dynamically link and redistribute third-party components (Qt 6, FFmpeg via Qt Multimedia, and on Windows the MSVC runtime). See [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt) for details and source code links.

