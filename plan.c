#include <stdio.h>
#include <string.h>
#include "plan.h"

int ymd_to_days(int y, int m, int d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int)doe - 719468;
}

void days_to_ymd(int z, int *y, int *m, int *d)
{
    z += 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int yy = (int)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = yy + (*m <= 2);
}

int days_in_month(int y, int m)
{
    static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return days[m - 1];
}

int weekday_of(int days)
{
    return ((days % 7) + 7 + 4) % 7;     /* 01/01/1970 foi uma quinta-feira */
}

int date_to_days(const char *s, int *days)
{
    int y, m, d;
    char extra;
    if (strlen(s) != 10 || sscanf(s, "%4d-%2d-%2d%c", &y, &m, &d, &extra) != 3) return 1;
    if (s[4] != '-' || s[7] != '-') return 1;
    if (y < 1900 || y > 2200 || m < 1 || m > 12 || d < 1 || d > days_in_month(y, m)) return 1;
    *days = ymd_to_days(y, m, d);
    return 0;
}

void days_to_date(int days, char out[11])
{
    int y, m, d;
    days_to_ymd(days, &y, &m, &d);
    snprintf(out, 11, "%04d-%02d-%02d", y, m, d);
}

void plan_compute(const Goal *g, int today, Plan *p)
{
    int deadline;
    int64_t start_of_day;

    memset(p, 0, sizeof *p);

    p->remaining = g->target_cents > g->done_cents ? g->target_cents - g->done_cents : 0;
    p->done_today = g->done_today_cents;
    if (date_to_days(g->deadline, &deadline) != 0) deadline = today;
    p->days_left = deadline - today + 1;

    if (p->remaining == 0) p->done = 1;

    if (p->days_left <= 0) {
        p->days_left = 0;
        if (p->remaining > 0) p->overdue = 1;
        return;
    }
    if (p->remaining > 0) p->active = 1;

    start_of_day = p->remaining + p->done_today;
    p->per_day = (start_of_day + p->days_left / 2) / p->days_left;   /* arredonda ao centavo mais próximo */
}

int64_t plan_amount(const Goal *g, int today, int from, int to)
{
    Plan p;
    int deadline;
    int64_t start_of_day, total = 0, rest;
    int a, b;

    plan_compute(g, today, &p);
    if (p.days_left <= 0 || date_to_days(g->deadline, &deadline) != 0) return 0;

    a = from > today ? from : today;
    b = to < deadline ? to : deadline;
    if (b < a) return 0;

    start_of_day = p.remaining + p.done_today;
    if (start_of_day <= 0) return 0;

    /* hoje: a meta fixa do dia. Quando o período vai além de hoje (total do mês/ano),
     * conta só o que ainda falta da meta de hoje, para o total não passar do que resta. */
    if (a == today) {
        total += (to > today) ? (p.per_day > p.done_today ? p.per_day - p.done_today : 0)
                              : p.per_day;
        a++;
    }

    /* dias seguintes: o que sobra depois da meta de hoje (ou do que você já fez, se foi mais), dividido igualmente */
    if (b >= a && p.days_left > 1) {
        rest = start_of_day - (p.per_day > p.done_today ? p.per_day : p.done_today);
        if (rest > 0) {
            int64_t n = (int64_t)b - a + 1;
            int64_t span = p.days_left - 1;
            total += (rest * n + span / 2) / span;
        }
    }
    return total;
}

void plan_totals(const Goal *goals, int n, int today, int from, int to,
                 int64_t *gain, int64_t *debt)
{
    *gain = 0;
    *debt = 0;
    for (int i = 0; i < n; i++) {
        int64_t v = plan_amount(&goals[i], today, from, to);
        if (goals[i].kind == GOAL_GANHO) *gain += v;
        else *debt += v;
    }
}

int br_to_iso(const char *s, char out[11])
{
    static const int digit_pos[8] = { 0, 1, 3, 4, 6, 7, 8, 9 };

    if (strlen(s) != 10) return 1;
    if ((s[2] != '-' && s[2] != '/') || (s[5] != '-' && s[5] != '/')) return 1;
    for (int i = 0; i < 8; i++)
        if (s[digit_pos[i]] < '0' || s[digit_pos[i]] > '9') return 1;

    int d = (s[0] - '0') * 10 + (s[1] - '0');
    int m = (s[3] - '0') * 10 + (s[4] - '0');
    int y = (s[6] - '0') * 1000 + (s[7] - '0') * 100 + (s[8] - '0') * 10 + (s[9] - '0');

    if (y < 1900 || y > 2200 || m < 1 || m > 12 || d < 1 || d > days_in_month(y, m)) return 1;
    snprintf(out, 11, "%04d-%02d-%02d", y, m, d);
    return 0;
}

