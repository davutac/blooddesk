// Windows: files of a visitor on this desktop. They hang from the pointer as if someone had picked them up here, so
// whatever is under it can take them, and it gets what is in them while that still arrives.
//
// Each parcel has a thread. Windows lets only a window that was just clicked on pull something, so the thread puts one
// under the pointer that nobody sees, and has the button pressed there. Explorer asks that same thread for the bytes, from
// another process, until it has them all. So whatever waits in here goes on answering.
#include "../bd_notice.h"
#include "bd_canvas.h"
#include "bd_helper.h"
#include <commctrl.h>
#include <commoncontrols.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>

#define ROOM (4u << 20)   // so much waits until it is read
#define MANY (1u << 16)   // more items than that would take too long to describe
#define HALF 24           // the window that nobody sees, from its middle to its edges, in pixels
#define CATCH_MS 400      // for how long that one tries to be under the pointer
#define CLICK_MS 600      // and then waits for the click

typedef struct Piece {
    struct Piece *next;
    uint32_t item, last;
    size_t len, at;       // `at`: so much of it has been read
    uint8_t data[];
} Piece;

typedef struct {
    ULONGLONG passed;     // so much of it has been read
    BOOL ended;           // and that was all
    char what;            // F, D or P, as in bd.h
} Item;

typedef struct Parcel {
    IDataObject data;     // what others see of it
    IDataObjectAsyncCapability later;
    IDropSource source;
    volatile LONG refs;
    uint32_t id, count;
    FILEGROUPDESCRIPTORW *about;
    IDataObject *store;   // what the system wants to keep with it, like the picture that hangs from the pointer
    HANDLE news;          // there is something new to read, or it is over
    // `lock` guards the rest.
    struct Parcel *next;
    Item *items;
    Piece *first, **end;
    size_t held;
    uint32_t reading;     // nobody wants what comes before this one any more
    DWORD button;         // that holds it
    BOOL holds, asked, hangs, falls, taken, copies; // `copies`: whoever took it reads on after the drop
    BOOL broke;           // something that was read could not be written
    BOOL aborted, over;
    ULONGLONG let_go;     // when the visitor did. 0: not yet
    BOOL known;           // and where:
    POINT place;
} Parcel;

typedef struct {
    IStream face;
    volatile LONG refs;
    Parcel *parcel;
    uint32_t item;
    ULONGLONG at;
} Stream;

static SRWLOCK lock = SRWLOCK_INIT;
static Parcel *all; // that are not over yet

enum { ABOUT, CONTENTS, EFFECT, ZONE, FORMATS };
static CLIPFORMAT formats[FORMATS];

// ---------------------------------------------------------------- what becomes of it. All of these with the lock held

static Parcel *find(uint32_t id) {
    Parcel *p = all;
    while (p && p->id != id) p = p->next;
    return p;
}

static void drop_first(Parcel *p) {
    Piece *x = p->first;
    p->first = x->next;
    if (!p->first) p->end = &p->first;
    p->held -= sizeof *x + x->len;
    free(x);
}

// Nobody can do anything with it from now on.
static void leave(Parcel *p) {
    for (Parcel **at = &all; *at; at = &(*at)->next)
        if (*at == p) {
            *at = p->next;
            break;
        }
    while (p->first) drop_first(p);
    SetEvent(p->news);
}

static void let_go(Parcel *p) {
    if (p->holds) bd_carry(0, p->let_go && p->known ? &p->place : NULL);
    p->holds = FALSE;
}

// So many files were not read to their end, because someone wants to keep what is there already. Whether an empty one was
// read says nothing: there is nothing in it.
static uint32_t left_out(const Parcel *p) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < p->count; i++) {
        const FILEDESCRIPTORW *d = &p->about->fgd[i];
        n += p->items[i].what != 'D' && !p->items[i].ended && (d->nFileSizeLow || d->nFileSizeHigh);
    }
    return n;
}

// Someone there pressed Cancel. The second one is what the shell calls that when it copies.
static BOOL is_wish(HRESULT r) { return r == HRESULT_FROM_WIN32(ERROR_CANCELLED) || r == (HRESULT)0x80270000 || r == E_ABORT; }

// Whoever took it did not keep it, and said `r`. Any error but someone's wish means that it could not: Explorer may not
// write to a folder, and says so before it has read anything. Without an error it gave up halfway, or could not write.
static uint32_t given_up(const Parcel *p, HRESULT r) {
    return is_wish(r) || (SUCCEEDED(r) && left_out(p) && !p->broke) ? BD_PARCEL_CANCELLED : BD_PARCEL_SPURNED;
}

// Nobody hears of one that was forgotten, and nothing comes after the end.
static void say(Parcel *p, uint32_t what) {
    // Some say that all went well as long as they could read everything.
    if (what == BD_PARCEL_FETCHED && p->broke) what = BD_PARCEL_SPURNED;
    if (p->aborted || p->over || (what == BD_PARCEL_LIFTED && p->hangs) || (what == BD_PARCEL_TAKEN && p->taken)) return;
    if (what == BD_PARCEL_LIFTED) p->hangs = TRUE;
    else if (what == BD_PARCEL_TAKEN) p->taken = TRUE;
    else p->over = TRUE, leave(p);
    bd_push(&bd_queues[BD_FILES], (BdEvent){.kind = BD_PARCEL, .a = p->id, .b = what, .c = what == BD_PARCEL_FETCHED ? left_out(p) : 0}, NULL, 0);
}

