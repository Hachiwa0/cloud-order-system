/* biz_customer.c —— 顾客端页面
 * 流程对应参考系统: 网上预约=在线预订, 到院登记=到店登记, 缴费结算由前台完成 */
#include "common.h"
#include "biz.h"
#include "render.h"
#include "db.h"

#include <ctype.h>

/* ------------------------------------------------ 小工具 ------------------ */

/* URL 编码(轮转缓冲), 用于 ?msg= 中文提示 */
static const char *urlenc(const char *s)
{
    static char pool[4][1025];
    static int idx = 0;
    char *o = pool[idx];
    idx = (idx + 1) % 4;
    size_t j = 0;
    for (const char *p = s; *p && j + 4 < sizeof pool[0]; p++) {
        if (isalnum((unsigned char)*p) || strchr("-_.~", *p)) o[j++] = *p;
        else j += (size_t)sprintf(o + j, "%%%02X", (unsigned char)*p);
    }
    o[j] = '\0';
    return o;
}

/* 带提示跳转 */
static void goto_msg(int fd, const char *path, const char *msg)
{
    char loc[256];
    snprintf(loc, sizeof loc, "%s%s?msg=%s", g_cfg.base, path, urlenc(msg));
    redirect(fd, loc, NULL);
}

/* 校验并规范化时间输入: 支持 "YYYY-MM-DDTHH:MM" 与 "YYYY-MM-DD HH:MM:SS" */
static int valid_dt(const char *in, char *out, size_t n)
{
    int y, mo, d, h, mi, s = 0;
    char sep = ' ';
    if (sscanf(in, "%4d-%2d-%2d%c%2d:%2d:%2d", &y, &mo, &d, &sep, &h, &mi, &s) < 6)
        return 0;
    if (y < 2000 || y > 2100 || mo < 1 || mo > 12 || d < 1 || d > 31 ||
        h < 0 || h > 23 || mi < 0 || mi > 59)
        return 0;
    snprintf(out, n, "%04d-%02d-%02d %02d:%02d:00", y, mo, d, h, mi);
    return 1;
}

/* 商品下拉选项(含分区/价格/可用量), 供预订与现场登记表单复用 */
void sb_product_options(SB *b, int sel)
{
    MYSQL_RES *res = db_q(
        "SELECT p.product_id, p.name, p.spec, z.name, p.price, "
        "       COALESCE(SUM(s.qty - s.reserved), 0) "
        "FROM product p JOIN zone z ON z.zone_id = p.zone_id "
        "LEFT JOIN stock s ON s.product_id = p.product_id "
        "GROUP BY p.product_id, p.name, p.spec, z.name, p.price "
        "ORDER BY p.product_id");
    if (!res) return;
    for (MYSQL_ROW r = mysql_fetch_row(res); r; r = mysql_fetch_row(res)) {
        int id = atoi(r[0]);
        sb_addf(b, "<option value=%d%s>%s %s(%s) ¥%.2f 余%s件</option>",
                id, id == sel ? " selected" : "", h(r[1]), h(r[2]), h(r[3]),
                atof(r[4]), r[5] ? r[5] : "0");
    }
    mysql_free_result(res);
}

/* 启用库位下拉选项 */
void sb_slot_options(SB *b, int sel)
{
    MYSQL_RES *res = db_q("SELECT slot_id, code FROM slot WHERE active=1 ORDER BY code");
    if (!res) return;
    for (MYSQL_ROW r = mysql_fetch_row(res); r; r = mysql_fetch_row(res))
        sb_addf(b, "<option value=%s%s>%s</option>", r[0],
                atoi(r[0]) == sel ? " selected" : "", h(r[1]));
    mysql_free_result(res);
}

