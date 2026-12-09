/* Controle Financeiro - interface gráfica (Raylib).
 *
 * Tudo numa tela só: formulário, calendário, metas e dívidas, lançamentos e gráfico,
 * todos ligados ao mesmo dia e mês selecionados. A tela é desenhada num quadro virtual
 * de 1612x720 que se ajusta a qualquer tamanho de janela. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <stdint.h>
#include "raylib.h"
#include "db.h"
#include "plan.h"

#define WIN_W 1612
#define WIN_H 720

/* Quadro virtual -> janela real */
static float g_scale = 1.0f, g_offx, g_offy;

static Vector2 app_mouse(void)
{
    Vector2 m = GetMousePosition();
    m.x = (m.x - g_offx) / g_scale;
    m.y = (m.y - g_offy) / g_scale;
    return m;
}

#define GetMousePosition app_mouse
#define BeginScissorMode(x, y, w, h) \
    BeginScissorMode((int)(g_offx + (x) * g_scale), (int)(g_offy + (y) * g_scale), \
                     (int)((w) * g_scale) + 1, (int)((h) * g_scale) + 1)

#define C_BG     ((Color){243, 245, 249, 255})
#define C_PANEL  ((Color){255, 255, 255, 255})
#define C_TEXT   ((Color){30, 35, 45, 255})
#define C_MUTED  ((Color){120, 128, 142, 255})
#define C_BORDER ((Color){205, 210, 220, 255})
#define C_BLUE   ((Color){52, 100, 200, 255})
#define C_GREEN  ((Color){30, 140, 85, 255})
#define C_RED    ((Color){200, 60, 60, 255})
#define C_GRAY   ((Color){150, 158, 172, 255})
#define C_WHITE  ((Color){255, 255, 255, 255})
/* ---------- fonte e texto ---------- */

static Font g_font;

static void load_font(void)
{
    static const char *paths[] = { "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf" };
    int cps[224];
    for (int i = 0; i < 224; i++) cps[i] = 32 + i;   /* Latin-1: acentos do português */

    for (int p = 0; p < 2; p++) {
        if (!FileExists(paths[p])) continue;
        Font f = LoadFontEx(paths[p], 32, cps, 224);
        if (f.texture.id != 0) {
            g_font = f;
            SetTextureFilter(g_font.texture, TEXTURE_FILTER_BILINEAR);
            return;
        }
    }
    g_font = GetFontDefault();
}

static float text_w(const char *t, float size)
{
    return MeasureTextEx(g_font, t, size, 0.5f).x;
}

static void draw_text(const char *t, float x, float y, float size, Color c)
{
    DrawTextEx(g_font, t, (Vector2){ x, y }, size, 0.5f, c);
}

static void draw_text_right(const char *t, float right, float y, float size, Color c)
{
    draw_text(t, right - text_w(t, size), y, size, c);
}

/* Corta o texto com "..." para caber em maxw pixels. */
static void fit_text(const char *src, float size, float maxw, char *out, size_t outsz)
{
    char tmp[200];
    snprintf(out, outsz, "%s", src);
    if (text_w(out, size) <= maxw) return;

    size_t len = strlen(out);
    while (len > 0) {
        len--;
        while (len > 0 && ((unsigned char)out[len] & 0xC0) == 0x80) len--;
        out[len] = '\0';
        snprintf(tmp, sizeof tmp, "%s...", out);
        if (text_w(tmp, size) <= maxw) { snprintf(out, outsz, "%s", tmp); return; }
    }
}

/* ---------- dinheiro e datas ---------- */

static int parse_money(const char *s, int64_t *cents)
{
    int64_t whole = 0, frac = 0;
    int digits = 0, frac_digits = 0, seen_sep = 0;

    for (; *s; s++) {
        if (isdigit((unsigned char)*s)) {
            digits++;
            if (seen_sep) {
                if (++frac_digits > 2) return 1;
                frac = frac * 10 + (*s - '0');
            } else {
                whole = whole * 10 + (*s - '0');
                if (whole > 1000000000LL) return 1;
            }
        } else if ((*s == ',' || *s == '.') && !seen_sep) {
            seen_sep = 1;
        } else {
            return 1;
        }
    }
    if (digits == 0) return 1;
    if (frac_digits == 1) frac *= 10;

    *cents = whole * 100 + frac;
    return *cents > 0 ? 0 : 1;
}

/* 350000 -> "R$ 3.500,00"; negativos ganham "-" na frente. */
static void format_money(int64_t cents, char *out, size_t size)
{
    int neg = cents < 0;
    if (neg) cents = -cents;

    long long whole = cents / 100, frac = cents % 100;
    char digits[32], grouped[48];
    snprintf(digits, sizeof digits, "%lld", whole);

    int n = (int)strlen(digits), j = 0;
    for (int i = 0; i < n; i++) {
        if (i > 0 && (n - i) % 3 == 0) grouped[j++] = '.';
        grouped[j++] = digits[i];
    }
    grouped[j] = '\0';

    snprintf(out, size, "%sR$ %s,%02lld", neg ? "-" : "", grouped, frac);
}

static void trim(char *s)
{
    size_t len = strlen(s), start = 0;
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
    while (s[start] && isspace((unsigned char)s[start])) start++;
    if (start) memmove(s, s + start, strlen(s + start) + 1);
}

/* ---------- estado do programa ---------- */

typedef struct { char name[48]; int64_t total; } CatTotal;
typedef struct { char text[96]; size_t max; size_t cursor; } Field;
typedef struct {                       /* o que se sabe de cada meta para reconstruir qualquer dia */
    int *ld; int64_t *lc; int nlog, logcap;      /* valores registrados por dia */
    int *sd; int64_t *st; int nsnap, snapcap;    /* meta de cada dia já encerrado (guardada) */
} GoalData;

enum { F_DATE, F_AMOUNT, F_CATEGORY, F_DESC, F_COUNT };
enum { GF_NAME, GF_TARGET, GF_DEADLINE, GF_START, GF_DONE, GF_COUNT };
#define GF_PROG 10                    /* campo "quanto registrar", dentro do painel de metas */

static sqlite3 *g_db;
static int g_today;                   /* hoje, como número de dias */
static int g_year, g_month;           /* mês carregado (sempre o mês do dia selecionado) */
static int g_cal_view = 1;            /* 0 ano, 1 mês, 2 dia */
static int g_cal_sel;                 /* dia de referência do calendário (mês exibido e dia selecionado) */
static int g_sel_active = 1;          /* 1 = há um dia selecionado; 0 = nenhum (vale hoje onde precisar de um dia) */
static int g_done_dirty = 1;          /* precisa recalcular o que foi feito no dia */
static int g_done_day = -1, g_done_today_key = -1;
static int64_t g_prog_gain[32], g_prog_debt[32];   /* feito em cada dia do mês (ganhos / dívidas) */
static History *g_hist;                /* histórico dia a dia de cada meta (mesma ordem de g_goals) */
static GoalData *g_gdata;              /* dados de cada meta (mesma ordem de g_goals) */
static int g_gdatacap;
static int64_t g_pmeta_gain[32], g_pmeta_debt[32];   /* meta de cada dia JÁ PASSADO do mês (vem do histórico) */
static int g_histcap;
static float g_pscroll;                /* rolagem do painel de progresso */

static Entry *g_entries;              /* lançamentos do mês */
static int g_n, g_cap;
static int *g_vis;                    /* quais deles aparecem na lista (o mês todo, ou só o dia) */
static int g_nvis, g_viscap;
static CatTotal g_cats[32];            /* despesas por categoria do mês */
static int g_ncats;
static CatTotal g_cats_in[32];         /* receitas por categoria do mês */
static int g_ncats_in;
static float g_cscroll[2];             /* rolagem dos blocos de categorias: 0 despesas, 1 receitas */
static int64_t g_income, g_expense;
static int64_t g_cal_net[32];         /* saldo real de cada dia do mês */
static int g_cal_cnt[32];

static Goal *g_goals;
static int g_ngoals, g_gcap;

static int g_mode = 0;                /* formulário: 0 despesa, 1 receita, 2 meta de ganho, 3 dívida */
static int g_focus = -1;              /* campo com cursor: 0..3, GF_PROG ou -1 */
static int g_editing_id = 0, g_gediting_id = 0;
static int g_sel_entry = 0, g_sel_goal = 0;
static int g_epending_delete = 0, g_gpending_delete = 0, g_gpending_paid = 0;
static int g_gprogress_id = 0;
static float g_escroll, g_gscroll;
static float g_wheel;

static Field g_fields[F_COUNT] = { { "", 10, 0 }, { "", 15, 0 }, { "", 47, 0 }, { "", 95, 0 } };
static Field g_gfields[GF_COUNT] = { { "", 63, 0 }, { "", 15, 0 }, { "", 10, 0 }, { "", 10, 0 }, { "", 15, 0 } };
static Field g_gprog = { "", 15, 0 };

static const char *g_labels[F_COUNT] = {
    "Data (DD-MM-AAAA)", "Valor (ex: 45,90)", "Categoria (ex: Mercado)", "Descrição (opcional)"
};
static const char *g_hints[F_COUNT] = { "", "45,90", "Mercado", "Compras da semana" };
static const char *g_glabels[GF_COUNT] = {
    "Nome (ex: Viagem, Cartão)", "Valor total (ex: 5000)", "Data limite (DD-MM-AAAA)", "Contar desde", "Já feito (opcional)"
};
static const char *g_ghints[GF_COUNT] = { "Reserva de emergência", "5000,00", "30-06-2027", "hoje", "0,00" };
static const Rectangle g_field_rects[4] = {
    { 32, 200, 268, 36 }, { 32, 268, 268, 36 }, { 32, 336, 268, 36 }, { 32, 404, 268, 36 }
};
/* formulário de meta/dívida: "Contar desde" e "Já feito" dividem a última linha */
static const Rectangle g_gfield_rects[GF_COUNT] = {
    { 32, 200, 268, 36 }, { 32, 268, 268, 36 }, { 32, 336, 268, 36 }, { 32, 404, 130, 36 }, { 170, 404, 130, 36 }
};

static char g_msg[128];
static Color g_msg_color;

static const char *g_months[12] = {
    "Janeiro", "Fevereiro", "Março", "Abril", "Maio", "Junho",
    "Julho", "Agosto", "Setembro", "Outubro", "Novembro", "Dezembro"
};
static const char *g_wd_short[7] = { "Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sáb" };
static const char *g_wd_full[7] = {
    "Domingo", "Segunda-feira", "Terça-feira", "Quarta-feira", "Quinta-feira", "Sexta-feira", "Sábado"
};

/* ---------- campos de texto com cursor ---------- */

static size_t cursor_of(const Field *f)
{
    size_t len = strlen(f->text);
    return f->cursor > len ? len : f->cursor;
}

static void field_end(Field *f)
{
    f->cursor = strlen(f->text);
}

static size_t utf8_prev(const char *s, size_t i)
{
    if (i == 0) return 0;
    i--;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    return i;
}

static size_t utf8_next(const char *s, size_t i, size_t len)
{
    if (i >= len) return len;
    i++;
    while (i < len && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
    return i;
}

/* Parte do texto que cabe na caixa e que mantém o cursor visível: bytes [*start, *end). */
static void field_view(const Field *f, float maxw, size_t *start, size_t *end)
{
    size_t len = strlen(f->text), cur = cursor_of(f), s = 0, e = len;
    char tmp[128];

    while (s < cur) {
        size_t n = cur - s;
        memcpy(tmp, f->text + s, n);
        tmp[n] = '\0';
        if (text_w(tmp, 18) <= maxw) break;
        s = utf8_next(f->text, s, len);
    }
    while (e > cur) {
        size_t n = e - s;
        memcpy(tmp, f->text + s, n);
        tmp[n] = '\0';
        if (text_w(tmp, 18) <= maxw) break;
        e = utf8_prev(f->text, e);
    }
    *start = s;
    *end = e;
}

/* Posição do cursor (em bytes) mais próxima de um clique na horizontal mx. */
static size_t field_pos_from_x(const Field *f, Rectangle r, float mx)
{
    size_t s, e, len = strlen(f->text), best, c;
    float target = mx - (r.x + 12), best_d = 1e9f;
    char tmp[128];

    field_view(f, r.width - 26, &s, &e);
    best = s;
    c = s;
    for (;;) {
        size_t n = c - s;
        memcpy(tmp, f->text + s, n);
        tmp[n] = '\0';
        float d = text_w(tmp, 18) - target;
        if (d < 0) d = -d;
        if (d < best_d) { best_d = d; best = c; }
        if (c >= e) break;
        c = utf8_next(f->text, c, e);
    }
    (void)len;
    return best;
}

/* ---------- dados e lógica ---------- */

static void set_msg(const char *text, Color c)
{
    snprintf(g_msg, sizeof g_msg, "%s", text);
    g_msg_color = c;
}

static int today_days(void)
{
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    return ymd_to_days(t->tm_year + 1900, t->tm_mon + 1, t->tm_mday);
}

/* O dia que as telas mostram: o selecionado ou, sem seleção, hoje. */
static int effective_day(void)
{
    return g_sel_active ? g_cal_sel : g_today;
}

/* Dia em que um valor registrado conta: o dia exibido, ou hoje se for um dia futuro. */
static int progress_day(void)
{
    int d = effective_day();
    return d > g_today ? g_today : d;
}

/* Como parse_money, mas aceita vazio e zero (vira 0). */
static int parse_money0(const char *s, int64_t *cents)
{
    if (s[0] == '\0') { *cents = 0; return 0; }
    if (parse_money(s, cents) == 0) return 0;

    int zeros = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '0') zeros++;
        else if (*p != ',' && *p != '.') return 1;
    }
    if (zeros == 0) return 1;
    *cents = 0;
    return 0;
}

static const Entry *find_entry(int id)
{
    for (int i = 0; i < g_n; i++)
        if (g_entries[i].id == id) return &g_entries[i];
    return NULL;
}

static const Goal *find_goal(int id)
{
    for (int i = 0; i < g_ngoals; i++)
        if (g_goals[i].id == id) return &g_goals[i];
    return NULL;
}

static void on_entry(const Entry *e, void *user)
{
    (void)user;
    if (g_n == g_cap) {
        int ncap = g_cap ? g_cap * 2 : 64;
        Entry *p = realloc(g_entries, (size_t)ncap * sizeof *p);
        if (!p) return;
        g_entries = p;
        g_cap = ncap;
    }
    g_entries[g_n++] = *e;
}

static void on_category(const char *cat, int64_t total, void *user)
{
    (void)user;
    if (g_ncats >= 32) return;
    snprintf(g_cats[g_ncats].name, sizeof g_cats[g_ncats].name, "%s", cat);
    g_cats[g_ncats].total = total;
    g_ncats++;
}

static void on_category_in(const char *cat, int64_t total, void *user)
{
    (void)user;
    if (g_ncats_in >= 32) return;
    snprintf(g_cats_in[g_ncats_in].name, sizeof g_cats_in[g_ncats_in].name, "%s", cat);
    g_cats_in[g_ncats_in].total = total;
    g_ncats_in++;
}

