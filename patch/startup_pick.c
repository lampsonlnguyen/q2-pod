/* Display → Startup Screen's picker (settings.c ringnav_display's row, startup_open), a page of its
 * own as the Lock Screen's picture grid: Default, then the card's GIFs in bootanimations by file
 * name, three a row, each a picture of its fullest frame, the one in use ticked. A tile opens its
 * preview, the GIF looping at its own delays, and its row puts it to use. The pictures are the
 * Q2's ffmpeg's, one child at a time (pg_poll), in SP_TMP: a tile's, kept there by name and size
 * until the next boot, and the preview's frames, made again for each and played as they come. A GIF
 * past the limits (startup_fits) is refused with a toast as it is tapped, before its preview; one
 * within them is copied as it is (busybox cp) into the slot BOOT_GIF does not name, as SP_GIF, and
 * S90play plays it at its own rate, turned a quarter clockwise as the splash is stored (build.py
 * BOOT_PLAY_GIF). A UI timer watches the child (startup_poll): once the copy is whole a second
 * child, busybox sync, puts it on flash; then BOOT_GIF names the slot and the GIF (blob_io: a .tmp,
 * fsync, rename) and the other slot goes. Default removes BOOT_GIF, then both slots. A slot saved
 * before this holds JPEG frames (001.jpg on), which S90play still plays and slot_clear removes.
 * ponytail: the card file is read twice, by the check and by cp, so a file changed between them
 * is copied unchecked, killed past SP_GIF_MAX; the boot's ffmpeg plays whatever it holds, cropped
 * to the screen and cut at the boot's bound. */
#include "navigation.h"

#define SP_DIR "/mnt/mmc/bootanimations"
#define SP_ROWS 32
#define SP_NAME 96
#define SP_GIF_MAX (512u << 10)
#define SP_W 375
#define SP_H 320
#define SP_CS BOOT_GIF_CS /* 3 s in all, in a GIF's hundredths */
/* Each frame shown 1/30 s or more: 3.33 hundredths, so a 30 fps GIF's 3s and 4s pass */
#define SP_MIN_CS 3
#define SP_GIF BOOT_GIF_FILE /* the slot's copy, which BOOT_PLAY_GIF plays */
/* the JPEG frames a slot held before (001.jpg to 046.jpg), removed with it */
#define SP_FRAMES 46
/* /mnt/data's room (17.7 MB in all) for a copied GIF beside an old slot's frames: theme_pick.c's 2
 */
#define SP_ROOM_MB 5
/* cp's time, killed past it; sync's is FF_WAIT_MS */
#define SP_WAIT_MS 30000
#define SP_POLL_MS 100
/* The pictures' folder: tiles' t-<key>.jpg, the preview's f-001.jpg on */
#define SP_TMP "/tmp/q2-startup"
#define SP_PV_FRAMES (SP_CS / SP_MIN_CS) /* the most frames a GIF that fits has */
#define TILE_W 120 /* the Lock Screen grid's: three across, the picture inset 3 */
#define TILE_H 104

enum { SP_IDLE, SP_CONVERT, SP_SYNC };
static struct {
    char names[SP_ROWS][SP_NAME]; /* the rows' GIFs, a row's ctx its place (-1 Default) */
    char name[SP_NAME];           /* the job's GIF, for BOOT_GIF */
    unsigned timer, at;           /* the job's poll; when its child started, or was killed */
    int step, pid, killed, big;   /* big: the copy passed SP_GIF_MAX, said as its own failure */
    char slot;                    /* the job's slot, 'a' or 'b' */
} sp __attribute__((section(".scratch")));

/* The GIF's sub-blocks from *i, which ends past their terminator: 0 when they run off its end. */
static int sub_blocks(const unsigned char *b, unsigned n, unsigned *i) {
    while (*i < n) {
        unsigned k = b[(*i)++];
        if (!k) return 1;
        if (k > n - *i) return 0;
        *i += k;
    }
    return 0;
}

/* A GIF the picker takes: whole to its trailer, a 375x320 screen, every frame in it, each shown
 * SP_MIN_CS or more and SP_CS in all. A delay under 2 hundredths reads as 10, and a frame without
 * a graphic control of its own is 10, as ffmpeg's GIF reader resets the delay after each frame.
 * Its frame count, 0 for none; with cs, each frame's delay there (SP_PV_FRAMES at most, as the
 * limits allow no more). */
