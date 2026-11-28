/*
 * pmd85session settings store: one flat key=value file shared by every
 * frontend (GTK, Qt, and later platforms), so a palette chosen in one app
 * is what the next one launches with. Deliberately not GSettings/KConfig.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "session_internal.h"

static setting_kv *find(pmd85session *s, const char *key)
{
    setting_kv *kv;
    for (kv = s->settings; kv; kv = kv->next)
        if (strcmp(kv->key, key) == 0)
            return kv;
    return NULL;
}

static void set_locked(pmd85session *s, const char *key, const char *val)
{
    setting_kv *kv = find(s, key);
    if (kv) {
        if (strcmp(kv->val, val) != 0) {
            free(kv->val);
            kv->val = strdup(val);
            s->settings_dirty = 1;
        }
        return;
    }
    kv = calloc(1, sizeof(*kv));
    if (!kv) return;
    kv->key = strdup(key);
    kv->val = strdup(val);
    kv->next = s->settings;
    s->settings = kv;
    s->settings_dirty = 1;
}

void settings_init(pmd85session *s)
{
    FILE *fp;
    char line[16384];   /* pad_assign alone can run to several KB */

    pthread_mutex_init(&s->settings_mtx, NULL);
    fp = fopen(s->settings_file, "r");
    if (!fp) return;
    while (fgets(line, sizeof(line), fp)) {
        char *eq, *end;
        char *p = line;
        if (!strchr(line, '\n') && !feof(fp)) {
            /* longer than any value we write: drop the line whole rather
             * than parse its tail as another setting */
            int chr;
            while ((chr = fgetc(fp)) != EOF && chr != '\n') {}
            continue;
        }
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\0') continue;
        eq = strchr(p, '=');
        if (!eq) continue;
        *eq = '\0';
        end = eq + 1 + strcspn(eq + 1, "\r\n");
        *end = '\0';
        set_locked(s, p, eq + 1);
    }
    fclose(fp);
    s->settings_dirty = 0;
}

/* Drops a key from the store and the file. Only for pmd85session_new (the
 * settings migration), before anyone can hold a pointer get_str returned. */
void settings_remove(pmd85session *s, const char *key)
{
    setting_kv **pp;
    pthread_mutex_lock(&s->settings_mtx);
    for (pp = &s->settings; *pp; pp = &(*pp)->next) {
        setting_kv *kv = *pp;
        if (strcmp(kv->key, key) == 0) {
            *pp = kv->next;
            free(kv->key);
            free(kv->val);
            free(kv);
            s->settings_dirty = 1;
            break;
        }
    }
    pthread_mutex_unlock(&s->settings_mtx);
}

void settings_free_all(pmd85session *s)
{
    setting_kv *kv = s->settings;
    while (kv) {
        setting_kv *next = kv->next;
        free(kv->key);
        free(kv->val);
        free(kv);
        kv = next;
    }
    s->settings = NULL;
    pthread_mutex_destroy(&s->settings_mtx);
}

const char *pmd85session_get_str(pmd85session *s, const char *key, const char *def)
{
    setting_kv *kv;
    const char *v;
    pthread_mutex_lock(&s->settings_mtx);
    kv = find(s, key);
    /* Values are only replaced, never freed, until pmd85session_free; the
     * returned pointer stays valid for the session even after a set. */
    v = kv ? kv->val : def;
    pthread_mutex_unlock(&s->settings_mtx);
    return v;
}

void pmd85session_set_str(pmd85session *s, const char *key, const char *value)
{
    pthread_mutex_lock(&s->settings_mtx);
    set_locked(s, key, value ? value : "");
    pthread_mutex_unlock(&s->settings_mtx);
    pmd85session_settings_flush(s);
}

int pmd85session_get_int(pmd85session *s, const char *key, int def)
{
    const char *v = pmd85session_get_str(s, key, NULL);
    if (!v || !*v) return def;
    return atoi(v);
}

void pmd85session_set_int(pmd85session *s, const char *key, int value)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", value);
    pmd85session_set_str(s, key, buf);
}

void pmd85session_settings_flush(pmd85session *s)
{
    char tmp[PMD85_PATH_MAX + 8];
    FILE *fp;
    setting_kv *kv;

    pthread_mutex_lock(&s->settings_mtx);
    if (!s->settings_dirty) {
        pthread_mutex_unlock(&s->settings_mtx);
        return;
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp", s->settings_file);
    fp = fopen(tmp, "w");
    if (fp) {
        fprintf(fp, "# FujiNet Go PMD 85 shared settings\n");
        for (kv = s->settings; kv; kv = kv->next)
            fprintf(fp, "%s=%s\n", kv->key, kv->val);
        fclose(fp);
#if defined(_WIN32)
        /* Windows rename() will not replace an existing file. */
        remove(s->settings_file);
#endif
        rename(tmp, s->settings_file);
        s->settings_dirty = 0;
    }
    pthread_mutex_unlock(&s->settings_mtx);
}
