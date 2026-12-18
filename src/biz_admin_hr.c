/* biz_admin_hr.c —— 管理后台: 员工与排班
 * 修复记录(重构轮):
 *  - ad_staff 的"编辑保存"原是第二个同为 method==POST 的分支, 永不可达:
 *    编辑表单提交实际落入"新增"分支, 生成姓名为空、默认密码的垃圾账号。
 *    现以隐藏域 action=edit/add 显式分发。
 *  - ad_shifts 的"取消排班"同因不可达, 现以 action=cancel/add 分发。 */
#include "common.h"
#include "biz.h"
#include "render.h"
#include "form.h"
#include "db.h"

/* ================================================ 员工管理 =============== */
void ad_staff(int fd, Req *r, Session *s)
{
    const char *B = g_cfg.base;
    long edit_id = num_or(q(r, "edit"), 0);

    if (strcmp(r->method, "POST") == 0) {
        const char *action = fp(r, "action");

        if (strcmp(action, "edit") == 0) {                               /* POST 修改 */
            long id = num_or(fp(r, "edit_id"), 0);
            const char *phone = fp(r, "phone");
            const char *pwd = fp(r, "password");
            if (id <= 0 || !form_digits(phone)) {
                goto_msg(fd, "/ad_staff", "参数不合法(电话须为数字)");
                return;
            }
            int ok = db_x(
                "UPDATE staff SET phone='%s', title='%s', work_status='%s', "
                "schedule_perm=%d, role='%s' WHERE staff_id=%ld",
                esc(phone), esc(fp(r, "title")), esc(fp(r, "work_status")),
                strcmp(fp(r, "perm"), "1") == 0,
                strcmp(fp(r, "role"), "admin") == 0 ? "admin" : "clerk", id) >= 0;
            if (ok && pwd[0]) {
                if (strlen(pwd) < 6) {
                    goto_msg(fd, "/ad_staff", "新密码至少 6 位");
                    return;
                }
                db_x("UPDATE staff SET pwd_hash=%s WHERE staff_id=%ld", pwd_sql(pwd), id);
            }
            goto_msg(fd, "/ad_staff", ok ? "员工信息已更新" : "更新失败");
            return;
        }

        if (strcmp(action, "add") == 0) {                                /* POST 新增 */
            const char *name = fp(r, "new_name");
            const char *phone = fp(r, "phone");
            const char *pwd = fp(r, "password");
            long zone_id = num_or(fp(r, "zone_id"), 0);
            if (!name[0] || !form_digits(phone)) {
                goto_msg(fd, "/ad_staff", "参数不合法(姓名必填,电话须为数字)");
                return;
            }
            if (pwd[0] && strlen(pwd) < 6) {
                goto_msg(fd, "/ad_staff", "密码至少 6 位(留空默认123456)");
                return;
            }
            char zv[24] = "NULL";                                 /* 分区可为空 */
            if (zone_id > 0) snprintf(zv, sizeof zv, "%ld", zone_id);
            long long sid = db_ins(
                "INSERT INTO staff (name, role, zone_id, title, phone, work_status, "
                "schedule_perm, pwd_hash) VALUES ('%s','%s',%s,'%s','%s','在岗',%d,%s)",
                esc(name),
                strcmp(fp(r, "role"), "admin") == 0 ? "admin" : "clerk",
                zv,
                esc(fp(r, "title")), esc(phone),
                strcmp(fp(r, "perm"), "1") == 0,
                pwd_sql(pwd[0] ? pwd : "123456"));
            goto_msg(fd, "/ad_staff", sid > 0 ? "员工已新增" : "新增失败");
            return;
        }

        goto_msg(fd, "/ad_staff", "未知操作");
        return;
    }

    SB b; sb_init(&b);
    admin_subnav(&b);
    sb_addf(&b, "<div class=card><h2>员工信息</h2><table>"
                "<tr><th>工号</th><th>姓名</th><th>岗位</th><th>分区</th><th>职级</th>"
                "<th>电话</th><th>状态</th><th>排班权限</th><th>操作</th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT s.staff_id, s.name, s.role, IFNULL(z.name,'-'), s.title, s.phone, "
        "       s.work_status, s.schedule_perm, s.staff_id "
        "FROM staff s LEFT JOIN zone z ON z.zone_id=s.zone_id ORDER BY s.staff_id");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                        "<td>%s</td><td>%s</td><td>%s</td>"
                        "<td><a href=\"%s/ad_staff?edit=%s\">改</a></td></tr>",
                    row[0], h(row[1]), strcmp(row[2], "admin") == 0 ? "管理员" : "店员",
                    h(row[3]), h(row[4]), h(row[5]),
                    strcmp(row[6], "在岗") == 0 ? "在岗" : row[6],
                    atoi(row[7]) ? "有" : "-", B, row[8]);
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");

    if (edit_id > 0) {                                        /* 编辑表单 */
        MYSQL_RES *es = db_q(
            "SELECT name, phone, title, work_status, schedule_perm, role "
            "FROM staff WHERE staff_id=%ld", edit_id);
        MYSQL_ROW er = es ? mysql_fetch_row(es) : NULL;
        if (er) {
            sb_addf(&b, "<div class=\"card narrow\"><h2>修改员工:%s(工号%ld)</h2>"
                "<form method=post><input type=hidden name=action value=edit>"
                "<input type=hidden name=edit_id value=%ld>"
                "<p><label>电话</label><input name=phone value=\"%s\">"
                "<label>职级</label><input name=title value=\"%s\"></p>"
                "<p><label>状态</label><select name=work_status>", h(er[0]), edit_id,
                edit_id, h(er[1]), h(er[2]));
            const char *stas[] = { "在岗", "休假", "离职" };
            for (int i = 0; i < 3; i++)
                sb_addf(&b, "<option%s>%s</option>",
                        strcmp(er[3], stas[i]) == 0 ? " selected" : "", stas[i]);
            sb_addf(&b, "</select><label>岗位</label><select name=role>"
                "<option value=clerk%s>店员</option><option value=admin%s>管理员</option></select>"
                "<label>排班权限</label><select name=perm>"
                "<option value=1%s>有</option><option value=0%s>无</option></select></p>"
                "<p><label>新密码</label><input name=password type=password placeholder=留空不修改></p>"
                "<button>保存</button></form></div>",
                strcmp(er[5], "clerk") == 0 ? " selected" : "",
                strcmp(er[5], "admin") == 0 ? " selected" : "",
                atoi(er[4]) ? " selected" : "", atoi(er[4]) ? "" : " selected");
        }
        if (es) mysql_free_result(es);
    }

    /* 新增表单 */
    sb_addf(&b, "<div class=\"card narrow\"><h2>新增员工</h2>"
        "<form method=post><input type=hidden name=action value=add>"
        "<p><label>姓名</label><input name=new_name required>"
        "<label>岗位</label><select name=role><option value=clerk>店员</option>"
        "<option value=admin>管理员</option></select></p>"
        "<p><label>分区</label><select name=zone_id><option value=0>-</option>");
    sb_zone_options(&b, 0);
    sb_addf(&b, "</select><label>职级</label><input name=title value=店员></p>"
        "<p><label>电话</label><input name=phone>"
        "<label>排班权限</label><select name=perm><option value=1>有</option>"
        "<option value=0 selected>无</option></select></p>"
        "<p><label>密码</label><input name=password placeholder=默认123456></p>"
        "<button>新增</button></form></div>");
    page(fd, r, s, "员工管理", b.p);
    sb_free(&b);
}