static int gif_frames(const unsigned char *b, unsigned n, unsigned short *cs) {
    if (n < 13 || (memcmp(b, "GIF87a", 6) && memcmp(b, "GIF89a", 6)) ||
        (b[6] | b[7] << 8) != SP_W || (b[8] | b[9] << 8) != SP_H)
        return 0;
    unsigned i = 13, frames = 0, total = 0, delay = 10;
    if (b[10] & 0x80) i += 3u << ((b[10] & 7) + 1); /* the global colour table */
    while (i < n) {
        unsigned c = b[i++];
        if (c == 0x3b) return (int)frames;
        if (c == 0x21) { /* an extension: a graphic control's delay, the others passed */
            if (i >= n) return 0;
            if (b[i] == 0xf9 && n - i >= 6 && b[i + 1] == 4) delay = b[i + 3] | b[i + 4] << 8;
            ++i;
            if (!sub_blocks(b, n, &i)) return 0;
            continue;
        }
        if (c != 0x2c || n - i < 10) return 0;
        unsigned x = b[i] | b[i + 1] << 8, y = b[i + 2] | b[i + 3] << 8,
                 w = b[i + 4] | b[i + 5] << 8, h = b[i + 6] | b[i + 7] << 8, flags = b[i + 8];
        if (!w || !h || x + w > SP_W || y + h > SP_H) return 0;
        i += 9;
        if (flags & 0x80) i += 3u << ((flags & 7) + 1); /* a local colour table */
        if (i >= n) return 0;
        ++i; /* the LZW code size */
        if (!sub_blocks(b, n, &i)) return 0;
        unsigned shown = delay < 2 ? 10 : delay;
        delay = 10;
        if (shown < SP_MIN_CS || (total += shown) > SP_CS) return 0;
        if (cs) cs[frames] = (unsigned short)shown;
        ++frames;
    }
    return 0;
}
static int startup_fits(const unsigned char *b, unsigned n) { return gif_frames(b, n, 0) > 0; }

/* Slot s's folder, with frame > 0 an old JPEG frame of it, with frame < 0 its GIF. */
static void slot_path(char *out, unsigned size, char s, int frame) {
    if (frame > 0)
        tk_snprintf(out, size, BOOT_GIF "-%c/%03d.jpg", s, frame);
    else if (frame < 0)
        tk_snprintf(out, size, BOOT_GIF "-%c/" SP_GIF, s);
    else
        tk_snprintf(out, size, BOOT_GIF "-%c", s);
}
static void slot_clear(char s) {
    char path[48];
    for (int k = -1; k <= SP_FRAMES; ++k)
        if (k) slot_path(path, sizeof path, s, k), unlink(path);
}
/* Slot s's GIF: 1 when it is there, 0 when it isn't (or is empty), -1 past SP_GIF_MAX. */
static int slot_gif(char s) {
    char path[48];
    slot_path(path, sizeof path, s, -1);
    long size = file_size(path);
    return size > (long)SP_GIF_MAX ? -1 : size > 0;
}

/* The slot BOOT_GIF names, 0 for none; its GIF's name into name (SP_NAME), when given. */
static char mark_slot(char *name) {
    unsigned n = 0;
    char *b = read_all(BOOT_GIF, SP_NAME + 1, &n), s = 0;
    if (b && n >= 2 && (b[0] == 'a' || b[0] == 'b') && b[1] == '\n') s = b[0];
    if (name) tk_snprintf(name, SP_NAME, "%s", s ? b + 2 : "");
    free(b);
    return s;
}

/* A child killed and waited for, up to FF_GRACE_MS: as bt_handover.c's grace, a kill is not
 * death. ponytail: uninterruptible I/O can outlast FF_GRACE_MS, as in ff_reap; the child is then
 * left, a zombie once its I/O ends */
static void reap(int pid) {
    int status;
    chapter_kill(pid, 9);
    for (unsigned n = 0; n < FF_GRACE_MS / 20; ++n) {
        int got = waitpid(pid, &status, 1); /* WNOHANG */
        if (got == pid || (got < 0 && *__errno_location() != 4))
            break; /* reaped, or none to reap */
        sleep_ms(20);
    }
}