void iso_to_br(const char *iso, char out[11])
{
    if (strlen(iso) != 10) {
        snprintf(out, 11, "-");
        return;
    }
    snprintf(out, 11, "%.2s-%.2s-%.4s", iso + 8, iso + 5, iso);
}

static int64_t snap_find(const int *sd, const int64_t *st, int ns, int day)
{
    for (int i = 0; i < ns; i++)
        if (sd[i] == day) return st[i];
    return -1;
}

/* Percorre os dias desde a criação da meta até last_day. Se h != NULL, preenche o histórico; se
 * want_day >= 0, devolve em *want o registro desse dia e retorna 1. */
static int hist_walk(const Goal *g, int today, int last_day,
                     const int *log_day, const int64_t *log_cents, int nlog,
                     const int *snap_day, const int64_t *snap_target, int nsnap,
                     History *h, int want_day, DayRec *want)
{
    int created, deadline, k = 0;
    int64_t total_log = 0, initial, done_before = 0;

    if (date_to_days(g->deadline, &deadline) != 0) deadline = today;
    if (date_to_days(g->created, &created) != 0) created = today;
    if (created > today) created = today;
    if (last_day > today) last_day = today;

    /* o que a meta já tinha antes de qualquer registro diário (valor inicial informado).
     * Registros anteriores ao início continuam contando: entram no valor inicial. */
    for (int i = 0; i < nlog; i++)
        if (log_day[i] >= created) total_log += log_cents[i];
    initial = g->done_cents - total_log;
    if (initial < 0) initial = 0;

    for (int d = created; d <= last_day; d++) {
        int64_t remaining_start = g->target_cents - initial - done_before;
        int64_t left_days = (int64_t)deadline - d + 1, target, done_d = 0;
        DayRec r;

        if (remaining_start <= 0 || left_days <= 0) break;       /* meta já concluída, ou prazo acabou */
        target = (remaining_start + left_days / 2) / left_days;
        if (d < today) {                                         /* dia encerrado: vale a meta que foi guardada */
            int64_t s = snap_find(snap_day, snap_target, nsnap, d);
            if (s >= 0) target = s;
        }

        while (k < nlog && log_day[k] < d) k++;                  /* ignora registros anteriores ao primeiro dia */
        while (k < nlog && log_day[k] == d) { done_d += log_cents[k]; k++; }

        r.day = d;
        r.target = target;
        r.done = done_d;
        r.state = d < today ? (done_d >= target ? 1 : 2) : 0;

        if (h) {
            if (d < today) {
                h->closed++;
                if (r.state == 1) h->met++;
            }
            if (d == created) h->baseline = target;
            if (h->nrec == HIST_MAX) {                            /* guarda só os dias mais recentes */
                memmove(&h->rec[0], &h->rec[1], (HIST_MAX - 1) * sizeof h->rec[0]);
                h->nrec--;
                h->truncated = 1;
            }
            h->rec[h->nrec++] = r;
        }
        if (want && d == want_day) {
            *want = r;
            return 1;
        }
        done_before += done_d;
    }
    return 0;
}

void plan_history(const Goal *g, int today, const int *log_day, const int64_t *log_cents, int nlog,
                  const int *snap_day, const int64_t *snap_target, int nsnap, History *h)
{
    int deadline;
    int64_t remaining_now;

    memset(h, 0, sizeof *h);
    if (date_to_days(g->deadline, &deadline) != 0) deadline = today;

    /* amanhã, se hoje parar com o que já foi feito: o que falta dividido pelos dias que sobram */
    remaining_now = g->target_cents > g->done_cents ? g->target_cents - g->done_cents : 0;
    if (deadline - today >= 1 && remaining_now > 0) {
        int64_t span = deadline - today;
        h->tomorrow = (remaining_now + span / 2) / span;
    }

    hist_walk(g, today, today, log_day, log_cents, nlog, snap_day, snap_target, nsnap, h, -1, NULL);
}

int plan_day_record(const Goal *g, int today, const int *log_day, const int64_t *log_cents, int nlog,
                    const int *snap_day, const int64_t *snap_target, int nsnap, int day, DayRec *out)
{
    return hist_walk(g, today, day, log_day, log_cents, nlog, snap_day, snap_target, nsnap, NULL, day, out);
}
