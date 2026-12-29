/* SPDX-License-Identifier: MIT
 * Host test for the Cog tab list and browser helpers (CU-BROWSER).
 * Built by linux/tests/test_cog_patches.py from the patch-added sources. */
#include "cog-browser.h"
#include "cog-tabs.h"

#include <assert.h>
#include <string.h>

/* What a renderer does with a view's frames as the view goes (cog-drm-gles-renderer.c's
 * exportable_gone): its flip and its own pointer forget them. */
struct view {
    CogBrowserFlip *flip;
    int id;
    int gone;
};

static void
view_gone(void *data)
{
    struct view *view = data;
    view->gone++;
    cog_browser_flip_forget(view->flip, &view->id);
}

static void
test_frames(void)
{
    CogBrowserFlip flip = {0};
    struct view a = {&flip, 1, 0}, b = {&flip, 2, 0}, c = {&flip, 3, 0};
    int back_a = 0, back_b = 0, back_c = 0;
    assert(cog_browser_active_frames() == NULL); /* no view yet */
    cog_browser_frames_add(&a.id, &back_a, view_gone, &a);
    cog_browser_frames_add(&b.id, &back_b, view_gone, &b);
    cog_browser_frames_add(&c.id, &back_c, view_gone, &c);
    assert(cog_browser_active_frames() == NULL); /* none shown yet */
    cog_browser_set_active_backend(&back_b);
    assert(cog_browser_active_frames() == &b);

    /* A frame shown to its end: its view is told, once. */
    cog_browser_flip_start(&flip, &b.id);
    assert(flip.pending);
    assert(cog_browser_flip_done(&flip) == &b.id && !flip.pending);
    assert(cog_browser_flip_done(&flip) == NULL);

    /* A background view discarded: the shown one's flip and place stay. */
    cog_browser_flip_start(&flip, &b.id);
    cog_browser_frames_remove(&a.id);
    assert(a.gone == 1 && cog_browser_active_frames() == &b && cog_browser_active_backend() == &back_b);
    cog_browser_frames_remove(&a.id);
    assert(a.gone == 1); /* once */

    /* The shown one closed with its flip on the way: nobody is told, but the
     * screen is still busy until the flip is done. */
    cog_browser_frames_remove(&b.id);
    assert(b.gone == 1 && cog_browser_active_backend() == NULL && cog_browser_active_frames() == NULL);
    assert(flip.pending);
    assert(cog_browser_flip_done(&flip) == NULL && !flip.pending);

    /* The next one is shown. */
    cog_browser_set_active_backend(&back_c);
    assert(cog_browser_active_frames() == &c);
    cog_browser_frames_remove(&c.id);
    assert(cog_browser_active_backend() == NULL);
}

static void
test_scroll(void)
{
    CogTabs *tabs = cog_tabs_new(FALSE);
    cog_tabs_open(tabs, "https://a.example/", "A");
    cog_tabs_open(tabs, "https://b.example/", "B");
    CogTab *a = cog_tabs_at(tabs, 0), *b = cog_tabs_at(tabs, 1);
    guint64 id = a->id;
    assert(id != b->id && cog_tabs_by_id(tabs, id) == a);

    /* The answer of the page as its tab is left, and back to it after a discard. */
    cog_tab_scrolled(a, 1234.5);
    char *json = cog_tabs_serialize(tabs);
    assert(strstr(json, "\"scroll\":1234.5"));
    g_free(json);
    cog_tab_restore(a);
    cog_tab_load_started(a);
    cog_tab_scrolled(a, 0); /* left again before it was back: kept */
    assert(cog_tab_load_finished(a) == 1234.5);
    assert(cog_tab_load_finished(a) == 0); /* once: a later load is not moved */
    assert(a->scroll_y == 1234.5);

    /* Another page in the tab starts at its top. */
    cog_tab_load_started(a);
    assert(a->scroll_y == 0 && cog_tab_load_finished(a) == 0);

    /* One opened before the kept page was back does not go to its place. */
    cog_tab_scrolled(a, 800);
    cog_tab_restore(a);
    cog_tab_load_started(a);
    cog_tab_load_started(a);
    assert(cog_tab_load_finished(a) == 0);
    cog_tab_scrolled(a, 800);
    cog_tab_set_uri(a, "https://c.example/");
    assert(strcmp(a->uri, "https://c.example/") == 0 && a->scroll_y == 0);

    /* Nothing kept, nothing restored; what is no position is not taken. */
    cog_tab_restore(b);
    cog_tab_load_started(b);
    assert(cog_tab_load_finished(b) == 0);
    cog_tab_scrolled(b, -5);
    assert(b->scroll_y == 0);

    /* An answer that comes after the tab was closed. */
    cog_tabs_close(tabs, 0);
    assert(cog_tabs_by_id(tabs, id) == NULL);
    cog_tabs_free(tabs);
}