static void pg_stop(void);
/* USB mode (navigation.c ringnav_usbmode, where the card's other jobs end): the job ends before
 * the card goes, its child killed and waited for, its slot cleared, no toast; the picker's ffmpeg
 * too, the page left as it is. */
void startup_card_away(void) {
    pg_stop();
    if (sp.step == SP_IDLE) return;
    int pid = sp.pid;
    stop_timer(&sp.timer);
    sp.step = SP_IDLE, sp.pid = 0;
    reap(pid);
    slot_clear(sp.slot);
}

static int startup_end(int ok) {
    static const char *const said[] = { N_("Could not save startup animation"),
                                        N_("Startup animation saved"),
                                        N_("Startup animation is too large") };
    char s = sp.slot;
    sp.step = SP_IDLE, sp.pid = 0, sp.timer = 0; /* first: the toast's loop polls again */
    slot_clear(ok ? (s == 'a' ? 'b' : 'a') : s);
    /* The toast, under durations_poll's conditions: AWTK's nested loops quit newest first, so a
     * toast over a closing dialog would take its quit. A skipped toast is not queued. */
    if (!navigator_window_is_exist("updatemusic_dialog") &&
        !navigator_window_is_exist("usbmode_page") && usable() && !g_poweroff_state && !st.toasts &&
        !pointer_down())
        toast(tr(said[ok ? 1 : sp.big ? 2 : 0]));
    return 0;
}

/* The job's child, every SP_POLL_MS: cp, then sync, then BOOT_GIF. A child past its time is
 * killed; one not dead FF_GRACE_MS after is given up unreaped, as ff_reap gives one up. */
static int startup_poll(const void *unused) {
    if (sp.step == SP_IDLE) return 0;                  /* again inside the toast's loop */
    int status = 0, got = waitpid(sp.pid, &status, 1); /* WNOHANG */
    unsigned ran = time_now_ms() - sp.at;
    if (!got || (got < 0 && *__errno_location() == 4)) { /* running, or EINTR */
        if (sp.killed && ran >= FF_GRACE_MS) return startup_end(0);
        /* a copy past SP_GIF_MAX (a card file that grew after the check) is killed at once */
        if (!sp.killed && sp.step == SP_CONVERT && slot_gif(sp.slot) < 0) sp.big = 1;
        if (!sp.killed && (sp.big || ran >= (sp.step == SP_CONVERT ? SP_WAIT_MS : FF_WAIT_MS)))
            chapter_kill(sp.pid, 9), sp.killed = 1, sp.at = time_now_ms();
        return 8; /* RET_REPEAT */
    }
    int ok = got == sp.pid && !status && !sp.killed;
    if (ok && sp.step == SP_CONVERT) {
        int kept = slot_gif(sp.slot), pid = kept > 0 ? fork() : -1;
        sp.big = kept < 0;
        if (!pid) {
            execl("/bin/sync", "sync", (char *)0);
            child_exit(127);
        }
        if (pid > 0) return sp.step = SP_SYNC, sp.pid = pid, sp.at = time_now_ms(), 8;
        ok = 0;
    }
    char mark[2 + SP_NAME];
    int n = tk_snprintf(mark, sizeof mark, "%c\n%s", sp.slot, sp.name);
    return startup_end(ok && blob_io(BOOT_GIF, BOOT_GIF ".tmp", mark, (unsigned)n, 1));
}

