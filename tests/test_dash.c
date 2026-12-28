#include "icons.h"
#include "board.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static controls_t c;
static dash_state_t s;
static unsigned count;

static void frame(const char *name)
{
    render(&s,&c,12);
    count++;
    if (!name) return;
    char file[160];
    snprintf(file,sizeof file,"%s-%s-%s.raw",c.prefs.light?"light":"dark",
             c.prefs.left?"left":"used",name);
    FILE *f=fopen(file,"wb");
    assert(f && fwrite(pixels,sizeof pixels,1,f)==1);
    fclose(f);
}

static uint16_t rgb(int value)
{
    return __builtin_bswap16(((value>>8)&0xf800)|((value>>5)&0x7e0)|((value>>3)&31));
}

static void semantics(void)
{
    controls_init(&c,0);
    c.page=4;
    frame(NULL);
    static uint16_t before[HEIGHT][WIDTH];
    memcpy(before,pixels,sizeof pixels);
    s.r[3].money.top_used++;
    frame(NULL);
    assert(!memcmp(before,pixels,sizeof pixels)); // TOPUP always shows the remaining amount.
    s.r[3].money.top_used--;
    dash_state_t saved=s;
    c.page=0;
    window_t *w=&s.r[0].w[1];
    w->ideal_x10=200;
    for (int light=0;light<2;light++) for (int left=0;left<2;left++) {
        c.prefs.light=light;
        c.prefs.left=left;
        int risks[]={599,600,849,850,1000};
        for (int j=0;j<5;j++) {
            int pct=w->pct_x10=risks[j];
            frame(NULL);
            int risk=light?(pct<600?0x007150:pct<850?0x915100:0xba1739):
                           (pct<600?0x48dfab:pct<850?0xffc458:0xff647a);
            int mark=36+(108*(left?800:200)+500)/1000;
            assert(pixels[50][mark]==rgb(light?0x002455:0xffffff));
            assert(pixels[52][36]==rgb(left && pct==1000?(light?0xc6d4e2:0x33445b):risk));
            if (left && pct==1000) assert(pixels[50][178]==rgb(risk));
        }
    }
    s=saved;
}

// Inspect the real glyphs, not just the selected role or the top-level mode.
static void expect_label(int y,const char *label)
{
    int x=224-((int)strlen(label)*6-1);
    uint16_t panel=pixels[y+7][10];
    for (;*label;label++,x+=6)
        for (int i=0;i<5;i++) for (int j=0;j<7;j++)
            assert((pixels[y+7+j][x+i]!=panel)==!!(font[*label-32][i]&(1<<j)));
}

static void summary_windows(void)
{
    dash_state_t original=s;
    static uint16_t single[86][WIDTH];
    controls_init(&c,0);
    for (int t=0;t<2;t++) for (int l=0;l<2;l++) {
        c.prefs.light=t;
        c.prefs.left=l;
        s=original;
        for (int mode=WEEK;mode<=HOURS;mode++) {
            c.prefs.window=mode;
            frame(NULL);
            expect_label(24,mode==HOURS?"5H":"7D");
        }
        // Short only (with extras), weekly only, monthly only (with money).
        s.r[0].w[1].present=false;
        for (int i=0;i<4;i++) {
            if (i==1) continue;
            int y=24+63*i;
            size_t bytes=(i==3?86:59)*sizeof pixels[0];
            c.prefs.window=i==0?HOURS:WEEK;
            frame(NULL);
            expect_label(y,i==0?"5H":i==2?"7D":"MO");
            assert(pixels[y+29][16]!=pixels[y+29][10]);
            memcpy(single,&pixels[y],bytes);
            for (int mode=BOTH;mode<=HOURS;mode++) {
                c.prefs.window=mode;
                frame(NULL);
                assert(!memcmp(single,&pixels[y],bytes));
            }
        }
        // Route-only and money-only cards must leave the entire track area blank.
        memset(s.r[1].w,0,sizeof s.r[1].w);
        memset(s.r[3].w,0,sizeof s.r[3].w);
        for (int mode=BOTH;mode<=HOURS;mode++) {
            c.prefs.window=mode;
            frame(NULL);
            for (int i=1;i<=3;i+=2) {
                int y=24+63*i;
                for (int j=23;j<58;j++) for (int x=10;x<234;x++)
                    assert(pixels[y+j][x]==pixels[y+1][10]);
            }
            assert(!memcmp(&single[60],&pixels[213+60],26*sizeof pixels[0]));
        }
    }
    s=original;
    puts("Summary: actual 5H/7D/MO glyphs, single-window fallback, no empty tracks, money retained");
}

