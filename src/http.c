/* http.c —— 极简 HTTP 服务实现
 * 只做正确性所需的最少事情:
 *   解析请求行 → 头部(取 Content-Length/Cookie) → 请求体;
 *   拆查询串与表单为 KV 数组; URL 解码(+ 与 %xx);
 *   子进程 alarm(15) 兜底防慢连接;
 *   协议级拒绝回真实状态码(头部超限 431 / 请求体超限 413);
 *   主进程并发子进程上限 MAX_CHILDREN(超限回 503, 防连接风暴)。 */
#include "common.h"
#include "http.h"
#include "db.h"

#include <signal.h>
#include <errno.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <ctype.h>

/* ------------------------------------------------ 小工具 ------------------ */
static void die(const char *msg) { perror(msg); exit(1); }

/* URL 解码: in 原地解码进 out(不超过 outn-1 字节) */
static void url_decode(const char *in, char *out, size_t outn)
{
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < outn; i++) {
        if (in[i] == '+') out[o++] = ' ';
        else if (in[i] == '%' && isxdigit((unsigned char)in[i+1]) &&
                 isxdigit((unsigned char)in[i+2])) {
            char hex[3] = { in[i+1], in[i+2], 0 };
            out[o++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else out[o++] = in[i];
    }
    out[o] = '\0';
}

static void kv_push(KV *arr, int *n, int max, const char *pair)
{
    if (*n >= max) return;
    char *eq = strchr(pair, '=');
    char key[40], val[256];
    if (eq) {
        snprintf(key, sizeof key, "%.*s", (int)(eq - pair), pair);
        url_decode(eq + 1, val, sizeof val);
    } else {
        snprintf(key, sizeof key, "%s", pair);
        val[0] = '\0';
    }
    url_decode(key, arr[*n].key, sizeof arr[*n].key);
    snprintf(arr[*n].val, sizeof arr[*n].val, "%s", val);
    (*n)++;
}

/* 把 "k1=v1&k2=v2" 拆进 KV 数组 */
static void parse_pairs(KV *arr, int *n, int max, const char *src)
{
    const char *p = src;
    while (*p) {
        const char *amp = strchr(p, '&');
        char pair[512];
        snprintf(pair, sizeof pair, "%.*s", amp ? (int)(amp - p) : (int)strlen(p), p);
        if (pair[0]) kv_push(arr, n, max, pair);
        if (!amp) break;
        p = amp + 1;
    }
}

/* ------------------------------------------------ 取参 -------------------- */
static const char *kv_get(const KV *arr, int n, const char *key)
{
    for (int i = 0; i < n; i++)
        if (strcmp(arr[i].key, key) == 0) return arr[i].val;
    return "";
}

const char *q (const Req *r, const char *k) { return kv_get(r->q, r->nq, k); }
const char *f (const Req *r, const char *k) { return kv_get(r->f, r->nf, k); }
const char *fp(const Req *r, const char *k) { const char *v = f(r, k); return v[0] ? v : q(r, k); }
const char *ck(const Req *r, const char *k)
{
    for (int i = 0; i < r->nc; i++)
        if (strcmp(r->c[i].key, k) == 0) return r->c[i].val;
    return "";
}

/* ------------------------------------------------ 请求解析 ---------------- */
/* 读到 \r\n\r\n 为止(头部), 再按 Content-Length 读 body。
 * 返回: 0 成功; -1 连接/格式错误(静默断开); 1 头部超限(回 431); 2 请求体超限(回 413) */
static int read_request(int fd, Req *r)
{
    memset(r, 0, sizeof *r);
    static char buf[32768];              /* 头+体整体缓冲(子进程内单请求, 静态即可) */
    size_t got = 0, head_end = 0;

    /* 1) 分块读取, 直到出现 "\r\n\r\n" 头部结束边界 */
    while (got < sizeof buf - 1) {
        ssize_t n = recv(fd, buf + got, sizeof buf - 1 - got, 0);
        if (n <= 0) return -1;
        size_t old = got;
        got += (size_t)n;
        for (size_t i = old > 3 ? old - 3 : 0; i + 4 <= got; i++) {
            if (memcmp(buf + i, "\r\n\r\n", 4) == 0) { head_end = i + 4; break; }
        }
        if (head_end) break;
    }
    if (!head_end) return 1;             /* 32KB 仍没读到头边界: 头部超限 */

    /* 2) 头部区另拷一份做行解析(不破坏 buf 里的请求体) */
    char head[8192];
    if (head_end - 2 >= sizeof head) return 1;   /* 头部超过 8KB: 超限 */
    size_t hl = head_end - 2;                /* 去掉结尾的 \r\n, 留行结构给 strtok */
    memcpy(head, buf, hl);
    head[hl] = '\0';

    /* 3) 请求行: METHOD SP PATH SP HTTP/x.x */
    char rawpath[600] = "";
    if (sscanf(head, "%7s %599s", r->method, rawpath) != 2) return -1;
    char *qm = strchr(rawpath, '?');
    if (qm) { parse_pairs(r->q, &r->nq, 16, qm + 1); *qm = '\0'; }
    url_decode(rawpath, r->path, sizeof r->path);

    /* 4) 头部: Content-Length 与 Cookie */
    long content_len = 0;
    for (char *line = strtok(head, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        if (strncasecmp(line, "Content-Length:", 15) == 0)
            content_len = atol(line + 15);
        else if (strncasecmp(line, "Cookie:", 7) == 0) {
            char *p = line + 7;
            while (*p == ' ') p++;
            char *seg, *save = NULL;
            for (seg = strtok_r(p, ";", &save); seg; seg = strtok_r(NULL, ";", &save)) {
                while (*seg == ' ') seg++;
                char pair[300];
                snprintf(pair, sizeof pair, "%s", seg);
                kv_push(r->c, &r->nc, 8, pair);
            }
        }
    }

    /* 5) 请求体: buf 里已带的部分 + 继续读满 Content-Length(超限直接拒绝) */
    if (content_len > 0) {
        if (content_len > (long)sizeof r->body - 1) return 2;
        size_t have = got - head_end;
        if (have > (size_t)content_len) have = (size_t)content_len;
        memcpy(r->body, buf + head_end, have);
        size_t n = have;
        while (n < (size_t)content_len) {
            ssize_t k = recv(fd, r->body + n, content_len - n, 0);
            if (k <= 0) break;
            n += (size_t)k;
        }
        r->body[n] = '\0';
        parse_pairs(r->f, &r->nf, 24, r->body);
    }
    return 0;
}

/* ------------------------------------------------ 响应 -------------------- */
static void send_all(int fd, const char *buf, size_t len)
{
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (n <= 0) return;
        off += (size_t)n;
    }
}

static void resp_raw(int fd, int code, const char *ctype,
                     const char *extra_hdr, const char *body, size_t blen)
{
    const char *brief = "Error";
    switch (code) {
    case 200: brief = "OK"; break;
    case 303: brief = "See Other"; break;
    case 404: brief = "Not Found"; break;
    case 405: brief = "Method Not Allowed"; break;
    case 413: brief = "Payload Too Large"; break;
    case 431: brief = "Request Header Fields Too Large"; break;
    case 503: brief = "Service Unavailable"; break;
    }
    /* 每个响应都带构建指纹(部署后用于断言"线上跑的就是新二进制");
       HTML 响应附带基础安全头; 静态资源走缓存 */
    char build_hdr[64];
    snprintf(build_hdr, sizeof build_hdr, "X-Build: %s\r\n", BUILD_ID);
    const char *security = strncmp(ctype, "text/html", 9) == 0
        ? "X-Frame-Options: DENY\r\n"
          "X-Content-Type-Options: nosniff\r\n"
          "Cache-Control: no-store\r\n"
        : "";
    char hdr[704];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s; charset=utf-8\r\n"
        "Content-Length: %zu\r\n"
        "%s%s%s"
        "Connection: close\r\n\r\n",
        code, brief, ctype, blen, build_hdr, security, extra_hdr ? extra_hdr : "");
    send_all(fd, hdr, (size_t)hn);
    if (body && blen) send_all(fd, body, blen);
}

