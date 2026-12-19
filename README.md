# PONG — PS3

A lightweight single-player Pong game for PlayStation 3, using Tiny3D/RSX for its simple 2D graphics. The updated C++ source (`source/main.cpp`) checks for a connected controller, keeps the last controller state between input-change reports, and uses accelerated D-pad or left-stick movement with an analog deadzone. Gameplay uses simple rectangles to keep rendering light; PS3 menu artwork is included separately.

## PS3 menu artwork

- `data/ICON0.PNG` — game icon (320 × 176)
- `data/PIC1.PNG` — XMB background image (1920 × 1080)

Both files are bundled into the PKG. An animated XMB icon (`ICON1.PAM`) is not included. Background music is converted from `assets/background-source.mp4` to 48 kHz stereo PCM during the GitHub Actions build, then streamed through PSL1GHT's audio port while the game runs.

## Controls

- **Up / Down** — move the cyan paddle
- **Start** — restart a match
- **Cross** — start a new match after the game ends
- **Select** — exit

First player to score 7 wins. The orange paddle is CPU-controlled.

## Build a PS3 package

A PS3 development environment with PSL1GHT, the PPU cross-compiler, and FFmpeg is required:

```sh
export PS3DEV=/path/to/ps3dev
export PSL1GHT=$PS3DEV
export PATH="$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin:$PATH"
mkdir -p data/USRDIR
ffmpeg -i assets/background-source.mp4 -map 0:a:0 -vn -ac 2 -ar 48000 -c:a pcm_s16le -f s16le data/USRDIR/BACKGROUND.PCM
make
make pkg
```

The GitHub Actions workflow `.github/workflows/build.yml` builds the PSL1GHT SDK, Tiny3D, and the PKG, then uploads `game1.pkg` as the `game-1-pong-ps3` artifact. Download the artifact from the workflow run's Actions page. This repository's current sandbox does not have the PS3 cross-toolchain installed, so a locally generated PKG cannot be claimed until a toolchain build succeeds.

## Project identification

- **Game label:** Game 1
- **Title:** PONG
- **Title ID:** PONG00001