/* ================================================ 首页商品目录 ============ */
void pg_home(int fd, Req *r, Session *s)
{
    const char *kw   = q(r, "kw");
    long zone_id     = num_or(q(r, "zone"), 0);
    const char *B    = g_cfg.base;
    int is_customer  = strcmp(s->role, "customer") == 0;

    /* 预计到店时间默认 2 小时后(datetime-local 格式) */
    char dft_time[32];
    time_t t = time(NULL) + 7200;
    strftime(dft_time, sizeof dft_time, "%Y-%m-%dT%H:%M", localtime(&t));

    SB b; sb_init(&b);
    sb_addf(&b,
        "<div class=card><h2>在线预订</h2>"
        "<p>先预订锁库存,到店核验后取货,前台结算离店 —— 与门诊"
        "\"预约→登记→就诊→缴费\"流程一一对应。</p>"
        "<form method=get class=row>"
        "<input name=kw placeholder=搜索商品 value=\"%s\">"
        "<select name=zone><option value=0>全部分区</option>", h(kw));
    MYSQL_RES *zs = db_q("SELECT zone_id, name FROM zone ORDER BY zone_id");
    if (zs) {
        for (MYSQL_ROW z = mysql_fetch_row(zs); z; z = mysql_fetch_row(zs))
            sb_addf(&b, "<option value=%s%s>%s</option>", z[0],
                    zone_id == atoi(z[0]) ? " selected" : "", h(z[1]));
        mysql_free_result(zs);
    }
    sb_addf(&b, "</select><button>筛选</button></form></div><div class=card>");

    /* 商品目录 */
    char where[300] = "WHERE 1=1";
    if (kw[0])
        snprintf(where + strlen(where), sizeof where - strlen(where),
                 " AND p.name LIKE '%%%s%%'", esc(kw));
    if (zone_id > 0)
        snprintf(where + strlen(where), sizeof where - strlen(where),
                 " AND p.zone_id=%ld", zone_id);
    sb_addf(&b,
        "<table><tr><th>商品</th><th>分区</th><th>单价</th><th>可用</th><th width=340>操作</th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT p.product_id, p.name, p.spec, p.price, z.name, "
        "       COALESCE(SUM(s.qty - s.reserved), 0) "
        "FROM product p JOIN zone z ON z.zone_id = p.zone_id "
        "LEFT JOIN stock s ON s.product_id = p.product_id "
        "%s GROUP BY p.product_id, p.name, p.spec, p.price, z.name "
        "ORDER BY p.product_id", where);
    if (!res) {
        sb_addf(&b, "<tr><td colspan=5>查询失败:%s</td></tr>", h(db_err()));
    } else {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            long avail = num_or(row[5], 0);
            sb_addf(&b, "<tr><td><b>%s</b> <small>%s</small></td><td>%s</td>"
                        "<td>¥%.2f</td><td>%s</td>",
                    h(row[1]), h(row[2]), h(row[4]), atof(row[3]),
                    avail > 0 ? row[5] : "<b class=warn>缺货</b>");
            if (!is_customer) {
                sb_addf(&b, "<td><a href=\"%s/login\">登录后预订</a></td></tr>", B);
            } else if (avail <= 0) {
                sb_addf(&b, "<td class=muted>暂时缺货</td></tr>");
            } else {
                sb_addf(&b,
                    "<td><form method=post action=\"%s/reserve\" class=row>"
                    "<input type=hidden name=product_id value=%s>"
                    "<input name=qty type=number value=1 min=1 max=%s style=\"width:70px\">"
                    "<input name=expect_time type=datetime-local value=%s required>"
                    "<button>预订</button></form></td></tr>",
                    B, row[0], row[5], dft_time);
            }
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");
    page(fd, r, s, "商品目录", b.p);
    sb_free(&b);
}

/* ================================================ 注册 / 登录 / 退出 ====== */
void pg_reg(int fd, Req *r, Session *s)
{
    const char *B = g_cfg.base;
    if (fp(r, "name")[0]) {                                   /* POST 提交 */
        const char *name  = fp(r, "name");
        const char *phone = fp(r, "phone");
        const char *gender= fp(r, "gender");
        const char *idc   = fp(r, "id_card");
        const char *pwd   = fp(r, "password");
        if (!name[0] || !phone[0] || !idc[0] || strlen(pwd) < 6 || strlen(idc) != 18) {
            char loc[160];
            snprintf(loc, sizeof loc, "%s/reg?msg=%s", B,
                     urlenc("请完整填写(身份证18位,密码至少6位)"));
            redirect(fd, loc, NULL);
            return;
        }
        char *dup = db_one("SELECT customer_id FROM customer WHERE id_card='%s'", esc(idc));
        long long cid = (dup && dup[0]) ? 0
            : db_ins("INSERT INTO customer (name, phone, gender, id_card, pwd_hash) "
                     "VALUES ('%s','%s','%s','%s',%s)",
                     esc(name), esc(phone), esc(gender), esc(idc), pwd_sql(pwd));
        if (cid > 0) {
            sess_login(fd, "customer", (int)cid, name, "/my");
            return;
        }
        goto_msg(fd, "/reg", dup && dup[0] ? "该身份证已注册,请直接登录" : "注册失败,请重试");
        return;
    }

    SB b; sb_init(&b);
    sb_addf(&b,
        "<div class=\"card narrow\"><h2>顾客注册</h2>"
        "<form method=post><p><label>姓名</label><input name=name required></p>"
        "<p><label>手机号</label><input name=phone required></p>"
        "<p><label>性别</label><select name=gender><option>男</option>"
        "<option>女</option><option>其他</option></select></p>"
        "<p><label>身份证号</label><input name=id_card maxlength=18 required></p>"
        "<p><label>密码</label><input name=password type=password required></p>"
        "<button>注册并登录</button> <a href=\"%s/login\">已有账号去登录</a></form></div>", B);
    page(fd, r, s, "注册", b.p);
    sb_free(&b);
}

void pg_login(int fd, Req *r, Session *s)
{
    const char *B = g_cfg.base;
    if (fp(r, "account")[0]) {                                /* POST 提交 */
        const char *acc = fp(r, "account");
        const char *pwd = fp(r, "password");
        int as_staff    = strcmp(fp(r, "as"), "staff") == 0;

        if (as_staff) {
            MYSQL_RES *res = db_q(
                "SELECT staff_id, name, role FROM staff WHERE staff_id=%ld "
                "AND pwd_hash=%s AND work_status <> '离职'",
                num_or(acc, 0), pwd_sql(pwd));
            MYSQL_ROW row = res ? mysql_fetch_row(res) : NULL;
            if (row) {
                int    is_admin = strcmp(row[2], "admin") == 0;
                sess_login(fd, is_admin ? "admin" : "clerk",
                           atoi(row[0]), row[1], is_admin ? "/admin" : "/clerk");
                mysql_free_result(res);
                return;
            }
            if (res) mysql_free_result(res);
            goto_msg(fd, "/login", "工号或密码错误,或账号已离职");
            return;
        }

        MYSQL_RES *res = db_q(
            "SELECT customer_id, name FROM customer "
            "WHERE (id_card='%s' OR phone='%s') AND pwd_hash=%s",
            esc(acc), esc(acc), pwd_sql(pwd));
        MYSQL_ROW row = res ? mysql_fetch_row(res) : NULL;
        if (row) {
            sess_login(fd, "customer", atoi(row[0]), row[1], "/my");
            mysql_free_result(res);
            return;
        }
        if (res) mysql_free_result(res);
        goto_msg(fd, "/login", "账号或密码错误");
        return;
    }

    SB b; sb_init(&b);
    sb_addf(&b,
        "<div class=\"card narrow\"><h2>登录</h2>"
        "<form method=post>"
        "<p><label>身份</label>"
        "<label><input type=radio name=as value=customer checked>顾客</label> "
        "<label><input type=radio name=as value=staff>员工(工号)</label></p>"
        "<p><label>账号</label><input name=account required></p>"
        "<p><label>密码</label><input name=password type=password required></p>"
        "<button>登录</button> <a href=\"%s/reg\">没有账号去注册</a></form>"
        "<p class=muted>演示账号:顾客 110101199001011234/123456;"
        "店员 工号2/clerk123;管理员 工号1/admin123</p></div>", B);
    page(fd, r, s, "登录", b.p);
    sb_free(&b);
}

void pg_logout(int fd, Req *r, Session *s)
{
    (void)s;
    sess_logout(fd, r);
}

/* ================================================ 提交预订 ================ */
void pg_reserve(int fd, Req *r, Session *s)
{
    if (strcmp(s->role, "customer") != 0) { goto_msg(fd, "/login", "请先以顾客身份登录"); return; }
    long product_id = num_or(fp(r, "product_id"), 0);
    long qty        = num_or(fp(r, "qty"), 0);
    char dt[32];
    if (product_id <= 0 || qty < 1 || qty > 999 || !valid_dt(fp(r, "expect_time"), dt, sizeof dt)) {
        goto_msg(fd, "/", "参数不完整,请重新填写");
        return;
    }
    db_tx_begin();
    int sid = stock_pick((int)product_id, (int)qty);
    if (sid < 0 || !stock_reserve(sid, (int)qty)) {
        db_tx_rollback();
        goto_msg(fd, "/", "库存不足,预订失败");
        return;
    }
    long long rid = db_ins(
        "INSERT INTO reservation (customer_id, product_id, slot_id, qty, expect_time) "
        "VALUES (%d, %ld, (SELECT slot_id FROM stock WHERE stock_id=%d), %ld, '%s')",
        s->ref_id, product_id, sid, qty, dt);
    if (rid <= 0) {
        db_tx_rollback();
        goto_msg(fd, "/", "预订失败,请重试");
        return;
    }
    db_tx_commit();
    goto_msg(fd, "/my", "预订成功,库存已预留,请按时到店");
}

/* ================================================ 我的预订与提货单 ======== */
void pg_my(int fd, Req *r, Session *s)
{
    if (strcmp(s->role, "customer") != 0) { goto_msg(fd, "/login", "请先以顾客身份登录"); return; }
    const char *B = g_cfg.base;
    SB b; sb_init(&b);

    /* 预订记录 */
    sb_addf(&b, "<div class=card><h2>我的预订</h2><table>"
                "<tr><th>单号</th><th>商品</th><th>数量</th><th>预占库位</th>"
                "<th>预计到店</th><th>状态</th><th>操作</th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT v.reservation_id, p.name, v.qty, k.code, v.expect_time, v.status "
        "FROM reservation v JOIN product p ON p.product_id = v.product_id "
        "LEFT JOIN slot k ON k.slot_id = v.slot_id "
        "WHERE v.customer_id=%d ORDER BY v.reservation_id DESC LIMIT 50", s->ref_id);
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            int active = strcmp(row[5], "预订中") == 0;
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                        "<td>%s</td><td>%s</td><td>",
                    row[0], h(row[1]), row[2], row[3] ? row[3] : "-", row[4],
                    active ? "<b class=ok>预订中</b>" : row[5]);
            if (active)
                sb_addf(&b, "<form method=post action=\"%s/cancel\" class=row>"
                            "<input type=hidden name=rid value=%s>"
                            "<button class=del>取消</button></form>", B, row[0]);
            else sb_addf(&b, "-");
            sb_addf(&b, "</td></tr>");
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");

    /* 提货单记录 */
    sb_addf(&b, "<div class=card><h2>我的提货单</h2><table>"
                "<tr><th>单号</th><th>商品</th><th>数量</th><th>取货台</th>"
                "<th>单价</th><th>金额</th><th>状态</th></tr>");
    res = db_q(
        "SELECT w.visit_id, p.name, w.qty, k.code, w.unit_price, w.amount, w.status "
        "FROM visit w JOIN product p ON p.product_id = w.product_id "
        "LEFT JOIN slot k ON k.slot_id = w.slot_id "
        "WHERE w.customer_id=%d ORDER BY w.visit_id DESC LIMIT 50", s->ref_id);
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                        "<td>¥%.2f</td><td>¥%.2f</td><td>%s</td></tr>",
                    row[0], h(row[1]), row[2], row[3] ? row[3] : "-",
                    atof(row[4]), atof(row[5]),
                    strcmp(row[6], "已结算") == 0 ? "已结算 ✓" : row[6]);
        mysql_free_result(res);
    }
    sb_addf(&b, "</table><p><a class=btn href=\"%s/\">继续选购</a> "
                "<a class=btn href=\"%s/arrive\">到店登记</a></p></div>", B, B);
    page(fd, r, s, "我的订单", b.p);
    sb_free(&b);
}