void resp_html(int fd, const char *body) { resp_raw(fd, 200, "text/html", NULL, body, strlen(body)); }
void resp_text(int fd, const char *body) { resp_raw(fd, 200, "text/plain", NULL, body, strlen(body)); }

void resp_err(int fd, int code, const char *brief, const char *body)
{
    resp_raw(fd, code, "text/html", NULL, body, strlen(body));
    (void)brief;                          /* 状态短语由 resp_raw 内置映射 */
}

/* 405: 变更型路由只接受 POST, GET 直达一律拒绝(封 GET 变更与跨站链接 CSRF) */
void resp_405(int fd)
{
    static const char body[] =
        "<div class=card><h2>405</h2><p>该操作仅接受 POST 提交</p></div>";
    resp_raw(fd, 405, "text/html", "Allow: POST\r\n", body, sizeof body - 1);
}

void redirect(int fd, const char *loc, const char *cookie_line)
{
    /* 标准 Location 头(客户端跳转) + meta refresh 兜底(极端客户端) */
    char extra[512] = "";
    snprintf(extra, sizeof extra, "Location: %s\r\n", loc);
    if (cookie_line && cookie_line[0])
        snprintf(extra + strlen(extra), sizeof extra - strlen(extra),
                 "Set-Cookie: %s\r\n", cookie_line);
    char body[128];
    snprintf(body, sizeof body, "<meta http-equiv=refresh content=\"0;url=%s\">", loc);
    resp_raw(fd, 303, "text/html", extra, body, strlen(body));
}