static int startup_convert(const char *name) {
    char path[sizeof SP_DIR + SP_NAME], dir[48], out[64];
    unsigned n = 0;
    tk_snprintf(path, sizeof path, SP_DIR "/%s", name);
    unsigned char *b = read_all(path, SP_GIF_MAX, &n);
    int fits = b && startup_fits(b, n);
    free(b);
    if (!fits) return toast(tr("Startup GIF must be 375x320, up to 512 KB, 3 s and 30 fps")), 0;
    sp.slot = mark_slot(0) == 'a' ? 'b' : 'a';
    slot_clear(sp.slot); /* a cut job's, before the room is counted */
    if (!card_room("/mnt/data", SP_ROOM_MB, 0))
        return toast(tr("Not enough room for the startup animation")), 0;
    slot_path(dir, sizeof dir, sp.slot, 0);
    mkdir(dir, 0755);
    tk_snprintf(out, sizeof out, "%s/%s", dir, SP_GIF);
    char *const args[] = { "/bin/cp", path, out, 0 };
    int pid = fork();
    if (!pid) {
        child_oom_first();
        chapter_execv(args[0], args);
        child_exit(127);
    }
    if (pid < 0) return toast(tr("Could not save startup animation")), 0;
    sp.step = SP_CONVERT, sp.pid = pid, sp.killed = sp.big = 0, sp.at = time_now_ms();
    tk_snprintf(sp.name, sizeof sp.name, "%s", name);
    rearm(&sp.timer, startup_poll, SP_POLL_MS);
    if (!sp.timer) { /* as coverflow_land.c ends its job: no poll, so none to end this one */
        startup_card_away();
        return toast(tr("Could not save startup animation")), 0;
    }
    return 1;
}

static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }

/* A file the picker lists: a .gif, not hidden, a name BOOT_GIF's line can keep. */
static int listed(const char *name) {
    const char *dot = strrchr(name, '.');
    return name[0] != '.' && dot && !strcasecmp(dot, ".gif") && !strrchr(name, '\n') &&
           strlen(name) < SP_NAME;
}

/* Display's Startup Screen row shows while there is a pick: a GIF in the card's folder, or one in
 * use, which Default takes away. */
int startup_offered(void) {
    if (mark_slot(0)) return 1;
    int found = 0;
    void *d = opendir(SP_DIR);
    for (struct dirent *e; d && !found && (e = readdir(d));) found = listed(e->d_name);
    if (d) closedir(d);
    return found;
}

/* The picker's page. A tile's ctx is its place: 0 Default, k + 1 the GIF sp.names[k]. */
enum { PG_GRID, PG_LOADING, PG_PREVIEW };
#define PG_THUMB 1 /* the worker's job: a tile's picture, or the preview's frames */
#define PG_FRAMES 2
static struct {
    widget_t *page, *image;           /* the page; the preview's picture */
    widget_t *tile[SP_ROWS + 1];      /* each tile's picture, Default's first (none) */
    int n, want, mode, frames, frame; /* GIFs listed; the tile shown; the frames looping */
    int pid, job, at, queued;         /* the worker's ffmpeg, its job and tile; the preview asked */
    int next;                         /* the next tile to give a picture */
    int ready;                        /* the preview's frames written whole so far */
    unsigned poll, anim, later;       /* the worker's poll; the loop's turn; a rebuild's pass */
    unsigned short cs[SP_PV_FRAMES];  /* the previewed frames' delays */
} pg __attribute__((section(".scratch")));

/* Tile k's picture (k from 1), by its GIF's name and size: kept between pages, a changed GIF a
 * new one. */
static void thumb_path(char *out, unsigned size, int k, int url) {
    char path[sizeof SP_DIR + SP_NAME];
    tk_snprintf(path, sizeof path, SP_DIR "/%s", sp.names[k - 1]);
    unsigned key = 2166136261u ^ (unsigned)file_size(path);
    for (const char *c = sp.names[k - 1]; *c; ++c) key = (key ^ (unsigned char)*c) * 16777619u;
    tk_snprintf(out, size, "%s" SP_TMP "/t-%08x.jpg", url ? "file://" : "", key);
}
static void frame_path(char *out, unsigned size, int k, int url) {
    tk_snprintf(out, size, "%s" SP_TMP "/f-%03d.jpg", url ? "file://" : "", k + 1);
}

/* A tile's candidates: every third frame, small, as s-001.jpg on; the largest, the frame with the
 * most in it (a GIF often fades in from black, or out to it), becomes the tile's picture. */
#define SP_CANDIDATES ((SP_PV_FRAMES + 2) / 3)
static void scratch_path(char *out, unsigned size, int k) {
    tk_snprintf(out, size, SP_TMP "/s-%03d.jpg", k + 1);
}

