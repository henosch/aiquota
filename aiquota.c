/* aiquota - zeigt Verbrauch, Rest und Reset-Zeit der KI-Abos an.
 *
 * Es werden keine API-Keys benutzt: Claude, ChatGPT (Codex) und Gemini
 * (Antigravity) und Kimi werden ueber ihre eigene, angemeldete CLI abgefragt, Hermes
 * ueber den Login, den Hermes in ~/.hermes/auth.json ablegt.
 *
 * Nur libc noetig; fuer Hermes und Kimi zusaetzlich das Programm "curl".
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#define MAX_OUTPUT (4u * 1024 * 1024)
#define MAX_ARGS 32
#define LABEL_W 34      /* Breite der Namensspalte */

static void die(const char *msg)
{
    fprintf(stderr, "aiquota: %s\n", msg);
    exit(2);
}

static void *xrealloc(void *p, size_t n)
{
    p = realloc(p, n);
    if (!p) die("kein Speicher");
    return p;
}

static char *xstrndup(const char *s, size_t n)
{
    char *p = strndup(s, n);
    if (!p) die("kein Speicher");
    return p;
}

/* ---------- Puffer ---------- */

typedef struct { char *s; size_t len, cap; } Buf;

static void buf_add(Buf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        b->cap = (b->len + n + 1) * 2;
        b->s = xrealloc(b->s, b->cap);
    }
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
}

/* ---------- JSON ---------- */

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;

typedef struct Json {
    JType type;
    double num;          /* J_NUM, J_BOOL */
    char *str;           /* J_STR */
    char *key;           /* Name, falls Element eines Objekts */
    struct Json *child, *next;
} Json;

static void js_ws(const char **p)
{
    while (**p == ' ' || **p == '\t' || **p == '\n' || **p == '\r') ++*p;
}

static int js_hex4(const char *p, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        if (!isxdigit((unsigned char)p[i])) return 0;
        int c = tolower((unsigned char)p[i]);
        v = v * 16 + (unsigned)(isdigit(c) ? c - '0' : c - 'a' + 10);
    }
    *out = v;
    return 1;
}

static char *js_string(const char **pp)
{
    const char *p = *pp;
    Buf b = {0};
    if (*p++ != '"') return NULL;
    buf_add(&b, "", 0);
    while (*p != '"') {
        if ((unsigned char)*p < 0x20) goto bad;      /* auch Textende */
        if (*p != '\\') { buf_add(&b, p++, 1); continue; }
        p++;
        const char *esc = "\"\\/bfnrt", *val = "\"\\/\b\f\n\r\t", *e;
        if (*p && (e = strchr(esc, *p))) { buf_add(&b, val + (e - esc), 1); p++; continue; }
        unsigned c, lo;
        if (*p != 'u' || !js_hex4(p + 1, &c)) goto bad;
        p += 5;
        if (c >= 0xD800 && c < 0xDC00 && p[0] == '\\' && p[1] == 'u' &&
            js_hex4(p + 2, &lo) && lo >= 0xDC00 && lo < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
            p += 6;
        }
        if (c == 0 || (c >= 0xD800 && c < 0xE000)) c = '?';
        char u[4];
        size_t n;
        if (c < 0x80) { u[0] = (char)c; n = 1; }
        else if (c < 0x800) { u[0] = (char)(0xC0 | c >> 6); u[1] = (char)(0x80 | (c & 63)); n = 2; }
        else if (c < 0x10000) {
            u[0] = (char)(0xE0 | c >> 12); u[1] = (char)(0x80 | (c >> 6 & 63));
            u[2] = (char)(0x80 | (c & 63)); n = 3;
        } else {
            u[0] = (char)(0xF0 | c >> 18); u[1] = (char)(0x80 | (c >> 12 & 63));
            u[2] = (char)(0x80 | (c >> 6 & 63)); u[3] = (char)(0x80 | (c & 63)); n = 4;
        }
        buf_add(&b, u, n);
    }
    *pp = p + 1;
    return b.s;
bad:
    free(b.s);
    return NULL;
}

/* Speicher wird nicht freigegeben: jeder Dienst laeuft in einem kurzlebigen Prozess. */
static Json *js_value(const char **p, int depth)
{
    if (depth > 64) return NULL;
    Json *j = calloc(1, sizeof *j);
    if (!j) die("kein Speicher");
    js_ws(p);
    if (**p == '{' || **p == '[') {
        int obj = **p == '{';
        char end = obj ? '}' : ']';
        Json **tail = &j->child;
        j->type = obj ? J_OBJ : J_ARR;
        ++*p;
        js_ws(p);
        if (**p == end) { ++*p; return j; }
        for (;;) {
            char *key = NULL;
            js_ws(p);
            if (obj) {
                if (!(key = js_string(p))) return NULL;
                js_ws(p);
                if (**p != ':') return NULL;
                ++*p;
            }
            Json *c = js_value(p, depth + 1);
            if (!c) return NULL;
            c->key = key;
            *tail = c;
            tail = &c->next;
            js_ws(p);
            if (**p == ',') { ++*p; continue; }
            if (**p == end) { ++*p; return j; }
            return NULL;
        }
    }
    if (**p == '"') { j->type = J_STR; return (j->str = js_string(p)) ? j : NULL; }
    if (!strncmp(*p, "null", 4)) { *p += 4; return j; }
    if (!strncmp(*p, "true", 4)) { *p += 4; j->type = J_BOOL; j->num = 1; return j; }
    if (!strncmp(*p, "false", 5)) { *p += 5; j->type = J_BOOL; return j; }
    if (**p == '-' || isdigit((unsigned char)**p)) {
        char *end;
        j->type = J_NUM;
        j->num = strtod(*p, &end);
        *p = end;
        return isfinite(j->num) ? j : NULL;
    }
    return NULL;
}

static Json *js_parse(const char *s) { return s ? js_value(&s, 0) : NULL; }

static Json *js_get(Json *j, const char *key)
{
    if (!j || j->type != J_OBJ) return NULL;
    for (Json *c = j->child; c; c = c->next)
        if (!strcmp(c->key, key)) return c;
    return NULL;
}

/* Pfad wie "a.b.c" */
static Json *js_path(Json *j, const char *path)
{
    char tmp[128], *save = NULL;
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *k = strtok_r(tmp, ".", &save); k && j; k = strtok_r(NULL, ".", &save)) j = js_get(j, k);
    return j;
}

static const char *js_str(Json *j) { return j && j->type == J_STR ? j->str : NULL; }

/* Zahl oder Zahl als Text; NAN falls nicht vorhanden */
static double js_num(Json *j)
{
    if (j && j->type == J_NUM) return j->num;
    if (j && j->type == J_STR) {
        char *end;
        double v = strtod(j->str, &end);
        if (end != j->str && !*end && isfinite(v)) return v;
    }
    return NAN;
}

/* ---------- Config ---------- */