/* ------------------------------------------------ 静态文件 ---------------- */
void serve_static(int fd, const char *fs_path, const char *url_ext)
{
    FILE *fp = fopen(fs_path, "rb");
    if (!fp) { resp_err(fd, 404, "Not Found", "404"); return; }
    static char buf[1 << 20];
    size_t n = fread(buf, 1, sizeof buf, fp);
    fclose(fp);
    const char *mime = "application/octet-stream";
    if      (strstr(url_ext, ".css"))  mime = "text/css";
    else if (strstr(url_ext, ".js"))   mime = "application/javascript";
    else if (strstr(url_ext, ".png"))  mime = "image/png";
    else if (strstr(url_ext, ".svg"))  mime = "image/svg+xml";
    else if (strstr(url_ext, ".ico"))  mime = "image/x-icon";
    else if (strstr(url_ext, ".apk"))  mime = "application/vnd.android.package-archive";
    resp_raw(fd, 200, mime, "Cache-Control: max-age=3600\r\n", buf, n);
}

/* ------------------------------------------------ 连接处理 ---------------- */
static char g_remote[48];                /* fork 前由 accept 循环填好, 子进程只读 */

/* 早期拒绝后先排空再关: 客户端可能仍在发送剩余请求体, 直接 close 会触发
 * RST 把我们刚发出的错误响应一并丢弃(客户端表现为"连接被重置"而非 431/413) */
static void drain_then_close(int fd)
{
    shutdown(fd, SHUT_WR);
    char sink[4096];
    struct pollfd pf = { fd, POLLIN, 0 };
    for (int i = 0; i < 100 && poll(&pf, 1, 100) == 1; i++)
        if (recv(fd, sink, sizeof sink, 0) <= 0) break;
    close(fd);
}

