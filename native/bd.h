// The whole surface between BloodDesk and an operating system. mac/*.m and win/*.c each implement it, except for the
// cryptography at the end, which is crypt.c on both. Everything else, including all handling of untrusted network
// data, is Blood.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Events the host side raises.
enum {
    BD_VIDEO = 1,       // a: key frame, b: codec, c: key of the display, d: how long the processor took to encode it, in us, or 0 if it did not, ts: capture time, payload: length-prefixed units
    BD_AUDIO = 2,       // payload: 5 ms of 48 kHz stereo s16, or nothing when silence follows. On BD_SOUND's queue
    BD_CLIPBOARD = 3,   // payload: UTF-8
    BD_CURSOR = 4,      // a: w << 16 | h, b: hot x << 16 | hot y, c: scale, payload: RGBA. w = 0 hides it
    BD_DISPLAYS = 5,    // displays came, went or changed
    BD_CAPTURE_LOST = 6, // capture stopped by itself
    BD_AWAY = 7,        // a: what only the helper could reach, and there is none. 1: the screen, 2: the program in front, 0: nothing
    BD_PICTURE = 8,     // payload: PNG. Something copied is raised as this or as BD_CLIPBOARD, never as both
    BD_PARCEL = 9       // a: a parcel, b: BD_PARCEL_*, c: item, payload: a path. On the queue of bd_files_side
};
// What becomes of a parcel, which is what a visitor drops here at one time. The system pulls it now, or cannot. Something
// takes it: on macOS one item after the other, each for its own path, and on Windows all of it, which bd_parcel_put gives
// it. Nothing takes it. Whatever took it has all that it wanted: c is how many files it left out, not counting empty ones.
// The next three are clicks on its card: ACCEPTED has the folder. With LANDED there is no parcel yet, and a and c are
// what bd_clipboard_offer was told: what stands in for those files was pasted into the folder that comes with it.
enum { BD_PARCEL_LIFTED = 1, BD_PARCEL_STUCK = 2, BD_PARCEL_TAKEN = 3, BD_PARCEL_SPURNED = 4, BD_PARCEL_FETCHED = 5, BD_PARCEL_ACCEPTED = 6, BD_PARCEL_DECLINED = 7, BD_PARCEL_CANCELLED = 8, BD_PARCEL_LANDED = 9 };
// Events the viewer side raises. BD_CLIPBOARD and BD_PICTURE are shared.
enum {
    BD_KEY = 20,        // a: HID usage, b: down
    BD_BUTTON = 21,     // a: button, b: down, c: x, d: y
    BD_MOVE = 22,       // c: x, d: y, in 65535ths of the picture
    BD_WHEEL = 23,      // a, b: dx, dy as i32, in tenths of a point
    BD_BLUR = 24,       // the window lost the keyboard: let go of everything
    BD_MENU = 25,       // a: BD_MENU_*, b: value
    BD_DECODE_FAILED = 26,
    BD_SHOWN = 27,      // while something is measured. ts: capture time, a: decoded at, b: presented at
    BD_POKE = 28        // nothing happened: whoever waits should look around
};
// Files from this computer over the picture. a: BD_DROP_*, c: x, d: y. HOVERS comes when they appear there, with their
// paths, each of which ends with a zero. After that they come as BD_MOVE.
enum { BD_DROP = 30 };
enum { BD_DROP_HOVERS = 1, BD_DROP_FALLS = 2, BD_DROP_LEAVES = 3 };
enum { BD_TYPED = 29 }; // only for bd_input. a: a character, whatever keys there are for it
enum { BD_MENU_PROFILE = 1, BD_MENU_SCALE = 2, BD_MENU_USES = 3, BD_MENU_DISPLAY = 4, BD_MENU_SWAP = 5, BD_MENU_STATS = 6, BD_MENU_SIZE = 7, BD_MENU_HDR = 8, BD_MENU_ACT = 9, BD_MENU_REFRESH = 10, BD_MENU_VOLUME = 11, BD_MENU_POINT = 12 };
// Events belong to a side: the host, or one of the views, which are 1 to BD_VIEWS. What the host hears has
// its own, so that it never waits for a picture to go out.
// FILES hears of files that visitors send here or take from here, FETCH of those from computers that someone here visits.
enum { BD_HOST = 0, BD_VIEWS = 8, BD_SOUND = 9, BD_FILES = 10, BD_FETCH = 11, BD_SIDES = 12 };
// No two parcels of this program have the same number, and the highest bit of it says who hears of it.
#define BD_FETCHED 0x80000000u
static inline uint32_t bd_files_side(uint32_t parcel) { return parcel & BD_FETCHED ? BD_FETCH : BD_FILES; }
// Window 0 has the tabs. A visit outside of it has the one with the number of its view, and a terminal one of those
// after them. The toolkit has no more than these.
enum { BD_WINDOWS = 16 };
// The HDR ones: 10 bits, BT.2020 colours, the PQ curve, limited range. The white of ordinary windows is
// always BD_WHITE nits, whatever it is on the screen that is shared, and is put at one's own white again.
// H.264 is for pictures up to 1920 x 1080, or the large one up to 4096 x 2160. The stream is the same.
// Where the graphics chip has no H.264, SOFT comes with the small one: the processor does the work. No event has it.
enum { BD_HEVC = 1, BD_HEVC_422 = 2, BD_AV1 = 4, BD_HEVC_HDR = 8, BD_AV1_HDR = 16, BD_HDR = BD_HEVC_HDR | BD_AV1_HDR, BD_H264 = 32, BD_H264_LARGE = 64, BD_AVC = BD_H264 | BD_H264_LARGE, BD_SOFT = 256 };
#define BD_WHITE 203
enum { BD_CAN_CAPTURE = 1, BD_CAN_CONTROL = 2, BD_WALLED = 4, BD_PUBLIC = 8 }; // the last two: the firewall keeps others out, or does so because this network counts as public
enum { BD_TAB_HOME = 0, BD_TAB_HANGS = 1, BD_TAB_OPENS = 2 }; // it goes to its place in the band, hangs from the mouse, or becomes the next window to open
// What a visitor can have this computer do. The last three only say something: BD_TYPED works, input is blocked, and
// after a restart someone can connect again without anyone here. As in src/wire.blood.
enum { BD_ACT_SECURE = 1, BD_ACT_LOCK = 2, BD_ACT_RESTART = 4, BD_ACT_BLOCK = 8, BD_ACT_TYPE = 16, BD_ACT_BLOCKED = 32, BD_ACT_RETURNS = 64 };
enum { BD_MINIMIZE = 1, BD_ZOOM = 2, BD_FILL = 3, BD_RAISE = 4 };
enum { BD_MONITOR_NONE = 0, BD_MONITOR_OFFERED = 1, BD_MONITOR_READY = 2, BD_MONITOR_OLD = 3 }; // OLD: it has to be set up again
enum { BD_HELPER_NONE = 0, BD_HELPER_OFFERED = 1, BD_HELPER_READY = 2, BD_HELPER_OLD = 3 }; // OLD: of another version
enum { BD_SERVICE_NONE = 0, BD_SERVICE_OFFERED = 1, BD_SERVICE_READY = 2, BD_SERVICE_OLD = 3, BD_SERVICE_BLOCKED = 4 }; // BLOCKED: the owner has to allow it first
// How this computer is shared in the background. OFF: its owner does not want that now. WAITING: it cannot yet. BUSY: someone is here.
enum { BD_TRAY_NONE = 0, BD_TRAY_OFF = 1, BD_TRAY_WAITING = 2, BD_TRAY_ON = 3, BD_TRAY_BUSY = 4 };
enum { BD_TRAY_FLIPPED = -1 }; // what bd_tray answers when the owner turned sharing on or off
enum { BD_GO_ON = 0, BD_END = 1, BD_END_SOON = 2 };
enum { BD_POINT_GONE = 0, BD_POINT_DOWN = 1, BD_POINT_MOVE = 2, BD_POINT_UP = 3 };