typedef struct {
    int enabled;
    char *command, *home, *auth_file, *provider, *url, *plan;
} Section;

enum { CLAUDE, CHATGPT, GEMINI, HERMES, KIMI, NSECT };
static const char *const SECT[NSECT] = { "claude", "chatgpt", "gemini", "hermes", "kimi" };
static const char *const TITLE[NSECT] = { "Claude", "ChatGPT (Codex)", "Gemini (Antigravity)", "Hermes", "Kimi" };

static Section cfg[NSECT];
static int cfg_timeout = 45;
static int debug;           /* -d: Rohdaten der Kontingente mit ausgeben */

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static char *expand_home(const char *s)
{
    const char *home = getenv("HOME");
    char *out;
    if (s[0] == '~' && (s[1] == '/' || !s[1]) && home) {
        if (asprintf(&out, "%s%s", home, s + 1) < 0) die("kein Speicher");
        return out;
    }
    return xstrndup(s, strlen(s));
}

static int parse_bool(const char *v)
{
    static const char *const yes[] = { "yes", "ja", "true", "on", "1" };
    static const char *const no[] = { "no", "nein", "false", "off", "0" };
    for (size_t i = 0; i < 5; i++) {
        if (!strcasecmp(v, yes[i])) return 1;
        if (!strcasecmp(v, no[i])) return 0;
    }
    return -1;
}

static void load_config(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "aiquota: %s: %s\n", path, strerror(errno)); exit(2); }
    char *line = NULL;
    size_t cap = 0;
    int no = 0, cur = -1;       /* -1 = allgemeiner Teil */
    while (getline(&line, &cap, f) >= 0) {
        char *s = trim(line);
        no++;
        if (!*s || *s == '#' || *s == ';') continue;
        size_t n = strlen(s);
        if (*s == '[' && s[n - 1] == ']') {
            s[n - 1] = 0;
            char *name = trim(s + 1);
            for (cur = 0; cur < NSECT && strcasecmp(name, SECT[cur]); cur++) ;
            if (cur == NSECT) {
                fprintf(stderr, "aiquota: %s:%d: unbekannter Abschnitt [%s]\n", path, no, name);
                exit(2);
            }
            cfg[cur].enabled = 1;
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) { fprintf(stderr, "aiquota: %s:%d: '=' fehlt\n", path, no); exit(2); }
        *eq = 0;
        char *key = trim(s), *val = trim(eq + 1);
        int ok = 1;
        if (cur < 0) {
            char *end;
            long t = strtol(val, &end, 10);
            ok = !strcmp(key, "timeout") && end != val && !*end && t >= 1 && t <= 600;
            if (ok) cfg_timeout = (int)t;
        } else if (!strcmp(key, "enabled")) {
            int b = parse_bool(val);
            ok = b >= 0;
            cfg[cur].enabled = b;
        } else {
            char **dst = !strcmp(key, "command") ? &cfg[cur].command
                       : !strcmp(key, "home") ? &cfg[cur].home
                       : cur == HERMES && !strcmp(key, "auth_file") ? &cfg[cur].auth_file
                       : cur == HERMES && !strcmp(key, "provider") ? &cfg[cur].provider
                       : cur == HERMES && !strcmp(key, "url") ? &cfg[cur].url
                       : !strcmp(key, "plan") ? &cfg[cur].plan : NULL;
            ok = dst != NULL;
            if (ok && *val) *dst = !strcmp(key, "plan") ? xstrndup(val, strlen(val)) : expand_home(val);
        }
        if (!ok) { fprintf(stderr, "aiquota: %s:%d: ungueltig: %s = %s\n", path, no, key, val); exit(2); }
    }
    free(line);
    fclose(f);
}

/* Pfad des laufenden Programms; 0 = unbekannt */
static int exe_path(char out[PATH_MAX])
{
#ifdef __APPLE__
    char raw[PATH_MAX];
    uint32_t size = sizeof raw;
    return !_NSGetExecutablePath(raw, &size) && realpath(raw, out);
#else
    ssize_t n = readlink("/proc/self/exe", out, PATH_MAX - 1);
    if (n <= 0) return 0;
    out[n] = 0;
    return 1;
#endif
}

/* -c, sonst neben dem Programm, sonst ~/.config/aiquota.conf. Absichtlich nicht das
 * aktuelle Verzeichnis: die Datei bestimmt, welche Programme gestartet werden. */
static char *find_config(void)
{
    char exe[PATH_MAX], *path;
    if (exe_path(exe)) {
        char *slash = strrchr(exe, '/');
        if (slash) {
            *slash = 0;
            if (asprintf(&path, "%s/aiquota.conf", exe) < 0) die("kein Speicher");
            if (!access(path, R_OK)) return path;
        }
    }
    return expand_home("~/.config/aiquota.conf");
}

/* ---------- Programme ausfuehren ---------- */

typedef struct { Buf out, err; int status, timed_out; } Result;

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* pipe2() gibt es auf macOS nicht */
static int pipe_cloexec(int fd[2])
{
    if (pipe(fd)) return -1;
    return fcntl(fd[0], F_SETFD, FD_CLOEXEC) < 0 || fcntl(fd[1], F_SETFD, FD_CLOEXEC) < 0 ? -1 : 0;
}

/* Startet argv ohne Shell und schreibt input auf stdin. Mit wait_for bleibt stdin offen, bis
 * wait_for in einer vollstaendigen Ausgabezeile steht; danach wird on_found (falls gesetzt)
 * aufgerufen, solange der Prozess noch laeuft, und der Prozess beendet. */
