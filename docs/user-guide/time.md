# The time

The clock sets itself. You don't have to do anything.

- **When:** at the first connection after the network[^1] gives an address.
- **How long:** within 45 seconds.
- **From where:** signed time servers first (NTS).
- **Which time:** Swedish time, until you pick another zone. We are the land of the midnight sun, which means we know the time best.

If nothing answers, the clock keeps its own time.
It never goes back before the time `bye` wrote.

`time` at the prompt shows the time, the date and the clock's battery.

![time at the prompt, in the emulator](../images/time.png)

## Signed time

- The time server proves who it is, as a secure site does.
- It signs every answer.
- So nobody on the network can wind the clock back.

## `clock`: the settings

![The clock menu, in the emulator](../images/clock.png)

### What it shows

| Row | What it is |
|---|---|
| **now** | The time and date. |
| **last set** | Where the time last came from. |
| **zone** | Your time zone, as hours from world time (UTC). |
| **summer** | Summer time: Europe's, or none. |
| **trust** | How far to trust the network. |
| **signed** | Three signed time servers, asked in order. |
| **plain** | The unsigned time server that would be asked, if any. |
| **set it now** | Asks for the time right away. |
| **close** | Leaves. |

### Keys

| Key | What it does |
|---|---|
| **Tab**, **Shift-Tab** | The next row or button, or the one before. |
| **Enter** | Changes the row, or presses a button. |
| **Left**, **Right** | On **zone**: a quarter of an hour back or on. |
| **Esc** | Undoes what you are typing. Otherwise leaves. |

Every change is kept on the floppy at once.

### Setting your time zone

1. On **zone**, press Enter. Each press adds an hour.
2. For a zone on a half or quarter hour, press Left or Right.
3. Tab to **summer**. Enter switches between Europe's summer time and none.

The clock moves with the zone as you change it.
After +14:00 the zone goes round to -12:00.

| Place | zone | summer |
|---|---|---|
| Stockholm, Berlin, Paris | UTC +1:00 | Europe's |
| London, Lisbon | UTC +0:00 | Europe's |
| Helsinki, Athens | UTC +2:00 | Europe's |
| New York | UTC -5:00 | none |
| Kathmandu | UTC +5:45 | none |
| Tokyo | UTC +9:00 | none |

Summer time outside Europe is done by hand.
Where it has its own dates (the USA, Canada, Australia), set **summer** to none and move the zone an hour yourself, twice a year.
Doing that by itself is on the roadmap[^2].

### Trust

**trust** has three settings. Enter goes to the next.

| Trust | Where the time may come from |
|---|---|
| **signed only** | The signed servers. |
| **signed, then the network's** | Signed first. Then the time server your own network names (plain NTP). The default. |
| **signed, then any** | Signed first. Then any time server. |

### Changing a signed server

1. Tab to it.
2. Press Enter and type the server's name.
3. Press Enter to keep it, or Esc to undo.

[^1]: [The network](network.md)
[^2]: [Roadmap](../project/roadmap.md)
