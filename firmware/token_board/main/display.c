#include <time.h>
#include "board.h"
#include "icons.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

uint16_t pixels[HEIGHT][WIDTH] __attribute__((aligned(4)));
typedef struct { int bg,panel,edge,ink,sub,gray,cyan,green,gold,red,mark,brand[5]; } palette_t;
static const palette_t themes[]={
    {0x090f1c,0x121e30,0x33445b,0xf3f7ff,0xb4c7e1,0x97a6be,0x55dafa,
     0x48dfab,0xffc458,0xff647a,0xffffff,{0x69adff,0xff9868,0x46dabe,0xc8a1ff,0x92caff}},
    {0xeaf0f6,0xffffff,0xc6d4e2,0x10233a,0x354d68,0x526479,0x0058a5,
     0x007150,0x915100,0xba1739,0x002455,{0x1656a5,0xa23f12,0x006356,0x654098,0x31577d}}
};
static const palette_t *colors;
static prefs_t pref;
#define BG colors->bg
#define PANEL colors->panel
#define EDGE colors->edge
#define WHITE colors->ink
#define SUB colors->sub
#define GRAY colors->gray
#define CYAN colors->cyan
#define GREEN colors->green
#define GOLD colors->gold
#define RED colors->red

#ifndef ESP_PLATFORM
static unsigned char occupied[HEIGHT][WIDTH];
static void reserve(int x,int y,int w,int h)
{
    assert(x>=0 && y>=0 && x+w<=WIDTH && y+h<=HEIGHT);
    for (int j=y;j<y+h;j++) for (int i=x;i<x+w;i++) {
        assert(!occupied[j][i]);
        occupied[j][i]=1;
    }
}
#else
#define reserve(...) ((void)0)
#endif

static void box(int x,int y,int w,int h,int rgb)
{
    assert(x>=0 && y>=0 && x+w<=WIDTH && y+h<=HEIGHT);
    uint16_t c=__builtin_bswap16(((rgb>>8)&0xf800)|((rgb>>5)&0x7e0)|((rgb>>3)&31));
    for (int j=y;j<y+h;j++) for (int i=x;i<x+w;i++) pixels[j][i]=c;
}
static void icon(int x,int y,int size,const uint16_t *src)
{
    reserve(x,y,size,size);
    for (int row=0;row<size;row++)
        memcpy(&pixels[y+row][x],src+row*size,size*sizeof *src);
}
static int width(const char *s,int scale) { return ((int)strlen(s)*6-1)*scale; }
static void text(int x,int y,int scale,int color,const char *s)
{
    if (!*s) return;
    reserve(x,y,width(s,scale),7*scale);
    for (;*s;s++,x+=6*scale) {
        assert(*s>=32 && *s<=126);
        for (int i=0;i<5;i++) for (int j=0;j<7;j++)
            if (font[*s-32][i]&(1<<j)) box(x+i*scale,y+j*scale,scale,scale,color);
    }
}
static void right(int edge,int y,int scale,int color,const char *s)
{
    text(edge-width(s,scale),y,scale,color,s);
}
static void center(int y,int scale,int color,const char *s)
{
    text((WIDTH-width(s,scale))/2,y,scale,color,s);
}
static void card(int y,int h,int color)
{
    box(5,y,230,h,EDGE);
    box(6,y+1,228,h-2,PANEL);
    reserve(5,y,4,h);
    box(5,y,4,h,color);
}
static int tint(int pct)
{
    return pct<600?GREEN:pct<850?GOLD:RED;
}
static int shown(int used)
{
    if (used<0) used=0;
    if (used>1000) used=1000;
    return pref.left?1000-used:used;
}

