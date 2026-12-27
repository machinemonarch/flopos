/* install.c: FLOPOS onto a hard disk, for decreasemehere.c. */
void        inst_api(const Api *api);
int         inst_install(int dev, void (*note)(int stage, int pct));    /* Full Delulu */
int         inst_flopos(int dev);        /* FLOPOS is on that disk */
int         inst_upgrade(int dev, void (*note)(int stage, int pct));    /* Promote me */
int         inst_floppy(int dev, int there);   /* 1 the floppy is FLOPOS's (which ones); -1 none, -2 not FLOPOS's, 0 unread */
const char *inst_fver(void);             /* which FLOPOS the floppy is, "" not known */
const char *inst_hver(void);             /* and disk dev, after inst_floppy with there */
int         inst_cmp(const char *a, const char *b);   /* 1 a newer, 0 same or not known, -1 older */
const char *inst_why(void);
const char *inst_now(void);              /* the file being copied */