static void
count(void *data)
{
    ++*(int *) data;
}

/* The drawn pointer (patch 0006): the renderer hears of what changes the picture
 * and of nothing else. */
static void
test_pointer(void)
{
    const gint64 t = 1000 * G_USEC_PER_SEC, shown = COG_BROWSER_POINTER_SHOW_US;
    double x = -1, y = -1;
    int changes = 0;
    assert(!cog_browser_pointer_get(t, &x, &y)); /* none before the first movement */
    cog_browser_pointer_hide();                  /* nor a change, without a renderer or with */
    cog_browser_pointer_listen(count, &changes);
    cog_browser_pointer_hide();
    assert(changes == 0);

    cog_browser_pointer_show(320.5, 10, t);
    assert(changes == 1 && cog_browser_pointer_get(t, &x, &y) && x == 320.5 && y == 10);
    cog_browser_pointer_show(320.5, 10, t + 1); /* held against an edge */
    assert(changes == 1);
    assert(cog_browser_pointer_get(t + shown, &x, &y)); /* it shows from the last movement on */
    assert(!cog_browser_pointer_get(t + 1 + shown, &x, &y));
    cog_browser_pointer_show(320.5, 10, t + 2 * shown); /* back where it went */
    assert(changes == 2 && cog_browser_pointer_get(t + 2 * shown, &x, &y));

    cog_browser_pointer_hide(); /* a touch */
    assert(changes == 3 && !cog_browser_pointer_get(t + 2 * shown, &x, &y));
    cog_browser_pointer_hide();
    assert(changes == 3);
    cog_browser_pointer_listen(NULL, NULL); /* the renderer went */
    cog_browser_pointer_show(1, 1, t);
    assert(changes == 3);
}

/* A wheel's steps (patch 0007). */
static void
test_wheel(void)
{
    double rest = 0;
    assert(cog_browser_wheel_steps(&rest, 120) == 1 && rest == 0); /* thimsy-padd's and a plain mouse's */
    assert(cog_browser_wheel_steps(&rest, -120) == -1 && rest == 0);
    assert(cog_browser_wheel_steps(&rest, 360) == 3 && rest == 0); /* a fast turn: every step of it */
    int steps = 0;
    for (int i = 0; i < 8; i++) /* a fine wheel: eight parts to a step */
        steps += cog_browser_wheel_steps(&rest, 15);
    assert(steps == 1 && rest == 0);
    assert(cog_browser_wheel_steps(&rest, 90) == 0 && rest == 90);
    assert(cog_browser_wheel_steps(&rest, -60) == 0 && rest == -60); /* turned back: a new step */
    assert(cog_browser_wheel_steps(&rest, 0) == 0 && rest == -60);
    assert(cog_browser_wheel_steps(&rest, 1e6) == 10); /* no page is thrown about */
}

/* The pointer's turn between a page's frames (patch 0008). */
static void
test_pace(void)
{
    CogBrowserPace pace;
    cog_browser_pace_init(&pace, 25200, 800, 525); /* 640x480 at 60 Hz */
    assert(pace.period_us == 16666);
    const gint64 t = 1000 * G_USEC_PER_SEC, latest = pace.period_us - COG_BROWSER_PACE_MARGIN_US;
    assert(cog_browser_pace_wait(&pace, t) == 0); /* no frame yet */
    cog_browser_pace_flipped(&pace, t, FALSE);
    assert(cog_browser_pace_wait(&pace, t) == 0); /* a still page: at once */

    cog_browser_pace_flipped(&pace, t, TRUE);
    assert(cog_browser_pace_wait(&pace, t) == latest);
    assert(cog_browser_pace_wait(&pace, t + 1000) == latest - 1000);
    assert(cog_browser_pace_wait(&pace, t + latest) == 0); /* late enough */
    assert(cog_browser_pace_wait(&pace, t + pace.period_us) == latest); /* a slow page: the next refresh's turn */
    cog_browser_pace_flipped(&pace, t + pace.period_us, FALSE); /* the pointer's own flip changes nothing in that */
    assert(cog_browser_pace_wait(&pace, t + pace.period_us) == latest);
    assert(cog_browser_pace_wait(&pace, t + COG_BROWSER_PACE_ACTIVE_US + 1) == 0); /* the page came to rest */
    assert(cog_browser_pace_wait(&pace, t - 1) == 0);

    cog_browser_pace_init(&pace, 0, 0, 0); /* a mode that does not say */
    assert(pace.period_us == 16667);
    cog_browser_pace_init(&pace, 1000000, 2000, 2000); /* 250 Hz: no room to wait */
    cog_browser_pace_flipped(&pace, t, TRUE);
    assert(pace.period_us == 4000 && cog_browser_pace_wait(&pace, t) == 0);
}

