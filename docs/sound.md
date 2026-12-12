---
title: Sound
parent: Technical notes
nav_order: 2
---

# Sound

Unlike many Genesis games, this one runs its music on the 68000. The driver, at `$0F9000`, writes the sound chips' registers into a queue in the Z80's memory, and the Z80's small program passes them on to the YM2612. (That program can also mix two sample channels, but no sound in the game uses them.)

## Extra Sound Channels

The driver keeps a music track and an effect track for each channel. While an effect plays, the music's track on that channel runs on silently, and the music loses a part.

With Extra Sound Channels the effects play on a YM2612 and a PSG of their own. A patch has the driver tell the port when it is running an effect's track, through I/O addresses the console ignores, and the port sends those writes to the second pair of chips. Effects still compete with each other for the driver's effect tracks, as in the original. The pause sound takes every channel and still stops the music.

## Surround

The music plays from the front speakers as in stereo, with a quieter, slightly delayed copy in the surround speakers and its bass in the subwoofer. Effects play mostly from the centre speaker. Explosions spread round the room, and the ship's death and the big explosions sweep from the front to the back.

The port opens the sound device in 5.1 or 7.1 when it reports those speakers. `--surround 6` or `--surround 8` sends 5.1 or 7.1 whatever it reports, for headphone virtualizers such as Windows Sonic.

## The sound chips

- **Clear FM** leaves out the "ladder effect", a distortion in the first consoles' YM2612 that adds a buzzy hiss to quiet notes.
- **Clean PSG** filters the square-wave chip properly down to the output rate, without the faint out-of-tune overtones simple averaging lets through.
- **Model 1 Low-Pass** is the first console's output filter, which softens the treble.
