/* ga_update.h â€” optional downloads and update check from inside the game menu (Windows).
 *
 * The work is done by the headless helper windows/downloads.ps1, started without a
 * window; it reports progress through a one-line status file "state|percent|detail".
 * The menu only starts jobs and polls them every frame. */
#ifndef GA_UPDATE_H
#define GA_UPDATE_H

#define GA_APP_VERSION "0.9.1"     /* version of this build; compared with the latest release tag */

enum { GA_UPD_HD = 0, GA_UPD_PC6, GA_UPD_RELEASE, GA_UPD_CHECK, GA_UPD_N };
enum { GA_UPD_IDLE = 0, GA_UPD_RUN, GA_UPD_DONE, GA_UPD_ERROR };

typedef struct GaUpdJob {
    int state;           /* GA_UPD_* */
    int pct;             /* 0..100 */
    char detail[512];    /* step name, release tag, saved file or error message */
} GaUpdJob;

int  ga_update_available(void);              /* 1 if the helper script exists (Windows) */
int  ga_update_start(int action);            /* 1 = started */
void ga_update_poll(int action, GaUpdJob *out);
int  ga_update_busy(void);                   /* 1 while a download/install job runs */
/* After GA_UPD_CHECK finished: 1 if the latest release is newer than GA_APP_VERSION;
 * `tag` receives the release tag. */
int  ga_update_newer(char *tag, int tag_size);

/* 1 if the optional pack is installed: which = 0 regular HD pack, 1 PC 6x backgrounds */
int  ga_update_pack_installed(int which);
/* Starts a new copy of the game with the same command line (call, then exit). */
void ga_update_restart(void);

#endif