static Result run_with(char *const argv[], const char *input, const char *wait_for,
                       int (*on_found)(const char *out), int *found_rc)
{
    Result r = {0};
    int in[2], out[2], err[2];
    if (pipe_cloexec(in) || pipe_cloexec(out) || pipe_cloexec(err)) die("pipe fehlgeschlagen");
    pid_t pid = fork();
    if (pid < 0) die("fork fehlgeschlagen");
    if (!pid) {
        setpgid(0, 0);
        dup2(in[0], 0); dup2(out[1], 1); dup2(err[1], 2);
        signal(SIGPIPE, SIG_DFL);
        execvp(argv[0], argv);
        fprintf(stderr, "%s: %s", argv[0], strerror(errno));
        _exit(127);
    }
    setpgid(pid, pid);
    close(in[0]); close(out[1]); close(err[1]);
    buf_add(&r.out, "", 0);
    buf_add(&r.err, "", 0);
    if (input) {
        size_t left = strlen(input);        /* klein, passt immer in die Pipe */
        while (left) {
            ssize_t n = write(in[1], input, left);
            if (n < 0) { if (errno == EINTR) continue; break; }
            input += n;
            left -= (size_t)n;
        }
    }
    if (!wait_for) { close(in[1]); in[1] = -1; }

    struct pollfd pf[2] = { { out[0], POLLIN, 0 }, { err[0], POLLIN, 0 } };
    long long end = now_ms() + cfg_timeout * 1000LL;
    int found = 0;
    while (pf[0].fd >= 0 && !found) {
        long long left = end - now_ms();
        if (left <= 0) { r.timed_out = 1; break; }
        if (poll(pf, 2, (int)left) < 0) { if (errno == EINTR) continue; break; }
        for (int i = 0; i < 2; i++) {
            if (pf[i].fd < 0 || !pf[i].revents) continue;
            char tmp[8192];
            ssize_t n = read(pf[i].fd, tmp, sizeof tmp);
            if (n < 0 && errno == EINTR) continue;
            Buf *b = i ? &r.err : &r.out;
            if (n <= 0) pf[i].fd = -1;
            else if (b->len + (size_t)n <= MAX_OUTPUT) buf_add(b, tmp, (size_t)n);
            else if (i == 0) pf[0].fd = -1;
        }
        if (wait_for) {
            char *hit = strstr(r.out.s, wait_for);
            found = hit && strchr(hit, '\n');
        }
    }
    if (found && on_found) {
        *found_rc = on_found(r.out.s);
        kill(-pid, SIGTERM);
    }
    if (in[1] >= 0) close(in[1]);
    /* stderr-Rest abholen, ohne auf Hintergrundprozesse zu warten */
    if (pf[1].fd >= 0 && !r.timed_out && !found && poll(&pf[1], 1, 200) > 0) {
        char tmp[8192];
        ssize_t n = read(pf[1].fd, tmp, sizeof tmp);
        if (n > 0) buf_add(&r.err, tmp, (size_t)n);
    }
    /* Prozess darf sich kurz selbst beenden, danach die ganze Gruppe stoppen */
    int st = 0, gone = 0;
    for (int i = 0; i < 60 && !gone && !r.timed_out; i++) {
        gone = waitpid(pid, &st, WNOHANG) == pid;
        if (!gone) usleep(50000);
    }
    if (!gone) {
        kill(-pid, SIGTERM);
        for (int i = 0; i < 20 && !gone; i++) {
            gone = waitpid(pid, &st, WNOHANG) == pid;
            if (!gone) usleep(50000);
        }
        if (!gone) { kill(-pid, SIGKILL); waitpid(pid, &st, 0); }
    }
    close(out[0]);
    close(err[0]);
    r.status = found ? 0 : WIFEXITED(st) ? WEXITSTATUS(st) : 128;
    return r;
}

static Result run(char *const argv[], const char *input, const char *wait_for)
{
    return run_with(argv, input, wait_for, NULL, NULL);
}

/* "command" aus der Config an Leerzeichen trennen und feste Argumente anhaengen */
static void build_argv(char *argv[MAX_ARGS], const char *command, const char *const *extra)
{
    char *copy = xstrndup(command, strlen(command)), *save = NULL;
    int n = 0;
    for (char *w = strtok_r(copy, " \t", &save); w && n < MAX_ARGS / 2; w = strtok_r(NULL, " \t", &save))
        argv[n++] = expand_home(w);
    while (*extra && n < MAX_ARGS - 1) argv[n++] = (char *)*extra++;
    argv[n] = NULL;
}

/* ---------- Zeit ---------- */

/* ISO-8601, mit Sekundenbruchteilen und Z oder +hh:mm; 0 = unbekannt */
static time_t parse_iso(const char *s)
{
    struct tm t = {0};
    if (!s) return 0;
    const char *p = strptime(s, "%Y-%m-%dT%H:%M:%S", &t);
    if (!p) {
        memset(&t, 0, sizeof t);
        p = strptime(s, "%Y-%m-%d", &t);
        return p && !*p ? timegm(&t) : 0;
    }
    if (*p == '.') for (p++; isdigit((unsigned char)*p); p++) ;
    long off = 0;
    int h, m;
    if ((*p == '+' || *p == '-') && sscanf(p + 1, "%2d:%2d", &h, &m) == 2)
        off = (h * 3600L + m * 60L) * (*p == '-' ? -1 : 1);
    time_t r = timegm(&t) - off;
    return r > 0 ? r : 0;
}

/* Claude: "Dec 25, 11:20am (Europe/Berlin)" oder nur "11am (Europe/Berlin)"; 0 = unbekannt */
static time_t parse_claude_time(const char *s)
{
    static const char mon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char m[4] = "", ap[3] = "", zone[64] = "", file[128];
    int day = 0, year = 0, h, min = 0, n = 0;
    const char *p = s;
    if (sscanf(p, "%3[A-Za-z]%*[a-z] %d%n", m, &day, &n) != 2 &&
        sscanf(p, "%3[A-Za-z] %d%n", m, &day, &n) != 2) day = 0;
    if (day) {
        p += n;
        while (*p == ',' || *p == ' ') p++;
        n = 0;
        if (sscanf(p, "%4d%n", &year, &n) == 1 && year > 2000) p += n;
        else year = 0;
        while (*p == ',' || *p == ' ') p++;
        if (!strncmp(p, "at ", 3)) p += 3;
    }
    if (sscanf(p, "%d:%d%2[apm]%n", &h, &min, ap, &n) != 3) {
        min = 0;
        if (sscanf(p, "%d%2[apm]%n", &h, ap, &n) != 2) return 0;
    }
    if (h < 1 || h > 12 || min < 0 || min > 59 || ap[1] != 'm') return 0;
    h = h % 12 + (ap[0] == 'p' ? 12 : 0);

    /* Ohne Zonendatei wuerde libc still UTC annehmen: dann lieber nichts berechnen. */
    if (sscanf(p + n, " (%63[^)])", zone) != 1 || strstr(zone, "..") || zone[0] == '/') return 0;
    snprintf(file, sizeof file, "/usr/share/zoneinfo/%s", zone);
    if (access(file, R_OK) && strcmp(zone, "UTC")) return 0;

    char *old = getenv("TZ") ? xstrndup(getenv("TZ"), strlen(getenv("TZ"))) : NULL;
    setenv("TZ", zone, 1);
    tzset();
    time_t now = time(NULL), r = 0;
    struct tm t = *localtime(&now), cur = t;
    t.tm_hour = h; t.tm_min = min; t.tm_sec = 0; t.tm_isdst = -1;
    if (day) {
        const char *hit = NULL;
        for (int i = 0; i < 12; i++) if (!strncasecmp(mon + i * 3, m, 3)) { hit = mon + i * 3; t.tm_mon = i; }
        t.tm_mday = day;
        if (year) t.tm_year = year - 1900;
        else if (hit && t.tm_mon < cur.tm_mon - 6) t.tm_year++;    /* Jahreswechsel */
        if (hit) r = mktime(&t);
    } else {
        struct tm next = t;
        r = mktime(&t);
        if (r <= now) { next.tm_mday++; r = mktime(&next); }
    }
    if (old) setenv("TZ", old, 1); else unsetenv("TZ");
    tzset();
    return r > 0 ? r : 0;
}

/* ---------- Ausgabe ---------- */

