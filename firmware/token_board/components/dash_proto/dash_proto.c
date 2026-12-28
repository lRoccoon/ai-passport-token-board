#include "dash_proto.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <stddef.h>

// Strict wire grammar. No recursion, coercion, partial writes or unknown fields.
typedef struct { const char *p; bool valid; } reader;
static bool take(reader *r, const char *s)
{
    size_t n = strlen(s);
    if (strncmp(r->p,s,n)) return false;
    r->p += n;
    return true;
}
static void need(reader *r, const char *s)
{
    if (!take(r,s)) r->valid=false;
}
static uint32_t number(reader *r, uint32_t max)
{
    uint32_t x=0;
    if (*r->p<'0' || *r->p>'9') r->valid=false;
    if (take(r,"0")) return 0;
    while (*r->p>='0' && *r->p<='9') {
        unsigned d=*r->p++-'0';
        if (x>(max-d)/10) { r->valid=false; return 0; }
        x=x*10+d;
    }
    return x;
}
static void string(reader *r,char *dst,size_t cap)
{
    need(r,"\"");
    while (r->valid && !take(r,"\"")) {
        if (take(r,"\\") && *r->p!='\\' && *r->p!='"') r->valid=false;
        if (*r->p<32 || *r->p>126 || cap<=1) { r->valid=false; return; }
        *dst++=*r->p++;
        cap--;
    }
    *dst=0;
}

static void window(reader *r,window_t *w)
{
    need(r,"[");
    string(r,w->label,sizeof w->label);
    if (!*w->label) r->valid=false;
    need(r,",");
    if (take(r,"\"long\"")) w->role=LONG;
    else if (take(r,"\"short\"")) w->role=SHORT;
    else { need(r,"\"extra\""); w->role=EXTRA; }
    need(r,","); w->pct_x10=number(r,1000);
    need(r,","); w->reset=number(r,UINT32_MAX);
    need(r,","); w->span_s=number(r,UINT32_MAX);
    need(r,"]");
    w->present=true;
}

static void card(reader *r,route_t *c)
{
    static const char *icons[]={"gemini","claude","openai","volcengine","generic"};
    char key[12]={0};
    need(r,"[");
    if (take(r,"true")) c->ok=true;
    else need(r,"false");
    need(r,","); string(r,key,sizeof key);
    while (c->icon<5 && strcmp(key,icons[c->icon])) c->icon++;
    if (c->icon==5) r->valid=false;
    need(r,","); string(r,c->title,sizeof c->title);
    if (!*c->title) r->valid=false;
    need(r,","); string(r,c->sub,sizeof c->sub);
    need(r,",[");
    if (!take(r,"]")) {
        int j=0;
        do { window(r,&c->w[j++]); } while (j<4 && take(r,","));
        need(r,"]");
    }
    need(r,",");
    if (!take(r,"null")) {
        money_t *m=&c->money;
        m->present=true;
        need(r,"["); m->used=number(r,INT32_MAX);
        need(r,","); m->total=number(r,INT32_MAX);
        need(r,","); m->left=number(r,INT32_MAX);
        need(r,","); m->top_used=number(r,INT32_MAX);
        need(r,","); m->top_total=number(r,INT32_MAX);
        need(r,","); m->top_left=number(r,INT32_MAX);
        need(r,","); m->days=number(r,65535);
        need(r,","); m->daily=number(r,INT32_MAX);
        need(r,","); m->mtok=take(r,"null")?-1:(int)number(r,INT32_MAX);
        need(r,"]");
    }
    need(r,",");
    if (!take(r,"null")) {
        need(r,"["); string(r,c->route,sizeof c->route);
        if (!*c->route) r->valid=false;
        need(r,","); c->cents=number(r,INT32_MAX);
        need(r,"]");
    }
    need(r,"]");
    if (c->ok && !c->w[0].present && !c->money.present && !*c->route) r->valid=false;
}

bool dash_parse_line(const char *line,dash_state_t *out)
{
    if (!line || !out) return false;
    size_t n=0;
    while (n<DASH_MAX && line[n]) n++;
    if (n>=DASH_MAX) return false;
    dash_state_t s={.percent=-1,.mv=-1};
    reader r={line,true};
    need(&r,"DASH3 {\"t\":");
    s.ts=number(&r,UINT32_MAX);
    need(&r,",\"tz\":");
    int sign=take(&r,"-")?-1:1;
    s.tz=sign*(int)number(&r,1439);
    need(&r,",\"cards\":[");
    int i=0;
    do { card(&r,&s.r[i++]); } while (i<4 && take(&r,","));
    need(&r,"]}");
    if (!r.valid || *r.p || !s.ts) return false;
    dash_tick(&s,0);
    *out=s;
    return true;
}

void dash_tick(dash_state_t *s, uint32_t age)
{
    time_t now=(time_t)s->ts+age, local=now+s->tz*60;
    if (s->ts) strftime(s->clock,sizeof s->clock,"%H:%M",gmtime(&local));
    else strcpy(s->clock,"--:--");
    for (int i=0;i<4;i++) for (int j=0;j<4;j++) {
        window_t *w=&s->r[i].w[j];
        uint32_t span=w->span_s;
        w->ideal_x10=-1;
        w->pace_delta_x10=0;
        if (w->present && w->reset && span) {
            int64_t left=(int64_t)w->reset-now;
            if (left<0) left=0;
            if (left>span) left=span;
            w->ideal_x10=(int)(((span-left)*1000+span/2)/span);
            w->pace_delta_x10=w->pct_x10-w->ideal_x10;
        }
        if (!w->reset) {
            strcpy(w->date,"--");
            strcpy(w->left,"--");
            continue;
        }
        local=(time_t)w->reset+s->tz*60;
        strftime(w->date,sizeof w->date,"%m-%d %H:%M",gmtime(&local));
        unsigned mins=w->reset>now ? (int)((w->reset-now+59)/60) : 0;
        unsigned h=mins/60;
        if (!mins) strcpy(w->left,"due");
        else if (h>=2400) strcpy(w->left,"99d+");
        else if (h>=24) snprintf(w->left,8,"%ud%02uh",h/24%100,h%24);
        else if (h) snprintf(w->left,8,"%uh%02um",h%24,mins%60);
        else snprintf(w->left,8,"%um",mins%60);
    }
}

#define CACHE_MAGIC 0x44415303u
static uint32_t checksum(const dash_cache_t *c)
{
    const unsigned char *b=(const unsigned char *)c;
    uint32_t crc=UINT32_MAX;
    for (size_t i=0;i<offsetof(dash_cache_t,crc);i++) {
        crc^=b[i];
        for (int j=0;j<8;j++) crc=(crc>>1)^((crc&1)?0xedb88320u:0);
    }
    return ~crc;
}
void dash_save(dash_cache_t *cache,const dash_state_t *s)
{
    cache->magic=CACHE_MAGIC;
    cache->data=*s;
    cache->crc=checksum(cache);
}
bool dash_restore(const dash_cache_t *cache,dash_state_t *out)
{
    if (cache->magic!=CACHE_MAGIC || cache->crc!=checksum(cache)) return false;
    *out=cache->data;
    return true;
}