/* What the device's memory gives (patch 0009). */
static void
test_memory(void)
{
    assert(cog_browser_web_memory_mb(-1) == 300 && cog_browser_web_memory_mb(1000000) == 300);
    assert(cog_browser_web_memory_mb(1300000) == 300);
    /* The ARC-D's 1976 MB. A half of the limit is where WebKit drops compiled JavaScript: 592 MB of a
     * page's own memory, where the 450 MB of before made it 225. */
    assert(cog_browser_web_memory_mb(1976L * 1024) == 1185);
    assert(cog_browser_web_memory_mb(16000000) == 3072);
    assert(cog_browser_discard_below_kb(1976L * 1024) == 350L * 1024);
    assert(cog_browser_discard_below_kb(-1) == 350L * 1024);
    assert(cog_browser_discard_below_kb(8000000) == 1000000);
    /* Before WebKit's own alarm, at nine tenths used, whatever the size. */
    for (long kb = 1300001; kb < 17000000; kb += 100000)
        assert(cog_browser_discard_below_kb(kb) > kb / 10);
}

/* What the user chose in the browser (patch 0010). */
static void
test_choices(void)
{
    CogBrowserChoices c;
    const char *none[] = {NULL, "", "not a file of keys", "[browser]\nblock_ads=perhaps\npages=tablet\n", "[other]\nblock_ads=false\n"};
    for (guint i = 0; i < G_N_ELEMENTS(none); i++) {
        cog_browser_choices_parse(&c, none[i]);
        assert(c.block_ads && c.pages == COG_BROWSER_PAGES_AUTO);
    }
    for (int i = 0; i < 6; i++) { /* kept as chosen */
        CogBrowserChoices kept = {.block_ads = i % 2, .pages = (CogBrowserPages) (i / 2)};
        g_autofree char *text = cog_browser_choices_text(&kept);
        cog_browser_choices_parse(&c, text);
        assert(c.block_ads == kept.block_ads && c.pages == kept.pages);
    }

    /* Not chosen: by the page's width. */
    cog_browser_choices_parse(&c, NULL);
    assert(cog_browser_mobile_pages(&c, 640) && cog_browser_mobile_pages(&c, 720) && cog_browser_mobile_pages(&c, 960));
    assert(!cog_browser_mobile_pages(&c, 1024) && !cog_browser_mobile_pages(&c, 1920));
    assert(!cog_browser_mobile_pages(&c, 0)); /* not known */

    /* The way back and forth on the panel: a computer's pages, and nothing chosen again. */
    cog_browser_switch_pages(&c, 640);
    assert(c.pages == COG_BROWSER_PAGES_DESKTOP && !cog_browser_mobile_pages(&c, 640));
    cog_browser_switch_pages(&c, 640);
    assert(c.pages == COG_BROWSER_PAGES_AUTO && cog_browser_mobile_pages(&c, 640));
    assert(!cog_browser_mobile_pages(&c, 1920)); /* so a monitor has a computer's */
    cog_browser_switch_pages(&c, 1920);
    assert(c.pages == COG_BROWSER_PAGES_MOBILE && cog_browser_mobile_pages(&c, 1920));
    c.pages = COG_BROWSER_PAGES_DESKTOP; /* chosen on the panel, switched on a monitor */
    cog_browser_switch_pages(&c, 1920);
    assert(c.pages == COG_BROWSER_PAGES_MOBILE);

    assert(cog_browser_page_width() == 0);
    cog_browser_set_page_width(640);
    assert(cog_browser_page_width() == 640);
}

