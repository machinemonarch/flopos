# scribe

Scribe is a small word editor where you can write down what grinds your
gears. `scribe` starts a new document; `scribe letter` opens `LETTER.MD`
from your inventory[^1], or creates it if it doesn't exist yet.

![scribe with an angry letter open, in the emulator](../images/scribe.png)

Every letter your keyboard types goes in: Latin with its accents, Cyrillic,
Hebrew and Yiddish (right to left) and Japanese katakana[^2]. Documents are saved as Markdown in UTF-8, readable on any computer.

## Styles

| Key | Style | How it looks |
|---|---|---|
| **Ctrl-B** | Bold | **bold** |
| **Ctrl-I** | Italic | *italic* |
| **Ctrl-U** | Underline | <ins>underline</ins> |
| **Ctrl-T** | Title | **Centred and bold** |
| **Ctrl-1** | Heading 1 | **<ins>Bold and underlined</ins>** |
| **Ctrl-2** | Heading 2 | **Bold** |
| **Ctrl-3** | Heading 3 | **Bold**, in colour |
| **Ctrl-4** | Heading 4 | In colour |
| **Ctrl-0** | Body | Plain |
| **Ctrl-P** | The paragraph's next style, round all six | |

Bold, italic and underline go on the selection, or on what you type next.
Enter after a title or heading starts an ordinary paragraph.

## Moving and editing

| Key | What it does |
|---|---|
| **Arrows** | Move by letter and line. |
| **Ctrl-Left**, **Ctrl-Right** | By word. |
| **Ctrl-Up**, **Ctrl-Down** | By paragraph. |
| **Home**, **End** | The line's start or end. |
| **Ctrl-Home**, **Ctrl-End** | The document's start or end. |
| **PgUp**, **PgDn** | A screen. |
| **Shift** with any of those | Select. |
| **Ctrl-A** | Select everything. |
| **Backspace**, **Delete** | Remove a character, or the selection. With **Ctrl**, a word. |
| **Ctrl-C**, **Ctrl-X**, **Ctrl-V** | Copy, cut, paste. Styles are kept inside scribe; the clipboard is shared with the shell and browzer, as plain text. |
| **Ctrl-Z** | Undo, sixteen steps. |
| **Ctrl-Y**, **Ctrl-Shift-Z** | Redo. |
| **Tab** | Four spaces. |

## The Markdown view

**Ctrl-M** shows the document as the text it is saved as, marks dimmed,
and lets you edit it there; Ctrl-M again goes back.

![The same letter in the Markdown view](../images/scribe-markdown.png)

### The marks

Type the marks yourself. Or press a key from [Styles](#styles): it types
them for you.

| You type | It is | How it looks |
|---|---|---|
| `% Title` | Title | **Title** |
| `# Heading` to `#### Heading` | Heading 1 to 4 | **<ins>Heading</ins>** |
| `**text**` | Bold | **text** |
| `*text*` | Italic | *text* |
| `<u>text</u>` | Underline | <ins>text</ins> |
| `\*`, `\<`, `\\` | A real star, bracket or backslash | *, <, \ |

Each line is one paragraph.

## Saving

| Key | What it does |
|---|---|
| **Ctrl-S** | Save. A new document asks for a name first. |
| **Ctrl-O** | Open, from the inventory. |
| **Ctrl-N** | A new document. |
| **Esc** | Leave. With unsaved changes it asks first; Esc again leaves without saving. |

- A name can be 57 letters long.
- `.md` is added for you.
- Select, copy, cut and paste work in the name too.

A `*` after the name means unsaved changes. Documents hold up to 80,000
letters each and go into the folder `scribe` was opened for: `scribe
notes/plan` keeps `PLAN.MD` in `NOTES`.

## Text files

A `.TXT` or `.NFO` opens as the plain text it is: no styles, no
Markdown.

scribe reads modern text files (UTF-8) and old ones from Windows
(Windows-1252) and DOS (code page 437), box art included. A file keeps the one encoding it came in when
you save it.

A text file over 80,000 letters is too big for scribe to edit. It shows
the first part and won't let you change it. To read the whole file, open
it in `owl`.

[^1]: [inventory](inventory.md)
[^2]: [Keyboards](commands.md#keyboards)
