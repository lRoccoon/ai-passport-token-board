#include "ui.h"

// A failed sample or a change between ladder bands requires a stable release.
enum action keys(controls_t *c,int mv,uint32_t now)
{
    gesture_t *g=&c->key;
    c->now=now;
    enum action idle=IDLE;
    if (c->view==CONFIRM && now-c->armed>=10000) {
        c->view=SETTINGS;
        g->blocked=true;
        idle=DRAW;
    }
    if (c->level!=3 && idle_limit(c) && now-c->last_key>=idle_limit(c) &&
        !g->held && !g->candidate) {
        brightness(c,3,now);
        idle=DRAW;
    }
    if (mv<0 || mv>3600) {
        *g=(gesture_t){.blocked=true,.changed=now};
        return idle;
    }
    enum key k=mv<150?UP:mv<447?DOWN:mv<RELEASE_MV?OK:NONE;
    if (k && ((g->held && g->held!=k) || (g->candidate && g->candidate!=k)))
        g->blocked=true;
    if (g->candidate!=k) {
        g->candidate=k;
        g->changed=now;
        return idle;
    }
    if (now-g->changed<40) return idle;
    if (g->blocked) {
        if (!k) *g=(gesture_t){0};
        return idle;
    }
    if (!g->held) {
        if (!k) return idle;
        g->held=k;
        g->since=g->changed;
        g->consumed=g->consumed || c->level==3 || countdown(c) ||
            (idle_limit(c) && now-c->last_key>=idle_limit(c));
        c->last_key=now;
        if (c->level==3) {
            brightness(c,c->prefs.brightness,now);
            return SYNC;
        }
        if (c->view==CONFIRM && k!=OK) {
            g->consumed=true;
            return handle_key(c,k,false);
        }
        return g->consumed?DRAW:idle;
    }
    c->last_key=now;
    uint32_t elapsed=(k?now:g->changed)-g->since;
    bool trigger=elapsed>=(c->view==CONFIRM?2000u:1000u);
    enum key held=g->held;
    bool consumed=g->consumed;
    if (!k) *g=(gesture_t){0};
    if (consumed) return idle;
    if (trigger) {
        if (k) g->consumed=true;
        return handle_key(c,held,true);
    }
    if (!k) return handle_key(c,held,false);
    return elapsed>=600?DRAW:idle;
}
