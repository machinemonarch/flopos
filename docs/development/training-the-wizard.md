# Training the wizard

The wizard is a Tiny Language Model (TLM), trained on a PC. Only the finished file, `data/wizard.wiz`, goes on the floppy, and since that file is in the repository, building FLOPOS needs none of this.

## Contents

| Section | Parts |
|---|---|
| [What you need](#what-you-need) | |
| [Usage examples](#usage-examples) | [Train a new wizard](#train-a-new-wizard) · [Try him in the emulator](#try-him-in-the-emulator) |
| [The tools](#the-tools) | |
| [How he is made](#how-he-is-made) | [What he reads](#what-he-reads) · [The TLM](#the-tlm) · [Marks in his lines](#marks-in-his-lines) |

## What you need

| Thing | Used by | Used for |
|---|---|---|
| PyTorch | [train.py](../../tools/wizard/train.py) | Training the TLM. |
| numpy | [check.py](../../tools/wizard/check.py) · [speak.py](../../tools/wizard/speak.py)<br>[enginetest.py](../../tools/wizard/enginetest.py) | Working out the wizard's scores in Python on Linux. |
| An internet connection | [corpus.py](../../tools/wizard/corpus.py) | Fetching two books from Project Gutenberg. |
| A graphics card | [train.py](../../tools/wizard/train.py) | Speeds up training. Without one, the CPU does it. |

PyTorch and numpy go in an environment of their own. Make it once:

```sh
python3 -m venv ~/.cache/flopos-wizard/venv
~/.cache/flopos-wizard/venv/bin/python -m pip install torch numpy
```

## Usage examples

### Train a new wizard

The books and the TLM stay in `~/.cache/flopos-wizard`, outside the repository.

1. Set a variable for the folder:

   ```sh
   W=~/.cache/flopos-wizard
   ```

2. Download the complete Shakespeare and the Jargon File from Project Gutenberg (listed in `corpus.py`),\
   and cut them into plain sentences, one on each line:

   ```sh
   tools/wizard/corpus.py $W/corpus
   ```

3. Write his own lines:

   ```sh
   tools/wizard/voice.py $W/corpus
   ```

4. Train the TLM, a small transformer, on all those lines. It is saved as `wizard.bin`, in the form FLOPOS reads:

   ```sh
   $W/venv/bin/python tools/wizard/train.py $W/corpus $W/wizard.bin
   ```

   Each run gives a slightly different wizard.

5. Check that the wizard fits on the floppy and speaks in whole sentences of real words:

   ```sh
   $W/venv/bin/python tools/wizard/check.py $W/wizard.bin $W/corpus
   ```

6. Hear ten of his lines:

   ```sh
   $W/venv/bin/python tools/wizard/speak.py $W/wizard.bin 10
   ```

7. Check that FLOPOS's wizard code, `wizsay.c`, gives the same scores as `speak.py`:

   ```sh
   $W/venv/bin/python tools/wizard/enginetest.py $W/wizard.bin
   ```

8. Put him on the next floppy:

   ```sh
   cp $W/wizard.bin data/wizard.wiz
   ```

### Try him in the emulator

1. Build an image that starts with the wire on. See [testing.md](testing.md#running-a-test):

   ```sh
   make BUILD=build/mytest DIST=build/mytest/dist WIRE=1
   ```

2. Type a word FLOPOS does not know, and wait for the wizard to answer:

   ```sh
   test/bench/bench.py build/mytest/dist/flopos.img build/mytest/out 'type:blorp\n=>\[wizard\]'
   ```

## The tools

All in `tools/wizard/`. Each prints `ok` or `FAILED`, apart from `speak.py`, which prints his lines.

| Tool | What it does |
|---|---|
| [corpus.py](../../tools/wizard/corpus.py) | Fetches the complete Shakespeare and the Jargon File.<br>Makes each a file of single sentences, one on each line. |
| [voice.py](../../tools/wizard/voice.py) | Writes the wizard's own lines, in seven flavours. |
| [train.py](../../tools/wizard/train.py) | Learns a small vocabulary of word pieces and trains the TLM on a mix of the lines.<br>`--steps N` sets how long it trains. Without it, 30,000 steps. |
| [check.py](../../tools/wizard/check.py) | Has him say 300 lines and measures them: they end, use real words,<br>don't repeat and don't recite the books. The file must fit its share of the floppy.<br>`-v` prints every figure. |
| [speak.py](../../tools/wizard/speak.py) | Has him say lines, scoring them the way FLOPOS does.<br>`--riddle` has him ask riddles. |
| [enginetest.py](../../tools/wizard/enginetest.py) | Checks FLOPOS's engine, [wizsay.c](../../src/kernel/wizsay.c), against `speak.py`, score by score. |

## How he is made

### What he reads

Seven sets of lines written for FLOPOS in `voice.py`, evenly mixed, and two public-domain books:\
Shakespeare and the Jargon File, given a twentieth of the training. He can only babble in their manner.

The flavours' inspirations are credited in [references.md](../project/references.md#inspiration-for-the-wizard).

### The TLM

A transformer of about 240,000 weights: 512 word pieces, 3 layers, 96 wide, 64 pieces of memory.\
Each weight is one byte, so the file is under 256 KB. The last fifth of training is done already rounded.

### Marks in his lines

| Mark | What it means |
|---|---|
| `@` | FLOPOS puts the typed word here. |
| A lone `?` at the start | The line is a riddle.<br>The lock screen starts him on that piece and leaves it unsaid. |