/* ================================================ 排班管理 =============== */
void ad_shifts(int fd, Req *r, Session *s)
{
    (void)s;
    const char *day = fp(r, "date")[0] ? fp(r, "date") : q(r, "date");

    if (strcmp(r->method, "POST") == 0) {
        const char *action = fp(r, "action");

        if (strcmp(action, "cancel") == 0) {                             /* POST 取消 */
            long sid = num_or(fp(r, "shift_id"), 0);
            if (sid <= 0) { goto_msg(fd, "/ad_shifts", "排班参数不合法"); return; }
            db_x("UPDATE shift SET status='已取消' WHERE shift_id=%ld "
                 "AND status='已排'", sid);
            goto_msg(fd, "/ad_shifts", "已取消该排班");
            return;
        }

        if (strcmp(action, "add") == 0) {                                /* POST 排班 */
            long staff_id = num_or(fp(r, "staff_id"), 0);
            long slot_id = num_or(fp(r, "slot_id"), 0);
            const char *d = fp(r, "date");
            const char *period = strcmp(fp(r, "period"), "晚班") == 0 ? "晚班" : "早班";
            if (staff_id > 0 && slot_id > 0 && form_date_ymd(d)) {
                long long shid = db_ins(
                    "INSERT INTO shift (staff_id, slot_id, work_date, period) "
                    "VALUES (%ld,%ld,'%s','%s')", staff_id, slot_id, esc(d), period);
                goto_msg(fd, "/ad_shifts", shid > 0 ? "排班成功" :
                         "排班失败(同一人同一库位同时段重复?)");
                return;
            }
            goto_msg(fd, "/ad_shifts", "排班参数不完整(日期须为YYYY-MM-DD)");
            return;
        }

        goto_msg(fd, "/ad_shifts", "未知操作");
        return;
    }

    if (!day[0]) day = "";
    char dflt[32];
    if (!day[0]) {
        time_t t = time(NULL);
        strftime(dflt, sizeof dflt, "%Y-%m-%d", localtime(&t));
        day = dflt;
    }

    SB b; sb_init(&b);
    admin_subnav(&b);
    sb_addf(&b, "<div class=card><h2>排班表</h2>"
        "<form method=get class=row>"
        "<input type=date name=date value=\"%s\"><button>查看</button></form>", h(day));
    sb_addf(&b, "<table><tr><th>员工</th><th>库位</th><th>日期</th><th>班次</th><th>状态</th><th></th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT h.shift_id, s.name, k.code, h.work_date, h.period, h.status "
        "FROM shift h JOIN staff s ON s.staff_id=h.staff_id "
        "JOIN slot k ON k.slot_id=h.slot_id "
        "WHERE h.work_date='%s' ORDER BY h.period, k.code", esc(day));
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>",
                    h(row[1]), h(row[2]), row[3], row[4], row[5]);
            if (strcmp(row[5], "已排") == 0)
                sb_addf(&b, "<form method=post class=row>"
                            "<input type=hidden name=action value=cancel>"
                            "<input type=hidden name=shift_id value=%s>"
                            "<button class=del>取消</button></form>", row[0]);
            sb_addf(&b, "</td></tr>");
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div><div class=\"card narrow\"><h2>新增排班</h2>"
        "<form method=post><input type=hidden name=action value=add>"
        "<p><label>员工</label><select name=staff_id>");
    MYSQL_RES *ss = db_q("SELECT staff_id, name, role FROM staff "
                         "WHERE work_status <> '离职' ORDER BY staff_id");
    if (ss) {
        for (MYSQL_ROW sr = mysql_fetch_row(ss); sr; sr = mysql_fetch_row(ss))
            sb_addf(&b, "<option value=%s>%s(%s)</option>", sr[0], h(sr[1]),
                    strcmp(sr[2], "admin") == 0 ? "管理员" : "店员");
        mysql_free_result(ss);
    }
    sb_addf(&b, "</select><label>库位</label><select name=slot_id>");
    sb_slot_options(&b, 0);
    sb_addf(&b, "</select></p><p><label>日期</label>"
        "<input type=date name=date value=\"%s\">"
        "<label>班次</label><select name=period><option>早班</option>"
        "<option>晚班</option></select></p>"
        "<button>排班</button></form></div>", h(day));
    page(fd, r, s, "排班管理", b.p);
    sb_free(&b);
}
