# Picco custom build

This branch (`picco-custom`) is a personal build of
[CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) for a
BOOX Picco. It adds an **Articles** screen that turns the device into a pocket
Instapaper reader. Everything else is stock CrossPoint.

It depends on two things outside this repo, both from
[osteotek/instapaper.crosspoint-plugin](https://github.com/osteotek/instapaper.crosspoint-plugin):
the "Articles for Instapaper" plugin, installed on the device, and its
Cloudflare Worker converter, deployed to your own Cloudflare account. Follow
that repo's guide to set both up before using the Articles screen.

It was built and tested on one device. Feedback and bug reports are welcome
in this repo's issues.

## What is different from CrossPoint

Base: tag `2.1.0rc` (commit `d2270389`). Compare with
`git log 2.1.0rc..picco-custom` or `git diff 2.1.0rc..picco-custom`.

| Change | Where |
| --- | --- |
| Home shows **Articles** with a newspaper icon in the Browse files slot when the article plugin or folder exists | `src/activities/home/HomeActivity.*`, `src/components/icons/newspaper.h`, `src/components/themes/lyra/LyraTheme.cpp`, `src/components/themes/BaseTheme.h` |
| The Articles screen: Sync row, Sort row, Continue reading and Unread sections, author, reading time, progress, All files row | `src/activities/articles/ArticlesActivity.*` |
| Swipe an article to archive it, with an archive-box icon | `ArticlesActivity::swipeDelete`, `src/components/icons/archive24.h`, `UiListActivity::swipeDeleteIcon` |
| Sync: the plugin catalog runs without its pickers and downloads missing articles | `PluginCatalogActivity::beginSync`, `syncAll`, `collectMissing`, `archiveUnlisted` |
| Tap after a plugin download opens the book | `PluginCatalogActivity::handleCustomInput` (DONE state) |
| Leaving an article returns to Articles | `ReaderActivity::leaveBook` |
| The restart after a Wi-Fi session lands on Articles or the reader | `CatalogActivity::exitTarget`, `silentRestartToArticles` in `src/main.cpp` |
| The clock uses Los Angeles time until a zone is picked in Settings | `UNSET_INDEX` in `src/util/Timezones.cpp` |
| The end screen of an article leads with **Archive this article** | `EndOfBookOptions` (`archiveRow`), `ReaderActivity::archiveAndLeave`, `EpubReaderActivity::archiveOnExit` |
| Home's recent books leave out anything in the Read folder | `HomeActivity::loadRecentBooks`, `isReadFolderPath` in `ReadFolder.h` |
| Books can be moved to the Read folder from outside the reader | `src/activities/reader/ReadFolder.h`, end of the anonymous namespace in `EpubReaderActivity.cpp` |

## How the Articles feature works

**Storage.** The Instapaper plugin saves one EPUB per article to `/Instapaper`
with a sidecar `<book>.meta.json`. The firmware adds three keys to that sidecar
at download: `catalog_author`, `catalog_minutes` and `catalog_saved` (the unix
time Instapaper says the article was saved). Articles downloaded before those
keys existed get `catalog_minutes` filled in the first time the list loads and
`catalog_saved` at the next sync.

The list shows each article's real title from `catalog_title`, which Sync
copies from Instapaper for new downloads and for articles already on the
device. A file name cannot hold "?" or ":", so until a sync has recorded the
title the list falls back to the file name, where those show as "_".

**The list.** `ArticlesActivity` reads the folder, each sidecar and each saved
reading position when it opens. It needs no network. Started articles sort
first, newest first. The unread follow in the order the **Sort** row shows:
newest saved first, or oldest saved first. Tapping Sort flips it, and the
choice is kept in `/.crosspoint/articles_sort.json`. The order comes from
`catalog_saved`. The file's own date is only the download time, and several
batches of ten can land out of order, so an article no sync has dated yet
sorts as the oldest. The selected row is kept
in a file-level variable so returning from an article lands on the same row.

**Archived.** Archived and finished articles sit in the Read folder (`/read`),
which the list never reads. The **Archived** row at the foot of the list opens
that folder, above **All files**. Home's recent-book card skips anything in
the Read folder, so an archived article is only reachable on purpose.

**Pages.** A swipe up from the bottom edge of the Picco goes Home, so the list
has **Previous** and **Next** buttons under it. A tap scrolls by the number of
rows the last draw fitted, the same step an up or down swipe takes. Between
them the screen says which articles are showing, such as "6 to 10 of 67". A
button with nowhere to go is left out.

**Rows.** Each row shows the author, the reading time and the date the article
was saved. The row a tap selected is drawn plain; the highlight appears only
when the buttons move the selection.

**Clock.** Until a zone is picked in Settings, this build uses Los Angeles time
(`UNSET_INDEX` in `src/util/Timezones.cpp`). Stock CrossPoint uses UTC.

**Reading time.** `ArticlesActivity::readingMinutes` reads the uncompressed
size of `OEBPS/article.xhtml` from the EPUB and divides by 1500 bytes a minute
(about 230 words a minute at 6.5 bytes a word, measured on converter output).
The entry name matches the converter's EPUB layout; a different converter
would need a different name.

**Sync.** `ActivityManager::goToArticleSync` opens `PluginCatalogActivity` in
sync mode for the plugin folder named `instapaper`. It loads the manifest,
connects to Wi-Fi, opens the first browse list (Home), then `syncAll` walks
every page of the list:

- the first `SYNC_MAX` (100) articles that are not on the SD card are
  downloaded. Instapaper lists at most 100, so one sync brings the whole
  queue;
- articles whose file is already in the Read folder are skipped, because
  their archive request may still be queued;
- any beyond that, and any a failed sync left behind, are counted for the
  "more to get" line;
- every listed id is collected for the tidy step;
- every listed article already on the device gets its `catalog_saved` written
  or corrected, so saving an article again moves it up.

The saved time is Instapaper's `time` field (`SAVED_FIELD` in
`ArticlesActivity.h`). The list parser has six field slots and all are taken,
so in sync mode it is read through the bundle-base slot, which only bundle
catalogs use.