static void on_goal(const Goal *gl, void *user)
{
    (void)user;
    if (g_ngoals == g_gcap) {
        int ncap = g_gcap ? g_gcap * 2 : 16;
        Goal *p = realloc(g_goals, (size_t)ncap * sizeof *p);
        if (!p) return;
        g_goals = p;
        g_gcap = ncap;
    }
    g_goals[g_ngoals++] = *gl;
}

/* Meta que valia em cada dia já passado do mês exibido (do histórico), para o calendário. */
static void refresh_month_plan(void)
{
    int first = ymd_to_days(g_year, g_month, 1), dim = days_in_month(g_year, g_month);

    for (int i = 0; i < 32; i++) g_pmeta_gain[i] = g_pmeta_debt[i] = 0;
    if (!g_gdata) return;

    for (int d = 1; d <= dim; d++) {
        int dn = first + d - 1;
        if (dn >= g_today) break;                       /* hoje e o futuro usam o plano ao vivo */
        for (int i = 0; i < g_ngoals && i < g_gdatacap; i++) {
            const GoalData *gd = &g_gdata[i];
            DayRec r;
            if (!plan_day_record(&g_goals[i], g_today, gd->ld, gd->lc, gd->nlog, gd->sd, gd->st, gd->nsnap, dn, &r))
                continue;
            if (g_goals[i].kind == GOAL_GANHO) g_pmeta_gain[d] += r.target;
            else g_pmeta_debt[d] += r.target;
        }
    }
}

/* Quanto foi feito em cada dia do mês exibido (vem do registro diário). */
static void refresh_month_progress(void)
{
    char ym[16];
    snprintf(ym, sizeof ym, "%04d-%02d", g_year, g_month);
    db_progress_by_day(g_db, ym, g_prog_gain, g_prog_debt);
}

/* Recarrega lançamentos, totais e gráfico do mês selecionado. */
static void reload(void)
{
    char ym[16];
    snprintf(ym, sizeof ym, "%04d-%02d", g_year, g_month);

    g_n = 0;
    g_ncats = 0;
    g_ncats_in = 0;
    g_income = g_expense = 0;
    g_epending_delete = 0;
    memset(g_cal_net, 0, sizeof g_cal_net);
    memset(g_cal_cnt, 0, sizeof g_cal_cnt);

    db_list_month(g_db, ym, on_entry, NULL);
    db_totals_by_category(g_db, ym, KIND_DESPESA, on_category, NULL);
    db_totals_by_category(g_db, ym, KIND_RECEITA, on_category_in, NULL);
    db_month_total(g_db, ym, KIND_RECEITA, &g_income);
    db_month_total(g_db, ym, KIND_DESPESA, &g_expense);

    for (int i = 0; i < g_n; i++) {
        int d = atoi(g_entries[i].date + 8);
        if (d < 1 || d > 31) continue;
        g_cal_net[d] += g_entries[i].kind == KIND_RECEITA ? g_entries[i].amount_cents
                                                          : -g_entries[i].amount_cents;
        g_cal_cnt[d]++;
    }
    if (g_sel_entry && !find_entry(g_sel_entry)) g_sel_entry = 0;
    refresh_month_progress();
    refresh_month_plan();
}

/* Quanto já foi feito hoje e no dia exibido, para cada meta (vem do registro diário). */
static void refresh_goal_progress(void)
{
    char today_iso[11], day_iso[11];
    int day = effective_day();

    days_to_date(g_today, today_iso);
    days_to_date(day, day_iso);
    for (int i = 0; i < g_ngoals; i++) {
        db_goal_done_on(g_db, g_goals[i].id, today_iso, &g_goals[i].done_today_cents);
        db_goal_done_on(g_db, g_goals[i].id, day_iso, &g_goals[i].done_day_cents);
    }
    refresh_month_progress();
    g_done_dirty = 0;
    g_done_day = day;
    g_done_today_key = g_today;
}

static GoalData *s_cur;          /* meta que está sendo carregada (para os callbacks) */

static void on_log(const char *date, int64_t cents, void *user)
{
    int day;
    (void)user;
    if (!s_cur || date_to_days(date, &day) != 0) return;
    if (s_cur->nlog == s_cur->logcap) {
        int ncap = s_cur->logcap ? s_cur->logcap * 2 : 64;
        int *nd = realloc(s_cur->ld, (size_t)ncap * sizeof *nd);
        int64_t *nc = realloc(s_cur->lc, (size_t)ncap * sizeof *nc);
        if (nd) s_cur->ld = nd;
        if (nc) s_cur->lc = nc;
        if (!nd || !nc) return;
        s_cur->logcap = ncap;
    }
    s_cur->ld[s_cur->nlog] = day;
    s_cur->lc[s_cur->nlog] = cents;
    s_cur->nlog++;
}

static void on_snap(const char *date, int64_t target, void *user)
{
    int day;
    (void)user;
    if (!s_cur || date_to_days(date, &day) != 0) return;
    if (s_cur->nsnap == s_cur->snapcap) {
        int ncap = s_cur->snapcap ? s_cur->snapcap * 2 : 64;
        int *nd = realloc(s_cur->sd, (size_t)ncap * sizeof *nd);
        int64_t *nc = realloc(s_cur->st, (size_t)ncap * sizeof *nc);
        if (nd) s_cur->sd = nd;
        if (nc) s_cur->st = nc;
        if (!nd || !nc) return;
        s_cur->snapcap = ncap;
    }
    s_cur->sd[s_cur->nsnap] = day;
    s_cur->st[s_cur->nsnap] = target;
    s_cur->nsnap++;
}

/* Como foi cada dia de cada meta desde que ela foi criada. A meta de hoje é guardada a cada
 * atualização, então o que vale no fim do dia fica no histórico, mesmo que a meta seja editada depois. */
static void refresh_goal_history(void)
{
    char today_iso[11];
    days_to_date(g_today, today_iso);

    if (g_histcap < g_ngoals) {
        int ncap = g_ngoals + 8;
        History *p = realloc(g_hist, (size_t)ncap * sizeof *p);
        if (!p) return;
        g_hist = p;
        g_histcap = ncap;
    }
    if (g_gdatacap < g_ngoals) {
        int ncap = g_ngoals + 8;
        GoalData *p = realloc(g_gdata, (size_t)ncap * sizeof *p);
        if (!p) return;
        memset(p + g_gdatacap, 0, (size_t)(ncap - g_gdatacap) * sizeof *p);
        g_gdata = p;
        g_gdatacap = ncap;
    }

    for (int i = 0; i < g_ngoals; i++) {
        GoalData *gd = &g_gdata[i];
        Plan p;

        gd->nlog = 0;
        gd->nsnap = 0;
        s_cur = gd;

        plan_compute(&g_goals[i], g_today, &p);
        if (p.days_left >= 1 && p.per_day > 0)
            db_goal_day_set(g_db, g_goals[i].id, today_iso, p.per_day);

        db_goal_log_list(g_db, g_goals[i].id, on_log, NULL);
        db_goal_day_list(g_db, g_goals[i].id, on_snap, NULL);
        plan_history(&g_goals[i], g_today, gd->ld, gd->lc, gd->nlog, gd->sd, gd->st, gd->nsnap, &g_hist[i]);
    }
    s_cur = NULL;
    refresh_month_plan();
}

static void reload_goals(void)
{
    g_ngoals = 0;
    g_gpending_delete = 0;
    g_gpending_paid = 0;
    db_goal_list(g_db, on_goal, NULL);
    if (g_sel_goal && !find_goal(g_sel_goal)) g_sel_goal = 0;
    refresh_goal_progress();
    refresh_goal_history();
}

/* Qual dia a lista de lançamentos mostra: o selecionado (nas visões Mês e Dia) ou -1 para o mês todo
 * (visão Ano, ou visão Mês sem nenhum dia selecionado). */
static int list_scope_day(void)
{
    if (g_cal_view == 2) return effective_day();
    if (g_cal_view == 1 && g_sel_active) return g_cal_sel;
    return -1;
}

/* Quais lançamentos aparecem na lista (do mais recente para o mais antigo):
 * o mês todo, ou só o dia (visão Dia). */
static void rebuild_visible(void)
{
    char day_iso[11];
    int scope = list_scope_day();
    days_to_date(scope >= 0 ? scope : effective_day(), day_iso);

    if (g_viscap < g_n) {
        int ncap = g_n + 64;
        int *p = realloc(g_vis, (size_t)ncap * sizeof *p);
        if (!p) { g_nvis = 0; return; }
        g_vis = p;
        g_viscap = ncap;
    }
    g_nvis = 0;
    for (int i = g_n - 1; i >= 0; i--)      /* g_entries vem em ordem crescente de data */
        if (scope < 0 || strcmp(g_entries[i].date, day_iso) == 0)
            g_vis[g_nvis++] = i;
}

/* ---------- formulário ---------- */

static void set_form_date_from_sel(void)
{
    char iso[11];
    days_to_date(effective_day(), iso);
    iso_to_br(iso, g_fields[F_DATE].text);
    field_end(&g_fields[F_DATE]);
}

static void sync_form_date(void)
{
    if (g_editing_id == 0 && g_mode < 2) set_form_date_from_sel();
}

static void reset_form(void)
{
    g_fields[F_AMOUNT].text[0] = '\0';
    g_fields[F_CATEGORY].text[0] = '\0';
    g_fields[F_DESC].text[0] = '\0';
    set_form_date_from_sel();
}

static void reset_goal_form(void)
{
    for (int i = 0; i < GF_COUNT; i++) g_gfields[i].text[0] = '\0';
}

/* Muda o dia/mês de referência do calendário, recarregando o mês se for outro. */
static void set_anchor(int days)
{
    int y, m, d;
    int lo = ymd_to_days(1900, 1, 1), hi = ymd_to_days(2200, 12, 31);
    if (days < lo) days = lo;
    if (days > hi) days = hi;

    g_cal_sel = days;
    days_to_ymd(days, &y, &m, &d);
    if (y != g_year || m != g_month) {
        g_year = y;
        g_month = m;
        g_escroll = 0;
        reload();
    }
}

/* Seleciona um dia: o calendário, o formulário, as listas e o painel "Fazer por dia" seguem junto. */
static void set_sel(int days)
{
    set_anchor(days);
    g_sel_active = 1;
    sync_form_date();
}

/* Desfaz a seleção: o mês continua à vista, mas nenhum dia fica marcado. */
static void clear_sel(void)
{
    g_sel_active = 0;
    sync_form_date();
}

/* Avança ou volta uma unidade da visão atual: ano, mês ou dia. */
static void shift_sel(int delta)
{
    int y, m, d;

    if (g_cal_view == 2) {
        set_sel(effective_day() + delta);
        return;
    }

    days_to_ymd(g_cal_sel, &y, &m, &d);
    if (g_cal_view == 0) {
        y += delta;
    } else {
        m += delta;
        if (m < 1)  { m = 12; y--; }
        if (m > 12) { m = 1;  y++; }
    }
    if (y < 1900) y = 1900;
    if (y > 2200) y = 2200;
    if (d > days_in_month(y, m)) d = days_in_month(y, m);

    set_anchor(ymd_to_days(y, m, d));
    sync_form_date();            /* com um dia selecionado, ele acompanha a navegação */
}

/* Virou o dia com o programa aberto: se hoje era o dia selecionado, a seleção vai para o novo hoje;
 * sem nenhum dia selecionado, o mês à vista acompanha (se era o mês de ontem). */
static void follow_new_day(int old_today)
{
    if (g_sel_active && g_cal_sel == old_today) {
        set_sel(g_today);
    } else if (!g_sel_active) {
        int y1, m1, d1, y2, m2, d2;
        days_to_ymd(g_cal_sel, &y1, &m1, &d1);
        days_to_ymd(old_today, &y2, &m2, &d2);
        if (y1 == y2 && m1 == m2) set_anchor(g_today);
    }
}

static void set_mode(int m)
{
    if (m < 0 || m > 3) return;

    /* trocar entre lançamento e meta encerra a edição atual, em vez de deixar o formulário travado */
    if (g_editing_id > 0 && m >= 2) { g_editing_id = 0; reset_form(); }
    if (g_gediting_id > 0 && m < 2) { g_gediting_id = 0; reset_goal_form(); }

    if (m == g_mode) return;
    g_mode = m;
    g_focus = -1;
    g_msg[0] = '\0';
}

static void cancel_progress(void)
{
    g_gprogress_id = 0;
    if (g_focus == GF_PROG) g_focus = -1;
}

/* ----- lançamentos ----- */

static void cancel_edit(void)
{
    g_editing_id = 0;
    g_focus = -1;
    reset_form();
    set_msg("Edição cancelada.", C_MUTED);
}

static void start_edit(const Entry *src)
{
    Entry e = *src;

    if (g_gediting_id > 0) { g_gediting_id = 0; reset_goal_form(); }
    cancel_progress();

    g_editing_id = e.id;
    g_mode = e.kind;
    g_epending_delete = 0;

    iso_to_br(e.date, g_fields[F_DATE].text);
    snprintf(g_fields[F_AMOUNT].text, sizeof g_fields[F_AMOUNT].text, "%lld,%02lld",
             (long long)(e.amount_cents / 100), (long long)(e.amount_cents % 100));
    snprintf(g_fields[F_CATEGORY].text, sizeof g_fields[F_CATEGORY].text, "%s", e.category);
    snprintf(g_fields[F_DESC].text, sizeof g_fields[F_DESC].text, "%s",
             strcmp(e.description, "-") == 0 ? "" : e.description);
    for (int i = 0; i < F_COUNT; i++) field_end(&g_fields[i]);

    g_focus = F_AMOUNT;
    set_msg("Editando lançamento. Esc cancela.", C_BLUE);
}

/* Lê e valida o formulário de lançamento. Retorna 0 se está tudo certo. */
static int read_form(Entry *e)
{
    memset(e, 0, sizeof *e);
    e->kind = g_mode;

    for (int i = 0; i < F_COUNT; i++) trim(g_fields[i].text);

    if (br_to_iso(g_fields[F_DATE].text, e->date) != 0) {
        set_msg("Data inválida. Use DD-MM-AAAA (ex: 20-11-2026).", C_RED);
        return 1;
    }
    if (parse_money(g_fields[F_AMOUNT].text, &e->amount_cents) != 0) {
        set_msg("Valor inválido. Ex: 45,90 (maior que zero).", C_RED);
        return 1;
    }
    if (g_fields[F_CATEGORY].text[0] == '\0') {
        set_msg("Preencha a categoria.", C_RED);
        return 1;
    }
    snprintf(e->category, sizeof e->category, "%s", g_fields[F_CATEGORY].text);
    snprintf(e->description, sizeof e->description, "%s",
             g_fields[F_DESC].text[0] ? g_fields[F_DESC].text : "-");
    return 0;
}