typedef struct {
    uint32_t kind, a, b, c, d, ts, len;
} BdEvent;

// A part of the desktop: in points on macOS, in pixels on Windows. y grows downwards on both.
typedef struct {
    int32_t x, y, w, h;
} BdPlace;

// What bd_displays calls a display, the same one tomorrow. UNKNOWN: the system did not say which monitor it is.
// NOBODYS: there is no monitor behind it, so it is only there for visitors, like our virtual one.
enum { BD_DISPLAY_UNKNOWN = 0, BD_DISPLAY_NOBODYS = 1 };
typedef struct {
    uint32_t w, h, hz;
    uint32_t hdr;         // it shows HDR now. From bd_screen: one of the screens here could
    uint32_t key;         // from bd_displays, as the rest
    BdPlace at;
} BdDisplay;

// The key for what the system calls a monitor.
static inline uint32_t bd_display_key(const uint8_t *id, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) h = (h ^ id[i]) * 16777619u;
    return h > BD_DISPLAY_NOBODYS ? h : h + 2;
}

// A tab, in points.
typedef struct {
    int32_t x, y, w;        // its place in the band, from the top left corner of its window. No width: it has none
    int32_t hold_x, hold_y; // where the mouse has it, from its own top left corner
    uint32_t live;          // its visit is connected
    int32_t minutes;        // and for how long. -1: it is not
    uint32_t window;        // whose place that is
    uint32_t shell;         // it is a terminal, and not a visit
} BdTabAt;

