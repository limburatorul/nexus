/* Files copied in Explorer follow input to the other PC and land on its clipboard for Ctrl+V. */
#ifndef FILES_H
#define FILES_H

#include <windows.h>

/* Posted to the UI window. lParam is malloc'd and freed by the receiver of the message. */
#define WM_FILES_NOTE (WM_APP + 20) /* lParam: wchar_t text for the Files page */
#define WM_FILES_DONE (WM_APP + 21) /* lParam: received top-level paths, NUL-separated, double-NUL ended */

/* send: puts one message on the link to PC `to` and says whether that link is still up (any thread).
 * channel: whether PC `to`'s own files connection is up, so a copy cut off by a dropped link can carry on. */
void files_init(HWND ui, BOOL (*send)(int to, const unsigned char *msg, int len), BOOL (*channel)(int to));
/* Sends the files of a CF_HDROP to PC `to` on a background thread; FALSE while a transfer is still running.
 * v8: `to` runs Nexus 0.8 or later, which can cancel and carry on after a dropped link. */
BOOL files_send(HDROP drop, const wchar_t *peer, int to, BOOL v8);
/* Network thread: one MSG_IS_FILE message from PC pc; files_abort when the link drops mid-way. */
void files_receive(int pc, const unsigned char *msg, int len);
void files_abort(void);
/* UI thread: stops the copy going out and the one coming in, and tells the other PC. */
void files_cancel(void);
/* The running copy's progress, 0..100, or -1 when none runs. */
int files_progress(void);

#endif
