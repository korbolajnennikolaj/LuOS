// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "rmi_internal.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "kernel/rootfs.h"
#include "kernel/scheduler/scheduler.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RMI_MAX_IMPORTS 8

const char *rmi_access_name(int access, char *buf, size_t cap) {
    switch (access) {
        case RMI_ACCESS_PRIVATE: snprintf(buf, cap, "private"); break;
        case RMI_ACCESS_PUBLIC_READ: snprintf(buf, cap, "public_read"); break;
        case RMI_ACCESS_PUBLIC_WRITE: snprintf(buf, cap, "public_write"); break;
        case RMI_ACCESS_PUBLIC_RW: snprintf(buf, cap, "public_rw"); break;
        default: {
            size_t o = 0;
            buf[0] = '\0';
            static const struct { int bit; const char *n; } bits[] = {
                { RMI_OWNER_READ, "owner_read" }, { RMI_OWNER_WRITE, "owner_write" },
                { RMI_PUBLIC_READ, "public_read" }, { RMI_PUBLIC_WRITE, "public_write" },
            };
            for (size_t i = 0; i < 4; i++) {
                if (!(access & bits[i].bit)) continue;
                if (o + 1 >= cap) break;
                int n = snprintf(buf + o, cap - o, "%s%s", o ? "," : "", bits[i].n);
                if (n < 0) break;
                if ((size_t)n >= cap - o) { o = cap - 1; break; }
                o += (size_t)n;
            }
            break;
        }
    }
    return buf;
}

int rmi_access_from_name(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "private") == 0) return RMI_ACCESS_PRIVATE;
    if (strcmp(name, "public_read") == 0 || strcmp(name, "public-ro") == 0 || strcmp(name, "ro") == 0 ||
        strcmp(name, "readonly") == 0)
        return RMI_ACCESS_PUBLIC_READ;
    if (strcmp(name, "public_write") == 0 || strcmp(name, "public-wo") == 0) return RMI_ACCESS_PUBLIC_WRITE;
    if (strcmp(name, "public_rw") == 0 || strcmp(name, "public") == 0 || strcmp(name, "rw") == 0 ||
        strcmp(name, "shared") == 0)
        return RMI_ACCESS_PUBLIC_RW;
    if (strcmp(name, "public-read") == 0) return RMI_ACCESS_PUBLIC_READ;
    if (strcmp(name, "public-write") == 0) return RMI_ACCESS_PUBLIC_WRITE;
    if (strcmp(name, "public-rw") == 0) return RMI_ACCESS_PUBLIC_RW;
    if (strstr(name, "_read") || strstr(name, "_write")) {
        int acc = 0;
        char tmp[128];
        snprintf(tmp, sizeof(tmp), "%s", name);
        for (char *tok = tmp, *next = tok; tok; tok = next) {
            next = strchr(tok, ',');
            if (next) *next++ = '\0';
            if (strcmp(tok, "owner_read") == 0) acc |= RMI_OWNER_READ;
            else if (strcmp(tok, "owner_write") == 0) acc |= RMI_OWNER_WRITE;
            else if (strcmp(tok, "public_read") == 0) acc |= RMI_PUBLIC_READ;
            else if (strcmp(tok, "public_write") == 0) acc |= RMI_PUBLIC_WRITE;
            else return -1;
        }
        return acc;
    }
    return -1;
}

struct lexer {
    const char *p;
    const char *line_start;
    int line;
    char tok[RMI_PATH_MAX * 2];
    bool quoted;
    int bad;
};