/* The worker's child: ffmpeg from the GIF, as the boot's own, into the job's pictures. Every
 * frame as it comes (-vsync passthrough): image2's own timing doubles and drops frames. */
static int pg_start(int job, int k) {
    char src[sizeof SP_DIR + SP_NAME], out[64];
    tk_snprintf(src, sizeof src, SP_DIR "/%s", sp.names[k - 1]);
    tk_snprintf(out, sizeof out, job == PG_THUMB ? SP_TMP "/s-%%03d.jpg" : SP_TMP "/f-%%03d.jpg");
    /* a tile 112x96, the preview 224x192: 375x320 scaled, sides even for the JPEG's 4:2:0; the
     * preview's by area, a quarter less work than the default bicubic */
    char *const thumb[] = { "/usr/bin/ffmpeg",
                            "-nostdin",
                            "-v",
                            "quiet",
                            "-f",
                            "gif",
                            "-i",
                            src,
                            "-vsync",
                            "passthrough",
                            "-frames:v",
                            "34",
                            "-vf",
                            "select=not(mod(n\\,3)),scale=112:96",
                            "-q:v",
                            "3",
                            "-f",
                            "image2",
                            "-y",
                            out,
                            0 },
                *const frames[] = { "/usr/bin/ffmpeg",
                                    "-nostdin",
                                    "-v",
                                    "quiet",
                                    "-f",
                                    "gif",
                                    "-i",
                                    src,
                                    "-vsync",
                                    "passthrough",
                                    "-frames:v",
                                    "100",
                                    "-vf",
                                    "scale=224:192:flags=area",
                                    "-q:v",
                                    "4",
                                    "-f",
                                    "image2",
                                    "-y",
                                    out,
                                    0 };
    _Static_assert(SP_PV_FRAMES == 100 && SP_CANDIDATES == 34, "-frames:v 100 and 34");
    int pid = fork();
    if (!pid) {
        child_oom_first();
        chapter_execv(thumb[0], job == PG_THUMB ? thumb : frames);
        child_exit(127);
    }
    if (pid < 0) return 0;
    pg.pid = pid, pg.job = job, pg.at = k;
    return 1;
}

static void preview(void);
static void grid(void);
static int pg_poll(const void *unused);
/* The next job, the preview first, then the next tile without its picture: started, or the
 * worker's poll stopped once there's none. */
static int pg_next(void) {
    if (pg.queued) {
        pg.queued = 0;
        for (int k = 0; k < SP_PV_FRAMES; ++k) {
            char path[64];
            frame_path(path, sizeof path, k, 0);
            unlink(path);
        }
        pg.ready = 0;
        if (pg_start(PG_FRAMES, pg.want)) return 8;
        toast(tr("Could not preview startup animation"));
        grid();
    }
    for (char path[sizeof SP_DIR + SP_NAME]; pg.next <= pg.n; ++pg.next) {
        thumb_path(path, sizeof path, pg.next, 0);
        if (!access(path, 0)) continue;
        /* none for a GIF its tap would refuse, whose tile keeps its name. ponytail: the GIF is read
         * here, on the UI thread, a tile a poll */
        unsigned n = 0;
        tk_snprintf(path, sizeof path, SP_DIR "/%s", sp.names[pg.next - 1]);
        unsigned char *b = read_all(path, SP_GIF_MAX, &n);
        int frames = b ? gif_frames(b, n, 0) : 0;
        free(b);
        for (int c = 0; frames && c < SP_CANDIDATES; ++c)
            scratch_path(path, sizeof path, c), unlink(path);
        if (frames && pg_start(PG_THUMB, pg.next)) return ++pg.next, 8;
    }
    pg.poll = 0;
    return 0;
}

