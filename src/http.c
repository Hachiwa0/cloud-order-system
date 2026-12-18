#include "common.h"
#include "db.h"
#include <signal.h>
#include <poll.h>
#include <errno.h>
#include <sys/wait.h>
#include <arpa/inet.h>

static void decode(char *out, size_t cap, const char *s) {
    while (*s && --cap) {
        if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hex[] = {s[1], s[2], 0};
            *out++ = (char)strtol(hex, NULL, 16);
            s += 3;
        } else {
            *out++ = *s == '+' ? ' ' : *s;
            ++s;
        }
    }
    *out = 0;
}

/* 在本次请求的缓冲上分割，解码后才写入固定大小的字段。 */
static void pairs(KV *kv, size_t count, char *text, const char *delimiter) {
    char *save = NULL;
    for (char *key = strtok_r(text, delimiter, &save); key && count; key = strtok_r(NULL, delimiter, &save)) {
        key += strspn(key, " \t");
        char *value = strchr(key, '=');
        if (value) *value++ = 0;
        decode(kv->key, sizeof kv->key, key);
        decode(kv->val, sizeof kv->val, value ? value : "");
        kv++;
        count--;
    }
}

static const char *lookup(const KV *pairs, size_t n, const char *key) {
    for (size_t i = 0; i < n; ++i) if (eq(pairs[i].key, key)) return pairs[i].val;
    return NULL;
}
#define GET(array, key) lookup(array, sizeof(array)/sizeof(KV), key)
const char *field(const Req *r, const char *key) {
    const char *v = GET(r->form, key);
    if (!v) v = GET(r->query, key);
    return v ? v : "";
}
const char *cookie(const Req *r, const char *key) {
    const char *v = GET(r->cookies, key);
    return v ? v : "";
}

/* 头和正文可能在同一包，也可能跨包；只在完整收到正文后交给业务层。 */
static int read_request(Req *r) {
    char buf[8192 + 16384 + 1], *end = NULL;
    size_t n = 0;
    while (!end) {
        if (n >= 8192) return 431;
        ssize_t got = recv(r->fd, buf + n, 8192 - n, 0);
        if (got <= 0) return -1;
        n += got;
        buf[n] = 0;
        end = strstr(buf, "\r\n\r\n");
    }
    *end = 0;
    char *body = end + 4, *save, *line = strtok_r(buf, "\r\n", &save);
    char url[8193];
    if (!line || sscanf(line, "%7s %8192s", r->method, url) != 2) return 400;
    r->post = eq(r->method, "POST");
    char *query = strchr(url, '?');
    if (query) {
        *query++ = 0;
        pairs(r->query, sizeof r->query / sizeof(KV), query, "&");
    }
    decode(r->path, sizeof r->path, url);
    long length = 0;
    while ((line = strtok_r(NULL, "\r\n", &save))) {
        if (!strncasecmp(line, "Content-Length:", 15)) length = strtol(line+15, NULL, 10);
        if (!strncasecmp(line, "Cookie:", 7)) pairs(r->cookies, sizeof r->cookies / sizeof(KV), line+7, ";");
    }
    if (length < 0) return 400;
    if (length >= 16384) return 413;
    size_t total = body - buf + length;
    while (n < total) {
        ssize_t got = recv(r->fd, buf + n, total - n, 0);
        if (got <= 0) return 400;
        n += got;
    }
    body[length] = 0;
    pairs(r->form, sizeof r->form / sizeof(KV), body, "&");
    return 0;
}

static void send_all(int fd, const char *p, size_t len) {
    while (len) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) return;
        p += n;
        len -= n;
    }
}

void reply(Req *r, int code, const char *type, const char *extra, const char *body, size_t len) {
    static const char *reason[] = {
        [200]="OK", [303]="See Other", [400]="Bad Request", [404]="Not Found",
        [405]="Method Not Allowed", [413]="Payload Too Large",
        [431]="Request Header Fields Too Large", [503]="Service Unavailable"
    };
    const char *headers = eq(type, "text/html")
        ? "X-Frame-Options: DENY\r\nX-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n" : "";
    char head[4096];
    int n = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nContent-Type: %s; charset=utf-8\r\n"
        "Content-Length: %zu\r\nX-Build: %s\r\n%s%sConnection: close\r\n\r\n", code, reason[code], type, len, BUILD_ID, headers, extra);
    if (n <= 0 || (size_t)n >= sizeof head) return;
    send_all(r->fd, head, n);
    if (body) send_all(r->fd, body, len);  /* 静态文件由调用方分块发送 */
}