// ---------------------------------------------------------------- its life

static ULONG keep(Parcel *p) { return (ULONG)InterlockedIncrement(&p->refs); }

static ULONG release(Parcel *p) {
    LONG n = InterlockedDecrement(&p->refs);
    if (n) return (ULONG)n;
    while (p->first) drop_first(p);
    if (p->store) IDataObject_Release(p->store);
    if (p->news) CloseHandle(p->news);
    free(p->about);
    free(p->items);
    free(p);
    return 0;
}

static HRESULT ask(Parcel *p, REFIID what, void **out) {
    *out = NULL;
    if (IsEqualGUID(what, &IID_IUnknown) || IsEqualGUID(what, &IID_IDataObject)) *out = &p->data;
    else if (IsEqualGUID(what, &IID_IDataObjectAsyncCapability)) *out = &p->later;
    else if (IsEqualGUID(what, &IID_IDropSource)) *out = &p->source;
    if (*out) keep(p);
    return *out ? S_OK : E_NOINTERFACE;
}

// ---------------------------------------------------------------- the bytes of an item

static Stream *stream_of(IStream *its) { return CONTAINING_RECORD(its, Stream, face); }

static HRESULT STDMETHODCALLTYPE stream_ask(IStream *its, REFIID what, void **out) {
    BOOL ok = IsEqualGUID(what, &IID_IUnknown) || IsEqualGUID(what, &IID_ISequentialStream) || IsEqualGUID(what, &IID_IStream);
    *out = ok ? its : NULL;
    if (ok) InterlockedIncrement(&stream_of(its)->refs);
    return ok ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE stream_keep(IStream *its) { return (ULONG)InterlockedIncrement(&stream_of(its)->refs); }

static ULONG STDMETHODCALLTYPE stream_release(IStream *its) {
    Stream *s = stream_of(its);
    LONG n = InterlockedDecrement(&s->refs);
    if (n) return (ULONG)n;
    release(s->parcel);
    free(s);
    return 0;
}

// Waits until there is as much as they want, or the item ends. The visitor may have lost the connection and be back in
// some minutes, so that takes as long as it takes.
static HRESULT STDMETHODCALLTYPE stream_read(IStream *its, void *to, ULONG want, ULONG *got) {
    Stream *s = stream_of(its);
    Parcel *p = s->parcel;
    Item *it = &p->items[s->item];
    ULONG n = 0;
    HRESULT r = S_OK;
    AcquireSRWLockExclusive(&lock);
    say(p, BD_PARCEL_TAKEN);
    for (;;) {
        // Whoever turns to an item has no use for those before it.
        if (p->reading < s->item) p->reading = s->item;
        while (p->first && p->first->item < p->reading) drop_first(p);
        // Each byte is there once.
        if (s->at != it->passed || (p->reading > s->item && !it->ended)) r = STG_E_REVERTED;
        if (p->aborted) r = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        while (r == S_OK && n < want && !it->ended && p->first && p->first->item == s->item) {
            Piece *x = p->first;
            size_t part = x->len - x->at < want - n ? x->len - x->at : want - n;
            memcpy((uint8_t *)to + n, x->data + x->at, part);
            n += (ULONG)part, x->at += part, s->at += part, it->passed += part;
            if (x->at < x->len) continue;
            if (x->last) it->ended = TRUE;
            drop_first(p);
        }
        // An empty piece may still say that this was all.
        if (r == S_OK && n == want && !it->ended && p->first && p->first->item == s->item && p->first->len == p->first->at && p->first->last) it->ended = TRUE, drop_first(p);
        if (r != S_OK || n == want || it->ended) break;
        if (p->over) {
            r = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            break;
        }
        ResetEvent(p->news);
        ReleaseSRWLockExclusive(&lock);
        DWORD which;
        if (FAILED(CoWaitForMultipleHandles(COWAIT_DISPATCH_CALLS | COWAIT_DISPATCH_WINDOW_MESSAGES, INFINITE, 1, &p->news, &which))) Sleep(10);
        AcquireSRWLockExclusive(&lock);
    }
    // That all of it was read says nothing yet about what came of it: `pull` and `later_end` hear that.
    // Another one may be waiting further up on this very stack, and has missed what came in the meantime.
    SetEvent(p->news);
    ReleaseSRWLockExclusive(&lock);
    if (got) *got = r == S_OK ? n : 0;
    return r != S_OK ? r : n < want ? S_FALSE : S_OK;
}

static HRESULT STDMETHODCALLTYPE stream_write(IStream *its, const void *from, ULONG len, ULONG *done) {
    (void)its, (void)from, (void)len, (void)done;
    return STG_E_ACCESSDENIED;
}

// Some only want to know where they are, or make sure that they are at the start. Nothing else is there.
static HRESULT STDMETHODCALLTYPE stream_seek(IStream *its, LARGE_INTEGER by, DWORD from, ULARGE_INTEGER *now) {
    Stream *s = stream_of(its);
    LONGLONG to = from == STREAM_SEEK_SET ? by.QuadPart : from == STREAM_SEEK_CUR ? (LONGLONG)s->at + by.QuadPart : -1;
    if (to != (LONGLONG)s->at) return STG_E_INVALIDFUNCTION;
    if (now) now->QuadPart = s->at;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE stream_size(IStream *its, ULARGE_INTEGER size) {
    (void)its, (void)size;
    return STG_E_ACCESSDENIED;
}

static HRESULT STDMETHODCALLTYPE stream_copy(IStream *its, IStream *to, ULARGE_INTEGER len, ULARGE_INTEGER *got, ULARGE_INTEGER *done) {
    enum { STEP = 1 << 16 };
    BOOL broke = FALSE;
    BYTE *some = malloc(STEP);
    ULONGLONG in = 0, out = 0;
    HRESULT r = some ? S_OK : E_OUTOFMEMORY;
    while (r == S_OK && in < len.QuadPart) {
        ULONG n = 0, m = 0;
        r = stream_read(its, some, (ULONG)(len.QuadPart - in < STEP ? len.QuadPart - in : STEP), &n);
        in += n;
        HRESULT w = SUCCEEDED(r) && n ? IStream_Write(to, some, n, &m) : S_OK;
        out += m;
        if (SUCCEEDED(w) && SUCCEEDED(r) && m < n) w = STG_E_MEDIUMFULL;
        if (FAILED(w)) r = w, broke = !is_wish(w);
    }
    free(some);
    if (broke) {
        AcquireSRWLockExclusive(&lock);
        stream_of(its)->parcel->broke = TRUE;
        ReleaseSRWLockExclusive(&lock);
    }
    if (got) got->QuadPart = in;
    if (done) done->QuadPart = out;
    return FAILED(r) ? r : S_OK;
}

static HRESULT STDMETHODCALLTYPE stream_commit(IStream *its, DWORD how) {
    (void)its, (void)how;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE stream_revert(IStream *its) {
    (void)its;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE stream_region(IStream *its, ULARGE_INTEGER from, ULARGE_INTEGER len, DWORD how) {
    (void)its, (void)from, (void)len, (void)how;
    return STG_E_INVALIDFUNCTION;
}

static HRESULT STDMETHODCALLTYPE stream_stat(IStream *its, STATSTG *out, DWORD how) {
    const Stream *s = stream_of(its);
    const FILEDESCRIPTORW *d = &s->parcel->about->fgd[s->item];
    *out = (STATSTG){.type = STGTY_STREAM, .cbSize = {.LowPart = d->nFileSizeLow, .HighPart = d->nFileSizeHigh}, .grfMode = STGM_READ | STGM_SHARE_DENY_NONE};
    if (how & STATFLAG_NONAME) return S_OK;
    const WCHAR *last = wcsrchr(d->cFileName, '\\');
    last = last ? last + 1 : d->cFileName;
    size_t size = (wcslen(last) + 1) * sizeof *last;
    out->pwcsName = CoTaskMemAlloc(size);
    if (out->pwcsName) memcpy(out->pwcsName, last, size);
    return out->pwcsName ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE stream_clone(IStream *its, IStream **out) {
    (void)its;
    *out = NULL;
    return E_NOTIMPL;
}

static IStream *open_stream(Parcel *p, uint32_t item) {
    static IStreamVtbl how = {stream_ask, stream_keep, stream_release, stream_read, stream_write, stream_seek, stream_size, stream_copy, stream_commit, stream_revert, stream_region, stream_region, stream_stat, stream_clone};
    Stream *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    *s = (Stream){.face = {&how}, .refs = 1, .parcel = p, .item = item};
    keep(p);
    return &s->face;
}

// ---------------------------------------------------------------- what is in the parcel

static Parcel *of_data(IDataObject *its) { return CONTAINING_RECORD(its, Parcel, data); }
static HRESULT STDMETHODCALLTYPE data_ask(IDataObject *its, REFIID what, void **out) { return ask(of_data(its), what, out); }
static ULONG STDMETHODCALLTYPE data_keep(IDataObject *its) { return keep(of_data(its)); }
static ULONG STDMETHODCALLTYPE data_release(IDataObject *its) { return release(of_data(its)); }

static int which_format(const FORMATETC *f) {
    int i = 0;
    while (i < FORMATS && formats[i] != f->cfFormat) i++;
    return i;
}

static HRESULT STDMETHODCALLTYPE data_query(IDataObject *its, FORMATETC *f) {
    int i = which_format(f);
    if (i == FORMATS) return IDataObject_QueryGetData(of_data(its)->store, f);
    return f->tymed & (i == CONTENTS ? TYMED_ISTREAM : TYMED_HGLOBAL) ? S_OK : DV_E_TYMED;
}

static HRESULT STDMETHODCALLTYPE data_get(IDataObject *its, FORMATETC *f, STGMEDIUM *out) {
    Parcel *p = of_data(its);
    int i = which_format(f);
    if (i == FORMATS) return IDataObject_GetData(p->store, f, out);
    *out = (STGMEDIUM){0};
    HRESULT r = data_query(its, f);
    if (r != S_OK) return r;
    AcquireSRWLockShared(&lock);
    BOOL falls = p->falls, aborted = p->aborted;
    ReleaseSRWLockShared(&lock);
    // Whoever still got the names would make the folders, and leave them empty.
    if (aborted) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (i == CONTENTS) {
        // Some only know one item, and do not say which.
        uint32_t item = f->lindex < 0 ? 0 : (uint32_t)f->lindex;
        // The visitor sends nothing before it is let go, and whatever is under the pointer would wait for that.
        if (!falls) return DV_E_FORMATETC;
        if (item >= p->count || p->items[item].what == 'D') return DV_E_LINDEX;
        out->tymed = TYMED_ISTREAM, out->pstm = open_stream(p, item);
        return out->pstm ? S_OK : E_OUTOFMEMORY;
    }
    // Windows takes care before it runs something that came from the internet. It wants to hear that of each item: with
    // only one number, it marks the first one and lets all others pass.
    size_t numbers = i == ZONE ? p->count : 1, len = i == ABOUT ? offsetof(FILEGROUPDESCRIPTORW, fgd) + p->count * sizeof(FILEDESCRIPTORW) : numbers * sizeof(DWORD);
    HGLOBAL copy = GlobalAlloc(GMEM_MOVEABLE, len);
    DWORD *to = copy ? GlobalLock(copy) : NULL;
    if (!to) {
        if (copy) GlobalFree(copy);
        return E_OUTOFMEMORY;
    }
    if (i == ABOUT) memcpy(to, p->about, len);
    else for (size_t k = 0; k < numbers; k++) to[k] = i == ZONE ? URLZONE_INTERNET : DROPEFFECT_COPY;
    GlobalUnlock(copy);
    out->tymed = TYMED_HGLOBAL, out->hGlobal = copy;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE data_get_here(IDataObject *its, FORMATETC *f, STGMEDIUM *out) {
    (void)its, (void)f, (void)out;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE data_canonical(IDataObject *its, FORMATETC *f, FORMATETC *out) {
    (void)its;
    *out = *f, out->ptd = NULL;
    return DATA_S_SAMEFORMATETC;
}

static HRESULT STDMETHODCALLTYPE data_set(IDataObject *its, FORMATETC *f, STGMEDIUM *from, BOOL yours) { return IDataObject_SetData(of_data(its)->store, f, from, yours); }

static HRESULT STDMETHODCALLTYPE data_formats(IDataObject *its, DWORD way, IEnumFORMATETC **out) {
    FORMATETC list[48];
    UINT n = 0;
    IEnumFORMATETC *kept = NULL;
    *out = NULL;
    if (way != DATADIR_GET) return E_NOTIMPL;
    for (; n < FORMATS; n++) list[n] = (FORMATETC){formats[n], NULL, DVASPECT_CONTENT, -1, n == CONTENTS ? TYMED_ISTREAM : TYMED_HGLOBAL};
    if (SUCCEEDED(IDataObject_EnumFormatEtc(of_data(its)->store, way, &kept)) && kept) {
        for (; n < ARRAYSIZE(list) && IEnumFORMATETC_Next(kept, 1, &list[n], NULL) == S_OK; n++) {
            if (list[n].ptd) CoTaskMemFree(list[n].ptd);
            list[n].ptd = NULL;
        }
        IEnumFORMATETC_Release(kept);
    }
    return SHCreateStdEnumFmtEtc(n, list, out);
}

static HRESULT STDMETHODCALLTYPE data_advise(IDataObject *its, FORMATETC *f, DWORD how, IAdviseSink *to, DWORD *which) {
    (void)its, (void)f, (void)how, (void)to, (void)which;
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE data_unadvise(IDataObject *its, DWORD which) {
    (void)its, (void)which;
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE data_advised(IDataObject *its, IEnumSTATDATA **out) {
    (void)its;
    *out = NULL;
    return OLE_E_ADVISENOTSUPPORTED;
}

// ---------------------------------------------------------------- whoever takes it may read on after the drop

static Parcel *of_later(IDataObjectAsyncCapability *its) { return CONTAINING_RECORD(its, Parcel, later); }
static HRESULT STDMETHODCALLTYPE later_ask(IDataObjectAsyncCapability *its, REFIID what, void **out) { return ask(of_later(its), what, out); }
static ULONG STDMETHODCALLTYPE later_keep(IDataObjectAsyncCapability *its) { return keep(of_later(its)); }
static ULONG STDMETHODCALLTYPE later_release(IDataObjectAsyncCapability *its) { return release(of_later(its)); }

static HRESULT STDMETHODCALLTYPE later_set(IDataObjectAsyncCapability *its, BOOL on) {
    (void)its, (void)on;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE later_get(IDataObjectAsyncCapability *its, BOOL *on) {
    (void)its;
    *on = VARIANT_TRUE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE later_start(IDataObjectAsyncCapability *its, IBindCtx *unused) {
    (void)unused;
    AcquireSRWLockExclusive(&lock);
    of_later(its)->copies = TRUE;
    ReleaseSRWLockExclusive(&lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE later_going(IDataObjectAsyncCapability *its, BOOL *on) {
    AcquireSRWLockShared(&lock);
    *on = of_later(its)->copies && !of_later(its)->over ? VARIANT_TRUE : VARIANT_FALSE;
    ReleaseSRWLockShared(&lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE later_end(IDataObjectAsyncCapability *its, HRESULT r, IBindCtx *unused, DWORD effect) {
    (void)unused, (void)effect;
    AcquireSRWLockExclusive(&lock);
    say(of_later(its), BD_PARCEL_TAKEN);
    say(of_later(its), SUCCEEDED(r) ? BD_PARCEL_FETCHED : given_up(of_later(its), r));
    ReleaseSRWLockExclusive(&lock);
    return S_OK;
}

// ---------------------------------------------------------------- the hand that holds it

static Parcel *of_source(IDropSource *its) { return CONTAINING_RECORD(its, Parcel, source); }
static HRESULT STDMETHODCALLTYPE source_ask(IDropSource *its, REFIID what, void **out) { return ask(of_source(its), what, out); }
static ULONG STDMETHODCALLTYPE source_keep(IDropSource *its) { return keep(of_source(its)); }
static ULONG STDMETHODCALLTYPE source_release(IDropSource *its) { return release(of_source(its)); }

static HRESULT STDMETHODCALLTYPE source_go_on(IDropSource *its, BOOL escape, DWORD keys) {
    Parcel *p = of_source(its);
    HRESULT r = S_OK;
    AcquireSRWLockExclusive(&lock);
    // Someone who is left-handed may have the buttons swapped, so it is whichever is down when this begins.
    if (!p->asked) p->asked = TRUE, p->button = keys & (MK_LBUTTON | MK_RBUTTON);
    say(p, BD_PARCEL_LIFTED);
    // The visitor was quicker than the window.
    if (p->let_go) let_go(p);
    if (p->aborted || escape) r = DRAGDROP_S_CANCEL;
    else if (p->button && (keys & p->button) != p->button) r = DRAGDROP_S_DROP;
    // A program that runs as administrator may keep the button from coming up, and it must not hang there for ever.
    else if (p->let_go && (!p->button || GetTickCount64() - p->let_go > 500)) r = DRAGDROP_S_DROP;
    else if (!p->button) r = DRAGDROP_S_CANCEL;
    if (r == DRAGDROP_S_DROP) p->falls = TRUE;
    ReleaseSRWLockExclusive(&lock);
    return r;
}

static HRESULT STDMETHODCALLTYPE source_feel(IDropSource *its, DWORD effect) {
    (void)effect;
    AcquireSRWLockExclusive(&lock);
    say(of_source(its), BD_PARCEL_LIFTED);
    ReleaseSRWLockExclusive(&lock);
    return DRAGDROP_S_USEDEFAULTCURSORS;
}

// ---------------------------------------------------------------- the picture that hangs from the pointer

static HICON icon_of(IImageList *from, const Parcel *p, uint32_t i) {
    char what = p->items[i].what;
    SHFILEINFOW about = {0};
    HICON icon = NULL;
    // None of them is here, so it is the picture for things of that kind.
    if (SHGetFileInfoW(what == 'P' ? L"a.exe" : what == 'D' ? L"a" : p->about->fgd[i].cFileName, what == 'D' ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &about, sizeof about, SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES)) IImageList_GetIcon(from, about.iIcon, ILD_TRANSPARENT, &icon);
    return icon;
}

// How many things that are, in the lower right corner.
static void draw_count(Canvas *c, uint32_t n, double k) {
    Canvas words = {0};
    WCHAR text[16];
    SIZE size = {0};
    wsprintfW(text, L"%u", n);
    HFONT font = CreateFontW(-(int)lround(12 * k), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    HGDIOBJ was = SelectObject(c->dc, font);
    GetTextExtentPoint32W(c->dc, text, (int)wcslen(text), &size);
    SelectObject(c->dc, was);
    double h = 20, w = fmin(fmax(size.cx / k + 12, h), c->w / k);
    if (open_canvas(&words, w, h, k)) {
        RECT box = {0, 0, words.w, words.h};
        SelectObject(words.dc, font);
        SetTextColor(words.dc, 0xFFFFFF);
        SetBkMode(words.dc, TRANSPARENT);
        DrawTextW(words.dc, text, -1, &box, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        GdiFlush();
        for (int j = 0; j < words.h && j < c->h; j++)
            for (int i = 0; i < words.w && i < c->w; i++) {
                uint32_t *at = &c->bits[(c->h - words.h + j) * c->w + c->w - words.w + i];
                double rgba[4] = {*at >> 16 & 255, *at >> 8 & 255, *at & 255, *at >> 24}, on = clamp(0.5 - from_box((i + 0.5) / k - w / 2, (j + 0.5) / k - h / 2, w, h, h / 2) * k);
                lay(rgba, BD_NOTICE_RED, on);
                lay(rgba, 0xFFFFFF, on * (words.bits[j * words.w + i] >> 8 & 255) / 255);
                *at = join(rgba);
            }
    }
    drop_canvas(&words);
    DeleteObject(font);
}

// The icons of the first three, one behind the other.
static BOOL draw_parcel(const Parcel *p, Canvas *c, double *k) {
    static const GUID LIST = {0x46EB5926, 0x582E, 0x4017, {0x9F, 0xDF, 0xE8, 0x99, 0x8D, 0xAA, 0x09, 0x50}};
    IImageList *from = NULL;
    uint32_t top[3], shown = 0, n = 0;
    int w = 0, h = 0;
    for (uint32_t i = 0; i < p->count; i++) {
        if (wcschr(p->about->fgd[i].cFileName, '\\')) continue; // it is inside of another one
        if (shown < ARRAYSIZE(top)) top[shown++] = i;
        n++;
    }
    if (FAILED(SHGetImageList(SHIL_EXTRALARGE, &LIST, (void **)&from))) return FALSE;
    if (SUCCEEDED(IImageList_GetIconSize(from, &w, &h)) && w > 0) {
        *k = w / 48.0;
        double more = 8 * (shown - 1) + 6;
        if (open_canvas(c, 48 + more, 48 + more, *k)) {
            for (uint32_t i = shown; i--;) {
                HICON icon = icon_of(from, p, top[i]);
                int at = (int)lround(8 * i * *k);
                if (icon) DrawIconEx(c->dc, at, at, icon, w, h, 0, NULL, DI_NORMAL), DestroyIcon(icon);
            }
            GdiFlush();
            if (n > 1) draw_count(c, n, *k);
        }
    }
    IImageList_Release(from);
    return c->bits != NULL;
}

static void hang_picture(Parcel *p) {
    Canvas c = {0};
    double k = 1;
    IDragSourceHelper *helper = NULL;
    IDragSourceHelper2 *more = NULL;
    if (!draw_parcel(p, &c, &k)) return;
    if (SUCCEEDED(CoCreateInstance(&CLSID_DragDropHelper, NULL, CLSCTX_INPROC_SERVER, &IID_IDragSourceHelper, (void **)&helper))) {
        // Then it also says where they would go.
        if (SUCCEEDED(IDragSourceHelper_QueryInterface(helper, &IID_IDragSourceHelper2, (void **)&more))) {
            IDragSourceHelper2_SetFlags(more, DSH_ALLOWDROPDESCRIPTIONTEXT);
            IDragSourceHelper2_Release(more);
        }
        SHDRAGIMAGE picture = {.sizeDragImage = {c.w, c.h}, .ptOffset = {(LONG)lround(24 * k), (LONG)lround(40 * k)}, .hbmpDragImage = c.bitmap, .crColorKey = CLR_NONE};
        DeleteDC(c.dc);
        c.dc = NULL;
        // It belongs to the shell once that has taken it.
        if (SUCCEEDED(IDragSourceHelper_InitializeFromBitmap(helper, &picture, &p->data))) c.bitmap = NULL;
        IDragSourceHelper_Release(helper);
    }
    drop_canvas(&c);
}

// ---------------------------------------------------------------- the pull

static LRESULT CALLBACK on_bait(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE; // the keyboard stays where it is
    if (msg == WM_LBUTTONDOWN) SetWindowLongPtrW(w, GWLP_USERDATA, TRUE);
    return DefWindowProcW(w, msg, wp, lp);
}

static BOOL is_clicked(HWND w) { return GetWindowLongPtrW(w, GWLP_USERDATA) != 0; }

// Waits for so many ms. What comes after the click is for the pull itself.
static void hear(HWND w, DWORD ms) {
    MsgWaitForMultipleObjects(0, NULL, FALSE, ms, QS_ALLINPUT);
    for (MSG m; !(w && is_clicked(w)) && PeekMessageW(&m, NULL, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

static BOOL is_over(Parcel *p) {
    AcquireSRWLockShared(&lock);
    BOOL over = p->aborted || p->over;
    ReleaseSRWLockShared(&lock);
    return over;
}

// Brings the window under the pointer, and has the button pressed there. Answers whether the click arrived.
static BOOL catch_click(Parcel *p, HWND w) {
    BOOL pressed = FALSE;
    for (ULONGLONG since = GetTickCount64(); !pressed; hear(w, 5)) {
        POINT at;
        if (GetTickCount64() - since > CATCH_MS || !GetCursorPos(&at)) return FALSE;
        SetWindowPos(w, HWND_TOPMOST, at.x - HALF, at.y - HALF, 2 * HALF, 2 * HALF, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        // Whatever lies over it would be clicked on instead.
        if (WindowFromPoint(at) != w) continue;
        AcquireSRWLockExclusive(&lock);
        BOOL wanted = !p->aborted;
        if (wanted) pressed = p->holds = bd_carry(1, &at);
        ReleaseSRWLockExclusive(&lock);
        if (!pressed) return FALSE;
    }
    for (ULONGLONG since = GetTickCount64(); !is_clicked(w) && !is_over(p) && GetTickCount64() - since < CLICK_MS;) hear(w, 20);
    return is_clicked(w) && !is_over(p);
}

static void pull(Parcel *p) {
    HINSTANCE me = GetModuleHandleW(NULL);
    WNDCLASSW c = {.lpfnWndProc = on_bait, .hInstance = me, .hCursor = LoadCursorW(NULL, IDC_ARROW), .hbrBackground = GetStockObject(BLACK_BRUSH), .lpszClassName = L"BloodDeskFiles"};
    RegisterClassW(&c);
    // One that nobody could see at all would not be clicked on either.
    HWND w = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, me, NULL);
    HRESULT r = E_FAIL;
    DWORD effect = DROPEFFECT_NONE;
    if (w && SetLayeredWindowAttributes(w, 0, 1, LWA_ALPHA) && catch_click(p, w)) {
        ShowWindow(w, SW_HIDE);
        r = DoDragDrop(&p->data, &p->source, DROPEFFECT_COPY, &effect);
    }
    AcquireSRWLockExclusive(&lock);
    let_go(p);
    if (!p->hangs) say(p, BD_PARCEL_STUCK);
    else if (!p->falls || !((r == DRAGDROP_S_DROP && effect) || p->copies || p->taken)) say(p, BD_PARCEL_SPURNED);
    else {
        say(p, BD_PARCEL_TAKEN);
        // Whoever reads on after the drop says later how that went. Everyone else is done by now, and says so here.
        if (!p->copies) say(p, r == DRAGDROP_S_DROP && effect ? BD_PARCEL_FETCHED : given_up(p, r));
    }
    ReleaseSRWLockExclusive(&lock);
    if (w) DestroyWindow(w);
}

// Answers whoever reads it, for as long as anybody does.
static void serve(Parcel *p) {
    while (!is_over(p)) {
        AcquireSRWLockExclusive(&lock);
        // Nobody has it any more, so whoever took it has ended without a word.
        if (p->refs == 1) say(p, left_out(p) ? given_up(p, S_OK) : BD_PARCEL_FETCHED);
        ReleaseSRWLockExclusive(&lock);
        hear(NULL, 500);
    }
    // They may still have to tidy up.
    for (ULONGLONG since = GetTickCount64(); p->refs > 1 && GetTickCount64() - since < 3000;) hear(NULL, 50);
    CoDisconnectObject((IUnknown *)&p->data, 0);
}

static DWORD WINAPI carry(void *its) {
    Parcel *p = its;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Whoever runs without a person has no desktop, and nobody may drop anything on the lock screen.
    BOOL ready = bd_is_person() && bd_desktop_shows() && SUCCEEDED(OleInitialize(NULL));
    if (ready && SUCCEEDED(SHCreateDataObject(NULL, 0, NULL, NULL, &IID_IDataObject, (void **)&p->store))) {
        hang_picture(p);
        if (!is_over(p)) pull(p);
        serve(p);
    }
    AcquireSRWLockExclusive(&lock);
    say(p, BD_PARCEL_STUCK);
    ReleaseSRWLockExclusive(&lock);
    release(p);
    if (ready) OleUninitialize();
    return 0;
}

// ---------------------------------------------------------------- what Blood calls

// Explorer does what a name says, even where that leads out of the folder under the pointer.
static BOOL is_plain(const WCHAR *name) {
    for (const WCHAR *at = name;; at++) {
        if (*at && *at != '/') {
            if (*at < 32 || wcschr(L"\\:*?\"<>|", *at)) return FALSE;
            continue;
        }
        // Neither nothing, nor a dot or two, nor what Windows would take away.
        if (at == name || at[-1] == '/' || at[-1] == '.' || at[-1] == ' ') return FALSE;
        if (!*at) return TRUE;
    }
}

static BOOL read_line(Parcel *p, uint32_t i, const char *line, const char *end) {
    FILEDESCRIPTORW *d = &p->about->fgd[i];
    ULONGLONG size = 0;
    if (end - line < 5 || !memchr("FDP", line[0], 3) || line[1] != ' ') return FALSE;
    const char *at = line + 2;
    for (; at < end && *at >= '0' && *at <= '9'; at++) {
        ULONGLONG digit = (ULONGLONG)(*at - '0');
        if (size > (ULLONG_MAX - digit) / 10) return FALSE;
        size = size * 10 + digit;
    }
    if (at == line + 2 || end - at < 2 || *at != ' ') return FALSE;
    // One that is too long has no room there. One with a zero in it would end where that is.
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, at + 1, (int)(end - at - 1), d->cFileName, MAX_PATH - 1);
    if (!n || wcslen(d->cFileName) != (size_t)n || !is_plain(d->cFileName)) return FALSE;
    for (WCHAR *c = d->cFileName; *c; c++)
        if (*c == '/') *c = '\\';
    BOOL folder = line[0] == 'D';
    d->dwFlags = FD_UNICODE | FD_ATTRIBUTES | (folder ? 0 : FD_FILESIZE);
    d->dwFileAttributes = folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    d->nFileSizeHigh = folder ? 0 : (DWORD)(size >> 32), d->nFileSizeLow = folder ? 0 : (DWORD)size;
    p->items[i].what = line[0];
    return TRUE;
}

// Where the folder with that name is in a table of all folders so far, or would be. It has one more than their numbers.
static uint32_t *slot_of(const Parcel *p, uint32_t *folders, const WCHAR *name, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) h = (h ^ name[i]) * 16777619u;
    for (;; h++) {
        uint32_t *at = &folders[h % (2 * MANY)];
        const WCHAR *other = *at ? p->about->fgd[*at - 1].cFileName : NULL;
        if (!other || (!wcsncmp(other, name, len) && !other[len])) return at;
    }
}

// Explorer asks what to do about a folder that it has made already, for something in it. So every folder comes once, and
// before all that is in it.
static BOOL is_in_turn(const Parcel *p, uint32_t i, uint32_t *folders) {
    const WCHAR *name = p->about->fgd[i].cFileName, *last = wcsrchr(name, '\\');
    if (last && !*slot_of(p, folders, name, (size_t)(last - name))) return FALSE;
    if (p->items[i].what != 'D') return TRUE;
    uint32_t *mine = slot_of(p, folders, name, wcslen(name));
    if (*mine) return FALSE;
    *mine = i + 1;
    return TRUE;
}

static Parcel *open_parcel(uint32_t id, const char *list, size_t len) {
    static IDataObjectVtbl data = {data_ask, data_keep, data_release, data_get, data_get_here, data_query, data_canonical, data_set, data_formats, data_advise, data_unadvise, data_advised};
    static IDataObjectAsyncCapabilityVtbl later = {later_ask, later_keep, later_release, later_set, later_get, later_start, later_going, later_end};
    static IDropSourceVtbl source = {source_ask, source_keep, source_release, source_go_on, source_feel};
    Parcel *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    *p = (Parcel){.data = {&data}, .later = {&later}, .source = {&source}, .refs = 1, .id = id, .end = &p->first};
    const char *end = list + len;
    for (size_t i = 0; i < len; i++) p->count += list[i] == '\n' || i + 1 == len;
    BOOL ok = p->count && p->count <= MANY && (p->news = CreateEventW(NULL, TRUE, FALSE, NULL)) && (p->items = calloc(p->count, sizeof *p->items))
        && (p->about = calloc(1, sizeof *p->about + p->count * sizeof(FILEDESCRIPTORW)));
    uint32_t *folders = ok ? calloc(2 * MANY, sizeof *folders) : NULL;
    ok = folders != NULL;
    if (ok) p->about->cItems = p->count;
    for (uint32_t i = 0; ok && i < p->count; i++) {
        const char *stop = memchr(list, '\n', (size_t)(end - list));
        ok = read_line(p, i, list, stop ? stop : end) && is_in_turn(p, i, folders);
        list = stop ? stop + 1 : end;
    }
    free(folders);
    if (ok) return p;
    release(p);
    return NULL;
}

void bd_parcel_lift(uint32_t parcel, const uint8_t *list, size_t len) {
    static const WCHAR *const names[FORMATS] = {CFSTR_FILEDESCRIPTORW, CFSTR_FILECONTENTS, CFSTR_PREFERREDDROPEFFECT, CFSTR_ZONEIDENTIFIER};
    for (int i = 0; i < FORMATS; i++) formats[i] = (CLIPFORMAT)RegisterClipboardFormatW(names[i]);
    Parcel *p = open_parcel(parcel, (const char *)list, len);
    if (!p) {
        bd_push(&bd_queues[BD_FILES], (BdEvent){.kind = BD_PARCEL, .a = parcel, .b = BD_PARCEL_STUCK}, NULL, 0);
        return;
    }
    AcquireSRWLockExclusive(&lock);
    p->next = all, all = p;
    ReleaseSRWLockExclusive(&lock);
    HANDLE thread = CreateThread(NULL, 0, carry, p, 0, NULL);
    if (thread) {
        CloseHandle(thread);
        return;
    }
    AcquireSRWLockExclusive(&lock);
    say(p, BD_PARCEL_STUCK);
    ReleaseSRWLockExclusive(&lock);
    release(p);
}

void bd_parcel_drop(uint32_t parcel, uint32_t x, uint32_t y) {
    POINT place;
    RECT screen;
    BOOL known = bd_shared_place((int32_t)x, (int32_t)y, &place, &screen);
    AcquireSRWLockExclusive(&lock);
    Parcel *p = find(parcel);
    if (p && !p->let_go) {
        p->let_go = GetTickCount64(), p->known = known, p->place = place;
        // Before it hangs there the button would only click on something.
        if (p->hangs) let_go(p);
    }
    ReleaseSRWLockExclusive(&lock);
}

void bd_parcel_abort(uint32_t parcel) {
    AcquireSRWLockExclusive(&lock);
    Parcel *p = find(parcel);
    if (p) {
        // First this, so that whoever hears of the button knows better than to drop it.
        p->aborted = TRUE;
        let_go(p);
        leave(p);
    }
    ReleaseSRWLockExclusive(&lock);
}

int32_t bd_parcel_put(uint32_t parcel, uint32_t item, const uint8_t *data, size_t len, uint32_t last) {
    int32_t ok = 1;
    AcquireSRWLockExclusive(&lock);
    Parcel *p = find(parcel);
    if (p && item < p->count && item >= p->reading && p->items[item].what != 'D' && !p->items[item].ended && (len || last)) {
        Piece *x = p->held && p->held + sizeof *x + len > ROOM ? NULL : malloc(sizeof *x + len);
        ok = x != NULL;
        if (x) {
            *x = (Piece){.item = item, .last = last, .len = len};
            if (len) memcpy(x->data, data, len);
            *p->end = x, p->end = &x->next;
            p->held += sizeof *x + len;
            SetEvent(p->news);
        }
    }
    ReleaseSRWLockExclusive(&lock);
    return ok;
}

void bd_parcel_done(uint32_t parcel, uint32_t item, uint32_t ok) { (void)parcel, (void)item, (void)ok; }

uint32_t bd_downloads(uint8_t *buf, size_t len) {
    WCHAR *path = NULL;
    int n = 0;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Downloads, 0, NULL, &path))) n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, (char *)buf, (int)len, NULL, NULL);
    CoTaskMemFree(path);
    return n > 0 ? (uint32_t)n - 1 : 0;
}

void bd_mark_foreign(const uint8_t *path, size_t len) {
    static const WCHAR after[] = L":Zone.Identifier";
    static const char note[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    enum { BEFORE = 8 };
    int n = len && len < 1 << 17 ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)path, (int)len, NULL, 0) : 0;
    WCHAR *whole = n ? calloc(BEFORE + (size_t)n + ARRAYSIZE(after), sizeof *whole) : NULL;
    if (!whole) return;
    WCHAR *name = whole + BEFORE, *from = name;
    MultiByteToWideChar(CP_UTF8, 0, (const char *)path, (int)len, name, n);
    for (int i = 0; i < n; i++)
        if (name[i] == '/') name[i] = '\\';
    // Windows finds a long one only with this in front. \\server\share becomes \\?\UNC\server\share.
    BOOL is_long = n + ARRAYSIZE(after) > 248;
    if (is_long && n > 2 && name[1] == ':' && name[2] == '\\') from = memcpy(name - 4, L"\\\\?\\", 4 * sizeof *name);
    else if (is_long && n > 2 && name[0] == '\\' && name[1] == '\\' && name[2] != '?' && name[2] != '.') from = memcpy(name - 6, L"\\\\?\\UNC", 7 * sizeof *name);
    // Where there is no file, the mark alone would make an empty one.
    BOOL there = GetFileAttributesW(from) != INVALID_FILE_ATTRIBUTES;
    memcpy(name + n, after, sizeof after);
    HANDLE f = there ? CreateFileW(from, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL) : INVALID_HANDLE_VALUE;
    free(whole);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD done;
    WriteFile(f, note, sizeof note - 1, &done, NULL);
    CloseHandle(f);
}
