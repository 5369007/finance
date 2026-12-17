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
#define BeginScissorMode(x, y, w, h)                                               \
    BeginScissorMode((int)(g_offx + (x) * g_scale), (int)(g_offy + (y) * g_scale), \
                     (int)((w) * g_scale) + 1, (int)((h) * g_scale) + 1)

#define C_BG ((Color){243, 245, 249, 255})
#define C_PANEL ((Color){255, 255, 255, 255})
#define C_TEXT ((Color){30, 35, 45, 255})
#define C_MUTED ((Color){120, 128, 142, 255})
#define C_BORDER ((Color){205, 210, 220, 255})
#define C_BLUE ((Color){52, 100, 200, 255})
#define C_GREEN ((Color){30, 140, 85, 255})
#define C_RED ((Color){200, 60, 60, 255})
#define C_GRAY ((Color){150, 158, 172, 255})
#define C_WHITE ((Color){255, 255, 255, 255})
/* ---------- fonte e texto ---------- */

static Font g_font;

static void load_font(void)
{
    static const char *paths[] = {
        // Fonte compartilhada pelo projeto
        "assets/fonts/Inter-Regular.ttf",

#ifdef _WIN32
        // Windows
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",

#elif defined(__APPLE__)
        // macOS
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/Library/Fonts/Arial.ttf",

#elif defined(__linux__)
        // Linux
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation2/LiberationSans-Regular.ttf",
#endif
    };

    int cps[224];

    for (int i = 0; i < 224; i++)
        cps[i] = 32 + i;

    int count = sizeof(paths) / sizeof(paths[0]);

    for (int p = 0; p < count; p++)
    {
        if (!FileExists(paths[p]))
            continue;

        Font f = LoadFontEx(paths[p], 96, cps, 224);

        if (f.texture.id != 0 &&
            f.texture.id != GetFontDefault().texture.id)
        {

            g_font = f;

            GenTextureMipmaps(&g_font.texture);

            SetTextureFilter(
                g_font.texture,
                TEXTURE_FILTER_TRILINEAR);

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
    DrawTextEx(g_font, t, (Vector2){x, y}, size, 0.5f, c);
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
    if (text_w(out, size) <= maxw)
        return;

    size_t len = strlen(out);
    while (len > 0)
    {
        len--;
        while (len > 0 && ((unsigned char)out[len] & 0xC0) == 0x80)
            len--;
        out[len] = '\0';
        snprintf(tmp, sizeof tmp, "%s...", out);
        if (text_w(tmp, size) <= maxw)
        {
            snprintf(out, outsz, "%s", tmp);
            return;
        }
    }
}

/* ---------- dinheiro e datas ---------- */

static int parse_money(const char *s, int64_t *cents)
{
    int64_t whole = 0, frac = 0;
    int digits = 0, frac_digits = 0, seen_sep = 0;

    for (; *s; s++)
    {
        if (isdigit((unsigned char)*s))
        {
            digits++;
            if (seen_sep)
            {
                if (++frac_digits > 2)
                    return 1;
                frac = frac * 10 + (*s - '0');
            }
            else
            {
                whole = whole * 10 + (*s - '0');
                if (whole > 1000000000LL)
                    return 1;
            }
        }
        else if ((*s == ',' || *s == '.') && !seen_sep)
        {
            seen_sep = 1;
        }
        else
        {
            return 1;
        }
    }
    if (digits == 0)
        return 1;
    if (frac_digits == 1)
        frac *= 10;

    *cents = whole * 100 + frac;
    return *cents > 0 ? 0 : 1;
}

/* 350000 -> "R$ 3.500,00"; negativos ganham "-" na frente. */
static void format_money(int64_t cents, char *out, size_t size)
{
    int neg = cents < 0;
    if (neg)
        cents = -cents;

    long long whole = cents / 100, frac = cents % 100;
    char digits[32], grouped[48];
    snprintf(digits, sizeof digits, "%lld", whole);

    int n = (int)strlen(digits), j = 0;
    for (int i = 0; i < n; i++)
    {
        if (i > 0 && (n - i) % 3 == 0)
            grouped[j++] = '.';
        grouped[j++] = digits[i];
    }
    grouped[j] = '\0';

    snprintf(out, size, "%sR$ %s,%02lld", neg ? "-" : "", grouped, frac);
}

static void trim(char *s)
{
    size_t len = strlen(s), start = 0;
    while (len > 0 && isspace((unsigned char)s[len - 1]))
        s[--len] = '\0';
    while (s[start] && isspace((unsigned char)s[start]))
        start++;
    if (start)
        memmove(s, s + start, strlen(s + start) + 1);
}

/* ---------- estado do programa ---------- */

typedef struct
{
    char name[48];
    int64_t total;
} CatTotal;
typedef struct
{
    char text[96];
    size_t max;
    size_t cursor;
} Field;
typedef struct
{ /* o que se sabe de cada meta para reconstruir qualquer dia */
    int *ld;
    int64_t *lc;
    int nlog, logcap; /* valores registrados por dia */
    int *sd;
    int64_t *st;
    int nsnap, snapcap; /* meta de cada dia já encerrado (guardada) */
} GoalData;

enum
{
    F_DATE,
    F_AMOUNT,
    F_CATEGORY,
    F_DESC,
    F_COUNT
};
enum
{
    GF_NAME,
    GF_TARGET,
    GF_DEADLINE,
    GF_START,
    GF_DONE,
    GF_COUNT
};
#define GF_PROG 10 /* campo "quanto registrar", dentro do painel de metas */

static sqlite3 *g_db;
static int g_today;          /* hoje, como número de dias */
static int g_year, g_month;  /* mês carregado (sempre o mês do dia selecionado) */
static int g_cal_view = 1;   /* 0 ano, 1 mês, 2 dia */
static int g_cal_sel;        /* dia de referência do calendário (mês exibido e dia selecionado) */
static int g_sel_active = 1; /* 1 = há um dia selecionado; 0 = nenhum (vale hoje onde precisar de um dia) */
static int g_done_dirty = 1; /* precisa recalcular o que foi feito no dia */
static int g_done_day = -1, g_done_today_key = -1;
static int64_t g_prog_gain[32], g_prog_debt[32]; /* feito em cada dia do mês (ganhos / dívidas) */
static History *g_hist;                          /* histórico dia a dia de cada meta (mesma ordem de g_goals) */
static GoalData *g_gdata;                        /* dados de cada meta (mesma ordem de g_goals) */
static int g_gdatacap;
static int64_t g_pmeta_gain[32], g_pmeta_debt[32]; /* meta de cada dia JÁ PASSADO do mês (vem do histórico) */
static int g_histcap;
static float g_pscroll; /* rolagem do painel de progresso */

static Entry *g_entries; /* lançamentos do mês */
static int g_n, g_cap;
static int *g_vis; /* quais deles aparecem na lista (o mês todo, ou só o dia) */
static int g_nvis, g_viscap;
static CatTotal g_cats[32]; /* despesas por categoria do mês */
static int g_ncats;
static CatTotal g_cats_in[32]; /* receitas por categoria do mês */
static int g_ncats_in;
static float g_cscroll[2]; /* rolagem dos blocos de categorias: 0 despesas, 1 receitas */
static int64_t g_income, g_expense;
static int64_t g_cal_net[32]; /* saldo real de cada dia do mês */
static int g_cal_cnt[32];

static Goal *g_goals;
static int g_ngoals, g_gcap;

static int g_mode = 0;   /* formulário: 0 despesa, 1 receita, 2 meta de ganho, 3 dívida */
static int g_focus = -1; /* campo com cursor: 0..3, GF_PROG ou -1 */
static int g_editing_id = 0, g_gediting_id = 0;
static int g_sel_entry = 0, g_sel_goal = 0;
static int g_epending_delete = 0, g_gpending_delete = 0;
static int g_gprogress_id = 0;
static float g_escroll, g_gscroll;
static float g_wheel;

static Field g_fields[F_COUNT] = {{"", 10, 0}, {"", 15, 0}, {"", 47, 0}, {"", 95, 0}};
static Field g_gfields[GF_COUNT] = {{"", 63, 0}, {"", 15, 0}, {"", 10, 0}, {"", 10, 0}, {"", 15, 0}};
static Field g_gprog = {"", 15, 0};

static const char *g_labels[F_COUNT] = {
    "Data (DD-MM-AAAA)", "Valor (ex: 45,90)", "Categoria (ex: Mercado)", "Descrição (opcional)"};
static const char *g_hints[F_COUNT] = {"", "45,90", "Mercado", "Compras da semana"};
static const char *g_glabels[GF_COUNT] = {
    "Nome (ex: Viagem, Cartão)", "Valor total (ex: 5000)", "Data limite (DD-MM-AAAA)", "Contar desde", "Já feito (opcional)"};
static const char *g_ghints[GF_COUNT] = {"Reserva de emergência", "5000,00", "30-06-2027", "hoje", "0,00"};
static const Rectangle g_field_rects[4] = {
    {32, 200, 268, 36}, {32, 268, 268, 36}, {32, 336, 268, 36}, {32, 404, 268, 36}};
/* formulário de meta/dívida: "Contar desde" e "Já feito" dividem a última linha */
static const Rectangle g_gfield_rects[GF_COUNT] = {
    {32, 200, 268, 36}, {32, 268, 268, 36}, {32, 336, 268, 36}, {32, 404, 130, 36}, {170, 404, 130, 36}};

static char g_msg[128];
static Color g_msg_color;

static const char *g_months[12] = {
    "Janeiro", "Fevereiro", "Março", "Abril", "Maio", "Junho",
    "Julho", "Agosto", "Setembro", "Outubro", "Novembro", "Dezembro"};
static const char *g_wd_short[7] = {"Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sáb"};
static const char *g_wd_full[7] = {
    "Domingo", "Segunda-feira", "Terça-feira", "Quarta-feira", "Quinta-feira", "Sexta-feira", "Sábado"};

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
    if (i == 0)
        return 0;
    i--;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80)
        i--;
    return i;
}

static size_t utf8_next(const char *s, size_t i, size_t len)
{
    if (i >= len)
        return len;
    i++;
    while (i < len && ((unsigned char)s[i] & 0xC0) == 0x80)
        i++;
    return i;
}