void serve_static(Req *r) {
    static const struct { const char *ext, *type; } types[] = {
        {".css", "text/css"}, {".js", "application/javascript"}, {".svg", "image/svg+xml"},
        {".png", "image/png"}, {".ico", "image/x-icon"}, {".apk", "application/vnd.android.package-archive"}
    };
    char path[512], buf[16384];
    snprintf(path, sizeof path, "%s/%s", g_cfg.web_root, r->path + 8);
    const char *ext = strrchr(path, '.'), *mime = "application/octet-stream";
    for (size_t i = 0; ext && i < sizeof types / sizeof *types; i++)
        if (eq(ext, types[i].ext)) mime = types[i].type;
    FILE *file = fopen(path, "rb");
    long size;
    if (!file || fseek(file, 0, SEEK_END) || (size = ftell(file)) < 0) {
        if (file) fclose(file);
        reply(r, 404, "text/html", "", "404", 3);
        return;
    }
    rewind(file);
    reply(r, 200, mime, "Cache-Control: max-age=3600\r\n", NULL, size);
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, file))) send_all(r->fd, buf, n);
    fclose(file);
}

static void handle(Req *r, struct sockaddr_in client) {
    alarm(15);
    int code = read_request(r);
    if (!code) {
        dispatch(r);
        printf("[req] %s %s <- %s\n", r->method, r->path, inet_ntoa(client.sin_addr));
        free(r->body);
        db_close();
    } else if (code > 0) {
        char text[12];
        snprintf(text, sizeof text, "%d", code);
        reply(r, code, "text/html", "", text, strlen(text));
        /* 超限时先发出错误再排空来包，避免客户端只收到连接重置。 */
        shutdown(r->fd, SHUT_WR);
        struct pollfd p = {r->fd, POLLIN, 0};
        char sink[4096];
        for (int i = 0; i < 100 && poll(&p, 1, 100) > 0; i++)
            if (recv(r->fd, sink, sizeof sink, 0) <= 0) break;
    }
    close(r->fd);
    _exit(0);
}

static void wake(int sig) { (void)sig; }

void serve(void) {
    struct sigaction sa = { .sa_handler = wake };
    sigemptyset(&sa.sa_mask);
    sigaction(SIGCHLD, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    int server = socket(AF_INET, SOCK_STREAM, 0), one = 1, children = 0;
    struct sockaddr_in addr = { .sin_family=AF_INET, .sin_port=htons(g_cfg.port) };
    if (*g_cfg.bind && inet_pton(AF_INET, g_cfg.bind, &addr.sin_addr) != 1) exit(1);
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(server, (struct sockaddr *)&addr, sizeof addr) || listen(server, 64)) { perror("listen"); exit(1); }
    printf("[http] listening on %s:%d\n", inet_ntoa(addr.sin_addr), g_cfg.port);
    struct pollfd p = {server, POLLIN, 0};
    for (;;) {
        /* 信号只唤醒 poll，计数和日志都由主循环处理，避免在信号中重入 stdio。 */
        int status, pid;
        while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
            children--;
            if (status) fprintf(stderr, "[http] 子进程 %d 异常退出: %d\n", pid, status);
        }
        task_tick();
        int ready = poll(&p, 1, 1000);  /* 流量不应把 30 秒节拍重新推迟一整轮 */
        if (ready < 0 && errno != EINTR) { perror("poll"); exit(1); }
        if (ready <= 0) continue;
        struct sockaddr_in peer;
        socklen_t length = sizeof peer;
        int fd = accept(server, (struct sockaddr *)&peer, &length);
        if (fd < 0) continue;
        Req r = { .fd = fd };
        pid = children < 128 ? fork() : -1;
        if (!pid) { close(server); handle(&r, peer); }
        if (pid > 0) children++;
        else reply(&r, 503, "text/html", "", "503", 3);
        close(fd);
    }
}