/* ================================================ 取消预订 ================ */
void pg_cancel(int fd, Req *r, Session *s)
{
    if (strcmp(s->role, "customer") != 0) { goto_msg(fd, "/login", "请先登录"); return; }
    long rid = num_or(fp(r, "rid"), 0);
    db_tx_begin();
    MYSQL_RES *res = db_q(
        "SELECT product_id, slot_id, qty FROM reservation "
        "WHERE reservation_id=%ld AND customer_id=%d AND status='预订中' FOR UPDATE",
        rid, s->ref_id);
    MYSQL_ROW row = res ? mysql_fetch_row(res) : NULL;
    if (!row) {
        if (res) mysql_free_result(res);
        db_tx_rollback();
        goto_msg(fd, "/my", "预订不存在或状态不允许取消");
        return;
    }
    int pid = atoi(row[0]), slt = row[1] ? atoi(row[1]) : 0, qty = atoi(row[2]);
    mysql_free_result(res);
    if (slt > 0) {
        int sid = stock_id_of(pid, slt);
        if (sid > 0 && !stock_release(sid, qty)) {
            db_tx_rollback();
            goto_msg(fd, "/my", "释放预留失败,请联系店员");
            return;
        }
    }
    db_x("UPDATE reservation SET status='已取消' WHERE reservation_id=%ld", rid);
    db_tx_commit();
    goto_msg(fd, "/my", "已取消,预留库存已释放");
}