/* Parte do texto que cabe na caixa e que mantém o cursor visível: bytes [*start, *end). */
static void field_view(const Field *f, float maxw, size_t *start, size_t *end)
{
    size_t len = strlen(f->text), cur = cursor_of(f), s = 0, e = len;
    char tmp[128];

    while (s < cur)
    {
        size_t n = cur - s;
        memcpy(tmp, f->text + s, n);
        tmp[n] = '\0';
        if (text_w(tmp, 18) <= maxw)
            break;
        s = utf8_next(f->text, s, len);
    }
    while (e > cur)
    {
        size_t n = e - s;
        memcpy(tmp, f->text + s, n);
        tmp[n] = '\0';
        if (text_w(tmp, 18) <= maxw)
            break;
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
    for (;;)
    {
        size_t n = c - s;
        memcpy(tmp, f->text + s, n);
        tmp[n] = '\0';
        float d = text_w(tmp, 18) - target;
        if (d < 0)
            d = -d;
        if (d < best_d)
        {
            best_d = d;
            best = c;
        }
        if (c >= e)
            break;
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
    if (s[0] == '\0')
    {
        *cents = 0;
        return 0;
    }
    if (parse_money(s, cents) == 0)
        return 0;

    int zeros = 0;
    for (const char *p = s; *p; p++)
    {
        if (*p == '0')
            zeros++;
        else if (*p != ',' && *p != '.')
            return 1;
    }
    if (zeros == 0)
        return 1;
    *cents = 0;
    return 0;
}

static const Entry *find_entry(int id)
{
    for (int i = 0; i < g_n; i++)
        if (g_entries[i].id == id)
            return &g_entries[i];
    return NULL;
}

static const Goal *find_goal(int id)
{
    for (int i = 0; i < g_ngoals; i++)
        if (g_goals[i].id == id)
            return &g_goals[i];
    return NULL;
}

static void on_entry(const Entry *e, void *user)
{
    (void)user;
    if (g_n == g_cap)
    {
        int ncap = g_cap ? g_cap * 2 : 64;
        Entry *p = realloc(g_entries, (size_t)ncap * sizeof *p);
        if (!p)
            return;
        g_entries = p;
        g_cap = ncap;
    }
    g_entries[g_n++] = *e;
}

static void on_category(const char *cat, int64_t total, void *user)
{
    (void)user;
    if (g_ncats >= 32)
        return;
    snprintf(g_cats[g_ncats].name, sizeof g_cats[g_ncats].name, "%s", cat);
    g_cats[g_ncats].total = total;
    g_ncats++;
}

static void on_category_in(const char *cat, int64_t total, void *user)
{
    (void)user;
    if (g_ncats_in >= 32)
        return;
    snprintf(g_cats_in[g_ncats_in].name, sizeof g_cats_in[g_ncats_in].name, "%s", cat);
    g_cats_in[g_ncats_in].total = total;
    g_ncats_in++;
}

static void on_goal(const Goal *gl, void *user)
{
    (void)user;
    if (g_ngoals == g_gcap)
    {
        int ncap = g_gcap ? g_gcap * 2 : 16;
        Goal *p = realloc(g_goals, (size_t)ncap * sizeof *p);
        if (!p)
            return;
        g_goals = p;
        g_gcap = ncap;
    }
    g_goals[g_ngoals++] = *gl;
}

/* Meta que valia em cada dia já passado do mês exibido (do histórico), para o calendário. */
static void refresh_month_plan(void)
{
    int first = ymd_to_days(g_year, g_month, 1), dim = days_in_month(g_year, g_month);

    for (int i = 0; i < 32; i++)
        g_pmeta_gain[i] = g_pmeta_debt[i] = 0;
    if (!g_gdata)
        return;

    for (int d = 1; d <= dim; d++)
    {
        int dn = first + d - 1;
        if (dn >= g_today)
            break; /* hoje e o futuro usam o plano ao vivo */
        for (int i = 0; i < g_ngoals && i < g_gdatacap; i++)
        {
            const GoalData *gd = &g_gdata[i];
            DayRec r;
            if (!plan_day_record(&g_goals[i], g_today, gd->ld, gd->lc, gd->nlog, gd->sd, gd->st, gd->nsnap, dn, &r))
                continue;
            if (g_goals[i].kind == GOAL_GANHO)
                g_pmeta_gain[d] += r.target;
            else
                g_pmeta_debt[d] += r.target;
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

    for (int i = 0; i < g_n; i++)
    {
        int d = atoi(g_entries[i].date + 8);
        if (d < 1 || d > 31)
            continue;
        g_cal_net[d] += g_entries[i].kind == KIND_RECEITA ? g_entries[i].amount_cents
                                                          : -g_entries[i].amount_cents;
        g_cal_cnt[d]++;
    }
    if (g_sel_entry && !find_entry(g_sel_entry))
        g_sel_entry = 0;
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
    for (int i = 0; i < g_ngoals; i++)
    {
        db_goal_done_on(g_db, g_goals[i].id, today_iso, &g_goals[i].done_today_cents);
        db_goal_done_on(g_db, g_goals[i].id, day_iso, &g_goals[i].done_day_cents);
    }
    refresh_month_progress();
    g_done_dirty = 0;
    g_done_day = day;
    g_done_today_key = g_today;
}

static GoalData *s_cur; /* meta que está sendo carregada (para os callbacks) */

static void on_log(const char *date, int64_t cents, void *user)
{
    int day;
    (void)user;
    if (!s_cur || date_to_days(date, &day) != 0)
        return;
    if (s_cur->nlog == s_cur->logcap)
    {
        int ncap = s_cur->logcap ? s_cur->logcap * 2 : 64;
        int *nd = realloc(s_cur->ld, (size_t)ncap * sizeof *nd);
        int64_t *nc = realloc(s_cur->lc, (size_t)ncap * sizeof *nc);
        if (nd)
            s_cur->ld = nd;
        if (nc)
            s_cur->lc = nc;
        if (!nd || !nc)
            return;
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
    if (!s_cur || date_to_days(date, &day) != 0)
        return;
    if (s_cur->nsnap == s_cur->snapcap)
    {
        int ncap = s_cur->snapcap ? s_cur->snapcap * 2 : 64;
        int *nd = realloc(s_cur->sd, (size_t)ncap * sizeof *nd);
        int64_t *nc = realloc(s_cur->st, (size_t)ncap * sizeof *nc);
        if (nd)
            s_cur->sd = nd;
        if (nc)
            s_cur->st = nc;
        if (!nd || !nc)
            return;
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

    if (g_histcap < g_ngoals)
    {
        int ncap = g_ngoals + 8;
        History *p = realloc(g_hist, (size_t)ncap * sizeof *p);
        if (!p)
            return;
        g_hist = p;
        g_histcap = ncap;
    }
    if (g_gdatacap < g_ngoals)
    {
        int ncap = g_ngoals + 8;
        GoalData *p = realloc(g_gdata, (size_t)ncap * sizeof *p);
        if (!p)
            return;
        memset(p + g_gdatacap, 0, (size_t)(ncap - g_gdatacap) * sizeof *p);
        g_gdata = p;
        g_gdatacap = ncap;
    }

    for (int i = 0; i < g_ngoals; i++)
    {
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
    db_goal_list(g_db, on_goal, NULL);
    if (g_sel_goal && !find_goal(g_sel_goal))
        g_sel_goal = 0;
    refresh_goal_progress();
    refresh_goal_history();
}

/* Qual dia a lista de lançamentos mostra: o selecionado (nas visões Mês e Dia) ou -1 para o mês todo
 * (visão Ano, ou visão Mês sem nenhum dia selecionado). */
static int list_scope_day(void)
{
    if (g_cal_view == 2)
        return effective_day();
    if (g_cal_view == 1 && g_sel_active)
        return g_cal_sel;
    return -1;
}

/* Quais lançamentos aparecem na lista (do mais recente para o mais antigo):
 * o mês todo, ou só o dia (visão Dia). */
static void rebuild_visible(void)
{
    char day_iso[11];
    int scope = list_scope_day();
    days_to_date(scope >= 0 ? scope : effective_day(), day_iso);

    if (g_viscap < g_n)
    {
        int ncap = g_n + 64;
        int *p = realloc(g_vis, (size_t)ncap * sizeof *p);
        if (!p)
        {
            g_nvis = 0;
            return;
        }
        g_vis = p;
        g_viscap = ncap;
    }
    g_nvis = 0;
    for (int i = g_n - 1; i >= 0; i--) /* g_entries vem em ordem crescente de data */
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
    if (g_editing_id == 0 && g_mode < 2)
        set_form_date_from_sel();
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
    for (int i = 0; i < GF_COUNT; i++)
        g_gfields[i].text[0] = '\0';
}

/* Muda o dia/mês de referência do calendário, recarregando o mês se for outro. */
static void set_anchor(int days)
{
    int y, m, d;
    int lo = ymd_to_days(1900, 1, 1), hi = ymd_to_days(2200, 12, 31);
    if (days < lo)
        days = lo;
    if (days > hi)
        days = hi;

    g_cal_sel = days;
    days_to_ymd(days, &y, &m, &d);
    if (y != g_year || m != g_month)
    {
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

    if (g_cal_view == 2)
    {
        set_sel(effective_day() + delta);
        return;
    }

    days_to_ymd(g_cal_sel, &y, &m, &d);
    if (g_cal_view == 0)
    {
        y += delta;
    }
    else
    {
        m += delta;
        if (m < 1)
        {
            m = 12;
            y--;
        }
        if (m > 12)
        {
            m = 1;
            y++;
        }
    }
    if (y < 1900)
        y = 1900;
    if (y > 2200)
        y = 2200;
    if (d > days_in_month(y, m))
        d = days_in_month(y, m);

    set_anchor(ymd_to_days(y, m, d));
    sync_form_date(); /* com um dia selecionado, ele acompanha a navegação */
}

/* Virou o dia com o programa aberto: se hoje era o dia selecionado, a seleção vai para o novo hoje;
 * sem nenhum dia selecionado, o mês à vista acompanha (se era o mês de ontem). */
static void follow_new_day(int old_today)
{
    if (g_sel_active && g_cal_sel == old_today)
    {
        set_sel(g_today);
    }
    else if (!g_sel_active)
    {
        int y1, m1, d1, y2, m2, d2;
        days_to_ymd(g_cal_sel, &y1, &m1, &d1);
        days_to_ymd(old_today, &y2, &m2, &d2);
        if (y1 == y2 && m1 == m2)
            set_anchor(g_today);
    }
}

static void set_mode(int m)
{
    if (g_editing_id > 0 && m >= 2)
        return; /* editando um lançamento: só despesa/receita */
    if (g_gediting_id > 0 && m < 2)
        return; /* editando uma meta: só meta/dívida */
    if (m == g_mode)
        return;
    g_mode = m;
    g_focus = -1;
    g_msg[0] = '\0';
}

static void cancel_progress(void)
{
    g_gprogress_id = 0;
    if (g_focus == GF_PROG)
        g_focus = -1;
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

    if (g_gediting_id > 0)
    {
        g_gediting_id = 0;
        reset_goal_form();
    }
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
    for (int i = 0; i < F_COUNT; i++)
        field_end(&g_fields[i]);

    g_focus = F_AMOUNT;
    set_msg("Editando lançamento. Esc cancela.", C_BLUE);
}

/* Lê e valida o formulário de lançamento. Retorna 0 se está tudo certo. */
static int read_form(Entry *e)
{
    memset(e, 0, sizeof *e);
    e->kind = g_mode;

    for (int i = 0; i < F_COUNT; i++)
        trim(g_fields[i].text);

    if (br_to_iso(g_fields[F_DATE].text, e->date) != 0)
    {
        set_msg("Data inválida. Use DD-MM-AAAA (ex: 20-11-2026).", C_RED);
        return 1;
    }
    if (parse_money(g_fields[F_AMOUNT].text, &e->amount_cents) != 0)
    {
        set_msg("Valor inválido. Ex: 45,90 (maior que zero).", C_RED);
        return 1;
    }
    if (g_fields[F_CATEGORY].text[0] == '\0')
    {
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
    while (*a == ' ')
        a++;
    while (*b == ' ')
        b++;
    la = strlen(a);
    lb = strlen(b);
    while (la > 0 && a[la - 1] == ' ')
        la--;
    while (lb > 0 && b[lb - 1] == ' ')
        lb--;
    if (la == 0 || la != lb)
        return 0;
    for (size_t i = 0; i < la; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
            return 0;
    return 1;
}

/* Meta ou dívida que um lançamento desta categoria alimenta, pelo nome:
 * uma despesa na categoria "Cartão" paga a dívida "Cartão"; uma receita conta para a meta de ganho de mesmo nome. */
static const Goal *linked_goal(int entry_kind, const char *category, const char *date_iso)
{
    int want = entry_kind == KIND_DESPESA ? GOAL_DIVIDA : GOAL_GANHO;
    for (int i = 0; i < g_ngoals; i++)
    {
        if (date_iso && strcmp(date_iso, g_goals[i].created) < 0)
            continue; /* antes do início da meta: não conta */
        if (g_goals[i].kind == want && same_name(g_goals[i].name, category))
            return &g_goals[i];
    }
    return NULL;
}

/* Conta um lançamento como "feito":
 *  - se a categoria tem o nome de uma meta/dívida (despesa -> dívida, receita -> meta de ganho), é todo dela;
 *  - senão, uma receita se divide entre as metas de ganho ativas, na proporção da meta do dia de cada uma.
 * Refazer a cada edição mantém tudo certo se o valor, a data, a categoria ou o tipo mudarem. */
static void allocate_entry(const Entry *e)
{
    const Goal *lg;
    int idx[64];
    int64_t w[64], total = 0, left = e->amount_cents;
    int n = 0;

    db_entry_progress_clear(g_db, e->id);

    {
        char today_iso[11];
        days_to_date(g_today, today_iso);
        if (strcmp(e->date, today_iso) > 0)
            return; /* lançamento futuro: só conta quando o dia chegar */
    }

    lg = linked_goal(e->kind, e->category, e->date);
    if (lg)
    {
        int updated = 0;
        db_goal_add_progress(g_db, lg->id, e->amount_cents, e->date, e->id, &updated);
        return;
    }
    if (e->kind != KIND_RECEITA)
        return;

    for (int i = 0; i < g_ngoals && n < 64; i++)
    {
        Plan p;
        plan_compute(&g_goals[i], g_today, &p);
        if (g_goals[i].kind != GOAL_GANHO || !p.active || p.per_day <= 0)
            continue;
        if (strcmp(e->date, g_goals[i].created) < 0)
            continue; /* antes do início da meta */
        idx[n] = i;
        w[n] = p.per_day;
        total += p.per_day;
        n++;
    }
    if (n == 0)
        return;

    for (int k = 0; k < n; k++)
    {
        int updated = 0;
        int64_t share = (k == n - 1) ? left : e->amount_cents * w[k] / total;
        left -= share;
        if (share > 0)
            db_goal_add_progress(g_db, g_goals[idx[k]].id, share, e->date, e->id, &updated);
    }
}

/* Meta ou dívida que o lançamento alimentaria, mas que só começa depois da data dele. */
static const Goal *skipped_by_start(const Entry *e)
{
    for (int i = 0; i < g_ngoals; i++)
    {
        const Goal *gl = &g_goals[i];
        if (strcmp(e->date, gl->created) >= 0)
            continue;
        if (e->kind == KIND_DESPESA ? (gl->kind == GOAL_DIVIDA && same_name(gl->name, e->category))
                                    : (gl->kind == GOAL_GANHO))
            return gl;
    }
    return NULL;
}

/* Se o lançamento não entrou em nenhuma meta por ser anterior ao início dela, diz isso (em vez de ficar calado). */
static void note_if_before_start(const Entry *e)
{
    const Goal *sk = skipped_by_start(e);
    char br[11], text[160];
    int has = 0;

    if (!sk || db_entry_has_progress(g_db, e->id, &has) != 0 || has)
        return;
    iso_to_br(sk->created, br);
    snprintf(text, sizeof text, "Salvo, mas a data é anterior ao início de \"%.24s\" (%s), então não conta nela. Mude \"Contar desde\" para incluir.",
             sk->name, br);
    set_msg(text, (Color){200, 110, 30, 255});
}

static void save_entry(void)
{
    Entry e;
    int day = 0;

    if (read_form(&e) != 0)
        return;
    date_to_days(e.date, &day);

    if (g_editing_id > 0)
    {
        int updated = 0;
        e.id = g_editing_id;
        if (db_update(g_db, &e, &updated) != 0)
        {
            set_msg("Erro ao atualizar no banco de dados.", C_RED);
            return;
        }
        if (updated)
            allocate_entry(&e);
        g_editing_id = 0;
        g_focus = -1;
        reset_form();
        set_msg(updated ? "Lançamento atualizado." : "Esse lançamento não existe mais.",
                updated ? C_GREEN : C_RED);
        if (updated)
            note_if_before_start(&e);
    }
    else
    {
        if (db_add(g_db, &e) != 0)
        {
            set_msg("Erro ao salvar no banco de dados.", C_RED);
            return;
        }
        e.id = (int)db_last_insert_id(g_db);
        allocate_entry(&e);
        g_fields[F_AMOUNT].text[0] = '\0';
        g_fields[F_DESC].text[0] = '\0';
        g_focus = F_AMOUNT;
        set_msg("Lançamento salvo.", C_GREEN);
        note_if_before_start(&e);
    }

    reload_goals(); /* o que a receita somou às metas aparece no "Fazer por dia" */
    reload();
    set_sel(day); /* o calendário vai para o dia do lançamento */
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

    if (g_editing_id > 0)
    {
        g_editing_id = 0;
        reset_form();
    }
    cancel_progress();

    g_gediting_id = gl.id;
    g_mode = 2 + gl.kind;
    g_gpending_delete = 0;

    snprintf(g_gfields[GF_NAME].text, sizeof g_gfields[GF_NAME].text, "%s", gl.name);
    snprintf(g_gfields[GF_TARGET].text, sizeof g_gfields[GF_TARGET].text, "%lld,%02lld",
             (long long)(gl.target_cents / 100), (long long)(gl.target_cents % 100));
    iso_to_br(gl.deadline, g_gfields[GF_DEADLINE].text);
    iso_to_br(gl.created, g_gfields[GF_START].text);
    snprintf(g_gfields[GF_DONE].text, sizeof g_gfields[GF_DONE].text, "%lld,%02lld",
             (long long)(gl.done_cents / 100), (long long)(gl.done_cents % 100));
    for (int i = 0; i < GF_COUNT; i++)
        field_end(&g_gfields[i]);

    g_focus = GF_NAME;
    set_msg("Editando. Esc cancela.", C_BLUE);
}

static int read_goal_form(Goal *gl)
{
    memset(gl, 0, sizeof *gl);
    gl->kind = g_mode - 2;
    for (int i = 0; i < GF_COUNT; i++)
        trim(g_gfields[i].text);

    if (g_gfields[GF_NAME].text[0] == '\0')
    {
        set_msg("Dê um nome para a meta ou dívida.", C_RED);
        return 1;
    }
    snprintf(gl->name, sizeof gl->name, "%s", g_gfields[GF_NAME].text);

    if (parse_money(g_gfields[GF_TARGET].text, &gl->target_cents) != 0)
    {
        set_msg("Valor total inválido. Ex: 5000,00", C_RED);
        return 1;
    }
    if (br_to_iso(g_gfields[GF_DEADLINE].text, gl->deadline) != 0)
    {
        set_msg("Data limite inválida. Use DD-MM-AAAA.", C_RED);
        return 1;
    }
    if (g_gfields[GF_START].text[0] == '\0')
    {
        days_to_date(g_today, gl->created); /* vazio = hoje */
    }
    else if (br_to_iso(g_gfields[GF_START].text, gl->created) != 0)
    {
        set_msg("Data de início inválida. Use DD-MM-AAAA ou deixe vazio (hoje).", C_RED);
        return 1;
    }
    {
        int start_day = 0, deadline_day = 0;
        date_to_days(gl->created, &start_day);
        date_to_days(gl->deadline, &deadline_day);
        if (start_day > g_today)
        {
            set_msg("A data de início não pode ser no futuro.", C_RED);
            return 1;
        }
        if (start_day > deadline_day)
        {
            set_msg("A data de início precisa ser antes do prazo.", C_RED);
            return 1;
        }
    }
    if (parse_money0(g_gfields[GF_DONE].text, &gl->done_cents) != 0)
    {
        set_msg("Valor já alcançado inválido. Ex: 200,00", C_RED);
        return 1;
    }
    return 0;
}

static void save_goal(void)
{
    Goal gl;
    if (read_goal_form(&gl) != 0)
        return;

    if (g_gediting_id > 0)
    {
        int updated = 0;
        gl.id = g_gediting_id;
        if (db_goal_update(g_db, &gl, &updated) != 0)
        {
            set_msg("Erro ao atualizar no banco de dados.", C_RED);
            return;
        }
        if (updated)
            db_goal_day_clear(g_db, gl.id); /* início, valor ou prazo mudaram: recalcula os dias */
        g_gediting_id = 0;
        set_msg(updated ? "Alterações salvas." : "Esse item não existe mais.",
                updated ? C_GREEN : C_RED);
    }
    else
    {
        if (db_goal_add(g_db, &gl) != 0)
        {
            set_msg("Erro ao salvar no banco de dados.", C_RED);
            return;
        }
        set_msg(gl.kind == GOAL_GANHO ? "Meta salva." : "Dívida salva.", C_GREEN);
    }
    reset_goal_form();
    g_focus = -1;
    /* sync_linked_entries j? recarrega as metas no final; um reload antes ? redundante */
    sync_linked_entries();
}

static Entry *s_all;
static int s_nall, s_allcap;

static void on_all_entry(const Entry *e, void *user)
{
    (void)user;
    if (s_nall == s_allcap)
    {
        int ncap = s_allcap ? s_allcap * 2 : 256;
        Entry *p = realloc(s_all, (size_t)ncap * sizeof *p);
        if (!p)
            return;
        s_all = p;
        s_allcap = ncap;
    }
    s_all[s_nall++] = *e;
}

/* Lançamentos cuja categoria tem o nome de uma meta ou dívida contam como feito dela, a partir do dia em
 * que ela foi criada e até hoje. Só entra o que ainda não foi contado, então rodar de novo não duplica. */
static void sync_linked_entries(void)
{
    char today_iso[11];
    int changed = 0;

    days_to_date(g_today, today_iso);

    /* início movido para mais tarde: lançamentos anteriores a ele deixam de contar */
    for (int i = 0; i < g_ngoals; i++)
        if (g_goals[i].created[0])
            db_goal_unlink_entries_before(g_db, g_goals[i].id, g_goals[i].created);

    s_nall = 0;
    db_entry_list_all(g_db, on_all_entry, NULL);

    for (int i = 0; i < s_nall; i++)
    {
        const Entry *e = &s_all[i];
        const Goal *lg = linked_goal(e->kind, e->category, e->date);
        int has = 0, updated = 0;

        if (!lg || strcmp(e->date, lg->created) < 0 || strcmp(e->date, today_iso) > 0)
            continue;
        if (db_entry_has_progress(g_db, e->id, &has) != 0 || has)
            continue;
        if (db_goal_add_progress(g_db, lg->id, e->amount_cents, e->date, e->id, &updated) == 0 && updated)
            changed = 1;
    }
    reload_goals(); /* (também refaz o histórico, pois o início pode ter mudado) */
    (void)changed;
}

static void start_progress(int id)
{
    g_gprogress_id = id;
    g_gpending_delete = 0;
    g_gprog.text[0] = '\0';
    g_gprog.cursor = 0;
    g_focus = GF_PROG;
}

static void confirm_progress(void)
{
    int64_t cents;
    int updated = 0;

    trim(g_gprog.text);
    if (parse_money(g_gprog.text, &cents) != 0)
    {
        set_msg("Valor inválido. Ex: 200,00 (maior que zero).", C_RED);
        return;
    }
    char iso[11];
    days_to_date(progress_day(), iso);
    if (db_goal_add_progress(g_db, g_gprogress_id, cents, iso, 0, &updated) != 0)
    {
        set_msg("Erro ao registrar o valor.", C_RED);
        return;
    }
    set_msg(updated ? "Valor registrado." : "Esse item não existe mais.",
            updated ? C_GREEN : C_RED);
    cancel_progress();
    reload_goals();
}

/* Botão "+" de uma categoria: prepara um novo lançamento nela, com a data de hoje. */
static void begin_new_in_category(int kind, const char *category)
{
    char iso[11], text[96];

    if (g_gediting_id > 0)
        cancel_goal_edit();
    if (g_editing_id > 0)
        cancel_edit();
    cancel_progress();

    g_mode = kind; /* 0 despesa, 1 receita */
    g_fields[F_AMOUNT].text[0] = '\0';
    g_fields[F_DESC].text[0] = '\0';
    snprintf(g_fields[F_CATEGORY].text, sizeof g_fields[F_CATEGORY].text, "%s", category);
    days_to_date(g_today, iso);
    iso_to_br(iso, g_fields[F_DATE].text);
    for (int i = 0; i < F_COUNT; i++)
        field_end(&g_fields[i]);

    g_focus = F_AMOUNT;
    snprintf(text, sizeof text, "Novo em \"%.30s\", com a data de hoje. Digite o valor.", category);
    set_msg(text, C_BLUE);
}

static int button(Rectangle r, const char *label, Color base, float size, int enabled)
{
    Vector2 m = GetMousePosition();
    int hover = enabled && CheckCollisionPointRec(m, r);
    Color c = base;
    if (hover)
        c = (Color){(unsigned char)(base.r * 8 / 10), (unsigned char)(base.g * 8 / 10),
                    (unsigned char)(base.b * 8 / 10), 255};

    DrawRectangleRounded(r, 0.25f, 8, c);
    Vector2 sz = MeasureTextEx(g_font, label, size, 0.5f);
    draw_text(label, r.x + (r.width - sz.x) / 2, r.y + (r.height - sz.y) / 2, size, C_WHITE);

    return hover && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
}

static void handle_typing(Field *f)
{
    size_t len = strlen(f->text);
    if (f->cursor > len)
        f->cursor = len;

    int cp;
    while ((cp = GetCharPressed()) > 0)
    {
        if (cp < 32 || cp == 127)
            continue;
        int sz = 0;
        const char *u = CodepointToUTF8(cp, &sz);
        len = strlen(f->text);
        if (len + (size_t)sz <= f->max)
        {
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
    if (IsKeyPressed(KEY_HOME))
        f->cursor = 0;
    if (IsKeyPressed(KEY_END))
        f->cursor = len;

    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && f->cursor > 0)
    {
        size_t p = utf8_prev(f->text, f->cursor);
        memmove(f->text + p, f->text + f->cursor, len - f->cursor + 1);
        f->cursor = p;
        len = strlen(f->text);
    }
    if ((IsKeyPressed(KEY_DELETE) || IsKeyPressedRepeat(KEY_DELETE)) && f->cursor < len)
    {
        size_t n = utf8_next(f->text, f->cursor, len);
        memmove(f->text + f->cursor, f->text + n, len - n + 1);
    }
}

static void draw_field_ex(const Field *f, Rectangle r, const char *label, const char *hint, int focused)
{
    if (label)
        draw_text(label, r.x, r.y - 22, 15, C_MUTED);
    DrawRectangleRec(r, C_PANEL);
    DrawRectangleLinesEx(r, focused ? 2 : 1, focused ? C_BLUE : C_BORDER);

    if (f->text[0] == '\0' && !focused)
    {
        draw_text(hint, r.x + 12, r.y + 8, 18, C_BORDER);
        return;
    }

    size_t s, e;
    char vis[128], pre[128];
    field_view(f, r.width - 26, &s, &e);
    memcpy(vis, f->text + s, e - s);
    vis[e - s] = '\0';
    draw_text(vis, r.x + 12, r.y + 8, 18, C_TEXT);

    if (focused && ((int)(GetTime() * 2) % 2 == 0))
    {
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
    if (cents >= 100000)
    {
        size_t n = strlen(out);
        if (n > 3)
            out[n - 3] = '\0';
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
    if (g_cal_view == 0)
        snprintf(title, sizeof title, "%d", y);
    else if (g_cal_view == 1)
        snprintf(title, sizeof title, "%s %d", g_months[m - 1], y);
    else
        snprintf(title, sizeof title, "%02d-%02d-%d", d, m, y);

    draw_text(title, 284 + (140 - text_w(title, 18)) / 2, 19, 18, C_TEXT);
    if (button((Rectangle){250, 16, 30, 28}, "<", C_BLUE, 16, 1))
        shift_sel(-1);
    if (button((Rectangle){428, 16, 30, 28}, ">", C_BLUE, 16, 1))
        shift_sel(+1);
    if (button((Rectangle){466, 16, 56, 28}, "Hoje", C_GRAY, 14, 1))
        set_sel(g_today);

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
    if (day >= g_today)
    {
        plan_totals(g_goals, g_ngoals, g_today, day, day, tg, td);
    }
    else
    {
        for (int i = 0; i < g_ngoals && i < g_gdatacap; i++)
        {
            const GoalData *gd = &g_gdata[i];
            DayRec r;
            if (!plan_day_record(&g_goals[i], g_today, gd->ld, gd->lc, gd->nlog, gd->sd, gd->st, gd->nsnap, day, &r))
                continue;
            if (g_goals[i].kind == GOAL_GANHO)
                *tg += r.target;
            else
                *td += r.target;
        }
    }
    for (int i = 0; i < g_ngoals; i++)
    {
        if (g_goals[i].kind == GOAL_GANHO)
            *dg += g_goals[i].done_day_cents;
        else
            *dd += g_goals[i].done_day_cents;
    }
}

static void draw_value_row(float y, const char *label, int64_t cents, Color c)
{
    char buf[48];
    format_money(cents, buf, sizeof buf);
    draw_text(label, 32, y + 5, 13, C_MUTED);
    draw_text_right(buf, 300, y, 18, c);
}

/* "Ganhos: R$ 40,00 de R$ 72,46" (ou só o feito, em dias passados) */
static void draw_kind_line(float y, const char *label, int64_t target, int64_t done, int show_target)
{
    char a[48], b[48], buf[110];

    draw_text(label, 32, y, 12, C_MUTED);
    format_money(done, a, sizeof a);
    if (!show_target)
        snprintf(buf, sizeof buf, "%s", a);
    else if (target == 0 && done == 0)
        snprintf(buf, sizeof buf, "sem meta");
    else
    {
        format_money(target, b, sizeof b);
        snprintf(buf, sizeof buf, "%s de %s", a, b);
    }
    draw_text_right(buf, 300, y, 12, (target > 0 && done >= target) ? C_GREEN : C_TEXT);
}

static void draw_day_panel(void)
{
    int day = effective_day();
    int64_t tg = 0, td = 0, dg = 0, dd = 0;
    char iso[11], br[11], title[48];

    DrawRectangleRec((Rectangle){16, 534, 300, 178}, C_PANEL);
    draw_text("FAZER POR DIA", 32, 546, 13, C_MUTED);

    days_to_date(day, iso);
    iso_to_br(iso, br);
    snprintf(title, sizeof title, "%s%s", day == g_today ? "Hoje · " : "", br);
    draw_text_right(title, 300, 546, 13, C_TEXT);

    if (g_ngoals == 0)
    {
        draw_text("Cadastre uma meta ou dívida para", 32, 590, 13, C_MUTED);
        draw_text("ver o que fazer em cada dia.", 32, 610, 13, C_MUTED);
        return;
    }

    day_totals(day, &tg, &td, &dg, &dd);

    int64_t meta = tg + td, feito = dg + dd;
    int64_t falta = (tg > dg ? tg - dg : 0) + (td > dd ? td - dd : 0);
    int64_t credit = (dg < tg ? dg : tg) + (dd < td ? dd : td);

    draw_value_row(566, "Meta do dia", meta, C_TEXT);
    draw_value_row(590, "Já feito", feito, C_GREEN);
    if (meta == 0)
    {
        draw_text("Falta", 32, 619, 13, C_MUTED);
        draw_text_right(day < g_today ? "sem meta nesse dia" : "nenhuma meta ativa", 300, 620, 13, C_MUTED);
    }
    else if (falta == 0)
    {
        draw_text("Falta", 32, 619, 13, C_MUTED);
        draw_text_right("Meta cumprida!", 300, 614, 18, C_GREEN);
    }
    else
    {
        draw_value_row(614, "Falta", falta, C_BLUE);
    }

    DrawRectangle(32, 646, 268, 8, C_BORDER);
    if (meta > 0)
        DrawRectangle(32, 646, (int)(268.0 * (double)credit / (double)meta), 8, falta == 0 ? C_GREEN : C_BLUE);

    draw_kind_line(662, "Ganhos", tg, dg, 1);
    draw_kind_line(680, "Dívidas", td, dd, 1);
}

/* Escreve o texto em até duas linhas de width pixels (a segunda termina com "..." se faltar espaço). */
static void draw_wrapped(const char *text, float x, float y, float width, float size, float line_h, Color c)
{
    char l1[160], l2[160], tmp[160];
    size_t len = strlen(text), i = 0, last_space = 0, cut;

    if (text_w(text, size) <= width)
    {
        draw_text(text, x, y, size, c);
        return;
    }
    while (i < len)
    {
        size_t n = utf8_next(text, i, len);
        if (n >= sizeof tmp)
            break;
        memcpy(tmp, text, n);
        tmp[n] = '\0';
        if (text_w(tmp, size) > width)
            break;
        if (text[i] == ' ')
            last_space = i;
        i = n;
    }
    cut = last_space > 0 ? last_space : i;
    memcpy(l1, text, cut);
    l1[cut] = '\0';
    const char *rest = text + cut;
    while (*rest == ' ')
        rest++;
    fit_text(rest, size, width, l2, sizeof l2);
    draw_text(l1, x, y, size, c);
    draw_text(l2, x, y + line_h, size, c);
}

static void draw_form(void)
{
    static const char *mode_names[4] = {"Despesa", "Receita", "Meta de ganho", "Dívida"};
    static const Rectangle mode_rects[4] = {
        {32, 110, 128, 30}, {164, 110, 128, 30}, {32, 144, 128, 30}, {164, 144, 128, 30}};
    const Color mode_colors[4] = {C_RED, C_GREEN, C_GREEN, C_RED};

    int goal_mode = g_mode >= 2;
    int editing = goal_mode ? g_gediting_id > 0 : g_editing_id > 0;
    Field *arr = goal_mode ? g_gfields : g_fields;
    const char **labels = goal_mode ? g_glabels : g_labels;
    const char **hints = goal_mode ? g_ghints : g_hints;
    const Rectangle *rects = goal_mode ? g_gfield_rects : g_field_rects;
    const int nf = goal_mode ? GF_COUNT : F_COUNT;

    DrawRectangleRec((Rectangle){16, 70, 300, 452}, C_PANEL);

    if (goal_mode)
        draw_text(editing ? "Editar meta ou dívida" : "Nova meta ou dívida", 32, 82, 18, editing ? C_BLUE : C_TEXT);
    else
        draw_text(editing ? "Editar lançamento" : "Novo lançamento", 32, 82, 18, editing ? C_BLUE : C_TEXT);

    for (int i = 0; i < 4; i++)
    {
        int allowed = !((g_editing_id > 0 && i >= 2) || (g_gediting_id > 0 && i < 2));
        Color c = i == g_mode ? mode_colors[i] : C_GRAY;
        if (!allowed)
            c = (Color){205, 210, 220, 255};
        if (button(mode_rects[i], mode_names[i], c, 14, allowed))
            set_mode(i);
    }

    for (int i = 0; i < nf; i++)
    {
        const Goal *lk = (!goal_mode && i == F_CATEGORY) ? linked_goal(g_mode, arr[i].text, NULL) : NULL;
        if (lk)
        {
            char lbl[160], fit[160];
            snprintf(lbl, sizeof lbl, "Conta para %s: %s", lk->kind == GOAL_DIVIDA ? "a dívida" : "a meta", lk->name);
            fit_text(lbl, 13, 268, fit, sizeof fit);
            draw_field_ex(&arr[i], rects[i], NULL, hints[i], g_focus == i);
            draw_text(fit, rects[i].x, rects[i].y - 21, 13, C_GREEN);
        }
        else
        {
            draw_field_ex(&arr[i], rects[i], labels[i], hints[i], g_focus == i);
        }
    }

    if (editing)
    {
        if (button((Rectangle){32, 452, 170, 38}, "Salvar alterações", C_BLUE, 15, 1))
            goal_mode ? save_goal() : save_entry();
        if (button((Rectangle){208, 452, 92, 38}, "Cancelar", C_GRAY, 15, 1))
            goal_mode ? cancel_goal_edit() : cancel_edit();
    }
    else
    {
        if (button((Rectangle){32, 452, 268, 38}, "Salvar", C_BLUE, 16, 1))
            goal_mode ? save_goal() : save_entry();
    }

    if (g_msg[0])
        draw_wrapped(g_msg, 32, 494, 268, 12, 14, g_msg_color);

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

    if (dn == last_dn && now - last_t < 0.4)
    {
        last_dn = -1;
        set_sel(dn);
        g_cal_view = 2;
        return;
    }
    last_dn = dn;
    last_t = now;

    if (g_sel_active && dn == g_cal_sel)
        clear_sel();
    else
        set_sel(dn);
}

/* No Ano: um clique seleciona o mês (a lista mostra os lançamentos dele); dois cliques abrem o mês. */
static void month_clicked(int first, int is_now)
{
    static double last_t = -10.0;
    static int last_first = -1;
    double now = GetTime();

    if (first == last_first && now - last_t < 0.4)
    {
        last_first = -1;
        if (is_now)
        {
            set_sel(g_today);
        }
        else
        {
            set_anchor(first); /* abre o mês, sem escolher um dia */
            clear_sel();
        }
        g_cal_view = 1;
        return;
    }
    last_first = first;
    last_t = now;
    set_anchor(first); /* só seleciona o mês */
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

    for (int i = 0; i < 12; i++)
    {
        Rectangle r = {344 + (i % 4) * 149, 146 + (i / 4) * 124, 141, 116};
        int first = ymd_to_days(y, i + 1, 1);
        int last = first + days_in_month(y, i + 1) - 1;
        int hover = CheckCollisionPointRec(mp, r);
        int is_now = (g_today >= first && g_today <= last);
        int is_sel = (g_cal_sel >= first && g_cal_sel <= last);
        int64_t mg = 0, md = 0;
        char buf[48];

        DrawRectangleRec(r, hover ? (Color){232, 240, 252, 255} : (Color){248, 249, 252, 255});
        DrawRectangleLinesEx(r, is_sel ? 2 : 1, is_sel ? C_BLUE : C_BORDER);
        if (hl && plan_amount(hl, g_today, first, last) > 0)
            DrawRectangle((int)r.x, (int)r.y, (int)r.width, 4, hl->kind == GOAL_GANHO ? C_GREEN : C_RED);

        draw_text(g_months[i], r.x + 10, r.y + 10, 15, is_now ? C_BLUE : C_TEXT);

        plan_totals(g_goals, g_ngoals, g_today, first, last, &mg, &md);
        if (mg == 0 && md == 0)
        {
            draw_text("Nada planejado", r.x + 10, r.y + 52, 12, C_MUTED);
        }
        else
        {
            draw_text("Ganhos", r.x + 10, r.y + 42, 12, C_MUTED);
            fmt_cell(mg, buf, sizeof buf);
            draw_text_right(buf, r.x + r.width - 10, r.y + 40, 14, C_GREEN);
            draw_text("Dívidas", r.x + 10, r.y + 72, 12, C_MUTED);
            fmt_cell(md, buf, sizeof buf);
            draw_text_right(buf, r.x + r.width - 10, r.y + 70, 14, C_RED);
        }

        if (hover && IsMouseButtonReleased(MOUSE_BUTTON_LEFT))
            month_clicked(first, is_now);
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

    for (int day = 1; day <= dim; day++)
    {
        int idx = wd0 + day - 1;
        Rectangle r = {344 + (idx % 7) * 84, 142 + (idx / 7) * 62, 80, 58};
        int dn = first + day - 1;
        int hover = CheckCollisionPointRec(mp, r);
        int is_today = (dn == g_today), is_sel = (g_sel_active && dn == g_cal_sel);
        int64_t tg = 0, td = 0, fg = g_prog_gain[day], fd = g_prog_debt[day];
        const Color c_below_cell = {225, 140, 50, 255}; /* dia passado que ficou abaixo da meta */
        char buf[64], num[48];

        DrawRectangleRec(r, hover ? (Color){232, 240, 252, 255}
                                  : (is_today ? (Color){238, 244, 255, 255} : (Color){248, 249, 252, 255}));
        DrawRectangleLinesEx(r, is_sel ? 2 : 1, is_sel ? C_BLUE : (is_today ? (Color){150, 175, 230, 255} : C_BORDER));
        if (hl && plan_amount(hl, g_today, dn, dn) > 0)
            DrawRectangle((int)r.x, (int)r.y, (int)r.width, 4, hl->kind == GOAL_GANHO ? C_GREEN : C_RED);

        snprintf(num, sizeof num, "%d", day);
        draw_text(num, r.x + 5, r.y + 4, 13, is_today ? C_BLUE : C_TEXT);

        /* três linhas sempre na mesma ordem: Meta, Feito, Falta (ganhos e dívidas somados);
         * dias passados mostram a meta que valia naquele dia */
        if (dn >= g_today)
            plan_totals(g_goals, g_ngoals, g_today, dn, dn, &tg, &td);
        else
        {
            tg = g_pmeta_gain[day];
            td = g_pmeta_debt[day];
        }
        {
            int64_t meta = tg + td, feito = fg + fd;
            int64_t falta = (tg > fg ? tg - fg : 0) + (td > fd ? td - fd : 0);

            if (meta > 0)
            {
                fmt_num(meta, num, sizeof num);
                snprintf(buf, sizeof buf, "Meta %s", num);
                draw_text(buf, r.x + 5, r.y + 17, 11, C_TEXT);

                fmt_num(feito, num, sizeof num);
                snprintf(buf, sizeof buf, "Feito %s", num);
                draw_text(buf, r.x + 5, r.y + 29, 11, feito > 0 ? C_GREEN : C_MUTED);

                if (falta == 0)
                {
                    draw_text("Cumprida", r.x + 5, r.y + 41, 11, C_GREEN);
                }
                else
                {
                    fmt_num(falta, num, sizeof num);
                    snprintf(buf, sizeof buf, "Falta %s", num);
                    draw_text(buf, r.x + 5, r.y + 41, 11, dn < g_today ? c_below_cell : C_BLUE);
                }
            }
            else if (feito > 0)
            { /* houve valor registrado, mas não havia meta nesse dia */
                fmt_num(feito, num, sizeof num);
                snprintf(buf, sizeof buf, "Feito %s", num);
                draw_text(buf, r.x + 5, r.y + 29, 11, C_GREEN);
            }
        }

        if (g_cal_cnt[day] > 0) /* quadradinho: o dia tem lançamentos */
            DrawRectangle((int)r.x + 66, (int)r.y + 6, 6, 6, g_cal_net[day] < 0 ? C_RED : C_GREEN);

        if (hover && IsMouseButtonReleased(MOUSE_BUTTON_LEFT))
            day_clicked(dn);
    }

    plan_totals(g_goals, g_ngoals, g_today, first, first + dim - 1, &mg, &md);
    draw_plan_line(344, 516, 14, "Plano do mês:", mg, md);
}

static void draw_cal_day(void)
{
    const float x_meta = 690, x_feito = 810, x_falta = 930;
    int day = effective_day();
    int y, m, d;
    char head[96], mn[16], buf[160], money[48];
    int64_t sum_meta = 0, sum_feito = 0, sum_falta = 0;
    float yy = 226;
    int shown = 0, hidden = 0;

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
    draw_text_right("Falta", x_falta, 202, 12, C_MUTED);
    DrawRectangle(344, 220, 586, 1, C_BORDER);

    for (int i = 0; i < g_ngoals; i++)
    {
        const Goal *gl = &g_goals[i];
        int64_t meta = 0;
        int64_t feito = gl->done_day_cents;

        if (day >= g_today)
        {
            meta = plan_amount(gl, g_today, day, day);
        }
        else if (i < g_gdatacap)
        {
            const GoalData *gd = &g_gdata[i];
            DayRec r;
            if (plan_day_record(gl, g_today, gd->ld, gd->lc, gd->nlog, gd->sd, gd->st, gd->nsnap, day, &r))
                meta = r.target;
        }
        int64_t falta = meta > feito ? meta - feito : 0;
        if (meta <= 0 && feito <= 0)
            continue;

        sum_meta += meta;
        sum_feito += feito;
        sum_falta += falta;
        if (shown >= 8)
        {
            hidden++;
            continue;
        }

        DrawRectangle(344, (int)yy, 3, 20, gl->kind == GOAL_GANHO ? C_GREEN : C_RED);
        fit_text(gl->name, 14, 250, buf, sizeof buf);
        draw_text(buf, 356, yy + 2, 14, C_TEXT);

        if (meta <= 0)
        {
            draw_text_right("-", x_meta, yy + 2, 14, C_MUTED);
            draw_text_right("-", x_falta, yy + 2, 14, C_MUTED);
        }
        else
        {
            format_money(meta, money, sizeof money);
            draw_text_right(money, x_meta, yy + 2, 14, C_TEXT);
            if (falta == 0)
            {
                draw_text_right("Cumprida", x_falta, yy + 2, 14, C_GREEN);
            }
            else
            {
                format_money(falta, money, sizeof money);
                draw_text_right(money, x_falta, yy + 2, 14, day < g_today ? C_RED : C_BLUE);
            }
        }
        format_money(feito, money, sizeof money);
        draw_text_right(money, x_feito, yy + 2, 14, feito > 0 ? C_GREEN : C_MUTED);

        yy += 26;
        shown++;
    }
    if (shown == 0)
        draw_text("Nenhuma meta ou dívida ativa neste dia.", 344, 230, 14, C_MUTED);
    if (hidden > 0)
    {
        snprintf(buf, sizeof buf, "+ %d outros itens", hidden);
        draw_text(buf, 356, yy + 2, 12, C_MUTED);
    }

    DrawRectangle(344, 440, 586, 1, C_BORDER);
    draw_text("Total do dia", 356, 452, 15, C_TEXT);
    if (sum_meta <= 0)
    {
        draw_text_right("-", x_meta, 452, 15, C_MUTED);
        draw_text_right("-", x_falta, 452, 15, C_MUTED);
    }
    else
    {
        format_money(sum_meta, money, sizeof money);
        draw_text_right(money, x_meta, 452, 15, C_TEXT);
        if (sum_falta == 0)
        {
            draw_text_right("Cumprida", x_falta, 452, 15, C_GREEN);
        }
        else
        {
            format_money(sum_falta, money, sizeof money);
            draw_text_right(money, x_falta, 452, 15, day < g_today ? C_RED : C_BLUE);
        }
    }
    format_money(sum_feito, money, sizeof money);
    draw_text_right(money, x_feito, 452, 15, sum_feito > 0 ? C_GREEN : C_MUTED);

    /* hoje: o que faltar da meta é repassado aos dias seguintes */
    if (day == g_today)
    {
        int64_t next_if_stop = 0, next_on_pace = 0;
        char a[48], b[48];
        for (int i = 0; i < g_ngoals; i++)
        {
            next_if_stop += g_hist ? g_hist[i].tomorrow : 0;
            next_on_pace += plan_amount(&g_goals[i], g_today, g_today + 1, g_today + 1);
        }
        if (next_if_stop > 0)
        {
            format_money(next_on_pace, a, sizeof a);
            format_money(next_if_stop, b, sizeof b);
            if (next_if_stop > next_on_pace)
                snprintf(buf, sizeof buf, "Se hoje terminar assim, o que faltar passa para os dias seguintes: amanhã a meta sobe de %s para %s.", a, b);
            else
                snprintf(buf, sizeof buf, "Se hoje terminar assim, amanhã a meta é %s.", b);
            draw_text(buf, 344, 472, 12, C_MUTED);
        }
    }

    if (y == g_year && m == g_month)
    {
        int64_t net = g_cal_net[d];
        format_money(net < 0 ? -net : net, money, sizeof money);
        snprintf(buf, sizeof buf, "Saldo real do dia (lançamentos): %s%s (%d %s)", net < 0 ? "-" : "", money,
                 g_cal_cnt[d], g_cal_cnt[d] == 1 ? "lançamento" : "lançamentos");
        draw_text(buf, 344, 496, 14, net < 0 ? C_RED : (g_cal_cnt[d] ? C_GREEN : C_MUTED));
    }
}

static void draw_calendar(void)
{
    static const char *vnames[3] = {"Ano", "Mês", "Dia"};
    int y, m, d;

    DrawRectangleRec((Rectangle){328, 70, 620, 470}, C_PANEL);

    for (int i = 0; i < 3; i++)
        if (button((Rectangle){344 + i * 68, 82, 64, 28}, vnames[i], g_cal_view == i ? C_BLUE : C_GRAY, 14, 1))
        {
            g_cal_view = i;
            if (i == 2 && !g_sel_active)
                set_sel(g_today); /* a visão Dia precisa de um dia */
        }

    draw_text_right("Cada dia: Meta, Feito, Falta · quadrado = lançamento", 932, 90, 12, C_MUTED);

    days_to_ymd(g_cal_sel, &y, &m, &d);
    if (g_cal_view == 0)
        draw_cal_year(y);
    else if (g_cal_view == 1)
        draw_cal_month(y, m);
    else
        draw_cal_day();
}

/* Bloco "por categoria": barras proporcionais, o total de cada categoria e um botão "+" para
 * lançar nela (a linha toda também é clicável). Despesas em vermelho, receitas em verde. */
static void draw_category_block(int kind, Rectangle panel, const char *title,
                                const CatTotal *cats, int n, int64_t total)
{
    const Color accent = kind == KIND_RECEITA ? C_GREEN : C_RED;
    const Rectangle view = {panel.x + 4, panel.y + 36, panel.width - 8, 120};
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
    if (in_view && max_scroll > 0)
    {
        g_cscroll[kind] -= g_wheel * row_h;
        g_wheel = 0;
    }
    if (g_cscroll[kind] < 0)
        g_cscroll[kind] = 0;
    if (g_cscroll[kind] > max_scroll)
        g_cscroll[kind] = max_scroll;

    if (n == 0)
    {
        draw_text(kind == KIND_RECEITA ? "Sem receitas neste mês." : "Sem despesas neste mês.",
                  panel.x + 12, panel.y + 46, 13, C_MUTED);
        return;
    }

    int64_t max = cats[0].total; /* já vem ordenado do maior para o menor */
    BeginScissorMode(view.x, view.y, view.width, view.height);
    for (int i = 0; i < n; i++)
    {
        float y = view.y + i * row_h - g_cscroll[kind];
        if (y + row_h < view.y || y > view.y + view.height)
            continue;

        Rectangle rr = {view.x, y, view.width, row_h - 2};
        Rectangle btn = {panel.x + panel.width - 34, y + 1, 24, 20};
        int row_hover = in_view && CheckCollisionPointRec(m, rr);

        if (row_hover)
            DrawRectangleRec(rr, (Color){244, 246, 250, 255});
        fit_text(cats[i].name, 13, 72, buf, sizeof buf);
        draw_text(buf, panel.x + 12, y + 3, 13, C_TEXT);

        float len = max > 0 ? (float)((double)cats[i].total / (double)max * 96.0) : 0;
        if (len < 3)
            len = 3;
        DrawRectangle((int)(panel.x + 88), (int)y + 4, (int)len, 14, accent);

        format_money(cats[i].total, money, sizeof money);
        draw_text_right(money, panel.x + panel.width - 40, y + 4, 12, accent);

        int pressed = button(btn, "+", accent, 16, in_view);
        if (pressed || (row_hover && !CheckCollisionPointRec(m, btn) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)))
            add_idx = i;
    }
    EndScissorMode();

    if (max_scroll > 0)
    {
        float bar_h = view.height * view.height / content_h;
        float bar_y = view.y + (g_cscroll[kind] / max_scroll) * (view.height - bar_h);
        DrawRectangle((int)(panel.x + panel.width - 5), (int)bar_y, 3, (int)bar_h, C_BORDER);
    }

    if (add_idx >= 0)
        begin_new_in_category(kind, cats[add_idx].name);
}

static void draw_category_blocks(void)
{
    draw_category_block(KIND_DESPESA, (Rectangle){328, 552, 304, 160}, "Despesas por categoria",
                        g_cats, g_ncats, g_expense);
    draw_category_block(KIND_RECEITA, (Rectangle){644, 552, 304, 160}, "Receitas por categoria",
                        g_cats_in, g_ncats_in, g_income);
}

/* ---------- desenho: listas ---------- */

static void draw_goals_panel(void)
{
    const Rectangle view = {968, 108, 288, 222};
    const float row_h = 74;
    Vector2 m = GetMousePosition();
    int in_view = CheckCollisionPointRec(m, view);

    DrawRectangleRec((Rectangle){960, 70, 304, 320}, C_PANEL);
    draw_text("Metas e dívidas", 976, 82, 16, C_TEXT);

    float content_h = g_ngoals * row_h;
    float max_scroll = content_h > view.height ? content_h - view.height : 0;
    if (in_view && max_scroll > 0)
    {
        g_gscroll -= g_wheel * row_h / 2;
        g_wheel = 0;
    }
    if (g_gscroll < 0)
        g_gscroll = 0;
    if (g_gscroll > max_scroll)
        g_gscroll = max_scroll;

    if (g_ngoals == 0)
    {
        draw_text("Nenhuma meta ou dívida.", 976, 120, 14, C_MUTED);
        draw_text("Use o formulário ao lado.", 976, 142, 12, C_MUTED);
    }

    BeginScissorMode(view.x, view.y, view.width, view.height);
    for (int i = 0; i < g_ngoals; i++)
    {
        float y = view.y + i * row_h - g_gscroll;
        if (y + row_h < view.y || y > view.y + view.height)
            continue;

        const Goal *gl = &g_goals[i];
        Plan p;
        plan_compute(gl, g_today, &p);
        int is_gain = (gl->kind == GOAL_GANHO);
        Color accent = is_gain ? C_GREEN : C_RED;
        Rectangle rr = {view.x, y, view.width, row_h - 3};
        char buf[160], buf2[160], a[48], b[48], br[11];

        DrawRectangleRec(rr, gl->id == g_sel_goal ? (Color){225, 235, 252, 255}
                                                  : (i % 2 ? (Color){248, 249, 252, 255} : C_PANEL));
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

        if (p.done)
        {
            snprintf(buf, sizeof buf, "%s", is_gain ? "Meta alcançada!" : "Dívida quitada!");
        }
        else if (p.overdue)
        {
            format_money(p.remaining, a, sizeof a);
            snprintf(buf, sizeof buf, "Prazo vencido · faltam %s", a);
        }
        else
        {
            format_money(p.per_day, a, sizeof a);
            format_money(p.remaining, b, sizeof b);
            char c2[48];
            format_money(p.done_today, c2, sizeof c2);
            /* "Hoje: 10,00 de 30,32 · faltam R$ 990,50" (sem o "R$ " repetido, para caber) */
            snprintf(buf, sizeof buf, "Hoje: %s de %s · faltam %s", c2 + 3, a + 3, b);
        }
        fit_text(buf, 12, 268, buf2, sizeof buf2);
        draw_text(buf2, 978, y + 52, 12, (p.done || (p.per_day > 0 && p.done_today >= p.per_day)) ? C_GREEN : (p.overdue ? C_RED : accent));

        if (in_view && CheckCollisionPointRec(m, rr) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT))
        {
            g_sel_goal = (g_sel_goal == gl->id) ? 0 : gl->id; /* seleciona: o calendário destaca os dias dela */
            g_gpending_delete = 0;
            if (g_gprogress_id)
                cancel_progress();
        }
    }
    EndScissorMode();

    if (max_scroll > 0)
    {
        float bar_h = view.height * view.height / content_h;
        float bar_y = view.y + (g_gscroll / max_scroll) * (view.height - bar_h);
        DrawRectangle(1256, (int)bar_y, 4, (int)bar_h, C_BORDER);
    }

    /* faixa de ações da meta selecionada */
    DrawRectangle(968, 336, 288, 1, C_BORDER);
    if (g_gprogress_id)
    {
        const Goal *pg = find_goal(g_gprogress_id);
        Rectangle fr = {976, 354, 130, 30};

        {
            char iso[11], br[11], lbl[64];
            days_to_date(progress_day(), iso);
            iso_to_br(iso, br);
            snprintf(lbl, sizeof lbl, "%s em %s?", pg && pg->kind == GOAL_DIVIDA ? "Quanto você pagou" : "Quanto você ganhou", br);
            draw_text(lbl, 976, 340, 12, C_MUTED);
        }
        if (CheckCollisionPointRec(m, fr) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        {
            g_focus = GF_PROG;
            g_gprog.cursor = field_pos_from_x(&g_gprog, fr, m.x);
        }
        draw_field_ex(&g_gprog, fr, NULL, "200,00", g_focus == GF_PROG);
        if (button((Rectangle){1112, 354, 50, 30}, "OK", C_BLUE, 14, 1))
            confirm_progress();
        if (g_gprogress_id && button((Rectangle){1166, 354, 82, 30}, "Cancelar", C_GRAY, 14, 1))
            cancel_progress();
    }
    else if (g_gpending_delete)
    {
        draw_text("Apagar esta meta?", 976, 358, 14, C_RED);
        int yes = button((Rectangle){1110, 350, 62, 32}, "Sim", C_RED, 14, 1);
        int no = button((Rectangle){1180, 350, 62, 32}, "Não", C_GRAY, 14, 1);
        if (yes)
        {
            int removed = 0;
            if (g_gediting_id == g_gpending_delete)
                cancel_goal_edit();
            if (db_goal_delete(g_db, g_gpending_delete, &removed) == 0)
                set_msg("Item apagado.", C_MUTED);
            g_sel_goal = 0;
            g_gpending_delete = 0;
            reload_goals();
        }
        else if (no)
        {
            g_gpending_delete = 0;
        }
    }
    else if (g_sel_goal)
    {
        const Goal *sg = find_goal(g_sel_goal);
        Color accent = sg && sg->kind == GOAL_DIVIDA ? C_RED : C_GREEN;
        int b_val = button((Rectangle){976, 350, 86, 32}, "+ Valor", accent, 14, 1);
        int b_edit = button((Rectangle){1070, 350, 80, 32}, "Editar", C_BLUE, 14, 1);
        int b_del = button((Rectangle){1158, 350, 86, 32}, "Apagar", C_GRAY, 14, 1);
        if (b_val)
            start_progress(g_sel_goal);
        else if (b_edit)
        {
            if (sg)
                start_goal_edit(sg);
        }
        else if (b_del)
            g_gpending_delete = g_sel_goal;
    }
    else
    {
        draw_text("Clique numa meta para ver as ações.", 976, 342, 12, C_MUTED);
        draw_text("Lançamentos com a categoria igual ao nome da", 976, 358, 12, C_MUTED);
        draw_text("meta contam como feito dela, desde o início.", 976, 374, 12, C_MUTED);
    }
}

static void draw_entries_panel(void)
{
    const Rectangle view = {968, 440, 288, 222};
    const float row_h = 28;
    Vector2 m = GetMousePosition();
    int in_view = CheckCollisionPointRec(m, view);
    char title[64];

    DrawRectangleRec((Rectangle){960, 402, 304, 310}, C_PANEL);
    int scope = list_scope_day();
    if (scope >= 0)
    {
        char iso[11], br[11];
        days_to_date(scope, iso);
        iso_to_br(iso, br);
        snprintf(title, sizeof title, "Lançamentos de %s", br);
    }
    else
    {
        snprintf(title, sizeof title, "Lançamentos de %s", g_months[g_month - 1]);
    }
    draw_text(title, 976, 414, 16, C_TEXT);

    float content_h = g_nvis * row_h;
    float max_scroll = content_h > view.height ? content_h - view.height : 0;
    if (in_view && max_scroll > 0)
    {
        g_escroll -= g_wheel * row_h;
        g_wheel = 0;
    }
    if (g_escroll < 0)
        g_escroll = 0;
    if (g_escroll > max_scroll)
        g_escroll = max_scroll;

    if (g_nvis == 0)
        draw_text(scope >= 0 ? "Nenhum lançamento neste dia." : "Nenhum lançamento neste mês.", 976, 452, 14, C_MUTED);

    BeginScissorMode(view.x, view.y, view.width, view.height);
    for (int k = 0; k < g_nvis; k++)
    {
        float y = view.y + k * row_h - g_escroll;
        if (y + row_h < view.y || y > view.y + view.height)
            continue;

        const Entry *e = &g_entries[g_vis[k]];
        int is_income = (e->kind == KIND_RECEITA);
        Rectangle rr = {view.x, y, view.width, row_h - 2};
        char buf[200], buf2[200], money[48], dm[8];

        DrawRectangleRec(rr, e->id == g_sel_entry ? (Color){225, 235, 252, 255}
                                                  : (k % 2 ? (Color){248, 249, 252, 255} : C_PANEL));

        snprintf(dm, sizeof dm, "%.2s-%.2s", e->date + 8, e->date + 5);
        draw_text(dm, 976, y + 6, 12, C_MUTED);

        if (strcmp(e->description, "-") == 0)
            snprintf(buf, sizeof buf, "%s", e->category);
        else
            snprintf(buf, sizeof buf, "%s · %s", e->category, e->description);
        fit_text(buf, 13, 142, buf2, sizeof buf2);
        draw_text(buf2, 1020, y + 5, 13, C_TEXT);

        format_money(is_income ? e->amount_cents : -e->amount_cents, money, sizeof money);
        draw_text_right(money, 1250, y + 6, 12, is_income ? C_GREEN : C_RED);

        if (in_view && CheckCollisionPointRec(m, rr) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT))
        {
            g_sel_entry = (g_sel_entry == e->id) ? 0 : e->id;
            g_epending_delete = 0;
        }
    }
    EndScissorMode();

    if (max_scroll > 0)
    {
        float bar_h = view.height * view.height / content_h;
        float bar_y = view.y + (g_escroll / max_scroll) * (view.height - bar_h);
        DrawRectangle(1256, (int)bar_y, 4, (int)bar_h, C_BORDER);
    }

    /* faixa de ações do lançamento selecionado */
    DrawRectangle(968, 668, 288, 1, C_BORDER);
    if (g_epending_delete)
    {
        draw_text("Apagar este lançamento?", 976, 686, 14, C_RED);
        int yes = button((Rectangle){1126, 674, 56, 30}, "Sim", C_RED, 14, 1);
        int no = button((Rectangle){1190, 674, 56, 30}, "Não", C_GRAY, 14, 1);
        if (yes)
        {
            int removed = 0;
            if (g_editing_id == g_epending_delete)
                cancel_edit();
            if (db_delete(g_db, g_epending_delete, &removed) == 0)
                set_msg("Lançamento apagado.", C_MUTED);
            g_sel_entry = 0;
            g_epending_delete = 0;
            reload_goals();
            reload();
        }
        else if (no)
        {
            g_epending_delete = 0;
        }
    }
    else if (g_sel_entry)
    {
        const Entry *se = find_entry(g_sel_entry);
        int b_edit = button((Rectangle){976, 674, 120, 30}, "Editar", C_BLUE, 14, 1);
        int b_del = button((Rectangle){1104, 674, 120, 30}, "Apagar", C_GRAY, 14, 1);
        if (b_edit)
        {
            if (se)
                start_edit(se);
        }
        else if (b_del)
            g_epending_delete = g_sel_entry;
    }
    else
    {
        draw_text("Clique num lançamento para editar ou apagar.", 976, 686, 12, C_MUTED);
    }
}

/* ---------- desenho: progresso das metas e dívidas ---------- */

static void draw_progress_panel(void)
{
    const Rectangle view = {1284, 138, 304, 566};
    const float card_h = 188;
    Vector2 m = GetMousePosition();
    int in_view = CheckCollisionPointRec(m, view);
    const Color c_below = {225, 140, 50, 255}, c_today = {150, 175, 230, 255};

    DrawRectangleRec((Rectangle){1276, 70, 320, 642}, C_PANEL);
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
    if (in_view && max_scroll > 0)
    {
        g_pscroll -= g_wheel * 60;
        g_wheel = 0;
    }
    if (g_pscroll < 0)
        g_pscroll = 0;
    if (g_pscroll > max_scroll)
        g_pscroll = max_scroll;

    if (g_ngoals == 0)
    {
        draw_text("Cadastre uma meta ou dívida para", 1292, 150, 13, C_MUTED);
        draw_text("acompanhar o progresso dia a dia.", 1292, 170, 13, C_MUTED);
        return;
    }

    BeginScissorMode(view.x, view.y, view.width, view.height);
    for (int i = 0; i < g_ngoals; i++)
    {
        float y0 = view.y + i * card_h - g_pscroll;
        if (y0 + card_h < view.y || y0 > view.y + view.height)
            continue;

        const Goal *gl = &g_goals[i];
        const History *h = &g_hist[i];
        Plan p;
        plan_compute(gl, g_today, &p);
        int is_gain = (gl->kind == GOAL_GANHO);
        Color accent = is_gain ? C_GREEN : C_RED;
        Rectangle card = {view.x, y0, view.width, card_h - 6};
        char buf[160], buf2[160], a[48], b[48];

        DrawRectangleRec(card, gl->id == g_sel_goal ? (Color){225, 235, 252, 255} : (Color){248, 249, 252, 255});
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
        for (int k = 0; k < h->nrec; k++)
        {
            float sx = 1296 + (k % 16) * 17, sy = y0 + 30 + (k / 16) * 17;
            Color c = h->rec[k].state == 1 ? C_GREEN : (h->rec[k].state == 2 ? c_below : c_today);
            DrawRectangle((int)sx, (int)sy, 14, 14, c);
        }
        if (h->nrec == 0)
            draw_text("Sem dias para mostrar.", 1296, y0 + 31, 12, C_MUTED);
        if (h->truncated)
            draw_text("últimos 30 dias", 1520, y0 + 66, 10, C_MUTED);

        /* progresso pelas metas diárias */
        if (h->closed > 0)
        {
            snprintf(buf, sizeof buf, "Dias cumpridos: %d de %d", h->met, h->closed);
            snprintf(a, sizeof a, "%d%%", h->met * 100 / h->closed);
            draw_text(buf, 1296, y0 + 68, 13, C_TEXT);
            draw_text_right(a, 1580, y0 + 68, 13, C_TEXT);
        }
        else
        {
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
        if (p.done)
        {
            draw_text(is_gain ? "Meta alcançada!" : "Dívida quitada!", 1296, y0 + 136, 13, C_GREEN);
        }
        else if (p.overdue)
        {
            format_money(p.remaining, a, sizeof a);
            snprintf(buf, sizeof buf, "Prazo vencido. Ainda faltam %s.", a);
            draw_text(buf, 1296, y0 + 136, 12, C_RED);
        }
        else
        {
            format_money(p.done_today, a, sizeof a);
            format_money(p.per_day, b, sizeof b);
            snprintf(buf, sizeof buf, "Hoje: %s de %s", a, b);
            draw_text(buf, 1296, y0 + 136, 12, (p.per_day > 0 && p.done_today >= p.per_day) ? C_GREEN : C_TEXT);

            if (h->tomorrow > 0)
            {
                format_money(h->tomorrow, a, sizeof a);
                snprintf(buf, sizeof buf, "Amanhã, se hoje parar aqui: %s/dia", a);
            }
            else
            {
                snprintf(buf, sizeof buf, "Último dia: o que faltar vence hoje");
            }
            fit_text(buf, 12, 284, buf2, sizeof buf2);
            draw_text(buf2, 1296, y0 + 152, 12, C_MUTED);
        }

        if (h->baseline > 0)
        {
            format_money(h->baseline, a, sizeof a);
            format_money(p.per_day, b, sizeof b);
            if (p.active && p.per_day != h->baseline)
                snprintf(buf, sizeof buf, "Meta diária: era %s, agora %s", a, b);
            else
                snprintf(buf, sizeof buf, "Meta diária: %s", a);
            fit_text(buf, 11, 284, buf2, sizeof buf2);
            draw_text(buf2, 1296, y0 + 169, 11, C_MUTED);
        }

        if (in_view && CheckCollisionPointRec(m, card) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT))
        {
            g_sel_goal = (g_sel_goal == gl->id) ? 0 : gl->id;
            g_gpending_delete = 0;
            if (g_gprogress_id)
                cancel_progress();
        }
    }
    EndScissorMode();

    if (max_scroll > 0)
    {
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
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
    {
        Vector2 m = GetMousePosition();
        int hit = -1;
        for (int i = 0; i < nf; i++)
        {
            if (!CheckCollisionPointRec(m, rects[i]))
                continue;
            hit = i;
            arr[i].cursor = field_pos_from_x(&arr[i], rects[i], m.x);
        }
        g_focus = hit; /* o campo "quanto registrar" é focado pelo próprio painel, depois */
    }

    if (IsKeyPressed(KEY_TAB) && g_focus != GF_PROG)
    {
        g_focus = (g_focus + 1) % nf;
        field_end(&arr[g_focus]);
    }

    if (IsKeyPressed(KEY_ESCAPE))
    {
        if (g_gprogress_id > 0)
            cancel_progress();
        else if (g_gediting_id > 0)
            cancel_goal_edit();
        else if (g_editing_id > 0)
            cancel_edit();
    }

    Field *f = NULL;
    if (g_focus == GF_PROG)
        f = &g_gprog;
    else if (g_focus >= 0 && g_focus < nf)
        f = &arr[g_focus];

    if (f)
    {
        handle_typing(f);
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER))
        {
            if (g_focus == GF_PROG)
                confirm_progress();
            else if (goal_mode)
                save_goal();
            else
                save_entry();
        }
    }
    else
    {
        while (GetCharPressed() > 0)
        {
        } /* descarta teclas digitadas sem campo ativo */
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

    if (db_open(&g_db, "financas.db") != 0)
    {
        fprintf(stderr, "Nao foi possivel abrir o banco de dados.\n");
        return 1;
    }

    SetConfigFlags(
        FLAG_WINDOW_RESIZABLE |
        FLAG_WINDOW_HIGHDPI |
        FLAG_MSAA_4X_HINT);
    InitWindow(WIN_W, WIN_H, "Controle Financeiro");
    SetWindowMinSize(640, 360);
    {
        /* telas menores que o quadro de 1280x720: abre a janela já reduzida */
        int mw = GetMonitorWidth(0), mh = GetMonitorHeight(0);
        float fw = (mw - 60) / (float)WIN_W, fh = (mh - 140) / (float)WIN_H;
        float f = fw < fh ? fw : fh;
        if (mw > 0 && mh > 0 && f < 1.0f)
            SetWindowSize((int)(WIN_W * f), (int)(WIN_H * f));
    }
    SetTargetFPS(60);
    SetExitKey(KEY_NULL); /* ESC não fecha o programa por acidente */
    load_font();

    reset_form();
    reload();
    reload_goals();
    sync_linked_entries();

    while (!WindowShouldClose())
    {
        float sw = (float)GetScreenWidth(), sh = (float)GetScreenHeight();
        float sx = sw / WIN_W, sy = sh / WIN_H;

        g_scale = sx < sy ? sx : sy;
        if (g_scale < 0.05f)
            g_scale = 0.05f;
        g_offx = (sw - WIN_W * g_scale) / 2;
        g_offy = (sh - WIN_H * g_scale) / 2;

        g_today = today_days();
        g_wheel = GetMouseWheelMove();
        update_input();
        if (g_today != g_done_today_key)
        { /* virou o dia: metas de hoje e histórico mudam */
            if (g_done_today_key >= 0)
                follow_new_day(g_done_today_key);
            reload_goals();
            sync_linked_entries(); /* lançamentos com data de hoje passam a contar */
        }
        else if (g_done_dirty || effective_day() != g_done_day)
            refresh_goal_progress(); /* seleção mudou ou houve registro */
        rebuild_visible();

        float dpi = (float)GetRenderWidth() / GetScreenWidth();

        Camera2D cam = {
            {g_offx * dpi, g_offy * dpi},
            {0, 0},
            0.0f,
            g_scale * dpi};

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

    if (g_font.texture.id != GetFontDefault().texture.id)
        UnloadFont(g_font);
    CloseWindow();
    sqlite3_close(g_db);
    free(g_entries);
    free(g_goals);
    free(g_hist);
    free(s_all);
    for (int i = 0; i < g_gdatacap; i++)
    {
        free(g_gdata[i].ld);
        free(g_gdata[i].lc);
        free(g_gdata[i].sd);
        free(g_gdata[i].st);
    }
    free(g_gdata);
    free(g_vis);
    return 0;
}