static void lex_advance_line(struct lexer *lx) {
    const char *nl = strchr(lx->p, '\n');
    lx->p = nl ? nl + 1 : lx->p + strlen(lx->p);
    lx->line++;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool lex_next(struct lexer *lx) {
    while (*lx->p == ' ' || *lx->p == '\t' || *lx->p == '\r') lx->p++;
    if (!*lx->p || *lx->p == '\n' || *lx->p == '#') return false;
    size_t o = 0;
    lx->quoted = false;
    if (*lx->p == '"') {
        lx->quoted = true;
        lx->p++;
        while (*lx->p && *lx->p != '"' && *lx->p != '\n') {
            char c = *lx->p++;
            if (c == '\\' && *lx->p && *lx->p != '\n') {
                char e = *lx->p++;
                if (e == 'n') c = '\n';
                else if (e == 't') c = '\t';
                else if (e == 'r') c = '\r';
                else if (e == 'x') {
                    int hi = hex_digit(lx->p[0]), lo = hex_digit(lx->p[1]);
                    if (hi < 0 || lo < 0 || (hi == 0 && lo == 0)) {
                        lx->bad = 1;
                        break;
                    }
                    c = (char)((hi << 4) | lo);
                    lx->p += 2;
                } else c = e;
            }
            if (o + 1 < sizeof(lx->tok)) lx->tok[o++] = c;
            else lx->bad = 2;
        }
        if (lx->bad == 1) {
            while (*lx->p && *lx->p != '"' && *lx->p != '\n') lx->p++;
        }
        if (*lx->p == '"') lx->p++;
        lx->tok[o] = '\0';
        return true;
    }
    if (*lx->p == '(' || *lx->p == ')' || *lx->p == ',') {
        lx->tok[o++] = *lx->p++;
    } else if (lx->p[0] == '-' && lx->p[1] == '>') {
        lx->tok[o++] = '-';
        lx->tok[o++] = '>';
        lx->p += 2;
    } else {
        while (*lx->p && *lx->p != ' ' && *lx->p != '\t' && *lx->p != '\r' && *lx->p != '\n' && *lx->p != '#' &&
               *lx->p != '(' && *lx->p != ')' && *lx->p != ',') {
            if (lx->p[0] == '-' && lx->p[1] == '>' && o > 0) break;
            if (o + 1 < sizeof(lx->tok)) lx->tok[o++] = *lx->p;
            lx->p++;
        }
    }
    lx->tok[o] = '\0';
    return o > 0;
}

static void lex_end_line(struct lexer *lx) {
    lex_advance_line(lx);
}

struct parse_ctx {
    struct rmi_space *sp;
    const char *base_dir;
    char err[160];
    int imports;
};

static int fail(struct parse_ctx *c, int line, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

static int fail(struct parse_ctx *c, int line, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char msg[128];
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    snprintf(c->err, sizeof(c->err), "line %d: %s", line, msg);
    return RMI_ERR_INVAL;
}

static int lang_from_name(const char *s) {
    if (strcmp(s, "c") == 0 || strcmp(s, "bin") == 0 || strcmp(s, "binary") == 0) return RMI_LANG_C;
    if (strcmp(s, "cpp") == 0 || strcmp(s, "c++") == 0) return RMI_LANG_CPP;
    if (strcmp(s, "rust") == 0) return RMI_LANG_RUST;
    if (strcmp(s, "lua") == 0) return RMI_LANG_LUA;
    if (strcmp(s, "python") == 0 || strcmp(s, "micropython") == 0) return RMI_LANG_PYTHON;
    if (strcmp(s, "none") == 0) return RMI_LANG_NONE;
    return -1;
}

static int lang_from_path(const char *path) {
    size_t n = strlen(path);
    if (n > 3 && strcmp(path + n - 3, ".py") == 0) return RMI_LANG_PYTHON;
    return RMI_LANG_LUA;
}

const char *rmi_lang_name(int lang) {
    switch (lang) {
        case RMI_LANG_C: return "c";
        case RMI_LANG_CPP: return "cpp";
        case RMI_LANG_RUST: return "rust";
        case RMI_LANG_LUA: return "lua";
        case RMI_LANG_PYTHON: return "micropython";
        default: return "none";
    }
}

static int parse_typed(const char *word, char *name, size_t ncap, int *type, uint32_t *arr) {
    *arr = 0;
    char *colon = strchr(word, ':');
    if (!colon) return RMI_ERR_INVAL;
    size_t n = (size_t)(colon - word);
    if (n == 0 || n >= ncap) return RMI_ERR_INVAL;
    memcpy(name, word, n);
    name[n] = '\0';
    char t[32];
    const char *ts = colon + 1;
    const char *bracket = strchr(ts, '[');
    size_t tn = bracket ? (size_t)(bracket - ts) : strlen(ts);
    if (tn == 0 || tn >= sizeof(t)) return RMI_ERR_INVAL;
    memcpy(t, ts, tn);
    t[tn] = '\0';
    *type = rmi_value_type_from_name(t);
    if (*type < 0) return RMI_ERR_INVAL;
    if (bracket) {
        const char *close = strchr(bracket, ']');
        if (!close || *type != RMI_BYTES) return RMI_ERR_INVAL;
        *arr = (uint32_t)strtoul(bracket + 1, NULL, 10);
        if (*arr == 0 || *arr > RMI_MAX_BYTES) return RMI_ERR_INVAL;
    }
    return RMI_OK;
}

static int parse_args(struct lexer *lx, struct parse_ctx *c, char *sig, size_t cap) {
    size_t o = 0;
    sig[0] = '\0';
    if (!lex_next(lx) || lx->quoted || strcmp(lx->tok, "(") != 0) return fail(c, lx->line, "expected '(' after the name");
    if (!lex_next(lx)) return fail(c, lx->line, "unterminated parameter list");
    if (strcmp(lx->tok, ")") == 0) return RMI_OK;
    for (int n = 0; n < RMI_MAX_ARGS; n++) {
        char name[RMI_NAME_MAX];
        int type;
        uint32_t arr;
        if (lx->quoted || parse_typed(lx->tok, name, sizeof(name), &type, &arr) != RMI_OK)
            return fail(c, lx->line, "parameter must look like name:type");
        int w = snprintf(sig + o, cap - o, "%s%s:%s", o ? ", " : "", name, rmi_type_name(type));
        if (w < 0 || (size_t)w >= cap - o) return fail(c, lx->line, "signature too long");
        o += (size_t)w;
        if (!lex_next(lx)) return fail(c, lx->line, "unterminated parameter list");
        if (strcmp(lx->tok, ")") == 0) return RMI_OK;
        if (strcmp(lx->tok, ",") != 0) return fail(c, lx->line, "expected ',' or ')' in the parameter list");
        if (!lex_next(lx)) return fail(c, lx->line, "unterminated parameter list");
    }
    return fail(c, lx->line, "too many parameters");
}

static int parse_line(struct lexer *lx, struct parse_ctx *c) {
    if (!lex_next(lx)) return RMI_OK;
    char first[RMI_PATH_MAX * 2];
    snprintf(first, sizeof(first), "%s", lx->tok);
    int line = lx->line;

    if (first[0] == '@') {
        const char *key = first + 1;
        bool want_string = strcmp(key, "binary") == 0 || strcmp(key, "script") == 0 || strcmp(key, "import") == 0 ||
                           strcmp(key, "desc") == 0;
        bool want_word = strcmp(key, "space") == 0 || strcmp(key, "lang") == 0 || strcmp(key, "access") == 0;
        if (!want_string && !want_word) return fail(c, line, "unknown directive @%s", key);
        if (!lex_next(lx)) return fail(c, line, "@%s needs a value", key);
        if (want_string && !lx->quoted) return fail(c, line, "@%s needs a quoted string", key);
        if (!c->sp) return RMI_OK;
        struct rmi_space *sp = c->sp;
        if (strcmp(key, "space") == 0) {
            if (!rmi_name_ok(lx->tok)) return fail(c, line, "bad space name");
            snprintf(sp->name, sizeof(sp->name), "%s", lx->tok);
        } else if (strcmp(key, "lang") == 0) {
            int lang = lang_from_name(lx->tok);
            if (lang < 0) return fail(c, line, "unknown language '%s'", lx->tok);
            sp->lang = lang;
        } else if (strcmp(key, "access") == 0) {
            int acc = rmi_access_from_name(lx->tok);
            if (acc < 0) return fail(c, line, "unknown access role '%s'", lx->tok);
            sp->default_access = acc;
        } else if (strcmp(key, "binary") == 0 || strcmp(key, "script") == 0) {
            char rel[RMI_PATH_MAX];
            int r = rmi_resolve_path(c->base_dir, lx->tok, rel, sizeof(rel));
            if (r != RMI_OK) return fail(c, line, "implementation path too long");
            snprintf(sp->impl, sizeof(sp->impl), "%s", rel);
            if (key[0] == 's' && sp->lang == RMI_LANG_NONE) sp->lang = lang_from_path(lx->tok);
            if (key[0] == 'b' && sp->lang == RMI_LANG_NONE) sp->lang = RMI_LANG_C;
        } else if (strcmp(key, "desc") == 0) {
            snprintf(sp->desc, sizeof(sp->desc), "%s", lx->tok);
        } else if (strcmp(key, "import") == 0) {
            if (c->imports >= RMI_MAX_IMPORTS) return fail(c, line, "too many @import directives");
            char rel[RMI_PATH_MAX];
            int r = rmi_resolve_path(c->base_dir, lx->tok, rel, sizeof(rel));
            if (r != RMI_OK) return fail(c, line, "import path too long");
            snprintf(sp->imports[c->imports], sizeof(sp->imports[0]), "%s", rel);
            c->imports++;
        }
        return RMI_OK;
    }

    bool is_var = strcmp(first, "var") == 0, is_func = strcmp(first, "func") == 0 || strcmp(first, "fun") == 0,
         is_event = strcmp(first, "event") == 0;
    if (!is_var && !is_func && !is_event) return fail(c, line, "expected var/func/event or a @directive, got '%s'", first);

    if (!lex_next(lx) || lx->quoted) return fail(c, line, "%s needs a name", first);
    char name[RMI_NAME_MAX];
    int type = RMI_NIL;
    uint32_t arr = 0;
    if (is_var) {
        if (parse_typed(lx->tok, name, sizeof(name), &type, &arr) != RMI_OK)
            return fail(c, line, "variable must look like name:type");
        if (!rmi_name_ok(name)) return fail(c, line, "bad symbol name");
    } else {
        if (!rmi_name_ok(lx->tok)) return fail(c, line, "bad symbol name");
        snprintf(name, sizeof(name), "%s", lx->tok);
    }
    char sig[RMI_SIG_MAX];
    int flags = 0, access = 0;
    rmi_value_t init;
    memset(&init, 0, sizeof(init));
    bool has_init = false;

    if (is_func || is_event) {
        int r = parse_args(lx, c, sig, sizeof(sig));
        if (r != RMI_OK) return r;
        if (is_func) {
            size_t o = strlen(sig);
            struct lexer peek = *lx;
            if (lex_next(lx) && strcmp(lx->tok, "->") == 0) {
                if (!lex_next(lx) || lx->quoted) return fail(c, line, "expected a return type after '->'");
                int rt = rmi_value_type_from_name(lx->tok);
                if (rt < 0) return fail(c, line, "unknown return type '%s'", lx->tok);
                int w = snprintf(sig + o, sizeof(sig) - o, " -> %s", rmi_type_name(rt));
                if (w < 0 || (size_t)w >= sizeof(sig) - o) return fail(c, line, "signature too long");
                type = rt;
            } else {
                *lx = peek;
            }
        }
    }
    if (is_var && arr) {
        flags |= RMI_SYM_SHARED;
        snprintf(sig, sizeof(sig), "bytes[%u]", arr);
    }

    for (;;) {
        if (!lex_next(lx)) break;
        if (strcmp(lx->tok, "=") == 0) {
            if (!is_var || has_init) return fail(c, line, "unexpected '='");
            if (!lex_next(lx)) return fail(c, line, "expected a value after '='");
            has_init = true;
            int r;
            if (lx->quoted && (type == RMI_STR || type == RMI_BYTES))
                r = rmi_value_parse_text(lx->tok, strlen(lx->tok), (rmi_type_t)type, &init);
            else if (lx->quoted)
                r = RMI_ERR_INVAL;
            else r = rmi_value_parse(lx->tok, (rmi_type_t)type, &init);
            if (r != RMI_OK) return fail(c, line, "value does not fit type %s", rmi_type_name(type));
        } else if (strncmp(lx->tok, "access=", 7) == 0) {
            access = rmi_access_from_name(lx->tok + 7);
            if (access < 0) return fail(c, line, "unknown access role '%s'", lx->tok + 7);
        } else if (strcmp(lx->tok, "shared") == 0) {
            if (!is_var || type != RMI_BYTES) return fail(c, line, "'shared' needs a bytes variable");
            if (!arr) return fail(c, line, "'shared' needs a size: bytes[n]");
            flags |= RMI_SYM_SHARED;
        } else if (strcmp(lx->tok, "async") == 0) {
            if (!is_func) return fail(c, line, "'async' applies to functions");
            flags |= RMI_SYM_ASYNC;
        } else if (strcmp(lx->tok, "dynamic") == 0) {
            if (!is_var) return fail(c, line, "'dynamic' applies to variables");
            flags |= RMI_SYM_DYNAMIC;
        } else {
            return fail(c, line, "unexpected '%s'", lx->tok);
        }
    }
    int r = RMI_OK;
    if (is_var && (flags & RMI_SYM_SHARED) && has_init) {
        r = fail(c, line, "a shared buffer takes no initial value");
        goto out;
    }
    if (!c->sp) goto out;

    struct rmi_space *sp = c->sp;
    int kind = is_var ? RMI_SYM_VAR : is_func ? RMI_SYM_FUNC : RMI_SYM_EVENT;
    if (!access) access = sp->default_access;
    if (rmi_sym_find_kind(sp, name, kind)) {
        r = fail(c, line, "symbol '%s' declared twice", name);
        goto out;
    }
    struct rmi_symbol *sym = rmi_sym_add(sp, name, kind, type, access, sp->owner);
    if (!sym) {
        r = fail(c, line, "symbol table full");
        goto out;
    }
    sym->flags |= (uint8_t)flags;
    if (kind == RMI_SYM_EVENT) snprintf(sym->sig, sizeof(sym->sig), "%s", sig);
    if (kind == RMI_SYM_FUNC) snprintf(sym->sig, sizeof(sym->sig), "%s", sig);
    if (kind == RMI_SYM_VAR) {
        if (flags & RMI_SYM_SHARED) {
            if (rmi_shm_create(sym, arr) != RMI_OK) {
                rmi_sym_remove(sp, sym);
                r = fail(c, line, "cannot allocate the shared buffer");
                goto out;
            }
        } else {
            rmi_value_t conv;
            if (rmi_coerce(has_init ? &init : NULL, type, &conv) == RMI_OK) sym->val = conv;
        }
    }
    if (kind == RMI_SYM_FUNC && sp->lang != RMI_LANG_NONE && sp->impl[0]) {
        sym->host = (sp->lang == RMI_LANG_LUA || sp->lang == RMI_LANG_PYTHON) ? RMI_HOST_SCRIPT : RMI_HOST_BINARY;
    }
out:
    rmi_value_free(&init);
    return r;
}

static int parse_text(struct rmi_space *sp, const char *text, const char *base_dir, int depth, char *err, size_t err_cap) {
    struct parse_ctx c;
    memset(&c, 0, sizeof(c));
    c.sp = sp;
    c.base_dir = base_dir;
    struct lexer lx;
    memset(&lx, 0, sizeof(lx));
    lx.p = text;
    lx.line = 1;
    while (lx.p && *lx.p) {
        lx.bad = 0;
        int r = parse_line(&lx, &c);
        if (lx.bad) r = fail(&c, lx.line, lx.bad == 1 ? "bad \\x escape in a string" : "string is too long");
        if (r != RMI_OK) {
            if (err) snprintf(err, err_cap, "%s", c.err);
            return r;
        }
        lex_end_line(&lx);
    }
    if (sp) sp->nimports = c.imports;
    if (sp && c.imports) {
        for (int i = 0; i < c.imports; i++) {
            rmi_space_t dep = depth >= RMI_IMPORT_DEPTH_MAX ? (rmi_set_error(RMI_ERR_LOOP), (rmi_space_t)0)
                                                   : rmi_import_depth(RMI_FILE, sp->imports[i], depth + 1);
            if (!dep) {
                int e = rmi_errno();
                if (err) snprintf(err, err_cap, "cannot import '%s' (%s)", sp->imports[i], rmi_strerror(e));
                return e < 0 ? e : RMI_ERR_IO;
            }
        }
    }
    return RMI_OK;
}

int rmi_format_build(struct rmi_space *sp, const char *text) {
    char err[160];
    int r = parse_text(sp, text, sp->dir[0] ? sp->dir : NULL, 0, err, sizeof(err));
    if (r != RMI_OK) LOG_WARNING("rmi: %s: %s", sp->name, err);
    return r;
}

int rmi_check_text(const char *text, char *err, size_t cap) {
    if (!err || cap == 0) return RMI_ERR_INVAL;
    err[0] = '\0';
    if (!text) {
        snprintf(err, cap, "%s", "no text");
        return RMI_ERR_INVAL;
    }
    return parse_text(NULL, text, NULL, 0, err, cap);
}

rmi_space_t rmi_parse(const char *name, const char *text, const char *base_dir) {
    return rmi_parse_depth(name, text, base_dir, 0);
}

static rmi_space_t parse_space(const char *name, const char *path, const char *text, const char *base_dir, int depth) {
    if (!text || (name && !rmi_name_ok(name))) {
        rmi_set_error(RMI_ERR_INVAL);
        return 0;
    }
    char err[160];
    int r = parse_text(NULL, text, base_dir, depth, err, sizeof(err));
    if (r != RMI_OK) {
        LOG_WARNING("rmi: invalid description: %s", err);
        rmi_set_error(r);
        return 0;
    }
    struct rmi_space *sp = rmi_space_new(RMI_FILE, name ? name : "space", rmi_principal_current());
    if (!sp) {
        rmi_set_error(RMI_ERR_NOMEM);
        return 0;
    }
    if (base_dir) snprintf(sp->dir, sizeof(sp->dir), "%s", base_dir);
    else rootfs_normalize_path(".", sp->dir, sizeof(sp->dir));
    if (path) snprintf(sp->path, sizeof(sp->path), "%s", path);
    sp->importing = 1;
    sp->importer = (void *)current_task();
    r = rmi_space_add(sp);
    if (r == RMI_OK) r = parse_text(sp, text, sp->dir, depth, err, sizeof(err));
    if (r == RMI_OK && name && strcmp(sp->name, name) != 0) {
        if (sp->name[0]) LOG_WARNING("rmi: space '%s' overrides @space '%s'", name, sp->name);
        snprintf(sp->name, sizeof(sp->name), "%s", name);
    }
    if (r == RMI_OK && (!sp->lang || sp->lang == RMI_LANG_NONE) && sp->impl[0]) sp->lang = RMI_LANG_C;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    sp->importing = 0;
    sp->importer = NULL;
    spin_unlock_irqrestore(&rmi_lock, f);
    if (r != RMI_OK) {
        rmi_space_release(sp);
        rmi_set_error(r);
        return 0;
    }
    return rmi_space_handle(sp);
}

rmi_space_t rmi_parse_depth(const char *name, const char *text, const char *base_dir, int depth) {
    return parse_space(name, NULL, text, base_dir, depth);
}

rmi_space_t rmi_parse_file(const char *path, const char *text, const char *base_dir, int depth) {
    uint32_t waited = 0;
    for (;;) {
        uint64_t f = spin_lock_irqsave(&rmi_lock);
        struct rmi_space *have = rmi_space_find(RMI_FILE, NULL, path);
        int importing = have && have->importing;
        int mine = importing && have->importer == (void *)current_task();
        rmi_space_t h = have && !importing ? rmi_space_handle(have) : 0;
        spin_unlock_irqrestore(&rmi_lock, f);
        if (h) return h;
        if (mine) {
            rmi_set_error(RMI_ERR_LOOP);
            return 0;
        }
        if (!importing) break;
        if (waited >= RMI_CALL_TIMEOUT_MS) {
            rmi_set_error(RMI_ERR_BUSY);
            return 0;
        }
        scheduler_sleep_ms(10);
        waited += 10;
    }
    return parse_space(NULL, path, text, base_dir, depth);
}

static void quote_into(char *buf, size_t cap, const char *s) {
    size_t o = 0;
    if (o + 1 < cap) buf[o++] = '"';
    for (; s && *s && o + 4 < cap; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') {
            buf[o++] = '\\';
            buf[o++] = (char)ch;
        } else if (ch == '\n') {
            buf[o++] = '\\';
            buf[o++] = 'n';
        } else if (ch < 32 || ch >= 127) {
            o += (size_t)snprintf(buf + o, cap - o, "\\x%02x", ch);
        } else {
            buf[o++] = (char)ch;
        }
    }
    if (o + 1 < cap) buf[o++] = '"';
    buf[o] = '\0';
}

static void value_literal(const rmi_value_t *v, char *buf, size_t cap) {
    switch (v->type) {
        case RMI_NIL: snprintf(buf, cap, "nil"); break;
        case RMI_BOOL: snprintf(buf, cap, v->u.i ? "true" : "false"); break;
        case RMI_INT: snprintf(buf, cap, "%lld", (long long)v->u.i); break;
        case RMI_FLOAT: snprintf(buf, cap, "%g", v->u.f); break;
        case RMI_STR: quote_into(buf, cap, v->u.s); break;
        default: snprintf(buf, cap, "nil"); break;
    }
}

static size_t put(char *buf, size_t cap, size_t o, const char *fmt, ...) __attribute__((format(printf, 4, 5)));

static size_t put(char *buf, size_t cap, size_t o, const char *fmt, ...) {
    if (o >= cap) return o;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + o, cap - o, fmt, ap);
    va_end(ap);
    return n < 0 ? o : o + (size_t)n;
}