// Where a window may be let go to become a tab again, in points, and how that tab looks.
typedef struct {
    uint32_t home, top, high; // in which window, from there on, so many points high. 0: nowhere
    int32_t x, y, w, step;    // the first place for a tab there, as in BdTabAt, and how far it is to the next
    uint32_t tabs;            // how many there are already
    uint32_t rise;            // there is no strip for them yet. One comes up from the bottom of the window, so many points
    uint32_t there;           // and so much of one is there at the moment, on its way up or down
    uint32_t live;            // the rest is as in BdTabAt
    int32_t minutes;
    uint32_t shell;
    int32_t left;             // all that is from there on and so wide. 0: as wide as the window
    uint32_t wide;
} BdHome;

// How much sound from the other side waits to be played, 0 while nothing plays, and how often it has run out so far.
typedef struct {
    uint32_t held_us, gaps;
} BdHeard;

typedef struct {
    uint32_t display, codec, w, h, fps, kbps;
    uint32_t audio;       // capture sound too
    uint32_t cursor;      // draw the pointer into the picture
    uint32_t synthetic;   // a moving test picture instead of the screen
    uint32_t key;         // of that display. `display` only counts where there are no keys
} BdCapture;

typedef struct {
    uint32_t scale;
    uint32_t hidden;      // decode only: there is no window
    uint32_t measure;     // raise BD_SHOWN for every frame, whatever bd_view_stats says
} BdView;

// Waits for the next event of a side, which only one thread may do. 1: *ev is filled. 0: timed out.
int32_t bd_wait(uint32_t side, BdEvent *ev, uint32_t timeout_ms);
// Copies out the payload of the event the last bd_wait returned.
void bd_take(uint32_t side, uint8_t *buf, size_t len);
void bd_poke(uint32_t side);

