/* SPDX-License-Identifier: MIT
 * Host test for the Cog tab list and browser helpers (CU-BROWSER).
 * Built by linux/tests/test_cog_patches.py from the patch-added sources. */
#include "cog-browser.h"
#include "cog-tabs.h"

#include <assert.h>
#include <string.h>

int
main(void)
{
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
