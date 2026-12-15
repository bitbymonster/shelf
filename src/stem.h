/* Versions of a game: file names that differ only in digits at the end ("Game 1.2", "Game_v13", "Game") have the same
 * stem, so the same picture will do for each. Used by src/pick.c (a picture for a game that has none) and src/ovl.c (the
 * new version that replaced the old one on a rescan). Titles are what is shown, so CamelCase and snake_case are spaces. */
#include <string.h>

static uint8_t stem_len(const char *t)
{
    uint8_t n = strlen(t);
    while (n && ((t[n - 1] >= '0' && t[n - 1] <= '9') || t[n - 1] == ' ' || t[n - 1] == '.' || t[n - 1] == '_' || t[n - 1] == '-'))
        n--;
    return n;
}

/* Same stem (at least two characters of it), capitals or not. */
static uint8_t same_stem(const char *a, const char *b)
{
    uint8_t n, i;
    if ((a[0] ^ b[0]) & ~0x20) /* (most are told apart here) */
        return 0;
    n = stem_len(a);
    if (n < 2 || n != stem_len(b))
        return 0;
    for (i = 1; i < n; i++)
        if ((a[i] ^ b[i]) & ~0x20)
            return 0;
    return 1;
}