static void bar(int x,int y,int w,int h,const window_t *v)
{
    reserve(x,y-2,w,h+4);
    box(x,y,w,h,EDGE);
    int fill=(shown(v->pct_x10)*w+999)/1000;
    if (fill) box(x,y,fill,h,tint(v->pct_x10));
    if (v->ideal_x10>=0) {
        int mark=x+((w-2)*shown(v->ideal_x10)+500)/1000;
        if (mark>x) box(mark-1,y-2,1,h+4,PANEL);
        if (mark+2<x+w) box(mark+2,y-2,1,h+4,PANEL);
        box(mark,y-2,2,h+4,colors->mark);
    }
}

static void percentage(int y,int scale,const window_t *v)
{
    int p=shown(v->pct_x10);
    char buf[16];
    snprintf(buf,sizeof buf,"%d.%d%%",p/10,p%10);
    right(224,y,scale,pref.left && !p?RED:WHITE,buf);
}

static void pace(int y,const window_t *v)
{
    char buf[48];
    int d=v->pace_delta_x10;
    if (v->ideal_x10<0) { center(y,1,GRAY,"IDEAL --"); return; }
    const char *speed=d>=15?"FAST":d<=-15?"SLOW":"ON PACE";
    snprintf(buf,sizeof buf,"IDEAL %d%%   %s %+.1f PP",(shown(v->ideal_x10)+5)/10,speed,d/10.);
    center(y,1,d>=15?RED:d<=-15?CYAN:GREEN,buf);
}

static void usd(char *buf,int cents)
{
    snprintf(buf,24,"$%d.%02d",cents/100,cents%100);
}

static void amounts(int y,const money_t *m,bool detail)
{
    char a[24],b[24],line[80],tok[24]="--";
    usd(a,pref.left?m->left:m->used);
    snprintf(line,sizeof line,"%s %s",a,pref.left?"LEFT":"USED");
    text(16,y,1,WHITE,line);
    usd(b,m->top_left);
    snprintf(line,sizeof line,"TOPUP %s",m->top_total?b:"N/A");
    right(224,y,1,m->top_total?GOLD:GRAY,line);
    usd(a,m->daily);
    if (m->mtok>=0 && m->days) snprintf(tok,sizeof tok,"~%u.%uM",(unsigned)m->mtok/10,(unsigned)m->mtok%10);
    snprintf(line,sizeof line,"%dWD %s/d %s", (int)m->days,m->days?a:"--",tok);
    center(y+12,1,SUB,line);
    if (!detail) return;
    usd(a,pref.left?m->used:m->left);
    usd(b,m->total);
    snprintf(line,sizeof line,"%s %s  TOTAL %s",pref.left?"USED":"LEFT",a,b);
    center(y+25,1,WHITE,line);
    usd(a,m->top_left);
    usd(b,m->top_total);
    snprintf(line,sizeof line,"TOPUP LEFT %s/%s",a,b);
    center(y+37,1,GOLD,m->top_total?line:"TOPUP N/A");
}

static const window_t *find(const route_t *c,enum role role)
{
    for (int j=0;j<4;j++)
        if (c->w[j].present && c->w[j].role==role) return &c->w[j];
    return NULL;
}

static void track(int y,const window_t *v)
{
    const char *label=v->label;
    // Longer labels remain complete in detail. Keep both summary tracks aligned.
    if (width(label,1)>18) label=v->role==SHORT?"S":"L";
    text(15,y,1,SUB,label);
    bar(36,y+1,110,5,v);
    percentage(y-3,2,v);
}

static void summary(const route_t *c,int i,int y)
{
    int id=*c->title?c->icon:4;
    int accent=c->ok?colors->brand[id]:GRAY;
    card(y,i==3?86:59,accent);
    icon(16,y+5,14,pref.light?(c->ok?icons14_light[id]:icons14_light_gray[id]):
                               (c->ok?icons14[id]:icons14_gray[id]));
    text(36,y+5,2,accent,*c->title?c->title:"EMPTY");
    if (!c->ok) {
        right(224,y+6,2,GRAY,*c->title?"ERR":"--");
        return;
    }
    const window_t *long_win=find(c,LONG), *short_win=find(c,SHORT);
    if (pref.window==BOTH && long_win && short_win) {
        track(y+27,long_win);
        track(y+44,short_win);
    } else if (long_win || short_win) {
        const window_t *v=pref.window==HOURS?short_win:long_win;
        if (!v) v=long_win?long_win:short_win;
        right(224,y+7,1,SUB,v->label);
        percentage(y+26,2,v);
        bar(16,y+29,115,7,v);
        pace(y+46,v);
    }
    if (i==3 && c->money.present) amounts(y+61,&c->money,false);
}

