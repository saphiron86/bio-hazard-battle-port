---
title: Settings
nav_order: 4
---

# Settings
{: .no_toc }

F1, or the View (Back) button on a controller, shows or hides a menu bar over the game, which keeps running underneath. Use it with the mouse, with the arrow keys and Enter once it has focus, or with a controller: the D-pad or left stick moves, A selects, and B goes back. While the menu is open, controllers drive only the menu. For the first 5 seconds after the port starts, a hint says how to open it.

1. TOC
{:toc}

## Game

**Reset** (Ctrl+R)
: Restarts the game as if the console were switched off and on.

**Save** (F5, or hold View and press LB on a controller)
: Saves the game as it is at that moment to the slot chosen under Save Slot, replacing what the slot held.

**Load** (F7, or hold View and press RB)
: Goes back to the game saved in the chosen slot. Your settings and cheats stay as they are now. The port refuses a state saved with another ROM, and says so.

**Save Slot**
: Five slots, each shown with the stage and the time it was saved. Pointing at one shows a picture of the game as it was saved. The slot chosen is the one Save and Load use, and it is remembered between runs.

**Controls...**
: A window for choosing the keys and controller buttons. Select one and press the key or button it should be; Escape or the View button cancels. Delete, or Y on a controller, clears the one selected.
: **Player 1** and **Player 2** hold the D-pad, A, B, C and Start. **Twin-Stick Player 1** and **Twin-Stick Player 2** are the ones used in a stage while Twin-Stick is on. **Shortcuts** holds the menu (an extra key or button), Save, Load and Screenshot.
: F1 and the View button always open the menu and can't be given another use, and View + LB and View + RB always save and load. **Reset All to Defaults** puts every key and button back. See [Controls](controls.md) for what they are at first.

**Volume**
: Master, Music and Sound Effects, each from 0 to 100%. At 100% the sound is exactly the game's own.

**Stick Deadzone**
: How far a stick must be pushed before it counts as a direction, from 10% to 90%; 40% at first. Lower reacts to a lighter push; higher ignores a worn stick's drift.

**Mouse Sensitivity**
: With Twin-Stick, how far the mouse must move to turn the Power Star's aim; 30% at first. Higher needs a shorter movement.

**Get the Update** (only when there is one)
: Opens the project's releases page on GitHub in your browser. It appears when the update check has found a release newer than the one you are running, which a message at the top of the screen also announces.

**Check for Updates**
: On by default. As the port starts, it asks GitHub for the project's newest release, in the background (nothing is sent but the request itself). Switch it off and the port never contacts the internet.

**Exit to desktop** (Alt+F4)
: Closes the port.

F12, or the Share button on a controller, saves a picture of the game as a PNG file in the `screenshots` folder.

## Mode

**Modern** (F2)
: The game updated: Widescreen, No Slowdown, Twin-Stick, Smooth Scrolling, Smooth Animations, Visual Effects, Dark Cave, Extra Sound Channels, Surround, Clear FM and Clean PSG. This is the mode on first launch.

**Classic** (F3)
: The original game, as on the console: 4:3, slowdown included, the Power Star trailing the ship, in stereo, with effects taking the music's channels, through the first console's output filter (Model 1 Low-Pass).

**Custom** (F4)
: Your own choices for those settings, as they were before you last picked Modern or Classic. Changing any of them yourself switches to Custom.

The upscalers, scanlines, the CRT shader, the volumes and the cheats are yours to set in every mode.

## Video

**Widescreen**
: Shows 400 x 224 (about 16:9) instead of the console's 320 x 224, and the game is played across all of it: the ship flies into the extra 40 pixels on each side, and enemies show, shoot and can be shot there. How it works: [Widescreen](widescreen.md).

**Fullscreen** (F11 or Alt+Enter)
: Borderless fullscreen at the desktop resolution.

**V-Sync**
: On by default. Shows each picture in step with the display's refresh, so it never tears. On a 60 Hz display the game runs one frame per refresh.

