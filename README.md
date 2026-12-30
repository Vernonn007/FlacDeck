<p align="center"><img src="ICON0.PNG" alt="FlacDeck" width="320"></p>

# FlacDeck

A native FLAC player for the PlayStation 3 (homebrew) with an XMB-style interface
that moves with your music. Tested on a console with HEN; CFW should work too.

![Now Playing with the live spectrum](docs/visualizer.gif)

## Features

- **Plays FLAC from the internal drive or USB**, up to 24-bit and any sample
  rate, mono to 7.1
- **Live spectrum and reactive background**: 20 frequency bands from 40 Hz to
  16 kHz, and silk waves that follow bass, mids and treble (full, half or off)
- **Colours from the cover**: the whole background takes on the look of the album
  you are playing
- **Home page** with what you played last, your most played albums and the
  newest ones
- **Your year in music**: an animated recap with your top songs, artists and
  albums. It starts fresh every 1 January and keeps past years. Any day, month
  or year can be deleted again
- **Queue**: add any song, album or folder while something else plays
- **Lyrics** that scroll with the song, from `.lrc` files, the song's own tags or
  [LRCLIB](https://lrclib.net)
- **Browse covers, artists, songs or your own folders**, with tags.
  Soundtracks and compilations stay together as one album
- **Search as you type** across titles, artists and albums
- **Surround**: 5.1 and 7.1 files play as they are, stereo can be upmixed
- **Native 1080p**, with an automatic fallback if a console can't keep up
- **Starts fast**: remembers your library and only reads new or changed files

| Browse | Search |
|---|---|
| ![Browsing](docs/browse.gif) | ![Searching](docs/search.gif) |

| Your year in music | Home |
|---|---|
| ![Recap](docs/recap.gif) | ![Home](docs/home.png) |

| Lyrics | Queue |
|---|---|
| ![Lyrics](docs/lyrics.gif) | ![Queue](docs/queue.png) |

| | |
|---|---|
| ![Albums](docs/albums.png) | ![Album](docs/album.png) |
| ![Now Playing](docs/now-playing.png) | ![Now Playing](docs/now-playing-2.png) |
| ![Folders](docs/folders.png) | ![Search](docs/search.png) |

*Pictures are rendered on a PC by the app's own interface and audio code. The
songs, artists and covers in them are invented.*

## Install

1. Enable HEN (or use CFW).
2. Download `flacdeck.pkg` from **Releases** and copy it to a USB stick or, over FTP, to `/dev_hdd0/packages/`.
3. Install it from **Package Manager > Install Package Files**.
4. Put FLAC files in `/dev_hdd0/music/` (subfolders are fine), or plug in a
   FAT32 USB drive with music anywhere on it.

## Controls

Every page shows its buttons at the bottom.

| Button | In the pages | On Now Playing |
|---|---|---|
| D-pad | Move; Left at the edge opens the menu | Previous / next, volume |
| Cross | Open or play | Pause |
| Circle | Back, or open the menu | Back |
| Square | Play the album or folder; shuffle a song list | Shuffle |
| Triangle | Go to Now Playing | Repeat |
| L1 / R1 | Page up / down | Seek 10 s (hold to keep going) |
| R3 | Add the song, album or folder to the queue | Show the queue |
| L2 / R2 | Previous / next page | Background waves / lyrics |
| L3 | Stereo songs on all speakers | Same |
| START | Pause | Pause |
| SELECT | Sound output: stereo, 5.1, 7.1 | Same |

**Exit to XMB** is at the bottom of the menu; the PS button works as usual.
Everything else (volume, checking for new songs, ...) is under **Options** in
the menu.

## Good to know

- **Sample rate:** the audio port available to PS3 homebrew runs at 48 kHz.
  Other rates are converted with a windowed-sinc resampler (aliasing at least
  95 dB down in tests); 48 kHz files are passed through.
- **Surround over optical or HDMI:** pick the formats your receiver supports in
  the PS3's Sound Settings. The console does any Dolby Digital encoding.
- **USB drives** must be FAT32; the PS3 can't read exFAT or NTFS.
- **Not verified yet:** which speaker each channel reaches on a real surround
  system. The mapping is in `map_frame()` in `source/player.c`.
- **Lyrics** are off until you press R2 on Now Playing. FlacDeck first looks for
  a `.lrc` file with the same name next to the song, then for a `LYRICS` tag. If
  there is neither, it asks lrclib.net, which gets the song's title, artist,
  album and length. Finds are kept in the app's `lyrics` folder. The connection
  is encrypted and checked, so the console's date has to be right. The font
  covers Latin letters only.
- **Covers** are prepared once in the background after the first scan, about 80
  KB each, and kept in the app's `covers` folder.
- **The recap** counts from the day you install FlacDeck and goes by the
  console's clock. A song counts as played after 30 seconds. The numbers stay on
  the console; there is a second copy in `/dev_hdd0/tmp` in case you reinstall.
- **Settings** live in `config.txt` (see `config.txt.example`); choices made in
  the app are remembered.

## Build

With Docker:

```
git clone https://github.com/ps3dev/ps3dev-docker
docker build -t ps3dev-docker ps3dev-docker
docker run -it --rm -v "${PWD}:/src" -w /src ps3dev-docker bash
make clean && make pkg
```

This makes `flacdeck.pkg`. [BUILD_AND_DEBUG.md](BUILD_AND_DEBUG.md) covers other
ways to build and what to do when something fails.

`host/` holds the test suite, which runs the player and interface on a PC.
`tools/` generates the font, the XMB artwork and the pictures above.

## Credits

- [LRCLIB](https://lrclib.net) for the lyrics
- [BearSSL](https://bearssl.org) for the encrypted connection, MIT license
  (`source/bearssl/LICENSE.txt`); root certificates from Mozilla's list
- [dr_flac](https://github.com/mackron/dr_libs) and
  [stb_image](https://github.com/nothings/stb), public domain
- [Inter](https://rsms.me/inter/) typeface, SIL Open Font License
  (`OFL-Inter.txt`)
- [PSL1GHT and ps3dev](https://github.com/ps3dev)

Not affiliated with or endorsed by Sony Interactive Entertainment. PlayStation
is their trademark.