/* Steuerzeichen aus fremden Texten entfernen (keine Terminal-Escapes) */
static void put_clean(const char *s, size_t max)
{
    for (size_t i = 0; s[i] && i < max; i++) {
        unsigned char c = (unsigned char)s[i];
        putchar(c < 0x20 || c == 0x7f ? ' ' : c);
    }
}

/* Rohdaten fuer -d. Kennungen und Kontodaten werden ausgelassen. */
static void dump_json(Json *j)
{
    static const char *const skip[] = { "organisation_id", "email", "account", "token", "access_token" };
    if (j->type == J_NULL) printf("null");
    else if (j->type == J_BOOL) printf(j->num ? "true" : "false");
    else if (j->type == J_NUM) printf("%.15g", j->num);
    else if (j->type == J_STR) { putchar('"'); put_clean(j->str, 300); putchar('"'); }
    else {
        int first = 1;
        putchar(j->type == J_OBJ ? '{' : '[');
        for (Json *c = j->child; c; c = c->next) {
            int hide = 0;
            for (size_t i = 0; c->key && i < sizeof skip / sizeof *skip; i++) hide |= !strcmp(c->key, skip[i]);
            if (hide) continue;
            if (!first) printf(", ");
            first = 0;
            if (c->key) { putchar('"'); put_clean(c->key, 100); printf("\": "); }
            dump_json(c);
        }
        putchar(j->type == J_OBJ ? '}' : ']');
    }
}

static void put_raw(const char *name, Json *j)
{
    if (!debug || !j) return;
    printf("  roh %s: ", name);
    dump_json(j);
    putchar('\n');
}

static void put_label(const char *s)
{
    int w = 0;
    printf("  ");
    put_clean(s, 200);
    for (; *s; s++) w += ((unsigned char)*s & 0xC0) != 0x80;
    printf("%*s", w < LABEL_W ? LABEL_W - w : 1, "");
}

/* Farben sind immer an, auch ohne Terminal (Pipe, watch). -n schaltet sie ab. Fettes Rot fuer aufgebrauchte Limits und Fehler. */
static int use_color = 1;
#define C_OFF   "\033[0m"
#define C_DIM   "\033[2m"
#define C_GREEN "\033[32m"
#define C_CYAN  "\033[36m"
#define C_RED   "\033[31m"
#define C_MAG   "\033[35m"
/* Fette Titelfarbe je Dienst (256 Farben), Reihenfolge wie SECT */
static const char *const TITLE_COLOR[NSECT] = {
    "\033[1;38;5;208m", "\033[1;38;5;43m", "\033[1;38;5;75m", "\033[1;38;5;141m", "\033[1;38;5;213m" };

static const char *col(const char *code) { return use_color ? code : ""; }

/* Aufgebrauchtes Limit ist fett rot */
static const char *limit_color(const char *label, int full)
{
    (void)label;
    return use_color && full ? "\033[1;31m" : "";
}

static void put_reset_text(time_t reset, const char *raw)
{
    if (!reset) {
        if (raw) put_clean(raw, 100); else printf("keine Angabe");
        return;
    }
    char stamp[64];
    struct tm t;
    localtime_r(&reset, &t);
    strftime(stamp, sizeof stamp, "%d.%m.%Y %H:%M", &t);
    long left = (long)(reset - time(NULL));
    if (left <= 0) printf("%s (jetzt)", stamp);
    else if (left >= 86400) printf("%s (in %ldd %ldh)", stamp, left / 86400, left % 86400 / 3600);
    else printf("%s (in %ldh %ldm)", stamp, left / 3600, left % 3600 / 60);
}

static void put_reset(time_t reset, const char *raw, int full, const char *color)
{
    printf("  %*s%s%s: ", LABEL_W, "", full ? color : col(C_DIM), full ? "LIMIT ERREICHT, wieder frei" : "Reset");
    put_reset_text(reset, raw);
    printf("%s\n", col(C_OFF));
}

/* Anbieter nennen meist nur Prozent des Limits */
static void put_window(const char *label, double used, time_t reset, const char *raw)
{
    if (used < 0) used = 0;
    int full = used >= 100;
    const char *color = limit_color(label, full);
    put_label(label);
    int bar = full ? 20 : (int)(used / 5);
    printf("%s[%.*s", full ? color : col(C_GREEN), bar, "####################");
    printf("%s%.*s", full ? "" : col(C_OFF C_DIM), 20 - bar, "--------------------");
    printf("%s] %5.1f / 100 %% verbraucht%s, ", full ? "" : col(C_OFF C_CYAN), used, col(C_OFF));
    printf("%s%5.1f %% uebrig%s\n", full ? color : col(C_GREEN), full ? 0 : 100 - used, col(C_OFF));
    put_reset(reset, raw, full, color);
}

/* Absolute Werte (Guthaben, Credits) */
static void put_amount(const char *label, double used, double limit, const char *unit, time_t reset)
{
    int full = used >= limit;
    const char *color = limit_color(label, full);
    put_label(label);
    printf("%s%.2f / %.2f %s verbraucht%s, %.2f uebrig\n", full ? color : col(C_CYAN), used, limit, unit, col(C_OFF),
           used < limit ? limit - used : 0);
    put_reset(reset, NULL, full, color);
}

static int fail(const char *msg)
{
    printf("  %sFehler: ", col(C_RED));
    put_clean(msg, 400);
    printf("%s\n", col(C_OFF));
    return 1;
}

static int fail_run(const Result *r, const char *hint)
{
    char *err = trim(r->err.s), *nl = strrchr(err, '\n');
    if (r->timed_out) fail("Zeitlimit ueberschritten");
    else if (*err) fail(nl ? nl + 1 : err);
    else {
        char m[64];
        snprintf(m, sizeof m, "keine auswertbare Antwort (Exit-Code %d)", r->status);
        fail(m);
        printf("  Ausgabe: ");
        put_clean(*r->out.s ? r->out.s : "(leer)", 200);
        putchar('\n');
    }
    printf("  Hinweis: %s\n", hint);
    return 1;
}

static void put_plan(const char *plan)
{
    if (plan && *plan) { printf("  Tarif: %s", col(C_CYAN)); put_clean(plan, 80); printf("%s\n", col(C_OFF)); }
}

/* ---------- Anbieter ---------- */

/* Der Tarif steht nicht in /usage. Fehlt er hier, wird er einfach nicht angezeigt. */
static void claude_plan(const char *command)
{
    static const char *const args[] = { "auth", "status", "--json", NULL };
    char *argv[MAX_ARGS];
    build_argv(argv, command, args);
    Result r = run(argv, NULL, NULL);
    Json *j = js_parse(r.out.s);
    const char *plan = js_str(js_get(j, "planTier"));
    put_plan(plan ? plan : js_str(js_get(j, "subscriptionType")));
}

