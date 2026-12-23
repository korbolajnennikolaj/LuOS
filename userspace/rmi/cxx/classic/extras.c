/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <stdlib.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>

int iswspace(wint_t c) { return c == ' ' || (c >= 9 && c <= 13); }
int iswcntrl(wint_t c) { return c < 32 || c == 127; }
int iswalnum(wint_t c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
int iswpunct(wint_t c) { return c >= 33 && c <= 126 && !iswalnum(c); }
int wmemcmp(const wchar_t *a, const wchar_t *b, size_t count) {
    for (size_t i = 0; i < count; ++i)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}
size_t mbstowcs(wchar_t *restrict out, const char *restrict s, size_t count) {
    mbstate_t state = {0};
    const char *cursor=s;
    return mbsrtowcs(out, &cursor, count, &state);
}
struct lconv *localeconv(void) {
    static struct lconv c = {
        .decimal_point=".", .thousands_sep="", .grouping="", .int_curr_symbol="",
        .currency_symbol="", .mon_decimal_point="", .mon_thousands_sep="", .mon_grouping="",
        .positive_sign="", .negative_sign="", .int_frac_digits=CHAR_MAX, .frac_digits=CHAR_MAX,
        .p_cs_precedes=CHAR_MAX, .p_sep_by_space=CHAR_MAX, .n_cs_precedes=CHAR_MAX,
        .n_sep_by_space=CHAR_MAX, .p_sign_posn=CHAR_MAX, .n_sign_posn=CHAR_MAX,
        .int_p_cs_precedes=CHAR_MAX, .int_p_sep_by_space=CHAR_MAX,
        .int_n_cs_precedes=CHAR_MAX, .int_n_sep_by_space=CHAR_MAX,
        .int_p_sign_posn=CHAR_MAX, .int_n_sign_posn=CHAR_MAX
    };
    return &c;
}
static unsigned digit(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'z') return c - L'a' + 10;
    if (c >= L'A' && c <= L'Z') return c - L'A' + 10;
    return 36;
}
unsigned long __isoc23_wcstoul(const wchar_t *restrict s, wchar_t **restrict end, int base) {
    if (end) *end=(wchar_t*)s;
    if (base && (base < 2 || base > 36)) { errno=EINVAL; return 0; }
    while (iswspace(*s)) ++s;
    int negative=*s==L'-'; if (negative || *s==L'+') ++s;
    if (*s==L'0') {
        int p = s[1]==L'x'||s[1]==L'X' ? 16 : s[1]==L'b'||s[1]==L'B' ? 2 : 0;
        if (p && (!base || p==base) && digit(s[2]) < (unsigned)p) { s+=2; base=p; }
        else if (!base) base=8;
    } else if (!base) base=10;
    unsigned long v=0;
    int overflow=0, any=0;
    for (unsigned d; (d=digit(*s)) < (unsigned)base; ++s) {
        any=1;
        if (v > (ULONG_MAX-d)/(unsigned)base) overflow=1;
        else v=v*(unsigned)base+d;
    }
    if (any && end) *end=(wchar_t*)s;
    if (overflow) { errno=ERANGE; return ULONG_MAX; }
    return negative ? 0ul-v : v;
}
/* LuOS exposes RTC UTC and has no zone database. These are also the
 * documented defaults of the native localtime implementation. */
char *tzname[2] = {"UTC","UTC"};
long timezone = 0;
int daylight = 0;
void tzset(void) {}
