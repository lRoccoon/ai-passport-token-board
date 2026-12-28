#include "ui.h"
#include <stdio.h>

void controls_init(controls_t *c,uint32_t now)
{
    *c=(controls_t){.prefs.timeout=1,.prefs.usb_hold=1,.source="--",.last_key=now,.now=now};
}

void toast(controls_t *c,const char *msg)
{
    snprintf(c->toast,sizeof c->toast,"%s",msg);
    c->toast_at=c->now;
}

void brightness(controls_t *c,int level,uint32_t now)
{
    if (level<3) c->prefs.brightness=level;
    else {
        c->view=BROWSE;
        if (c->key.held || c->key.candidate) c->key.consumed=true;
    }
    c->level=level;
    c->last_key=now;
}

// Host SOF status is independent of power and of the last frame transport.
// A cable event changes the current session only, never the saved AUTO policy.
bool usb_holding(const controls_t *c)
{
    return c->usb_host && c->prefs.usb_hold && !c->usb_override;
}

enum action usb_update(controls_t *c,bool host,uint32_t now)
{
    if (host!=c->usb_candidate) {
        c->usb_candidate=host;
        c->usb_changed=now;
    }
    if (host==c->usb_host || now-c->usb_changed<250) return IDLE;
    bool was_holding=usb_holding(c);
    c->usb_host=host;
    c->usb_override=false;
    if (usb_holding(c) && c->level==3) {
        if (c->key.candidate || c->key.held) c->key.consumed=true;
        brightness(c,c->prefs.brightness,now);
        return SYNC;
    }
    if (was_holding && !c->prefs.hold) c->last_key=now;
    return DRAW;
}

uint32_t idle_limit(const controls_t *c)
{
    bool hold=c->usb_host && c->prefs.usb_hold ? !c->usb_override : c->prefs.hold;
    return hold?0:((uint32_t[]){30000,60000,300000})[c->prefs.timeout];
}

int countdown(const controls_t *c)
{
    uint32_t limit=idle_limit(c), elapsed=c->now-c->last_key;
    if (!limit || elapsed>=limit || limit-elapsed>5000) return 0;
    return (limit-elapsed+999)/1000;
}

enum action handle_key(controls_t *c,enum key k,bool long_press)
{
    prefs_t *p=&c->prefs;
    if (c->view==CONFIRM) {
        if (k==OK && !long_press) return DRAW;
        c->view=SETTINGS;
        return k==OK?SLEEP:DRAW;
    }
    if (c->view==BROWSE) {
        if (long_press) {
            if (k==DOWN) return FORCE;
            if (k==UP) {
                if (c->usb_host && p->usb_hold) c->usb_override=!c->usb_override;
                else p->hold=!p->hold;
            } else { c->view=SETTINGS; c->row=c->scroll=0; }
        } else if (k==OK) brightness(c,(c->level+1)%3,c->now);
        else c->page=(c->page+(k==UP?4:1))%5;
        return DRAW;
    }
    if (long_press) {
        if (k==OK) c->view=BROWSE;
    } else if (k!=OK) {
        c->row=(c->row+(k==UP?MENU_ROWS-1:1))%MENU_ROWS;
        if (c->row<c->scroll) c->scroll=c->row;
        if (c->row>=c->scroll+VISIBLE_ROWS) c->scroll=c->row-VISIBLE_ROWS+1;
    } else switch (c->row) {
        case 0: return FORCE;
        case 1: p->left=!p->left; break;
        case 2: p->window=(p->window+1)%3; break;
        case 3: p->sync_time=(p->sync_time+1)%3; break;
        case 4: p->light=!p->light; break;
        case 5:
            if (p->hold) p->hold=p->timeout=0;
            else if (p->timeout==2) { p->hold=1; c->usb_override=false; }
            else p->timeout++;
            break;
        case 6:
            p->usb_hold=!p->usb_hold;
            c->usb_override=false;
            break;
        case 7: brightness(c,3,c->now); break;
        case 8: c->view=CONFIRM; c->armed=c->now; break;
    }
    return DRAW;
}