/* Every SP_POLL_MS while the worker has a job: its child's end shows what it made. */
static int pg_poll(const void *unused) {
    if (!pg.page) return pg.poll = 0, 0;
    if (pg.pid) {
        int status = 0, got = waitpid(pg.pid, &status, 1);           /* WNOHANG */
        int running = !got || (got < 0 && *__errno_location() == 4); /* or EINTR */
        if (pg.job == PG_FRAMES && pg.at == pg.want && pg.mode != PG_GRID) {
            /* a frame is whole once ffmpeg has opened the next, or has ended: the preview plays
             * from the first, as ffmpeg makes them faster than most GIFs show them */
            char path[64];
            for (;; ++pg.ready) {
                frame_path(path, sizeof path, pg.ready + (running ? 1 : 0), 0);
                if (pg.ready >= pg.frames || access(path, 0)) break;
            }
            if (pg.mode == PG_LOADING && pg.ready) preview();
        }
        if (running) return 8;
        int ok = got == pg.pid && !status, k = pg.at;
        pg.pid = 0;
        if (pg.job == PG_FRAMES && k == pg.want && pg.mode != PG_GRID) {
            pg.frames = pg.ready; /* the GIF's count when ffmpeg made them all */
            if (!ok || !pg.ready) {
                toast(tr("Could not preview startup animation"));
                grid();
            }
        } else if (pg.job == PG_THUMB) {
            char path[64], best[64] = "", url[72];
            long most = 0;
            for (int c = 0; c < SP_CANDIDATES; ++c) {
                scratch_path(path, sizeof path, c);
                long size = file_size(path);
                if (ok && size > most) most = size, tk_snprintf(best, sizeof best, "%s", path);
            }
            thumb_path(path, sizeof path, k, 0);
            ok = most > 0 && !rename(best, path);
            for (int c = 0; c < SP_CANDIDATES; ++c)
                scratch_path(path, sizeof path, c), unlink(path);
            thumb_path(url, sizeof url, k, 1);
            if (ok && pg.mode == PG_GRID && pg.tile[k]) { /* in place of the tile's name */
                widget_destroy(widget_lookup(P(pg.tile[k], W_PARENT), "_name", 0));
                image_base_set_image(pg.tile[k], url);
                widget_invalidate_force(pg.tile[k], 0);
            }
        }
    }
    return pg_next();
}
static void pg_run(void) {
    if (!pg.poll && !pg.pid) rearm(&pg.poll, pg_poll, SP_POLL_MS);
}

/* The page's widgets go: the loop stopped and its frames' bitmaps let go. */
static void clear(void) {
    stop_timer(&pg.anim);
    for (int k = 0; k < pg.frames; ++k) {
        char url[72];
        frame_path(url, sizeof url, k, 1);
        image_manager_unload_bitmap_by_name(image_manager(), url);
    }
    pg.image = 0, pg.frames = 0;
    memset(pg.tile, 0, sizeof pg.tile);
    widget_destroy_children(pg.page);
}

/* A tile's press, or a row's: acted on from the next loop pass, as its widget is still on
 * AWTK's event stack. */
static int open_preview(const void *unused);
static int tile_press(void *ctx, event_t *event) {
    if (pg.mode == PG_GRID) pg.want = (int)(long)ctx, rearm(&pg.later, open_preview, 0);
    return 0;
}

/* Default, then the GIFs, three across as the Lock Screen's pictures: each its fullest frame
 * (Default's its name), the one in use ticked with stock's check, as the Lock Screen's. */
static void grid(void) {
    char in_use[SP_NAME], mark = mark_slot(in_use);
    clear();
    pg.mode = PG_GRID;
    widget_t *title = page_title(pg.page, tr("Startup Screen"), -1);
    int top = I(title, W_H);
    widget_t *view = scroll_view_create(pg.page, 0, top, 375, client_h() - top);
    widget_set_prop_int(view, "yslidable", 1);
    widget_set_prop_int(view, "xslidable", 0);
    widget_set_prop_int(view, "virtual_h", (pg.n + 3) / 3 * TILE_H);
    for (int k = 0; k <= pg.n; ++k) {
        widget_t *tile = list_item_create(view, 7 + k % 3 * TILE_W, k / 3 * TILE_H, TILE_W, TILE_H);
        widget_use_style(tile, "s_listitem_black");
        widget_on(tile, EVT_CLICK, tile_press, (void *)(long)k);
        widget_t *img = image_create(tile, 3, 3, TILE_W - 6, TILE_H - 6);
        image_set_draw_type(img, IMAGE_DRAW_CENTER);
        widget_set_sensitive(img, 0);
        int on = k ? mark && !strcmp(sp.names[k - 1], in_use) : !mark;
        char url[72];
        if (k) thumb_path(url, sizeof url, k, 0);
        if (k && !access(url, 0)) {
            thumb_path(url, sizeof url, k, 1);
            image_base_set_image(img, url);
        } else { /* Default, or a GIF whose picture is still to come or failed: its name */
            widget_t *name = label_create(tile, 3, 3, TILE_W - 6, TILE_H - 6);
            widget_set_name(name, "_name");
            widget_set_text_utf8(name, k ? sp.names[k - 1] : tr("Default"));
            widget_set_sensitive(name, 0);
        }
        if (k) pg.tile[k] = img;
        widget_t *badge = image_create(tile, 12, 12, 28, 28);
        widget_set_name(badge, "img_choice");
        image_set_draw_type(badge, IMAGE_DRAW_SCALE_DOWN);
        image_base_set_image(badge, on ? "select" : "unselect");
        widget_set_sensitive(badge, 0);
    }
    page_push(view, 1);
    pg_run();
}

