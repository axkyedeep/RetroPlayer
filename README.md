# Retro Player for PSP Go

A small MP3 player with a retro look and five switchable animations. It plays MP3 files from the M2 card using the PSP's own hardware MP3 decoder.

**Status:** the screens, animations and menus were rendered and checked on a computer, and the audio pipeline was run against a simulated PSP with a slow, stalling memory card. The real PSP is the final test: please report anything that misbehaves.

## Build it (no programming tools needed)

1. Make a free GitHub account and create a new repository.
2. Upload everything in this folder to it, including the hidden `.github` folder. Dragging the whole folder onto the "uploading an existing file" page works.
3. Open the **Actions** tab, choose **Build Retro Player**, press **Run workflow**.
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
| Down | (unused) Volume is changed with the PSP's own volume keys |
| Square | Next animation |
| Triangle | Next colour theme |
| Circle | Hide / show the text overlay |
| Select | Settings |
| Start | Track list |

In the track list: Up/Down move, Left/Right page, X plays, Start or Circle goes back. Press **Home** to quit.

## Customising

Select opens the settings; changes show live behind the menu and are saved to `settings.cfg` next to the EBOOT.

- **Animation:** Spectrum, Scope, Starfield, Plasma, Synthwave
- **Colour theme:** Amber CRT, Green Phosphor, Synthwave, Ice, Game Boy
- **Cover art:** Off, Colour (the real picture) or Themed (the picture recoloured in the theme's colours). The cover sits in a framed tile that hops on the beat; songs without a usable cover show a spinning vinyl record
- **Sensitivity** and **Speed** of the animations
- **Bars:** 16 or 32 (Spectrum and Synthwave)
- **Scanlines:** CRT line effect on or off
- **Auto-cycle:** change animation every 20 seconds
- **Shuffle**, **Repeat** (off / all / one)
- **CPU speed:** 333 MHz (smoother) or 222 MHz (longer battery)
- **Keep awake:** stops the PSP from dimming or sleeping while the app runs

## Limits

- **MP3 only.** The PSP's decoder handles nothing else here. Convert other formats first, for example:
  `ffmpeg -i song.flac -codec:a libmp3lame -q:a 2 song.mp3`
- The total time shown is estimated from the bit rate, so it can be off for variable-bit-rate files (marked with `~`).
- Titles and artists come from ID3v2.3 / v2.4 tags; text outside plain ASCII shows as `?`. Without a tag the file name and folder name are used.
- Cover art is read from the MP3's ID3v2 tag. Normal (baseline) JPEG covers work; progressive JPEG and PNG covers are not supported and show the vinyl record instead.
- Volume is not controlled in the app: use the PSP's own volume keys.
- Seeking and mono MP3 files are the parts most likely to need adjusting after a real-hardware test.
- While a song plays, a loader thread reads it from the card in 64 KB chunks and keeps up to 1 MB of it in memory ahead of the decoder, so slow or irregular card reads do not interrupt the sound. Jumping far inside a song (or changing tracks very quickly) can still cause a short pause while the card catches up.

## If it doesn't work

- **"NO MUSIC"** screen: check the files are `.mp3` and in `MUSIC` on the M2 card, and that you started the app from the M2 card. Press X to rescan.
- **"DECODER ERROR"** screen: the MP3 modules did not load. Note the error code shown and report it.
- **"PLAY ERROR n: code" message:** playback stopped for that file and the app does not skip ahead, so you can see what happened. Please send me the two numbers. `n` is the step that failed: 1 open file, 2 get a decoder, 3 read data, 4 start decoder, 5 bad file info, 6 get the audio channel, 7 decode error.

## If the sound stutters

Press **Up** on the player screen to show a line of numbers under the title bar:

`AHEAD 1024K  CARD<=12MS  DEC<=3MS  GAP<=78MS  DRY 0  BLK 16`

- **AHEAD**: how much of the song is already loaded in memory (up to about 1024K). If this stays near 0, the card is the problem.
- **CARD<=**: the slowest single read from the card, in milliseconds. A few hundred means a slow card or card reader.
- **DEC<=**: the slowest decode step, in milliseconds.
- **GAP<=**: the longest time between two hand-overs to the speaker. Normal is about 78 (3 blocks) or 157 at low sample rates. A much bigger number means the system paused the audio.
- **DRY**: how many times the decoder fell behind the speaker. Should stay 0.
- **BLK**: decoded blocks waiting, normally 14 to 16.

If it still stutters, send me a photo of this line while it happens.