After the downloads, `archiveUnlisted` moves articles that are on the device
but no longer in the list to the Read folder. It runs only when the list was
read to its end and has fewer than 100 rows, since the plugin asks Instapaper
for at most 100 and a full page could hide older unread articles. It never
deletes a file and never calls Instapaper.

Sync writes `/.crosspoint/articles_sync.json` (`ts`, `more`) for the Sync row's
status line.

**Archiving.** Finishing an article is handled by stock CrossPoint and the
plugin: the reader emits `reader.exit` with `end_percent` 100, the plugin's
event handler posts it to the converter, and the converter archives the
article in Instapaper. Swiping an article in the list reuses that path: the
book moves to the Read folder, then the firmware emits the same event with
both percentages at 100. Events queue on the SD card and are sent the next
time the device is online.

The screen after an article's last page is titled "End of article" and leads
with **Archive this article**.
It moves the book to the Read folder as the reader closes, whatever the
"move finished books" setting says, and returns to the Articles list. Leaving
from that screen already tells the plugin the article was finished. Under it
sit up to three suggestions and **Back to Articles**, which leaves the file in
the list. The suggestions are the top of the Articles list in its current
order (`ArticlesActivity::upNext`); stock CrossPoint offers the next files by
name.

**Restarts.** CrossPoint restarts the chip after a catalog's Wi-Fi session to
defragment the heap, and stock code always lands on Home. `exitTarget` picks
the landing screen: Articles after a sync, the reader after tap-to-read.

## Build

Requirements: macOS or Linux, Python 3.13, `uv` or `pip`, a USB-C data cable.

```sh
git clone --recursive https://github.com/jacobsarasohn-CE/crosspoint-picco
cd crosspoint-picco
python3 -m venv .venv            # or: uv venv --python 3.13 .venv
. .venv/bin/activate
python -m pip install 'https://github.com/pioarduino/platformio-core/archive/refs/tags/v6.1.19.zip'
pio run -e picco-gh_release
```

