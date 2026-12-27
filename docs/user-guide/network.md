# The network

FLOPOS gets on a wired network, finds names, pings, and fetches the time.
This page explains the IPv4 network, DHCP and DNS features.

## Network Card

A **3Com 3C589** Ethernet PC Card in either slot, with its dongle and a
network cable.

- FLOPOS switches the card on the first time anything needs the network.
- The first program that needs it says so while it joins and sets the clock.
- The `net` command switches the card on by hand and says what it found.
- *"The card is up, but nothing is plugged into it"* with a cable in: push the dongle fully in and check the switch port's light.

## `network`: address, DHCP and DNS

![The network menu, in the emulator](../images/network.png)

### What it shows

| Row | What it is |
|---|---|
| **card** | The card found. |
| **link** | Whether a cable is in. |
| **setting** | Automatic (DHCP: the network hands out the rest) or by hand. |
| **address** | The laptop's own IPv4 address. |
| **mask** | The network's mask. |
| **gateway** | The way out of your network. |
| **names** | The name server (DNS). |

### Keys

| Key | What it does |
|---|---|
| **Tab**, **Shift-Tab** | The next row or button, or the one before. |
| **Enter** | Changes the setting, edits an address, or presses a button. |
| **Esc** | Undoes what you are typing. Otherwise leaves. |

### Buttons

| Button | What it does |
|---|---|
| **apply** | Uses what the menu shows. |
| **ask again** | Asks the network for an address again. |
| **close** | Leaves. |

### Automatic (DHCP)

1. On **setting**, press Enter until it says automatic.
2. Choose **ask again**.

### By hand

1. On **setting**, press Enter until it says by hand.
2. Tab to **address**. Press Enter, type it, press Enter.
3. The same for **mask** and **gateway**.
4. **names** too, if you want names found. It may stay empty.
5. Choose **apply**.

Settings made by hand are kept on the floppy for next time.

### From the prompt

| Command | What it does |
|---|---|
| `ip` | Shows address, mask, gateway and name server. |
| `ip 192.168.1.50 255.255.255.0 192.168.1.1` | Sets address, mask and gateway by hand. |
| `ip dhcp` | Asks the network again. |
| `ip names ADDR` | Picks another name server. |
| `ping example.com` | Times four answers. |