static int q_claude(Section *s)
{
    static const char *const args[] = { "-p", "/usage", "--output-format", "json", "--no-session-persistence", NULL };
    const char *hint = "'claude' installieren und einmal starten, um sich mit dem Abo anzumelden";
    char *argv[MAX_ARGS];
    if (s->home) setenv("CLAUDE_CONFIG_DIR", s->home, 1);
    build_argv(argv, s->command ? s->command : "claude", args);
    Result r = run(argv, NULL, NULL);
    Json *j = js_parse(r.out.s);
    /* Mit der Einstellung "verbose" kommt eine Liste aller Meldungen statt nur des Ergebnisses */
    if (j && j->type == J_ARR)
        for (Json *m = j->child; m; m = m->next)
            if (js_str(js_get(m, "result"))) { j = m; break; }
    const char *text = js_str(js_get(j, "result"));
    if (!text) return fail_run(&r, hint);

    int n = 0;
    char *copy = xstrndup(text, strlen(text)), *save = NULL;
    for (char *l = strtok_r(copy, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        char *pct = strstr(l, "% used"), *colon = strchr(l, ':');
        if (!pct || !colon || colon > pct) continue;
        char *num = pct;
        while (num > colon && (isdigit((unsigned char)num[-1]) || num[-1] == '.')) num--;
        if (num == pct) continue;
        *colon = 0;
        char *reset = strstr(pct, "resets ");
        if (reset) reset += 7;
        char *label = trim(l);
        if (!strcmp(label, "Current session")) label = "Sitzung (5 Stunden)";
        else if (!strcmp(label, "Current week (all models)")) label = "Woche (alle Modelle)";
        if (!n) claude_plan(s->command ? s->command : "claude");
        put_window(label, strtod(num, NULL), reset ? parse_claude_time(reset) : 0, reset);
        n++;
    }
    if (n) return 0;
    fail(text);
    printf("  Hinweis: %s\n", hint);
    return 1;
}

static int codex_window(const char *name, Json *w)
{
    double used = js_num(js_get(w, "usedPercent")), mins = js_num(js_get(w, "windowDurationMins"));
    double reset = js_num(js_get(w, "resetsAt"));
    char label[160], span[48] = "Limit";
    if (isnan(used)) return 0;
    if (mins == 10080) snprintf(span, sizeof span, "Woche");
    else if (mins >= 1440) snprintf(span, sizeof span, "%.0f Tage", mins / 1440);
    else if (mins >= 60) snprintf(span, sizeof span, "%.0f Stunden", mins / 60);
    else if (mins > 0) snprintf(span, sizeof span, "%.0f Minuten", mins);
    snprintf(label, sizeof label, "%s%s%s", name ? name : "", name ? ": " : "", span);
    put_window(label, used, isnan(reset) ? 0 : (time_t)reset, NULL);
    return 1;
}

static int codex_snapshot(Json *s, int named)
{
    const char *name = js_str(js_get(s, "limitName"));
    if (!name && named) name = js_str(js_get(s, "limitId"));
    int n = codex_window(named ? name : NULL, js_get(s, "primary"));
    n += codex_window(named ? name : NULL, js_get(s, "secondary"));
    Json *il = js_get(s, "individualLimit");
    double used = js_num(js_get(il, "used")), lim = js_num(js_get(il, "limit")), at = js_num(js_get(il, "resetsAt"));
    if (!isnan(used) && !isnan(lim)) {
        const char *unit = js_str(js_get(il, "unit"));
        put_amount("Ausgabenlimit", used, lim, unit && !strcmp(unit, "usd") ? "USD" : "Credits",
                   isnan(at) ? 0 : (time_t)at);
        n++;
    }
    return n;
}

static int q_chatgpt(Section *s)
{
    static const char *const args[] = { "app-server", NULL };
    static const char req[] =
        "{\"id\":1,\"method\":\"initialize\",\"params\":{\"clientInfo\":"
        "{\"name\":\"aiquota\",\"title\":\"aiquota\",\"version\":\"1.0\"}}}\n"
        "{\"method\":\"initialized\"}\n"
        "{\"id\":2,\"method\":\"account/rateLimits/read\"}\n";
    const char *hint = "'codex' installieren und mit 'codex login' bei ChatGPT anmelden";
    char *argv[MAX_ARGS];
    if (s->home) setenv("CODEX_HOME", s->home, 1);
    build_argv(argv, s->command ? s->command : "codex", args);
    Result r = run(argv, req, "\"id\":2");

    Json *msg = NULL;
    char *save = NULL;
    for (char *l = strtok_r(r.out.s, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        Json *j = js_parse(l);
        if (js_num(js_get(j, "id")) == 2) msg = j;
    }
    if (!msg) return fail_run(&r, hint);
    const char *err = js_str(js_path(msg, "error.message"));
    if (err) { fail(err); printf("  Hinweis: %s\n", hint); return 1; }

    Json *main_limit = js_path(msg, "result.rateLimits");
    const char *main_id = js_str(js_get(main_limit, "limitId"));
    put_plan(js_str(js_get(main_limit, "planType")));
    int n = codex_snapshot(main_limit, 0);
    Json *all = js_path(msg, "result.rateLimitsByLimitId");
    for (Json *c = all ? all->child : NULL; c; c = c->next)
        if (c->key && strcmp(c->key, main_id ? main_id : "codex")) n += codex_snapshot(c, 1);
    Json *cr = js_get(main_limit, "credits");
    double bal = js_num(js_get(cr, "balance"));
    if (js_num(js_get(cr, "hasCredits")) != 0 && !isnan(bal) && bal > 0) {
        put_label("Zusatz-Credits");
        printf("%.2f uebrig\n", bal);
    }
    return n ? 0 : fail("Antwort enthaelt keine Limits");
}

static int q_gemini(Section *s)
{
    static const char *const args[] = { "usage", "--json", NULL };
    const char *hint = "Antigravity CLI ab 1.5.22 noetig: 'agy update', danach 'agy login'";
    char *argv[MAX_ARGS];
    if (s->home) setenv("HOME", s->home, 1);
    setenv("AGY_CLI_DISABLE_AUTO_UPDATE", "true", 1);
    build_argv(argv, s->command ? s->command : "agy", args);
    Result r = run(argv, NULL, NULL);
    Json *j = js_parse(r.out.s), *groups = js_path(j, "command.data.groups");
    if (!groups) groups = js_get(j, "groups");
    if (!groups) return fail_run(&r, hint);
    put_raw("groups", groups);
    put_plan(s->plan);

    /* Nur die Gemini-Gruppe; erst 5 Stunden, dann der Rest (agy nennt die Woche zuerst) */
    int n = 0;
    for (int pass = 0; pass < 2; pass++) for (Json *g = groups->child; g; g = g->next) {
        const char *gname = js_str(js_get(g, "name"));
        if (gname && strstr(gname, "Claude")) continue;
        Json *bs = js_get(g, "buckets");
        for (Json *b = bs ? bs->child : NULL; b; b = b->next) {
            double rest = js_num(js_get(b, "remaining_fraction"));
            Json *dis = js_get(b, "disabled");
            const char *win = js_str(js_get(b, "window"));
            if ((win && !strcmp(win, "5h")) != !pass) continue;
            if (!win) win = js_str(js_get(b, "name"));
            if (win && !strcmp(win, "weekly")) win = "Woche";
            else if (win && !strcmp(win, "5h")) win = "5 Stunden";
            const char *label = win ? win : "Limit";
            if (isnan(rest) || (dis && dis->num)) {
                put_label(label);
                printf("keine Angabe\n");
            } else {
                put_window(label, (1 - rest) * 100, parse_iso(js_str(js_get(b, "reset_time"))), NULL);
            }
            n++;
        }
    }
    return n ? 0 : fail("Antwort enthaelt keine Limits");
}

static int token_ok(const char *tok)
{
    if (!tok || !*tok) return 0;
    for (; *tok; tok++) if (!isalnum((unsigned char)*tok) && !strchr("-._~+/=", *tok)) return 0;
    return 1;
}

/* GET mit Bearer-Token ueber curl; liefert den HTTP-Status, 0 falls curl scheitert.
 * Das Token geht ueber stdin statt als Argument, damit es nicht in der Prozessliste steht. */
static int http_get(const char *base, const char *path, const char *tok, Result *r)
{
    char *req;
    if (asprintf(&req, "url = \"%s%s\"\nheader = \"Authorization: Bearer %s\"\n"
                       "header = \"Accept: application/json\"\nnoproxy = \"127.0.0.1,localhost\"\n",
                 base, path, tok) < 0) die("kein Speicher");
    char *argv[] = { "curl", "-q", "-sS", "--max-time", "20", "-w", "\n%{http_code}", "-K", "-", NULL };
    *r = run(argv, req, NULL);
    free(req);
    char *nl = strrchr(r->out.s, '\n');
    int code = nl ? atoi(nl + 1) : 0;
    if (nl) *nl = 0;
    return r->status ? 0 : code;
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    Buf b = {0};
    char tmp[4096];
    size_t n;
    buf_add(&b, "", 0);
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0 && b.len < MAX_OUTPUT) buf_add(&b, tmp, n);
    fclose(f);
    return b.s;
}

/* Hermes-Fenster auf Deutsch benennen, wenn id oder label bekannt ist */
static const char *hermes_label(const char *id, const char *label)
{
    static const char *const by_id[][2] = {
        { "day", "Heute" },
        { "week", "Woche" },
        { "month", "Monat" },
        { "top_tier", "Grosse Modelle (Monat)" },
    };
    static const char *const by_label[][2] = {
        { "Today", "Heute" },
        { "This week", "Woche" },
        { "Weekly", "Woche" },
        { "This month", "Monat" },
        { "Large models (monthly)", "Grosse Modelle (Monat)" },
        { "Session", "Sitzung" },
    };
    if (id)
        for (size_t i = 0; i < sizeof by_id / sizeof *by_id; i++)
            if (!strcmp(id, by_id[i][0])) return by_id[i][1];
    if (label)
        for (size_t i = 0; i < sizeof by_label / sizeof *by_label; i++)
            if (!strcmp(label, by_label[i][0])) return by_label[i][1];
    return label ? label : id ? id : "Limit";
}

/* Hermes mit fremdem Modell-Anbieter: "hermes usage --json" */
static int q_hermes_cli(Section *s)
{
    const char *args[] = { "usage", "--json", "--provider", s->provider, NULL };
    char *argv[MAX_ARGS];
    if (s->home) setenv("HERMES_HOME", s->home, 1);
    build_argv(argv, s->command ? s->command : "hermes", args);
    Result r = run(argv, NULL, NULL);
    Json *j = js_parse(r.out.s), *ws = js_get(j, "windows");
    if (!ws) return fail_run(&r, "Login mit 'hermes auth' pruefen");
    put_plan(js_str(js_get(j, "plan")));
    int n = 0;
    for (Json *w = ws->child; w; w = w->next) {
        const char *l = js_str(js_get(w, "label"));
        double used = js_num(js_get(w, "used_percent"));
        if (isnan(used)) continue;
        put_window(hermes_label(NULL, l), used, parse_iso(js_str(js_get(w, "resets_at"))), NULL);
        n++;
    }
    const char *why = js_str(js_get(j, "unavailable_reason"));
    return n ? 0 : fail(why ? why : "Antwort enthaelt keine Limits");
}

/* Limits fremder Abos (ChatGPT ueber "plan sharing", Antigravity) kennt das Nous-Konto nicht.
 * Hermes schreibt sie nur ins Log: je Art die letzte Meldung der vergangenen 24 Stunden zeigen. */
static void hermes_log_limits(const char *auth_path)
{
    static const char *const kind[][2] = {      /* Text im Log, Text in der Anzeige */
        { "ChatGPT plan sharing limit reached", "Hermes-Limit war erreicht" },
        { "RESOURCE_EXHAUSTED", "Hermes-Backup (Gemini) wurde abgelehnt" } };
    enum { NKIND = sizeof kind / sizeof *kind };
    time_t last[NKIND] = {0}, now = time(NULL);
    const char *slash = strrchr(auth_path, '/');
    char *path, line[4096];
    if (asprintf(&path, "%.*s/logs/errors.log", slash ? (int)(slash - auth_path) : 1, slash ? auth_path : ".") < 0)
        die("kein Speicher");
    FILE *f = fopen(path, "r");
    free(path);
    if (!f) return;
    if (!fseek(f, 0, SEEK_END) && ftell(f) > 1024 * 1024) fseek(f, -1024 * 1024, SEEK_END);
    else rewind(f);
    while (fgets(line, sizeof line, f)) {
        struct tm t = {0};
        if (sscanf(line, "%4d-%2d-%2d %2d:%2d:%2d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6)
            continue;
        for (int i = 0; i < NKIND; i++) {
            if (!strstr(line, kind[i][0])) continue;
            t.tm_year -= 1900; t.tm_mon--; t.tm_isdst = -1;
            last[i] = mktime(&t);
            break;
        }
    }
    fclose(f);
    for (int i = 0; i < NKIND; i++) {
        if (last[i] <= 0 || last[i] > now || now - last[i] > 86400) continue;
        char stamp[32];
        struct tm t;
        localtime_r(&last[i], &t);
        strftime(stamp, sizeof stamp, "%d.%m. %H:%M", &t);
        printf("  %s%s (zuletzt %s)%s\n", col(C_MAG), kind[i][1], stamp, col(C_OFF));
    }
}

/* Hermes mit Nous Portal: dieselbe Kontoabfrage, die Hermes selbst macht */
static int q_hermes(Section *s)
{
    if (s->provider && strcmp(s->provider, "nous")) return q_hermes_cli(s);
    const char *hint = "'hermes' einmal starten (erneuert den Login) oder mit 'hermes auth' neu anmelden";
    char *path = s->auth_file, msg[PATH_MAX + 64];
    if (!path && asprintf(&path, "%s/auth.json", s->home ? s->home : expand_home("~/.hermes")) < 0)
        die("kein Speicher");
    Json *auth = js_parse(read_file(path));
    const char *tok = js_str(js_path(auth, "providers.nous.access_token"));
    if (!tok || !*tok) {
        snprintf(msg, sizeof msg, "kein Nous-Login in %s gefunden", path);
        fail(msg);
        printf("  Hinweis: %s\n", hint);
        return 1;
    }
    if (!token_ok(tok)) return fail("Login-Token hat ein ungueltiges Format");
    const char *url = s->url ? s->url : "https://portal.nousresearch.com";
    if (strncmp(url, "https://", 8) && strncmp(url, "http://127.0.0.1:", 17)) return fail("url muss mit https:// beginnen");
    if (strpbrk(url, "\"\\\r\n")) return fail("url ist ungueltig");

    Result r;
    int code = http_get(url, "/api/oauth/account", tok, &r);
    if (!code) return fail_run(&r, "Internetverbindung pruefen und 'curl' installieren");
    if (code != 200) {
        snprintf(msg, sizeof msg, code == 401 || code == 403 ? "Login abgelaufen (HTTP %d)" : "HTTP %d", code);
        fail(msg);
        printf("  Hinweis: %s\n", hint);
        return 1;
    }
    Json *j = js_parse(r.out.s), *sub = js_get(j, "subscription"), *acc = js_get(j, "paid_service_access");
    if (!j) return fail("Antwort ist kein JSON");
    put_plan(js_str(js_get(sub, "plan")));
    put_raw("subscription", sub);
    put_raw("paid_service_access", acc);
    put_raw("usage_window", js_get(j, "usage_window"));

    /* Eine Sperre steht nicht in den Prozentwerten, sondern in eigenen Feldern */
    Json *paid = js_get(acc, "paid_access"), *allow = js_get(acc, "allowed"), *cap = js_get(acc, "member_spend_cap_exceeded");
    const char *paused = js_str(js_path(j, "usage_window.paused_reason")), *reason = js_str(js_get(acc, "reason"));
    if (cap && cap->num) printf("  GESPERRT: Ausgabenlimit der Organisation erreicht\n");
    else if ((paid && paid->type == J_BOOL && !paid->num) || (allow && allow->type == J_BOOL && !allow->num)) {
        printf("  GESPERRT: kein Zugriff auf bezahlte Modelle");
        if (reason) { printf(" ("); put_clean(reason, 80); putchar(')'); }
        putchar('\n');
    }
    if (paused && *paused) { printf("  PAUSIERT: Inklusiv-Kontingent ("); put_clean(paused, 80); printf(")\n"); }
    /* Eine Sperre oder Pause ist auch ohne Balken eine gueltige Auskunft */
    int n = (cap && cap->num) || (paid && paid->type == J_BOOL && !paid->num) ||
            (allow && allow->type == J_BOOL && !allow->num) || (paused && *paused);
    Json *gs = js_path(j, "usage_window.gauges");
    for (Json *g = gs ? gs->child : NULL; g; g = g->next) {
        const char *l = js_str(js_get(g, "label")), *id = js_str(js_get(g, "id"));
        double bp = js_num(js_get(g, "used_bp")), at = js_num(js_get(g, "resets_at_ms"));
        if (isnan(bp)) continue;
        put_window(hermes_label(id, l), bp / 100, isnan(at) ? 0 : (time_t)(at / 1000), NULL);
        n++;
    }
    double total = js_num(js_get(sub, "monthly_credits")), rest = js_num(js_get(sub, "credits_remaining"));
    if (!isnan(total) && !isnan(rest) && (total > 0 || rest > 0)) {
        if (rest > total) total = rest;
        put_amount("Monats-Credits", total - rest, total, "USD", parse_iso(js_str(js_get(sub, "current_period_end"))));
        n++;
    }
    hermes_log_limits(path);
    return n ? 0 : fail("Antwort enthaelt keine Limits");
}

#define KIMI_HINT "Login mit 'kimi login' pruefen, sonst CLI mit 'kimi upgrade' erneuern"

/* Antwort aelterer Versionen (0.29): Zeilen mit used/limit, Reset nur als Text "resets in 3h 5m" */
static int kimi_row(Json *w)
{
    double used = js_num(js_get(w, "used")), lim = js_num(js_get(w, "limit"));
    const char *l = js_str(js_get(w, "label")), *hint = js_str(js_get(w, "reset_hint"));
    if (isnan(used) || isnan(lim) || lim <= 0) return 0;
    if (l && !strcmp(l, "Weekly limit")) l = "Woche";
    else if (l && !strcmp(l, "5h limit")) l = "5 Stunden";
    if (hint && !strncmp(hint, "resets ", 7)) hint += 7;
    put_window(l ? l : "Limit", used / lim * 100, 0, hint);
    return 1;
}

/* boot: Startmeldung von "kimi web". Mit --json eine Zeile mit origin und token,
 * sonst Text mit http://127.0.0.1:PORT/#token=TOKEN */
static int kimi_query(const char *boot)
{
    Json *b = NULL;
    char *copy = xstrndup(boot, strlen(boot)), *save = NULL;
    for (char *l = strtok_r(copy, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        Json *j = js_parse(l);
        if (js_str(js_get(j, "origin"))) b = j;
    }
    const char *origin = js_str(js_get(b, "origin")), *tok = js_str(js_get(b, "token"));
    const char *mark = b ? NULL : strstr(boot, "/#token="), *start = mark;
    if (mark) {
        while (start > boot && !isspace((unsigned char)start[-1])) start--;
        origin = xstrndup(start, (size_t)(mark - start));
        mark += strlen("/#token=");
        tok = xstrndup(mark, strcspn(mark, " \t\r\n\033"));
    }
    if (!origin || (strncmp(origin, "http://127.0.0.1:", 17) && strncmp(origin, "http://localhost:", 17)) ||
        strpbrk(origin, "\"\\\r\n") || !token_ok(tok)) return fail("unerwartete Startmeldung von kimi");
    Result r;
    int code = http_get(origin, "/api/v1/oauth/usage", tok, &r);
    if (!code) return fail_run(&r, "'curl' installieren");
    Json *j = js_parse(r.out.s), *d = js_get(j, "data"), *u = js_path(d, "quota.usages");
    Json *sum = js_get(d, "summary"), *lims = js_get(d, "limits");
    int empty_kind = u && !u->child;     /* 2.11: leere usages = kein verwaltetes Kontingent */
    if (!u && !lims) {
        const char *why = js_str(js_get(d, "message"));
        char msg[48];
        if (!why) why = js_str(js_get(j, "msg"));
        /* 2.11: gueltige, aber leere Antwort (kein verwaltetes Kontingent) */
        const char *kind = js_str(js_get(d, "kind"));
        if (!why && kind && !strcmp(kind, "ok")) {
            fail("Konto hat kein verwaltetes Kontingent (Kimi meldet keine Werte)");
            printf("  Hinweis: Kimi web zeigt Kontingente nur an, wenn das Konto ein Plan-Kontingent hat\n");
            return 1;
        }
        snprintf(msg, sizeof msg, "keine auswertbare Antwort (HTTP %d)", code);
        fail(why ? why : msg);
        printf("  Hinweis: %s\n", why ? "mit 'kimi login' neu anmelden" : KIMI_HINT);
        return 1;
    }
    static const char *const win[][2] = {
        { "limit5h", "5 Stunden" }, { "limit_5h", "5 Stunden" },
        { "limit7d", "Woche" }, { "limit_7d", "Woche" },
        { "monthTotal", "Monat (gesamt)" }, { "monthCode", "Monat (Code)" } };
    int n = 0;
    for (size_t i = 0; i < sizeof win / sizeof *win; i++) {
        Json *w = js_get(u, win[i][0]);
        double used = js_num(js_get(w, "usedRatio"));
        if (isnan(used)) used = js_num(js_get(w, "used_ratio"));
        if (isnan(used)) continue;
        const char *at = js_str(js_get(w, "resetAt"));
        if (!at) at = js_str(js_get(w, "reset_at"));
        put_window(win[i][1], used * 100, parse_iso(at), NULL);
        n++;
    }
    for (Json *w = lims ? lims->child : NULL; w; w = w->next) n += kimi_row(w);
    n += kimi_row(sum);
    int old = !u;
    Json *x = old ? js_get(d, "extra_usage") : js_path(d, "quota.extraUsage");
    Json *on = js_get(x, old ? "monthly_charge_limit_enabled" : "monthlyChargeLimitEnabled");
    double left = js_num(js_get(x, old ? "balance_cents" : "balanceCents"));
    double total = js_num(js_get(x, old ? "total_cents" : "totalCents"));
    double lim = js_num(js_get(x, old ? "monthly_charge_limit_cents" : "monthlyChargeLimitCents"));
    double used = js_num(js_get(x, old ? "monthly_used_cents" : "monthlyUsedCents"));
    const char *cur = js_str(js_get(x, "currency"));
    if (!isnan(left) && !isnan(total)) {
        put_label("Zusatz-Guthaben");
        printf("%.2f von %.2f ", left / 100, total / 100);
        put_clean(cur ? cur : "", 8);
        printf(" uebrig\n");
        n++;
    }
    if (on && on->num && !isnan(lim) && !isnan(used)) {
        put_label("Zusatz-Monatslimit");
        printf("%.2f / %.2f ", used / 100, lim / 100);
        put_clean(cur ? cur : "", 8);
        printf(" verbraucht\n");
    }
    if (n) return 0;
    if (empty_kind) {
        fail("Konto hat kein verwaltetes Kontingent (Kimi meldet keine Werte)");
        printf("  Hinweis: Kimi zeigt Kontingente nur an, wenn das Konto ein Plan-Kontingent hat\n");
        return 1;
    }
    return fail("Antwort enthaelt keine Limits");
}

/* Kimi hat noch keinen "usage"-Befehl. "kimi web" startet einen Server, der nur auf diesem
 * Rechner erreichbar ist, und Kimi erneuert den Login dabei selbst. Danach wird er beendet. */
static int q_kimi(Section *s)
{
    static const char *const args[] = { "web", "--json", NULL }, *const old[] = { "web", "--no-open", NULL };
    char *argv[MAX_ARGS];
    int rc = -1;
    if (s->home) setenv("KIMI_CODE_HOME", s->home, 1);
    build_argv(argv, s->command ? s->command : "kimi", args);
    Result r = run_with(argv, NULL, "\"origin\"", kimi_query, &rc);
    if (rc < 0 && strstr(r.err.s, "unknown option")) {      /* vor 2.7.0 gibt es kein --json */
        build_argv(argv, s->command ? s->command : "kimi", old);
        r = run_with(argv, NULL, "/#token=", kimi_query, &rc);
    }
    return rc >= 0 ? rc : fail_run(&r, KIMI_HINT);
}

/* ---------- main ---------- */

int main(int argc, char **argv)
{
    static int (*const query[NSECT])(Section *) = { q_claude, q_chatgpt, q_gemini, q_hermes, q_kimi };
    char *path = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "c:dnh")) != -1) {
        if (opt == 'c') { path = optarg; continue; }
        if (opt == 'd') { debug = 1; continue; }
        if (opt == 'n') { use_color = 0; continue; }
        fprintf(opt == 'h' ? stdout : stderr,
                "Aufruf: aiquota [-d] [-n] [-c CONFIG]\n"
                "-d: Rohdaten von Gemini und Hermes mit ausgeben (ohne Kontodaten)\n"
                "-n: ohne Farben, z.B. fuer Dateien\n"
                "Ohne -c: aiquota.conf neben dem Programm, sonst ~/.config/aiquota.conf\n"
                "Exit-Code: 0 = alles abgefragt, 1 = mindestens ein Dienst fehlgeschlagen, 2 = Config-Fehler\n");
        return opt == 'h' ? 0 : 2;
    }
    load_config(path ? path : find_config());
    signal(SIGPIPE, SIG_IGN);

    /* Alle Dienste gleichzeitig abfragen, Ausgabe in fester Reihenfolge */
    pid_t pid[NSECT] = {0};
    FILE *out[NSECT] = {0};
    int count = 0, failed = 0;
    for (int i = 0; i < NSECT; i++) {
        if (!cfg[i].enabled) continue;
        count++;
        if (!(out[i] = tmpfile())) die("temporaere Datei nicht moeglich");
        fcntl(fileno(out[i]), F_SETFD, FD_CLOEXEC);
        pid[i] = fork();
        if (pid[i] < 0) die("fork fehlgeschlagen");
        if (!pid[i]) {
            if (dup2(fileno(out[i]), 1) < 0) _exit(1);
            /* Nicht im aktuellen Projekt starten, sonst laden die CLIs dessen Einstellungen */
            const char *home = getenv("HOME");
            if (home && chdir(home)) { /* dann eben hier */ }
            int rc = query[i](&cfg[i]);
            fflush(stdout);
            _exit(rc);
        }
    }
    if (!count) die("kein Dienst in der Config aktiviert");
    for (int i = 0; i < NSECT; i++) {
        if (!pid[i]) continue;
        int st, c;
        waitpid(pid[i], &st, 0);
        if (st) failed = 1;
        printf("%s%s%s\n", col(TITLE_COLOR[i]), TITLE[i], col(C_OFF));
        rewind(out[i]);
        while ((c = getc(out[i])) != EOF) putchar(c);
        if (WIFSIGNALED(st)) printf("  Fehler: Abfrage abgestuerzt (Signal %d)\n", WTERMSIG(st));
        putchar('\n');
        fclose(out[i]);
    }
    return failed;
}
