#ifndef PLAN_H
#define PLAN_H

#include <stdint.h>
#include "db.h"

/* Datas são tratadas como "número de dias" desde 01/01/1970,
 * o que facilita somar, subtrair e comparar. */
int  ymd_to_days(int y, int m, int d);
void days_to_ymd(int days, int *y, int *m, int *d);
int  date_to_days(const char *ymd, int *days);   /* "AAAA-MM-DD" -> dias; 0 = ok */
void days_to_date(int days, char out[11]);
int  days_in_month(int y, int m);

/* Datas digitadas e mostradas como DD-MM-AAAA; no banco continuam como AAAA-MM-DD. */
int  br_to_iso(const char *br, char out[11]);    /* "26-11-2026" -> "2026-11-26"; 0 = ok (aceita "/" também) */
void iso_to_br(const char *iso, char out[11]);   /* "2026-11-26" -> "26-11-2026" */
int  weekday_of(int days);                       /* 0 = domingo ... 6 = sábado */

typedef struct {
    int64_t remaining;   /* quanto falta agora, em centavos */
    int     days_left;   /* dias de hoje até o prazo, contando os dois */
    int64_t per_day;     /* meta de HOJE, em centavos: fixa durante o dia, mesmo que você registre valores */
    int64_t done_today;  /* quanto já foi feito hoje */
    int     active;      /* 1 = ainda falta valor e o prazo não passou */
    int     overdue;     /* 1 = falta valor, mas o prazo já passou */
    int     done;        /* 1 = valor total já alcançado */
} Plan;

/* A meta do dia é (o que faltava no começo de hoje) / (dias restantes). O "começo de hoje" é o que
 * falta agora mais o que já foi feito hoje, assim a meta de hoje não encolhe conforme você avança. */
void    plan_compute(const Goal *g, int today, Plan *p);

/* Parte do plano que cai no período [from, to] (em dias), contando só de hoje até o prazo. */
int64_t plan_amount(const Goal *g, int today, int from, int to);

/* Soma, para todas as metas e dívidas, o que cai no período. */
void    plan_totals(const Goal *goals, int n, int today, int from, int to,
                    int64_t *gain, int64_t *debt);

/* ---- histórico: como foi cada dia desde que a meta foi criada ---- */

#define HIST_MAX 30

typedef struct {
    int     day;         /* o dia */
    int64_t target;      /* meta daquele dia, reconstruída: (o que faltava no começo do dia) / (dias restantes) */
    int64_t done;        /* o que foi feito naquele dia */
    int     state;       /* 0 = hoje, ainda em andamento; 1 = meta cumprida; 2 = ficou abaixo da meta */
} DayRec;

typedef struct {
    int     nrec;               /* quantos dias estão guardados em rec (os mais recentes) */
    DayRec  rec[HIST_MAX];
    int     truncated;          /* 1 se existem dias mais antigos que os guardados */
    int     closed;             /* dias já encerrados (antes de hoje) em que a meta ainda estava aberta */
    int     met;                /* quantos desses dias a meta diária foi cumprida */
    int64_t baseline;           /* meta diária do primeiro dia */
    int64_t tomorrow;           /* meta de amanhã se hoje parar com o que já foi feito (0 se não houver amanhã) */
} History;

/* log_day[i] / log_cents[i]: o que foi registrado em cada dia (em ordem de data).
 * snap_day[i] / snap_target[i]: a meta que valia em cada dia já encerrado, quando foi guardada
 * (se não houver, a meta do dia é reconstruída a partir dos registros). */
void plan_history(const Goal *g, int today, const int *log_day, const int64_t *log_cents, int nlog,
                  const int *snap_day, const int64_t *snap_target, int nsnap, History *h);

/* Meta e feito de UM dia, de qualquer dia desde a criação da meta até hoje.
 * Retorna 1 se a meta existia e estava aberta naquele dia, 0 se não. */
int plan_day_record(const Goal *g, int today, const int *log_day, const int64_t *log_cents, int nlog,
                    const int *snap_day, const int64_t *snap_target, int nsnap, int day, DayRec *out);

#endif