// System.
uint32_t bd_clock_us(void);
void bd_encoders_forget(void); // the next bd_encoders tries them all again
uint32_t bd_encoders(void);
uint32_t bd_decoders(void);
int32_t bd_soften(uint32_t what);                     // from now on as if the graphics chip could not encode (1), decode (2) or either (3). 0: the processor never does that here
uint32_t bd_access(void);
void bd_ask_access(uint32_t what);
void bd_open_link(const uint8_t *url, size_t len);    // in the browser. Whoever asks has seen to it that it is one for that
uint32_t bd_wall_open(void);                          // lets others through the firewall. Like bd_monitor_setup
int32_t bd_reopen(void);                              // starts this program again once it has ended
// Newer versions. src/update.blood decides what is one, these do what only the system can.
int32_t bd_update_can(void);                          // this copy may replace itself
int64_t bd_fetch(const uint8_t *url, size_t len, uint8_t *out, size_t room); // waits. How long it is, -404 and the like, or -1
uint64_t bd_fetched(void);                            // how much has arrived so far
int64_t bd_post(const uint8_t *url, size_t len, const uint8_t *body, size_t body_len, uint8_t *out, size_t room); // the same for a short message and its answer. Any thread
void bd_fetch_stop(void);                             // ends both, for good
uint32_t bd_update_put(const uint8_t *file, size_t len); // puts it where this program is. 0, or the system's error
void bd_update_done(uint32_t old);                    // in the new one: waits for the old one, a process, to end and tidies up
void bd_leave(uint32_t status);                       // ends this program right here
uint32_t bd_name(uint8_t *buf, size_t len);           // what its owner calls this computer, in UTF-8. 0: the system does not say
int32_t bd_is_calm(void);                             // the system asks for less motion
uint32_t bd_displays(BdDisplay *out, size_t max);
uint32_t bd_display_name(uint32_t key, uint8_t *buf, size_t len); // what people call that monitor, in UTF-8. 0: the system does not say
void bd_screen(BdDisplay *out);                       // the screen this program is on
int32_t bd_is_on_link(uint32_t ipv4);                 // in a subnet of one of our interfaces
uint32_t bd_tailnet(void);                            // our own address in a tailnet, from local OS tables only. 0: we are in none
uint32_t bd_tunnel(uint32_t at);                      // the number of the tunnel with that address of ours. 0 also when in any doubt
uint32_t bd_programs(uint8_t *buf, size_t len);       // the folder where only administrators install programs. Nothing on macOS
typedef struct { uint32_t ipv4, through, port; } BdSender; // `through` is the number of the interface it came in on
int32_t bd_receive(uint64_t socket, uint8_t *buf, size_t len, BdSender *out); // the next IPv4 packet: its length, or -1 for none
// The primary interfaces, from local OS tables only. IPv4 fields are in host order, IPv6 in
// network order. A gateway must be on the same subnet. Zero means unavailable.
typedef struct { uint32_t ipv4, gateway; uint8_t ipv6[16]; } BdNetwork;
void bd_network(BdNetwork *out);
void bd_tune_socket(uint64_t socket);
void bd_multicast_from(uint64_t socket, uint32_t ipv4); // send multicast through this interface
void bd_aim(uint64_t socket, uint32_t ipv4);         // what follows goes there. 0: nowhere yet, for a new socket
uint32_t bd_cards(uint8_t *out, size_t room);         // the hardware addresses of the network cards in use, six bytes each. How many bytes that are
uint32_t bd_broadcast(uint64_t socket, uint32_t port, const uint8_t *data, size_t len); // to everyone on each of our networks. On how many it went out
#define BD_CLIP_CHANGES_ONLY 2u
void bd_clipboard_watch(uint32_t side, uint32_t on);  // a view hears of changes only while it is in front
void bd_clipboard_set(uint32_t side, const uint8_t *text, size_t len);
void bd_clipboard_picture(uint32_t side, const uint8_t *png, size_t len, const uint8_t *rgba, size_t size, uint32_t w, uint32_t h); // Windows needs the pixels too, macOS gets none
uint32_t bd_clipboard_text(uint8_t *out, size_t room); // what is on it now, private or not. How long that is. More than there is room for: nothing is written
uint32_t bd_clipboard_has_files(void);                 // files are what was copied last, or cut, and nothing that stands in for some
uint32_t bd_clipboard_files(uint8_t *out, size_t room); // the paths of those, each with a zero after it. Answers like bd_clipboard_text. Only for a paste: macOS may say that this program looks
// Files that were copied on the computer of a visitor, or on one that someone here visits, for this one's own menus and keys.
// It has none of them yet, so an empty file stands in for them on the clipboard. Whatever pastes files puts that one where it
// is told to, and this hears where that is: it says so on `side`, BD_FILES or BD_FETCH, with BD_PARCEL_LANDED and removes it
// there. `whose` they are and `which` only come back with that. Answers which clipboard that is, or 0 if it is not there. There
// is one at a time, whoever asks, but what was pasted just before the next one came is still heard of.
uint64_t bd_clipboard_offer(uint32_t side, uint32_t whose, uint32_t which);
void bd_clipboard_withdraw(void);                     // that one is still there: nothing is copied any more
uint32_t bd_files_in_front(void);                     // the program in front is Finder or Explorer, or it is the desktop
uint64_t bd_clipboard_revision(void);
uint32_t bd_clipboard_private(uint64_t revision, const uint8_t *text, size_t len);

