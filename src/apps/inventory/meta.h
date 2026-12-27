/* meta.h -- what a file holds, from its own bytes (meta.c). */
#ifndef META_H
#define META_H
/* The reader the inventory hands in: up to n bytes of the file from `at`
 * (always a multiple of 2048, n 4096) into buf; how many came, fewer at
 * the file's end; less than 0 to stop (a key was pressed). */
typedef int (*MetaRead)(u32 at, u8 *buf, u32 n);

/* For the file called name, size bytes long: what it says it is (a
 * song's title, artist, album and year) and what it is (its length,
 * rate and channels; a picture's size; a document's pages), as two
 * FLOPOS strings with a '\n' between them, in out (cap bytes).  1: there
 * is something to say; 0: nothing; -1: the reader said stop. */
int meta_describe(const char *name, u32 size, MetaRead rd, char *out, u32 cap);
#endif