/* The preview's next frame, at the GIF's own delay; the one before let go. One ffmpeg hasn't
 * written whole yet is waited for, the frame shown held. */
static int animate(const void *unused) {
    pg.anim = 0;
    if (!pg.image || pg.frames < 2) return 0;
    if (pg.frame + 1 >= pg.ready && pg.ready < pg.frames) /* not written whole yet: held */
        return rearm(&pg.anim, animate, SP_POLL_MS / 5), 0;
    char url[72];
    frame_path(url, sizeof url, pg.frame, 1);
    image_manager_unload_bitmap_by_name(image_manager(), url);
    pg.frame = (pg.frame + 1) % pg.frames;
    frame_path(url, sizeof url, pg.frame, 1);
    image_base_set_image(pg.image, url);
    widget_invalidate_force(pg.image, 0);
    rearm(&pg.anim, animate, pg.cs[pg.frame] * 10u);
    return 0;
}

/* Put to use: Default at once, a GIF by the job; the picker closes either way, as the list did. */
static int use_it(const void *unused) {
    if (sp.step) return toast(tr("Preparing startup animation")), 0;
    /* Default: BOOT_GIF first, as a save names its slot last; the frames only once it's gone */
    if (!pg.want) {
        if (unlink(BOOT_GIF) && *__errno_location() != 2) /* ENOENT: none was set */
            return toast(tr("Could not save startup animation")), 0;
        slot_clear('a'), slot_clear('b');
    } else if (!startup_convert(sp.names[pg.want - 1]))
        return 0;
    navigator_back();
    return 0;
}
static int use_press(void *ctx, event_t *event) {
    if (pg.mode == PG_PREVIEW) rearm(&pg.later, use_it, 0);
    return 0;
}

/* The tile's preview: its name, the GIF looping (Default's words), and its row: Use, or In Use
 * for the one in use. */
static void preview(void) {
    char in_use[SP_NAME], mark = mark_slot(in_use);
    int on = pg.want ? mark && !strcmp(sp.names[pg.want - 1], in_use) : !mark;
    int frames = pg.frames;
    clear();
    pg.mode = PG_PREVIEW;
    widget_t *title = page_title(pg.page, pg.want ? sp.names[pg.want - 1] : tr("Default"), -1);
    int top = I(title, W_H), ph = client_h() - top - 78;
    if (ph > 192) ph = 192;
    if (ph < 1) ph = 1;
    if (pg.want) {
        int pw = 224 * ph / 192;
        char url[72];
        frame_path(url, sizeof url, 0, 1);
        pg.image = image_create(pg.page, (375 - pw) / 2, top, pw, ph);
        image_set_draw_type(pg.image, IMAGE_DRAW_SCALE_DOWN);
        image_base_set_image(pg.image, url);
        pg.frames = frames, pg.frame = 0;
        if (frames > 1) rearm(&pg.anim, animate, pg.cs[0] * 10u);
    } else {
        widget_t *words = label_create(pg.page, 0, top, 375, ph);
        widget_set_text_utf8(words, tr("The Shanling logo, no animation"));
    }
    int y = top + ph + 4;
    widget_t *view = scroll_view_create(pg.page, 0, y, 375, client_h() - y);
    widget_set_prop_int(view, "yslidable", 1);
    widget_set_prop_int(view, "virtual_h", 70);
    widget_t *label = list_row(view, 0, use_press, 0);
    widget_set_text_utf8(label, on ? tr("In Use") : tr("Use as Startup Screen"));
    if (on) widget_set_enable(P(label, W_PARENT), 0);
    page_push(view, 1);
}