// Host.
int32_t bd_capture_start(const BdCapture *c);         // again to change a running capture
void bd_capture_stop(void);
void bd_key_frame(void);
// Packs what came with BD_AUDIO as Opus, and answers how long that is. 0: it has to go out as it is, as the empty one always
// does. One thread at a time, and every one of them, because it goes on from the last.
uint32_t bd_sound_pack(const uint8_t *pcm, size_t len, uint8_t *out, size_t out_len);
void bd_input(uint32_t kind, int32_t a, int32_t b, int32_t c, int32_t d);
void bd_input_release(uint32_t what);                 // lets go of the mouse buttons (1), the keys (2) or both (3)
uint32_t bd_acts(void);                               // what bd_do would do right now, as BD_ACT_*. Never waits. 0: it is only a test picture
void bd_do(uint32_t what, uint32_t on);               // Ctrl+Alt+Del, lock the screen, restart, or block the input of the people here until `on` is 0. For a restart 0 means: not any more, if the owner has yet to allow it
uint32_t bd_mouse_idle(void);                         // how long ago someone at this computer used its mouse, in ms. UINT32_MAX: not during this visit
// Shows where a visitor means, with their name next to it: from DOWN to UP it follows them, then it goes by
// itself, or at once with GONE. A click here takes it away, and still reaches what is under it. Positions
// are 65535ths of the shared display, colours 0xRRGGBB. Only DOWN needs the last two.
void bd_point(uint32_t who, uint32_t what, uint32_t x, uint32_t y, uint32_t color, const uint8_t *name, size_t len);
// Says at the bottom of the screen that the visitor `who` came or left: their name, and then what they did. Several
// of them stack up. They wait until the desktop is there to see, but this never does. Texts are UTF-8.
void bd_notice(uint32_t who, uint32_t came, const uint8_t *name, size_t name_len, const uint8_t *words, size_t words_len);
// Files that a visitor drops here. What becomes of a parcel comes as BD_PARCEL. None of these waits for the system, and
// any thread may use them.
// Pulls it over the desktop from where the pointer is, as if someone had picked it up here. BD_MOVE takes it along.
// `list` has a line for each item, in the order of their numbers: what it is, F, D or P for a program, its size, and its
// name. Those inside of a folder come after it, and have its name and a / before theirs. macOS asks for none of those.
void bd_parcel_lift(uint32_t parcel, const uint8_t *list, size_t len);
void bd_parcel_drop(uint32_t parcel, uint32_t x, uint32_t y); // lets go of it there, in 65535ths of the shared display, wherever the pointer went in the meantime
void bd_parcel_abort(uint32_t parcel);                // forgets it, wherever it is. Nobody gets it, or the rest of it. Raises nothing
// On Windows: the next piece of an item, for whatever took the parcel. 0: there is no room right now. 1: it has it, or does not want it.
int32_t bd_parcel_put(uint32_t parcel, uint32_t item, const uint8_t *data, size_t len, uint32_t last);
void bd_parcel_done(uint32_t parcel, uint32_t item, uint32_t ok); // on macOS: an item is where it was taken to, or never will be
// The card at an edge of the screen that says how it goes. `text` has a line for what it is, one for how it goes, and
// one for each button. `share` is of 1000.
// PAUSED: the visitor lost the connection, and may be back in a moment.
// KNOCKS is about no files: someone wants to come in, `share` is how much time is left to answer, and its two buttons say no
// and yes. A last line of `text` is the same time in words. They come as DECLINED and as ACCEPTED without a folder, on FILES, with the number of the card in place of a parcel.
enum { BD_CARD_GONE = 0, BD_CARD_ASKS = 1, BD_CARD_ARRIVES = 2, BD_CARD_DONE = 3, BD_CARD_FAILED = 4, BD_CARD_PAUSED = 5, BD_CARD_KNOCKS = 6 };
void bd_parcel_card(uint32_t parcel, uint32_t what, uint32_t share, const uint8_t *text, size_t len);
// Where on the screen those cards are, also the ones that are there already. Anything else counts as BOTTOM.
enum { BD_CARDS_TOP_LEFT = 0, BD_CARDS_TOP = 1, BD_CARDS_TOP_RIGHT = 2, BD_CARDS_BOTTOM_LEFT = 3, BD_CARDS_BOTTOM = 4, BD_CARDS_BOTTOM_RIGHT = 5 };
void bd_cards_at(uint32_t where);
uint32_t bd_downloads(uint8_t *buf, size_t len);      // the folder where people look for what came from elsewhere, in UTF-8. 0: the system does not say
uint32_t bd_compose(const uint8_t *text, size_t len, uint8_t *out, size_t room); // the same text with every letter and its accents in one, as Windows has it in names, and how long that is. 0: there is no need, or no room
void bd_mark_foreign(const uint8_t *path, size_t len); // this file came from another computer, so the system takes care before it runs it
// The sizes a display can take, the largest first. 0: this system does not let one choose.
uint32_t bd_sizes(uint32_t display, BdDisplay *out, size_t max);
// Gives a display one of its sizes for as long as this program runs, or with a width of 0 the size it had
// before. 0: it stays as it is.
int32_t bd_resize(uint32_t display, uint32_t w, uint32_t h);
void bd_resize_undo(void);                            // every display as it was before
void bd_screen_on(void);                              // for a moment, where the system turned it off to save power
int32_t bd_is_bare(void);                             // 1: no monitor is attached, so nobody minds what size it is. -1: cannot tell now
// A virtual monitor for computers without one, which then draw at the full rate and in any size.
uint32_t bd_monitor_state(void);
uint32_t bd_monitor_setup(uint32_t on);               // asks for an administrator, and waits. 0, or the system's error
int32_t bd_monitor_ask(uint32_t w, uint32_t h, uint32_t hz); // does not wait. 0: there is none now, 1: not yet, 2: the desktop is on it. Until bd_monitor_hide
int32_t bd_monitor_show(uint32_t w, uint32_t h, uint32_t hz); // asks and waits. 1: the desktop is on it now
void bd_monitor_hdr(uint32_t on);                     // switches that one to HDR or back, never a real one
void bd_monitor_hide(void);                           // soon after. Showing it again before that keeps it
// Windows hides administrator prompts and the lock screen from ordinary programs. A helper with the
// system's own rights copies them during a visit, and takes the visitor's input to all programs.
uint32_t bd_helper_state(void);
uint32_t bd_helper_setup(uint32_t on);                // like bd_monitor_setup
uint32_t bd_helper_run(uint32_t whom, uint32_t number); // in the helper itself, until it is done. 0, 0: in its service

