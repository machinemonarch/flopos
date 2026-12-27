# The HUD

A panel that rolls down over anything on the screen.
It shows how hard the laptop works, and gives you a command line on top of whatever is open.

![The HUD over browzer, a song playing](../images/hud.png)

## Features

- Opens over anything: the prompt, browzer, the inventory, every app.
- A command line that takes the same commands as `here>`.
- A spectrum display that moves with whatever plays.
- The battery, and whether the laptop is charging.
- **'Thunking:** how busy the processor is.
- **'Membering:** how much of the memory is in use.
- A turning brain: blue while the laptop rests, red when it works as hard as it can.
- A replay of the last four instructions the processor ran, and the function they were in.
- A music bar with [controls](#music-keys), the song's name, how far in it is and how long.
- Music keys that work while you are in another app.
- With `gibson on`, it chimes as it opens and closes.

## What it shows

| Part | What it shows |
|---|---|
| **Command line** | Where you type commands. |
| **Spectrum display** | What plays, in ten frequency bands: 32 Hz on the left, up to 10.5 kHz on the right. |
| **Battery** | How full it is, and on battery, on the mains or charging. |
| **'Thunking** | How busy the processor is. |
| **'Membering** | How much of the memory is in use. |
| **Brain** | The two together, as a colour: blue, green, yellow, orange, red. |
| **Replay** | The last four instructions the processor ran, a millisecond apart, and the function they were in. The newest is at the top, marked `>`. |
| **Music bar** | Shows under the panel while music plays. A `~` before the length means it is guessed. |

## Keys

| Key | What it does |
|---|---|
| **Ctrl-Shift-F10** | Opens the HUD. Again closes it. |
| **Enter** | Runs the command on the line. |
| **Esc** | Wipes the line. |
| **PgUp**, **PgDn**, **Up**, **Down** | Scrolls back through long answers. |

## Music keys

| Key | What it does |
|---|---|
| **Ctrl-Space** | Pauses, or plays on. After a stop, plays from where it stopped. |
| **Ctrl-S** | Stops. Again hides the bar. |
| **Ctrl-Right** | Goes to the next track. |
| **Ctrl-Left** | Goes to the start of this track. Again goes to the one before. |
| **Ctrl-Shift-Right**, **Ctrl-Shift-Left** | Jumps ten seconds on or back. |
| **Ctrl-Up**, **Ctrl-Down** | Turns the volume up or down, for every sound. |

## Usage examples

### Checking the time while you browse

1. Press Ctrl-Shift-F10.
2. Type `time` and press Enter.
3. Press Ctrl-Shift-F10 to go back to the page.

### Skipping a song without leaving your document

1. Press Ctrl-Shift-F10.
2. Press Ctrl-Right.
3. Press Ctrl-Shift-F10 to close it.

## Limitations

- A command that opens an app works only when no app is open.
- The battery figure comes from the laptop's power management, asked every 30 seconds.
- It keeps the last 128 lines of what commands answered.
- The replay shows only what FLOPOS itself is doing. It never shows the laptop's BIOS at work, or the screen being drawn.