The first build downloads the compilers and takes several minutes. Later
builds take about a minute. The image is
`.pio/build/picco-gh_release/firmware.bin`.

## Install on the device

```sh
brew install esptool
esptool --port /dev/cu.usbmodem* --chip esp32s3 --after no-reset \
  write-flash --flash-mode keep --flash-freq keep --flash-size keep \
  0xE0000 .pio/build/picco-gh_release/firmware.bin
esptool --port /dev/cu.usbmodem* --chip esp32s3 --after hard-reset read-mac
```

- Only the app slot at `0xE0000` is written. Onyx's bootloader, partition
  table and recovery image stay in place.
- esptool reaches the chip over USB without any button combination.
- Leave the device alone during the write. An interrupted write leaves the
  app half-written and the screen frozen. Running the command again fixes it;
  the chip's ROM loader cannot be overwritten.
- The last line restarts the device.

To read the device log: `stty -f /dev/cu.usbmodem* 115200 raw; cat /dev/cu.usbmodem*`.
Stop it before flashing, since both use the same port.

## Check a new build

There are no automated tests for these changes. Check on the device:

1. Home shows Articles with the newspaper icon.
2. Articles opens without Wi-Fi and lists articles with author and minutes.
   After one sync, tapping Sort flips the unread between newest and oldest
   saved, and the choice survives a restart.
3. Tapping an article opens it; leaving it returns to the same row.
   Next and Previous under the list turn its pages.
4. Sync connects, shows `n / total`, ends on "Sync complete", and a tap returns
   to Articles with the new rows.
5. Swiping a row shows the archive box; tapping it removes the row, and the
   article is in Instapaper's archive after the next sync.
6. Finish an article offline, then sync: it must not come back.
   On its end screen, Archive this article returns to Articles with the row
   gone.
7. Plugins > Articles for Instapaper > Home > an article > Fetch shows "Tap to
   read", and a tap opens it.

## Update to a newer CrossPoint

```sh
git fetch origin --tags
git checkout picco-custom
git rebase <new-tag>         # or merge, if you prefer to keep history
git submodule update --init --recursive
pio run -e picco-gh_release
```

`origin` is upstream CrossPoint; `mine` is this repo. Expect conflicts
in `PluginCatalogActivity.cpp`, `HomeActivity.cpp` and `main.cpp`, which
upstream changes often. The Articles files are new and will not conflict.
After a rebase, push with `git push --force-with-lease mine picco-custom`.

## Settings to change

| Setting | Where | Now |
| --- | --- | --- |
| Articles per sync | `SYNC_MAX` in `PluginCatalogActivity.h` | 100 |
| Plugin folder name and article folder | `PLUGIN`, `DIR` in `ArticlesActivity.h` | `instapaper`, `/Instapaper` |
| Reading speed | `BYTES_PER_MINUTE` in `ArticlesActivity.cpp` | 1500 |
| Rows listed | `MAX_ARTICLES` in `ArticlesActivity.h` | 200 |

## Known limits

- Only the Lyra theme shows the newspaper icon. Other themes show no icon in
  that slot.
- The cover-grid home layout is unchanged and has no Articles entry.
- "Articles", "Sync" and the other new labels are English only and bypass the
  translation system.
- The offline-read-then-sync path (step 6 above) was built but not yet
  confirmed on the device as of 2026-11-27.
- The device sometimes resets with a brownout as Wi-Fi starts. The stock Onyx
  firmware did the same, so this is hardware.
- Icons are hand-drawn 1-bit arrays. The upstream icon generator needs
  `rsvg-convert` and Pillow, which were not installed.

## Upstream's contributor rules

`AGENTS.md` and `CLAUDE.md` in this repo are upstream's rules for changes
submitted to CrossPoint, including review passes and human-written pull
requests. This branch is a personal fork and has not been submitted upstream. If any
of it is ever proposed there, those rules apply in full, and `SCOPE.md` says
new network connectors are out of scope for the core firmware.