static void logos(void)
{
    controls_init(&c,0);
    dash_state_t saved=s;
    route_t *r=&s.r[0];
    for (int theme=0;theme<2;theme++) for (int ok=0;ok<2;ok++) for (int i=0;i<5;i++) {
        c.prefs.light=theme;
        r->ok=ok;
        r->icon=i;
        c.page=0;
        frame(NULL);
        const uint16_t *a=theme?(ok?icons14_light[i]:icons14_light_gray[i]):
                                (ok?icons14[i]:icons14_gray[i]);
        for (int y=0;y<14;y++) assert(!memcmp(&pixels[29+y][16],a+y*14,28));
        c.page=1;
        frame(NULL);
        const uint16_t *b=theme?(ok?icons16_light[i]:icons16_light_gray[i]):
                                (ok?icons16[i]:icons16_gray[i]);
        int x=(WIDTH-22-((int)strlen(r->title)*6-1)*2)/2;
        for (int y=0;y<16;y++) assert(!memcmp(&pixels[26+y][x],b+y*16,32));
        if (theme) {
            assert(a[0]!=rgb(0x121e30) && a[195]!=rgb(0x121e30));
            assert(b[0]!=rgb(0x090f1c) && b[255]!=rgb(0x090f1c));
        }
    }
    s=saved;
    puts("All icon sizes, themes, gray and color framebuffer matches passed");
}

static void layouts(void)
{
    dash_state_t original=s;
    for (int t=0;t<2;t++) for (int l=0;l<2;l++) for (int m=0;m<3;m++) {
        controls_init(&c,0);
        c.prefs.light=t;
        c.prefs.left=l;
        c.prefs.window=m;
        c.source="BLE";
        s=original;
        for (int page=0;page<=4;page++) {
            c.page=page;
            frame(!page?((const char *[]){"both","7d","5h"})[m]:
                  m?NULL:((const char *[]){"","page1","page2","page3","page4"})[page]);
        }
        c.page=0;
        for (int k=0;k<3;k++) {
            c.prefs.sync_time=k;
            render(&s,&c,UINT32_MAX-1);
            c.key=(gesture_t){.held=k+1};
            c.now=700;
            frame(NULL);
            c.key=(gesture_t){0};
        }
        c.prefs.sync_time=AGE;
        c.now=56000;
        frame(NULL);
        c.now=0;
        toast(&c,"SLEEP CANCELLED");
        frame(NULL);
        c.toast[0]=0;
        c.view=SETTINGS;
        c.nvs_error=true;
        frame(NULL);
        c.nvs_error=false;
        for (int i=0;i<9;i++) {
            frame(!m && !l?(i==0?"settings":i==8?"scroll":NULL):NULL);
            handle_key(&c,DOWN,false);
        }
        c.row=6;
        c.scroll=1;
        c.usb_host=true;
        frame(!m && !l?"usb-on":NULL);
        handle_key(&c,OK,false);
        frame(!m && !l?"usb-off":NULL);
        c.usb_host=false;
        c.view=CONFIRM;
        frame(!m && !l?"sleep":NULL);
        c.view=BROWSE;
        for (int n=0;n<5;n++) for (int flags=0;flags<8;flags++)
        for (int pct=0;pct<=1000;pct+=50) {
            route_t *v=&s.r[3];
            v->ok=flags&1;
            v->money=(money_t){flags&2,INT32_MAX,INT32_MAX,INT32_MAX,INT32_MAX,
                INT32_MAX,INT32_MAX,65535,INT32_MAX,INT32_MAX};
            strcpy(v->route,flags&4?"1234567890":"");
            strcpy(v->title,"0123456789");
            strcpy(v->sub,"01234567890123456789");
            for (int j=0;j<4;j++) {
                v->w[j]=(window_t){.present=j<n,.label="123456",.role=j==0?LONG:j==1?SHORT:EXTRA,
                    .ideal_x10=1000-pct,.pct_x10=pct,.pace_delta_x10=2*pct-1000,
                    .date="01-01 00:00",.left="99d23h"};
            }
            c.page=0; frame(NULL);
            c.page=4; frame(NULL);
        }
    }
    printf("reserve(): %u frames without overlap or clipping\n",count);
}