/* Compara nomes sem diferenciar maiúsculas de minúsculas (letras ASCII) e ignorando espaços nas pontas. */
static int same_name(const char *a, const char *b)
{
    size_t la, lb;
    while (*a == ' ') a++;
    while (*b == ' ') b++;
    la = strlen(a);
    lb = strlen(b);
    while (la > 0 && a[la - 1] == ' ') la--;
    while (lb > 0 && b[lb - 1] == ' ') lb--;
    if (la == 0 || la != lb) return 0;
    for (size_t i = 0; i < la; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}

/* Meta ou dívida que um lançamento desta categoria alimenta, pelo nome:
 * uma despesa na categoria "Cartão" paga a dívida "Cartão"; uma receita conta para a meta de ganho de mesmo nome. */
static const Goal *linked_goal(int entry_kind, const char *category)
{
    int want = entry_kind == KIND_DESPESA ? GOAL_DIVIDA : GOAL_GANHO;
    for (int i = 0; i < g_ngoals; i++)
        if (g_goals[i].kind == want && same_name(g_goals[i].name, category))
            return &g_goals[i];
    return NULL;
}

/* Uma meta de ganho aceita receitas do próprio mês mesmo antes do "Contar desde".
 * É o caso das receitas de 01 e 02/12 numa meta criada em 03/12. */
static int accepts_date(const Goal *g, const char *date_iso)
{
    if (strcmp(date_iso, g->created) >= 0) return 1;
    if (g->kind != GOAL_GANHO) return 0;
    if (strncmp(date_iso, g->created, 7) != 0) return 0;     /* só no mesmo mês */

    /* uma meta criada depois não "rouba" receitas de uma meta mais antiga */
    for (int i = 0; i < g_ngoals; i++) {
        if (&g_goals[i] == g || g_goals[i].kind != GOAL_GANHO) continue;
        if (strcmp(g_goals[i].created, g->created) < 0) return 0;
    }
    return 1;
}

/* Quanto falta para a meta do dia, na data do lançamento:
 * (o que falta agora + o que já foi feito naquele dia) / dias até o prazo, menos o que já foi feito. */
static int64_t goal_day_need(const Goal *g, int entry_day)
{
    char iso[11];
    int deadline_day, days_left;
    int64_t done_on = 0, remaining, start, per, need;

    if (g->done_cents >= g->target_cents) return 0;
    if (date_to_days(g->deadline, &deadline_day) != 0) return 0;
    days_left = deadline_day - entry_day + 1;
    if (days_left <= 0) return 0;

    days_to_date(entry_day, iso);
    if (db_goal_done_on(g_db, g->id, iso, &done_on) != 0) done_on = 0;

    remaining = g->target_cents - g->done_cents;
    start = remaining + done_on;
    if (start <= 0) return 0;
    per = (start + days_left / 2) / days_left;
    need = per - done_on;
    if (need < 0) need = 0;
    if (need > remaining) need = remaining;
    return need;
}

/* Credita uma parte a uma meta, mantendo a cópia em memória em sincronia. */
static int give_goal(int i, int64_t cents, const char *date_iso, int entry_id)
{
    int updated = 0;

    if (cents <= 0 || i < 0 || i >= g_ngoals) return 0;
    if (db_goal_add_progress(g_db, g_goals[i].id, cents, date_iso, entry_id, &updated) != 0 || !updated)
        return 0;
    g_goals[i].done_cents += cents;
    return 1;
}

/* Reparte "left" entre os candidatos na proporção de w[], sem ultrapassar o que falta em cada meta. */
static int give_proportional(const int *idx, int64_t *w, int n,
                             int64_t *left, const char *date_iso, int entry_id)
{
    int any = 0;

    for (int guard = 0; guard < 64 && *left > 0; guard++) {
        int64_t total_w = 0, given = 0;
        int last = -1;

        for (int k = 0; k < n; k++) {
            if (w[k] <= 0) continue;
            if (g_goals[idx[k]].done_cents >= g_goals[idx[k]].target_cents) { w[k] = 0; continue; }
            total_w += w[k];
            last = k;
        }
        if (last < 0 || total_w <= 0) return any;

        for (int k = 0; k < n; k++) {
            int64_t rem, share;
            if (w[k] <= 0) continue;
            rem = g_goals[idx[k]].target_cents - g_goals[idx[k]].done_cents;
            if (rem <= 0) { w[k] = 0; continue; }
            share = (k == last) ? (*left - given) : (*left * w[k] / total_w);
            if (share > rem) share = rem;
            if (share <= 0) continue;
            if (!give_goal(idx[k], share, date_iso, entry_id)) return any;
            given += share;
            any = 1;
            if (share >= rem) w[k] = 0;
        }
        if (given <= 0) return any;
        *left -= given;
    }
    return any;
}

/* Atribui o valor de um lançamento às metas/dívidas, supondo que ele ainda não tenha
 * sido contado em nenhuma. Retorna 1 se algo foi atribuído.
 *  - categoria com o nome de uma meta/dívida: é toda dela;
 *  - receita genérica: primeiro cobre a meta do dia de cada meta/dívida (ganhos e dívidas);
 *    o que sobrar paga dívidas vencidas, depois vai para as metas de ganho e, por fim,
 *    para as demais dívidas. Assim, ao bater a meta do dia, as dívidas também são supridas. */
static int distribute_amount(const Entry *e, int64_t amount)
{
    const Goal *lg;
    int entry_day = 0, any = 0, n = 0;
    int idx[64];
    int64_t need[64], total_need = 0, left, given;

    if (amount <= 0) return 0;
    {
        char today_iso[11];
        days_to_date(g_today, today_iso);
        if (strcmp(e->date, today_iso) > 0) return 0;   /* futuro: conta quando o dia chegar */
    }
    if (date_to_days(e->date, &entry_day) != 0) return 0;

    lg = linked_goal(e->kind, e->category);
    if (lg) {
        int gi = (int)(lg - g_goals);

        /* uma despesa anterior ao início da dívida não a paga */
        if (e->kind == KIND_DESPESA && strcmp(e->date, lg->created) < 0) return 0;
        /* uma receita anterior ao início da meta conta, desde que no mesmo mês */
        if (e->kind == KIND_RECEITA && !accepts_date(lg, e->date)) return 0;
        if (e->kind == KIND_DESPESA) {
            /* a despesa pode ser maior que o que falta (ex.: o valor integral da dívida),
             * mas só credita o que ainda falta para não passar da meta */
            int64_t rem = lg->target_cents - lg->done_cents;
            if (rem <= 0) return 0;
            if (amount > rem) amount = rem;
        }
        return give_goal(gi, amount, e->date, e->id);
    }
    if (e->kind != KIND_RECEITA) return 0;

    /* 1) o que cada meta/dívida ainda precisa para cumprir o dia */
    for (int i = 0; i < g_ngoals && n < 64; i++) {
        int64_t nd;
        if (!accepts_date(&g_goals[i], e->date)) continue;
        nd = goal_day_need(&g_goals[i], entry_day);
        if (nd <= 0) continue;
        idx[n] = i;
        need[n] = nd;
        total_need += nd;
        n++;
    }
    given = 0;
    if (n > 0) {
        int64_t cap = amount < total_need ? amount : total_need;
        for (int k = 0; k < n; k++) {
            int64_t share = (k == n - 1) ? (cap - given) : (cap * need[k] / total_need);
            int64_t rem = g_goals[idx[k]].target_cents - g_goals[idx[k]].done_cents;
            if (share > need[k]) share = need[k];
            if (share > rem) share = rem;
            if (share <= 0) continue;
            if (give_goal(idx[k], share, e->date, e->id)) {
                given += share;
                any = 1;
            }
        }
    }
    left = amount - given;
    if (left <= 0) return any;

    /* 2) sobra: dívidas vencidas (mais antigas primeiro), metas de ganho, demais dívidas */
    for (int pass = 0; pass < 3 && left > 0; pass++) {
        int cidx[64], cn = 0;
        int64_t cw[64];

        for (int i = 0; i < g_ngoals && cn < 64; i++) {
            const Goal *g = &g_goals[i];
            int dd = 0, overdue, wanted;
            int64_t rem, w;

            if (g->done_cents >= g->target_cents) continue;
            if (!accepts_date(g, e->date)) continue;
            overdue = (date_to_days(g->deadline, &dd) == 0 && dd < entry_day);
            if (pass == 0) wanted = g->kind == GOAL_DIVIDA && overdue;
            else if (pass == 1) wanted = g->kind == GOAL_GANHO;
            else wanted = g->kind == GOAL_DIVIDA && !overdue;
            if (!wanted) continue;

            rem = g->target_cents - g->done_cents;
            if (rem <= 0) continue;
            w = goal_day_need(g, entry_day);
            if (w <= 0) w = rem;
            cidx[cn] = i;
            cw[cn] = w;
            cn++;
        }
        if (cn == 0) continue;

        if (pass == 0) {
            /* ordena as dívidas vencidas pela data limite e paga a mais antiga primeiro */
            for (int a = 1; a < cn; a++) {
                int ci = cidx[a], da = 0, db2;
                int64_t cwi = cw[a];
                int b = a - 1;
                date_to_days(g_goals[ci].deadline, &da);
                while (b >= 0) {
                    date_to_days(g_goals[cidx[b]].deadline, &db2);
                    if (db2 <= da) break;
                    cidx[b + 1] = cidx[b];
                    cw[b + 1] = cw[b];
                    b--;
                }
                cidx[b + 1] = ci;
                cw[b + 1] = cwi;
            }
            for (int k = 0; k < cn && left > 0; k++) {
                int64_t rem = g_goals[cidx[k]].target_cents - g_goals[cidx[k]].done_cents;
                int64_t share = left < rem ? left : rem;
                if (share > 0 && give_goal(cidx[k], share, e->date, e->id)) {
                    left -= share;
                    any = 1;
                }
            }
        } else if (give_proportional(cidx, cw, cn, &left, e->date, e->id)) {
            any = 1;
        }
    }
    return any;
}

/* Refaz a distribuição do dia informado em diante (o gasto de cada dia abate a receita daquele dia). */
static void reallocate_from(int from_day);

static void save_entry(void)
{
    Entry e;
    int day = 0;

    if (read_form(&e) != 0) return;
    date_to_days(e.date, &day);

    if (g_editing_id > 0) {
        Entry old;
        int have_old = db_entry_get(g_db, g_editing_id, &old) == 0;
        int updated = 0;
        e.id = g_editing_id;
        if (db_update(g_db, &e, &updated) != 0) {
            set_msg("Erro ao atualizar no banco de dados.", C_RED);
            return;
        }
        if (updated) {
            int from = day, old_day = 0;
            db_entry_progress_clear(g_db, e.id);      /* o lançamento mudou de data/valor */
            if (have_old && date_to_days(old.date, &old_day) == 0 && old_day < from)
                from = old_day;
            reallocate_from(from);
        }
        g_editing_id = 0;
        g_focus = -1;
        reset_form();
        set_msg(updated ? "Lançamento atualizado." : "Esse lançamento não existe mais.",
                updated ? C_GREEN : C_RED);
    } else {
        if (db_add(g_db, &e) != 0) {
            set_msg("Erro ao salvar no banco de dados.", C_RED);
            return;
        }
        e.id = (int)db_last_insert_id(g_db);
        reallocate_from(day);
        g_fields[F_AMOUNT].text[0] = '\0';
        g_fields[F_DESC].text[0] = '\0';
        g_focus = F_AMOUNT;
        set_msg("Lançamento salvo.", C_GREEN);
    }

    reload_goals();          /* o que a receita somou às metas aparece no "Fazer por dia" */
    reload();
    set_sel(day);          /* o calendário vai para o dia do lançamento */
}

/* ----- metas e dívidas ----- */

static void cancel_goal_edit(void)
{
    g_gediting_id = 0;
    reset_goal_form();
    g_focus = -1;
    set_msg("Edição cancelada.", C_MUTED);
}

static void start_goal_edit(const Goal *src)
{
    Goal gl = *src;

    if (g_editing_id > 0) { g_editing_id = 0; reset_form(); }
    cancel_progress();

    g_gediting_id = gl.id;
    g_mode = 2 + gl.kind;
    g_gpending_delete = 0;
    g_gpending_paid = 0;

    snprintf(g_gfields[GF_NAME].text, sizeof g_gfields[GF_NAME].text, "%s", gl.name);
    snprintf(g_gfields[GF_TARGET].text, sizeof g_gfields[GF_TARGET].text, "%lld,%02lld",
             (long long)(gl.target_cents / 100), (long long)(gl.target_cents % 100));
    iso_to_br(gl.deadline, g_gfields[GF_DEADLINE].text);
    iso_to_br(gl.created, g_gfields[GF_START].text);
    snprintf(g_gfields[GF_DONE].text, sizeof g_gfields[GF_DONE].text, "%lld,%02lld",
             (long long)(gl.done_cents / 100), (long long)(gl.done_cents % 100));
    for (int i = 0; i < GF_COUNT; i++) field_end(&g_gfields[i]);

    g_focus = GF_NAME;
    set_msg("Editando. Esc cancela.", C_BLUE);
}

static int read_goal_form(Goal *gl)
{
    memset(gl, 0, sizeof *gl);
    gl->kind = g_mode - 2;
    for (int i = 0; i < GF_COUNT; i++) trim(g_gfields[i].text);

    if (g_gfields[GF_NAME].text[0] == '\0') {
        set_msg("Dê um nome para a meta ou dívida.", C_RED);
        return 1;
    }
    snprintf(gl->name, sizeof gl->name, "%s", g_gfields[GF_NAME].text);

    if (parse_money(g_gfields[GF_TARGET].text, &gl->target_cents) != 0) {
        set_msg("Valor total inválido. Ex: 5000,00", C_RED);
        return 1;
    }
    if (br_to_iso(g_gfields[GF_DEADLINE].text, gl->deadline) != 0) {
        set_msg("Data limite inválida. Use DD-MM-AAAA.", C_RED);
        return 1;
    }
    if (g_gfields[GF_START].text[0] == '\0') {
        days_to_date(g_today, gl->created);                      /* vazio = hoje */
    } else if (br_to_iso(g_gfields[GF_START].text, gl->created) != 0) {
        set_msg("Data de início inválida. Use DD-MM-AAAA ou deixe vazio (hoje).", C_RED);
        return 1;
    }
    {
        int start_day = 0, deadline_day = 0;
        date_to_days(gl->created, &start_day);
        date_to_days(gl->deadline, &deadline_day);
        if (start_day > g_today) {
            set_msg("A data de início não pode ser no futuro.", C_RED);
            return 1;
        }
        if (start_day > deadline_day) {
            set_msg("A data de início precisa ser antes do prazo.", C_RED);
            return 1;
        }
    }
    if (parse_money0(g_gfields[GF_DONE].text, &gl->done_cents) != 0) {
        set_msg("Valor já alcançado inválido. Ex: 200,00", C_RED);
        return 1;
    }
    return 0;
}

static void sync_linked_entries(void);

static void save_goal(void)
{
    Goal gl;
    if (read_goal_form(&gl) != 0) return;

    if (g_gediting_id > 0) {
        int updated = 0;
        gl.id = g_gediting_id;
        if (db_goal_update(g_db, &gl, &updated) != 0) {
            set_msg("Erro ao atualizar no banco de dados.", C_RED);
            return;
        }
        if (updated) db_goal_day_clear(g_db, gl.id);     /* início, valor ou prazo mudaram: recalcula os dias */
        g_gediting_id = 0;
        set_msg(updated ? "Alterações salvas." : "Esse item não existe mais.",
                updated ? C_GREEN : C_RED);
    } else {
        if (db_goal_add(g_db, &gl) != 0) {
            set_msg("Erro ao salvar no banco de dados.", C_RED);
            return;
        }
        set_msg(gl.kind == GOAL_GANHO ? "Meta salva." : "Dívida salva.", C_GREEN);
    }
    reset_goal_form();
    g_focus = -1;
    reload_goals();
    reallocate_from(0);       /* metas/dívidas novas ou alteradas recebem os lançamentos existentes */
    reload_goals();
}

static Entry *s_all;
static int s_nall, s_allcap;

static void on_all_entry(const Entry *e, void *user)
{
    (void)user;
    if (s_nall == s_allcap) {
        int ncap = s_allcap ? s_allcap * 2 : 256;
        Entry *p = realloc(s_all, (size_t)ncap * sizeof *p);
        if (!p) return;
        s_all = p;
        s_allcap = ncap;
    }
    s_all[s_nall++] = *e;
}

static void load_all_entries(void)
{
    s_nall = 0;
    db_entry_list_all(g_db, on_all_entry, NULL);
}

static int day_cmp(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

/* Atribui um dia inteiro. O gasto do dia abate a receita do dia antes de ela ser contada
 * nas metas; despesas na categoria de uma dívida também pagam essa dívida. */
static void allocate_day(int day)
{
    int64_t exp_total = 0, rev_total = 0, reduction = 0, assigned = 0;
    int nrev = 0, k = 0;

    if (day > g_today) return;

    /* 1) despesas na categoria de uma dívida pagam essa dívida */
    for (int i = 0; i < s_nall; i++) {
        const Entry *e = &s_all[i];
        const Goal *lg;
        int d = 0;

        if (date_to_days(e->date, &d) != 0 || d != day) continue;
        if (e->kind != KIND_DESPESA) continue;
        lg = linked_goal(KIND_DESPESA, e->category);
        if (lg && strcmp(e->date, lg->created) >= 0)
            distribute_amount(e, e->amount_cents);
    }

    /* 2) gasto total do dia (todas as despesas) e receita total */
    for (int i = 0; i < s_nall; i++) {
        const Entry *e = &s_all[i];
        int d = 0;

        if (date_to_days(e->date, &d) != 0 || d != day) continue;
        if (e->kind == KIND_DESPESA) {
            exp_total += e->amount_cents;
        } else {
            rev_total += e->amount_cents;
            nrev++;
        }
    }
    if (rev_total <= 0) return;

    reduction = exp_total < rev_total ? exp_total : rev_total;

    /* 3) a receita entra já líquida do gasto do dia */
    for (int i = 0; i < s_nall && k < nrev; i++) {
        const Entry *e = &s_all[i];
        int d = 0;
        int64_t red, amount;

        if (date_to_days(e->date, &d) != 0 || d != day || e->kind != KIND_RECEITA) continue;
        red = (k == nrev - 1) ? (reduction - assigned)
                              : (reduction * e->amount_cents / rev_total);
        if (red < 0) red = 0;
        if (red > e->amount_cents) red = e->amount_cents;
        if (assigned + red > reduction) red = reduction - assigned;
        if (red < 0) red = 0;
        assigned += red;
        amount = e->amount_cents - red;
        if (amount > 0) distribute_amount(e, amount);
        k++;
    }
}

static void clear_day_entries(int day)
{
    for (int i = 0; i < s_nall; i++) {
        int d = 0;
        if (date_to_days(s_all[i].date, &d) != 0 || d != day) continue;
        db_entry_progress_clear(g_db, s_all[i].id);
    }
}

/* Refaz do dia informado em diante, em ordem, para o que foi feito num dia continuar
 * batendo com a meta dos dias seguintes. */
static void reallocate_from(int from_day)
{
    int *days, nd = 0;

    load_all_entries();
    days = malloc((size_t)(s_nall > 0 ? s_nall : 1) * sizeof *days);
    if (!days) return;

    for (int i = 0; i < s_nall; i++) {
        int d = 0, seen = 0;
        if (date_to_days(s_all[i].date, &d) != 0) continue;
        if (d < from_day || d > g_today) continue;
        for (int j = 0; j < nd; j++) if (days[j] == d) { seen = 1; break; }
        if (!seen) days[nd++] = d;
    }
    if (nd == 0) { free(days); return; }
    qsort(days, (size_t)nd, sizeof *days, day_cmp);

    if (sqlite3_exec(g_db, "BEGIN;", NULL, NULL, NULL) != SQLITE_OK) { free(days); return; }

    /* tira tudo o que esses dias somaram e recarrega os totais antes de redistribuir */
    for (int j = 0; j < nd; j++) clear_day_entries(days[j]);
    reload_goals();

    for (int j = 0; j < nd; j++) {
        char iso[11];
        allocate_day(days[j]);
        days_to_date(days[j], iso);
        db_day_done_set(g_db, iso);
    }
    if (sqlite3_exec(g_db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK)
        sqlite3_exec(g_db, "ROLLBACK;", NULL, NULL, NULL);
    free(days);
}

/* Dias novos (por exemplo, um lançamento futuro que chegou) ainda não distribuídos. */
static void sync_linked_entries(void)
{
    int start = 0, found = 0;

    load_all_entries();
    for (int i = 0; i < s_nall; i++) {
        char iso[11];
        int d = 0, done = 0;

        if (date_to_days(s_all[i].date, &d) != 0 || d > g_today) continue;
        days_to_date(d, iso);
        if (db_day_done_get(g_db, iso, &done) != 0 || done) continue;
        if (!found || d < start) { start = d; found = 1; }
    }
    if (found) reallocate_from(start);
    reload_goals();
}

/* Refaz uma única vez a distribuição de todos os lançamentos, agora abatendo o gasto de
 * cada dia da receita daquele dia. O "PRAGMA user_version" evita repetir a cada abertura. */
static void migrate_entry_progress(void)
{
    int version = 0, *days, nd = 0;

    if (db_user_version(g_db, &version) != 0 || version >= 3) return;
    if (db_reset_entry_progress(g_db) != 0) return;

    reload_goals();
    load_all_entries();

    days = malloc((size_t)(s_nall > 0 ? s_nall : 1) * sizeof *days);
    if (!days) return;
    for (int i = 0; i < s_nall; i++) {
        int d = 0, seen = 0;
        if (date_to_days(s_all[i].date, &d) != 0 || d > g_today) continue;
        for (int j = 0; j < nd; j++) if (days[j] == d) { seen = 1; break; }
        if (!seen) days[nd++] = d;
    }
    qsort(days, (size_t)nd, sizeof *days, day_cmp);

    /* tudo numa transação só: se o programa for fechado no meio nada fica pela metade
     * e a migração roda de novo na próxima abertura */
    if (sqlite3_exec(g_db, "BEGIN;", NULL, NULL, NULL) != SQLITE_OK) { free(days); return; }

    for (int j = 0; j < nd; j++) {
        char iso[11];
        allocate_day(days[j]);
        days_to_date(days[j], iso);
        db_day_done_set(g_db, iso);
    }

    if (db_set_user_version(g_db, 3) != 0 || sqlite3_exec(g_db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK) {
        sqlite3_exec(g_db, "ROLLBACK;", NULL, NULL, NULL);
        free(days);
        return;
    }
    free(days);
    reload_goals();
}

static void start_progress(int id)
{
    g_gprogress_id = id;
    g_gpending_delete = 0;
    g_gpending_paid = 0;
    g_gprog.text[0] = '\0';
    g_gprog.cursor = 0;
    g_focus = GF_PROG;
}

static void confirm_progress(void)
{
    int64_t cents;
    int updated = 0;

    trim(g_gprog.text);
    if (parse_money(g_gprog.text, &cents) != 0) {
        set_msg("Valor inválido. Ex: 200,00 (maior que zero).", C_RED);
        return;
    }
    char iso[11];
    days_to_date(progress_day(), iso);
    if (db_goal_add_progress(g_db, g_gprogress_id, cents, iso, 0, &updated) != 0) {
        set_msg("Erro ao registrar o valor.", C_RED);
        return;
    }
    set_msg(updated ? "Valor registrado." : "Esse item não existe mais.",
            updated ? C_GREEN : C_RED);
    cancel_progress();
    reload_goals();
}

/* Soma das despesas de quitação já registradas para esta dívida. */
static int64_t quit_paid_cents(const Goal *gl)
{
    sqlite3_stmt *st;
    int64_t sum = 0;
    const char *sql =
        "SELECT COALESCE(SUM(amount_cents), 0) FROM entries "
        "WHERE kind = ? AND category = ? AND description = ?;";

    if (sqlite3_prepare_v2(g_db, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int(st, 1, KIND_DESPESA);
    sqlite3_bind_text(st, 2, gl->name, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, "Quitação", -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st) == SQLITE_ROW)
        sum = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return sum;
}

/* Quitações já registradas para esta dívida (descrição "Quitação"): guarda os ids em ids[]
 * e devolve, em min_day, a data mais antiga (-1 se não existe nenhuma). */
static int quit_entries(const Goal *gl, int *ids, int max, int *min_day)
{
    sqlite3_stmt *st;
    int n = 0;

    *min_day = -1;
    if (sqlite3_prepare_v2(g_db,
            "SELECT id, date FROM entries WHERE kind = ? AND category = ? AND description = ?;",
            -1, &st, NULL) != SQLITE_OK)
        return 0;
    sqlite3_bind_int(st, 1, KIND_DESPESA);
    sqlite3_bind_text(st, 2, gl->name, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, "Quitação", -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *txt = sqlite3_column_text(st, 1);
        int d = 0;

        if (ids && n < max) ids[n] = sqlite3_column_int(st, 0);
        n++;
        if (txt && date_to_days((const char *)txt, &d) == 0 && (*min_day < 0 || d < *min_day))
            *min_day = d;
    }
    sqlite3_finalize(st);
    return n;
}

/* Registra a quitação no dia que está sendo exibido (hoje, se nenhum dia estiver selecionado):
 * uma despesa com o nome da dívida e o valor integral. A despesa paga a dívida (categoria igual
 * ao nome) e abate a receita daquele dia. Se já havia uma quitação em outro dia, ela muda de dia. */
static void mark_goal_paid(int id)
{
    const Goal *gl = find_goal(id);
    Entry e;
    int ids[256], n, min_day, day, from, start = 0;
    char iso[11], br[11], money[48], msg[128];

    if (!gl || gl->kind != GOAL_DIVIDA) return;
    if (strlen(gl->name) >= sizeof e.category) {
        set_msg("O nome da dívida é longo demais para registrar o pagamento.", C_RED);
        return;
    }

    day = progress_day();
    if (date_to_days(gl->created, &start) == 0 && day < start) {
        set_msg("A dívida começa depois desse dia. Ajuste o início em Editar.", C_RED);
        return;
    }
    days_to_date(day, iso);
    iso_to_br(iso, br);

    n = quit_entries(gl, ids, (int)(sizeof ids / sizeof *ids), &min_day);
    if (n == 1 && min_day == day &&
        quit_paid_cents(gl) == gl->target_cents && gl->done_cents >= gl->target_cents) {
        set_msg("Essa dívida já está quitada nesse dia.", C_MUTED);
        return;
    }

    /* uma dívida é paga uma única vez: a quitação existente é refeita no dia escolhido */
    for (int i = 0; i < n && i < (int)(sizeof ids / sizeof *ids); i++) {
        int removed = 0;
        db_delete(g_db, ids[i], &removed);
    }

    memset(&e, 0, sizeof e);
    snprintf(e.date, sizeof e.date, "%s", iso);
    snprintf(e.category, sizeof e.category, "%s", gl->name);
    snprintf(e.description, sizeof e.description, "%s", "Quitação");
    e.amount_cents = gl->target_cents;      /* o valor integral da dívida */
    e.kind = KIND_DESPESA;

    if (db_add(g_db, &e) != 0) {
        set_msg("Erro ao registrar o pagamento.", C_RED);
        return;
    }

    from = (min_day >= 0 && min_day < day) ? min_day : day;
    reallocate_from(from);
    reload_goals();
    reload();
    set_sel(day);

    format_money(gl->target_cents, money, sizeof money);
    if (n > 0 && min_day != day)
        snprintf(msg, sizeof msg, "Quitação de %s movida para %s.", money, br);
    else if (n > 0)
        snprintf(msg, sizeof msg, "Quitação de %s ajustada em %s.", money, br);
    else
        snprintf(msg, sizeof msg, "Dívida paga: despesa de %s registrada em %s.", money, br);
    set_msg(msg, C_GREEN);
}

/* Botão "+" de uma categoria: prepara um novo lançamento nela, com a data de hoje. */
static void begin_new_in_category(int kind, const char *category)
{
    char iso[11], text[96];

    if (g_gediting_id > 0) cancel_goal_edit();
    if (g_editing_id > 0) cancel_edit();
    cancel_progress();

    g_mode = kind;                                   /* 0 despesa, 1 receita */
    g_fields[F_AMOUNT].text[0] = '\0';
    g_fields[F_DESC].text[0] = '\0';
    snprintf(g_fields[F_CATEGORY].text, sizeof g_fields[F_CATEGORY].text, "%s", category);
    days_to_date(g_today, iso);
    iso_to_br(iso, g_fields[F_DATE].text);
    for (int i = 0; i < F_COUNT; i++) field_end(&g_fields[i]);

    g_focus = F_AMOUNT;
    snprintf(text, sizeof text, "Novo em \"%.30s\", com a data de hoje. Digite o valor.", category);
    set_msg(text, C_BLUE);
}

static int button(Rectangle r, const char *label, Color base, float size, int enabled)
{
    Vector2 m = GetMousePosition();
    int hover = enabled && CheckCollisionPointRec(m, r);
    Color c = base;
    if (hover) c = (Color){ (unsigned char)(base.r * 8 / 10), (unsigned char)(base.g * 8 / 10),
                            (unsigned char)(base.b * 8 / 10), 255 };

    DrawRectangleRounded(r, 0.25f, 8, c);
    Vector2 sz = MeasureTextEx(g_font, label, size, 0.5f);
    draw_text(label, r.x + (r.width - sz.x) / 2, r.y + (r.height - sz.y) / 2, size, C_WHITE);

    return hover && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
}

static void handle_typing(Field *f)
{
    size_t len = strlen(f->text);
    if (f->cursor > len) f->cursor = len;

    int cp;
    while ((cp = GetCharPressed()) > 0) {
        if (cp < 32 || cp == 127) continue;
        int sz = 0;
        const char *u = CodepointToUTF8(cp, &sz);
        len = strlen(f->text);
        if (len + (size_t)sz <= f->max) {
            memmove(f->text + f->cursor + sz, f->text + f->cursor, len - f->cursor + 1);
            memcpy(f->text + f->cursor, u, (size_t)sz);
            f->cursor += (size_t)sz;
        }
    }

    len = strlen(f->text);
    if (IsKeyPressed(KEY_LEFT) || IsKeyPressedRepeat(KEY_LEFT))
        f->cursor = utf8_prev(f->text, f->cursor);
    if (IsKeyPressed(KEY_RIGHT) || IsKeyPressedRepeat(KEY_RIGHT))
        f->cursor = utf8_next(f->text, f->cursor, len);
    if (IsKeyPressed(KEY_HOME)) f->cursor = 0;
    if (IsKeyPressed(KEY_END)) f->cursor = len;

    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && f->cursor > 0) {
        size_t p = utf8_prev(f->text, f->cursor);
        memmove(f->text + p, f->text + f->cursor, len - f->cursor + 1);
        f->cursor = p;
        len = strlen(f->text);
    }
    if ((IsKeyPressed(KEY_DELETE) || IsKeyPressedRepeat(KEY_DELETE)) && f->cursor < len) {
        size_t n = utf8_next(f->text, f->cursor, len);
        memmove(f->text + f->cursor, f->text + n, len - n + 1);
    }
}

static void draw_field_ex(const Field *f, Rectangle r, const char *label, const char *hint, int focused)
{
    if (label) draw_text(label, r.x, r.y - 22, 15, C_MUTED);
    DrawRectangleRec(r, C_PANEL);
    DrawRectangleLinesEx(r, focused ? 2 : 1, focused ? C_BLUE : C_BORDER);

    if (f->text[0] == '\0' && !focused) {
        draw_text(hint, r.x + 12, r.y + 8, 18, C_BORDER);
        return;
    }

    size_t s, e;
    char vis[128], pre[128];
    field_view(f, r.width - 26, &s, &e);
    memcpy(vis, f->text + s, e - s);
    vis[e - s] = '\0';
    draw_text(vis, r.x + 12, r.y + 8, 18, C_TEXT);

    if (focused && ((int)(GetTime() * 2) % 2 == 0)) {
        size_t cn = cursor_of(f) - s;
        memcpy(pre, f->text + s, cn);
        pre[cn] = '\0';
        float cx = r.x + 12 + text_w(pre, 18) + 1;
        DrawRectangle((int)cx, (int)r.y + 8, 2, 20, C_TEXT);
    }
}

/* ---------- desenho: cabeçalho e formulário ---------- */

/* "prefixo ganhar R$ X · pagar R$ Y" */
static void draw_plan_line(float x, float y, float size, const char *prefix, int64_t gain, int64_t debt)
{
    char buf[64], seg[96];

    draw_text(prefix, x, y, size, C_MUTED);
    x += text_w(prefix, size) + 8;

    format_money(gain, buf, sizeof buf);
    snprintf(seg, sizeof seg, "ganhos %s", buf);
    draw_text(seg, x, y, size, C_GREEN);
    x += text_w(seg, size) + 10;

    draw_text("·", x, y, size, C_MUTED);
    x += text_w("·", size) + 10;

    format_money(debt, buf, sizeof buf);
    snprintf(seg, sizeof seg, "dívidas %s", buf);
    draw_text(seg, x, y, size, C_RED);
}

/* Valor curto para células pequenas: acima de R$ 1.000 sem os centavos. */
static void fmt_cell(int64_t cents, char *out, size_t size)
{
    format_money(cents, out, size);
    if (cents >= 100000) {
        size_t n = strlen(out);
        if (n > 3) out[n - 3] = '\0';
    }
}

/* Número sem "R$ " e, acima de 1.000, sem centavos: cabe nas células pequenas do calendário. */
static void fmt_num(int64_t cents, char *out, size_t size)
{
    char tmp[48];
    fmt_cell(cents, tmp, sizeof tmp);
    snprintf(out, size, "%s", tmp + 3);
}

static void draw_summary(float x, const char *label, int64_t cents, Color c)
{
    char buf[48];
    format_money(cents, buf, sizeof buf);
    draw_text(label, x, 8, 13, C_MUTED);
    draw_text(buf, x, 26, 22, c);
}

static void draw_header(void)
{
    char title[64], label[64];
    int y, m, d;

    DrawRectangle(0, 0, WIN_W, 60, C_PANEL);
    DrawRectangle(0, 60, WIN_W, 1, C_BORDER);
    draw_text("Controle Financeiro", 16, 16, 22, C_TEXT);

    /* navegação única: muda o ano, o mês ou o dia, conforme a visão do calendário */
    days_to_ymd(g_cal_view == 2 ? effective_day() : g_cal_sel, &y, &m, &d);
    if (g_cal_view == 0) snprintf(title, sizeof title, "%d", y);
    else if (g_cal_view == 1) snprintf(title, sizeof title, "%s %d", g_months[m - 1], y);
    else snprintf(title, sizeof title, "%02d-%02d-%d", d, m, y);

    draw_text(title, 284 + (140 - text_w(title, 18)) / 2, 19, 18, C_TEXT);
    if (button((Rectangle){ 250, 16, 30, 28 }, "<", C_BLUE, 16, 1)) shift_sel(-1);
    if (button((Rectangle){ 428, 16, 30, 28 }, ">", C_BLUE, 16, 1)) shift_sel(+1);
    if (button((Rectangle){ 466, 16, 56, 28 }, "Hoje", C_GRAY, 14, 1)) set_sel(g_today);

    int64_t saldo = g_income - g_expense;
    snprintf(label, sizeof label, "Receitas (%s)", g_months[g_month - 1]);
    draw_summary(640, label, g_income, C_GREEN);
    snprintf(label, sizeof label, "Despesas (%s)", g_months[g_month - 1]);
    draw_summary(850, label, g_expense, C_RED);
    snprintf(label, sizeof label, "Saldo (%s)", g_months[g_month - 1]);
    draw_summary(1060, label, saldo, saldo < 0 ? C_RED : C_BLUE);
}

/* ---- painel "Fazer por dia": o que fazer no dia exibido e o que já foi feito ---- */

/* Meta de um dia (o plano, ou o histórico se o dia já passou), somada por tipo, e o que foi feito nele
 * (day deve ser o dia exibido: é para ele que o "feito" de cada meta foi carregado). */
static void day_totals(int day, int64_t *tg, int64_t *td, int64_t *dg, int64_t *dd)
{
    *tg = *td = *dg = *dd = 0;
    if (day >= g_today) {
        plan_totals(g_goals, g_ngoals, g_today, day, day, tg, td);
    } else {
        for (int i = 0; i < g_ngoals && i < g_gdatacap; i++) {
            const GoalData *gd = &g_gdata[i];
            DayRec r;
            if (!plan_day_record(&g_goals[i], g_today, gd->ld, gd->lc, gd->nlog, gd->sd, gd->st, gd->nsnap, day, &r))
                continue;
            if (g_goals[i].kind == GOAL_GANHO) *tg += r.target; else *td += r.target;
        }
    }
    for (int i = 0; i < g_ngoals; i++) {
        if (g_goals[i].kind == GOAL_GANHO) *dg += g_goals[i].done_day_cents;
        else *dd += g_goals[i].done_day_cents;
    }
}

static void draw_value_row(float y, const char *label, int64_t cents, Color c)
{
    char buf[48];
    format_money(cents, buf, sizeof buf);
    draw_text(label, 32, y + 5, 13, C_MUTED);
    draw_text_right(buf, 300, y, 18, c);
}

/* Soma das despesas lançadas num dia (só o total, sem separar categorias). */
static int64_t day_expense_total(int day)
{
    char iso[11];
    int64_t total = 0;

    days_to_date(day, iso);
    if (db_day_total(g_db, iso, KIND_DESPESA, &total) != 0) total = 0;
    return total;
}

/* "Ganhos: R$ 40,00 de R$ 72,46" (ou só o feito, em dias passados) */
static void draw_kind_line(float y, const char *label, int64_t target, int64_t done, int show_target)
{
    char a[48], b[48], buf[110];

    draw_text(label, 32, y, 12, C_MUTED);
    format_money(done, a, sizeof a);
    if (!show_target) snprintf(buf, sizeof buf, "%s", a);
    else if (target == 0) {
        if (done > 0) snprintf(buf, sizeof buf, "%s", a);
        else snprintf(buf, sizeof buf, "sem meta");
    }
    else {
        format_money(target, b, sizeof b);
        snprintf(buf, sizeof buf, "%s de %s", a, b);
    }
    draw_text_right(buf, 300, y, 12, (target > 0 && done >= target) ? C_GREEN : C_TEXT);
}

/* O que falta num dia: a parte da meta ainda não feita mais as despesas do dia. */
static int64_t day_missing(int64_t meta, int64_t feito, int64_t desp)
{
    return (meta > feito ? meta - feito : 0) + desp;
}

static void draw_day_panel(void)
{
    int day = effective_day();
    int64_t tg = 0, td = 0, dg = 0, dd = 0;
    int64_t desp = day_expense_total(day);
    char iso[11], br[11], title[48];

    DrawRectangleRec((Rectangle){ 16, 534, 300, 178 }, C_PANEL);
    draw_text("FAZER POR DIA", 32, 546, 13, C_MUTED);

    days_to_date(day, iso);
    iso_to_br(iso, br);
    snprintf(title, sizeof title, "%s%s", day == g_today ? "Hoje · " : "", br);
    draw_text_right(title, 300, 546, 13, C_TEXT);

    if (g_ngoals == 0) {
        draw_text("Cadastre uma meta ou dívida para", 32, 570, 13, C_MUTED);
        draw_text("ver o que fazer em cada dia.", 32, 590, 13, C_MUTED);
        draw_value_row(628, "Despesas do dia", desp, desp > 0 ? C_RED : C_MUTED);
        return;
    }

    day_totals(day, &tg, &td, &dg, &dd);

    int64_t meta = tg + td, feito = dg + dd;
    /* as despesas do dia entram no que falta, além da meta ainda não feita */
    int64_t falta = day_missing(meta, feito, desp);
    int64_t credit = feito < meta ? feito : meta;
    int past = day < g_today;
    int future = day > g_today;

    draw_value_row(562, "Meta do dia", meta, C_TEXT);
    draw_value_row(584, "Despesas do dia", desp, desp > 0 ? C_RED : C_MUTED);
    draw_value_row(606, "Feito", feito, C_GREEN);
    if (meta == 0) {
        if (past || future) draw_text("Sem meta nesse dia.", 32, 633, 13, C_MUTED);
        else {
            draw_text("Falta", 32, 633, 13, C_MUTED);
            draw_text_right("nenhuma meta ativa", 300, 628, 13, C_MUTED);
        }
    } else if (past) {
        if (falta == 0) {
            draw_text("Status", 32, 633, 13, C_MUTED);
            draw_text_right("Completo", 300, 628, 18, C_GREEN);
        } else {
            draw_value_row(628, "Faltou", falta, C_RED);
        }
    } else if (falta == 0) {
        draw_text("Falta", 32, 633, 13, C_MUTED);
        draw_text_right("Meta cumprida!", 300, 628, 18, C_GREEN);
    } else {
        draw_value_row(628, future ? "A fazer" : "Falta", falta, future ? C_MUTED : C_BLUE);
    }

    DrawRectangle(32, 650, 268, 8, C_BORDER);
    if (meta > 0)
        DrawRectangle(32, 650, (int)(268.0 * (double)credit / (double)meta), 8, falta == 0 ? C_GREEN : C_BLUE);

    draw_kind_line(664, "Ganhos", tg, dg, 1);
    draw_kind_line(680, "Dívidas", td, dd, 1);
}

/* Escreve o texto em até duas linhas de width pixels (a segunda termina com "..." se faltar espaço). */
static void draw_wrapped(const char *text, float x, float y, float width, float size, float line_h, Color c)
{
    char l1[160], l2[160], tmp[160];
    size_t len = strlen(text), i = 0, last_space = 0, cut;

    if (text_w(text, size) <= width) {
        draw_text(text, x, y, size, c);
        return;
    }
    while (i < len) {
        size_t n = utf8_next(text, i, len);
        if (n >= sizeof tmp) break;
        memcpy(tmp, text, n);
        tmp[n] = '\0';
        if (text_w(tmp, size) > width) break;
        if (text[i] == ' ') last_space = i;
        i = n;
    }
    cut = last_space > 0 ? last_space : i;
    memcpy(l1, text, cut);
    l1[cut] = '\0';
    const char *rest = text + cut;
    while (*rest == ' ') rest++;
    fit_text(rest, size, width, l2, sizeof l2);
    draw_text(l1, x, y, size, c);
    draw_text(l2, x, y + line_h, size, c);
}

static void draw_form(void)
{
    static const char *mode_names[4] = { "Despesa", "Receita", "Meta de ganho", "Dívida" };
    static const Rectangle mode_rects[4] = {
        { 32, 110, 128, 30 }, { 164, 110, 128, 30 }, { 32, 144, 128, 30 }, { 164, 144, 128, 30 }
    };
    const Color mode_colors[4] = { C_RED, C_GREEN, C_GREEN, C_RED };

    int goal_mode = g_mode >= 2;
    int editing = goal_mode ? g_gediting_id > 0 : g_editing_id > 0;
    Field *arr = goal_mode ? g_gfields : g_fields;
    const char **labels = goal_mode ? g_glabels : g_labels;
    const char **hints = goal_mode ? g_ghints : g_hints;
    const Rectangle *rects = goal_mode ? g_gfield_rects : g_field_rects;
    const int nf = goal_mode ? GF_COUNT : F_COUNT;

    DrawRectangleRec((Rectangle){ 16, 70, 300, 452 }, C_PANEL);

    if (goal_mode) draw_text(editing ? "Editar meta ou dívida" : "Nova meta ou dívida", 32, 82, 18, editing ? C_BLUE : C_TEXT);
    else           draw_text(editing ? "Editar lançamento" : "Novo lançamento", 32, 82, 18, editing ? C_BLUE : C_TEXT);

    for (int i = 0; i < 4; i++) {
        Color c = i == g_mode ? mode_colors[i] : C_GRAY;
        if (button(mode_rects[i], mode_names[i], c, 14, 1)) set_mode(i);
    }

    for (int i = 0; i < nf; i++) {
        const Goal *lk = (!goal_mode && i == F_CATEGORY) ? linked_goal(g_mode, arr[i].text) : NULL;
        if (lk) {
            char lbl[160], fit[160];
            snprintf(lbl, sizeof lbl, "Conta para %s: %s", lk->kind == GOAL_DIVIDA ? "a dívida" : "a meta", lk->name);
            fit_text(lbl, 13, 268, fit, sizeof fit);
            draw_field_ex(&arr[i], rects[i], NULL, hints[i], g_focus == i);
            draw_text(fit, rects[i].x, rects[i].y - 21, 13, C_GREEN);
        } else {
            draw_field_ex(&arr[i], rects[i], labels[i], hints[i], g_focus == i);
        }
    }

    if (editing) {
        if (button((Rectangle){ 32, 452, 170, 38 }, "Salvar alterações", C_BLUE, 15, 1))
            goal_mode ? save_goal() : save_entry();
        if (button((Rectangle){ 208, 452, 92, 38 }, "Cancelar", C_GRAY, 15, 1))
            goal_mode ? cancel_goal_edit() : cancel_edit();
    } else {
        if (button((Rectangle){ 32, 452, 268, 38 }, "Salvar", C_BLUE, 16, 1))
            goal_mode ? save_goal() : save_entry();
    }

    if (g_msg[0]) draw_wrapped(g_msg, 32, 494, 268, 12, 14, g_msg_color);

    draw_day_panel();
}

/* ---------- desenho: calendário e gráfico ---------- */

/* Clique num dia seleciona; clicar de novo no dia selecionado desfaz a seleção;
 * dois cliques seguidos abrem a visão "Dia". */
static void day_clicked(int dn)
{
    static double last_t = -10.0;
    static int last_dn = -1;
    double now = GetTime();

    if (dn == last_dn && now - last_t < 0.4) {
        last_dn = -1;
        set_sel(dn);
        g_cal_view = 2;
        return;
    }
    last_dn = dn;
    last_t = now;

    if (g_sel_active && dn == g_cal_sel) clear_sel();
    else set_sel(dn);
}

/* No Ano: um clique seleciona o mês (a lista mostra os lançamentos dele); dois cliques abrem o mês. */
static void month_clicked(int first, int is_now)
{
    static double last_t = -10.0;
    static int last_first = -1;
    double now = GetTime();

    if (first == last_first && now - last_t < 0.4) {
        last_first = -1;
        if (is_now) {
            set_sel(g_today);
        } else {
            set_anchor(first);       /* abre o mês, sem escolher um dia */
            clear_sel();
        }
        g_cal_view = 1;
        return;
    }
    last_first = first;
    last_t = now;
    set_anchor(first);               /* só seleciona o mês */
    clear_sel();
}

static void draw_cal_year(int y)
{
    Vector2 mp = GetMousePosition();
    const Goal *hl = find_goal(g_sel_goal);
    int64_t yg = 0, yd = 0;
    char prefix[48];

    plan_totals(g_goals, g_ngoals, g_today, ymd_to_days(y, 1, 1), ymd_to_days(y, 12, 31), &yg, &yd);
    snprintf(prefix, sizeof prefix, "Plano de %d:", y);
    draw_plan_line(344, 122, 14, prefix, yg, yd);

    for (int i = 0; i < 12; i++) {
        Rectangle r = { 344 + (i % 4) * 149, 146 + (i / 4) * 124, 141, 116 };
        int first = ymd_to_days(y, i + 1, 1);
        int last = first + days_in_month(y, i + 1) - 1;
        int hover = CheckCollisionPointRec(mp, r);
        int is_now = (g_today >= first && g_today <= last);
        int is_sel = (g_cal_sel >= first && g_cal_sel <= last);
        int64_t mg = 0, md = 0;
        char buf[48];

        DrawRectangleRec(r, hover ? (Color){ 232, 240, 252, 255 } : (Color){ 248, 249, 252, 255 });
        DrawRectangleLinesEx(r, is_sel ? 2 : 1, is_sel ? C_BLUE : C_BORDER);
        if (hl && plan_amount(hl, g_today, first, last) > 0)
            DrawRectangle((int)r.x, (int)r.y, (int)r.width, 4, hl->kind == GOAL_GANHO ? C_GREEN : C_RED);

        draw_text(g_months[i], r.x + 10, r.y + 10, 15, is_now ? C_BLUE : C_TEXT);

        plan_totals(g_goals, g_ngoals, g_today, first, last, &mg, &md);
        if (mg == 0 && md == 0) {
            draw_text("Nada planejado", r.x + 10, r.y + 52, 12, C_MUTED);
        } else {
            draw_text("Ganhos", r.x + 10, r.y + 42, 12, C_MUTED);
            fmt_cell(mg, buf, sizeof buf);
            draw_text_right(buf, r.x + r.width - 10, r.y + 40, 14, C_GREEN);
            draw_text("Dívidas", r.x + 10, r.y + 72, 12, C_MUTED);
            fmt_cell(md, buf, sizeof buf);
            draw_text_right(buf, r.x + r.width - 10, r.y + 70, 14, C_RED);
        }

        if (hover && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) month_clicked(first, is_now);
    }
    draw_text("Um clique seleciona o mês e mostra os lançamentos dele; dois cliques abrem o mês.", 344, 520, 12, C_MUTED);
}

static void draw_cal_month(int y, int m)
{
    Vector2 mp = GetMousePosition();
    const Goal *hl = find_goal(g_sel_goal);
    int first = ymd_to_days(y, m, 1);
    int dim = days_in_month(y, m);
    int wd0 = weekday_of(first);
    int64_t mg = 0, md = 0;

    for (int c = 0; c < 7; c++)
        draw_text(g_wd_short[c], 344 + c * 84 + 5, 124, 13, C_MUTED);

    for (int day = 1; day <= dim; day++) {
        int idx = wd0 + day - 1;
        Rectangle r = { 344 + (idx % 7) * 84, 142 + (idx / 7) * 62, 80, 58 };
        int dn = first + day - 1;
        int hover = CheckCollisionPointRec(mp, r);
        int is_today = (dn == g_today), is_sel = (g_sel_active && dn == g_cal_sel);
        int64_t tg = 0, td = 0, fg = g_prog_gain[day], fd = g_prog_debt[day];
        const Color c_below_cell = { 225, 140, 50, 255 };      /* dia passado que ficou abaixo da meta */
        char buf[64], num[48], fitted[64];

        DrawRectangleRec(r, hover ? (Color){ 232, 240, 252, 255 }
                                  : (is_today ? (Color){ 238, 244, 255, 255 } : (Color){ 248, 249, 252, 255 }));
        DrawRectangleLinesEx(r, is_sel ? 2 : 1, is_sel ? C_BLUE : (is_today ? (Color){ 150, 175, 230, 255 } : C_BORDER));
        if (hl && plan_amount(hl, g_today, dn, dn) > 0)
            DrawRectangle((int)r.x, (int)r.y, (int)r.width, 4, hl->kind == GOAL_GANHO ? C_GREEN : C_RED);

        snprintf(num, sizeof num, "%d", day);
        draw_text(num, r.x + 5, r.y + 4, 13, is_today ? C_BLUE : C_TEXT);

        /* três linhas sempre na mesma ordem: Meta, Feito, situação (ganhos e dívidas somados);
         * dias passados mostram a meta que valia naquele dia */
        if (dn >= g_today) plan_totals(g_goals, g_ngoals, g_today, dn, dn, &tg, &td);
        else { tg = g_pmeta_gain[day]; td = g_pmeta_debt[day]; }
        {
            int64_t meta = tg + td, feito = fg + fd;
            int64_t falta = meta > feito ? meta - feito : 0;

            if (meta > 0) {
                fmt_num(meta, num, sizeof num);
                snprintf(buf, sizeof buf, "Meta %s", num);
                draw_text(buf, r.x + 5, r.y + 17, 11, C_TEXT);

                fmt_num(feito, num, sizeof num);
                snprintf(buf, sizeof buf, "Feito %s", num);
                draw_text(buf, r.x + 5, r.y + 29, 11, feito > 0 ? C_GREEN : C_MUTED);

                if (falta == 0) {
                    draw_text(dn < g_today ? "Completo" : "Cumprida", r.x + 5, r.y + 41, 11, C_GREEN);
                } else {
                    fmt_num(falta, num, sizeof num);
                    snprintf(buf, sizeof buf, dn < g_today ? "Faltou %s"
                                             : (dn > g_today ? "A fazer %s" : "Falta %s"), num);
                    fit_text(buf, 11, r.width - 10, fitted, sizeof fitted);
                    draw_text(fitted, r.x + 5, r.y + 41, 11, dn < g_today ? c_below_cell : C_BLUE);
                }
            } else if (feito > 0) {                         /* houve valor registrado, mas não havia meta nesse dia */
                fmt_num(feito, num, sizeof num);
                snprintf(buf, sizeof buf, "Feito %s", num);
                draw_text(buf, r.x + 5, r.y + 29, 11, C_GREEN);
            }
        }

        if (g_cal_cnt[day] > 0)                            /* quadradinho: o dia tem lançamentos */
            DrawRectangle((int)r.x + 66, (int)r.y + 6, 6, 6, g_cal_net[day] < 0 ? C_RED : C_GREEN);

        if (hover && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) day_clicked(dn);
    }

    plan_totals(g_goals, g_ngoals, g_today, first, first + dim - 1, &mg, &md);
    draw_plan_line(344, 516, 14, "Plano do mês:", mg, md);
}

/* Meta de uma meta/dívida num dia: o plano para hoje/futuro, o histórico para dias passados. */
static int64_t goal_day_meta(int i, int day)
{
    const Goal *gl = &g_goals[i];

    if (day >= g_today) return plan_amount(gl, g_today, day, day);
    if (i < g_gdatacap) {
        const GoalData *gd = &g_gdata[i];
        DayRec r;
        if (plan_day_record(gl, g_today, gd->ld, gd->lc, gd->nlog, gd->sd, gd->st, gd->nsnap, day, &r))
            return r.target;
    }
    return 0;
}

static void draw_cal_day(void)
{
    const float x_meta = 690, x_feito = 810, x_falta = 930;
    int day = effective_day();
    int y, m, d;
    char head[96], mn[16], buf[160], money[48];
    int64_t sum_meta = 0, sum_feito = 0;
    int64_t desp = day_expense_total(day);
    int64_t meta_total = 0, share_cum = 0, share_paid = 0;
    int past = day < g_today;
    float yy = 226;
    int shown = 0, hidden = 0;

    for (int i = 0; i < g_ngoals; i++) {
        int64_t mm = goal_day_meta(i, day);
        if (mm > 0) meta_total += mm;       /* base para dividir a despesa entre as metas */
    }

    days_to_ymd(day, &y, &m, &d);
    snprintf(mn, sizeof mn, "%s", g_months[m - 1]);
    mn[0] = (char)tolower((unsigned char)mn[0]);
    snprintf(head, sizeof head, "%s, %d de %s de %d", g_wd_full[weekday_of(day)], d, mn, y);
    draw_text(head, 344, 122, 20, C_TEXT);
    if (day < g_today)
        draw_text("Dia passado: a meta é a que valia naquele dia, e o feito é o que foi registrado nele.", 344, 150, 12, C_MUTED);

    /* tabela: uma linha por meta ou dívida, e o total do dia */
    draw_text("O que fazer neste dia", 344, 170, 16, C_TEXT);
    draw_text_right("Meta do dia", x_meta, 202, 12, C_MUTED);
    draw_text_right("Já feito", x_feito, 202, 12, C_MUTED);
    draw_text_right(past ? "Faltou" : (day > g_today ? "A fazer" : "Falta"), x_falta, 202, 12, C_MUTED);
    DrawRectangle(344, 220, 586, 1, C_BORDER);

    for (int i = 0; i < g_ngoals; i++) {
        const Goal *gl = &g_goals[i];
        int64_t meta = goal_day_meta(i, day);
        int64_t feito = gl->done_day_cents;
        int64_t share = 0;

        if (meta <= 0 && feito <= 0) continue;

        /* parte da despesa do dia que cabe a esta meta, proporcional à meta dela */
        if (meta_total > 0 && desp > 0) {
            int64_t upto;
            share_cum += meta;
            upto = desp * share_cum / meta_total;
            share = upto - share_paid;
            share_paid = upto;
        }

        int64_t falta = day_missing(meta, feito, share);

        sum_meta += meta;
        sum_feito += feito;
        if (shown >= 8) { hidden++; continue; }

        DrawRectangle(344, (int)yy, 3, 20, gl->kind == GOAL_GANHO ? C_GREEN : C_RED);
        fit_text(gl->name, 14, 250, buf, sizeof buf);
        draw_text(buf, 356, yy + 2, 14, C_TEXT);

        if (meta <= 0) {
            draw_text_right("-", x_meta, yy + 2, 14, C_MUTED);
            draw_text_right("-", x_falta, yy + 2, 14, C_MUTED);
        } else {
            format_money(meta, money, sizeof money);
            draw_text_right(money, x_meta, yy + 2, 14, C_TEXT);
            if (falta == 0) {
                draw_text_right(past ? "Completo" : "Cumprida", x_falta, yy + 2, 14, C_GREEN);
            } else {
                format_money(falta, money, sizeof money);
                draw_text_right(money, x_falta, yy + 2, 14, day < g_today ? C_RED : C_BLUE);
            }
        }
        format_money(feito, money, sizeof money);
        draw_text_right(money, x_feito, yy + 2, 14, feito > 0 ? C_GREEN : C_MUTED);

        yy += 26;
        shown++;
    }
    if (shown == 0) draw_text("Nenhuma meta ou dívida ativa neste dia.", 344, 230, 14, C_MUTED);
    if (hidden > 0) {
        snprintf(buf, sizeof buf, "+ %d outros itens", hidden);
        draw_text(buf, 356, yy + 2, 12, C_MUTED);
    }

    DrawRectangle(344, 440, 586, 1, C_BORDER);
    draw_text("Total do dia", 356, 452, 15, C_TEXT);
    if (sum_meta <= 0) {
        draw_text_right("-", x_meta, 452, 15, C_MUTED);
        draw_text_right("-", x_falta, 452, 15, C_MUTED);
    } else {
        int64_t falta_dia = day_missing(sum_meta, sum_feito, desp);   /* igual ao painel */
        format_money(sum_meta, money, sizeof money);
        draw_text_right(money, x_meta, 452, 15, C_TEXT);
        if (falta_dia == 0) {
            draw_text_right(past ? "Completo" : "Cumprida", x_falta, 452, 15, C_GREEN);
        } else {
            format_money(falta_dia, money, sizeof money);
            draw_text_right(money, x_falta, 452, 15, day < g_today ? C_RED : C_BLUE);
        }
    }
    format_money(sum_feito, money, sizeof money);
    draw_text_right(money, x_feito, 452, 15, sum_feito > 0 ? C_GREEN : C_MUTED);

    /* hoje: o que faltar da meta é repassado aos dias seguintes */
    if (day == g_today) {
        int64_t next_if_stop = 0, next_on_pace = 0;
        char a[48], b[48];
        for (int i = 0; i < g_ngoals; i++) {
            next_if_stop += g_hist ? g_hist[i].tomorrow : 0;
            next_on_pace += plan_amount(&g_goals[i], g_today, g_today + 1, g_today + 1);
        }
        if (next_if_stop > 0) {
            format_money(next_on_pace, a, sizeof a);
            format_money(next_if_stop, b, sizeof b);
            if (next_if_stop > next_on_pace)
                snprintf(buf, sizeof buf, "Se hoje terminar assim, o que faltar passa para os dias seguintes: amanhã a meta sobe de %s para %s.", a, b);
            else
                snprintf(buf, sizeof buf, "Se hoje terminar assim, amanhã a meta é %s.", b);
            draw_text(buf, 344, 472, 12, C_MUTED);
        }
    }

    if (y == g_year && m == g_month) {
        int64_t net = g_cal_net[d];
        format_money(net < 0 ? -net : net, money, sizeof money);
        snprintf(buf, sizeof buf, "Saldo real do dia (lançamentos): %s%s (%d %s)", net < 0 ? "-" : "", money,
                 g_cal_cnt[d], g_cal_cnt[d] == 1 ? "lançamento" : "lançamentos");
        draw_text(buf, 344, 496, 14, net < 0 ? C_RED : (g_cal_cnt[d] ? C_GREEN : C_MUTED));
    }
}

static void draw_calendar(void)
{
    static const char *vnames[3] = { "Ano", "Mês", "Dia" };
    int y, m, d;

    DrawRectangleRec((Rectangle){ 328, 70, 620, 470 }, C_PANEL);

    for (int i = 0; i < 3; i++)
        if (button((Rectangle){ 344 + i * 68, 82, 64, 28 }, vnames[i], g_cal_view == i ? C_BLUE : C_GRAY, 14, 1))
        {
            g_cal_view = i;
            if (i == 2 && !g_sel_active) set_sel(g_today);     /* a visão Dia precisa de um dia */
        }

    draw_text_right("Cada dia: Meta, Feito e situação · quadrado = lançamento", 932, 90, 12, C_MUTED);

    days_to_ymd(g_cal_sel, &y, &m, &d);
    if (g_cal_view == 0) draw_cal_year(y);
    else if (g_cal_view == 1) draw_cal_month(y, m);
    else draw_cal_day();
}

/* Bloco "por categoria": barras proporcionais, o total de cada categoria e um botão "+" para
 * lançar nela (a linha toda também é clicável). Despesas em vermelho, receitas em verde. */
static void draw_category_block(int kind, Rectangle panel, const char *title,
                                const CatTotal *cats, int n, int64_t total)
{
    const Color accent = kind == KIND_RECEITA ? C_GREEN : C_RED;
    const Rectangle view = { panel.x + 4, panel.y + 36, panel.width - 8, 120 };
    const float row_h = 24;
    Vector2 m = GetMousePosition();
    int in_view = CheckCollisionPointRec(m, view);
    int add_idx = -1;
    char buf[64], money[48];

    DrawRectangleRec(panel, C_PANEL);
    draw_text(title, panel.x + 12, panel.y + 10, 14, accent);
    format_money(total, money, sizeof money);
    draw_text_right(money, panel.x + panel.width - 12, panel.y + 11, 13, accent);

    float content_h = n * row_h;
    float max_scroll = content_h > view.height ? content_h - view.height : 0;
    if (in_view && max_scroll > 0) { g_cscroll[kind] -= g_wheel * row_h; g_wheel = 0; }
    if (g_cscroll[kind] < 0) g_cscroll[kind] = 0;
    if (g_cscroll[kind] > max_scroll) g_cscroll[kind] = max_scroll;

    if (n == 0) {
        draw_text(kind == KIND_RECEITA ? "Sem receitas neste mês." : "Sem despesas neste mês.",
                  panel.x + 12, panel.y + 46, 13, C_MUTED);
        return;
    }

    int64_t max = cats[0].total;           /* já vem ordenado do maior para o menor */
    BeginScissorMode(view.x, view.y, view.width, view.height);
    for (int i = 0; i < n; i++) {
        float y = view.y + i * row_h - g_cscroll[kind];
        if (y + row_h < view.y || y > view.y + view.height) continue;

        Rectangle rr = { view.x, y, view.width, row_h - 2 };
        Rectangle btn = { panel.x + panel.width - 34, y + 1, 24, 20 };
        int row_hover = in_view && CheckCollisionPointRec(m, rr);

        if (row_hover) DrawRectangleRec(rr, (Color){ 244, 246, 250, 255 });
        fit_text(cats[i].name, 13, 72, buf, sizeof buf);
        draw_text(buf, panel.x + 12, y + 3, 13, C_TEXT);

        float len = max > 0 ? (float)((double)cats[i].total / (double)max * 96.0) : 0;
        if (len < 3) len = 3;
        DrawRectangle((int)(panel.x + 88), (int)y + 4, (int)len, 14, accent);

        format_money(cats[i].total, money, sizeof money);
        draw_text_right(money, panel.x + panel.width - 40, y + 4, 12, accent);

        int pressed = button(btn, "+", accent, 16, in_view);
        if (pressed || (row_hover && !CheckCollisionPointRec(m, btn) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)))
            add_idx = i;
    }
    EndScissorMode();

    if (max_scroll > 0) {
        float bar_h = view.height * view.height / content_h;
        float bar_y = view.y + (g_cscroll[kind] / max_scroll) * (view.height - bar_h);
        DrawRectangle((int)(panel.x + panel.width - 5), (int)bar_y, 3, (int)bar_h, C_BORDER);
    }

    if (add_idx >= 0) begin_new_in_category(kind, cats[add_idx].name);
}

static void draw_category_blocks(void)
{
    draw_category_block(KIND_DESPESA, (Rectangle){ 328, 552, 304, 160 }, "Despesas por categoria",
                        g_cats, g_ncats, g_expense);
    draw_category_block(KIND_RECEITA, (Rectangle){ 644, 552, 304, 160 }, "Receitas por categoria",
                        g_cats_in, g_ncats_in, g_income);
}

/* ---------- desenho: listas ---------- */

static void draw_goals_panel(void)
{
    const Rectangle view = { 968, 108, 288, 222 };
    const float row_h = 74;
    Vector2 m = GetMousePosition();
    int in_view = CheckCollisionPointRec(m, view);

    DrawRectangleRec((Rectangle){ 960, 70, 304, 320 }, C_PANEL);
    draw_text("Metas e dívidas", 976, 82, 16, C_TEXT);

    float content_h = g_ngoals * row_h;
    float max_scroll = content_h > view.height ? content_h - view.height : 0;
    if (in_view && max_scroll > 0) { g_gscroll -= g_wheel * row_h / 2; g_wheel = 0; }
    if (g_gscroll < 0) g_gscroll = 0;
    if (g_gscroll > max_scroll) g_gscroll = max_scroll;

    if (g_ngoals == 0) {
        draw_text("Nenhuma meta ou dívida.", 976, 120, 14, C_MUTED);
        draw_text("Use o formulário ao lado.", 976, 142, 12, C_MUTED);
    }

    BeginScissorMode(view.x, view.y, view.width, view.height);
    for (int i = 0; i < g_ngoals; i++) {
        float y = view.y + i * row_h - g_gscroll;
        if (y + row_h < view.y || y > view.y + view.height) continue;

        const Goal *gl = &g_goals[i];
        Plan p;
        plan_compute(gl, g_today, &p);
        int is_gain = (gl->kind == GOAL_GANHO);
        Color accent = is_gain ? C_GREEN : C_RED;
        Rectangle rr = { view.x, y, view.width, row_h - 3 };
        char buf[160], buf2[160], a[48], b[48], br[11];

        DrawRectangleRec(rr, gl->id == g_sel_goal ? (Color){ 225, 235, 252, 255 }
                                                  : (i % 2 ? (Color){ 248, 249, 252, 255 } : C_PANEL));
        DrawRectangle(968, (int)y, 3, (int)row_h - 3, accent);

        fit_text(gl->name, 15, 165, buf, sizeof buf);
        draw_text(buf, 978, y + 4, 15, C_TEXT);
        iso_to_br(gl->deadline, br);
        draw_text_right(br, 1250, y + 7, 12, C_MUTED);

        format_money(gl->done_cents, a, sizeof a);
        format_money(gl->target_cents, b, sizeof b);
        snprintf(buf, sizeof buf, "%s de %s (%d%%)", a, b,
                 (int)(gl->target_cents > 0 ? gl->done_cents * 100 / gl->target_cents : 0));
        fit_text(buf, 12, 268, buf2, sizeof buf2);
        draw_text(buf2, 978, y + 24, 12, C_MUTED);

        int64_t shown = gl->done_cents > gl->target_cents ? gl->target_cents : gl->done_cents;
        float frac = gl->target_cents > 0 ? (float)((double)shown / (double)gl->target_cents) : 0;
        DrawRectangle(978, (int)y + 39, 268, 7, C_BORDER);
        DrawRectangle(978, (int)y + 39, (int)(268 * frac), 7, accent);

        if (p.done) {
            snprintf(buf, sizeof buf, "%s", is_gain ? "Meta alcançada!" : "Dívida quitada!");
        } else if (p.overdue) {
            format_money(p.remaining, a, sizeof a);
            snprintf(buf, sizeof buf, "Prazo vencido · faltam %s", a);
        } else {
            format_money(p.per_day, a, sizeof a);
            format_money(p.remaining, b, sizeof b);
            char c2[48];
            format_money(p.done_today, c2, sizeof c2);
            /* "Hoje: 10,00 de 30,32 · faltam R$ 990,50" (sem o "R$ " repetido, para caber) */
            snprintf(buf, sizeof buf, "Hoje: %s de %s · faltam %s", c2 + 3, a + 3, b);
        }
        fit_text(buf, 12, 268, buf2, sizeof buf2);
        draw_text(buf2, 978, y + 52, 12, (p.done || (p.per_day > 0 && p.done_today >= p.per_day)) ? C_GREEN : (p.overdue ? C_RED : accent));

        if (in_view && CheckCollisionPointRec(m, rr) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            g_sel_goal = (g_sel_goal == gl->id) ? 0 : gl->id;     /* seleciona: o calendário destaca os dias dela */
            g_gpending_delete = 0;
            g_gpending_paid = 0;
            if (g_gprogress_id) cancel_progress();
        }
    }
    EndScissorMode();

    if (max_scroll > 0) {
        float bar_h = view.height * view.height / content_h;
        float bar_y = view.y + (g_gscroll / max_scroll) * (view.height - bar_h);
        DrawRectangle(1256, (int)bar_y, 4, (int)bar_h, C_BORDER);
    }

    /* faixa de ações da meta selecionada */
    DrawRectangle(968, 336, 288, 1, C_BORDER);
    if (g_gprogress_id) {
        const Goal *pg = find_goal(g_gprogress_id);
        Rectangle fr = { 976, 354, 130, 30 };

        {
            char iso[11], br[11], lbl[64];
            days_to_date(progress_day(), iso);
            iso_to_br(iso, br);
            snprintf(lbl, sizeof lbl, "%s em %s?", pg && pg->kind == GOAL_DIVIDA ? "Quanto você pagou" : "Quanto você ganhou", br);
            draw_text(lbl, 976, 340, 12, C_MUTED);
        }
        if (CheckCollisionPointRec(m, fr) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            g_focus = GF_PROG;
            g_gprog.cursor = field_pos_from_x(&g_gprog, fr, m.x);
        }
        draw_field_ex(&g_gprog, fr, NULL, "200,00", g_focus == GF_PROG);
        if (button((Rectangle){ 1112, 354, 50, 30 }, "OK", C_BLUE, 14, 1)) confirm_progress();
        if (g_gprogress_id && button((Rectangle){ 1166, 354, 82, 30 }, "Cancelar", C_GRAY, 14, 1)) cancel_progress();
    } else if (g_gpending_delete) {
        draw_text("Apagar esta meta?", 976, 358, 14, C_RED);
        int yes = button((Rectangle){ 1110, 350, 62, 32 }, "Sim", C_RED, 14, 1);
        int no = button((Rectangle){ 1180, 350, 62, 32 }, "Não", C_GRAY, 14, 1);
        if (yes) {
            int removed = 0;
            if (g_gediting_id == g_gpending_delete) cancel_goal_edit();
            if (db_goal_delete(g_db, g_gpending_delete, &removed) == 0) set_msg("Item apagado.", C_MUTED);
            g_sel_goal = 0;
            g_gpending_delete = 0;
            reload_goals();
            reallocate_from(0);        /* o que ia para a meta apagada volta a ser dividido */
            reload_goals();
        } else if (no) {
            g_gpending_delete = 0;
        }
    } else if (g_gpending_paid) {
        char iso[11], br[11], buf[64];

        days_to_date(progress_day(), iso);
        iso_to_br(iso, br);
        snprintf(buf, sizeof buf, "Quitar integral em %s?", br);
        draw_text(buf, 976, 342, 12, C_GREEN);
        int yes = button((Rectangle){ 976, 356, 62, 32 }, "Sim", C_GREEN, 14, 1);
        int no = button((Rectangle){ 1046, 356, 62, 32 }, "Não", C_GRAY, 14, 1);
        if (yes) {
            int id = g_gpending_paid;
            g_gpending_paid = 0;
            mark_goal_paid(id);
        } else if (no) {
            g_gpending_paid = 0;
        }
    } else if (g_sel_goal) {
        const Goal *sg = find_goal(g_sel_goal);
        Color accent = sg && sg->kind == GOAL_DIVIDA ? C_RED : C_GREEN;
        if (sg && sg->kind == GOAL_DIVIDA) {
            int b_val = button((Rectangle){ 976, 350, 70, 32 }, "+ Valor", accent, 14, 1);
            int b_paid = button((Rectangle){ 1050, 350, 66, 32 }, "Quitar", C_GREEN, 14, 1);
            int b_edit = button((Rectangle){ 1120, 350, 60, 32 }, "Editar", C_BLUE, 14, 1);
            int b_del = button((Rectangle){ 1184, 350, 64, 32 }, "Apagar", C_GRAY, 14, 1);
            if (b_val) start_progress(g_sel_goal);
            else if (b_paid) g_gpending_paid = g_sel_goal;
            else if (b_edit) { if (sg) start_goal_edit(sg); }
            else if (b_del) g_gpending_delete = g_sel_goal;
        } else {
            int b_val = button((Rectangle){ 976, 350, 86, 32 }, "+ Valor", accent, 14, 1);
            int b_edit = button((Rectangle){ 1070, 350, 80, 32 }, "Editar", C_BLUE, 14, 1);
            int b_del = button((Rectangle){ 1158, 350, 86, 32 }, "Apagar", C_GRAY, 14, 1);
            if (b_val) start_progress(g_sel_goal);
            else if (b_edit) { if (sg) start_goal_edit(sg); }
            else if (b_del) g_gpending_delete = g_sel_goal;
        }
    } else {
        draw_text("Clique numa meta para ver as ações.", 976, 342, 12, C_MUTED);
        draw_text("Lançamentos com a categoria igual ao nome da", 976, 358, 12, C_MUTED);
        draw_text("meta contam como feito dela, desde o início.", 976, 374, 12, C_MUTED);
    }
}

static void draw_entries_panel(void)
{
    const Rectangle view = { 968, 440, 288, 222 };
    const float row_h = 28;
    Vector2 m = GetMousePosition();
    int in_view = CheckCollisionPointRec(m, view);
    char title[64];

    DrawRectangleRec((Rectangle){ 960, 402, 304, 310 }, C_PANEL);
    int scope = list_scope_day();
    if (scope >= 0) {
        char iso[11], br[11];
        days_to_date(scope, iso);
        iso_to_br(iso, br);
        snprintf(title, sizeof title, "Lançamentos de %s", br);
    } else {
        snprintf(title, sizeof title, "Lançamentos de %s", g_months[g_month - 1]);
    }
    draw_text(title, 976, 414, 16, C_TEXT);

    float content_h = g_nvis * row_h;
    float max_scroll = content_h > view.height ? content_h - view.height : 0;
    if (in_view && max_scroll > 0) { g_escroll -= g_wheel * row_h; g_wheel = 0; }
    if (g_escroll < 0) g_escroll = 0;
    if (g_escroll > max_scroll) g_escroll = max_scroll;

    if (g_nvis == 0)
        draw_text(scope >= 0 ? "Nenhum lançamento neste dia." : "Nenhum lançamento neste mês.", 976, 452, 14, C_MUTED);

    BeginScissorMode(view.x, view.y, view.width, view.height);
    for (int k = 0; k < g_nvis; k++) {
        float y = view.y + k * row_h - g_escroll;
        if (y + row_h < view.y || y > view.y + view.height) continue;

        const Entry *e = &g_entries[g_vis[k]];
        int is_income = (e->kind == KIND_RECEITA);
        Rectangle rr = { view.x, y, view.width, row_h - 2 };
        char buf[200], buf2[200], money[48], dm[8];

        DrawRectangleRec(rr, e->id == g_sel_entry ? (Color){ 225, 235, 252, 255 }
                                                  : (k % 2 ? (Color){ 248, 249, 252, 255 } : C_PANEL));

        snprintf(dm, sizeof dm, "%.2s-%.2s", e->date + 8, e->date + 5);
        draw_text(dm, 976, y + 6, 12, C_MUTED);

        if (strcmp(e->description, "-") == 0) snprintf(buf, sizeof buf, "%s", e->category);
        else snprintf(buf, sizeof buf, "%s · %s", e->category, e->description);
        fit_text(buf, 13, 142, buf2, sizeof buf2);
        draw_text(buf2, 1020, y + 5, 13, C_TEXT);

        format_money(is_income ? e->amount_cents : -e->amount_cents, money, sizeof money);
        draw_text_right(money, 1250, y + 6, 12, is_income ? C_GREEN : C_RED);

        if (in_view && CheckCollisionPointRec(m, rr) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            g_sel_entry = (g_sel_entry == e->id) ? 0 : e->id;
            g_epending_delete = 0;
        }
    }
    EndScissorMode();

    if (max_scroll > 0) {
        float bar_h = view.height * view.height / content_h;
        float bar_y = view.y + (g_escroll / max_scroll) * (view.height - bar_h);
        DrawRectangle(1256, (int)bar_y, 4, (int)bar_h, C_BORDER);
    }

    /* faixa de ações do lançamento selecionado */
    DrawRectangle(968, 668, 288, 1, C_BORDER);
    if (g_epending_delete) {
        draw_text("Apagar este lançamento?", 976, 686, 14, C_RED);
        int yes = button((Rectangle){ 1126, 674, 56, 30 }, "Sim", C_RED, 14, 1);
        int no = button((Rectangle){ 1190, 674, 56, 30 }, "Não", C_GRAY, 14, 1);
        if (yes) {
            int removed = 0, day = 0;
            Entry old;
            int have_old = db_entry_get(g_db, g_epending_delete, &old) == 0;
            if (have_old) date_to_days(old.date, &day);
            if (g_editing_id == g_epending_delete) cancel_edit();
            if (db_delete(g_db, g_epending_delete, &removed) == 0) set_msg("Lançamento apagado.", C_MUTED);
            g_sel_entry = 0;
            g_epending_delete = 0;
            reload_goals();
            if (have_old) reallocate_from(day);
            reload_goals();
            reload();
        } else if (no) {
            g_epending_delete = 0;
        }
    } else if (g_sel_entry) {
        const Entry *se = find_entry(g_sel_entry);
        int b_edit = button((Rectangle){ 976, 674, 120, 30 }, "Editar", C_BLUE, 14, 1);
        int b_del = button((Rectangle){ 1104, 674, 120, 30 }, "Apagar", C_GRAY, 14, 1);
        if (b_edit) { if (se) start_edit(se); }
        else if (b_del) g_epending_delete = g_sel_entry;
    } else {
        draw_text("Clique num lançamento para editar ou apagar.", 976, 686, 12, C_MUTED);
    }
}

/* ---------- desenho: progresso das metas e dívidas ---------- */

static void draw_progress_panel(void)
{
    const Rectangle view = { 1284, 138, 304, 566 };
    const float card_h = 188;
    Vector2 m = GetMousePosition();
    int in_view = CheckCollisionPointRec(m, view);
    const Color c_below = { 225, 140, 50, 255 }, c_today = { 150, 175, 230, 255 };

    DrawRectangleRec((Rectangle){ 1276, 70, 320, 642 }, C_PANEL);
    draw_text("Progresso", 1292, 80, 16, C_TEXT);
    draw_text("com base nas metas diárias cumpridas", 1292, 100, 12, C_MUTED);

    /* legenda dos quadradinhos */
    DrawRectangle(1292, 123, 9, 9, C_GREEN);
    draw_text("cumprida", 1305, 120, 11, C_MUTED);
    DrawRectangle(1372, 123, 9, 9, c_below);
    draw_text("abaixo da meta", 1385, 120, 11, C_MUTED);
    DrawRectangle(1472, 123, 9, 9, c_today);
    draw_text("hoje", 1485, 120, 11, C_MUTED);

    float content_h = g_ngoals * card_h;
    float max_scroll = content_h > view.height ? content_h - view.height : 0;
    if (in_view && max_scroll > 0) { g_pscroll -= g_wheel * 60; g_wheel = 0; }
    if (g_pscroll < 0) g_pscroll = 0;
    if (g_pscroll > max_scroll) g_pscroll = max_scroll;

    if (g_ngoals == 0) {
        draw_text("Cadastre uma meta ou dívida para", 1292, 150, 13, C_MUTED);
        draw_text("acompanhar o progresso dia a dia.", 1292, 170, 13, C_MUTED);
        return;
    }

    BeginScissorMode(view.x, view.y, view.width, view.height);
    for (int i = 0; i < g_ngoals; i++) {
        float y0 = view.y + i * card_h - g_pscroll;
        if (y0 + card_h < view.y || y0 > view.y + view.height) continue;

        const Goal *gl = &g_goals[i];
        const History *h = &g_hist[i];
        Plan p;
        plan_compute(gl, g_today, &p);
        int is_gain = (gl->kind == GOAL_GANHO);
        Color accent = is_gain ? C_GREEN : C_RED;
        Rectangle card = { view.x, y0, view.width, card_h - 6 };
        char buf[160], buf2[160], a[48], b[48];

        DrawRectangleRec(card, gl->id == g_sel_goal ? (Color){ 225, 235, 252, 255 } : (Color){ 248, 249, 252, 255 });
        DrawRectangle((int)card.x, (int)y0, 3, (int)card.height, accent);

        fit_text(gl->name, 15, 205, buf, sizeof buf);
        draw_text(buf, 1296, y0 + 6, 15, C_TEXT);
        draw_text_right(is_gain ? "GANHO" : "DÍVIDA", 1580, y0 + 5, 11, accent);
        {
            char since[32], br2[11];
            iso_to_br(gl->created, br2);
            snprintf(since, sizeof since, "desde %s", br2);
            draw_text_right(since, 1580, y0 + 18, 10, C_MUTED);
        }

        /* um quadradinho por dia: verde = meta do dia cumprida, laranja = ficou abaixo, azul = hoje */
        for (int k = 0; k < h->nrec; k++) {
            float sx = 1296 + (k % 16) * 17, sy = y0 + 30 + (k / 16) * 17;
            Color c = h->rec[k].state == 1 ? C_GREEN : (h->rec[k].state == 2 ? c_below : c_today);
            DrawRectangle((int)sx, (int)sy, 14, 14, c);
        }
        if (h->nrec == 0) draw_text("Sem dias para mostrar.", 1296, y0 + 31, 12, C_MUTED);
        if (h->truncated) draw_text("últimos 30 dias", 1520, y0 + 66, 10, C_MUTED);

        /* progresso pelas metas diárias */
        if (h->closed > 0) {
            snprintf(buf, sizeof buf, "Dias cumpridos: %d de %d", h->met, h->closed);
            snprintf(a, sizeof a, "%d%%", h->met * 100 / h->closed);
            draw_text(buf, 1296, y0 + 68, 13, C_TEXT);
            draw_text_right(a, 1580, y0 + 68, 13, C_TEXT);
        } else {
            draw_text("Dias cumpridos: nenhum dia encerrado ainda", 1296, y0 + 68, 12, C_MUTED);
        }
        DrawRectangle(1296, (int)y0 + 86, 284, 8, C_BORDER);
        if (h->closed > 0)
            DrawRectangle(1296, (int)y0 + 86, (int)(284.0 * h->met / h->closed), 8, C_GREEN);

        /* progresso pelo valor */
        {
            int64_t shown = gl->done_cents > gl->target_cents ? gl->target_cents : gl->done_cents;
            format_money(gl->done_cents, a, sizeof a);
            format_money(gl->target_cents, b, sizeof b);
            snprintf(buf, sizeof buf, "Valor: %s de %s (%d%%)", a, b,
                     (int)(gl->target_cents > 0 ? gl->done_cents * 100 / gl->target_cents : 0));
            fit_text(buf, 12, 284, buf2, sizeof buf2);
            draw_text(buf2, 1296, y0 + 102, 12, C_MUTED);
            DrawRectangle(1296, (int)y0 + 119, 284, 8, C_BORDER);
            if (gl->target_cents > 0)
                DrawRectangle(1296, (int)y0 + 119, (int)(284.0 * (double)shown / (double)gl->target_cents), 8, accent);
        }

        /* hoje e amanhã */
        if (p.done) {
            draw_text(is_gain ? "Meta alcançada!" : "Dívida quitada!", 1296, y0 + 136, 13, C_GREEN);
        } else if (p.overdue) {
            format_money(p.remaining, a, sizeof a);
            snprintf(buf, sizeof buf, "Prazo vencido. Ainda faltam %s.", a);
            draw_text(buf, 1296, y0 + 136, 12, C_RED);
        } else {
            format_money(p.done_today, a, sizeof a);
            format_money(p.per_day, b, sizeof b);
            snprintf(buf, sizeof buf, "Hoje: %s de %s", a, b);
            draw_text(buf, 1296, y0 + 136, 12, (p.per_day > 0 && p.done_today >= p.per_day) ? C_GREEN : C_TEXT);

            if (h->tomorrow > 0) {
                format_money(h->tomorrow, a, sizeof a);
                snprintf(buf, sizeof buf, "Amanhã, se hoje parar aqui: %s/dia", a);
            } else {
                snprintf(buf, sizeof buf, "Último dia: o que faltar vence hoje");
            }
            fit_text(buf, 12, 284, buf2, sizeof buf2);
            draw_text(buf2, 1296, y0 + 152, 12, C_MUTED);
        }

        if (h->baseline > 0) {
            format_money(h->baseline, a, sizeof a);
            format_money(p.per_day, b, sizeof b);
            if (p.active && p.per_day != h->baseline) snprintf(buf, sizeof buf, "Meta diária: era %s, agora %s", a, b);
            else snprintf(buf, sizeof buf, "Meta diária: %s", a);
            fit_text(buf, 11, 284, buf2, sizeof buf2);
            draw_text(buf2, 1296, y0 + 169, 11, C_MUTED);
        }

        if (in_view && CheckCollisionPointRec(m, card) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            g_sel_goal = (g_sel_goal == gl->id) ? 0 : gl->id;
            g_gpending_delete = 0;
            g_gpending_paid = 0;
            if (g_gprogress_id) cancel_progress();
        }
    }
    EndScissorMode();

    if (max_scroll > 0) {
        float bar_h = view.height * view.height / content_h;
        float bar_y = view.y + (g_pscroll / max_scroll) * (view.height - bar_h);
        DrawRectangle(1590, (int)bar_y, 4, (int)bar_h, C_BORDER);
    }
}

/* ---------- teclado e mouse ---------- */

static void update_input(void)
{
    int goal_mode = g_mode >= 2;
    Field *arr = goal_mode ? g_gfields : g_fields;
    const Rectangle *rects = goal_mode ? g_gfield_rects : g_field_rects;
    const int nf = goal_mode ? GF_COUNT : F_COUNT;

    /* clique num campo do formulário: foca e posiciona o cursor; clique fora tira o foco */
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        Vector2 m = GetMousePosition();
        int hit = -1;
        for (int i = 0; i < nf; i++) {
            if (!CheckCollisionPointRec(m, rects[i])) continue;
            hit = i;
            arr[i].cursor = field_pos_from_x(&arr[i], rects[i], m.x);
        }
        g_focus = hit;       /* o campo "quanto registrar" é focado pelo próprio painel, depois */
    }

    if (IsKeyPressed(KEY_TAB) && g_focus != GF_PROG) {
        g_focus = (g_focus + 1) % nf;
        field_end(&arr[g_focus]);
    }

    if (IsKeyPressed(KEY_ESCAPE)) {
        if (g_gprogress_id > 0) cancel_progress();
        else if (g_gediting_id > 0) cancel_goal_edit();
        else if (g_editing_id > 0) cancel_edit();
    }

    Field *f = NULL;
    if (g_focus == GF_PROG) f = &g_gprog;
    else if (g_focus >= 0 && g_focus < nf) f = &arr[g_focus];

    if (f) {
        handle_typing(f);
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) {
            if (g_focus == GF_PROG) confirm_progress();
            else if (goal_mode) save_goal();
            else save_entry();
        }
    } else {
        while (GetCharPressed() > 0) { }   /* descarta teclas digitadas sem campo ativo */
    }
}

/* ---------- programa principal ---------- */

int main(void)
{
    int y, m, d;

    g_today = today_days();
    g_cal_sel = g_today;
    days_to_ymd(g_today, &y, &m, &d);
    g_year = y;
    g_month = m;

    if (db_open(&g_db, "financas.db") != 0) {
        fprintf(stderr, "Nao foi possivel abrir o banco de dados.\n");
        return 1;
    }

    SetConfigFlags(FLAG_WINDOW_RESIZABLE);
    InitWindow(WIN_W, WIN_H, "Controle Financeiro");
    SetWindowMinSize(640, 360);
    {
        /* telas menores que o quadro de 1280x720: abre a janela já reduzida */
        int mw = GetMonitorWidth(0), mh = GetMonitorHeight(0);
        float fw = (mw - 60) / (float)WIN_W, fh = (mh - 140) / (float)WIN_H;
        float f = fw < fh ? fw : fh;
        if (mw > 0 && mh > 0 && f < 1.0f) SetWindowSize((int)(WIN_W * f), (int)(WIN_H * f));
    }
    SetTargetFPS(60);
    SetExitKey(KEY_NULL);        /* ESC não fecha o programa por acidente */
    load_font();

    reset_form();
    reload();
    reload_goals();
    migrate_entry_progress();
    sync_linked_entries();

    while (!WindowShouldClose()) {
        float sw = (float)GetScreenWidth(), sh = (float)GetScreenHeight();
        float sx = sw / WIN_W, sy = sh / WIN_H;

        g_scale = sx < sy ? sx : sy;
        if (g_scale < 0.05f) g_scale = 0.05f;
        g_offx = (sw - WIN_W * g_scale) / 2;
        g_offy = (sh - WIN_H * g_scale) / 2;

        g_today = today_days();
        g_wheel = GetMouseWheelMove();
        update_input();
        if (g_today != g_done_today_key) {           /* virou o dia: metas de hoje e histórico mudam */
            if (g_done_today_key >= 0) follow_new_day(g_done_today_key);
            reload_goals();
            sync_linked_entries();                   /* lançamentos com data de hoje passam a contar */
        }
        else if (g_done_dirty || effective_day() != g_done_day)
            refresh_goal_progress();                 /* seleção mudou ou houve registro */
        rebuild_visible();

        Camera2D cam = { { g_offx, g_offy }, { 0, 0 }, 0.0f, g_scale };

        BeginDrawing();
        ClearBackground(C_BG);
        BeginMode2D(cam);
        draw_form();
        draw_calendar();
        draw_category_blocks();
        draw_goals_panel();
        draw_entries_panel();
        draw_progress_panel();
        draw_header();
        EndMode2D();
        EndDrawing();
    }

    if (g_font.texture.id != GetFontDefault().texture.id) UnloadFont(g_font);
    CloseWindow();
    sqlite3_close(g_db);
    free(g_entries);
    free(g_goals);
    free(g_hist);
    free(s_all);
    for (int i = 0; i < g_gdatacap; i++) { free(g_gdata[i].ld); free(g_gdata[i].lc); free(g_gdata[i].sd); free(g_gdata[i].st); }
    free(g_gdata);
    free(g_vis);
    return 0;
}