// BloodDesk in the background: the same program without a window. Windows starts it with the computer,
// macOS when the owner signs in. Texts are UTF-8. `owner` is a SID, or empty for whoever asks; macOS has no
// use for it. `home` is the folder with the settings.
void bd_keep_private(const uint8_t *folder, size_t len); // lets only the owner in
int32_t bd_is_person(void); // this program runs with the rights of a person, not with those of the system. 0 also when that is not certain
uint32_t bd_service_state(void);
int32_t bd_service_on(void);                          // it runs, or is about to
uint32_t bd_service_setup(uint32_t on, const uint8_t *owner, size_t owner_len, const uint8_t *home, size_t home_len); // like bd_monitor_setup
uint32_t bd_program_path(uint8_t *buf, size_t len);    // the copy that runs in the background, in UTF-8. 0: none on this system
uint32_t bd_renew(void);                              // puts this version there, or tells macOS about it, and starts the service again. Like bd_monitor_setup
uint32_t bd_service_run(const uint8_t *owner, size_t owner_len, const uint8_t *home, size_t home_len); // in the service itself, until it is stopped
uint32_t bd_service_wish(const uint8_t *owner, size_t len); // in what it runs: BD_GO_ON, BD_END or, once nobody visits, BD_END_SOON
// For a program without a window, from its main thread: first of all with 0, and then again and again. Else
// macOS shows it in the Dock while someone visits. Takes that many milliseconds, in which it does what only
// the main thread can.
void bd_stay_hidden(uint32_t ms);
// Shows that in the menu bar, or next to the clock on Windows, with a menu that opens the window. `words` say
// it too. The menu can also end each of the `visits`, with the names of who is there in the same order, a line for
// each. NONE takes it away. From the main thread, again and again. Answers what the owner picked since the last
// time: BD_TRAY_FLIPPED, the visit to end, or 0 for neither.
int64_t bd_tray(uint32_t state, const uint8_t *words, size_t len, const uint32_t *visits, size_t count, const uint8_t *names, size_t names_len, const uint8_t *home, size_t home_len);