static enum action press(int mv,uint32_t start,uint32_t duration)
{
    keys(&c,mv,start);
    keys(&c,mv,start+40);
    enum action a=keys(&c,mv,start+duration);
    keys(&c,2000,start+duration+1);
    enum action b=keys(&c,2000,start+duration+41);
    return a==IDLE?b:a;
}
static void usb_policy(void)
{
    controls_init(&c,0);
    assert(c.prefs.usb_hold && idle_limit(&c)==60000);
    assert(usb_update(&c,true,100)==IDLE);
    assert(usb_update(&c,false,299)==IDLE && !c.usb_host);
    brightness(&c,2,300);
    brightness(&c,3,400);
    usb_update(&c,true,500);
    assert(usb_update(&c,true,749)==IDLE && c.level==3);
    assert(usb_update(&c,true,750)==SYNC && c.level==2);
    assert(!idle_limit(&c) && !c.prefs.hold && !countdown(&c));
    assert(keys(&c,2000,400000)==IDLE && c.level==2);
    press(0,401000,1000);
    assert(idle_limit(&c)==60000 && !c.prefs.hold);
    press(0,403000,1000);
    assert(!idle_limit(&c) && !c.prefs.hold);
    usb_update(&c,false,405000);
    usb_update(&c,true,405100);
    assert(!idle_limit(&c));
    usb_update(&c,false,406000);
    assert(usb_update(&c,false,406250)==DRAW);
    assert(idle_limit(&c)==60000 && c.last_key==406250);
    assert(keys(&c,2000,466249)==IDLE && keys(&c,2000,466250)==DRAW);
    c.view=SETTINGS;
    c.row=6;
    handle_key(&c,OK,false);
    assert(!c.prefs.usb_hold);
    usb_update(&c,true,470000);
    usb_update(&c,true,470250);
    assert(c.level==3 && idle_limit(&c)==60000);
    brightness(&c,1,471000);
    handle_key(&c,OK,false);
    assert(!idle_limit(&c));
    c.row=7;
    handle_key(&c,OK,false);
    assert(c.level==3 && usb_update(&c,true,475000)==IDLE && c.level==3);
    c.prefs.hold=1;
    usb_update(&c,false,UINT32_MAX-100);
    usb_update(&c,false,150);
    assert(!c.usb_host && !idle_limit(&c) && c.prefs.hold);
    puts("USB HOLD debounce, wake, override, unplug timer, switch, manual OFF/HOLD and wrap passed");
}

