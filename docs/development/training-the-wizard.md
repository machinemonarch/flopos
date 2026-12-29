# Training the wizard

The wizard is a Tiny Language Model (TLM), trained on a PC. Only the finished file, `data/wizard.wiz`, goes on the floppy, and since that file is in the repository, building FLOPOS needs none of this.

## Contents

| Section | Parts |
|---|---|
| [What you need](#what-you-need) | |
| [Usage examples](#usage-examples) | [Train a new wizard](#train-a-new-wizard) · [Try him in the emulator](#try-him-in-the-emulator) |
| [The tools](#the-tools) | |
| [How he is made](#how-he-is-made) | [What he reads](#what-he-reads) · [The TLM](#the-tlm) · [His weights](#his-weights) · [Marks in his lines](#marks-in-his-lines) |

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

Seven sets of lines written for FLOPOS in `voice.py`, evenly mixed, make up 95% of his training.\
The other 5% is two public-domain books, Shakespeare and the Jargon File. He can only babble in their manner.

The flavours' inspirations are credited in [references.md](../project/references.md#inspiration-for-the-wizard).

### The TLM

He is a transformer of about 240,000 weights. He writes a line by guessing the next word piece from the ones he has already written, and goes on until the line ends.

| Part | Size | What it does |
|---|---|---|
| Vocabulary | 512 word pieces | Holds everything he can write with. Common words such as "kettle"<br>are one piece, and he puts the others together from several. |
| Width | 96 numbers | Every word piece is turned into a list of 96 numbers,<br>and those lists are what he calculates with. |
| Layers | 3 | Work on those numbers one after the other,<br>each building on the result of the one before. |
| Attention heads | 4 in each layer | Look back at the pieces already written and pick out the ones that matter.<br>Each head works with 24 of the 96 numbers. |
| Feed-forward | 128 wide | Works on each piece by itself, after the heads of that layer. |
| Context | 64 pieces | Limits how far back he can see, and how long a line can get. |

No head has a job of its own that can be named. The first layer mostly looks at the last few pieces, and the other two look further back along the line.

### His weights

Each weight is stored as int8, which is one byte, and each row of weights shares one scale to multiply them by. That makes the file about 253 KB, where ordinary four-byte weights would take 944 KB of the floppy. FLOPOS turns them back into four-byte numbers in memory when it starts.

Rounding the weights to one byte can make a model worse. The last fifth of the training is therefore quantization-aware, which means that it is done with the weights already rounded, so that he learns to cope with it.

The file is in a format of its own, described at the top of [wizsay.c](../../src/kernel/wizsay.c).
### Marks in his lines

| Mark | What it means |
|---|---|
| `@` | FLOPOS puts the typed word here. He never reads it himself. |
| A lone `?` at the start | The line is a riddle.<br>The lock screen starts him on that piece and leaves it unsaid. |
