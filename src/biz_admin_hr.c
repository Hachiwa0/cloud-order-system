#include "biz.h"

static void save_staff(Req *r) {
    const char *action = field(r, "action"), *phone = field(r, "phone"), *pwd = field(r, "password");
    const char *title = esc(field(r, "title")), *role = eq(field(r, "role"), "admin") ? "admin" : "clerk";
    int perm = eq(field(r, "perm"), "1");
    if (!digits(phone)) { go(r, "/ad_staff", "参数不合法(电话须为数字)"); return; }
    /* 在修改任何字段前检查密码，新密码与岗位信息用一条 UPDATE 保存。 */
    if (*pwd && strlen(pwd) < 6) { go(r, "/ad_staff", "密码至少 6 位"); return; }
    if (eq(action, "edit")) {
        int id = number(r, "edit_id", 0);
        const char *status = field(r, "work_status");
        if (!id || !(eq(status, "在岗") || eq(status, "休假") || eq(status, "离职"))) {
            go(r, "/ad_staff", "参数不合法");
            return;
        }
        int n = db_x("UPDATE staff SET phone='%s',title='%s',work_status='%s',schedule_perm=%d,"
            "role='%s',pwd_hash=%s WHERE staff_id=%d", phone, title, status, perm, role, *pwd ? pwd_sql(pwd) : "pwd_hash", id);
        go(r, "/ad_staff", n >= 0 ? "员工信息已更新" : "更新失败");
        return;
    }
    if (!eq(action, "add")) { go(r, "/ad_staff", "未知操作"); return; }
    const char *name = field(r, "new_name");
    if (!*name) { go(r, "/ad_staff", "参数不合法(姓名必填)"); return; }
    int n = db_x("INSERT INTO staff(name,role,zone_id,title,phone,work_status,schedule_perm,pwd_hash) "
        "VALUES('%s','%s',NULLIF(%d,0),'%s','%s','在岗',%d,%s)", esc(name), role, number(r, "zone_id", 0),
        title, phone, perm, pwd_sql(*pwd ? pwd : "123456"));
    go(r, "/ad_staff", n == 1 ? "员工已新增" : "新增失败");
}

static void edit_link(Req *r, MYSQL_ROW row) { html(r, "<a href=\"ad_staff?edit=%s#edit\">编辑</a>", row[0]); }

void ad_staff(Req *r) {
    if (r->post) { save_staff(r); return; }
    page(r, "员工管理");
    table(r, "员工信息", "工号|姓名|岗位|分区|职级|电话|状态|排班权限",
        db_q("SELECT staff_id,s.name,IF(role='admin','管理员','店员'),z.name,title,phone,work_status,"
             "IF(schedule_perm,'有','无') FROM staff s LEFT JOIN zone z USING(zone_id) ORDER BY staff_id"), edit_link);
    int id = number(r, "edit", 0);
    if (id) {
        MYSQL_RES *res = db_q("SELECT name,phone,title,work_status,role,schedule_perm FROM staff WHERE staff_id=%d", id);
        MYSQL_ROW row = res ? mysql_fetch_row(res) : NULL;
        if (row) html(r, VIEW_edit_staff, h(row[0]), id, id, h(row[1]), h(row[2]),
            eq(row[3], "休假") ? "selected" : "", eq(row[3], "离职") ? "selected" : "",
            eq(row[4], "admin") ? "selected" : "", atoi(row[5]) ? "selected" : "");
        if (res) mysql_free_result(res);
    }
    html(r, VIEW_new_staff);
    zones(r);
    html(r, VIEW_new_staff_end);
}

static void cancel_shift(Req *r, MYSQL_ROW row) {
    if (eq(row[4], "已排")) html(r, VIEW_cancel_shift, row[5]);
    else html(r, "—");
}

void ad_shifts(Req *r) {
    const char *day = field(r, "date"), *action = field(r, "action");
    if (r->post) {
        if (eq(action, "cancel")) {
            int n = db_x("UPDATE shift SET status='已取消' WHERE shift_id=%d AND status='已排'", number(r, "shift_id", 0));
            go(r, "/ad_shifts", n == 1 ? "已取消该排班" : "排班不存在或已取消");
            return;
        }
        if (!eq(action, "add")) { go(r, "/ad_shifts", "未知操作"); return; }
        int staff = number(r, "staff_id", 0), slot = number(r, "slot_id", 0);
        if (!staff || !slot || !valid_date(day)) {
            go(r, "/ad_shifts", "排班参数不完整(日期须为YYYY-MM-DD)");
            return;
        }
        const char *period = eq(field(r, "period"), "晚班") ? "晚班" : "早班";
        int n = db_x("INSERT INTO shift(staff_id,slot_id,work_date,period) VALUES(%d,%d,'%s','%s')", staff, slot, day, period);
        go(r, "/ad_shifts", n == 1 ? "排班成功" : "排班失败，请检查是否重复");
        return;
    }
    if (!valid_date(day)) day = date_at(0, "%Y-%m-%d");
    page(r, "排班管理");
    html(r, VIEW_shift_date, day);
    table(r, "排班表", "员工|库位|日期|班次|状态",
        db_q("SELECT s.name,k.code,work_date,period,status,shift_id FROM shift JOIN staff s USING(staff_id) "
             "JOIN slot k USING(slot_id) WHERE work_date='%s' ORDER BY period,k.code", day), cancel_shift);
    html(r, VIEW_new_shift);
    options(r, db_q("SELECT staff_id,CONCAT(name,' · ',IF(role='admin','管理员','店员')) FROM staff "
                   "WHERE work_status<>'离职' ORDER BY staff_id"), 0);
    html(r, VIEW_slot_select);
    slots(r);
    html(r, VIEW_new_shift_end, day);
}