static void gestures(void)
{
    controls_init(&c,0);
    keys(&c,200,1); keys(&c,200,40);
    keys(&c,2000,41); keys(&c,2000,81);
    assert(!c.page);
    for (int i=1;i<=3;i++) {
        press(500,i*200,60);
        assert(c.level==i%3);
    }
    press(0,900,90); assert(c.page==4);
    press(200,1200,90); assert(!c.page);
    keys(&c,0,1500); keys(&c,0,1540); keys(&c,200,1600); keys(&c,0,2600);
    keys(&c,2000,2610); keys(&c,2000,2650);
    assert(!c.page && !c.prefs.hold);
    keys(&c,500,3000); keys(&c,500,3040); keys(&c,-1,3070); keys(&c,500,5100);
    keys(&c,2000,5200); keys(&c,2000,5240);
    assert(!c.level && !c.view);
    press(0,5500,1000); assert(c.prefs.hold);
    press(0,6800,1000); assert(!c.prefs.hold);
    assert(press(200,8000,1000)==FORCE);
    keys(&c,500,9500); keys(&c,500,9540);
    assert(keys(&c,500,10099)==IDLE && keys(&c,500,10100)==DRAW && !c.view);
    assert(keys(&c,500,10500)==DRAW && c.view==SETTINGS);
    keys(&c,2000,10510); keys(&c,2000,10550);
    press(0,11000,80); assert(c.row==8 && c.scroll==3);
    press(500,11200,80); assert(c.view==CONFIRM);
    press(200,11500,80); assert(c.view==SETTINGS);
    press(500,11800,80);
    keys(&c,2000,c.armed+10000); assert(c.view==SETTINGS);
    keys(&c,2000,22000);
    press(500,22200,80);
    assert(press(500,22500,1998)!=SLEEP && c.view==CONFIRM);
    assert(press(500,25000,2000)==SLEEP);
    controls_init(&c,0);
    keys(&c,2000,55000); assert(countdown(&c)==5);
    press(200,56000,100); assert(!c.page);
    keys(&c,2000,117000); assert(c.level==3);
    keys(&c,500,118000); assert(keys(&c,500,118040)==SYNC);
    keys(&c,500,120100); keys(&c,2000,120200); keys(&c,2000,120240);
    assert(!c.level && !c.view);
    controls_init(&c,UINT32_MAX-500);
    press(0,UINT32_MAX-400,1000);
    assert(c.prefs.hold);
    for (int mode=0;mode<3;mode++) for (int level=0;level<3;level++) {
        controls_init(&c,0);
        c.prefs.timeout=mode;
        brightness(&c,level,0);
        unsigned t=idle_limit(&c);
        assert(keys(&c,2000,t-1)==IDLE && c.level==level);
        assert(keys(&c,2000,t)==DRAW && c.level==3);
        press(200,t+100,90);
        assert(!c.page && c.level==level);
    }
    puts("Gesture boundaries, cross-band, ADC, countdown, wake, confirm passed");
}
int main(void)
{
    char input[DASH_MAX];
    assert(fgets(input,sizeof input,stdin) && dash_parse_line(input,&s));
    assert(s.tz==480 && s.r[3].money.left==8150 && s.r[1].cents==450);
    dash_cache_t cache;
    dash_save(&cache,&s);
    assert(cache.magic==0x44415303u);
    cache.magic--;
    assert(!dash_restore(&cache,&s));
    cache.magic++; cache.data.ts++;
    assert(!dash_restore(&cache,&s));
    const char *line="DASH3 {\"t\":86400,\"tz\":-210,\"cards\":[[true,\"generic\",\"A\",\"\",[[\"L\",\"long\",400,86500,200]],null,null]]}";
    dash_state_t d;
    assert(dash_parse_line(line,&d) && !strcmp(d.clock,"20:30"));
    assert(d.r[0].w[0].ideal_x10==500 && d.r[0].w[0].pace_delta_x10==-100);
    dash_tick(&d,100); assert(d.r[0].w[0].ideal_x10==1000);
    char bad[DASH_MAX+1];
    strcpy(bad,line);
    for (size_t i=strlen(line);i>0;i--) {
        bad[i-1]=0;
        assert(!dash_parse_line(bad,&d) && d.ts==86400);
    }
    memset(bad,'A',DASH_MAX); bad[DASH_MAX]=0;
    assert(!dash_parse_line(bad,&d));
    s.percent=87;
    usb_policy();
    gestures();
    semantics();
    summary_windows();
    logos();
    layouts();
}