**Show FPS**
: A counter in the top right: pictures shown per second, and game frames per second when they differ.

**Menu Size**
: The size of the menu, its windows and the notices over the game. **Auto** follows the display's own scaling and grows on a big screen: 1.5x from 1620 lines and 2x at 4K, to read from across the room. 100% to 300% set it by hand.

**Color Vision Deficiency**
: Off by default. Recolours the game so colours that look alike with a color vision deficiency look apart: **Protanopia** (less sensitive to red), **Deuteranopia** (less sensitive to green) or **Tritanopia** (less sensitive to blue). **Strength** sets how far the colours are moved; lower stays closer to the game's own.

## Enhancements

### Gameplay

**No Slowdown**
: Busy scenes run at full speed. On the console the game slows to half speed when a frame's work doesn't fit in a frame; here it gets the time it needs, as on a faster processor. The music keeps its speed, and no longer stops for a moment while the title screen and others load.

**Twin-Stick**
: The Power Star goes where you aim it, with the right stick or the mouse, and stays there. It still swings out wider as it moves round. Off, the star trails behind the ship, as on the console. See [Controls](controls.md#with-twin-stick).

### Graphics

**Smooth Scrolling**
: The backgrounds, and everything moving with them, scroll in even steps using fractions of a pixel, instead of the game's uneven whole-pixel steps. Needs the GPU renderer.

**Smooth Animations**
: Many enemies get a new pose every frame instead of a new drawing every few frames: the finned serpent, bees and squids of stage 1; the rail gunner's barrel, homing missiles and shell flyers' tails of stage 2; the giant centipedes, winged worms, dragonflies, spinning palm trees and crab-walker of stage 3; the slime, pink columns, worms, bats and blue drip creature of stage 4; stage 5's jellyfish; stage 7's winged worm; and stage 8's viruses. Only the picture changes; the game plays the same. Needs the GPU renderer. See [Smooth animations](graphics.md#smooth-animations).

**Visual Effects**
: Adds many modern visual effects to the game. Shots and bullets glow in their own colours and light up what is round them; explosions flash and throw sparks that cool to embers; stage 1's dithered sky, clouds and star dust are blended smooth, with an aurora over the planet while the ship is still in space (the ending's climb back to the mother ship too), and the Bioship glows with the heat of its fall through the atmosphere; jellyfish, see-through fish and crystals glow softly, and stage 4's crystal caves glow in their own changing colours, with glints on the crystals' points; a beaten boss goes out in a blaze of light and sparks. Only the picture changes; the game plays the same. Needs the GPU renderer. The Bond bursts in a smooth bubble, and the Spin Laser spins as a double helix, with the Power Star rolling smoothly behind it. The Bioships tilt smoothly as they climb and dive, and Electra and Polyxena move smoothly at rest; Orestes' blue sail glows softly, and Hecuba leaves a soft, glowing plume. Other stages' dither is blended smooth as well: stage 2's clouds, stage 3's clouds and mountains, stage 6's clouds and destroyer, and stage 7's sky. Stage 2's towers get distant snakes and tentacles, and stage 4's lava lake is a drifting crust with molten cracks that lights the cave.

**Dark Cave**
: Stage 4's caves are dark, lit by a light round the Bioship, the Power Star, the shots and explosions, with a faint light on every enemy so none is hidden. Needs the GPU renderer.

**Upscaler**
: Off, HQ2x, HQ3x, HQ4x or cleanEdge. HQ2x to HQ4x use Maxim Stepin's hqx filter, which redraws the pixel art at 2, 3 or 4 times the size with smoothed edges and diagonals. cleanEdge is torcado's filter, which keeps the art's hard edges and redraws its diagonals and slopes as clean lines; **Line Width** makes those lines thinner or bolder. Used only while the CRT shader is off, and needs the GPU renderer.

**Scanlines**
: Off, 25%, 50%, 75% or 100%: dark lines between the game's lines, without the CRT shader's other effects. Used only while the CRT shader is off.

