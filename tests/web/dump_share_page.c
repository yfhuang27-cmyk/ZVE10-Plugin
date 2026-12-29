/* Dump the embedded wireless-share page exactly as the plugin would serve it.
 * Build with the same -DZVP_LANG_* flag as the firmware build under test:
 *   gcc -Iinclude -DZVP_LANG_VI=1 tests/web/dump_share_page.c -o dump && ./dump > page.html
 * Pass -DZVP_DUMP_AUTH=1 to dump the PIN page (g_zvp_share_auth_html) instead.
 * Used by tests/web/ui.test.mjs so the browser tests run against the real artifact,
 * not against web/index.html. */
#include <stdio.h>
#include <stdlib.h>

#include "zvp_share_web.h"

int main(void)
{
#ifdef ZVP_DUMP_AUTH
    const char *page = g_zvp_share_auth_html;
    size_t len = sizeof(g_zvp_share_auth_html) - 1u;
#else
    const char *page = g_zvp_share_index_html;
    size_t len = sizeof(g_zvp_share_index_html) - 1u;
#endif
    if (fwrite(page, 1u, len, stdout) != len) {
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