static void child_handler(int fd, void (*handler)(int, const Req *))
{
    Req r;
    db_reset();                        /* 关键: 丢弃 fork 继承的连接, 自己重开 */
    int rc = read_request(fd, &r);
    if (rc != 0) {
        /* 协议级拒绝要回正确状态码, 不允许静默断链 */
        if (rc == 1) resp_err(fd, 431, NULL, "<h1>431</h1>");
        else if (rc == 2) resp_err(fd, 413, NULL, "<h1>413</h1>");
        drain_then_close(fd);
        _exit(0);
    }
    snprintf(r.remote, sizeof r.remote, "%s", g_remote);   /* 读完后补来源 IP */
    handler(fd, &r);
    printf("[req] %s %s <- %s\n", r.method, r.path, r.remote);
    close(fd);
    db_close();
    _exit(0);
}

/* ------------------------------------------------ 服务循环 ---------------- */
#define MAX_CHILDREN 128               /* 并发子进程上限: 防连接风暴打爆进程表 */
static volatile sig_atomic_t g_children = 0;

/* SIGCHLD 回收器: 每次唤醒把已退出的子进程全部收割并递减计数;
 * 异常退出(被信号杀死/非零退出码)留痕, 便于定位崩溃类故障 */
static void reaper(int sig)
{
    (void)sig;
    int st;
    pid_t pid;
    while ((pid = waitpid(-1, &st, WNOHANG)) > 0) {
        if (g_children > 0) g_children--;
        if (WIFSIGNALED(st))
            fprintf(stderr, "[http] 子进程 %d 被信号 %d 终止\n", pid, WTERMSIG(st));
        else if (WIFEXITED(st) && WEXITSTATUS(st) != 0)
            fprintf(stderr, "[http] 子进程 %d 退出码 %d\n", pid, WEXITSTATUS(st));
    }
}

void http_serve(int port, void (*handler)(int fd, const Req *r),
                void (*on_idle)(void))
{
    struct sigaction sa = {0};
    sa.sa_handler = reaper;             /* 回收 + 计数, 支持并发上限 */
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;           /* 自动重启被 SIGCHLD 打断的 accept */
    sigaction(SIGCHLD, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) die("socket");
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((unsigned short)port);
    if (bind(srv, (struct sockaddr *)&addr, sizeof addr) < 0) die("bind");
    if (listen(srv, 64) < 0) die("listen");
    printf("[http] listening on 0.0.0.0:%d\n", port);
    fflush(stdout);

    for (;;) {
        /* select 30 秒超时: 空闲时醒来跑任务节拍, 有连接立即处理 */
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(srv, &rfds);
        struct timeval tv = { 30, 0 };
        int r = select(srv + 1, &rfds, NULL, NULL, &tv);
        if (r < 0) {
            if (errno == EINTR) continue;
            die("select");
        }
        if (r == 0) {
            if (on_idle) on_idle();      /* 空闲节拍(定时任务) */
            continue;
        }

        struct sockaddr_in cli;
        socklen_t cl = sizeof cli;
        int cfd = accept(srv, (struct sockaddr *)&cli, &cl);
        if (cfd < 0) continue;
        char ip[INET_ADDRSTRLEN] = "-";
        inet_ntop(AF_INET, &cli.sin_addr, ip, sizeof ip);
        snprintf(g_remote, sizeof g_remote, "%s", ip);
        /* 并发上限: 超过则快速回 503 并断开, 不再 fork */
        if (g_children >= MAX_CHILDREN) {
            resp_err(cfd, 503, NULL, "<h1>503</h1><p>系统繁忙,请稍后再试</p>");
            close(cfd);
            continue;
        }
        if (on_idle) on_idle();          /* 有流量时也顺带推进节拍 */
        pid_t pid = fork();
        if (pid == 0) {                   /* 子进程: 处理单个请求 */
            close(srv);
            alarm(15);                    /* 兜底: 防止异常连接长期占用 */
            signal(SIGALRM, SIG_DFL);
            child_handler(cfd, handler);
        }
        if (pid > 0) g_children++;
        close(cfd);
    }
}