/* A tile's preview: Default's at once; a GIF checked first, then its frames made. */
static int open_preview(const void *unused) {
    pg.later = 0;
    if (!pg.page || pg.mode != PG_GRID) return 0;
    if (!pg.want) return preview(), 0;
    char path[sizeof SP_DIR + SP_NAME];
    unsigned n = 0;
    tk_snprintf(path, sizeof path, SP_DIR "/%s", sp.names[pg.want - 1]);
    unsigned char *b = read_all(path, SP_GIF_MAX, &n);
    int frames = b ? gif_frames(b, n, pg.cs) : 0;
    free(b);
    if (!frames) return toast(tr("Startup GIF must be 375x320, up to 512 KB, 3 s and 30 fps")), 0;
    clear();
    pg.frames = frames, pg.mode = PG_LOADING;
    widget_t *view = page_list(pg.page, pg.page, 0, tr("Startup Screen"), 1, 48);
    page_row_detail(view, 0, tr("Preparing preview"), 0, 0);
    /* while ffmpeg runs: this tile's frames go on (the poll shows them), another's job ends first
     */
    if (pg.pid) return pg.queued = pg.job != PG_FRAMES || pg.at != pg.want, 0;
    pg.queued = 1;
    stop_timer(&pg.poll);
    pg_next();
    if (pg.pid && !pg.poll) rearm(&pg.poll, pg_poll, SP_POLL_MS);
    return 0;
}

/* The worker's child killed, its poll and the page's timers stopped. */
static void pg_stop(void) {
    stop_timer(&pg.poll), stop_timer(&pg.anim), stop_timer(&pg.later);
    if (pg.pid) reap(pg.pid);
    pg.pid = 0, pg.queued = 0;
}

static int closed(void *ctx, event_t *event) {
    if (ctx != pg.page) return 0;
    pg_stop();
    for (int k = 0; k < pg.frames; ++k) {
        char url[72];
        frame_path(url, sizeof url, k, 1);
        image_manager_unload_bitmap_by_name(image_manager(), url);
    }
    for (int k = 1; k <= pg.n; ++k) {
        char url[72];
        thumb_path(url, sizeof url, k, 1);
        image_manager_unload_bitmap_by_name(image_manager(), url);
    }
    pg.page = pg.image = 0, pg.frames = 0;
    return 0;
}

/* Return: a preview back to the grid, the grid back to Display. */
static int leave(const void *unused) {
    pg.later = 0;
    if (!pg.page) return 0;
    if (pg.mode == PG_GRID) return navigator_back(), 0;
    pg.queued = 0;
    grid();
    return 0;
}
static int keyup(void *ctx, event_t *event) { return return_key(event, &pg.later, leave); }

/* Display's Startup Screen row: the card's GIFs listed and the grid opened. */
int startup_open(void *ctx, event_t *event) {
    if (pg.page) return 0;
    char mark = mark_slot(0);
    int k = 0;
    /* an orphaned cp's GIF (demo ended mid-job) sits in the slot nobody names. ponytail: an
     * orphan still running refills it until the next page open */
    if (sp.step == SP_IDLE) {
        if (mark != 'a') slot_clear('a');
        if (mark != 'b') slot_clear('b');
    }
    void *d = opendir(SP_DIR);
    for (struct dirent *e; d && k < SP_ROWS && (e = readdir(d));) {
        if (!listed(e->d_name)) continue;
        tk_snprintf(sp.names[k++], SP_NAME, "%s", e->d_name);
    }
    if (d) closedir(d);
    qsort(sp.names, (unsigned)k, SP_NAME, by_name);
    mkdir(SP_TMP, 0755);
    if (!(pg.page = page_open("startup_page", closed, keyup))) return 0;
    pg.n = k, pg.want = 0, pg.next = 1, pg.pid = 0, pg.queued = 0, pg.frames = 0;
    grid();
    return 0;
}
