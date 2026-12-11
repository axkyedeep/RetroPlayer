# Music Player for PSP Go

A small MP3 player with a clean, modern look: a smooth font, rounded cards, five colour themes and five switchable animations. It plays MP3 files from the M2 card using the PSP's own hardware MP3 decoder.

**Status:** the screens, animations and menus were rendered and checked on a computer, and the audio pipeline was run against a simulated PSP with a slow, stalling memory card. The real PSP is the final test: please report anything that misbehaves.

## Build it (no programming tools needed)

1. Make a free GitHub account and create a new repository.
2. Upload everything in this folder to it, including the hidden `.github` folder. Dragging the whole folder onto the "uploading an existing file" page works. The source files (`main.c`, `eq.c`, and so on) can sit next to the Makefile or inside a `src` folder; if a file is in both places, the one next to the Makefile is used.
3. Open the **Actions** tab, choose **Build Music Player** (older copies of this project call it "Build Retro Player"), press **Run workflow**.
4. When it finishes (a couple of minutes), open the run and download the **RetroPlayer** artifact. Unzip it to get `RetroPlayer/EBOOT.PBP`.

Or, with Docker installed, from this folder:

```
docker run --rm -v "$PWD:/source" -w /source pspdev/pspdev:latest make
```

That produces `EBOOT.PBP` next to the Makefile.

## Install

1. Put the built `EBOOT.PBP` in a folder called `RetroPlayer` and copy that folder to **`PSP/GAME/` on the M2 card**, so you end up with `PSP/GAME/RetroPlayer/EBOOT.PBP`.
2. Put your music in a **`MUSIC`** folder at the top of the M2 card (subfolders are fine).
3. On the PSP Go, start it from **Game > Memory Stick**.

Keep the app on the M2 card. A PSP Go can redirect `ms0:` to its internal storage for apps launched from there, which would hide your M2 music (see [pspdev issue 128](https://github.com/pspdev/pspdev/issues/128)).

Where it looks for music, in order: `ms0:/MUSIC`, `ms0:/PSP/MUSIC`, the whole card `ms0:/` (skipping system folders), then `ef0:/MUSIC` and `ef0:/PSP/MUSIC`. The first place with MP3 files wins.

## Controls

| Button | Player screen |
|---|---|
| X | Play / pause |
| L / R | Previous / next track (L restarts the track if it has played more than 3 s) |
| Left / Right | Seek back / forward 10 s (hold to repeat) |
| Up | Show / hide the playback statistics line (see "If the sound stutters") |
| Down | Next sound preset (Normal, Bass Boost, Bass Max, Hip Hop, Dance, Rock, Pop, Jazz, Classical, Vocal, Treble) |
| Square | Next animation |
| Triangle | Next colour theme |
| Circle | Hide / show the text overlay |
| Select | Settings |
| Start | Library (song list) |

In the library: Up/Down move, Left/Right page, **Triangle** jumps to the song that is playing, X plays, Start or Circle goes back. The library shows only song names (no folders, no `.mp3`, no leading track numbers like `03 - `, and no download-site tags such as `(PagalWorld.com)`, `www.SongsPk.com -`, `320kbps` or `(Official Video)`); a long name scrolls when you select it. Press **Home** to quit. Volume is changed with the PSP's own volume keys.

## Customising

Select opens the settings; changes show live behind the menu and are saved to `settings.cfg` next to the EBOOT.

- **Animation:** Bars, Prism (a beam of light through a glass prism; the rainbow spreads wider and throws sparks on every beat), Drift (a sports car sliding down a night road with tyre smoke; the music sets the speed and the smoke, and the beat makes the car pop flames and flash its lights), Aurora, Radial
- **Sound:** Normal, Bass Boost, Bass Max, Hip Hop, Dance, Rock, Pop, Jazz, Classical, Vocal, Treble. This is a 5-band equaliser; the active preset is shown at the bottom of the player screen (a coloured tag such as `Jazz`). Presets lower the overall level a little to avoid distortion, so raise the PSP volume if needed. Press **Down** on the player screen to cycle presets without opening the menu
- **Colour theme:** Midnight, Ocean, Sunset, Emerald, Graphite
- **Cover art:** Off, Colour (the real picture) or Themed (the picture recoloured in the theme's colours). The cover sits in a rounded tile that glows on the beat; songs without a usable cover show a gradient tile with a music note
- **Sensitivity** and **Speed** of the animations
- **Bars:** 16 or 32 (Bars and Radial)
- **Glow:** soft glow and reflections behind the animation, on or off (turn it off if you want the lightest possible drawing)
- **Auto-cycle:** change animation every 20 seconds
- **Shuffle**, **Repeat** (off / all / one)
- **CPU speed:** 333 MHz (smoother) or 222 MHz (longer battery)
- **Keep awake:** stops the PSP from dimming or sleeping while the app runs

## Limits

- **MP3 only.** The PSP's decoder handles nothing else here. Convert other formats first, for example:
  `ffmpeg -i song.flac -codec:a libmp3lame -q:a 2 song.mp3`
- The total time shown is estimated from the bit rate, so it can be off for variable-bit-rate files (marked with `~`).
- Library names come from the file names. Titles and artists on the player screen come from ID3v2.3 / v2.4 tags; text outside plain ASCII shows as `?`. The same site tags are hidden there too. Without a tag the file name and folder name are used. (Only the file name shown on screen is cleaned; your files are never renamed.)
- Cover art is read from the MP3's ID3v2 tag. Normal (baseline) JPEG covers work; progressive JPEG and PNG covers are not supported and show the gradient tile with the music note instead.
- Volume is not controlled in the app: use the PSP's own volume keys.
- Seeking and mono MP3 files are the parts most likely to need adjusting after a real-hardware test.
- While a song plays, a loader thread reads it from the card in 64 KB chunks and keeps up to 1 MB of it in memory ahead of the decoder, so slow or irregular card reads do not interrupt the sound. Jumping far inside a song (or changing tracks very quickly) can still cause a short pause while the card catches up.

## If it doesn't work

- **"No music"** screen: check the files are `.mp3` and in `MUSIC` on the M2 card, and that you started the app from the M2 card. Press X to rescan.
- **"Decoder error"** screen: the MP3 modules did not load. Note the error code shown and report it.
- **"Play error n: code" message:** playback stopped for that file and the app does not skip ahead, so you can see what happened. Please send me the two numbers. `n` is the step that failed: 1 open file, 2 get a decoder, 3 read data, 4 start decoder, 5 bad file info, 6 get the audio channel, 7 decode error.

## If the sound stutters

Press **Up** on the player screen to show a line of numbers under the title bar:

`ahead 1024K  card<=12ms  dec<=3ms  eq<=4ms  gap<=78ms  dry 0  blk 16`

- **ahead**: how much of the song is already loaded in memory (up to about 1024K). If this stays near 0, the card is the problem.
- **card<=**: the slowest single read from the card, in milliseconds. A few hundred means a slow card or card reader.
- **dec<=**: the slowest decode step, in milliseconds.
- **eq<=**: the slowest pass of the sound-preset filter, in milliseconds (0 when the preset is Normal). It should stay far below 78.
- **gap<=**: the longest time between two hand-overs to the speaker. Normal is about 78 (3 blocks) or 157 at low sample rates. A much bigger number means the system paused the audio.
- **dry**: how many times the decoder fell behind the speaker. Should stay 0.
- **blk**: decoded blocks waiting, normally 14 to 16.

If it still stutters, send me a photo of this line while it happens.
