/* ===========================================================================
 * drives.h -- what the user is told about the drives (drives.c): their
 * names, and the line a copy or a save shows as it goes.  For every app
 * that puts files on a drive or lets you choose one (the inventory,
 * browzer's save, owl's chooser).
 * ===========================================================================
 */
#ifndef DRIVES_H
#define DRIVES_H
#include "app.h"

/* A failed file operation is said in this colour, whatever the mood. */
#define DRIVES_FAIL A_RED

/* The drive's name: d as inv_drive counts them (0 the one FLOPOS started
 * from, 1 the other), 2 the CD; hard as disk_hard says.  "FDD", "HDD"
 * or "CD". */
const char *drive_word(int d, int hard);

/* name (a FLOPOS string) cut to `room` letters, a ~ for the rest; out
 * holds 1024 bytes. */
void name_cut(char *out, const char *name, int room);

/* "Copying Dust.mp3 from CD to HDD:/Music... 45%": verb, the last part of
 * path cut to leave the line `width` letters (12 at least), then tail as
 * it is.  out holds cap bytes. */
void progress_text(char *out, int cap, const char *verb, const char *path, const char *tail, int width);

#endif