// Where a view lies in its window, in points from the top left corner. Its lower corners are round: on macOS the view is
// cut, on Windows the program draws over them.
#define BD_PANE_ROUND 9
typedef struct {
    uint32_t view;
    int32_t x, y, w, h;
    // How much of what the window grows by each edge moves, from 0 to 1. The system keeps the program waiting while someone
    // pulls at the window, so until that is over the views find their places by themselves.
    float left, top, right, foot;
    float room; // how high the room of all of them is, and the window can take no more than that away from them
    uint32_t square; // its terminals lie right under it, so its lower corners are not round
} BdPane;

// Viewer. Each view draws one remote screen inside a window of the program, below the band at its top.
// These come from the thread that owns the session:
int32_t bd_view_open(uint32_t view, const BdView *v);
void bd_view_close(uint32_t view);
void bd_view_scale(uint32_t view, uint32_t scale);
void bd_view_allow(uint32_t view, uint32_t bits);     // 1: the mouse is that of the remote computer. 32: a click points at something. 64: it takes files
void bd_view_video(uint32_t view, const uint8_t *data, size_t len, uint32_t codec, uint32_t key, uint32_t ts);
void bd_view_clear(uint32_t view); // takes the last picture away and shows black until another one comes, which has to be a whole one
// A block, after `lost` ones that never came. `packed`: by `bd_sound_pack`. Nothing: silence follows, and is never packed.
void bd_view_audio(uint32_t view, uint32_t lost, uint32_t packed, const uint8_t *data, size_t len);
void bd_view_volume(uint32_t view, uint32_t percent); // of what bd_view_audio plays. Silent until this is called
void bd_sound_told(uint32_t view, BdHeard *out);
void bd_view_cursor(uint32_t view, uint32_t size, uint32_t hot, uint32_t scale, const uint8_t *rgba, size_t len);
// Numbers over the picture, in lines of a name, a tab and a value, with an empty line between groups. Where
// the program draws above the picture, it shows them itself. Every frame raises BD_SHOWN until they are taken
// away with no text.
void bd_view_stats(uint32_t view, const uint8_t *text, size_t len);
// And these from the main thread, where the windows live. They have numbers: 0 is the one with the tabs, and
// a visit that was taken out of it has a window with the number of its view.
// Brings one view to the front of a window. 0: none. 1: its picture lies under what this program draws, which
// has to stay clear there. `covered`: the program shows something over the picture, and has the mouse and the
// keyboard until that is gone. A view is in one window at a time, and leaves the other by itself.
int32_t bd_view_show(uint32_t window, uint32_t view, uint32_t covered);
// Leaves so many points under the picture to this program, for something that is there next to it. With `typing`
// that has the keyboard, until a click into the picture takes it back. Answers whether it has it now, or -1 while
// there is no such window.
int32_t bd_view_split(uint32_t window, uint32_t below, uint32_t typing);
// Shows several views in a window at once, each in its own place, after bd_view_show said which of them is in front. None:
// that one has all the room again. Only the one in front has the mouse, the keyboard, files and sound. A click into another
// one brings that to the front, and does nothing else. Answers for which of them the program has to stay clear, view 1 in
// the lowest bit. `w` and `h` are the size of the inside of the window that the places are for, in points.
uint32_t bd_view_lay(uint32_t window, float w, float h, const BdPane *all, size_t n);
// The view that such a click has brought to the front. 0: there was none. Says it once.
uint32_t bd_view_picked(uint32_t window);
// What can be read from as soon as there was one, until bd_view_picked is asked. -1: there is no such thing here.
int32_t bd_view_bell(void);
void bd_view_pick(uint32_t view, uint32_t what, uint32_t value); // a choice from the options. The view's session hears it as BD_MENU
// The band at the top, and the part of it that moves the window. 1: the window fills the screen.
int32_t bd_band(uint32_t window, uint32_t height, uint32_t from, uint32_t to);
uint32_t bd_rooms(BdPlace *out, size_t max);          // what each screen leaves for windows, the main one first
// A menu has a small window of its own, so that it can reach past the edges of the one it belongs to. The toolkit opens it,
// clear and without a border, and these do the rest. Places are seen from the top left corner of the inside of `window`, in
// points. What the screen with that place on it leaves for a menu. 0: there is no such window.
uint32_t bd_float_room(uint32_t window, int32_t x, int32_t y, BdPlace *out);
// Puts the window of menu `id` there. It goes along with the other one, which keeps the keyboard and hands its keys on, except
// for shortcuts. With `open` 0 the menu is leaving, and the mouse goes through it. 0: that window has not opened yet.
uint32_t bd_float(uint32_t id, uint32_t window, const BdPlace *at, uint32_t open);
void bd_window_put(const BdPlace *at, uint32_t zoomed); // where the window with the tabs goes when it opens. No width: anywhere
void bd_window_new(uint32_t window, uint32_t at_mouse); // the next window to open is this one. It goes under the mouse, or next to the tabs
// While its owner holds a window over its home, a picture of the tab shows which place it would get.
void bd_window_home(uint32_t window, const BdHome *at, const uint8_t *name, size_t len);
// Which place that is, counted from 0. -1: the window is not over its home. -2: nobody moves it either.
int32_t bd_window_over(uint32_t window);
// The place its owner let go of it at. -1: nobody did. Says it once.
int32_t bd_window_dropped(uint32_t window);
// The picture of a tab outside the band, over everything: what becomes of it, one of BD_TAB_*. Again and again while
// it is pulled, also inside the band, so that it is known where it leaves from. 0: it hangs from the mouse, but the
// button has been up for so long that the window must have missed it.
uint32_t bd_tab(uint32_t what, const BdTabAt *at, const uint8_t *name, size_t len);
void bd_window_fold(uint32_t window);                 // this one closes now, and becomes the tab that bd_tab was last told about
int32_t bd_window_where(BdPlace *out);                // where the one with the tabs is, or was before it filled the screen. 2: it is maximised
void bd_window(uint32_t window, uint32_t what);       // BD_MINIMIZE, BD_ZOOM, which also leaves full screen, BD_FILL, which goes there, or BD_RAISE

