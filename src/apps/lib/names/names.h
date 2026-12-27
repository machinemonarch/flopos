/* ===========================================================================
 * names.h -- names a FAT disk can keep (names.c): the inventory's copies
 * off a CD, and what browzer saves from the web.
 * ===========================================================================
 */
#ifndef NAMES_H
#define NAMES_H
#include "app.h"

#define NAME_BYTES 1024                  /* a name's bytes: 255 letters, 4 bytes each at most */

/* in (a FLOPOS string) as out, a name a FAT disk keeps: the signs Windows
 * forbids, letters FLOPOS has no number for, a dot first, a dot or space
 * last, a device's name (CON, NUL ...) and in a folder's name a dot made
 * "_"; more than 255 letters cut, its ending kept.  out holds NAME_BYTES.
 * The first reason it was changed, as words, or 0 when it was not. */
const char *name_keep(char *out, const char *in, int folder);

#endif
