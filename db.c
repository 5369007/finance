#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "db.h"

static void copy_text(char *dst, size_t size, const unsigned char *src)
{
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, (const char *)src, size - 1);
    dst[size - 1] = '\0';
}

int db_open(sqlite3 **db, const char *path)
{
    if (sqlite3_open(path, db) != SQLITE_OK)
        return 1;

    const char *schema =
        "CREATE TABLE IF NOT EXISTS entries ("
        "  id           INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  date         TEXT    NOT NULL,"
        "  category     TEXT    NOT NULL,"
        "  description  TEXT    NOT NULL,"
        "  amount_cents INTEGER NOT NULL CHECK (amount_cents > 0),"
        "  kind         INTEGER NOT NULL CHECK (kind IN (0, 1))"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_entries_date ON entries(date);"
        "CREATE TABLE IF NOT EXISTS goals ("
        "  id           INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  kind         INTEGER NOT NULL CHECK (kind IN (0, 1)),"
        "  name         TEXT    NOT NULL,"
        "  target_cents INTEGER NOT NULL CHECK (target_cents > 0),"
        "  done_cents   INTEGER NOT NULL DEFAULT 0 CHECK (done_cents >= 0),"
        "  deadline     TEXT    NOT NULL,"
        "  created      TEXT    NOT NULL DEFAULT ''"
        ");"
        "CREATE TABLE IF NOT EXISTS goal_log ("
        "  id      INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  goal_id INTEGER NOT NULL,"
        "  date    TEXT    NOT NULL,"
        "  cents   INTEGER NOT NULL CHECK (cents > 0),"
        "  entry_id INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_goal_log ON goal_log(goal_id, date);"
        "CREATE TABLE IF NOT EXISTS goal_day ("
        "  goal_id INTEGER NOT NULL,"
        "  date    TEXT    NOT NULL,"
        "  target  INTEGER NOT NULL,"
        "  PRIMARY KEY (goal_id, date)"
        ");"
        "CREATE TABLE IF NOT EXISTS day_done ("
        "  date TEXT PRIMARY KEY"
        ");";

    if (sqlite3_exec(*db, schema, NULL, NULL, NULL) != SQLITE_OK)
        return 1;

    /* bancos criados antes desta coluna: acrescenta (se já existir, o erro é ignorado) */
    sqlite3_exec(*db, "ALTER TABLE goal_log ADD COLUMN entry_id INTEGER NOT NULL DEFAULT 0;", NULL, NULL, NULL);
    sqlite3_exec(*db, "CREATE INDEX IF NOT EXISTS idx_goal_log_entry ON goal_log(entry_id);", NULL, NULL, NULL);

    /* metas criadas antes da data de criação existir: contam a partir do dia em que o banco foi atualizado */
    sqlite3_exec(*db, "ALTER TABLE goals ADD COLUMN created TEXT NOT NULL DEFAULT '';", NULL, NULL, NULL);
    sqlite3_exec(*db, "UPDATE goals SET created = date('now', 'localtime') WHERE created = '';", NULL, NULL, NULL);
    return 0;
}

int db_add(sqlite3 *db, const Entry *e)
{
    sqlite3_stmt *st;
    const char *sql =
        "INSERT INTO entries (date, category, description, amount_cents, kind) "
        "VALUES (?, ?, ?, ?, ?);";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_text(st, 1, e->date, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, e->category, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, e->description, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 4, e->amount_cents);
    sqlite3_bind_int(st, 5, e->kind);

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? 0 : 1;
}

int db_update(sqlite3 *db, const Entry *e, int *updated)
{
    sqlite3_stmt *st;
    const char *sql =
        "UPDATE entries SET date = ?, category = ?, description = ?, "
        "amount_cents = ?, kind = ? WHERE id = ?;";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_text(st, 1, e->date, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, e->category, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, e->description, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 4, e->amount_cents);
    sqlite3_bind_int(st, 5, e->kind);
    sqlite3_bind_int(st, 6, e->id);

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        return 1;

    *updated = sqlite3_changes(db);   /* 0 se o id não existe mais */
    return 0;
}