**CRT Shader**
: Scanlines, a phosphor mask and a soft glow, like a CRT television. **CRT Shader Settings...** opens a window with sliders for its look.

### Audio

**Extra Sound Channels**
: The sound effects play on sound chips of their own, so the music keeps all its notes. Off: as on the console, where an effect takes one of the music's channels while it plays. The pause sound still stops the music.

**Surround**
: **Auto** plays in 5.1 or 7.1 when the sound device has the speakers, and in stereo otherwise. The music plays from the front speakers, with a quieter, slightly delayed copy behind you and its bass in the subwoofer. The effects play mostly from the centre speaker; explosions spread round the room, and the ship's death and the big explosions sweep from the front to the back. **LFE Low-Pass** sets the highest sounds the subwoofer channel gets: 80 Hz (the default) or 120 Hz. The last line shows what is playing.

**Clear FM**
: The FM chip without the "ladder effect", the distortion in the first consoles that adds a buzzy hiss to quiet notes and fades. It sounds as the later consoles' chip does.

**Clean PSG**
: The square-wave chip (high notes, drums and noise) without the faint, out-of-tune overtones simpler mixing lets through.

**Model 1 Low-Pass**
: The authentic Genesis sound: the output filter of the first console, which softens the treble for a warmer, slightly muddier sound. Off: the full, clear sound.

## Cheats

The cheats never apply in the attract demo.

**Invincibility**
: Enemies, their shots and the level's walls don't destroy the Bioship.

**Infinite Lives**
: Losing a Bioship doesn't use up a life.

**Max Energy Seed Power**
: The Power Star's weapon is always at full power, as after three Energy Seeds of its colour.

**Infinite Continues**
: Continuing doesn't use up continues.

**Rapid Fire**
: Holding the autofire button (A, or the right trigger with Twin-Stick) fires four times as fast, and every weapon may have four times as many shots on screen. The Spin and Seeker Lasers still fire one beam at a time. With No Slowdown the game keeps full speed; in Classic, busy scenes slow down more.

**Fast Movement**
: Every Bioship flies 1.5 times as fast.

**Fast Plasma Wall Charge**
: The Plasma Wall charges fully in a sixth of a second instead of 1.3 seconds.

## Debug

**Stage Select**
: Starts a new game at the stage chosen. See [Stages and Bioships](stages.md).

**Ship Type**
: The Bioship Stage Select starts with.

**Original Stage Select**
: Opens the game's own hidden stage select screen, which normally takes a code on the title screen. Player Select follows, for a one-player game.

**View Credits**
: Shows the staff credits.

**Show Camera Position**
: Shows the stage and where its camera is in the level, in the top right corner. Useful for reporting where something went wrong.

**GPU Renderer**
: On by default. Draws the console's picture on the graphics card instead of the CPU: the same picture, with less work for the CPU. Smooth Scrolling, Smooth Animations, Visual Effects, Dark Cave and the upscalers need it.

**Open Settings Folder**
: Opens the folder that holds `settings.ini`, the save states (`states`) and the screenshots (`screenshots`): `%APPDATA%\BioHazardBattle\Port`. Delete `settings.ini` to go back to the defaults.

## Command-line options

These work with the game window. `--help` lists the rest, most of them for [running without a window](building.md#running-without-a-window).

| Option | Effect |
|--------|--------|
| `--rom FILE` | Play this ROM instead of the first one in `rom/` |
| `--stage N` | Start at stage N (1-8) |
| `--ship S` | The Bioship `--stage` starts with: 1-4, or its name |
| `--credits` | Start the credits |
| `--stage-select` | Open the game's own stage select screen |
| `--surround 6`, `--surround 8` | Send 5.1 or 7.1 whatever the sound device reports, for headphone virtualizers |
| `--no-native` | Run the game's code on the interpreter instead of the [translator](native.md) |
| `--console` | Also show a terminal with the port's messages |