// Secrets that this system keeps for whoever is signed in: in the Keychain of macOS, or the Credential Manager of Windows.
// Any thread may use it, and may have to wait there for the person to allow it. 1: done. 0: it did not work, or there is
// none of that name with this length.
int32_t bd_secret_keep(const uint8_t *name, size_t name_len, const uint8_t *secret, size_t len); // in place of the one before
int32_t bd_secret_find(const uint8_t *name, size_t name_len, uint8_t *out, size_t out_len);
int32_t bd_secret_forget(const uint8_t *name, size_t name_len);

// The cryptography. Any thread may use it. 1: done, or right. 0: the lengths are wrong or it is not genuine, and `out`
// is all zeros. HMAC, HKDF and Ed25519 are the ones with SHA-256, SHA-256 and SHA-512.
int32_t bd_sha256(const uint8_t *data, size_t len, uint8_t *out, size_t out_len);
int32_t bd_hmac(const uint8_t *key, size_t key_len, const uint8_t *data, size_t len, uint8_t *out, size_t out_len);
int32_t bd_hkdf(const uint8_t *key, size_t key_len, const uint8_t *info, size_t info_len, uint8_t *out, size_t out_len); // only the second half: expand
int32_t bd_x25519_public(const uint8_t *secret, size_t len, uint8_t *out, size_t out_len);
int32_t bd_x25519(const uint8_t *secret, size_t len, const uint8_t *peer, size_t peer_len, uint8_t *out, size_t out_len); // 0 also when the peer left us no secret
int32_t bd_ed25519_public(const uint8_t *seed, size_t len, uint8_t *out, size_t out_len);
int32_t bd_ed25519_sign(const uint8_t *seed, size_t seed_len, const uint8_t *data, size_t len, uint8_t *out, size_t out_len);
int32_t bd_ed25519_verify(const uint8_t *key, size_t key_len, const uint8_t *data, size_t len, const uint8_t *signature, size_t signature_len);
int32_t bd_argon2id(const uint8_t *password, size_t len, const uint8_t *salt, size_t salt_len, uint32_t mem_kib, uint32_t iterations, uint8_t *out, size_t out_len);
// AES-256-GCM. `open` is what is protected but not hidden, and the tag of 16 bytes is at the end of what is sealed.
int32_t bd_seal(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len, const uint8_t *open, size_t open_len, const uint8_t *data, size_t len, uint8_t *out, size_t out_len);
int32_t bd_open(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len, const uint8_t *open, size_t open_len, const uint8_t *sealed, size_t len, uint8_t *out, size_t out_len);
int32_t bd_same(const uint8_t *a, size_t a_len, const uint8_t *b, size_t b_len); // takes as long whether they are or not
