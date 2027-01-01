// The helper: what its two ends, helper_win.c and host_win.c, know of each other.
//
// Windows shows the prompts for an administrator, the lock screen and the sign-in screen on a desktop of
// their own. No ordinary program sees that one, and none may touch the windows of a program that runs as
// administrator. So, if the owner wants it, a second process with the rights of Windows itself does these
// two things during a visit: it passes on the visitor's input, and it copies that other desktop. It never
// hears from the network, and it only answers to the very same program.
#pragma once
#include "../bd_queue.h"

enum {
    // To the helper, along with BD_KEY, BD_TYPED, BD_BUTTON, BD_MOVE and BD_WHEEL. Positions are pixels of the desktop.
    HELP_RELEASE = 100, // a: let go of the mouse buttons (1), the keys (2) or both (3)
    HELP_WAKE = 101,    // the screen may be asleep
    HELP_LOOK = 102,    // a: copy the other desktop, by a number of its own for each time this is asked, or 0 to stop. b: display, c: draw the pointer, d: key of the display
    HELP_DO = 103,      // a: BD_ACT_*, b: do it, or stop
    HELP_CARRY = 104,   // a: press the left button at c, d, or let go of it: there (b), or where the pointer is. HELP_RELEASE leaves this one alone
    // From the helper, along with BD_CURSOR.
    HELP_CANVAS = 110,  // a: a shared texture, as a handle of the one who asked. b: how it is turned. c, d: as below
    HELP_PICTURE = 111, // there is a new picture in it. ts: when it was made, c: key of the display it shows, d: `a` of the HELP_LOOK it answers
    HELP_HAND = 112,    // someone here is using the mouse
    HELP_BLOCK = 113    // a: the mouse and the keyboard here do nothing
};

typedef struct {
    HANDLE canvas; // a new one, which the caller has to close, or NULL
    uint32_t turn, ts;
    uint32_t key;  // of the display it shows, as in BdDisplay
} BdHelped;

// For the program that serves the visitor.
void bd_helper_want(int on);               // someone is visiting
int bd_helper_ask(BdEvent e);              // 0: there is no helper
int bd_helper_picture(BdHelped *p);        // 1: there is one since the last call
int bd_helper_here(void);

// For the helper.
extern int bd_helping;                     // this process is the helper
void bd_helper_tell(BdEvent e, const void *data, uint32_t len);
uint32_t bd_helper_give(HANDLE mine);      // hands a handle over, and says what it is called there
void bd_helper_secure(void);               // has the service press Ctrl+Alt+Del
int bd_follow(HDESK *mine);                // puts this thread on the desktop with the input. 0: cannot, 1: is there, 2: just got there

// In host_win.c.
void bd_wake(void);                        // there is something new for the capture thread
void bd_act(const BdEvent *e);             // does to this computer what a visitor asks
void bd_look(const BdEvent *e);            // HELP_LOOK
int bd_is_shared(void);                    // this computer's screen is being shared, and not a test picture
int bd_shared_place(int32_t x, int32_t y, POINT *at, RECT *screen); // where 65535ths of the shared display are, and that display. 0: it is only a test picture
int bd_carry(int on, const POINT *at);     // presses the left button there, so that files hang from it, or lets go of it, there or where the pointer is (NULL). In between no visitor does. 0: it cannot, or nothing hung there

// In act_win.c.
void bd_blocked(int on);                   // the helper said so, or is gone
void bd_help_do(const BdEvent *e);         // HELP_DO. This and the next one: in the helper, on the thread that hears of the visitor's input
DWORD bd_help_wait(void);                  // looks after what it does. For how long that thread may then wait, in ms
uint32_t bd_press_secure(void);            // Ctrl+Alt+Del, in the service. 0, or the error

// In point_win.c.
void bd_point_clicked(POINT at);           // by someone here. Never waits

// In hand_win.c.
void bd_hand_felt(void);                   // the helper saw someone use the mouse

// In helper_win.c: the copy of this program that only administrators can change. Both services start it.
BOOL bd_program(WCHAR path[MAX_PATH]);     // where it is, or would be
int bd_program_is_ours(void);              // it is there, and the very same program
uint32_t bd_program_put(void);             // makes it that. These three: 0, or the error
uint32_t bd_program_drop(void);            // unless one of the services still needs it
uint32_t bd_helper_add(const WCHAR *program);
HANDLE bd_system_token(DWORD session);     // the rights of this program, for one in another session. NULL: refused

// In wall_win.c.
#define BD_DOOR L"BloodDesk in the background" // the firewall's rule for that copy
uint32_t bd_wall(void);                    // BD_WALLED, BD_PUBLIC or 0. What it knew a moment ago, so never waits
uint32_t bd_wall_door(const WCHAR *title, const WCHAR *program, int on); // sets or removes that rule. 0, or the error

// In service_win.c.
int bd_is_system(void);                    // this program runs with the rights of Windows itself
int bd_has_system(HANDLE process);         // and that one does
int bd_service_there(void);
int bd_service_pause(void);                // waits until it has stopped. 0: there is none
uint32_t bd_service_resume(void);
BOOL bd_service_origin(WCHAR path[MAX_PATH]); // the program that set it up, which the owner starts
void bd_service_note(void);                // makes this program that, if none is known and its owner asks

// In sys_win.c.
char *bd_file_paths(HGLOBAL drop, size_t *len); // what CF_HDROP has: every path in UTF-8, each with a zero after it. The caller frees it. NULL: there is none
int bd_is_admin(void);
uint32_t bd_as_admin(const WCHAR *words);  // runs this program with `words` as administrator, and waits. 0, or the error
