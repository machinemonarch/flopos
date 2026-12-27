# Security policy

## First, what FLOPOS is

FLOPOS is not meant to be an everyday operating system. It is an art
project: a test of what an AI can build and of what a 1996 Toshiba laptop
can still do. It is a cyber-psychedelic
sandbox, a playground for ideas on how to bridge old hardware with the
modern technology.

FLOPOS is serious where it talks to the world: its network code and file
readers are fuzz-tested, and its TLS uses post-quantum key exchange. It is
carefree at home: there is no login and no accounts, and whoever sits at
the keyboard is in charge. That is on purpose. It comes with no
guarantee, so don't trust it with anything that matters.

## Reporting a problem

Report it privately: on this repository's Security tab, press **Report a
vulnerability**. A fix is welcome as a pull request once it is safe to
show.

Please say:

- What you found, and what it lets someone do.
- Which version (`version` at the prompt says, as does the top line of
  every program).
- How to make it happen again.

I intend to read every report but keep in mind that FLOPOS is made by one person
and an AI, with no bounty and no promise of how quickly an answer comes.

## Which versions

Only the newest release is fixed.

## What is protected, and what is not

- **The network.** Secure pages use TLS 1.3 with post-quantum key
  exchange, or TLS 1.2 for older sites, limited to the ciphers Chrome
  still offers. Every site must prove who it is[^1].
- **Programs.** Each app runs behind a wall: it can touch only its own
  memory and must ask the system for everything else[^2].
- **Scripts.** A page's scripts run only on sites you allow, in an
  isolated JavaScript engine room.
- **Tapes.** maelcum can encrypt and read back a backup with a passphrase[^3].
- **Not the floppy or the card.** Your files are plain FAT files that any
  computer can read. That is on purpose: whoever holds the disk holds
  your files.

[^1]: [Protections: TLS/SSL](docs/design/protections.md#tlsssl-in-transit)
[^2]: [Protections: the wall](docs/design/protections.md#the-wall-memory-protection)
[^3]: [maelcum: encryption](docs/user-guide/maelcum.md#encryption)