/* ================================================ 到店登记(现场提货) ===== */
void pg_arrive(int fd, Req *r, Session *s)
{
    if (strcmp(s->role, "customer") != 0) { goto_msg(fd, "/login", "请先以顾客身份登录"); return; }
    const char *B = g_cfg.base;
    if (fp(r, "product_id")[0]) {                             /* POST */
        long product_id = num_or(fp(r, "product_id"), 0);
        long qty        = num_or(fp(r, "qty"), 0);
        if (product_id <= 0 || qty < 1 || qty > 999) {
            goto_msg(fd, "/arrive", "请正确填写商品与数量");
            return;
        }
        char err[128];
        long long vid = visit_create(s->ref_id, (int)product_id, (int)qty, 0, 0,
                                     err, sizeof err);
        if (vid > 0) goto_msg(fd, "/my", "登记成功,请前往取货台取货,再到前台结算");
        else goto_msg(fd, "/arrive", err);
        return;
    }

    SB b; sb_init(&b);
    sb_addf(&b,
        "<div class=\"card narrow\"><h2>到店登记(未预订直接购买)</h2>"
        "<p class=muted>登记人:%s(以账号档案为准)。到店后自动按可用库存分配取货台。</p>"
        "<form method=post>"
        "<p><label>商品</label><select name=product_id>", h(s->name));
    sb_product_options(&b, 0);
    sb_addf(&b, "</select></p>"
        "<p><label>数量</label><input name=qty type=number value=1 min=1 max=999></p>"
        "<button>登记提货单</button> <a href=\"%s/my\">返回我的订单</a></form></div>", B);
    page(fd, r, s, "到店登记", b.p);
    sb_free(&b);
}