static void detail(const route_t *c)
{
    int id=*c->title?c->icon:4;
    const char *name=*c->title?c->title:"EMPTY";
    int accent=c->ok?colors->brand[id]:GRAY;
    int x=(WIDTH-22-width(name,2))/2;
    icon(x,26,16,pref.light?(c->ok?icons16_light[id]:icons16_light_gray[id]):
                              (c->ok?icons16[id]:icons16_gray[id]));
    text(x+22,27,2,accent,name);
    center(49,1,SUB,c->sub);
    if (!c->ok) { center(148,3,GRAY,*c->title?"ERR":"--"); return; }
    int count=0, y=63;
    for (int j=0;j<4;j++) count+=c->w[j].present;
    int room=234-(c->money.present?60:0)-(*c->route?18:0);
    int step=count?room/count:0;
    char line[56],a[24];
    for (int role=LONG;role<=EXTRA;role++) for (int j=0;j<4;j++) {
        const window_t *v=&c->w[j];
        if (!v->present || (int)v->role!=role) continue;
        card(y,step-3,accent);
        bool small=step<54;
        int scale=small?1:step>=100?3:2;
        int pad=step/10;
        text(16,y+pad,small?1:2,accent,v->label);
        percentage(y+pad,scale,v);
        bar(16,y+step*2/5,208,step>=100?9:4,v);
        pace(y+(small?step*2/5+6:step*3/5),v);
        snprintf(line,sizeof line,"%s  (%s)",v->date,v->left);
        center(y+step-11-(step-39)/10,1,SUB,line);
        y+=step;
    }
    if (c->money.present) {
        card(y,56,GOLD);
        amounts(y+6,&c->money,true);
        y+=60;
    }
    if (*c->route) {
        usd(a,c->cents);
        snprintf(line,sizeof line,"%s   %s",c->route,a);
        center(y+4,1,CYAN,line);
    }
}

static const char *windows[]={"BOTH","7D","5H"};
static void settings(const controls_t *c)
{
    static const char *labels[]={"SYNC NOW","SHOW","WINDOW","SYNC TIME","THEME",
                                  "AUTO OFF","USB HOLD","SCREEN OFF","DEEP SLEEP"};
    const char *values[]={"RUN",pref.left?"LEFT":"USED",windows[pref.window],
        ((const char *[]){"AGE","CLOCK","OFF"})[pref.sync_time],pref.light?"LIGHT":"DARK",
        pref.hold?"HOLD":((const char *[]){"30S","1M","5M"})[pref.timeout],pref.usb_hold?"ON":"OFF","NOW","ARM"};
    char line[24];
    for (int i=0;i<VISIBLE_ROWS;i++) {
        int n=c->scroll+i,y=25+i*40;
        bool active=n==c->row;
        box(6,y,220,36,active?EDGE:PANEL);
        if (active) { reserve(6,y,4,36); box(6,y,4,36,CYAN); }
        snprintf(line,sizeof line,"%02d",n+1);
        text(14,y+14,1,active?WHITE:SUB,line);
        text(33,y+11,2,WHITE,labels[n]);
        right(219,y+11,2,active?CYAN:SUB,values[n]);
    }
    reserve(231,25,4,236);
    box(231,25,4,236,EDGE);
    int thumb=236*VISIBLE_ROWS/MENU_ROWS;
    box(231,25+c->scroll*(236-thumb)/(MENU_ROWS-VISIBLE_ROWS),4,thumb,CYAN);
    center(277,1,SUB,"UP/DN MOVE   OK SET   HOLD OK BACK");
}