int
main(void)
{
    test_frames();
    test_scroll();
    test_pointer();
    test_wheel();
    test_pace();
    test_memory();
    test_choices();

    /* Low-memory rule and meminfo parsing. */
    assert(COG_BROWSER_LOW_MEM_KB == 1300000L);
    assert(cog_browser_meminfo_kb("MemTotal:       1300000 kB\nMemAvailable:  500000 kB\n", "MemTotal") == 1300000);
    assert(cog_browser_meminfo_kb("MemAvailable:  500000 kB\n", "MemAvailable") == 500000);
    assert(cog_browser_meminfo_kb("nothing\n", "MemTotal") == -1);
    assert(cog_browser_low_memory_kb(1300000));
    assert(!cog_browser_low_memory_kb(1300001));
    assert(cog_browser_low_memory_kb(-1));

    /* Address rule: URL as typed, host-like gets https, else search. */
    char *url = cog_browser_address_url("example.com/path", "https://search.example/?q=%s");
    assert(url && strcmp(url, "https://example.com/path") == 0);
    g_free(url);
    url = cog_browser_address_url("https://example.com", NULL);
    assert(url && strcmp(url, "https://example.com") == 0);
    g_free(url);
    url = cog_browser_address_url("hello world", "https://search.example/?q=%s");
    assert(url && strcmp(url, "https://search.example/?q=hello%20world") == 0);
    g_free(url);
    assert(cog_browser_address_url("   ", NULL) == NULL);

    /* Open beside current, switch wraps, close keeps a neighbour. */
    CogTabs *tabs = cog_tabs_new(FALSE);
    assert(cog_tabs_open(tabs, "https://a.example/", "A") == 0);
    assert(cog_tabs_open(tabs, "https://b.example/", "B") == 1);
    assert(cog_tabs_open(tabs, "https://c.example/", "C") == 2);
    assert(cog_tabs_switch(tabs, 1) == 0);
    assert(cog_tabs_switch(tabs, -1) == 2);
    char *bar = cog_tabs_bar_text(tabs);
    assert(bar && strstr(bar, "3 of 3") && strstr(bar, "[C]"));
    g_free(bar);
    assert(cog_tabs_close(tabs, 2) == 1);
    assert(cog_tabs_count(tabs) == 2);

    /* Limits: 8 open, 3 loaded; discarded keeps address/title/scroll. */
    for (int i = 0; i < 6; i++) {
        char uri[64];
        g_snprintf(uri, sizeof uri, "https://t%d.example/", i);
        assert(cog_tabs_open(tabs, uri, "T") >= 0);
    }
    assert(cog_tabs_count(tabs) == COG_BROWSER_MAX_TABS);
    assert(cog_tabs_open(tabs, "https://x.example/", "X") == -1);
    cog_tabs_at(tabs, 0)->scroll_y = 123.0;
    GArray *discard = cog_tabs_discard_excess(tabs, COG_BROWSER_MAX_LOADED_TABS);
    guint loaded = 0;
    for (guint i = 0; i < cog_tabs_count(tabs); i++)
        loaded += cog_tabs_at(tabs, i)->loaded ? 1 : 0;
    assert(loaded == COG_BROWSER_MAX_LOADED_TABS);
    assert(cog_tabs_current(tabs)->loaded);
    g_array_free(discard, TRUE);
    discard = cog_tabs_discard_background(tabs);
    for (guint i = 0; i < cog_tabs_count(tabs); i++)
        assert(cog_tabs_at(tabs, i)->loaded == ((int) i == tabs->current));
    g_array_free(discard, TRUE);

    /* Restore round-trip. */
    char *json = cog_tabs_serialize(tabs);
    CogTabs *restored = cog_tabs_new(FALSE);
    assert(cog_tabs_parse(restored, json));
    assert(cog_tabs_count(restored) == cog_tabs_count(tabs));
    assert(restored->current == tabs->current);
    assert(strcmp(cog_tabs_at(restored, 0)->uri, "https://a.example/") == 0);
    assert(cog_tabs_at(restored, 0)->scroll_y == 123.0);
    assert(cog_tabs_current(restored)->loaded);
    g_free(json);
    cog_tabs_free(restored);
    cog_tabs_free(tabs);

    /* Low memory: one tab, no switching. */
    CogTabs *low = cog_tabs_new(TRUE);
    assert(cog_tabs_open(low, "https://a.example/", "A") == 0);
    assert(cog_tabs_open(low, "https://b.example/", "B") == -1);
    assert(cog_tabs_append(low, "https://b.example/", "B", FALSE) == -1);
    assert(cog_tabs_switch(low, 1) == 0);
    assert(cog_tabs_close(low, 0) == -1);
    cog_tabs_free(low);

    /* Malformed restore restores nothing. */
    CogTabs *empty = cog_tabs_new(FALSE);
    assert(!cog_tabs_parse(empty, "not json"));
    assert(cog_tabs_count(empty) == 0);
    cog_tabs_free(empty);
    return 0;
}