int rmi_describe(rmi_space_t h, char *buf, size_t cap) {
    if (!buf || cap == 0) return RMI_ERR_INVAL;
    buf[0] = '\0';
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    size_t o = 0;
    char acc[64];
    rmi_access_name(sp->default_access, acc, sizeof(acc));
    uint64_t f = rmi_space_lock(sp);
    o = put(buf, cap, o, "# %s space '%s'%s%s\n", sp->kind == RMI_NAMED ? "named" : sp->kind == RMI_GLOBAL ? "global" : "file",
            sp->name, sp->impl[0] ? " implemented by " : "", sp->impl);
    o = put(buf, cap, o, "@space %s\n", sp->name);
    o = put(buf, cap, o, "@lang %s\n", rmi_lang_name(sp->lang));
    if (sp->impl[0]) {
        if (sp->lang == RMI_LANG_LUA || sp->lang == RMI_LANG_PYTHON)
            o = put(buf, cap, o, "@script \"%s\"\n", sp->impl);
        else o = put(buf, cap, o, "@binary \"%s\"\n", sp->impl);
    }
    for (int i = 0; i < RMI_MAX_IMPORTS && i < sp->nimports; i++)
        o = put(buf, cap, o, "@import \"%s\"\n", sp->imports[i]);
    o = put(buf, cap, o, "@access %s\n", acc);
    if (sp->desc[0]) {
        char q[RMI_DESC_MAX * 4 + 2];
        quote_into(q, sizeof(q), sp->desc);
        o = put(buf, cap, o, "@desc %s\n", q);
    }
    for (int i = 0; i < sp->nsyms; i++) {
        const struct rmi_symbol *sym = &sp->syms[i];
        rmi_access_name(sym->access, acc, sizeof(acc));
        if (sym->kind == RMI_SYM_VAR) {
            if (sym->flags & RMI_SYM_SHARED) {
                o = put(buf, cap, o, "var %s:bytes[%u] shared access=%s\n", sym->name, sym->shm_size, acc);
            } else if (sym->flags & RMI_SYM_DYNAMIC) {
                o = put(buf, cap, o, "var %s:%s dynamic access=%s\n", sym->name, rmi_type_name(sym->type), acc);
            } else if (sym->type == RMI_BYTES) {
                o = put(buf, cap, o, "var %s:bytes = hex:", sym->name);
                uint32_t n = sym->val.u.b.len, k = 0;
                for (; k < n && o + 2 < cap; k++)
                    o = put(buf, cap, o, "%02x", sym->val.u.b.data[k]);
                o = put(buf, cap, o, " access=%s", acc);
                if (k < n) o = put(buf, cap, o, " # %u of %u bytes", k, n);
                o = put(buf, cap, o, "\n");
            } else {
                char lit[256];
                value_literal(&sym->val, lit, sizeof(lit));
                o = put(buf, cap, o, "var %s:%s = %s access=%s\n", sym->name, rmi_type_name(sym->type), lit, acc);
            }
        } else if (sym->kind == RMI_SYM_FUNC) {
            char args[RMI_SIG_MAX], ret[32];
            ret[0] = '\0';
            const char *arrow = strstr(sym->sig, " -> ");
            if (arrow) {
                size_t n = (size_t)(arrow - sym->sig);
                if (n >= sizeof(args)) n = sizeof(args) - 1;
                memcpy(args, sym->sig, n);
                args[n] = '\0';
                snprintf(ret, sizeof(ret), "%s", arrow + 4);
            } else {
                snprintf(args, sizeof(args), "%s", sym->sig);
            }
            o = put(buf, cap, o, "func %s(%s)%s%s access=%s%s\n", sym->name, args, ret[0] ? " -> " : "", ret, acc,
                    (sym->flags & RMI_SYM_ASYNC) ? " async" : "");
        } else {
            o = put(buf, cap, o, "event %s(%s) access=%s\n", sym->name, *sym->sig ? sym->sig : "", acc);
        }
    }
    rmi_space_unlock(sp, f);
    rmi_space_unref(sp);
    if (o >= cap) {
        buf[cap - 1] = '\0';
        return rmi_set_error(RMI_ERR_TOOBIG);
    }
    return (int)o;
}
