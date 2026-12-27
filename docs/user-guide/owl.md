# owl

FLOPOS's book reader, for EPUB, PDF and text files. `OWL.APP` on the floppy.

## Contents

| Section | Parts |
|---|---|
| [Controls](#controls) | Keys for EPUB, PDF and text |
| [Usage examples](#usage-examples) | [Open a book](#open-a-book) |
| [Features](#features) | [What owl reads](#what-owl-reads) · [Your place](#your-place) · [Limitations](#limitations) |

![owl showing a page of The Tale of Benjamin Bunny, a PDF: three lines of text above a picture of a cat asleep on a basket](../images/owl.png)[^1]

## Controls

| Key | EPUB | Text | PDF |
|---|---|---|---|
| Left / Right<br>Space, PgUp / PgDn | Turns a page | Turns a page | Turns a page.<br>Zoomed in, scrolls sideways first |
| Up / Down | Moves a line | Moves a line | Moves down / up the page, then on |
| Home / End | Start / end | Start / end | First / last page |
| G | To a percent: `50` is halfway | To a percent: `50` is halfway | To a page, or a percent: `50%` |
| B | Bookmarks the page | Bookmarks the page | Bookmarks the page |
| Shift-B | Back to the bookmark | Back to the bookmark | Back to the bookmark |
| C | Table of contents, in a pane at the left | — | Table of contents, or a list of pages, in a pane at the left |
| O | Drives, folders and books | Drives, folders and books | Drives, folders and books |
| + / - | — | — | Zooms in / out, down to the whole page |
| T | — | — | The page's words as text, and back |
| Esc | Leaves owl | Leaves owl | Leaves owl |

- **B** again removes the bookmark.
- In the table of contents, **Enter** goes there.
- In the list of drives, **Enter** opens and **Backspace** goes up.
- The zoom is kept for next time.
- A heavy PDF page can take a while to draw: keys work meanwhile, without waiting for it.

## Usage examples

### Open a book

1. Type `owl` alone. It lists the drives (FDD, HDD, CD), their folders and their books.
2. Pick one with **Up** / **Down** and press **Enter**.

![owl's list of books in a folder on the floppy](../images/owl-open.png)

Or name it straight away: `owl books/story.epub`. **Enter** on a book in the inventory opens it in owl too.

## Features

### What owl reads

| Kind | How it shows |
|---|---|
| EPUB | Opens on its cover, like a book.<br>Headings, indents, bold, italic, lists and tables as text.<br>JPEG and PNG pictures in colour. |
| PDF | Its real pages in greys, with the text filling the window's width.<br>Scanned books too, though many show grey boxes instead of pages: see Limitations[^2].<br>The next page is drawn while you read. |
| Text | A `.TXT` is wrapped at words, in lines of up to 80 letters.<br>An `.NFO` keeps its lines as they are, and DOS's box art is drawn whole. |

### Your place

owl remembers your place and your bookmark in each book across restarts. They are kept in
`OWL.TXT` on the floppy.

### Limitations

- No PDFs locked with a password.
- No colour in PDFs: every colour is shown as a grey.
- No PDF pictures in JPEG 2000, JBIG2 or fax form, which many scanned books use: they show as grey boxes.
- A book of any size opens, but a single chapter over 2.5 MB unpacked is skipped, and owl says so.

[^1]: *The Tale of Benjamin Bunny* by Beatrix Potter (1904), public domain, from [Project Gutenberg](https://www.gutenberg.org/ebooks/14407).
[^2]: [Limitations](#limitations)
