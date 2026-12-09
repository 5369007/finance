#ifndef DB_H
#define DB_H

#include <stdint.h>
#include "sqlite3.h"

#define KIND_DESPESA 0
#define KIND_RECEITA 1

typedef struct {
    int     id;
    char    date[11];          /* AAAA-MM-DD */
    char    category[48];
    char    description[96];
    int64_t amount_cents;      /* valor em centavos, sempre positivo */
    int     kind;              /* KIND_DESPESA ou KIND_RECEITA */
} Entry;

#define GOAL_GANHO  0
#define GOAL_DIVIDA 1

/* Meta de ganho (quero ganhar X até a data) ou dívida (preciso pagar X até a data). */
typedef struct {
    int     id;
    int     kind;              /* GOAL_GANHO ou GOAL_DIVIDA */
    char    name[64];
    int64_t target_cents;      /* valor total, em centavos */
    int64_t done_cents;        /* quanto já foi ganho/pago, em centavos */
    char    deadline[11];      /* data limite AAAA-MM-DD */
    char    created[11];       /* dia em que a meta foi criada AAAA-MM-DD */

    /* Preenchidos pelo programa a partir do registro diário (não ficam na tabela de metas): */
    int64_t done_today_cents;  /* quanto já foi feito hoje */
    int64_t done_day_cents;    /* quanto foi feito no dia que está sendo exibido */
} Goal;

typedef void (*GoalCb)(const Goal *g, void *user);

typedef void (*EntryCb)(const Entry *e, void *user);
typedef void (*CategoryCb)(const char *category, int64_t total_cents, void *user);

/* Todas retornam 0 em caso de sucesso, diferente de 0 em erro. */
int db_open(sqlite3 **db, const char *path);
int db_add(sqlite3 *db, const Entry *e);
int db_update(sqlite3 *db, const Entry *e, int *updated);   /* atualiza o lançamento e->id */
int db_delete(sqlite3 *db, int id, int *removed);
int db_list_month(sqlite3 *db, const char *ym, EntryCb cb, void *user);
int db_totals_by_category(sqlite3 *db, const char *ym, int kind, CategoryCb cb, void *user);
int db_month_total(sqlite3 *db, const char *ym, int kind, int64_t *out);
int db_day_total(sqlite3 *db, const char *date, int kind, int64_t *out);

int db_goal_add(sqlite3 *db, const Goal *g);
int db_goal_update(sqlite3 *db, const Goal *g, int *updated);
int db_goal_delete(sqlite3 *db, int id, int *removed);
/* Soma cents ao total da meta e guarda o registro na data informada (AAAA-MM-DD).
 * entry_id = 0 para um valor registrado à mão; ou o id do lançamento (receita) que gerou o valor. */
int db_goal_add_progress(sqlite3 *db, int id, int64_t cents, const char *date, int entry_id, int *updated);
/* Todos os lançamentos, em ordem de data. */
int db_entry_list_all(sqlite3 *db, EntryCb cb, void *user);
/* Tira da meta o que lançamentos anteriores a "date" tinham somado (usado quando a data de início passa para mais tarde). */
int db_goal_unlink_entries_before(sqlite3 *db, int goal_id, const char *date);
/* Se o lançamento já foi contado em alguma meta ou dívida. */
int db_entry_has_progress(sqlite3 *db, int entry_id, int *has);
/* Desfaz os valores que um lançamento (receita) tinha somado às metas. */
int db_entry_progress_clear(sqlite3 *db, int entry_id);
/* Refaz do zero o que os lançamentos somaram (mantém os valores registrados à mão). */
int db_reset_entry_progress(sqlite3 *db);
/* Dias cujos lançamentos já foram distribuídos (para não redistribuir a cada abertura). */
int db_day_done_get(sqlite3 *db, const char *date, int *done);
int db_day_done_set(sqlite3 *db, const char *date);
/* Lançamento por id (usado para saber a data antiga ao editar). */
int db_entry_get(sqlite3 *db, int id, Entry *out);
/* Versão do banco, usada para rodar a migração uma única vez. */
int db_user_version(sqlite3 *db, int *version);
int db_set_user_version(sqlite3 *db, int version);
/* Feito em cada dia de um mês ("AAAA-MM"), somando as metas de ganho e as dívidas em separado. Índice = dia do mês. */
int db_progress_by_day(sqlite3 *db, const char *ym, int64_t gain[32], int64_t debt[32]);
/* Id do último lançamento ou meta inserido. */
int64_t db_last_insert_id(sqlite3 *db);
typedef void (*GoalLogCb)(const char *date, int64_t cents, void *user);
/* Quanto foi registrado para a meta em cada dia (em ordem de data). */
int db_goal_log_list(sqlite3 *db, int goal_id, GoalLogCb cb, void *user);
/* Apaga as metas guardadas de uma meta/dívida (o histórico dela é recalculado). */
int db_goal_day_clear(sqlite3 *db, int goal_id);
/* Meta de cada dia, guardada para o histórico. Ao registrar (ou desfazer) um valor numa data passada, as metas
 * guardadas dos dias seguintes são apagadas, porque dependem do que foi feito antes. */
int db_goal_day_set(sqlite3 *db, int goal_id, const char *date, int64_t target);
int db_goal_day_list(sqlite3 *db, int goal_id, GoalLogCb cb, void *user);   /* (data, meta do dia) */
/* Quanto foi registrado para a meta numa data. */
int db_goal_done_on(sqlite3 *db, int id, const char *date, int64_t *out);
int db_goal_list(sqlite3 *db, GoalCb cb, void *user);

#endif