int db_delete(sqlite3 *db, int id, int *removed)
{
    sqlite3_stmt *st;

    db_entry_progress_clear(db, id);     /* se era uma receita, tira o que ela tinha somado às metas */
    if (sqlite3_prepare_v2(db, "DELETE FROM entries WHERE id = ?;", -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_int(st, 1, id);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        return 1;

    /* changes() informa se o id realmente existia */
    sqlite3_stmt *ch;
    *removed = 0;
    if (sqlite3_prepare_v2(db, "SELECT changes();", -1, &ch, NULL) == SQLITE_OK) {
        if (sqlite3_step(ch) == SQLITE_ROW)
            *removed = sqlite3_column_int(ch, 0);
        sqlite3_finalize(ch);
    }
    return 0;
}

int db_list_month(sqlite3 *db, const char *ym, EntryCb cb, void *user)
{
    sqlite3_stmt *st;
    const char *sql =
        "SELECT id, date, category, description, amount_cents, kind "
        "FROM entries WHERE substr(date, 1, 7) = ? ORDER BY date, id;";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_text(st, 1, ym, -1, SQLITE_TRANSIENT);

    while (sqlite3_step(st) == SQLITE_ROW) {
        Entry e;
        e.id = sqlite3_column_int(st, 0);
        copy_text(e.date, sizeof e.date, sqlite3_column_text(st, 1));
        copy_text(e.category, sizeof e.category, sqlite3_column_text(st, 2));
        copy_text(e.description, sizeof e.description, sqlite3_column_text(st, 3));
        e.amount_cents = sqlite3_column_int64(st, 4);
        e.kind = sqlite3_column_int(st, 5);
        cb(&e, user);
    }
    sqlite3_finalize(st);
    return 0;
}

int db_totals_by_category(sqlite3 *db, const char *ym, int kind, CategoryCb cb, void *user)
{
    sqlite3_stmt *st;
    const char *sql =
        "SELECT category, SUM(amount_cents) AS total FROM entries "
        "WHERE substr(date, 1, 7) = ? AND kind = ? "
        "GROUP BY category ORDER BY total DESC;";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_text(st, 1, ym, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, kind);

    while (sqlite3_step(st) == SQLITE_ROW) {
        char cat[48];
        copy_text(cat, sizeof cat, sqlite3_column_text(st, 0));
        cb(cat, sqlite3_column_int64(st, 1), user);
    }
    sqlite3_finalize(st);
    return 0;
}

int db_month_total(sqlite3 *db, const char *ym, int kind, int64_t *out)
{
    sqlite3_stmt *st;
    const char *sql =
        "SELECT COALESCE(SUM(amount_cents), 0) FROM entries "
        "WHERE substr(date, 1, 7) = ? AND kind = ?;";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_text(st, 1, ym, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, kind);

    *out = 0;
    if (sqlite3_step(st) == SQLITE_ROW)
        *out = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return 0;
}

int db_day_total(sqlite3 *db, const char *date, int kind, int64_t *out)
{
    sqlite3_stmt *st;
    const char *sql =
        "SELECT COALESCE(SUM(amount_cents), 0) FROM entries "
        "WHERE date = ? AND kind = ?;";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_text(st, 1, date, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, kind);

    *out = 0;
    if (sqlite3_step(st) == SQLITE_ROW)
        *out = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return 0;
}

/* ---------- metas e dívidas ---------- */

int db_goal_add(sqlite3 *db, const Goal *g)
{
    sqlite3_stmt *st;
    const char *sql =
        "INSERT INTO goals (kind, name, target_cents, done_cents, deadline, created) "
        "VALUES (?, ?, ?, ?, ?, ?);";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_int(st, 1, g->kind);
    sqlite3_bind_text(st, 2, g->name, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, g->target_cents);
    sqlite3_bind_int64(st, 4, g->done_cents);
    sqlite3_bind_text(st, 5, g->deadline, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 6, g->created, -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? 0 : 1;
}

int db_goal_update(sqlite3 *db, const Goal *g, int *updated)
{
    sqlite3_stmt *st;
    const char *sql =
        "UPDATE goals SET kind = ?, name = ?, target_cents = ?, done_cents = ?, "
        "deadline = ?, created = ? WHERE id = ?;";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_int(st, 1, g->kind);
    sqlite3_bind_text(st, 2, g->name, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, g->target_cents);
    sqlite3_bind_int64(st, 4, g->done_cents);
    sqlite3_bind_text(st, 5, g->deadline, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 6, g->created, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 7, g->id);

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        return 1;

    *updated = sqlite3_changes(db);
    return 0;
}

int db_goal_delete(sqlite3 *db, int id, int *removed)
{
    sqlite3_stmt *st;

    if (sqlite3_prepare_v2(db, "DELETE FROM goal_log WHERE goal_id = ?;", -1, &st, NULL) != SQLITE_OK)
        return 1;
    sqlite3_bind_int(st, 1, id);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        return 1;

    if (sqlite3_prepare_v2(db, "DELETE FROM goal_day WHERE goal_id = ?;", -1, &st, NULL) != SQLITE_OK)
        return 1;
    sqlite3_bind_int(st, 1, id);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        return 1;

    if (sqlite3_prepare_v2(db, "DELETE FROM goals WHERE id = ?;", -1, &st, NULL) != SQLITE_OK)
        return 1;
    sqlite3_bind_int(st, 1, id);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        return 1;

    *removed = sqlite3_changes(db);
    return 0;
}

/* Soma cents ao total da meta e guarda o registro na data (para saber o que foi feito em cada dia). */
int db_goal_add_progress(sqlite3 *db, int id, int64_t cents, const char *date, int entry_id, int *updated)
{
    sqlite3_stmt *st;
    int rc, own_tx;

    *updated = 0;
    own_tx = sqlite3_get_autocommit(db);        /* se já há uma transação (migração), usa a dela */
    if (own_tx && sqlite3_exec(db, "BEGIN;", NULL, NULL, NULL) != SQLITE_OK)
        return 1;

    if (sqlite3_prepare_v2(db, "UPDATE goals SET done_cents = done_cents + ? WHERE id = ?;",
                           -1, &st, NULL) != SQLITE_OK)
        goto fail;
    sqlite3_bind_int64(st, 1, cents);
    sqlite3_bind_int(st, 2, id);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        goto fail;

    if (sqlite3_changes(db) == 0) {                 /* a meta não existe mais */
        if (own_tx) sqlite3_exec(db, "COMMIT;", NULL, NULL, NULL);
        return 0;
    }

    if (sqlite3_prepare_v2(db, "INSERT INTO goal_log (goal_id, date, cents, entry_id) VALUES (?, ?, ?, ?);",
                           -1, &st, NULL) != SQLITE_OK)
        goto fail;
    sqlite3_bind_int(st, 1, id);
    sqlite3_bind_text(st, 2, date, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, cents);
    sqlite3_bind_int(st, 4, entry_id);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        goto fail;

    /* o que foi feito nesta data muda a meta dos dias seguintes: as guardadas deles não valem mais */
    if (sqlite3_prepare_v2(db, "DELETE FROM goal_day WHERE goal_id = ? AND date > ?;", -1, &st, NULL) != SQLITE_OK)
        goto fail;
    sqlite3_bind_int(st, 1, id);
    sqlite3_bind_text(st, 2, date, -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        goto fail;

    if (own_tx && sqlite3_exec(db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK)
        goto fail;
    *updated = 1;
    return 0;

fail:
    if (own_tx) sqlite3_exec(db, "ROLLBACK;", NULL, NULL, NULL);
    return 1;
}

int db_entry_list_all(sqlite3 *db, EntryCb cb, void *user)
{
    sqlite3_stmt *st;
    const char *sql =
        "SELECT id, date, category, description, amount_cents, kind FROM entries ORDER BY date, id;";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    while (sqlite3_step(st) == SQLITE_ROW) {
        Entry e;
        e.id = sqlite3_column_int(st, 0);
        copy_text(e.date, sizeof e.date, sqlite3_column_text(st, 1));
        copy_text(e.category, sizeof e.category, sqlite3_column_text(st, 2));
        copy_text(e.description, sizeof e.description, sqlite3_column_text(st, 3));
        e.amount_cents = sqlite3_column_int64(st, 4);
        e.kind = sqlite3_column_int(st, 5);
        cb(&e, user);
    }
    sqlite3_finalize(st);
    return 0;
}

int db_goal_unlink_entries_before(sqlite3 *db, int goal_id, const char *date)
{
    sqlite3_stmt *st;
    int rc;

    if (sqlite3_exec(db, "BEGIN;", NULL, NULL, NULL) != SQLITE_OK)
        return 1;

    if (sqlite3_prepare_v2(db,
            "DELETE FROM goal_day WHERE goal_id = ?1 AND date > "
            "  (SELECT MIN(date) FROM goal_log WHERE goal_id = ?1 AND entry_id > 0 AND date < ?2);",
            -1, &st, NULL) != SQLITE_OK)
        goto fail;
    sqlite3_bind_int(st, 1, goal_id);
    sqlite3_bind_text(st, 2, date, -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        goto fail;

    if (sqlite3_prepare_v2(db,
            "UPDATE goals SET done_cents = MAX(0, done_cents - "
            "  (SELECT COALESCE(SUM(cents), 0) FROM goal_log "
            "   WHERE goal_id = ?1 AND entry_id > 0 AND date < ?2)) WHERE id = ?1;",
            -1, &st, NULL) != SQLITE_OK)
        goto fail;
    sqlite3_bind_int(st, 1, goal_id);
    sqlite3_bind_text(st, 2, date, -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        goto fail;

    if (sqlite3_prepare_v2(db, "DELETE FROM goal_log WHERE goal_id = ?1 AND entry_id > 0 AND date < ?2;",
                           -1, &st, NULL) != SQLITE_OK)
        goto fail;
    sqlite3_bind_int(st, 1, goal_id);
    sqlite3_bind_text(st, 2, date, -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        goto fail;

    return sqlite3_exec(db, "COMMIT;", NULL, NULL, NULL) == SQLITE_OK ? 0 : 1;

fail:
    sqlite3_exec(db, "ROLLBACK;", NULL, NULL, NULL);
    return 1;
}

int db_entry_has_progress(sqlite3 *db, int entry_id, int *has)
{
    sqlite3_stmt *st;

    *has = 0;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM goal_log WHERE entry_id = ? LIMIT 1;", -1, &st, NULL) != SQLITE_OK)
        return 1;
    sqlite3_bind_int(st, 1, entry_id);
    if (sqlite3_step(st) == SQLITE_ROW) *has = 1;
    sqlite3_finalize(st);
    return 0;
}

int db_entry_progress_clear(sqlite3 *db, int entry_id)
{
    sqlite3_stmt *st;
    int rc, own_tx;

    if (entry_id <= 0)
        return 0;
    own_tx = sqlite3_get_autocommit(db);        /* se já há uma transação, usa a dela */
    if (own_tx && sqlite3_exec(db, "BEGIN;", NULL, NULL, NULL) != SQLITE_OK)
        return 1;

    /* as metas guardadas dos dias depois do que este lançamento tinha somado deixam de valer */
    if (sqlite3_prepare_v2(db,
            "DELETE FROM goal_day WHERE EXISTS (SELECT 1 FROM goal_log l "
            "  WHERE l.entry_id = ?1 AND l.goal_id = goal_day.goal_id AND l.date < goal_day.date);",
            -1, &st, NULL) != SQLITE_OK)
        goto fail;
    sqlite3_bind_int(st, 1, entry_id);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        goto fail;

    /* tira dos totais das metas o que este lançamento tinha somado... */
    if (sqlite3_prepare_v2(db,
            "UPDATE goals SET done_cents = MAX(0, done_cents - "
            "  (SELECT COALESCE(SUM(cents), 0) FROM goal_log "
            "   WHERE goal_log.goal_id = goals.id AND goal_log.entry_id = ?1)) "
            "WHERE id IN (SELECT goal_id FROM goal_log WHERE entry_id = ?1);",
            -1, &st, NULL) != SQLITE_OK)
        goto fail;
    sqlite3_bind_int(st, 1, entry_id);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        goto fail;

    /* ...e apaga os registros */
    if (sqlite3_prepare_v2(db, "DELETE FROM goal_log WHERE entry_id = ?;", -1, &st, NULL) != SQLITE_OK)
        goto fail;
    sqlite3_bind_int(st, 1, entry_id);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        goto fail;

    if (own_tx && sqlite3_exec(db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK)
        goto fail;
    return 0;

fail:
    if (own_tx) sqlite3_exec(db, "ROLLBACK;", NULL, NULL, NULL);
    return 1;
}

/* Tira dos totais tudo o que veio de lançamentos (entry_id > 0), preservando o que foi
 * registrado à mão ("+ Valor" e "Já alcançado"), e apaga as metas diárias guardadas para
 * que o histórico seja recalculado. Usado uma vez para redistribuir receitas entre metas e dívidas. */
int db_reset_entry_progress(sqlite3 *db)
{
    if (sqlite3_exec(db, "BEGIN;", NULL, NULL, NULL) != SQLITE_OK)
        return 1;

    if (sqlite3_exec(db,
            "UPDATE goals SET done_cents = MAX(0, done_cents - COALESCE("
            "  (SELECT SUM(cents) FROM goal_log WHERE goal_id = goals.id AND entry_id > 0), 0));"
            "DELETE FROM goal_log WHERE entry_id > 0;"
            "DELETE FROM goal_day;"
            "DELETE FROM day_done;",
            NULL, NULL, NULL) != SQLITE_OK) {
        sqlite3_exec(db, "ROLLBACK;", NULL, NULL, NULL);
        return 1;
    }

    return sqlite3_exec(db, "COMMIT;", NULL, NULL, NULL) == SQLITE_OK ? 0 : 1;
}

int db_day_done_get(sqlite3 *db, const char *date, int *done)
{
    sqlite3_stmt *st;

    *done = 0;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM day_done WHERE date = ?;", -1, &st, NULL) != SQLITE_OK)
        return 1;
    sqlite3_bind_text(st, 1, date, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st) == SQLITE_ROW) *done = 1;
    sqlite3_finalize(st);
    return 0;
}

int db_day_done_set(sqlite3 *db, const char *date)
{
    sqlite3_stmt *st;
    int rc;

    if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO day_done (date) VALUES (?);", -1, &st, NULL) != SQLITE_OK)
        return 1;
    sqlite3_bind_text(st, 1, date, -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? 0 : 1;
}

int db_entry_get(sqlite3 *db, int id, Entry *out)
{
    sqlite3_stmt *st;
    const char *sql =
        "SELECT id, date, category, description, amount_cents, kind FROM entries WHERE id = ?;";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;
    sqlite3_bind_int(st, 1, id);
    if (sqlite3_step(st) != SQLITE_ROW) {
        sqlite3_finalize(st);
        return 1;
    }
    out->id = sqlite3_column_int(st, 0);
    copy_text(out->date, sizeof out->date, sqlite3_column_text(st, 1));
    copy_text(out->category, sizeof out->category, sqlite3_column_text(st, 2));
    copy_text(out->description, sizeof out->description, sqlite3_column_text(st, 3));
    out->amount_cents = sqlite3_column_int64(st, 4);
    out->kind = sqlite3_column_int(st, 5);
    sqlite3_finalize(st);
    return 0;
}

int db_user_version(sqlite3 *db, int *version)
{
    sqlite3_stmt *st;

    *version = 0;
    if (sqlite3_prepare_v2(db, "PRAGMA user_version;", -1, &st, NULL) != SQLITE_OK)
        return 1;
    if (sqlite3_step(st) == SQLITE_ROW)
        *version = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return 0;
}

int db_set_user_version(sqlite3 *db, int version)
{
    char sql[64];

    snprintf(sql, sizeof sql, "PRAGMA user_version = %d;", version);
    return sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK ? 0 : 1;
}

int db_progress_by_day(sqlite3 *db, const char *ym, int64_t gain[32], int64_t debt[32])
{
    sqlite3_stmt *st;
    const char *sql =
        "SELECT l.date, g.kind, SUM(l.cents) FROM goal_log l JOIN goals g ON g.id = l.goal_id "
        "WHERE substr(l.date, 1, 7) = ? GROUP BY l.date, g.kind;";

    for (int i = 0; i < 32; i++) gain[i] = debt[i] = 0;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_text(st, 1, ym, -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *date = sqlite3_column_text(st, 0);
        int day = (date && strlen((const char *)date) == 10) ? atoi((const char *)date + 8) : 0;
        if (day < 1 || day > 31) continue;
        if (sqlite3_column_int(st, 1) == GOAL_GANHO) gain[day] += sqlite3_column_int64(st, 2);
        else debt[day] += sqlite3_column_int64(st, 2);
    }
    sqlite3_finalize(st);
    return 0;
}

int64_t db_last_insert_id(sqlite3 *db)
{
    return sqlite3_last_insert_rowid(db);
}

int db_goal_log_list(sqlite3 *db, int goal_id, GoalLogCb cb, void *user)
{
    sqlite3_stmt *st;
    const char *sql =
        "SELECT date, SUM(cents) FROM goal_log WHERE goal_id = ? GROUP BY date ORDER BY date;";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_int(st, 1, goal_id);
    while (sqlite3_step(st) == SQLITE_ROW) {
        char date[11];
        copy_text(date, sizeof date, sqlite3_column_text(st, 0));
        cb(date, sqlite3_column_int64(st, 1), user);
    }
    sqlite3_finalize(st);
    return 0;
}

int db_goal_day_clear(sqlite3 *db, int goal_id)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "DELETE FROM goal_day WHERE goal_id = ?;", -1, &st, NULL) != SQLITE_OK)
        return 1;
    sqlite3_bind_int(st, 1, goal_id);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? 0 : 1;
}

int db_goal_day_set(sqlite3 *db, int goal_id, const char *date, int64_t target)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO goal_day (goal_id, date, target) VALUES (?, ?, ?);",
                           -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_int(st, 1, goal_id);
    sqlite3_bind_text(st, 2, date, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, target);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? 0 : 1;
}

int db_goal_day_list(sqlite3 *db, int goal_id, GoalLogCb cb, void *user)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT date, target FROM goal_day WHERE goal_id = ? ORDER BY date;",
                           -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_int(st, 1, goal_id);
    while (sqlite3_step(st) == SQLITE_ROW) {
        char date[11];
        copy_text(date, sizeof date, sqlite3_column_text(st, 0));
        cb(date, sqlite3_column_int64(st, 1), user);
    }
    sqlite3_finalize(st);
    return 0;
}

int db_goal_done_on(sqlite3 *db, int id, const char *date, int64_t *out)
{
    sqlite3_stmt *st;
    const char *sql =
        "SELECT COALESCE(SUM(cents), 0) FROM goal_log WHERE goal_id = ? AND date = ?;";

    *out = 0;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    sqlite3_bind_int(st, 1, id);
    sqlite3_bind_text(st, 2, date, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st) == SQLITE_ROW)
        *out = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return 0;
}

int db_goal_list(sqlite3 *db, GoalCb cb, void *user)
{
    sqlite3_stmt *st;
    const char *sql =
        "SELECT id, kind, name, target_cents, done_cents, deadline, created FROM goals "
        "ORDER BY (done_cents >= target_cents), deadline, id;";

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 1;

    while (sqlite3_step(st) == SQLITE_ROW) {
        Goal g;
        g.id = sqlite3_column_int(st, 0);
        g.kind = sqlite3_column_int(st, 1);
        copy_text(g.name, sizeof g.name, sqlite3_column_text(st, 2));
        g.target_cents = sqlite3_column_int64(st, 3);
        g.done_cents = sqlite3_column_int64(st, 4);
        copy_text(g.deadline, sizeof g.deadline, sqlite3_column_text(st, 5));
        copy_text(g.created, sizeof g.created, sqlite3_column_text(st, 6));
        g.done_today_cents = 0;
        g.done_day_cents = 0;
        cb(&g, user);
    }
    sqlite3_finalize(st);
    return 0;
}