static void footer(const controls_t *c,unsigned age,const char *clock)
{
    char buf[64],sync[32]="";
    const gesture_t *g=&c->key;
    uint32_t ms=c->now-g->since;
    if (g->held && !g->consumed && !g->blocked && ms>=600) {
        const char *hint=c->view==CONFIRM?"DEEP SLEEP":c->view==SETTINGS?
            (g->held==OK?"BACK":"RELEASE"):g->held==UP?(idle_limit(c)?"HOLD":"AUTO"):
            g->held==DOWN?"SYNC FORCE":"SETTINGS";
        center(300,1,CYAN,hint);
        unsigned max=c->view==CONFIRM?2000:1000;
        reserve(16,312,208,4);
        box(16,312,208,4,EDGE);
        box(16,312,ms>=max?208:ms*208/max,4,CYAN);
    } else if (countdown(c)) {
        snprintf(buf,sizeof buf,"SCREEN OFF IN %ds   PRESS TO KEEP",countdown(c));
        center(305,1,GOLD,buf);
    } else if (*c->toast && c->now-c->toast_at<2500) center(305,1,GOLD,c->toast);
    else if (c->syncing) center(305,1,CYAN,"SYNCING...");
    else if (c->nvs_error && c->view==SETTINGS) center(305,1,RED,"NVS ERR");
    else if (c->src_error) center(305,1,RED,"SRC ERR");
    else if (age==UINT32_MAX) center(305,1,GOLD,"WAIT SYNC");
    else {
        if (pref.sync_time==CLOCK) snprintf(sync,sizeof sync,"SYNC %s | ",clock);
        if (pref.sync_time==AGE) snprintf(sync,sizeof sync,"SYNC %us | ",age);
        snprintf(buf,sizeof buf,"%d/%d | %s | %s%s",c->view==BROWSE?c->page+1:c->row+1,
                 c->view==BROWSE?5:MENU_ROWS,usb_holding(c)?"HOLD+":idle_limit(c)?"AUTO":"HOLD",sync,c->source);
        center(305,1,SUB,buf);
    }
}

void render(const dash_state_t *s,const controls_t *c,unsigned age)
{
#ifndef ESP_PLATFORM
    memset(occupied,0,sizeof occupied);
#endif
    pref=c->prefs;
    colors=&themes[pref.light];
    box(0,0,WIDTH,HEIGHT,BG);
    char line[48];
    text(7,8,1,WHITE,s->clock);
    snprintf(line,sizeof line,"%s | %s",pref.left?"LEFT":"USED",windows[pref.window]);
    center(8,1,WHITE,c->view==BROWSE?line:c->view==SETTINGS?"SETTINGS":"CONFIRM");
    reserve(183,8,7,7);
    box(183,8,7,7,c->src_error || age>300?RED:age>90?GOLD:GREEN);
    if (s->percent<0) strcpy(line,"--%");
    else snprintf(line,sizeof line,"%d%%",s->percent);
    right(233,8,1,SUB,line);
    if (c->view==CONFIRM) {
        center(73,3,RED,"DEEP SLEEP");
        center(124,2,WHITE,"HOLD OK 2S");
        center(154,1,SUB,"RELEASE TO SLEEP");
        center(199,2,CYAN,"WAKE: PRESS UP");
        unsigned elapsed=(c->now-c->armed)/1000;
        snprintf(line,sizeof line,"UP/DN CANCEL   %us",elapsed<10?10-elapsed:0);
        center(256,1,SUB,line);
    } else if (c->view==SETTINGS) settings(c);
    else if (!c->page) for (int i=0;i<4;i++) summary(&s->r[i],i,24+63*i);
    else detail(&s->r[c->page-1]);
    time_t local=(time_t)s->ts+s->tz*60;
    char clock[6];
    strftime(clock,sizeof clock,"%H:%M",gmtime(&local));
    if (c->view!=CONFIRM || c->key.held) footer(c,age,clock);
}
